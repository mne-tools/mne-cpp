# Release process

Branch model: **feature → `staging` → `main`**. Releases are cut from `main`
via an annotated `vX.Y.Z` tag, which triggers
[`main.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/main.yml)
to build platform binaries, installers, the SDK, the WASM bundle, and a
GitHub Release. `main.yml` runs on tags only: `main` is only ever
fast-forwarded to a commit whose Staging CI and Release Candidate passed, so
nothing is tested again there.

## Pre-release checklist

1. All tasks in `doc/dev-notes/vX.Y.Z-requirements.md` are DONE or
   explicitly deferred. For 3.0, UBM integration is a **release blocker** (D70, G20). Review the pretrained
   Analyze decoding, Scan replay and Browse annotation results against the G20 criteria before recording them
   in `doc/release/v3.0.0/ubm-integration.json`. Replace each application's `null` with a record containing
   `weights: "pretrained"`, the `model_id`, an `evidence` URL to the reviewed comparison report and `passed: true`
   only after the full workflow passes. Do not commit weights or personal licence records. Regenerate the dashboard
   with `python3 scripts/quality/generate_quality_report.py` and check `--gates` before requesting approval.
2. `staging.yml` is green on the latest `staging` commit (the push run of the CI pipeline), and the last
   nightly passed.
3. The onboarding results are pinned: download the `onboarding-linux`, `onboarding-macos` and
   `onboarding-windows` artifacts of a nightly Staging run and record them for G8 with
   `python3 scripts/release/evidence_bundle.py pin-onboarding <dir> --run <run URL>`.
4. Versioned files are bumped to `X.Y.Z` in one commit:
   - [`src/CMakeLists.txt`](https://github.com/mne-tools/mne-cpp/blob/main/src/CMakeLists.txt) — `MNE_CPP_VERSION_MAJOR/MINOR/PATCH`
   - [`doc/Doxyfile`](https://github.com/mne-tools/mne-cpp/blob/main/doc/Doxyfile) and `doc/Doxyfile.internal` — `PROJECT_NUMBER`
   - [`CITATION.cff`](https://github.com/mne-tools/mne-cpp/blob/main/CITATION.cff) — `version:` and `date-released:`
   - [`README.md`](https://github.com/mne-tools/mne-cpp/blob/main/README.md) — version badge
   - [`CHANGELOG.md`](https://github.com/mne-tools/mne-cpp/blob/main/CHANGELOG.md) — new section with highlights
   - [`doc/website/docusaurus.config.ts`](https://github.com/mne-tools/mne-cpp/blob/main/doc/website/docusaurus.config.ts) — site version
5. Doxygen passes with **zero warnings** for new/changed code.
6. Website builds without broken links.

## Cut the release

1. Run **Release Candidate** (`release-candidate.yml`, *Run workflow* on
   `staging`). It is GO only when the Staging run of that commit is green,
   `scripts/release/preflight.py` passes, every dashboard criterion is met
   (`generate_quality_report.py --gates`), the signing credentials are set, the
   SDK packages (consumption matrix, vcpkg, conda) build and are consumed and
   the evidence bundle verifies. To check the signing chains beforehand, run
   **Signing Check** (`signing-check.yml`). Approve the `release` environment; the bundle
   stays attached to the run for 90 days.
2. Release exactly the approved commit `<SHA>`; `main.yml` refuses a tag whose
   commit has no successful candidate run:

```bash
python3 scripts/release/preflight.py --commit <SHA> --remote origin
git checkout main
git pull --ff-only origin main
git merge --ff-only <SHA>
git push origin main
git tag -a vX.Y.Z -m "Release vX.Y.Z — <codename>" <SHA>
git push origin vX.Y.Z
```

## Rerun and recovery

Every release step can be rerun: assets are uploaded with `--clobber`, the
evidence job rewrites `SHA256SUMS`, `release-evidence.json` and its section of
the release notes in place, and the website deploy replaces the site.

| Situation | Action |
|-----------|--------|
| A platform/installer job failed | *Re-run failed jobs* on the tag's `main.yml` run, then re-run `ReleaseEvidence` and `VerifyRelease`. |
| MNE Launcher's channel is missing or old | Re-run the `Launcher` job of the tag's `main.yml` run (it uploads the components with `--clobber` and publishes a manifest with a new serial), then `ReleaseEvidence` and `VerifyRelease`. |
| An asset is missing or corrupt on the release page | Re-run the job that uploads it; `VerifyRelease` fails until `SHA256SUMS` and the asset agree. |
| Website deploy failed | Re-run the `Website` job; nothing else depends on it. |
| `dev_build` is broken or deleted | Run `staging.yml` manually; it recreates the pre-release once every Build & Test configuration compiled. |
| A published release must be checked again | Run **Release** (`main.yml`) manually with the task `verify` and the tag. |
| The wiki is out of date | Run **Release** (`main.yml`) manually with the task `wiki`. |
| A wrong commit was tagged | Do not move the tag. Fix forward with `vX.Y.(Z+1)`; deleting a published tag needs the maintainers' explicit approval because downstream mirrors and Zenodo have already archived it. |

Recovery never needs credentials on a local machine: signing, notarization
and uploads run only in CI from repository secrets.

## What CI does on a `v*` tag (automatic)

| Workflow file | Output |
|---------------|--------|
| [`main.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/main.yml) | Orchestrator — creates the GitHub Release, calls the workflows below, builds the WebAssembly pages and the stable website (`_reusable-browser-docs.yml`), deploys the website and API docs, syncs the wiki, publishes checksums and verifies the release |
| [`_reusable-release-linux.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/_reusable-release-linux.yml) | Linux dynamic + static `.tar.gz` |
| [`_reusable-release-macos.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/_reusable-release-macos.yml) | macOS dynamic + static `.tar.gz` |
| [`_reusable-release-windows.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/_reusable-release-windows.yml) | Windows dynamic + static `.zip` |
| [`_reusable-release-installer.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/_reusable-release-installer.yml) | QtIFW cross-platform installers |
| [`_reusable-release-sdk.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/_reusable-release-sdk.yml) | `mnecpp-X.Y.Z-sdk-<plat>.tar.gz` (CMake `find_package`) |
| [`_reusable-release-launcher.yml`](https://github.com/mne-tools/mne-cpp/blob/main/.github/workflows/_reusable-release-launcher.yml) | MNE Launcher's channels `stable` and `beta` (a pre-release tag: `beta` only; staging publishes `nightly`): the components `component-*.tar.gz` on the release, the signed `manifest.json` on https://mne-cpp.github.io/launcher/<channel>/ |

### MNE Launcher's channels

A launcher installs from `https://mne-cpp.github.io/launcher/<channel>/manifest.json`, signed by the release key whose
public key is pinned in `mne_engine` (`kPinnedKeys`). `scripts/release/launcher_channel.py` cuts the dynamic archives
of the three platforms into the components, signs the manifests and checks a published channel the way a launcher
reads it. It needs, once:

1. The repository **`mne-cpp/launcher`** with a `main` branch and GitHub Pages serving `main` from `/` (it then
   answers at https://mne-cpp.github.io/launcher/). The workflow replaces its content with one commit per publication.
2. The secret **`MNE_LAUNCHER_SIGNING_KEY`** of `mne-tools/mne-cpp`: the 64 hex digits of the release key (key id
   `322b33761c474266`). A tag without it fails the `Launcher` job; staging cuts the nightly channel and warns.
3. **`GH_PAT`** with write access to `mne-cpp/launcher` (as for `mne-cpp/wasm`).

Check a channel at any time with `python3 scripts/release/launcher_channel.py verify --channel stable --check-archives`;
`VerifyRelease` runs it for the tag's channel.

## Code signing

Tagged releases are signed or they fail, unless a platform is opted out below.
The macOS `staging` builds (`dev_build`) are signed and notarized too; the
Windows dev builds stay unsigned. `release-evidence.json` and the release notes record the status of
every artifact, and `SHA256SUMS` covers all of them.

**Windows (Authenticode via [SignPath Foundation](https://signpath.org)).**
The [`signpath-sign`](https://github.com/mne-tools/mne-cpp/blob/main/.github/actions/signpath-sign/action.yml)
action submits the deployment `.zip` files and the installer `.exe` to the
SignPath project `mne-cpp` (signing policy `release-signing`) and verifies
every signed file with `signtool verify /pa /all /tw`. Repository settings:

| Kind | Name | Value |
|------|------|-------|
| Secret | `SIGNPATH_API_TOKEN` | API token of a submitter in the SignPath project |
| Variable | `SIGNPATH_ORGANIZATION_ID` | SignPath organization ID |

The two artifact configurations (files are uploaded unwrapped) are kept in the
repository and must be pasted unchanged into SignPath:

| SignPath slug | Repository file | Signs |
|---|---|---|
| `windows-archive` | [`.signpath/artifact-configurations/windows-archive.xml`](https://github.com/mne-tools/mne-cpp/blob/main/.signpath/artifact-configurations/windows-archive.xml) | `mne_*.exe`, `mne_*.dll` and `mne_*_plugins/*.dll` inside the deployment `.zip` files; Qt and other third-party DLLs are not signed |
| `windows-installer` | [`.signpath/artifact-configurations/windows-installer.xml`](https://github.com/mne-tools/mne-cpp/blob/main/.signpath/artifact-configurations/windows-installer.xml) | the Qt Installer Framework `.exe` itself |

Both restrict every signed file to `product-name="MNE-CPP"` and
`product-version="${version}"`, as the SignPath Foundation requires. The action
passes `version` (from `src/CMakeLists.txt`) with each request and first runs
`scripts/release/pe_metadata.py check` against the same XML, so a binary without
the version resource of
[`cmake/mne_version_info.rc.in`](https://github.com/mne-tools/mne-cpp/blob/main/cmake/mne_version_info.rc.in)
fails the build with its name. The installer template `installerbase.exe` gets
that resource from `pe_metadata.py stamp` before `binarycreator` runs.

**macOS (Developer ID, paid Apple Developer Program).** The apps, tools and
libraries of the dynamic build, the `.dmg` images and the QtIFW installer are
signed with the hardened runtime, notarized with `notarytool`, stapled and
verified before upload; see [MacOS-Code-Signing.md](MacOS-Code-Signing.md) for the
pipeline, the three operating modes and the secrets (`APPLE_APPLICATION_CERT_BASE64`,
`APPLE_APPLICATION_CERT_PASSWORD`, `APPLE_ID`, `APPLE_ID_PASSWORD`, `APPLE_TEAM_ID`).
The `.tar.gz` archives contain the notarized code and are covered by `SHA256SUMS`.

To release without an Apple Developer ID, set the repository variable
`MACOS_SIGNING` to `unavailable`. The macOS builds are then only ad-hoc signed,
the release candidate no longer asks for the Apple secrets, the release notes
mark both `.dmg` images as unsigned and explain how to open them, and the
release verification requires exactly that. Delete the variable once the Apple
secrets are configured.

Likewise, to release before SignPath's release certificate is active, set
`WINDOWS_SIGNING` to `unavailable`. The Windows `.zip` and `.exe` assets are
then not submitted to SignPath, the release notes mark them as unsigned and
explain the SmartScreen warning, and the release verification requires exactly
that. Delete the variable once the `release-signing` policy is valid.

## Post-release

1. Verify all artifacts are attached to the release page.
1. Verify that a launcher finds the release: `python3 scripts/release/launcher_channel.py verify --channel stable --check-archives`.
2. Verify the website's "Latest version" banner updated
   (auto via Docusaurus `version` field).
3. Check Zenodo minted a new versioned DOI (concept DOI is `10.5281/zenodo.593102`).
4. Open the next release's task sheet (`doc/dev-notes/vX.Y.(Z+1)-requirements.md`).

## Patch releases

For `vX.Y.(Z+1)`:
1. Cherry-pick fixes from `staging` onto `main`.
2. Bump `CHANGELOG`, `CITATION.cff`, `README` badge.
3. Tag `vX.Y.(Z+1)` on `main`.
