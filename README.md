<p align="center">
  <a href="https://mne-cpp.github.io/">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="doc/website/static/img/logo-dark.svg">
      <img src="resources/design/logos/MNE-CPP_Logo.svg" width="290" alt="MNE-CPP">
    </picture>
  </a>
</p>

<p align="center"><strong>Real-time brain imaging in C++</strong></p>

<p align="center">
  <a href="https://mne-cpp.github.io/download/">Download</a> ·
  <a href="https://mne-cpp.github.io/dev/docs/get-started/">Get started</a> ·
  <a href="https://mne-cpp.github.io/dev/docs/examples/">Examples</a> ·
  <a href="https://mne-cpp.github.io/dev/docs/api/">C++ API</a>
</p>

**What happens in the first 100 milliseconds after a sound?** MNE-CPP lets you follow MEG and EEG signals as they arrive, isolate a response across trials and estimate where it arises in the brain.

[![MNE Analyze showing an auditory response on the left cortex alongside MRI slices and MEG traces](doc/readme/analyze.png)](https://mne-cpp.github.io/dev/docs/manual/analyze/)

*In this sample recording, the estimated auditory response peaks in the left superior temporal gyrus at 99.9 ms. [Follow the analysis →](https://mne-cpp.github.io/dev/docs/manual/analyze/)*

MNE-CPP is an open-source C++ framework for **real-time and offline brain imaging**. Record an experiment, study how brain regions interact or build a brain–computer interface. The same libraries power the desktop apps and support MEG, EEG, intracranial recordings (sEEG and ECoG), fNIRS and real-time fMRI.

## Try it now

Try these experimental WebAssembly apps without installing software or uploading files. Choose **Release** for a published build or **Nightly** for the latest changes.

| Application | What you can do | Release | Nightly |
|:---|:---|:---:|:---:|
| [**MNE Browse**](https://mne-cpp.github.io/dev/docs/manual/browse-raw/) | Review signals and mark artifacts | [Open](https://mne-cpp.github.io/wasm/mne_browse.html) | [Open](https://mne-cpp.github.io/wasm/dev/mne_browse.html) |
| [**MNE Analyze**](https://mne-cpp.github.io/dev/docs/manual/analyze/) | Map brain activity onto anatomy | [Open](https://mne-cpp.github.io/wasm/mne_analyze.html) | [Open](https://mne-cpp.github.io/wasm/dev/mne_analyze.html) |
| [**MNE Inspect**](https://mne-cpp.github.io/dev/docs/manual/inspect/) | View cortical surfaces in 3D | [Open](https://mne-cpp.github.io/wasm/mne_inspect.html) | — |
| [**MNE Anonymize**](https://mne-cpp.github.io/dev/docs/manual/anonymize/) | Remove personal details from FIFF files | — | [Open](https://mne-cpp.github.io/wasm/dev/mne_anonymize_gui.html) |

On the desktop, [**MNE Inspect**](https://mne-cpp.github.io/dev/docs/manual/inspect/#library) lets you preview BIDS datasets and compare recordings side by side. [**MNE Scan**](https://mne-cpp.github.io/dev/docs/manual/scan/) streams live signals or replays a recording without an amplifier.

[All applications](https://mne-cpp.github.io/dev/docs/overview/#applications) · [Browser guide](https://mne-cpp.github.io/dev/docs/manual/online/) · [Moving from 2.x](https://mne-cpp.github.io/dev/docs/manual/mne-analyze-migration/)

## Explore the examples

| [Detect a P300](src/examples/ex_acq_oddball/main.cpp) | [Locate a response](src/examples/ex_plot_source_estimate/main.cpp) | [Map connectivity](src/examples/ex_connectivity/main.cpp) |
|:---:|:---:|:---:|
| [![EEG responses to rare and frequent tones](doc/readme/oddball.png)](src/examples/ex_acq_oddball/main.cpp) | [![Estimated activity on both cortical hemispheres](doc/readme/sources.png)](src/examples/ex_plot_source_estimate/main.cpp) | [![Connectivity network and its matrix](doc/readme/connectivity.png)](src/examples/ex_connectivity/main.cpp) |
| Compare rare and frequent tones in simulated EEG. | Plot a cortical source estimate at its peak. | Visualize imaginary coherence from 7 to 13 Hz. |

<p align="center">
  <a href="https://mne-cpp.github.io/dev/docs/examples/"><strong>Explore the full example gallery →</strong></a> ·
  <a href="src/examples/">Browse the C++ examples</a>
</p>

## Build with MNE-CPP

Automate an analysis with [command-line tools](https://mne-cpp.github.io/dev/docs/manual/tools-overview/) or explore brain foundation models with the [Universal Brain Model encoder](src/examples/ex_ubm_encoder/main.cpp).

To add file I/O and signal processing to your app, install the [C++ SDK](https://mne-cpp.github.io/dev/docs/sdk/) and link the [libraries](https://mne-cpp.github.io/dev/docs/development/library-architecture/) to your CMake target:

```cmake
find_package(MNE-CPP REQUIRED COMPONENTS io dsp)
target_link_libraries(my_app PRIVATE MNE-CPP::io MNE-CPP::dsp)
```

<details>
<summary><strong>Build the development branch from source</strong></summary>

Use CMake 3.21+ and C++23 with native `std::mdspan`: GCC 16.1+, Clang 18+ with libc++, Apple Clang 16+ or MSVC 19.39+. See the [build guide](doc/website/docs/development/buildguide-cmake.mdx) for platform setup and optional backends.

**Linux and macOS**

```bash
git clone --recursive https://github.com/mne-tools/mne-cpp.git
cd mne-cpp
./init.sh
cmake --build build/developer-dynamic --parallel 2
```

**Windows**

```powershell
git clone --recursive https://github.com/mne-tools/mne-cpp.git
cd mne-cpp
.\init.bat
cmake --build build\developer-dynamic --parallel 2
```

</details>

## Contribute

Bring a recording format, device driver or research question. Start with the [contribution guide](CONTRIBUTING.md), [compare methods with MNE-Python](https://mne-cpp.github.io/dev/docs/development/parity-matrix/) or [contact the team](https://mne-cpp.github.io/docs/overview#contact).

<p align="center">
  <a href="https://github.com/mne-tools/mne-cpp/releases/latest"><img src="https://img.shields.io/badge/version-2.4.0-blue.svg" alt="Latest release: 2.4.0"></a>&nbsp;
  <a href="https://github.com/mne-tools/mne-cpp/actions/workflows/main.yml"><img src="https://github.com/mne-tools/mne-cpp/actions/workflows/main.yml/badge.svg" alt="Release"></a>&nbsp;
  <a href="https://github.com/mne-tools/mne-cpp/actions/workflows/staging.yml"><img src="https://github.com/mne-tools/mne-cpp/actions/workflows/staging.yml/badge.svg?branch=staging" alt="Staging"></a>
  <br>
  <a href="https://github.com/mne-tools/mne-cpp/actions/workflows/static-analysis.yml"><img src="https://github.com/mne-tools/mne-cpp/actions/workflows/static-analysis.yml/badge.svg" alt="Static Analysis"></a>&nbsp;
  <a href="https://codecov.io/gh/mne-tools/mne-cpp/tree/staging"><img src="https://codecov.io/gh/mne-tools/mne-cpp/branch/staging/graph/badge.svg" alt="Codecov"></a>&nbsp;
  <a href="https://gitter.im/mne-tools/mne-cpp?utm_source=badge&utm_medium=badge&utm_campaign=pr-badge&utm_content=badge"><img src="https://badges.gitter.im/mne-tools/mne-cpp.svg" alt="Gitter"></a>
</p>

## License and code signing

MNE-CPP is distributed under the [BSD 3-Clause License](LICENSE).

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).
GitHub Actions builds Windows releases from this repository. Each signing request requires manual approval. See the [code signing policy](https://mne-cpp.github.io/code-signing-policy/) for roles, privacy and signing status.
