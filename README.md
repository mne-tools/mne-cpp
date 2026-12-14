<p align="center">
  <a href="/resources/design/logos/MNE-CPP_Logo.svg"><img src="/resources/design/logos/MNE-CPP_Logo.svg" width="400" height="200" alt="MNE-CPP"></a>
</p>

<p align="center">
  <a href="https://github.com/mne-tools/mne-cpp/releases/latest"><img src="https://img.shields.io/badge/version-2.4.0-blue.svg" alt="Version 2.4.0"></a>&nbsp;
  <a href="https://github.com/mne-tools/mne-cpp/actions/workflows/main.yml"><img src="https://github.com/mne-tools/mne-cpp/actions/workflows/main.yml/badge.svg?branch=main" alt="Release"></a>&nbsp;
  <a href="https://github.com/mne-tools/mne-cpp/actions/workflows/staging.yml"><img src="https://github.com/mne-tools/mne-cpp/actions/workflows/staging.yml/badge.svg?branch=staging" alt="Staging"></a>
  <br>
  <a href="https://github.com/mne-tools/mne-cpp/actions/workflows/codeql.yml"><img src="https://github.com/mne-tools/mne-cpp/actions/workflows/codeql.yml/badge.svg" alt="CodeQL"></a>&nbsp;
  <a href="https://codecov.io/gh/mne-tools/mne-cpp/tree/staging"><img src="https://codecov.io/gh/mne-tools/mne-cpp/branch/staging/graph/badge.svg" alt="CodeCov"></a>&nbsp;
  <a href="https://gitter.im/mne-tools/mne-cpp?utm_source=badge&utm_medium=badge&utm_campaign=pr-badge&utm_content=badge"><img src="https://badges.gitter.im/mne-tools/mne-cpp.svg" alt="Gitter"></a>
</p>

-----------------

MNE-CPP is an open-source C++ framework for MEG and EEG, including intracranial recordings (sEEG and ECoG): acquisition,
preprocessing, source imaging and visualization, as libraries, applications and command-line tools that run on Linux,
macOS, Windows and in the browser. Documentation: [mne-cpp.github.io](https://mne-cpp.github.io/).

Scope and validation
--------------------

MNE-CPP implements the MEG and EEG analysis of [MNE](https://mne.tools) in C++. It is meant for two settings that a
Python environment serves less well: processing during an acquisition, with a latency bound per data block, and
standalone applications that run without Python, on a desktop, in a web browser or on embedded hardware.

Results are checked against MNE-Python. Wherever a computation has an MNE-Python counterpart, the test suite compares
the two on the MNE sample data, both the values and where the results land: the dSPM estimate of the auditory response,
for example, peaks on the same cortical vertex, on the left superior temporal gyrus, in both. A generated
[parity matrix](https://mne-cpp.github.io/docs/development/parity-matrix) tracks the 913 public MNE-Python functions in
scope; 223 of them (24 %) are reproduced and tested today, preprocessing more than half.

What it covers today:

- **Acquisition** from MEG and EEG systems (MEGIN, BabyMEG, BrainAmp, eego, g.USBamp, TMSi, Natus, FieldTrip buffer, LSL,
  BrainFlow), with averaging, noise covariance, head position and source estimates computed during the recording.
- **Source imaging** from the subject's MRI to the cortex: source spaces and BEM, head-to-MRI coregistration, forward
  model, noise covariance, MNE, dSPM, sLORETA and eLORETA, beamformers, dipole fitting, morphing to a template brain.
- **Preprocessing**: filtering, Maxwell filtering, SSP, ICA, bad-channel detection.
- Six applications and a launcher on one application frame, 80+ command-line tools and 23 libraries. Every action of
  an application is a command that scripts and AI agents can call (MCP).

Where it is going: models trained on large collections of brain recordings now map neural activity to representations
of perception and language. MNE-CPP is being extended to run such brain foundation models natively, through ONNX
Runtime, next to the biophysical source models and during an acquisition, so that an experiment can adapt to the
activity it measures, and so that decoding results can be compared with established methods on the same data. The
models are validated against their reference implementations like every other method.

Contributions of data formats, devices, methods and validation data are welcome: see [CONTRIBUTING](CONTRIBUTING.md).

Try it now
----------

No install required — runs entirely in your browser via WebAssembly. **Your data stays on your machine.**

| | Application | Description | Release | Nightly |
|---|---|---|---|---|
| <a href="https://mne-cpp.github.io/wasm/mne_browse.html"><img src="src/apps/mne_browse/Resources/Images/ApplicationIcons/icon_browse_64x64.png" width="32" height="32" alt="MNE Browse"></a> | **MNE Browse** | Raw data: bad channels, filtering, events, SSP, averaging, covariance | [**Open**](https://mne-cpp.github.io/wasm/mne_browse.html) | [**Open**](https://mne-cpp.github.io/wasm/dev/mne_browse.html) |
| <a href="https://mne-cpp.github.io/wasm/mne_analyze.html"><img src="src/apps/mne_analyze/app/resources/images/appIcons/icon_mne-analyze_64x64.png" width="32" height="32" alt="MNE Analyze"></a> | **MNE Analyze** | Source analysis along the MNE cookbook, from the MRI to dSPM on the cortex | [**Open**](https://mne-cpp.github.io/wasm/mne_analyze.html) | [**Open**](https://mne-cpp.github.io/wasm/dev/mne_analyze.html) |
| <a href="https://mne-cpp.github.io/wasm/mne_anonymize_gui.html"><img src="src/apps/mne_anonymize/app/resources/images/appIcons/icon_mne_anonymize_64x64.png" width="32" height="32" alt="MNE Anonymize"></a> | **MNE Anonymize** | Removing personal information from FIFF files | [**Open**](https://mne-cpp.github.io/wasm/mne_anonymize_gui.html) | [**Open**](https://mne-cpp.github.io/wasm/dev/mne_anonymize_gui.html) |

Applications
------------

| Application | Description |
|---|---|
| **MNE Browse** | Raw data browsing: bad channels, filtering, events and annotations, SSP, averaging and the noise covariance, each equal to MNE-Python |
| **MNE Scan** | Real-time acquisition and processing of MEG, EEG, fNIRS and imaging streams, as a service with a window, headless or driven by agents — MEGIN, BabyMEG, BrainAmp, eego, g.USBamp, TMSi, Natus, BrainFlow, LSL, FieldTrip buffer |
| **MNE Analyze** | Source analysis along the MNE cookbook (the anatomy, the coregistration of head and MRI, forward solution, covariance, inverse, source estimates on the cortex and the MRI, labels, morphing, movies, dipole fitting) and an inspector of every file MNE reads, each step equal to MNE-Python; replaces MNE Analyze 2.x, MNE Align and the window of `mne_dipole_fit` |
| **MNE Inspect** | The quick viewer beside MNE Analyze: every file MNE reads at once in the view that suits it, read-only, handed over to MNE Analyze or MNE Browse |
| **MNE Anonymize** | Removing personal information from FIFF files, in a window, on the command line and by agents |
| **MNE Digitize** | Digitizing a head before a measurement with a Polhemus Fastrak: fiducials, HPI coils, EEG electrodes and head shape, saved as `-dig.fif` and BIDS |

MNE Analyze Studio is retired in 3.0: its agent workflows move to the command registry, MNA pipelines and the MCP gateway of the [engine](https://mne-cpp.github.io/docs/development/automation-architecture). The [migration notes](https://mne-cpp.github.io/docs/manual/mne-analyze-migration) say where every feature of MNE Analyze 2.x, MNE Inspect 2.x, MNE Align and the window of `mne_dipole_fit` went; dipole fitting in scripts stays with the command-line tool `mne_dipole_fit`.

80+ [command-line tools](https://mne-cpp.github.io/docs/manual/tools-overview) for BEM models, forward/inverse computation, data conversion, anonymization, acquisition and streaming — most of them C++ ports of the original [MNE-C](http://www.nmr.mgh.harvard.edu/martinos/userInfo/data/MNE_register/index.php) utilities.

Libraries
---------

MNE-CPP consists of 23 libraries in layers, described on the [Library Architecture](https://mne-cpp.github.io/docs/development/library-architecture) page. A library's name is its CMake component, its target and its include path: `find_package(MNE-CPP COMPONENTS io dsp)`, `MNE-CPP::io`, `#include <mne/io/io.h>`.

| Area | Library | Contents, in MNE-Python terms |
|---|---|---|
| Foundation | `base` | Errors, logging, JSON, CBOR and XML, threads, paths, command line (`mne.utils`) |
| | `math` | Linear algebra, numerics, geometry |
| | `network` | TCP and UDP; the engine's control channel |
| | `pybridge` | Running Python and exchanging arrays with it |
| Data model and formats | `core` | The data model: `Raw`, `Epochs`, `Evoked`, `Info`, `Covariance`, `Annotations`, `Transform`, projections |
| | `io` | The data model at rest: FIFF, EDF, BrainVision, BIDS (`mne.io`, MNE-BIDS) |
| | `channels` | Layouts, montages (`DigMontage`), channel selections and derivations; sEEG and ECoG implantations (`mne.channels`) |
| | `fs` | FreeSurfer surfaces, labels and annotations |
| | `mri` | MRI volumes and voxel geometry |
| Acquisition | `acq` | The data model in motion: devices and live streams in both directions, incl. LSL (MNE-LSL) |
| | `acq_fiff` | Recording to FIFF and BIDS, FIFF replay |
| Analysis | `dsp` | Filtering, artefacts, ICA, xDAWN, SSS/tSSS, spectra and time–frequency (`mne.filter`, `mne.preprocessing`, `mne.time_frequency`) |
| | `fwd` | `Forward`, `SourceSpaces`, BEM (`mne.forward`, `mne.bem`) |
| | `inv` | `InverseOperator` (MNE, dSPM, sLORETA, eLORETA), LCMV/DICS beamformers, MxNE, RAP-MUSIC, dipole fit, HPI, source estimates (`mne.minimum_norm`, `mne.beamformer`, `mne.inverse_sparse`) |
| | `connectivity` | Coherence, PLV, PLI, wPLI, Granger causality, DTF, PDC (MNE-Connectivity) |
| | `stats` | t-tests, F-tests, cluster permutation tests, covariance estimators (`mne.stats`) |
| | `ml` | Model interface, tensors, training; CSP, SPoC, SSD (`mne.decoding`) |
| | `ml_onnx` | ONNX Runtime backend of `ml` |
| Engine and projects | `mna` | MNA projects: subjects, sessions, recordings, pipeline graphs |
| | `engine` | Runs pipelines and live streams: executor, operation registry, stream nodes (`EvokedStream`, `CovarianceStream`), control channel |
| Visualization | `viz` | Figures, views and GPU frames without a GUI toolkit; HTML reports (`mne.viz`, `mne.Report`) |
| | `viz_qt` | Qt backend of `viz`: windows, plots and the 3D brain view (Metal, Vulkan, D3D, OpenGL through QRhi) |
| | `viz_sdl` | SDL3 backend of `viz` |

The libraries need only [Eigen](http://eigen.tuxfamily.org/), zlib (the system's, or built by the build) and the C++ standard library; the interface of `acq` is standard C++ only. [Qt](https://www.qt.io/) is needed only by `viz_qt` and the windows of the applications; the command-line tools build without it. The optional backends bring their own dependency: ONNX Runtime for `ml_onnx`, SDL3 for `viz_sdl`. See the [API documentation](https://mne-cpp.github.io/docs/api/) and the [examples](https://mne-cpp.github.io/docs/examples/).

Development
-----------

### Build from source

```bash
# Linux / macOS
git clone --recursive https://github.com/mne-tools/mne-cpp.git && cd mne-cpp
./init.sh && cmake --build build/developer-dynamic --parallel
```

```bash
# Windows
git clone --recursive https://github.com/mne-tools/mne-cpp.git && cd mne-cpp
.\init.bat
cmake --build build\developer-dynamic --parallel
```

`init` downloads Qt and Eigen into `src/3rdparty/`, then configures CMake. Run `./init.sh --help` for all options (linkage, build type, custom Qt path, etc.).

### Requirements

[CMake](https://cmake.org/download/) ≥ 3.21 and a C++23 compiler:

| Platform | Compiler |
|----------|----------|
| Windows  | [MSVC](https://visualstudio.microsoft.com/vs/) 2022+ |
| Linux    | [GCC](https://gcc.gnu.org/releases.html) ≥ 13 |
| macOS    | [Xcode](https://developer.apple.com/xcode/) ≥ 16 |

For the full build guide see the [documentation](https://mne-cpp.github.io/docs/development/buildguide-cmake).

### Contributing

If you want to contribute to MNE-CPP you can find all the information you need [here](https://mne-cpp.github.io/docs/development/contribute).

Releases
--------

Pre-built binaries for Windows, macOS, and Linux are available on the [download page](https://mne-cpp.github.io/download).

### Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

Windows release binaries are built by GitHub Actions from this repository and submitted to SignPath for Authenticode signing; no request is signed without the manual approval of the signing approver. Team roles, the privacy statement and the current signing status are in the [Code signing policy](https://mne-cpp.github.io/code-signing-policy/).

Contact
-------

A list of contact persons can be found [here](https://mne-cpp.github.io/docs/overview#contact).

License
-------

MNE-CPP is licensed under the [BSD-3-Clause license](LICENSE).
