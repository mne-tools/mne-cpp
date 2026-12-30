# Changelog

All notable changes to MNE-CPP will be documented in this file.

## [Unreleased]

- Reuse a dSPM recipe with a new recording, matching forward solution and optional independent
  covariance. The new history records the actual inputs; fixed replay still checks the original files.
- EEG scalp projection no longer applies the head-to-MRI transform twice to MRI-frame electrodes.
- Scan can fit a frozen UBM calibration on a native 200 Hz training prefix without reading held-out values.
- Streaming rank updates use native matrix and vector views with caller-owned scratch space.

- Analyze can export complete raw MEG batch selections with `--derivatives`. It preserves source
  references, recipe settings and digests, and updates event sample indices on the new clock.
- BIDS export identifies Neuromag FIFF coordinates from MEG coils, not the EEG digitizer frame.
- Fixed aliasing when both terms of a reduced resampling ratio exceed one. Single-channel resampling
  now accepts a sample span. Filter frequency and impulse responses use native vectors.
- ERP window boundaries now round half-sample ties to even, matching MNE-Python.
- Scan withdraws a UBM decision as soon as a new channel layout reaches committed samples, even if
  the reader is still processing older blocks.
- Analyze scores held-out image retrieval rankings and rejects training images in the candidate set.
  The operation evaluates supplied scores; it does not train a decoder.

- Analyze now rejects a cached BIDS result when the saved processing steps disagree with the recipe
  or no longer connect the recording to the output, even if both FIFF files are unchanged.

- Analyze batches support opt-in parallel recordings via **Parallel jobs** or `--jobs`. The default
  remains one recording at a time. Report order and resume checks do not depend on the worker count.

- `mne_analyze batch` runs the Workspace BIDS recipe from a terminal, prints one JSON status and
  exits nonzero on partial failures. Rerun with the same output folder to resume verified results.

- CSP and SPoC preserve calibrated power z-scores when converting sensor units, including from
  picotesla to tesla. Missing or invalid normalization statistics now cause an explicit error.

- Each completed Analyze batch now produces a linked HTML group summary and one page per selected
  subject. Resuming a subset preserves earlier reports.
- Analyze can apply a recording recipe to selected FIFF runs in a BIDS dataset. Resume checks each
  result against the original recipe, recording and output digests. A failed run does not stop the others.
- Scan status now reports UBM availability, original sample indices and host timings separately.
  A discontinuity or failed inference withdraws the previous decision.
- `EvokedSet::checkArtifacts` borrows a native channel-by-sample view. Empty sample windows and
  channel metadata mismatches now produce a rejection reason.

- Zero-mean covariance model selection now scores the actual held-out observations instead of
  subtracting their own mean, which erased singleton validation folds.
- Bad-channel detection uses native matrix views and computes each neighboring correlation once.
  Equal-power channels no longer appear noisy just because their samples add up in a different order.
- Scan distinguishes UBM context lookahead and extra samples delivered in a block from host queue
  wait and inference duration. Explicit reader losses are counted separately from dropped windows.

- Analyze Workspace can save a recording recipe and apply it to another FIFF recording. The new
  history records the actual input digest; fixed replay scripts still require the original data.
- Analyze can compare raw and filter-bank SSVEP decisions on the same EEG samples. Subband
  correlations, padding and weights are available alongside the combined score.
- Analyze workflow steps can bind earlier file IDs, including completed job results. The new journey
  replays a script and compares 100 and 200 Hz averages without assuming what else is open.
- `iir_filter_data` now filters a native matrix view in place and reuses one padding buffer across
  channels. Copy the samples first if you also need the unfiltered recording.

- Analyze History can edit averaging and noise windows, inverse weighting and dSPM SNR. Inverse-only
  edits reuse verified epoch products; an SNR edit also reuses the inverse. Scripts preserve the SNR.
- Analyze Workspace now scores offline SSVEP windows and fits a speech-envelope decoder on aligned
  sensor blocks. The new workflow checks numeric scores, original timing and abstention without hardware.
- Stimulus artifact repair now borrows native sample and event matrices, validates all selected windows
  before modifying data and avoids allocating temporary channel lists and tapers.

- Explore speech envelope reconstruction with simulated EEG in `ex_speech_envelope` and decode visual
  stimulation side on MNE sample MEG in `ex_visual_field`. The latter includes a stimulus-order control
  that nearly matches the neural classifier. G21 tracks ten distinct speech and vision qualifications.

- Analyze can overlay a single channel from two evoked branches at their original sampling rates.
  The History panel and `analyze.history.compare` use the same stimulus-relative clock and SI values.
- Dipole fitting now recomputes the noise weighting from the single-trial covariance when changing
  the channel mask or average count. A failed selection preserves the previous whitener.
- `read_xfm` returns 16 column-major doubles with the translation in millimetres, without an Eigen include.
- Scan sessions can opt into a native 200 Hz UBM observer. Stopping or restarting clears the decision;
  the observer skips the training interval even when it ends partway through an input block.

### BCI and automation

- Try synthetic EEG alpha feedback with `scan_alpha.mna` or compare frozen and adaptive P300
  thresholds under simulated drift in `ex_bci_p300`. New workflows check score withdrawal after
  stopping, held-out probe decisions, embedding ranking and reversible prediction annotations.

### Universal Brain Model

- Scan's native 200 Hz acquisition reader can feed a bounded UBM worker. It reports dropped windows,
  discontinuities and processing latency separately from six seconds of lookahead. This internal path
  requires a matching native-rate probe, not the existing offline Analyze probe.

- Browse can rank locally extracted windows directly. Pass `query_sample` to `browse.ubm.extract`
  to return matches, sample times and model provenance without transferring embedding arrays.

- `browse.ubm.extract` computes embeddings for offline similarity search using a local ONNX encoder
  and Analyze's frozen training calibration. It preserves the original sample clock and rejects incomplete
  windows, repeated encoder contexts and held-out data crossing BAD or EDGE annotations.

- MNE Launcher can review and download Meta FAIR's latest UBM checkpoint for each size. The window and `mne_launcher ubm` require personal licence confirmation and verify both files at one immutable revision. Pretrained files stay outside the application packages.
- MNE Scan can replay a frozen Analyze probe on held-out embeddings. MNE Browse imports predicted labels at their original samples with model attribution, undo and redo. Offline classifier timings do not include encoding or acquisition.

### Scientific results and command-line tools

- DSP peak detection accepts native sample views. Prominences use native vector storage, and EOG
  detection no longer copies the signal after the requested start time.
- Filtering source spaces now checks every coordinate frame before changing the selection, keeps
  active vertices and cortical patches aligned, and handles missing neighbours on volume boundaries.
- For MEG coils in MRI coordinates, the BEM solver now transforms the primary field's dipole and
  derivative directions into the coil frame. With a head-to-MRI transform, gradients refer to head axes.
- FIFF, EEGLAB and BIDS epoch readers now return native `Matrix<int>` event triples and
  `Vector<double>` sample times in seconds relative to each event.
- The native HDF5 reader handles short and paged extensible arrays, including channel windows
  that span allocated and unwritten chunks.

- `annotations_from_events` now takes a native column-major event view. `events_from_annotations`
  returns a native integer matrix and rounds half-sample ties to even on the recording's sample grid.
- FIFF streams respect the selected byte order for both complete and split tag reads. Raw data writes
  preserve SI calibration when retaining channel ranges, and sample times use double precision.
- Analyze's **Workspace** tab offers operations from the command registry alongside **Cookbook**,
  with the same open files and undo history. **History** lets you edit, bypass and reorder filter and
  resampling steps on a new branch.
- Analyze can export a recording branch or a recomputed dSPM graph to JSON and replay it in a new
  session without intermediate files. Replay checks the original inputs and software version, preserves
  bypassed steps and reuses independent noise covariances.

- Minimum-norm estimates and SNR predictions now use inverse-operator channel order even when a recording
  is reordered. Failed setup no longer leaves the previous kernel active.
- EDF and BDF readers use complete records for timing and preserve trigger codes across calibration.
- Overlap-add filtering keeps the last FIFF sample and aligns reverse blocks. Filtered averages retain
  complete epochs at recording boundaries and apply artifact thresholds to the selected channels.
- Analyze can bypass, re-enable and reorder filtering and resampling on a new branch, including through
  dSPM. Bypassed operations keep their settings and leave the samples unchanged. Moving a filter checks
  its frequency limits at the new position.

- `analyze.history.recompute` edits a shared recording branch once, updates the evoked average, noise
  covariance and inverse, and displays the new dSPM peak. Undo restores the earlier results without
  deleting files. The branch records its input hashes and typed dependencies in the project.

- MNE Analyze can decode EEG or MEG events from a raw recording using a local ONNX Universal Brain Model encoder. `analyze.ubm.decode` separates training and evaluation before filtering, freezes the training calibration and exports a probe. Pretrained weights are not bundled.
- ICA now rejects duplicate channel picks and requests to whiten more components than the data rank permits.
  Infomax detects non-finite weight updates and requires an explicit learning rate for a single feature.
- `MATLABValue::matrixView()` borrows column-major values. `toMatrix()` now returns an independent
  `mne::Matrix<double>` instead of an Eigen matrix. EEGLAB keeps the previous recording if reopening fails.
- Forward-model selection now keeps the three position derivatives and their names with each selected gain column, including after projection onto cortical normals.
- CTF compensation factors use native vectors in channel-name order. FIFF matrix writes now pack bounded chunks instead of transposing a full matrix.

- Ledoit–Wolf and OAS covariance shrinkage now retain the same coefficients at MEG sensor scales as in normalized units.
- The F-distribution CDF keeps representable upper-tail differences at very large statistics and returns one at positive infinity.
- Changing trial retention no longer double-counts spectra in coherence. Switching phase metrics while adding a trial initializes each statistic independently.
- Streaming source estimation now refreshes the gain when a forward solution changes without changing shape, and refreshes channel picks when prepared with new input metadata. Explicit measurement info must match the input channel order.
- `TransformSet::headToMni` and `mniToTalairach` now take native N × 3 matrix views and return native matrices in metres. Invalid shapes or frame chains return zero rows.
- `mne_change_nave` rejects invalid counts and set indices instead of silently selecting zero. It and `mne_collect_transforms` now support `--json`. With `--mgh`, an unreadable Talairach transform stops the command before writing an incomplete chain.
- `mne_list_coil_def` finds the bundled coil definitions without `--coildef`.
- MNE Browse can rank supplied window embeddings by cosine similarity with `browse.ubm.search`. The command checks the recording and sampling clock, returns absolute samples and recording-relative times, and does not run a model or edit annotations.

### Recording, epoch selection and interactive performance

- Forward and inverse clustering reject source vertices outside the annotation. Unused atlas colours no
  longer count as empty regions. Regions with vertices but no sources still raise a placement warning.
- A pre-fitted streaming inverse now incorporates an observed covariance and updated forward solution
  before its first block, even when the channel names and number of sources have not changed.

- `mne_acq record` selects a writer by extension or `--format`. `RawWriter` and `write_raw()` support FIFF,
  BrainVision, EDF+, BDF+, XDF and SNIRF. `StreamRecorder` handles live data; `RecordingSession` writes a BIDS
  session with events mapped to each modality's samples. MNE Scan operators can select FIFF or a BIDS session.
- MNE Scan saves published averages and covariance at each run end, including when a replay ends while the service
  stays open. Scripts should read `result_files` from `observe.status` instead of assuming fixed output names.
- MNE Browse shares named conditions between averaging and epoch covariance, reports rejection reasons by channel
  and validates the baseline against the epoch samples. `EpochGroup::dropped` now holds a list of reasons per event.
  Filtered export and covariance use blocks of double-precision samples instead of a second complete recording.
- MNE Analyze loads raw preview samples on first use and reuses the brain scene when unrelated files change.

### For developers

**Breaking changes**

Library headers are included with an `mne/` prefix: `#include <mne/fiff/fiff_raw_data.h>`
instead of `#include <fiff/fiff_raw_data.h>`, which marks them as MNE-CPP headers
the way `Q` marks Qt's. The library sources moved from `src/libraries/<lib>` to
`src/libs/mne/<lib>`; `src/libs` is the include root, and installed headers land in
`include/mne/<lib>`. The library named `mne` keeps its name (`<mne/mne/...>`).
The other source directories follow suit: `src/applications` is `src/apps`,
`src/testframes` is `src/tests` and `src/external` is `src/3rdparty`, the one
place for third-party code (SOUP); `src/3rdparty/init.sh` downloads Qt, Eigen
and ONNX Runtime there.

All libraries share one namespace, `mne`. The per-library namespaces are gone;
type names already carry their library prefix (`FiffInfo`, `BidsChannel`,
`MnaProject`), so the qualification only repeated it. The Qt-based display
libraries and the application libraries keep a namespace of their own. The
entries below still use the 2.x namespace names; translate them with this
table.

| Before | Now |
|---|---|
| `BASELIB`, `FIFFLIB`, `MNELIB`, `FWDLIB`, `INVLIB`, `DSPLIB`, `ACQLIB`, `BIDSLIB`, `IEEGLIB`, `MNALIB`, `FSLIB`, `MRILIB`, `MATHLIB`, `STSLIB`, `CONNECTIVITYLIB`, `DECODINGLIB`, `MLLIB`, `LSLLIB`, `COMLIB`, `CHANNELSLIB`, `PYBRIDGELIB`, `REPORTLIB` | `mne` |
| `DISPLIB`, `DISP3DLIB` | `mne::viz::qt` (library `mne_viz_qt`, see below) |
| `SURFACEKEYS` | `mne::viz::qt::surface_keys` |
| `ANSHAREDLIB` (MNE Analyze) | `mne::analyze` |
| `EVENTSLIB` (MNE Analyze events) | `mne::analyze::events` |
| `EVENTSINTERNAL` | `mne::analyze::events::detail` |
| `SCSHAREDLIB`, `SCMEASLIB`, `SCDISPLIB` (MNE Scan) | `mne::scan` |
| `using namespace FIFFLIB; using namespace MNELIB; ...` | `using namespace mne;` |
| `FIFFLIB::buildDateTime()`, `buildHash()`, `buildHashLong()` and the same three in every other library | `mne::buildDateTime()`, `buildHash()`, `buildHashLong()` from `base/base_global.h` only; all libraries are built from one commit |
| `ACQLIB::buildDateTime()`, `buildHash()`, `buildHashLong()` | `mne::acq_build_date_time()`, `acq_build_hash()`, `acq_build_hash_long()` |

Five libraries are renamed or merged into the 3.0 layout (T13.2), without
aliases or forwarding headers (`mne_pybridge` keeps its name):

| Before | Now |
|---|---|
| `mne_com`, `<mne/com/...>` | `mne_network`, `<mne/network/...>`; `SerialPort` moved to `mne_acq`, `<mne/acq/devices/serial_port.h>` |
| `mne_sts`, `<mne/sts/sts_*.h>`, `StsCovEstimators` | `mne_stats`, `<mne/stats/stats_*.h>`, `StatsCovEstimators` |
| `mne_decoding`, `<mne/decoding/...>` | part of `mne_ml`, `<mne/ml/decoding/...>` |
| `mne_ieeg`, `<mne/ieeg/...>`, `IeegImplantation::readBids()` | part of `mne_channels`, `<mne/channels/ieeg/...>`; `read_implantation_bids()` in `mne_bids`, `<mne/bids/bids_implantation.h>` |
| `mne_acq_devices`, `mne_acq_polhemus` | part of `mne_acq`; it links `mne_base` and `mne_network`, builds as C++23 like the rest, and registers its device sources when it loads |
| `ex_com`, `ex_sts_statistics` | `ex_network`, `ex_stats` |

The data model is a library of its own, `mne_core` (`<mne/core/...>`, T13.3): it
depends only on `mne_base`, `mne_math` and Eigen, so a program that processes
data links no file format. Its classes carry no `Fiff` prefix and no file I/O;
reading and writing FIFF are free functions named as in MNE-Python, in
`<mne/fiff/fiff_*_io.h>`. `Raw` reads its segments lazily through a
`RawSource`, which `read_raw_fif()` supplies (`FiffRawSource`); segments are
bit-identical to 2.x, and every FIFF and text writer of these classes is
pinned byte for byte by `test_fiff_rwr`.

| Before | Now |
|---|---|
| `FiffInfo`, `FiffInfoBase`, `FiffChInfo`, `FiffChPos`, `FiffNamedMatrix` in `<mne/fiff/...>` | `Info`, `InfoBase`, `ChannelInfo`, `ChannelPosition`, `NamedMatrix` in `<mne/core/...>`; the file id is `InfoId` |
| `FiffDigPoint`, `FiffDigPointSet`, `FiffDigitizerData`, `FiffDigMontage` | `DigPoint`, `DigPointSet`, `DigitizerData`, `DigMontage` |
| `FiffCoordTrans`, `FiffCoordTransSet` | `Transform`, `TransformSet`; `read_trans()`, `write_trans()` |
| `FiffProj`, `FiffCtfComp` | `Projection` (`compute_from_raw()`, `compute_from_evoked()`), `Compensation` |
| `FiffRawData raw(path)`, `FiffRawData::read()`, `raw.save(...)` | `Raw`; `read_raw_fif(path)`, `write_raw_fif(path, raw, ...)` |
| `FiffEvoked`, `FiffEpochs`, `FiffEpochData` | `Evoked`, `Epochs`, `EpochData`; `read_evoked()` |
| `FiffEvokedSet(path, ...)`, `::read()`, `.save()` | `EvokedSet`; `read_evokeds()`, `write_evokeds()` |
| `AverageCategory`, `AverageDescription`, `RejectionParams` in `fiff_evoked_set.h` | `<mne/core/average_description.h>` |
| `FiffCov(path)`, `::read()`, `.save()` | `Covariance`; `read_cov()`, `write_cov()` |
| `FiffEvents(path)`, `::read/read_fif/read_ascii`, `.write/write_fif/write_ascii` | `Events`; `read_events*()`, `write_events*()` |
| `FiffAnnotations`, `FiffAnnotation` | `Annotations`, `Annotation` |
| Channel kinds, coil types, units and coordinate frames in `fiff_constants.h` | the measurement vocabulary in `<mne/core/...>`, same `FIFFV_*` names and values |
| `mne::viz::Transform` | `mne::viz::Affine2D` |

The FIFF library becomes `mne_io` (`<mne/io/io.h>`, component `io`, T13.3), the
file formats of the data model as in `mne.io`: FIFF in `io/fiff`, and the EDF/BDF
and BrainVision readers, which move out of `bids/readers`, in `io/edf` and
`io/brainvision` behind one `RawReader` interface. `read_raw()` picks the reader
from the file name; `read_raw_fif()`, `read_raw_edf()`, `read_raw_bdf()` and
`read_raw_brainvision()` return a `Raw` that reads its segments on demand, and
`read_info()` reads only the measurement info of a FIFF file
(`test_io_read_raw`, against MNE-Python 1.11). `mne_bids` reads through `mne_io`.

| Before | Now |
|---|---|
| `mne_fiff`, `MNE-CPP::mne_fiff`, `COMPONENTS fiff` | `mne_io`, `MNE-CPP::io`, `COMPONENTS io` |
| `<mne/fiff/X.h>`, `<mne/fiff/fiff.h>`, `FIFFSHARED_EXPORT` | `<mne/io/fiff/X.h>`, `<mne/io/io.h>`, `IOSHARED_EXPORT` |
| `<mne/bids/readers/bids_abstract_format_reader.h>`, `AbstractFormatReader` | `<mne/io/raw_reader.h>`, `RawReader` |
| `<mne/bids/readers/bids_edf_reader.h>`, `EDFReader`, `EDFChannelInfo` | `<mne/io/edf/edf_reader.h>`, `EdfReader`, `EdfChannelInfo` |
| `<mne/bids/readers/bids_brain_vision_reader.h>`, `BVBinaryFormat`, `BVOrientation` | `<mne/io/brainvision/brainvision_reader.h>`, `BrainVisionBinaryFormat`, `BrainVisionOrientation` |
| `to_fiff_raw_data()`, `to_fiff_ch_info()` | `to_raw()`, `to_channel_info()` |

Epochs read from raw data and the SSP items of the MNE-C projection operator
join `mne_core` (T13.3): `MNEEpochDataList` is `Epochs` and `MNEEpochData` is
`EpochData` (`<mne/core/epochs.h>`; its matrix is `data`, `tmin`/`tmax` are
`double`), and `MNEProjOp` keeps its items as `Projection` objects. The MNE-C
structures that are not duplicates of the data model (`MNERawData`,
`MNECovMatrix`, `MNECTFCompDataSet`, `MNEProjOp`) stay out of `core`, which
would otherwise depend on FIFF.

| Before | Now |
|---|---|
| `<mne/mne/mne_epoch_data.h>`, `MNEEpochData`, `MNEEpochData::epoch` | `<mne/core/epochs.h>`, `EpochData`, `EpochData::data` |
| `<mne/mne/mne_epoch_data_list.h>`, `MNEEpochDataList` | `<mne/core/epochs.h>`, `Epochs` |
| `<mne/mne/mne_proj_item.h>`, `MNEProjItem` | `<mne/core/projection.h>`, `Projection`; `MNEProjOp::affect()` |
| `FiffSparseMatrix(mat, coding)` | `FiffSparseMatrix(mat, storage)` |

The MNE-C structures of the `mne` library move to the libraries that use them, and
`mne_mne` is gone (`<mne/mne/...>`, `MNE-CPP::mne_mne`, `COMPONENTS mne`, T13.4), as
MNE-Python has no `mne.mne`. Forward solutions, source spaces, BEM and surfaces,
morph maps, the MNE-C display surfaces and the CTF compensation operators join
`mne_fwd` with the `Fwd` prefix; the inverse operator, the measurement data and the
operators of MNE-C's inverse tools (raw reader, covariance matrix, projection
operator, derivations, events) join `mne_inv` with the `Inv` prefix; the `.lout`
layouts move to `mne_channels` and the `.ave`/`.cov` description parser to `mne_io`.
Numeric results and FIFF output are unchanged (`test_fiff_rwr`).

| Before | Now |
|---|---|
| `mne_mne`, `MNE-CPP::mne_mne`, `COMPONENTS mne`, `<mne/mne/mne.h>` | removed; link `mne_fwd`, `mne_inv`, `mne_channels` or `mne_io` |
| `<mne/mne/mne_forward_solution.h>`, `MNEForwardSolution`, `RegionData`, `RegionDataOut` | `<mne/fwd/fwd_solution.h>`, `FwdSolution`, `FwdRegionData`, `FwdRegionDataOut` |
| `MNESourceSpaces`, `MNESourceSpace`, `MNEHemisphere`, `MNESurface`, `MNESurfaceOrVolume`, `MNENearest`, `MNEPatchInfo`, `MNEProjData`, `FilterThreadArg`, `MNETriangle`, `MNEMorphMap` | `FwdSourceSpaces`, `FwdSourceSpace`, `FwdHemisphere`, `FwdSurface`, `FwdSurfaceOrVolume`, `FwdNearest`, `FwdPatchInfo`, `FwdProjData`, `FwdFilterThreadArg`, `FwdTriangle`, `FwdMorphMap` |
| `MNEBem`, `MNEBemSurface`, `MNEProjectToSurface`, `<mne/mne/mne_icp.h>` | `FwdBem`, `FwdBemSurface`, `FwdProjectToSurface`, `<mne/fwd/fwd_icp.h>` |
| `MNEMsh*`, `MNESurfacePatch`, `MNENamedMatrix`, `MNECTFCompData`, `MNECTFCompDataSet`, `MNEMghTag`, `MNEMghTagGroup`, `MNEVolGeom`, `MNEClusterInfo` | `FwdMsh*`, `FwdSurfacePatch`, `FwdNamedMatrix`, `FwdCTFCompData`, `FwdCTFCompDataSet`, `FwdMghTag`, `FwdMghTagGroup`, `FwdVolGeom`, `FwdClusterInfo` |
| `<mne/mne/mne_inverse_operator.h>`, `MNEInverseOperator`, `RegionMT`, `RegionMTOut` | `<mne/inv/inv_operator.h>`, `InvOperator`, `InvRegionMT`, `InvRegionMTOut` |
| `MNEMeasData`, `MNEMeasDataSet`, `MNEMneData`, `MNECorticalMap` | `InvMeasData`, `InvMeasDataSet`, `InvMneData`, `InvCorticalMap` |
| `MNERawData`, `MNERawInfo`, `MNERawBufDef`, `MNEChSelection`, `MNEDeriv`, `MNEDerivSet`, `MNEEvent`, `MNEEventList`, `MNEFilterDef` | `InvRawData`, `InvRawInfo`, `InvRawBufDef`, `InvChSelection`, `InvDeriv`, `InvDerivSet`, `InvEvent`, `InvEventList`, `InvFilterDef` |
| `MNECovMatrix`, `MNEProjOp`, `MNENamedVector`, `MNESparseNamedMatrix`, `MNESssData` | `InvCovMatrix`, `InvProjOp`, `InvNamedVector`, `InvSparseNamedMatrix`, `InvSssData` |
| `<mne/mne/mne_layout.h>`, `MNELayout`, `MNELayoutPort` | `<mne/channels/layout.h>`, `Layout`, `LayoutPort` |
| `<mne/mne/mne_description_parser.h>`, `MNEDescriptionParser`, `<mne/mne/mne_process_description.h>` | `<mne/io/description_parser.h>`, `DescriptionParser`, `<mne/io/process_description.h>` |

Classes are named by meaning, as in MNE-Python (D30, D34, T13.8): no library
abbreviation (`Inv`, `Fwd`, `Dsp`, `Stats`, `Fs`, `Ml`, `Acq`, `Rt`), acronyms in
capitals (`ICA`, `CSP`, `IEEG`, `FIFF`), an algorithm and its result one fitted class,
and each library's parts in subfolders (T13.9). The renames per library:

Channels classes are named by meaning (T13.8) and the library takes the montages and the channel derivations
(T13.9): `DigMontage` and the digitizer file readers move from `core`/`io` to `channels`, `ChannelDerivation`
from `dsp`. `mne_channels` now links `mne_core`. `ChannelDerivation::readDefinitionFile()` parses MNE-C's
derivation syntax itself (`InvDerivSet::readText()` uses it) and returns the weights as written instead of
rounded to single precision.

| Before | Now |
|---|---|
| `IeegImplantation`, `IeegContact`, `IeegLead`, `IeegLeadType` (`<mne/channels/ieeg/ieeg_implantation.h>`) | `IEEGImplantation`, `IEEGContact`, `IEEGLead`, `IEEGLeadType` |
| `IeegSurfaceMap`, `IeegSurfaceMapMode` (`<mne/channels/ieeg/ieeg_surface_map.h>`) | `IEEGSurfaceMap`, `IEEGSurfaceMapMode` |
| `<mne/channels/layoutloader.h>`, `LayoutLoader` | `<mne/channels/asa_electrode_reader.h>`, `ASAElectrodeReader` |
| `<mne/channels/layoutmaker.h>` | `<mne/channels/layout_maker.h>` |
| `<mne/channels/selectionio.h>`, `SelectionIO`, `ChannelSelection` | `<mne/channels/channel_selection_file.h>`, `ChannelSelectionFile`; `<mne/channels/channel_selection.h>`, `ChannelSelection` |
| `<mne/core/dig_montage.h>`, `DigMontage` (`mne_core`) | `<mne/channels/dig_montage.h>`, `DigMontage` (`mne_channels`) |
| `<mne/io/fiff/fiff_montage_io.h>`, `read_dig_polhemus_isotrak()`, `read_polhemus_fastscan()`, `read_dig_captrak()`, `read_dig_egi()`, `read_dig_localite()`, `read_dig_dat()` (`mne_io`) | `<mne/channels/dig_montage.h>`, same functions (`mne_channels`) |
| `<mne/dsp/channel_derivation.h>`, `ChannelDerivation`, `DerivationRule` (`mne_dsp`) | `<mne/channels/channel_derivation.h>`, `ChannelDerivation`, `DerivationRule` (`mne_channels`) |

Math classes are named by meaning (T13.8): the multitaper kernel behind the spectra of `dsp` and `connectivity`
is `Multitaper`, and the per-row and cost-function workspaces are internal to their sources.

| Before | Now |
|---|---|
| `<mne/math/spectral.h>`, `Spectral` | `<mne/math/multitaper.h>`, `Multitaper` |
| `TaperedSpectraInputData`, `Spectral::compute(const TaperedSpectraInputData&)` | removed; `Multitaper::computeTaperedSpectraRow()` |
| `FitUser` (`<mne/math/sphere.h>`) | removed (internal to `sphere.cpp`); `Sphere::fit_sphere_to_points()` |
| `MatVariable` (`<mne/math/mat_file.h>`) | `MATVariable` |

Statistics classes are named by meaning (T13.8), and a test holds its results (D34): `TTest::oneSample()`,
`paired()`, `independent()` and `permutation()` return a `TTest` with `matTstat`, `matPval` and
`degreesOfFreedom`; `FTest::oneWay()` returns an `FTest`; the cluster tests return a `ClusterPermutationTest`.
The member names and the numbers are unchanged. The unused `StatsCorrection` enum is removed (D31).

| Before | Now |
|---|---|
| `<mne/stats/stats_ttest.h>`, `StatsTtest`, `StatsTtestResult` | `<mne/stats/t_test.h>`, `TTest` |
| `<mne/stats/stats_ftest.h>`, `StatsFtest`, `StatsFtestResult` | `<mne/stats/f_test.h>`, `FTest` |
| `<mne/stats/stats_cluster.h>`, `StatsCluster`, `StatsClusterResult` | `<mne/stats/cluster_permutation_test.h>`, `ClusterPermutationTest` |
| `<mne/stats/stats_adjacency.h>`, `StatsAdjacency` | `<mne/stats/adjacency.h>`, `Adjacency` |
| `<mne/stats/stats_correction.h>`, `StatsMcCorrection` | `<mne/stats/multiple_comparison_correction.h>`, `MultipleComparisonCorrection` |
| `<mne/stats/stats_cov_estimators.h>`, `StatsCovEstimators` (with `ShrunkCovariance`, `FactorAnalysisCovariance`) | `<mne/stats/covariance_estimator.h>`, `CovarianceEstimator` |
| `StatsTailType` (`<mne/stats/stats_types.h>`) | `TestTail` |
| `StatsCorrection` | removed |

Connectivity classes are named by meaning (T13.8), the headers are the class names in snake case, and the
amplitude envelope correlation moves from `dsp` into `connectivity/metrics` (T13.9).

| Before | Now |
|---|---|
| `<mne/connectivity/connectivitysettings.h>`, `ConnectivitySettings` | `<mne/connectivity/connectivity_data.h>`, `ConnectivityData` |
| `<mne/connectivity/metrics/abstractmetric.h>`, `AbstractMetric` | `<mne/connectivity/metrics/connectivity_metric.h>`, `ConnectivityMetric` |
| `MvarModel` (`<mne/connectivity/metrics/mvar_model.h>`) | `MVARModel` |
| `<mne/connectivity/network/network.h>`, `Network`, `VisualizationInfo`, `Direction` | `<mne/connectivity/network/connectivity_network.h>`, `ConnectivityNetwork`, `NetworkStyle`, `EdgeDirection` |
| `<mne/connectivity/network/networkedge.h>`, `<mne/connectivity/network/networknode.h>` | `<mne/connectivity/network/network_edge.h>`, `<mne/connectivity/network/network_node.h>` |
| `<mne/connectivity/metrics/crosscorrelation.h>`, `imagcoherence.h`, `phaselagindex.h`, `phaselockingvalue.h`, `weightedphaselagindex.h`, `unbiasedsquaredphaselagindex.h`, `debiasedsquaredweightedphaselagindex.h` | `cross_correlation.h`, `imag_coherence.h`, `phase_lag_index.h`, `phase_locking_value.h`, `weighted_phase_lag_index.h`, `unbiased_squared_phase_lag_index.h`, `debiased_squared_weighted_phase_lag_index.h` (classes unchanged) |
| `<mne/dsp/connectivity_aec.h>`, `ConnectivityAec` (`mne_dsp`) | `<mne/connectivity/metrics/amplitude_envelope_correlation.h>`, `AmplitudeEnvelopeCorrelation` (`mne_connectivity`) |

Machine-learning classes are named by meaning (T13.8): the decoders as `mne.decoding` names them, the model
interface `InferenceModel` (D34), and the ONNX Runtime model in `ml/backends/onnx` (T13.9; still built into
`mne_ml`, the `ml_onnx` library follows). `ICALabel::classify()` returns an `ICALabel` holding the label and the
confidence of every component (`labels()`, `confidences()`, `artifactComponents()`), as
`mne_icalabel.label_components` returns labels and probabilities; the labels and scores are unchanged. The
unused `MlBackend` and `MlDataType` enums are removed (D31).

| Before | Now |
|---|---|
| `<mne/ml/decoding/decoding_csp.h>`, `DecodingCsp` | `<mne/ml/decoding/csp.h>`, `CSP` |
| `<mne/ml/decoding/decoding_spoc.h>`, `DecodingSpoc` | `<mne/ml/decoding/spoc.h>`, `SPoC` |
| `<mne/ml/decoding/decoding_ssd.h>`, `DecodingSsd` | `<mne/ml/decoding/ssd.h>`, `SSD` |
| `<mne/ml/decoding/decoding_ica_label.h>`, `MlIcaLabel`, `IcaLabelResult`, `IcaComponentLabel` | `<mne/ml/decoding/ica_label.h>`, `ICALabel`, `ICAComponentLabel` |
| `MlIcaLabel::classify()` returning `std::vector<IcaLabelResult>`, `MlIcaLabel::findArtifactComponents(labels)`, `IcaLabelResult::labelToString()` | `ICALabel::classify()` returning `ICALabel`; `labels()`, `confidences()`, `artifactComponents()`, `ICALabel::labelToString()` |
| `<mne/ml/ml_model.h>`, `MlModel` | `<mne/ml/inference_model.h>`, `InferenceModel` |
| `<mne/ml/ml_onnx_model.h>`, `MlOnnxModel` | `<mne/ml/backends/onnx/onnx_model.h>`, `ONNXModel` |
| `<mne/ml/ml_tensor.h>`, `MlTensor` | `<mne/ml/inference_tensor.h>`, `InferenceTensor` |
| `<mne/ml/ml_trainer.h>`, `MLTrainer` | `<mne/ml/model_trainer.h>`, `ModelTrainer` |
| `MlTaskType` (`<mne/ml/ml_types.h>`) | `ModelTask` |
| `MlBackend`, `MlDataType` | removed |

### fs (T13.8, names by meaning)

| old | new |
|---|---|
| `FsAnnotation` (`<mne/fs/fs_annotation.h>`) | `FreeSurferAnnotation` (`<mne/fs/freesurfer_annotation.h>`) |
| `FsAnnotationSet` (`<mne/fs/fs_annotationset.h>`) | `FreeSurferAnnotationSet` (`<mne/fs/freesurfer_annotation_set.h>`) |
| `FsAtlasLookup` (`<mne/fs/fs_atlas_lookup.h>`) | `AtlasLookup` (`<mne/fs/atlas_lookup.h>`) |
| `FsColortable` (`<mne/fs/fs_colortable.h>`) | `FreeSurferColorTable` (`<mne/fs/freesurfer_color_table.h>`) |
| `FsLabel` (`<mne/fs/fs_label.h>`) | `Label` (`<mne/fs/label.h>`) |
| `FsLabelUtils` (`<mne/fs/fs_label_utils.h>`) | `LabelUtils` (`<mne/fs/label_utils.h>`) |
| `FsSurface` (`<mne/fs/fs_surface.h>`) | `FreeSurferSurface` (`<mne/fs/freesurfer_surface.h>`) |
| `FsSurfaceSet` (`<mne/fs/fs_surfaceset.h>`) | `FreeSurferSurfaceSet` (`<mne/fs/freesurfer_surface_set.h>`) |

Behaviour: `FwdClusterInfo::write` writes `Label ID :` again instead of `FsLabel ID :` (text mangled by an earlier rename). Test `test_fs_atlas_lookup` is now `test_atlas_lookup`.

### mri (T13.8, names by meaning)

| old | new |
|---|---|
| `MriCorFifIO` (`<mne/mri/mri_cor_fif_io.h>`) | `CORFIFFWriter` (`<mne/mri/cor_fiff_writer.h>`) |
| `MriCorIO` (`<mne/mri/mri_cor_io.h>`) | `FreeSurferCORReader` (`<mne/mri/freesurfer_cor_reader.h>`) |
| `MriMghIO` (`<mne/mri/mri_mgh_io.h>`) | `MGHReader` (`<mne/mri/mgh_reader.h>`) |
| `MriNiftiIO` (`<mne/mri/mri_nifti_io.h>`) | `NIfTIReader` (`<mne/mri/nifti_reader.h>`) |
| `MriVolData` (`<mne/mri/mri_vol_data.h>`) | `MRIVolume` (`<mne/mri/mri_volume.h>`) |
| `MriSlice` (`<mne/mri/mri_vol_data.h>`) | `MRISlice` (`<mne/mri/mri_volume.h>`) |
| `MriSlicer` (`<mne/mri/mri_slicer.h>`) | `MRISlicer` (`<mne/mri/mri_slicer.h>`) |
| `MriSliceImage` (`<mne/mri/mri_slicer.h>`) | `MRISliceImage` (`<mne/mri/mri_slicer.h>`) |

Tests `test_mri_vol_data` and `test_mri_nifti_io` are now `test_mri_volume` and `test_nifti_reader`.

### bids (T13.8, names by meaning)

| old | new |
|---|---|
| `BidsChannel` (`<mne/bids/bids_channel.h>`) | `BIDSChannel` (same header) |
| `BidsCoordinateSystem` (`<mne/bids/bids_coordinate_system.h>`) | `BIDSCoordinateSystem` (same header) |
| `BidsDatasetDescription` (`<mne/bids/bids_dataset_description.h>`) | `BIDSDatasetDescription` (same header) |
| `BidsElectrode` (`<mne/bids/bids_electrode.h>`) | `BIDSElectrode` (same header) |
| `BidsEvent` (`<mne/bids/bids_event.h>`) | `BIDSEvent` (same header) |
| `BidsRawData` (`<mne/bids/bids_raw_data.h>`) | `BIDSRawData` (same header) |
| `BidsTsv` (`<mne/bids/bids_tsv.h>`) | `BIDSTSVFile` (`<mne/bids/bids_tsv_file.h>`) |
| `BidsTsvRow` (`<mne/bids/bids_tsv.h>`) | `BIDSTSVRow` (`<mne/bids/bids_tsv_file.h>`) |

### lsl (T13.8, names by meaning)

| old | new |
|---|---|
| `stream_info` (`<mne/lsl/lsl_stream_info.h>`) | `LSLStreamInfo` (same header) |
| `channel_description` (`<mne/lsl/lsl_stream_info.h>`) | `LSLChannelDescription` (same header) |
| `ChannelFormat` (`<mne/lsl/lsl_stream_info.h>`) | `LSLChannelFormat` (same header) |
| `stream_inlet` (`<mne/lsl/lsl_stream_inlet.h>`) | `LSLStreamInlet` (same header) |
| `stream_outlet` (`<mne/lsl/lsl_stream_outlet.h>`) | `LSLStreamOutlet` (same header) |

Internal (not installed): `mne::detail::SampleReader` in `lsl_protocol.h` is now `mne::detail::LSLSampleDecoder`. Member functions keep liblsl's names; the wire protocol is unchanged.

### network (T13.8, names by meaning)

| old | new |
|---|---|
| `TcpServer` (`<mne/network/tcp_server.h>`) | `TCPServer` (same header) |
| `TcpSocket` (`<mne/network/tcp_socket.h>`) | `TCPSocket` (same header) |
| `UdpSocket` (`<mne/network/udp_socket.h>`) | `UDPSocket` (same header) |
| `UdpDatagram` (`<mne/network/udp_socket.h>`) | `UDPDatagram` (same header) |

### pybridge (T13.9)

| old | new |
|---|---|
| `PythonTestHelper` (`<mne/pybridge/python_test_helper.h>`, in `mne_pybridge`) | removed from the SDK; a header-only test helper of the test frames (`src/tests/common/python_test_helper.h`). Use `PythonRunner` (`<mne/pybridge/python_runner.h>`) and `mne::read_matrix` (`<mne/math/matrix_io.h>`) instead. |

### report into viz (T13.9, D33)

The library `mne_report` (CMake target `mne_report`) is removed; its code is part of `mne_viz`. Link `mne_viz` instead.

| old | new |
|---|---|
| `mne::Report` (`<mne/report/report.h>`) | `mne::viz::Report` (`<mne/viz/report/report.h>`) |
| `mne::ImageFormat` (`<mne/report/report.h>`) | `mne::viz::ReportImageFormat` (`<mne/viz/report/report.h>`) |
| `mne::html_escape` (`<mne/report/report.h>`) | `mne::viz::html_escape` (`<mne/viz/report/report.h>`) |
| `mne::base64_encode` (`<mne/report/report.h>`) | `mne::viz::base64_encode` (`<mne/viz/report/report.h>`) |
| `<mne/report/report_global.h>` (`REPORTSHARED_EXPORT`) | removed (`VIZSHARED_EXPORT` of `<mne/viz/viz_global.h>`) |

The remaining duplicates in `channels` converge (T13.8): the bipolar pairs along iEEG leads are channel derivations,
the electrodes of an `.elc` file and the standard montages are `DigMontage`s, as in MNE-Python
(`mne.set_bipolar_reference`, `mne.channels.read_custom_montage`, `mne.channels.make_standard_montage`).
`read_elc()` now applies the file's `UnitPosition` and returns metres (before: the file's unit), and positions are
single precision like every digitizer point. New: `make_dig_montage()` and `electrode_positions()`
(`mne.channels.make_dig_montage`, `DigMontage.get_positions()`).

| Before | Now |
|---|---|
| `<mne/channels/ieeg/ieeg_reference.h>`, `IeegReference::bipolarPairs(implantation)`, `IeegBipolarPair` | `<mne/channels/channel_derivation.h>`, `ChannelDerivation::buildBipolar(implantation)` returning `DerivationRule`s |
| `IeegReference::bipolarMatrix(pairs, n) * data` | `ChannelDerivation::apply(data, names, rules).first` |
| `<mne/channels/asa_electrode_reader.h>`, `ElectrodeLayout` (`names`, `positions_3d`, `positions_2d`, `unit`) | `ASAElectrodeReader::read_elc(path, &positions_2d)` returning a `DigMontage` (`ch_names`, `electrode_positions()`) |
| `<mne/channels/standard_montage.h>`, `StandardMontage::montage(System)`, `electrode_names()`, `electrode_count()`, `ElectrodePosition` | `<mne/channels/dig_montage.h>`, `make_standard_montage("standard_1020" \| "standard_1010" \| "standard_1005")` |
| `StandardMontage::find_electrode(name)` | the position of `name` in `electrode_positions(make_standard_montage("standard_1005"))`, or its cardinal points |

Signal-processing classes are named by meaning (T13.8) and grouped in `dsp/filter`, `dsp/artifacts`, `dsp/ica`,
`dsp/tfr` and `dsp/sss` (T13.9). A fitted class holds its results (D34), and results that are data take MNE-Python's
data class: the spectra are a `Spectrum` (`Spectrum::welch()`, `Spectrum::multitaper()`), the time-frequency power an
`AverageTFR` (`AverageTFR::morlet()`, `multitaper()`, `multitaperSlidingWindow()`), the cross-spectra a
`CrossSpectralDensity`; `ICA::run()`, `ExtendedInfomax::compute()` and `PicardICA::run()` return an `ICA` whose
`applyUnmixing()` and `excludeComponents()` are members; `Xdawn::fit()` returns an `Xdawn` (`apply()`, `denoise()`
members); `SurfaceLaplacian::compute()`, `DPSS::compute()` and `BadChannelsMaxwell::find()` return their own class.
Member names and numbers are unchanged. Epoching moves to `Epochs` (`mne.Epochs(raw, events)`), the parameter struct
becomes arguments with an optional baseline. `OverlapAddFilter` and `TriggerEdge` are algorithms and stay in `dsp`.

| Before | Now |
|---|---|
| `<mne/dsp/cosinefilter.h>`, `CosineFilter` | `<mne/dsp/filter/cosine_filter.h>`, `CosineFilter` |
| `<mne/dsp/filterio.h>`, `FilterIO` | `<mne/dsp/filter/filter_kernel_file.h>`, `FilterKernelFile` |
| `<mne/dsp/filterkernel.h>`, `FilterKernel`, `FilterParameter` | `<mne/dsp/filter/filter_kernel.h>`, `FilterKernel`, `FilterParameter` |
| `<mne/dsp/firfilter.h>`, `FirFilter` | `<mne/dsp/filter/fir_filter.h>`, `FIRFilter` |
| `<mne/dsp/iirfilter.h>`, `IirFilter`, `IirBiquad`, `IirStreamFilter` | `<mne/dsp/filter/iir_filter.h>`, `IIRFilter`, `IIRBiquad`, `IIRStreamFilter` |
| `<mne/dsp/parksmcclellan.h>`, `ParksMcClellan` | `<mne/dsp/filter/parks_mcclellan.h>`, `ParksMcClellan` |
| `<mne/dsp/filter_chpi.h>`, `FilterChpiParams` | `<mne/dsp/filter/filter_chpi.h>`, `FilterCHPIParams` |
| `<mne/dsp/resample.h>` | `<mne/dsp/filter/resample.h>` |
| `<mne/dsp/rt/rt_filter.h>`, `FilterOverlapAdd` | `<mne/dsp/filter/overlap_add_filter.h>`, `OverlapAddFilter` |
| `<mne/dsp/rt/rt_detect_trigger.h>`, `TriggerFlank`, `FlankDirection` | `<mne/dsp/trigger_edge.h>`, `TriggerEdge`, `TriggerEdgeDirection` |
| `<mne/dsp/annotate_artifact.h>`, `AnnotateMusclParams` | `<mne/dsp/artifacts/annotate_artifact.h>`, `AnnotateMuscleZscoreParams` |
| `<mne/dsp/artifact_detect.h>`, `ArtifactDetect`, `ArtifactDetectEcgParams`, `ArtifactDetectEogParams`, `ArtifactDetectProjParams` | `<mne/dsp/artifacts/artifact_detector.h>`, `ArtifactDetector`, `ECGEventParams`, `EOGEventParams`, `ArtifactProjectionParams` |
| `<mne/dsp/bad_channel_detect.h>`, `BadChannelDetect`, `BadChannelDetectParams` | `<mne/dsp/artifacts/bad_channel_detector.h>`, `BadChannelDetector`, `BadChannelDetectorParams` |
| `<mne/dsp/bad_channels_lof.h>`, `LofBadChannelParams` | `<mne/dsp/artifacts/bad_channels_lof.h>`, `BadChannelsLOFParams` |
| `<mne/dsp/bridged_electrodes.h>`, `<mne/dsp/stim_artifact.h>` | `<mne/dsp/artifacts/bridged_electrodes.h>`, `<mne/dsp/artifacts/stim_artifact.h>` |
| `<mne/dsp/eog_regression.h>`, `EogRegression` | `<mne/dsp/artifacts/eog_regression.h>`, `EOGRegression` |
| `<mne/dsp/ica.h>`, `IcaResult`, `ICA::applyUnmixing(data, result)`, `ICA::excludeComponents(data, result, excluded)` | `<mne/dsp/ica/ica.h>`, `ICA`, `ica.applyUnmixing(data)`, `ica.excludeComponents(data, excluded)` |
| `<mne/dsp/extended_infomax.h>`, `InfomaxResult` | `<mne/dsp/ica/extended_infomax.h>`, `ExtendedInfomax::compute()` returning `ICA` |
| `<mne/dsp/picard_ica.h>`, `PicardIca` | `<mne/dsp/ica/picard_ica.h>`, `PicardICA` |
| `<mne/dsp/csd.h>`, `Csd::computeMultitaper()`, `computeFourier()`, `computeMorlet()`, `CsdResult` | `<mne/dsp/tfr/cross_spectral_density.h>`, `CrossSpectralDensity::multitaper()`, `fourier()`, `morlet()` |
| `<mne/dsp/dpss.h>`, `Dpss`, `DpssResult` | `<mne/dsp/tfr/dpss.h>`, `DPSS` |
| `<mne/dsp/welch_psd.h>`, `WelchPsd::compute()`, `computeVector()`, `WelchPsdResult` | `<mne/dsp/tfr/spectrum.h>`, `Spectrum::welch()`, `welchVector()` |
| `<mne/dsp/multitaper_psd.h>`, `MultitaperPsd::compute()`, `MultitaperPsdResult` | `<mne/dsp/tfr/spectrum.h>`, `Spectrum::multitaper()` |
| `<mne/dsp/morlet_tfr.h>`, `MorletTfr::compute()`, `computeMultiChannel()`, `buildWavelet()`, `MorletTfrResult` | `<mne/dsp/tfr/average_tfr.h>`, `AverageTFR::morlet()`, `morletWavelet()` |
| `<mne/dsp/multitaper_tfr.h>`, `MultitaperTfr::computeArray()`, `compute()`, `MultitaperTfrResult` | `<mne/dsp/tfr/average_tfr.h>`, `AverageTFR::multitaper()`, `multitaperSlidingWindow()` |
| `<mne/dsp/spectrogram.h>` | `<mne/dsp/tfr/spectrogram.h>` |
| `<mne/dsp/sss.h>`, `SSS`, `SSSParams` | `<mne/dsp/sss/maxwell_filter.h>`, `MaxwellFilter`, `MaxwellFilterParams` |
| `<mne/dsp/bad_channels_maxwell.h>`, `findBadChannelsMaxwell()`, `BadChannelsMaxwellResult` | `<mne/dsp/sss/bad_channels_maxwell.h>`, `BadChannelsMaxwell::find()` returning `BadChannelsMaxwell` |
| `<mne/dsp/fine_calibration.h>`, `FineCalEntry` | `<mne/dsp/sss/fine_calibration.h>`, `FineCalibrationEntry` |
| `<mne/dsp/maxwell_movement_comp.h>`, `MaxwellMovementComp`, `MaxwellMoveCompParams`, `HeadPosEntry` | `<mne/dsp/sss/movement_compensation.h>`, `MovementCompensation`, `MovementCompensationParams`, `HeadPosition` |
| `SurfaceLaplacianResult` | `SurfaceLaplacian` |
| `XdawnResult`, `Xdawn::apply(epoch, result)`, `Xdawn::denoise(epoch, result, n)` | `Xdawn`, `xdawn.apply(epoch)`, `xdawn.denoise(epoch, n)` |
| `SimulateStcParams` | `SimulateSTCParams` |
| `<mne/dsp/epoch_extractor.h>`, `EpochExtractor::extract(data, events, sfreq, params)`, `average()`, `rejectMarked()`, `EpochExtractorParams` | `<mne/core/epochs.h>`, `Epochs::extractEpochs(data, events, sfreq, tmin, tmax, baseline, reject)`, `Epochs::averageData()`, `Epochs::rejectMarked()` |

The new library `mne_engine` (`<mne/engine/...>`, `<mne/engine/engine.h>`, CMake component `engine`, level 8 between
`dsp` and `viz`) runs what the other libraries describe (D32): the execution of MNA graphs moves there from `mne_mna`,
and the real-time nodes of `dsp/rt` become its stream nodes in `engine/nodes`, named for what flows (T13.8, D34 rule 4).
`mne_mna` keeps only the project document on `mne_base`; `Mna` is the name of the `.mna` format, so the document
classes keep it and the engine's classes drop it. `MnaGraph::validate()` now checks the structure only (unknown
source nodes, cycles, data kinds across edges); `GraphExecutor::validate(graph)` adds the check of every node against
its operation schema (unregistered op types, schema violations, unconnected required inputs), which
`OperationRegistry::validate(graph)` provides. `GraphExecutor::start_stream()` validates as before. Link
`mne_engine` (`MNE-CPP::engine`) to run graphs or use the stream nodes.

| Before | Now |
|---|---|
| `<mne/mna/mna_graph_executor.h>`, `MnaGraphExecutor` | `<mne/engine/graph_executor.h>`, `GraphExecutor` |
| `graph.validate()` (structure and operation schemas) | `GraphExecutor::validate(graph)`; `graph.validate()` checks the structure only |
| `<mne/mna/mna_op_registry.h>`, `MnaOpRegistry` | `<mne/engine/operation_registry.h>`, `OperationRegistry` |
| `<mne/mna/mna_op_schema.h>`, `MnaOpSchema`, `MnaOpSchemaPort`, `MnaOpSchemaAttr`, `MnaAttrType` | `<mne/engine/operation_schema.h>`, `OperationSchema`, `OperationSchemaPort`, `OperationSchemaAttribute`, `OperationAttributeType` |
| `<mne/mna/mna_registry_loader.h>`, `MnaRegistryLoader` | `<mne/engine/registry_loader.h>`, `RegistryLoader` |
| `<mne/mna/mna_io.h>`, `MnaIO` | `<mne/mna/mna_file.h>`, `MnaFile` |
| `MnaPortDir` (`<mne/mna/mna_types.h>`) | `MnaPortDirection` |
| `<mne/dsp/rt/rt_averaging.h>`, `RtAveraging` | `<mne/engine/nodes/evoked_stream.h>`, `EvokedStream` |
| `<mne/dsp/rt/rt_cov.h>`, `RtCov` | `<mne/engine/nodes/covariance_stream.h>`, `CovarianceStream` |
| `<mne/dsp/rt/rt_hpi.h>`, `RtHpi` | `<mne/engine/nodes/head_position_stream.h>`, `HeadPositionStream` |
| `<mne/dsp/rt/rt_inv_op.h>`, `RtInvOp` | `<mne/engine/nodes/source_estimate_stream.h>`, `SourceEstimateStream` |
| `<mne/dsp/rt/rt_noise.h>`, `RtNoise` | `<mne/engine/nodes/noise_psd_stream.h>`, `NoisePSDStream` |
| `<mne/dsp/rt/rt_connectivity.h>`, `RtConnectivity` | `<mne/engine/nodes/connectivity_stream.h>`, `ConnectivityStream` |
| `<mne/dsp/rt/rt_raw_display.h>`, `RtRawDisplay` | `<mne/engine/nodes/raw_display_buffer.h>`, `RawDisplayBuffer` |
| `<mne/dsp/display_correction.h>`, `DisplayCorrection` | `<mne/engine/nodes/display_correction.h>`, `DisplayCorrection` |

### acq (T13.8, names by meaning)

The acquisition library drops the library prefix `Acq` (D30): a device opened from a URI is an `AcquisitionDevice`,
its samples flow through a `SampleStream` with one `StreamWriter` and any number of `StreamReader`s, read and written
as `SampleBlock` and `SampleBlockWriter` views, described by a `StreamInfo` and timed by a `StreamTimebase` and a
`ClockModel`; errors are a `StreamError` (`StreamExpected`, without exceptions; `base` `Error` throws), and the
recorder is the `FIFFRecorder`. Device brands are written as their makers do (`BabyMEG`, `TMSi`, `GUSBamp`,
`NeuromagDACQ`, `FieldTripBuffer`). Headers are the snake case of their main class; `<mne/acq/acq.h>` and the export
headers keep their names. `AcqBidsPath` is gone: `FIFFRecorder::start()` takes a `BIDSPath` (`mne_acq_fiff` now links
`mne_bids` publicly), the dataset name moves to `FIFFRecorderOptions::datasetName`, and a split entity is rejected
because the recorder numbers split parts itself. Member functions, URI schemes and parameters, error-code names,
documentation anchors (`acq-errors#...`) and the files written are unchanged.

| Before | Now |
|---|---|
| `<mne/acq/acq_backend.h>`, `AcqBackend`, `AcqDeviceDescription`, `AcqImpedance` | `<mne/acq/device_backend.h>`, `DeviceBackend`, `DeviceDescription`, `ElectrodeImpedance` |
| `<mne/acq/acq_block_view.h>`, `AcqBlockView`, `AcqEvent`, `AcqPart`, `AcqSegmentHeader`, `AcqSpanPair`, `AcqViewBase`, `AcqWriteView`, `AcqBlockPart`, `AcqWritePart` | `<mne/acq/sample_block.h>`, `SampleBlock`, `StreamEvent`, `SampleBlockPart`, `SegmentHeader`, `SpanPair`, `SampleBlockBase`, `SampleBlockWriter`, `SampleBlockReadPart`, `SampleBlockWritePart` |
| `<mne/acq/acq_clock_model.h>`, `AcqClockModel`, `AcqClockSource` | `<mne/acq/clock_model.h>`, `ClockModel`, `ClockSource` |
| `<mne/acq/acq_control.h>`, `AcqControlEvent`, `AcqControlInfo`, `AcqControlKind`, `AcqValueType`, `AcqControlWhen`, `AcqControlEventKind`, `AcqSeverity`, `AcqValue` | `<mne/acq/device_control.h>`, `DeviceControlEvent`, `DeviceControlInfo`, `DeviceControlKind`, `ControlValueType`, `ControlWhen`, `DeviceControlEventKind`, `ControlSeverity`, `ControlValue` |
| `<mne/acq/acq_convert.h>`, `AcqChannelRange`, `AcqConvertOptions`, `AcqEncodeResult`, `AcqMatrixRef`, `AcqScaling` | `<mne/acq/sample_convert.h>`, `ChannelRange`, `SampleConvertOptions`, `SampleEncodeResult`, `StridedMatrixRef`, `SampleScaling` |
| `<mne/acq/acq_device.h>`, `AcqDevice`, `AcqDeviceStats`, `AcqDeviceState` | `<mne/acq/acquisition_device.h>`, `AcquisitionDevice`, `DeviceStats`, `DeviceState` |
| `<mne/acq/acq_device_registry.h>`, `AcqDeviceRegistry`, `AcqDiscoveredDevice`, `AcqParameterInfo`, `AcqSchemeInfo`, `AcqUri` | `<mne/acq/device_registry.h>`, `DeviceRegistry`, `DiscoveredDevice`, `DeviceParameterInfo`, `DeviceSchemeInfo`, `DeviceURI` |
| `<mne/acq/acq_dlpack.h>`, `toDLPack()` | `<mne/acq/dlpack_export.h>`, `toDLPack()` |
| `<mne/acq/acq_eigen.h>`, `AcqEigenMap` | `<mne/acq/eigen_adapters.h>`, `EigenSampleMap` |
| `<mne/acq/acq_error.h>`, `AcqError`, `AcqErrorCode`, `AcqErrorInfo`, `AcqExpected` | `<mne/acq/stream_error.h>`, `StreamError`, `StreamErrorCode`, `StreamErrorInfo`, `StreamExpected` |
| `<mne/acq/acq_memory.h>`, `AcqMemoryLocation`, `AcqMemoryKind` | `<mne/acq/ring_memory_location.h>`, `RingMemoryLocation`, `RingMemoryKind` |
| `<mne/acq/acq_reader.h>`, `AcqReadResult`, `AcqReader`, `AcqReaderOptions`, `AcqReaderStats`, `AcqViewLease`, `AcqWait` | `<mne/acq/stream_reader.h>`, `StreamReadResult`, `StreamReader`, `StreamReaderOptions`, `StreamReaderStats`, `SampleBlockLease`, `WaitMode` |
| `<mne/acq/acq_sample_format.h>`, `AcqComplexInt16`, `AcqInt24`, `AcqSampleFormat`, `AcqLayout`, `AcqSampleTraits` | `<mne/acq/sample_format.h>`, `ComplexInt16`, `Int24`, `SampleFormat`, `SampleLayout`, `SampleTraits` |
| `<mne/acq/acq_stream.h>`, `AcqExternalBuffer`, `AcqStream`, `AcqStreamOptions`, `AcqStreamStats`, `AcqWriter` | `<mne/acq/sample_stream.h>`, `ExternalRingBuffer`, `SampleStream`, `SampleStreamOptions`, `SampleStreamStats`, `StreamWriter` |
| `<mne/acq/acq_stream_info.h>`, `AcqBitField`, `AcqChannelInfo`, `AcqExtension`, `AcqFiffChannel`, `AcqSegmentation`, `AcqStreamInfo`, `AcqDirection`, `AcqUnderrunFill`, `AcqChannelKind`, `AcqUnit` | `<mne/acq/stream_info.h>`, `SampleBitField`, `StreamChannelInfo`, `StreamExtension`, `FIFFChannelExtension`, `StreamSegmentation`, `StreamInfo`, `StreamDirection`, `UnderrunFill`, `StreamChannelKind`, `StreamUnit` |
| `<mne/acq/acq_thread.h>`, `AcqThreadPolicy`, `AcqThreadPriority` | `<mne/acq/thread_policy.h>`, `ThreadPolicy`, `ThreadPriority` |
| `<mne/acq/acq_timebase.h>`, `AcqSampleRange`, `AcqSyncMarker`, `AcqTimebase`, `AcqLockState`, `AcqRounding` | `<mne/acq/stream_timebase.h>`, `SampleRange`, `SyncMarker`, `StreamTimebase`, `ClockLockState`, `SampleRounding` |
| `<mne/acq/devices/acq_devices.h>`, `register_*_scheme()` | `<mne/acq/devices/device_schemes.h>`, `register_*_scheme()` |
| `<mne/acq/devices/polhemus/acquired_points.h>`, `AcquiredPoints`, `PointKind` | `<mne/acq/devices/polhemus/digitized_point_set.h>`, `DigitizedPointSet`, `DigitizedPointKind` |
| `<mne/acq/fiff/acq_fiff.h>`, `fromInfo()`, `toInfo()` | `<mne/acq/fiff/stream_info_conversion.h>`, `fromInfo()`, `toInfo()` |
| `<mne/acq/fiff/acq_fiff_replay.h>`, `registerFiffScheme()` | `<mne/acq/fiff/fiff_replay_backend.h>`, `registerFiffScheme()` |
| `<mne/acq/fiff/acq_recorder.h>`, `AcqRecorder`, `AcqRecorderOptions`, `AcqRecorderStats`, `AcqBidsPath` | `<mne/acq/fiff/fiff_recorder.h>`, `FIFFRecorder`, `FIFFRecorderOptions`, `FIFFRecorderStats`, `BIDSPath` (`<mne/bids/bids_path.h>`) |
| `<mne/acq/lsl/acq_lsl.h>`, `registerLslScheme()` | `<mne/acq/lsl/lsl_backend.h>`, `registerLslScheme()` |

The enumerators of `ControlWhen` follow it: `AcqWhenOpened`, `AcqWhenRunning`, `AcqWhenStopped`, `AcqWhenAlways` are
`ControlWhenOpened`, `ControlWhenRunning`, `ControlWhenStopped`, `ControlWhenAlways`.

Not installed (`detail`, device transports): `AcqBackend::Impl` -> `DeviceBackend::Impl`, `AcqControlQueue` ->
`ControlQueue`, `AcqStreamCore` -> `SampleStreamCore`, `AcqSharedLibrary` -> `SharedLibrary`, `AcqFiffKind`/`AcqFiffUnit`
-> `FIFFKindCode`/`FIFFUnitCode`, `AcqDirectFile`/`AcqAlignedBuffer` -> `DirectFile`/`AlignedBuffer`; `BabyMeg*` ->
`BabyMEG*`, `FtBuffer*`/`FtMessage` -> `FieldTripBuffer*`/`FieldTripBufferMessage`, `Gusbamp*` -> `GUSBamp*`, `Tmsi*` ->
`TMSi*`, `NeuromagDacq` -> `NeuromagDACQ`. Tests: `test_acq_convert`, `test_acq_device`, `test_acq_dlpack`,
`test_acq_error`, `test_acq_recorder`, `test_acq_stream`, `test_acq_thread`, `test_acq_timebase` are now
`test_acq_sample_convert`, `test_acq_acquisition_device`, `test_acq_dlpack_export`, `test_acq_stream_error`,
`test_acq_fiff_recorder`, `test_acq_sample_stream`, `test_acq_thread_policy`, `test_acq_stream_timebase`.

Forward-modeling classes are named by meaning (T13.8) and sorted into `fwd/bem`, `fwd/source_space`, `fwd/surface`
and `fwd/compute` (T13.9); `Forward`, `FieldMap` and `ForwardClusterInfo` stay at the root. The MNE-C viewer display
classes are gone (D31): `FwdMshDisplaySurfaceSet::add_bem_surface()` becomes reading a `BEMSurfaceSet`, and the
fiducial and ICP alignment of `FwdMshDisplaySurface` together with the free functions of `fwd_icp.h` (now
`Coregistration::performIcp()`, `fitMatchedPoints()`, `discard3DPointOutliers()`) form the new `Coregistration`
(`mne.coreg.Coregistration`). The volume geometry of a FreeSurfer surface footer is an `MRIVolume` (sizes and centre in
mm, as in the file and in `mne.read_surface(read_metadata=True)`; they were in metres) and its tags are
`MGHReader::Tag`s. Thread work items and caches became internal (`FwdThreadArg`, `FwdFilterThreadArg`, `FwdProjData`,
`FwdRegionData`, `fitUserRec`); `MeshSurface::project_to_surface(r, dist)` loses its projection-cache argument. Generic words are qualified by meaning: the
mesh is a `MeshSurface` of `MeshTriangle`s, a coil definition a `SensorCoil`, and the viz host interface `Surface` is now
`RenderSurface` (with `RenderSurfaceClient`, `RenderSurfaceSize`). The numbers are unchanged.

| Before | Now |
|---|---|
| `<mne/fwd/compute_fwd/compute_fwd.h>`, `ComputeFwd` | `<mne/fwd/compute/forward_solver.h>`, `ForwardSolver` |
| `<mne/fwd/compute_fwd/compute_fwd_settings.h>`, `ComputeFwdSettings` | `<mne/fwd/compute/forward_solver_settings.h>`, `ForwardSolverSettings` |
| `<mne/fwd/fwd_coil.h>`, `FwdCoil` | `<mne/fwd/compute/sensor_coil.h>`, `SensorCoil` |
| `<mne/fwd/fwd_coil_set.h>`, `FwdCoilSet` | `<mne/fwd/compute/sensor_coil_set.h>`, `SensorCoilSet` |
| `<mne/fwd/fwd_comp_data.h>`, `FwdCompData` | `<mne/fwd/compute/forward_compensator.h>`, `ForwardCompensator` |
| `<mne/fwd/fwd_bem.h>`, `FwdBem` | `<mne/fwd/bem/bem_surface_set.h>`, `BEMSurfaceSet` |
| `<mne/fwd/fwd_bem_model.h>`, `FwdBemModel` | `<mne/fwd/bem/conductor_model.h>`, `ConductorModel` |
| `<mne/fwd/fwd_bem_solution.h>`, `FwdBemSolution` | `<mne/fwd/bem/bem_coil_solution.h>`, `BEMCoilSolution` |
| `<mne/fwd/fwd_bem_surface.h>`, `FwdBemSurface` | `<mne/fwd/bem/bem_surface.h>`, `BEMSurface` |
| `<mne/fwd/fwd_eeg_sphere_layer.h>`, `FwdEegSphereLayer` | `<mne/fwd/bem/eeg_sphere_layer.h>`, `EEGSphereLayer` |
| `<mne/fwd/fwd_eeg_sphere_model.h>`, `FwdEegSphereModel` | `<mne/fwd/bem/eeg_sphere_model.h>`, `EEGSphereModel` |
| `<mne/fwd/fwd_eeg_sphere_model_set.h>`, `FwdEegSphereModelSet` | `<mne/fwd/bem/eeg_sphere_model_set.h>`, `EEGSphereModelSet` |
| `<mne/fwd/fwd_source_spaces.h>`, `FwdSourceSpaces` | `<mne/fwd/source_space/source_spaces.h>`, `SourceSpaces` |
| `<mne/fwd/fwd_source_space.h>`, `FwdSourceSpace` | `<mne/fwd/source_space/source_space.h>`, `SourceSpace` |
| `<mne/fwd/fwd_hemisphere.h>`, `FwdHemisphere` | `<mne/fwd/source_space/source_space_hemisphere.h>`, `SourceSpaceHemisphere` |
| `<mne/fwd/fwd_nearest.h>`, `FwdNearest` | `<mne/fwd/source_space/nearest_source.h>`, `NearestSource` |
| `<mne/fwd/fwd_patch_info.h>`, `FwdPatchInfo` | `<mne/fwd/source_space/source_patch.h>`, `SourcePatch` |
| `<mne/fwd/fwd_surface.h>`, `FwdSurface` | `<mne/fwd/surface/mesh_surface.h>`, `MeshSurface` |
| `<mne/fwd/fwd_surface_or_volume.h>`, `FwdSurfaceOrVolume` | `<mne/fwd/surface/surface_or_volume.h>`, `SurfaceOrVolume` |
| `<mne/fwd/fwd_triangle.h>`, `FwdTriangle` | `<mne/fwd/surface/mesh_triangle.h>`, `MeshTriangle` |
| `<mne/fwd/fwd_project_to_surface.h>`, `FwdProjectToSurface` | `<mne/fwd/surface/surface_projector.h>`, `SurfaceProjector` |
| `<mne/fwd/fwd_morph_map.h>`, `FwdMorphMap` | `<mne/fwd/surface/morph_map.h>`, `MorphMap` |
| `<mne/fwd/fwd_icp.h>`, `performIcp()`, `fitMatchedPoints()`, `discard3DPointOutliers()` | `<mne/fwd/surface/coregistration.h>`, `Coregistration::performIcp()`, `fitMatchedPoints()`, `discard3DPointOutliers()` |
| `<mne/fwd/fwd_msh_display_surface.h>`, `FwdMshDisplaySurface` (alignment) | `<mne/fwd/surface/coregistration.h>`, `Coregistration` |
| `<mne/fwd/fwd_msh_display_surface_set.h>`, `FwdMshDisplaySurfaceSet::add_bem_surface()` | `<mne/fwd/bem/bem_surface_set.h>`, `BEMSurfaceSet::read()` |
| `FwdMshColorScaleDef`, `FwdMshEyes`, `FwdMshLight`, `FwdMshLightSet`, `FwdMshPicked`, `FwdSurfacePatch` | removed (display state; `viz` has its own) |
| `<mne/fwd/fwd_vol_geom.h>`, `FwdVolGeom` | `<mne/mri/mri_volume.h>`, `MRIVolume` |
| `<mne/fwd/fwd_mgh_tag.h>`, `<mne/fwd/fwd_mgh_tag_group.h>`, `FwdMghTag`, `FwdMghTagGroup` | `<mne/mri/mgh_reader.h>`, `MGHReader::Tag` (`SurfaceOrVolume::mgh_tags` is a `std::vector`) |
| `FwdThreadArg`, `FwdFilterThreadArg`, `FwdProjData`, `FwdRegionData`, `FwdRegionDataOut`, `fitUserRec` | internal |
| `<mne/fwd/fwd_solution.h>`, `FwdSolution` | `<mne/fwd/forward.h>`, `Forward` |
| `<mne/fwd/fwd_cluster_info.h>`, `FwdClusterInfo` | `<mne/fwd/forward_cluster_info.h>`, `ForwardClusterInfo` |
| `<mne/fwd/fwd_field_map.h>`, `FwdFieldMap` | `<mne/fwd/field_map.h>`, `FieldMap` |
| `<mne/viz/host/surface.h>`, `Surface`, `SurfaceClient`, `SurfaceSize` | `<mne/viz/host/render_surface.h>`, `RenderSurface`, `RenderSurfaceClient`, `RenderSurfaceSize` |

Inverse classes are named by meaning, acronyms in capitals (T13.8), and a fitted method holds its results (D34):
`CMNE::compute()`, `MxNE::compute()`, `TFMxNE::compute()` and `GammaMAP::compute()` return a `CMNE`, `MxNE`,
`TFMxNE` or `GammaMAP` with the members of the former result structs; `HPIFit::fit()` no longer takes a result
argument and sets `hpiFreqs`, `fittedCoils`, `devHeadTrans`, `errorDistances` and `GoF` on the `HPIFit` (the
transform and errors of the previous fit seed the next one, as the reused result did); `TRAPMUSIC::compute()`
returns the found dipoles as a `Dipole` (`rd` position, `Q` unit orientation, `good` the subspace correlation) and
keeps `sourceIndices` and `correlations`. The CSV and matrix I/O of `InvSourceEstimateIO` are members of
`SourceEstimate` (`write_csv()`, `read_csv()`, `write_matrix()`); `InvCorticalMap::makeCorticalMap()` is
`ResolutionMatrix::compute(fwd, inv, info)` and the single-estimate metrics of `StatsSourceMetrics` are
`ResolutionMatrix::peakLocalisationError(truePos, estimatedPos)`, `spatialDispersion()` and `findPeakIndex()`. The
tokeniser `tokenize()` / `fromTokens()` moved to `<mne/inv/source_token.h>`, the source-space kind to
`<mne/fwd/source_space/source_space.h>`. The shared beamformer math is in a `detail/` header; the MNE-C function
table and objective workspace of the dipole fit and the HPI sort helper are internal; the HPI fit error is
`HPIDipoleFitter::FitError`. The MNE-C data structures (`InvCovMatrix`, `InvProjOp`, `InvMeasData`, `InvRawData`,
`InvMneData`, ...) keep their names until they converge onto the data model (T13.11). The numbers are unchanged.

| Before | Now |
|---|---|
| `<mne/inv/inv_operator.h>`, `InvOperator` | `<mne/inv/inverse_operator.h>`, `InverseOperator` |
| `<mne/inv/inv_source_estimate.h>`, `InvSourceEstimate` | `<mne/inv/source_estimate.h>`, `SourceEstimate` |
| `<mne/inv/inv_source_estimate_io.h>`, `InvSourceEstimateIO` | `<mne/inv/source_estimate.h>`, `SourceEstimate::write_csv()`, `read_csv()`, `write_matrix()` |
| `<mne/inv/inv_vector_source_estimate.h>`, `InvVectorSourceEstimate` | `<mne/inv/vector_source_estimate.h>`, `VectorSourceEstimate` |
| `<mne/inv/inv_volume_source_estimate.h>`, `InvVolumeSourceEstimate` | `<mne/inv/vol_source_estimate.h>`, `VolSourceEstimate` |
| `<mne/inv/inv_connectivity.h>`, `InvConnectivity` | `<mne/inv/source_connectivity.h>`, `SourceConnectivity` |
| `<mne/inv/inv_focal_dipole.h>`, `InvFocalDipole` | `<mne/inv/focal_dipole.h>`, `FocalDipole` |
| `<mne/inv/inv_source_coupling.h>`, `InvSourceCoupling` | `<mne/inv/source_coupling.h>`, `SourceCoupling` |
| `<mne/inv/inv_token.h>`, `<mne/inv/inv_source_estimate_token.h>`, `InvToken`, `InvTokenId`, `InvTokenizeOptions` | `<mne/inv/source_token.h>`, `SourceToken`, `SourceTokenId`, `SourceTokenizeOptions` |
| `<mne/inv/inv_label_time_course.h>`, `InvLabelTimeCourse` | `<mne/inv/label_time_course.h>`, `LabelTimeCourse` |
| `<mne/inv/inv_resolution_matrix.h>`, `InvResolutionMatrix` | `<mne/inv/resolution_matrix.h>`, `ResolutionMatrix` |
| `<mne/inv/inv_cortical_map.h>`, `InvCorticalMap::makeCorticalMap()` | `<mne/inv/resolution_matrix.h>`, `ResolutionMatrix::compute(fwd, inv, info)` |
| `<mne/stats/stats_source_metrics.h>`, `StatsSourceMetrics` | `<mne/inv/resolution_matrix.h>`, `ResolutionMatrix` (`peakLocalizationError()` is `peakLocalisationError()`) |
| `<mne/inv/inv_sss_data.h>`, `InvSssData` | `<mne/inv/sss_info.h>`, `SSSInfo` |
| `InvEstimateMethod`, `InvOrientationType` (`<mne/inv/inv_types.h>`) | `InverseMethod`, `SourceOrientation` |
| `InvSourceSpaceType` (`<mne/inv/inv_types.h>`) | `<mne/fwd/source_space/source_space.h>`, `SourceSpaceType` |
| `<mne/inv/beamformer/inv_beamformer.h>`, `InvBeamformer` | `<mne/inv/beamformer/beamformer.h>`, `Beamformer` |
| `<mne/inv/beamformer/inv_beamformer_settings.h>` | `<mne/inv/beamformer/beamformer_settings.h>` |
| `<mne/inv/beamformer/inv_beamformer_compute.h>`, `InvBeamformerCompute` | `<mne/inv/beamformer/detail/beamformer_compute.h>`, `BeamformerCompute` (internal) |
| `<mne/inv/beamformer/inv_dics.h>`, `InvDICS` | `<mne/inv/beamformer/dics.h>`, `DICS` |
| `<mne/inv/beamformer/inv_lcmv.h>`, `InvLCMV` | `<mne/inv/beamformer/lcmv.h>`, `LCMV` |
| `<mne/inv/dipole_fit/inv_dipole_fit.h>`, `InvDipoleFit` | `<mne/inv/dipole_fit/dipole_fit.h>`, `DipoleFit` |
| `<mne/inv/dipole_fit/inv_dipole_fit_data.h>`, `InvDipoleFitData` | `<mne/inv/dipole_fit/dipole_fit_data.h>`, `DipoleFitData` |
| `<mne/inv/dipole_fit/inv_dipole_fit_settings.h>`, `InvDipoleFitSettings` | `<mne/inv/dipole_fit/dipole_fit_settings.h>`, `DipoleFitSettings` |
| `<mne/inv/dipole_fit/inv_dipole_forward.h>`, `InvDipoleForward` | `<mne/inv/dipole_fit/dipole_forward.h>`, `DipoleForward` |
| `<mne/inv/dipole_fit/inv_ecd.h>`, `InvEcd` | `<mne/inv/dipole_fit/ecd.h>`, `ECD` |
| `<mne/inv/dipole_fit/inv_ecd_set.h>`, `InvEcdSet` | `<mne/inv/dipole_fit/dipole.h>`, `Dipole` |
| `<mne/inv/dipole_fit/inv_guess_data.h>`, `InvGuessData` | `<mne/inv/dipole_fit/dipole_guess_grid.h>`, `DipoleGuessGrid` |
| `dipoleFitFuncsRec`, `FitDipUserRec` | internal |
| `<mne/inv/hpi/inv_hpi_fit.h>`, `InvHpiFit`, `HpiFitResult` | `<mne/inv/hpi/hpi_fit.h>`, `HPIFit` |
| `CoilParam` | `HPICoilFit` |
| `<mne/inv/hpi/inv_hpi_fit_data.h>`, `InvHpiFitData`, `DipFitError` | `<mne/inv/hpi/hpi_dipole_fitter.h>`, `HPIDipoleFitter`, `HPIDipoleFitter::FitError` |
| `HPISortStruct` | internal |
| `<mne/inv/hpi/inv_hpi_data_updater.h>`, `InvHpiDataUpdater` | `<mne/inv/hpi/hpi_data_updater.h>`, `HPIDataUpdater` |
| `<mne/inv/hpi/inv_hpi_model_parameters.h>`, `InvHpiModelParameters` | `<mne/inv/hpi/hpi_model_parameters.h>`, `HPIModelParameters` |
| `<mne/inv/hpi/inv_sensor_set.h>`, `InvSensorSet`, `InvSensorSetCreator`, `Accuracy` | `<mne/inv/hpi/hpi_sensor_set.h>`, `HPISensorSet`, `HPISensorSetCreator`, `CoilAccuracy` |
| `<mne/inv/hpi/inv_signal_model.h>`, `InvSignalModel` | `<mne/inv/hpi/hpi_signal_model.h>`, `HPISignalModel` |
| `<mne/inv/minimum_norm/inv_minimum_norm.h>`, `InvMinimumNorm` | `<mne/inv/minimum_norm/minimum_norm.h>`, `MinimumNorm` |
| `<mne/inv/minimum_norm/inv_cmne.h>`, `InvCMNE`, `InvCMNEResult` | `<mne/inv/minimum_norm/cmne.h>`, `CMNE` |
| `<mne/inv/minimum_norm/inv_cmne_settings.h>`, `InvCMNESettings` | `<mne/inv/minimum_norm/cmne_settings.h>`, `CMNESettings` |
| `<mne/inv/rap_music/inv_dipole.h>`, `InvDipole`, `InvDipolePair` | `<mne/inv/rap_music/music_dipole.h>`, `MUSICDipole`, `MUSICDipolePair` |
| `<mne/inv/rap_music/inv_rap_music.h>`, `InvRapMusic`, `Pair` | `<mne/inv/rap_music/rap_music.h>`, `RAPMUSIC`, `RAPMUSIC::Pair` (protected) |
| `<mne/inv/rap_music/inv_pwl_rap_music.h>`, `InvPwlRapMusic` | `<mne/inv/rap_music/powell_rap_music.h>`, `PowellRAPMUSIC` |
| `<mne/inv/rap_music/inv_trap_music.h>`, `InvTrapMusic`, `TrapMusicDipole` | `<mne/inv/rap_music/trap_music.h>`, `TRAPMUSIC` (result as `Dipole`) |
| `<mne/inv/sparse/inv_gamma_map.h>`, `InvGammaMap`, `InvGammaMapResult` | `<mne/inv/sparse/gamma_map.h>`, `GammaMAP` |
| `<mne/inv/sparse/inv_mxne.h>`, `InvMxne`, `InvMxneResult` | `<mne/inv/sparse/mxne.h>`, `MxNE` |
| `<mne/inv/sparse/inv_tf_mxne.h>`, `InvTfMxne`, `InvTfMxneParams`, `InvTfMxneResult` | `<mne/inv/sparse/tf_mxne.h>`, `TFMxNE`, `TFMxNEParams` |

File-format classes write their acronym in capitals (T13.8): `FIFFStream`, `FIFFTag`, `FIFFDirNode`, `EDFReader`, ...;
the header names are unchanged. `FiffIO`, the raw and evoked data sets of one FIFF file read or written in one call, is
`FIFFFile` in `<mne/io/fiff/fiff_file.h>`; the FIFF constants of the former `fiff_file.h` are in
`<mne/io/fiff/fiff_constants.h>` beside the MNE extensions. The MNE-C covariance description (`CovDescription`,
`CovDefinition`) is data model and moved to `<mne/core/covariance_description.h>`; the `.ave`/`.cov` description parser
and the batch settings belong to `mne_process_raw` and left the SDK (T13.9). `FilterSettings` is removed (D31): no code
read it. The FIFF tag and block numbers, the file contents and the numbers are unchanged.

| Before | Now |
|---|---|
| `<mne/io/fiff/fiff_stream.h>`, `FiffStream` | `<mne/io/fiff/fiff_stream.h>`, `FIFFStream` |
| `<mne/io/fiff/fiff_tag.h>`, `FiffTag` | `<mne/io/fiff/fiff_tag.h>`, `FIFFTag` |
| `<mne/io/fiff/fiff_dir_node.h>`, `FiffDirNode` | `<mne/io/fiff/fiff_dir_node.h>`, `FIFFDirNode` |
| `<mne/io/fiff/fiff_dir_entry.h>`, `FiffDirEntry` | `<mne/io/fiff/fiff_dir_entry.h>`, `FIFFDirEntry` |
| `<mne/io/fiff/fiff_data_ref.h>`, `FiffDataRef` | `<mne/io/fiff/fiff_data_ref.h>`, `FIFFDataRef` |
| `<mne/io/fiff/fiff_id.h>`, `FiffId` | `<mne/io/fiff/fiff_id.h>`, `FIFFId` |
| `<mne/io/fiff/fiff_time.h>`, `FiffTime` | `<mne/io/fiff/fiff_time.h>`, `FIFFTime` |
| `<mne/io/fiff/fiff_explain.h>`, `FiffExplain` | `<mne/io/fiff/fiff_explain.h>`, `FIFFExplain` |
| `<mne/io/fiff/fiff_file_sharer.h>`, `FiffFileSharer` | `<mne/io/fiff/fiff_file_sharer.h>`, `FIFFFileSharer` |
| `<mne/io/fiff/fiff_raw_dir.h>`, `FiffRawDir` | `<mne/io/fiff/fiff_raw_dir.h>`, `FIFFRawDir` |
| `<mne/io/fiff/fiff_raw_io.h>`, `FiffRawSource` | `<mne/io/fiff/fiff_raw_io.h>`, `FIFFRawSource` |
| `<mne/io/fiff/fiff_sparse_matrix.h>`, `FiffSparseMatrix` | `<mne/io/fiff/fiff_sparse_matrix.h>`, `FIFFSparseMatrix` |
| `FiffEvokedFile` (internal) | `FIFFEvokedFile` |
| `<mne/io/fiff/fiff_io.h>`, `FiffIO` | `<mne/io/fiff/fiff_file.h>`, `FIFFFile` |
| `<mne/io/fiff/fiff_file.h>` (FIFF constants) | `<mne/io/fiff/fiff_constants.h>` |
| `<mne/io/edf/edf_reader.h>`, `EdfReader`, `EdfChannelInfo` | `<mne/io/edf/edf_reader.h>`, `EDFReader`, `EDFChannelInfo` |
| `<mne/io/process_description.h>`, `CovDescription`, `CovDefinition` | `<mne/core/covariance_description.h>`, `CovDescription`, `CovDefinition` |
| `<mne/io/description_parser.h>`, `DescriptionParser`; `ProcessingSettings` | in the tool `mne_process_raw` (not SDK API) |
| `FilterSettings` | removed |

The utility classes of `base` write their acronym in capitals (T13.8): `JSONObject`, `JSONArray`, `JSONValue`,
`JSONDocument`, `JSONParseError`, `JSONStreamParser`, `JSONHandler`, `CBORMap`, `CBORArray`, `CBORValue`,
`CBORParseError`, `XMLElement`, `SHA256`, `PNGText` and `RGB`. The headers, the JSON keys, the CBOR and XML
documents and the PNG files are unchanged.

| Before | Now |
|---|---|
| `<mne/base/json.h>`, `JsonObject`, `JsonArray`, `JsonValue`, `JsonDocument`, `JsonParseError` | `<mne/base/json.h>`, `JSONObject`, `JSONArray`, `JSONValue`, `JSONDocument`, `JSONParseError` |
| `<mne/base/json_stream_parser.h>`, `JsonStreamParser`, `JsonHandler` | `<mne/base/json_stream_parser.h>`, `JSONStreamParser`, `JSONHandler` |
| `<mne/base/cbor.h>`, `CborMap`, `CborArray`, `CborValue`, `CborParseError` | `<mne/base/cbor.h>`, `CBORMap`, `CBORArray`, `CBORValue`, `CBORParseError` |
| `<mne/base/xml.h>`, `XmlElement` | `<mne/base/xml.h>`, `XMLElement` |
| `<mne/base/sha256.h>`, `Sha256` | `<mne/base/sha256.h>`, `SHA256` |
| `<mne/base/raster_image.h>`, `PngText`, `Rgb` | `<mne/base/raster_image.h>`, `PNGText`, `RGB` |

Visualization classes are named by meaning, acronyms in capitals (T13.8, D34): the live-data classes are named for
what flows (`SensorStream`, `SourceStream`, `RawStreamBrowser`, ...) and live in `viz/brain/streams` (formerly
`viz/brain/realtime`); renamed headers are the class name in snake case. The Qt `ColorMap`, `Bar` and `Spline`
widgets converged onto the figures: colour a value with `viz::map_color(viz::Colormap::Jet, v)` (and
`qt::toQColor(...).rgba()` for a `QRgb`), draw histograms with `BarChart` and `SplinePlot` (paint them with
`qt::paintScene()` or export them with `FigureWriter`); `SplinePlot::place_thresholds()` and
`SplinePlot::move_threshold()` take over the threshold placement and the mouse picks of the former `Spline` widget,
which had no application user. `ShaderMode` is an `enum class` (`ShaderMode::Dipole`, ...), so its enumerators no
longer collide with `mne::Dipole`. The two `ItemRole` enums are `ChannelInfoItemRole` and `EvokedSetItemRole`. The
rendering is unchanged.

| Before | Now |
|---|---|
| `<mne/viz/host/rt_raw_browser.h>`, `RtRawBrowser` | `<mne/viz/host/raw_stream_browser.h>`, `RawStreamBrowser` |
| `<mne/viz/brain/realtime/rtsensorstream.h>`, `RtSensorStream` | `<mne/viz/brain/streams/sensor_stream.h>`, `SensorStream` |
| `<mne/viz/brain/realtime/rtsourcestream.h>`, `RtSourceStream` | `<mne/viz/brain/streams/source_stream.h>`, `SourceStream` |
| `<mne/viz/brain/realtime/rtsensordataworker.h>`, `RtSensorDataWorker` | `<mne/viz/brain/streams/sensor_data_worker.h>`, `SensorDataWorker` |
| `<mne/viz/brain/realtime/rtsourcedataworker.h>`, `RtSourceDataWorker` | `<mne/viz/brain/streams/source_data_worker.h>`, `SourceDataWorker` |
| `<mne/viz/brain/realtime/rtsensorinterpolationmatworker.h>`, `RtSensorInterpolationMatWorker` | `<mne/viz/brain/streams/sensor_interpolation_matrix_worker.h>`, `SensorInterpolationMatrixWorker` |
| `<mne/viz/brain/realtime/rtsourceinterpolationmatworker.h>`, `RtSourceInterpolationMatWorker` | `<mne/viz/brain/streams/source_interpolation_matrix_worker.h>`, `SourceInterpolationMatrixWorker` |
| `<mne/viz/brain/realtime/stcloadingworker.h>`, `StcLoadingWorker` | `<mne/viz/brain/streams/stc_loading_worker.h>`, `STCLoadingWorker` |
| `<mne/viz/brain/realtime/periodictask.h>`, `<.../sensorstreamsession.h>` | `<mne/viz/brain/streams/periodictask.h>`, `<.../sensorstreamsession.h>` |
| `<mne/viz/backends/qt/3d/scene/rtsensorstreammanager.h>`, `RtSensorStreamManager` | `<mne/viz/backends/qt/3d/scene/sensor_stream_manager.h>`, `SensorStreamManager` |
| `<mne/viz/backends/qt/3d/workers/rtsensordatacontroller.h>`, `RtSensorDataController` | `<mne/viz/backends/qt/3d/workers/sensor_data_controller.h>`, `SensorDataController` |
| `<mne/viz/backends/qt/3d/workers/rtsourcedatacontroller.h>`, `RtSourceDataController` | `<mne/viz/backends/qt/3d/workers/source_data_controller.h>`, `SourceDataController` |
| `<mne/viz/backends/qt/viewers/helpers/mneoperator.h>`, `MNEOperator` | `<mne/viz/backends/qt/viewers/helpers/preprocessing_operator.h>`, `PreprocessingOperator` |
| `<mne/viz/backends/qt/plots/tfplot.h>`, `TFplot` | `<mne/viz/backends/qt/plots/time_frequency_plot.h>`, `TimeFrequencyPlot` |
| `<mne/viz/backends/qt/plots/imagesc.h>`, `ImageSc` | `<mne/viz/backends/qt/plots/heatmap_plot.h>`, `HeatmapPlot` |
| `<mne/viz/backends/qt/plots/graph.h>`, `Graph` | `<mne/viz/backends/qt/plots/axes_widget.h>`, `AxesWidget` |
| `<mne/viz/backends/qt/plots/helpers/colormap.h>`, `qt::ColorMap` | `<mne/viz/figures/colormap.h>`, `Colormap`, `map_color()` |
| `<mne/viz/backends/qt/plots/bar.h>`, `qt::Bar` | `<mne/viz/figures/bar_chart.h>`, `BarChart` |
| `<mne/viz/backends/qt/plots/spline.h>`, `qt::Spline` | `<mne/viz/figures/spline_plot.h>`, `SplinePlot` |
| `<mne/viz/backends/qt/kit/surfaceview.h>`, `SurfaceView` | `<mne/viz/backends/qt/kit/render_surface_view.h>`, `RenderSurfaceView` |
| `<mne/viz/backends/qt/viewers/helpers/channelinfomodel.h>`, `ItemRole` | `<mne/viz/backends/qt/viewers/helpers/channel_info_model.h>`, `ChannelInfoItemRole` |
| `<mne/viz/backends/qt/viewers/helpers/evokedsetmodel.h>`, `ItemRole` | `<mne/viz/backends/qt/viewers/helpers/evoked_set_model.h>`, `EvokedSetItemRole` |
| `<mne/viz/brain/dataloader.h>`, `DataLoader` | `<mne/viz/brain/brain_data_loader.h>`, `BrainDataLoader` |
| `<mne/viz/brain/interpolation.h>`, `Interpolation` | `<mne/viz/brain/mesh_interpolation.h>`, `MeshInterpolation` |
| `<mne/viz/backends/qt/3d/model/items/bemtreeitem.h>`, `BemTreeItem` | `<mne/viz/backends/qt/3d/model/items/bem_tree_item.h>`, `BEMTreeItem` |
| `<mne/viz/backends/qt/viewers/helpers/bidsviewmodel.h>`, `BidsViewModel` | `<mne/viz/backends/qt/viewers/helpers/bids_view_model.h>`, `BIDSViewModel` |
| `<mne/viz/backends/qt/plots/helpers/svgwriter.h>`, `SvgWriter` | `<mne/viz/backends/qt/plots/helpers/svg_writer.h>`, `SVGWriter` |
| `<mne/viz/panels/bids_panel.h>`, `BidsPanel`; `<mne/viz/models/bids_tree.h>`, `BidsTree` | same headers, `BIDSPanel`, `BIDSTree` |
| `<mne/viz/panels/hpi_panel.h>`, `HpiPanel`; `<mne/viz/panels/sphara_panel.h>`, `SpharaPanel` | same headers, `HPIPanel`, `SPHARAPanel` |
| `<mne/viz/backends/sdl/sdl_host.h>`, `SdlHost`; `<mne/viz/figures/svg_renderer.h>`, `SvgOptions` | same headers, `SDLHost`, `SVGOptions` |
| `<mne/viz/gpu/gpu_frame.h>`, `GpuFrame`, `GpuBuffer`, `GpuPipeline`, `GpuTexture`, ... (`Gpu*`) | same header, `GPUFrame`, `GPUBuffer`, `GPUPipeline`, `GPUTexture`, ... (`GPU*`); `GpuStream`, `GpuStreamView` are `GPUStream`, `GPUStreamView` |
| `ShaderMode` enumerators `Standard`, `Holographic`, `Anatomical`, `Dipole`, `XRay`, `ShowNormals` | `ShaderMode::Standard`, `ShaderMode::Holographic`, ... |

### Code is reached or removed (T13.10, D31)

Every library class is now used by a tool, an application or an example (`scripts/quality/audit_reachability.py`:
732 of 732 classes reached; the ratchet in `reachability_policy.json` is empty). The ten classes nothing reached were
decided one by one: what has value of its own is made reachable where it belongs, what another class supersedes is
removed.

Made reachable:

- `SampleRange` (the result of `mapRangeExact()`, T2.15): `ex_acq_oddball` records 8 ECoG contacts at 2 kHz besides
  the EEG by default (`synthetic://?...&ecog=8`) and cuts every EEG epoch from the ECoG stream too, over the samples
  `mapRangeExact()` finds in its time span; it reports the P300 of the ECoG average next to the EEG one (the EEG
  results are unchanged). Any further stream with ECoG channels on the clock of the EEG is averaged alike.
- `BrainWindow`: `ex_fs_surface` shows the FreeSurfer surfaces in a `BrainWindow` on a `QGuiApplication`, the 3-D
  view without Qt Widgets. Fixed: a `BrainWindow` whose surface has no pixels (minimised, or Metal on the offscreen
  platform) no longer records into a missing drawable and crashes; it waits for a surface.
- `TimeFrequencyPanel`: `ex_tf_plot` cuts the trials of an event from the raw sample recording and shows the
  spectrogram of one trial of one channel, chosen in a `TimeFrequencyPanel` next to the plot (it showed one evoked
  channel before; options `--fileIn`, `--eve`, `--event`, `--channel` replace `--ave`, `--aveIdx`). New:
  `TimeFrequencyPanel::set_counts()` limits the trial and the row to the data shown, `select()` sets both and
  reports once.

Removed (no value of their own):

| Removed | Use instead |
|---|---|
| `MnaContainerFormat` (`<mne/mna/mna_types.h>`) | `MnaFile::read()` / `write()` choose JSON or CBOR by the extension (`.mna`, `.mnx`) |
| `BrainRenderer` (`<mne/viz/backends/qt/3d/view/brainrenderer.h>`, deprecated in 3.0.0) | `BrainViewCore`, which describes its frames with `viz::BrainFrameComposer` and records them with `RhiFrameRenderer` |
| `CameraController`, `CameraResult` (`<mne/viz/backends/qt/3d/input/cameracontroller.h>`) | `viz::OrbitCamera` (`<mne/viz/views/camera.h>`) |
| `SensorDataController` (`<mne/viz/backends/qt/3d/workers/sensor_data_controller.h>`) | `viz::SensorStream` with its callbacks, or `SensorStreamManager` for Qt signals |
| `SourceDataController` (`<mne/viz/backends/qt/3d/workers/source_data_controller.h>`) | `viz::SourceStream` with its callbacks, or `SourceEstimateManager` for Qt signals |
| `ScaleControl` (`<mne/viz/backends/qt/viewers/helpers/scalecontrol.h>`, `scalecontrol.ui`) | a `SettingField` with `Style::Slider` in a panel, shown by `SettingsPanel` |

### Breaking changes — MNE-C operators converge onto the data model (T13.11)

The MNE-C ports (dipole fit, forward solution, raw inverse/dipole tools) now use the data model
instead of their private duplicates. Removed classes and their replacements:

| Removed (3.0) | Replacement |
|---|---|
| `mne::InvEvent`, `mne::InvEventList` (`mne/inv/inv_event*.h`) | `mne::Events` + `read_events` / `write_events` (`mne/core`, `mne/io`) |
| `mne::InvMneData` (`mne/inv/inv_mne_data.h`) | `mne::SNREstimate` (`mne/inv/minimum_norm/snr_estimate.h`) |
| `MinimumNorm::mneData(evoked[, snr])` | `MinimumNorm::estimateSNR(evoked[, snr])` |
| `mne::InvNamedVector` | none (internal helper of the SSP projector) |
| `mne::InvChSelection` (`mne/inv/inv_ch_selection.h`) | `mne::ChannelSelection` (`mne/channels`) |
| `mne::InvDeriv`, `mne::InvDerivSet`, `mne::InvSparseNamedMatrix` | `mne::DerivationRule`, `mne::ChannelDerivation` (`mne/channels`) |
| `mne::FwdCTFCompData`, `mne::FwdCTFCompDataSet`, `mne::FwdNamedMatrix` (`mne/fwd/fwd_*.h`) | `mne::Compensation` (`Info::comps`) and `mne::NamedMatrix` (`mne/core`) |
| `mne::InvMeasData`, `mne::InvMeasDataSet` | `mne::Evoked` (`mne/core`) |
| `mne::InvRawInfo` | `mne::Info` (`InvRawData::info`, plus `raw_dir`, `buf_size`, `maxshield_data`) |
| `mne::InvRawBufDef` | `mne::InvRawData::Buffer` (nested) |

Moved headers (classes kept, still prefix offenders, see below):
`mne/inv/inv_cov_matrix.h`, `inv_proj_op.h`, `inv_raw_data.h`, `inv_filter_def.h` →
`mne/inv/dipole_fit/inv_cov_matrix.h`, `inv_proj_op.h`, `inv_raw_data.h`, `inv_filter_def.h`.

Changed signatures:

- `DipoleFit::fit_dipoles(dataname, const Evoked& data, …)` (was `InvMeasData*`);
  `DipoleFit::fit_dipoles_raw(…, InvRawData* raw, const ChannelSelection& sel, …)` (was `InvChSelection*`).
- `DipoleFitData::print_fields(…, const Evoked& data, …)`, `DipoleFitData::select_dipole_fit_noise_cov(…, const Evoked* meas, …)`,
  `DipoleFitData::setup_forward_model(d, const std::vector<Compensation>& comps, SensorCoilSet* comp_coils)`.
- `ConductorModel::compute_forward_meg(…, const std::vector<Compensation>& comps, …)` (was `FwdCTFCompDataSet*`).
- `ForwardCompensator::make_compensation` / `fwd_make_comp_data` take `const std::vector<Compensation>&`;
  `ForwardCompensator` holds `comp_matrix`, `comp_sel` and `comp_kind`. The `MNE_CTFV_*` compensation constants
  moved from `fwd_ctf_comp_data_set.h` to `mne/fwd/compute/forward_compensator.h`.
  `ForwardSolver` takes the compensation matrices from the measurement `Info` (`comps`).
- `InvRawData`: `open_file_comp` removed (use `open_file`; compensation switching of raw buffers is gone,
  apply `Compensation` on the data model when needed); derived channels (`attachDerivations`, `deriv`, `deriv_matched`) removed;
  `info` is an `mne::Info`; channel selections are matched with the static
  `InvRawData::match_channels(const ChannelSelection&, std::span<const ChannelInfo>)`, and
  `pick_data`, `pick_data_proj`, `pick_data_filt` take `const Eigen::VectorXi* picks` (nullptr = all channels).
- `InvProjOp::add_item(const FwdNamedMatrix&, …)` overload removed (use the `NamedMatrix` overload).
- `mne_make_derivations` writes the FIFF derivation block itself.

Kept with prefix (no data-model equivalent without changing numerics; `InvCovMatrix`, `InvProjOp`,
`InvRawData`, `InvFilterDef` are the single-precision MNE-C dipole-fit machinery and now live in `mne/inv/dipole_fit/`).

### Breaking changes — the last MNE-C operators of the dipole fit (T13.11)

The four MNE-C classes left in `mne/inv/dipole_fit/` are gone: the dipole fit holds its noise
covariance and its SSP in the data model, its raw reader is internal, and its filter settings
are named for what they are. Removed and renamed classes:

| Removed (3.0) | Replacement |
|---|---|
| `mne::InvCovMatrix` (`mne/inv/dipole_fit/inv_cov_matrix.h`) | `mne::Covariance` (`mne/core`), read with `mne::read_cov`; channel classes in `Covariance::chClass` (`FIFFV_MNE_COV_CH_*`) |
| `MNE_COV_CH_UNKNOWN`, `MNE_COV_CH_MEG_MAG`, `MNE_COV_CH_MEG_GRAD`, `MNE_COV_CH_EEG` | `FIFFV_MNE_COV_CH_UNKNOWN`, `FIFFV_MNE_COV_CH_MEG_MAG`, `FIFFV_MNE_COV_CH_MEG_GRAD`, `FIFFV_MNE_COV_CH_EEG` (`mne/core/constants.h`) |
| `mne::InvProjOp` (`mne/inv/dipole_fit/inv_proj_op.h`) | `std::vector<mne::Projection>` and the projector of `Projection::make_projector` (`mne/core`) |
| `mne::InvRawData` (`mne/inv/dipole_fit/inv_raw_data.h`) | none in the public API (internal to the dipole fit of raw data); read raw data with `mne::Raw` |
| `MNE_DEFAULT_TRIGGER_CH`, `MNE_ENV_TRIGGER_CH` | none (unused) |
| `mne::InvFilterDef` (`mne/inv/dipole_fit/inv_filter_def.h`) | `mne::DipoleFitFilterSettings` (`mne/inv/dipole_fit/dipole_fit_filter_settings.h`), same fields |

Changed members and signatures:

- `DipoleFitData::noise`, `DipoleFitData::noise_orig`: `std::optional<Covariance>` (were
  `std::unique_ptr<InvCovMatrix>`); the new `DipoleFitData::whitener` (`Eigen::MatrixXd`) whitens the
  data and the forward fields.
- `DipoleFitData::proj`: the SSP projector over the fit channels as an `Eigen::MatrixXd`, empty if none
  (was `std::unique_ptr<InvProjOp>`); the new `DipoleFitData::projs` holds the projection items and
  `DipoleFitData::nproj` the number of projection vectors.
- `DipoleFitData::ad_hoc_noise(…)` returns a diagonal `Covariance` (was `std::unique_ptr<InvCovMatrix>`).
- `DipoleFit::fit_dipoles_raw(…)` (both overloads) removed; `DipoleFit::calculateFit()` fits raw data
  when `DipoleFitSettings::is_raw` is set.
- `DipoleFitSettings::filter` is a `DipoleFitFilterSettings` (was `InvFilterDef`).
- The headers of `mne/inv/dipole_fit/detail/` are no longer installed.

Behaviour: the dipole fit applies its projector and whitener in double precision, and its projector is
made by `Projection::make_projector` (MNE-Python's `make_projector`) instead of MNE-C's single-precision
compilation. On the MNE-C oracle of `test_dipole_fit` the dipole positions are bit-identical; moments
differ by at most 4.5e-7 (relative), the goodness of fit by 1.8e-7 and khi2 by 8.5e-7 (relative).

### Access headers (T11.2)

Every library now has an access header that includes its complete public API: `<mne/<lib>/<lib>.h>`, named after the
library without its `mne_` prefix, so the bridges and backends have their own: `<mne/acq/fiff/acq_fiff.h>`,
`<mne/acq/lsl/acq_lsl.h>`, `<mne/viz/backends/qt/viz_qt.h>` and `<mne/viz/backends/sdl/viz_sdl.h>`. New are the access
headers of `base`, `math`, `network`, `pybridge`, `channels`, `bids`, `fs`, `mri`, `inv`, `dsp`, `ml`, `mna`, `stats` and
the four bridges and backends; `<mne/viz/viz.h>` now also includes the panels, hosts, brain, report and the remaining
views and models (129 public headers instead of 48) and still no Qt or SDL, which come only with the backends' access
headers. `<mne/ml/ml.h>` leaves out the ONNX Runtime backend (`ml/backends/onnx`), `<mne/acq/acq.h>` the optional
Eigen, DLPack and Polhemus coregistration headers, as before. Every access header is installed with the SDK, compiles on
its own, and is generated: `scripts/quality/check_headers.py --fix` rewrites the include list (sorted, grouped by
subfolder) and keeps the comment block, and CI fails on an access header that is missing, incomplete, not installed or
stale, and on a library the policy does not list. `<mne/acq/fiff/acq_fiff.h>` and `<mne/acq/lsl/acq_lsl.h>`, which
held the FIFF conversion and the LSL scheme before the renames of this release, are now the access headers of their
libraries and include `stream_info_conversion.h` and `lsl_backend.h`.

`<mne/inv/rap_music/music_dipole.h>` no longer includes its `.cpp` (which the SDK did not install, so the header did
not compile from an installed SDK); the template definitions are in the header. With that, the header no longer
places `using namespace Eigen;` into namespace `mne`: code that relied on it after `using namespace mne;` writes
`using namespace Eigen;` or qualifies the Eigen types.

### acq (D9, standard C++ public headers)

The Polhemus API of `mne_acq` takes and returns standard types, so no public header of `mne_acq` (`devices/` and
`devices/polhemus/` included) needs Eigen; Eigen stays an optional, header-only adapter. Positions and directions are
x, y, z in a `std::array<float, 3>`, orientations unit quaternions w, x, y, z in a `std::array<float, 4>` (the
channel order of a `polhemus://` stream), transforms homogeneous 4x4 matrices in a `std::array<float, 16>`,
column-major. `PolhemusCoregistration` computes as before with Eigen, now in a private implementation, so its
results are unchanged; it is movable but no longer copyable, and its nested `OpticalCalibSample` is private.
`<mne/acq/eigen_adapters.h>` converts: `toEigen()` (3-vector, 4x4 matrix), `toEigenQuaternion()` and `toArray()`.

| Before | Now |
|---|---|
| `DigitizedPoint::position` (`Eigen::Vector3f`) | `std::array<float, 3>` |
| `DigitizedPointSet::fiducial()`, `twin_fiducial()`, `set_position()`, `set_twin_fiducial()` with `Eigen::Vector3f` | with `std::array<float, 3>` |
| `PolhemusCoregistration::on_pose()`, `on_button()`, `set_tracker_to_device_offset()` with `Eigen::Vector3f`, `Eigen::Quaternionf` | with `std::array<float, 3>`, `std::array<float, 4>` (w, x, y, z) |
| `PolhemusCoregistration::device_to_world()`, `head_to_world()`, `head_to_device()`, `world_to_model()` (`Eigen::Matrix4f`) | `std::array<float, 16>`, column-major; `toEigen()` maps it back |
| `PolhemusCoregistration::pen_position()`, `pen_orientation()`, `probe_position()`, `probe_orientation()`, `pen_tip_offset()`, `model_fiducial()`, `model_vertex()`, `pen_vertex()`, `objective_center_local()`, `optical_axis_local()`, `optical_center_local()`, `tracker_to_device_translation()`, `tracker_to_device_rotation()`, and the setters `set_pen_tip_offset()`, `set_model_fiducial()`, `set_model_vertex()`, `apply_optical_axis_fine_adjust()`, `optical_ray_in_world()`, `optical_up_in_world()` | the same with `std::array` |
| `PolhemusCoregistration::Listener` callbacks with Eigen types | with `std::array` types |
| `PolhemusCoregistration::OpticalCalibSample` | private |

### Applications use Qt only in their user interface (T10.10)

MNE Inspect, MNE Align, MNE Anonymize GUI, MNE Dipole Fit and MNE Browse keep Qt in their windows; their models,
file I/O, threads and processing are standard C++ and are tested without a GUI. No application has a non-UI file
with Qt any more, and their Qt usage dropped (ceilings lowered in `qt_usage_policy.json`).

- **MNE Dipole Fit** fits without a Qt application object; `QApplication` exists only for the viewer (`--gui`).
- **MNE Anonymize GUI**: `SettingsControllerGui` is standard C++. It checks the input and output files with
  `std::filesystem`, reads and anonymizes through a `SettingsControllerGui::View` that the main window implements,
  and no longer creates the window; `main()` creates both and calls `MainWindow::setController()`.
- **MNE Align**: the digitizer is standard C++ (callbacks instead of signals; the main window polls it every 15 ms
  on its event loop) and reports poses as `std::array`. The QObject wrapper of the digitised points is gone. The
  processing of a session moved out of the widgets into `align_session.{h,cpp}`: device-to-head and head-to-MRI
  transforms from the fiducials, the ICP refinement with its fiducial residuals, and reading and writing
  digitisation and `-trans.fif` files.
- **MNE Inspect**: the electrode CSV and value tables are read in standard C++, and the MNA project code
  (resolving the files of an opened project, building the project to export) moved out of the main window into
  `inspect_project.{h,cpp}`. The demo fixtures no longer use or link Qt.
- **MNE Browse**: `FiffBlockReader` is no QObject; it reads blocks on the thread pool and delivers them through a
  callback on the owner's thread. `SessionFilter` takes and returns `std::string`. The data of the average and epoch
  tables is standard C++ (`AverageSets`, `EpochReview`); their Qt item models are thin adapters in the windows that
  show them. Item roles that nothing read are deleted.

`Mna` names the `.mna` project format and stays only on the class that reads and writes it, `MnaFile` (D34 rule 4,
amended 3 Dec 2026); the classes of the project document in `mne_mna` are named for what they are, like those of every
other library (T13.8). Their headers are the class names in snake case; `<mne/mna/mna.h>`, `<mne/mna/mna_file.h>`,
`<mne/mna/mna_global.h>` and `<mne/mna/mna_types.h>` keep their names, and the private JSON/CBOR array helpers of
`<mne/mna/mna_codec.h>` (namespace `mne::detail`) move to `<mne/mna/detail/struct_codec.h>` and out of the access
header. The format on disk is unchanged: keys, schema names, enum spellings and the `.mna`/`.mnx` extensions stay.
The test `test_mna_graph_execution` is now `test_pipeline_graph_execution`.

| Before | Now |
|---|---|
| `<mne/mna/mna_project.h>`, `MnaProject` | `<mne/mna/project.h>`, `Project` |
| `<mne/mna/mna_subject.h>`, `MnaSubject` | `<mne/mna/subject.h>`, `Subject` |
| `<mne/mna/mna_session.h>`, `MnaSession` | `<mne/mna/session.h>`, `Session` |
| `<mne/mna/mna_recording.h>`, `MnaRecording` | `<mne/mna/recording.h>`, `Recording` |
| `<mne/mna/mna_file_ref.h>`, `MnaFileRef` | `<mne/mna/project_file_ref.h>`, `ProjectFileRef` |
| `<mne/mna/mna_graph.h>`, `MnaGraph` | `<mne/mna/pipeline_graph.h>`, `PipelineGraph` |
| `<mne/mna/mna_node.h>`, `MnaNode` | `<mne/mna/pipeline_node.h>`, `PipelineNode` |
| `<mne/mna/mna_port.h>`, `MnaPort` | `<mne/mna/pipeline_port.h>`, `PipelinePort` |
| `<mne/mna/mna_param_tree.h>`, `MnaParamTree` | `<mne/mna/parameter_tree.h>`, `ParameterTree` |
| `<mne/mna/mna_param_binding.h>`, `MnaParamBinding` | `<mne/mna/parameter_binding.h>`, `ParameterBinding` |
| `<mne/mna/mna_script.h>`, `MnaScript` | `<mne/mna/pipeline_script.h>`, `PipelineScript` |
| `<mne/mna/mna_verification.h>`, `MnaVerification` | `<mne/mna/project_verification.h>`, `ProjectVerification` |
| `MnaVerificationCheck` (`<mne/mna/mna_verification.h>`) | `ProjectVerificationCheck` (`<mne/mna/project_verification.h>`) |
| `MnaVerificationResult` (`<mne/mna/mna_verification.h>`) | `ProjectVerificationResult` (`<mne/mna/project_verification.h>`) |
| `MnaProvenance` (`<mne/mna/mna_verification.h>`) | `Provenance` (`<mne/mna/project_verification.h>`) |
| `MnaFileRole` (`<mne/mna/mna_types.h>`) | `ProjectFileRole` |
| `MnaDataKind` (`<mne/mna/mna_types.h>`) | `PortDataKind` |
| `MnaPortDirection` (`<mne/mna/mna_types.h>`) | `PortDirection` |
| `MnaNodeExecMode` (`<mne/mna/mna_types.h>`) | `ExecutionMode` |
| `MnaValues` (`<mne/mna/mna_types.h>`) | `PortValues` |
| `<mne/mna/mna_codec.h>` (`mne::detail`, private) | `<mne/mna/detail/struct_codec.h>`, not in `<mne/mna/mna.h>` |

### ONNX Runtime backend as a library of its own (T13.5)

The ONNX Runtime backend of `mne_ml` is the library `mne_ml_onnx` (`src/libs/mne/ml/backends/onnx`, SDK component
`ml_onnx`, imported target `MNE-CPP::ml_onnx`, access header `<mne/ml/backends/onnx/ml_onnx.h>`); the include paths
of `ONNXModel` are unchanged. It is the only library that links ONNX Runtime, is built only when ONNX Runtime is found
(`USE_ONNXRUNTIME`), and defines `MNE_USE_ONNXRUNTIME` for the code that links it. `mne_ml` no longer links ONNX
Runtime or defines `MNE_USE_ONNXRUNTIME`, so `find_package(MNE-CPP COMPONENTS ml)` and every library above it build and
link without ONNX Runtime.

Backends register explicitly with the new `InferenceBackendRegistry` of `mne_ml` (`<mne/ml/inference_backend_registry.h>`):
a program that runs ONNX models links `mne_ml_onnx` and calls `mne::register_onnx_backend()` once; there is no static
initialiser, which a static link would drop. `InferenceBackendRegistry::instance().load(path)` loads a model file with
the backend registered for its extension and returns `Expected<std::unique_ptr<InferenceModel>>`: the model, or the
`Error` why not (`ErrorCode::Unsupported`, new in `<mne/base/error.h>`, when no registered backend loads the file;
`ErrorCode::Io` when it does not exist; `ErrorCode::Format` when the backend cannot load it). `InferenceModel` gains
`metadata(key)`, the value the exporter stored with the model (empty by default; `ONNXModel` returns the ONNX custom
metadata).

The contextual minimum norm (`CMNE::compute()`, `CMNE::applyCmne()`) loads its LSTM through `InferenceBackendRegistry`,
so `mne_inv` links neither `mne_ml_onnx` nor ONNX Runtime. A program that runs CMNE with an ONNX model registers the
backend first; without it CMNE logs "Cannot load CMNE model ...: no inference backend is registered for '.onnx' files"
and returns the dSPM estimate only, as for a model that cannot be loaded. `mne_compute_cmne`, the MNE Scan plugin
RtClustMne, the cortical-surface plugin of MNE Analyze, `ex_inverse_cmne` and `ex_ml` link `mne_ml_onnx` when it is
built and register it; `mne_compute_cmne --onnx` stops with an error in a build without ONNX Runtime. Built without
ONNX Runtime, `ONNXModel` no longer exists as a stub that fails at run time; code that uses it directly links
`mne_ml_onnx`.

| Before | Now |
|---|---|
| `ONNXModel` in `mne_ml` (`MLSHARED_EXPORT`), stub methods without ONNX Runtime | `ONNXModel` in `mne_ml_onnx` (`MLONNXSHARED_EXPORT`, `<mne/ml/backends/onnx/ml_onnx_global.h>`), built only with ONNX Runtime |
| `target_link_libraries(app mne_ml)` to run ONNX models | `target_link_libraries(app mne_ml_onnx)` and `mne::register_onnx_backend()` (`<mne/ml/backends/onnx/onnx_backend.h>`) |
| `ONNXModel model; model.load(path)` in library code | `InferenceBackendRegistry::instance().load(path)` |
| `static_cast<ONNXModel&>(model).metadata(key)` | `InferenceModel::metadata(key)` |
| `MNE_USE_ONNXRUNTIME` defined by `mne_ml` | defined by `mne_ml_onnx` |

### One access header per library in examples, tools and applications (T11.3, T11.4, T11.5)

Examples, tools and applications include one access header per library they use, like `import mne`:
`#include <mne/core/core.h>`, `#include <mne/inv/inv.h>` instead of `<mne/core/raw.h>` or
`<mne/inv/minimum_norm/cmne.h>` (decided 3 Dec 2026). Library code keeps the exact header of each class it uses and
never includes another library's access header; tests keep the exact headers of the unit they test. Headers an access
header leaves out (private ones and the opt-in `<mne/acq/eigen_adapters.h>` and Polhemus headers) are still included by
their own path. In MNE Analyze, MNE Inspect and MNE Scan, 35 files that need a single class of `mne_viz` or
`mne_viz_qt` keep that class's header, because `<mne/viz/viz.h>` and `<mne/viz/backends/qt/viz_qt.h>` are the most
expensive access headers. The guides, the manual pages and the API overviews show access headers too, and the contributor
guide (`contr-style.mdx`, "Which header to include") states which code includes which header.

`scripts/quality/check_headers.py` has a new rule `consumer`: a specific `<mne/<lib>/...>` include in `src/examples`,
`src/tools` or `src/apps` that the library's access header covers fails, except in the files listed in
`consumers.single_class_exceptions` of `header_policy.json` (one specific header of `mne_viz` and one of `mne_viz_qt`
each); an exception that no longer applies fails as well. The ceilings are 0 for all three areas.

Executables, plugins and application libraries with more than one C++ source now precompile the access headers of the
MNE-CPP libraries they link directly, next to the standard library, Eigen and Qt Core
(`mne_precompile_consumer_headers()` in `cmake/MnePrecompiledHeaders.cmake`); single-file executables get no precompiled
header. `MNE_PRECOMPILED_HEADERS=OFF` turns this off as before.

Every public header and every access header compiles on its own: with `-DMNE_HEADER_CHECK=ON` the build has a target
`<library>_header_check` per library and `mne_header_check` for all, which compile one generated file per header holding
only `#include <that header>`, linked as an SDK consumer links (the library plus the Qt modules and Eigen it and the
libraries below it use), without a precompiled header. All 540 headers of the 25 libraries built here pass with Apple
clang and with GCC 15 (libstdc++); the Linux job without precompiled headers (minimum Qt) builds them in CI.
`scripts/quality/measure_access_headers.py` measures what each access header costs (MNE-CPP headers and preprocessed
lines it pulls in, all lines, and the `-fsyntax-only` time) and writes `doc/release/v3.0.0/access-header-cost.{json,md}`,
which the release evidence bundle carries; the MNE-CPP headers and lines may not exceed the ceilings in
`scripts/quality/access_header_policy.json` (`--check`, in the same CI job). On an idle Apple M-series machine the
access headers parse in 0.2 s (`acq_lsl`) to 2.1 s (`viz_qt`); `viz.h` pulls in 203 MNE-CPP headers.

API pages generated by `scripts/doxy2mdx` show the access header of the class's library as the include line, followed
by the specific header for minimal includes (`Minimal include: #include <mne/inv/minimum_norm/cmne.h>`); the specific
header now carries its subfolder (pages showed `<mne/inv/cmne.h>` for `inv/minimum_norm/cmne.h`).

`mne_compute_raw_inverse` no longer defines its own `BIG_TIME`, which collided with `mne::BIG_TIME` once the tool
includes `<mne/inv/inv.h>`; the baseline window defaults are unchanged (10^6 s).

### Static builds: explicit registration, dead-code elimination, size check (T13.7, G15)

Loading a library no longer registers anything. The acquisition backends registered themselves through a
namespace-scope `Registrar` object, which a static link drops when nothing references its object file; these
objects are removed from `fiff://` (`mne_acq_fiff`), `lsl://` (`mne_acq_lsl`) and all thirteen device schemes of
`mne_acq` (`brainamp://`, `tmsi://`, `gusbamp://`, `eego://`, `neuromag://`, `polhemus://`, `ftbuffer://`,
`rtserver://`, `natus://`, `babymeg://`, `brainflow://`, `streaming_board://`, `brainflow_file://`). A program
calls the register function of each backend it uses, once, before it opens a URI of that scheme; the functions
are idempotent, thread-safe and return a `StreamError`. Only `synthetic://` is built into `DeviceRegistry`.
`register_onnx_backend()` of `mne_ml_onnx` was explicit already; `OperationRegistry` of `mne_engine` reads its
schemas from files when first used, `read_raw()` of `mne_io` picks the reader by extension and the `viz` backends
are classes a program creates, so none of them needed a change. In MNE Analyze Studio, the PSD and analysis
result renderers no longer register through a static initialiser; the workbench calls
`register_psd_result_renderer()` and `register_analysis_results_renderer()`.

`audit_reachability.py --check` now fails on library code that registers itself when the library is loaded (a
namespace-scope object whose type or initialiser registers with a `...Registry` class or calls a `register...`
function, or `Q_COREAPP_STARTUP_FUNCTION`); a backend is reached through its register function instead.

| Before | Now |
|---|---|
| `registerFiffScheme()` (`<mne/acq/fiff/fiff_replay_backend.h>`) | `register_fiff_scheme()` |
| `registerLslScheme()` (`<mne/acq/lsl/lsl_backend.h>`) | `register_lsl_scheme()` |
| `registerBrainAmpScheme()` (`<mne/acq/devices/device_schemes.h>`) | `register_brainamp_scheme()` |
| `registerTmsiScheme()` (`<mne/acq/devices/device_schemes.h>`) | `register_tmsi_scheme()` |
| linking `mne_acq_fiff`, `mne_acq_lsl` or `mne_acq` registers their schemes | the program calls `register_fiff_scheme()`, `register_lsl_scheme()`, `register_<device>_scheme()` or `register_device_schemes()`; without it `AcquisitionDevice::open()` returns `UnknownScheme` |

Static release builds drop what a program does not reference: with `BUILD_SHARED_LIBS=OFF`, the new CMake option
`MNE_DEAD_CODE_ELIMINATION` (default `ON`) compiles with `-ffunction-sections -fdata-sections` (`/Gy /Gw` on MSVC)
and links with `--gc-sections` (`-dead_strip` on macOS, `/OPT:REF /OPT:ICF` on MSVC) in the release
configurations. The Qt-free tree builds and passes its tests statically.

`test_acq_minimal_program` is the minimal acquisition program: standard C++ only, it registers `fiff://` and
`brainamp://`, checks that `DeviceRegistry` lists exactly `brainamp`, `fiff` and `synthetic`, records two seconds of
`synthetic://` to FIFF, replays the file through `fiff://`, reads a simulated BrainAmp and checks that `lsl://` is
unknown. It runs in every build (also under the sanitizers). The new CI job `StaticBuild` (Linux,
`_reusable-static.yml`, in the pull-request and staging workflows) builds and tests the Qt-free tree statically,
checks that the program loads no MNE-CPP library, writes its size to the step summary and the artifact
`static-size`, and fails when the stripped program grows beyond its ceiling in
`scripts/quality/static_size_policy.json` plus 5 % (`scripts/quality/check_static_size.py`; `--update` only lowers a
ceiling). Statically linked, it is 847 KiB as built and 679 KiB stripped on macOS (arm64, Apple clang), against
1.9 MiB stripped without dead-code elimination; the code of the backends it does not register (`tmsi://`,
`gusbamp://`, `eego://`, `lsl://`, ...) is not in the program.

### Consistency: imported targets, free functions, a page per library (T13.6)

**Breaking changes**

Every library is the imported target `MNE-CPP::<name>`, without the repeated `mne_` prefix, like `Qt6::Network`:
`MNE-CPP::inv` instead of `MNE-CPP::mne_inv`, `MNE-CPP::viz_qt`, `MNE-CPP::ml_onnx`, `MNE-CPP::acq_fiff`. The same name
is the `find_package` component (`find_package(MNE-CPP 3.0 REQUIRED COMPONENTS core io inv)`); components with the
`mne_` prefix are no longer accepted. In the build tree the targets keep their names (`mne_inv`) and have the alias
`MNE-CPP::inv`, so a project that adds MNE-CPP with `add_subdirectory` or `FetchContent` links the same names as one
that uses the SDK. There are no aliases for the old imported names (D28). The legacy variable `MNE_CPP_LIBRARIES`
still lists the library file names (`mne_io`, ...). The package config now also hands each library's MNE-CPP
dependencies to its users, as it did for Qt and Eigen: public headers include them (an `InverseOperator` holds the
`SourceSpaces` of `fwd`), so `target_link_libraries(app PRIVATE MNE-CPP::inv)` links. `viz_sdl`, which is not part of
the exported SDK yet, is no longer reported as a found component.

| Before | Now |
|---|---|
| `target_link_libraries(app PRIVATE MNE-CPP::mne_io MNE-CPP::mne_inv)` | `target_link_libraries(app PRIVATE MNE-CPP::io MNE-CPP::inv)` |
| `find_package(MNE-CPP COMPONENTS mne_io)` | `find_package(MNE-CPP COMPONENTS io)` |

Free functions are named in snake case in every library, as in `base` and MNE-Python (D19); member functions keep
their style. `scripts/quality/check_free_functions.py` fails CI on a free function at namespace scope of an installed
header whose name is not in snake case (functions in `detail` namespaces, operators and `qHash` excepted); there is
no allowlist. Library abbreviations are dropped where a name carried one (`acqPinThisThread()` is
`pin_this_thread()`, `acqErrorInfo()` is `stream_error_info()`), and `annotateMusclZscore()` takes MNE-Python's name
`annotate_muscle_zscore()`. The camera-preset wrappers of `<mne/viz/brain/viewstate.h>` duplicated the functions of
`<mne/viz/views/camera.h>` and are removed. The registration functions keep their behaviour and only change their
names (`register_brainamp_scheme()`, `register_tmsi_scheme()`, `register_fiff_scheme()`, `register_lsl_scheme()`).

| Before | Now | Library |
|---|---|---|
| `acqApplyThreadPolicy()` | `apply_thread_policy()` | acq |
| `acqClockDomainId()` | `clock_domain_id()` | acq |
| `acqCurrentCpu()` | `current_cpu()` | acq |
| `acqErrorInfo()` | `stream_error_info()` | acq |
| `acqNumaNodeCpus()` | `numa_node_cpus()` | acq |
| `acqPinThisThread()` | `pin_this_thread()` | acq |
| `acqSetThisThreadPriority()` | `set_this_thread_priority()` | acq |
| `bytesPerSample()` | `bytes_per_sample()` | acq |
| `decodeBits()` | `decode_bits()` | acq |
| `decodePart()` | `decode_part()` | acq |
| `encodeBits()` | `encode_bits()` | acq |
| `isComplex()` | `is_complex()` | acq |
| `mapRangeExact()` | `map_range_exact()` | acq |
| `mapSample()` | `map_sample()` | acq |
| `mapSampleExact()` | `map_sample_exact()` | acq |
| `registerBrainAmpScheme()` | `register_brainamp_scheme()` | acq |
| `registerTmsiScheme()` | `register_tmsi_scheme()` | acq |
| `sampleFormatName()` | `sample_format_name()` | acq |
| `toArray()` | `to_array()` | acq |
| `toDLPack()` | `to_dlpack()` | acq |
| `toEigen()` | `to_eigen()` | acq, viz_qt |
| `toEigenQuaternion()` | `to_eigen_quaternion()` | acq |
| `fromInfo()` | `from_info()` | acq_fiff |
| `registerFiffScheme()` | `register_fiff_scheme()` | acq_fiff |
| `toInfo()` | `to_info()` | acq_fiff |
| `registerLslScheme()` | `register_lsl_scheme()` | acq_lsl |
| `addReferenceChannels()` | `add_reference_channels()` | dsp |
| `annotateAmplitude()` | `annotate_amplitude()` | dsp |
| `annotateMusclZscore()` | `annotate_muscle_zscore()` | dsp |
| `computeBridgedElectrodes()` | `compute_bridged_electrodes()` | dsp |
| `computeElectricalDistance()` | `compute_electrical_distance()` | dsp |
| `computeFilteredAverage()` | `compute_filtered_average()` | dsp |
| `computeLofScores()` | `compute_lof_scores()` | dsp |
| `filterChpi()` | `filter_chpi()` | dsp |
| `filterData()` | `filter_data()` | dsp |
| `filterDataBlock()` | `filter_data_block()` | dsp |
| `filterFile()` | `filter_file()` | dsp |
| `findBadChannelsLof()` | `find_bad_channels_lof()` | dsp |
| `fixStimArtifact()` | `fix_stim_artifact()` | dsp |
| `makeSpharaProjector()` | `make_sphara_projector()` | dsp |
| `peakFinder()` | `peak_finder()` | dsp |
| `peakFinderMne()` | `peak_finder_mne()` | dsp |
| `peakProminences()` | `peak_prominences()` | dsp |
| `setBipolarReference()` | `set_bipolar_reference()` | dsp |
| `setEegReference()` | `set_eeg_reference()` | dsp |
| `simulateEvoked()` | `simulate_evoked()` | dsp |
| `simulateEvokedNoiseless()` | `simulate_evoked_noiseless()` | dsp |
| `simulateStc()` | `simulate_stc()` | dsp |
| `simulateStcFromWaveforms()` | `simulate_stc_from_waveforms()` | dsp |
| `FWD_IS_MEG_COIL()` | `is_meg_coil()` | fwd |
| `fromTokens()` | `from_tokens()` | inv |
| `tokenIds()` | `token_ids()` | inv |
| `tokenValues()` | `token_values()` | inv |
| `isHit()` | `is_hit()` | viz |
| `mneAnalyzeColor()` | `mne_analyze_color()` | viz |
| `modelMatrix()` | `model_matrix()` | viz |
| `normalizedVisualizationTarget()` | `normalized_visualization_target()` | viz |
| `packABGR()` | `pack_abgr()` | viz |
| `rotationTo()` | `rotation_to()` | viz |
| `segmentMatrix()` | `segment_matrix()` | viz |
| `sensorParentToKeyPrefix()` | `sensor_parent_to_key_prefix()` | viz |
| `sensorTypeToObjectKey()` | `sensor_type_to_object_key()` | viz |
| `shaderModeFromName()` | `shader_mode_from_name()` | viz |
| `shaderModeName()` | `shader_mode_name()` | viz |
| `storeColor()` | `store_color()` | viz |
| `storeMatrix()` | `store_matrix()` | viz |
| `toByteBuffer()` | `to_byte_buffer()` | viz |
| `visualizationModeFromName()` | `visualization_mode_from_name()` | viz |
| `visualizationModeName()` | `visualization_mode_name()` | viz |
| `applyTheme()` | `apply_theme()` | viz_qt |
| `paintScene()` | `paint_scene()` | viz_qt |
| `queuedDispatcher()` | `queued_dispatcher()` | viz_qt |
| `sceneTimestampMs()` | `scene_timestamp_ms()` | viz_qt |
| `themeStyleSheet()` | `theme_style_sheet()` | viz_qt |
| `toColor()` | `to_color()` | viz_qt |
| `toColors()` | `to_colors()` | viz_qt |
| `toQColor()` | `to_qcolor()` | viz_qt |
| `toQColors()` | `to_qcolors()` | viz_qt |
| `toQFont()` | `to_qfont()` | viz_qt |
| `toQMatrix()` | `to_qmatrix()` | viz_qt |
| `toQQuaternion()` | `to_qquaternion()` | viz_qt |
| `toQVector2D()` | `to_qvector2d()` | viz_qt |
| `toQVector3D()` | `to_qvector3d()` | viz_qt |
| `toSceneColor()` | `to_scene_color()` | viz_qt |
| `toSceneFont()` | `to_scene_font()` | viz_qt |
| `toSceneKeyEvent()` | `to_scene_key_event()` | viz_qt |
| `toSceneLineStyle()` | `to_scene_line_style()` | viz_qt |
| `toScenePointerEvent()` | `to_scene_pointer_event()` | viz_qt |
| `toSceneWheelEvent()` | `to_scene_wheel_event()` | viz_qt |
| `perspectivePresetRotation()` | `perspective_preset_rotation()` (`<mne/viz/views/camera.h>`) | viz |
| `multiViewPresetName()` | `view_preset_name()` (`<mne/viz/views/camera.h>`, returns `std::string_view`) | viz |
| `multiViewPresetOffset()` | `view_preset_rotation()` (`<mne/viz/views/camera.h>`) | viz |
| `multiViewPresetIsPerspective()` | `view_preset_is_perspective()` (`<mne/viz/views/camera.h>`) | viz |

Log messages that named the old functions name the new ones (`set_eeg_reference: no EEG channels found in info.`).

### HDF5 without libhdf5: the reader, the writer, h5io, MNE-Python's HDF5 objects, SNIRF and MATLAB v7.3 (D66, T29.1-T29.3)

- **HDF5 reader** (`mne_io`, `<mne/io/hdf5/hdf5_file.h>`): `HDF5File`, `HDF5Group`, `HDF5Dataset`, `HDF5Attribute`,
  `HDF5Datatype`, `HDF5Dataspace` and `HDF5Value`, after the HDF5 File Format Specification 3.0: superblocks 0-3,
  object headers 1 and 2, groups by symbol table and by link messages (compact and dense), attributes compact and
  dense, every datatype h5py and h5io write (integers, IEEE floats of 2, 4 and 8 bytes in both byte orders, strings of
  fixed and variable length, compounds with h5py's complex numbers, enums with h5py's bool, opaque, references,
  variable-length sequences, arrays), compact, contiguous and chunked layouts with every chunk index (version 1 and 2
  B-trees, single chunk, implicit, fixed and extensible arrays), deflate, shuffle and Fletcher-32, and block reads.
  Damaged files give an `mne::Error`, never a crash (`test_io_hdf5_fuzz`: 4800 mutations per run, 36000 under
  AddressSanitizer and UndefinedBehaviorSanitizer).
- **HDF5 writer** (`<mne/io/hdf5/hdf5_writer.h>`): `HDF5Writer` writes what h5py writes by default (superblock 0,
  symbol-table groups, attributes, contiguous and chunked datasets with deflate and shuffle, variable-length strings,
  h5py's complex and bool); h5py reads the files with identical values.
- **h5io** (`<mne/io/hdf5/h5io.h>`): `read_h5io()` and `write_h5io()` map h5io's Python objects (dict, list, tuple,
  None, bool, int, float, str, datetime, date, timezone, numpy arrays and scalars, scipy.sparse, JSON) to `H5ioValue`
  and back; h5io reads what MNE-CPP writes as it reads its own files.
- **Decoders** (`mne_dsp`, `<mne/dsp/decoder_io.h>`): `read_csp`, `read_spoc`, `read_ssd`, `read_xdawn_transformer`
  and `write_csp`, `write_spoc`, `write_ssd`, `write_xdawn_transformer` for MNE-Python's decoder files;
  `CSP::fromDecomposition`, `SPoC::fromDecomposition`, `SSD::fromDecomposition` and `XdawnTransformer` (`xdawn.h`)
  transform as MNE-Python does (filters and patterns identical, transforms within 1e-15). The parity matrix counts
  247 APIs at parity (243 before), 26.3 % of the 940 in scope; the decoding area 15.4 % (0 before).
- **MNE-Python's HDF5 objects** (T29.2), each read and written, MNE-CPP's files read back by MNE-Python:
  source estimates of every kind (`read_source_estimate_h5()`, `write_source_estimate_h5()`, `<mne/inv/source_estimate_h5.h>`)
  with the new `MixedSourceEstimate` (`surface()`, `volume()`); time-frequency power, spectra and cross-spectral densities
  (`read_tfrs()`, `write_tfr()`, `write_tfrs()`, `read_spectrum()`, `write_spectrum()`, `read_csd()`, `write_csd()`,
  `<mne/dsp/tfr/tfr_io.h>`) with the new `EpochsTFR` and `EpochsSpectrum` (`average()`), and `AverageTFR`, `Spectrum`
  and `CrossSpectralDensity` keep MNE-Python's info, method, channel names and frequency bins; `read_eog_regression()`
  and `write_eog_regression()` (`EOGRegression::fromCoefficients`); `read_beamformer()` and `write_beamformer()` for LCMV
  and DICS; `read_source_morph()` and `write_source_morph()` for surface and volume morphs (`SourceMorphSettings`).
  MNE-Python's `Info`, projectors and covariances in h5io's mapping: `<mne/io/hdf5/h5io_info.h>`. Bit for bit what
  MNE-Python reads; where the auditory dSPM, the beamformer outputs and the morphed estimates peak, as MNE-Python.
- **Formats on HDF5** (T29.3): `read_raw_snirf()` and `write_raw_snirf()` (as `mne_nirs.io.write_raw_snirf`), equal to
  MNE-Python on the SNIRF files of its testing data; `read_mat_v73()` for MATLAB v7.3 MAT-files; `read_raw_eeglab()` and
  `read_epochs_eeglab()` for EEGLAB `.set` files in MATLAB v7.3 format (those of MATLAB v5 to v7 are not read yet);
  `read_raw()` opens `.snirf` and `.set` files. The HDF5 reader decodes the scale-offset filter.
- MNE Analyze and MNE Inspect open all of them: five new file kinds (`time_frequency`, `spectrum`,
  `cross_spectral_density`, `source_morph`, `beamformer`) found by MNE-Python's file names or, named otherwise, by the
  keys in the file; the file inspector shows the groups and datasets of every HDF5 file; an `-stc.h5` estimate of both
  hemispheres opens on the cortex; MNE Inspect previews spectra and time-frequency power.
- Where MNE-Python 1.13.2 is wrong, MNE-CPP does it right (documented in the tests): `read_source_estimate` sorts
  the vertices of only the first two source spaces; `read_eog_regression` leaves `info_` a dict, so `apply()` fails;
  `read_raw_snirf` divides the landmarks by the length unit; `read_raw_eeglab` leaves the fiducials of
  `EEG.chaninfo.nodatchans` in EEGLAB's frame and unit.
- Coverage: `test_io_hdf5` covers every datatype, value kind and writer refusal and the files h5io did not write;
  `test_io_hdf5_fuzz` damages each structure with a signature field by field with its checksum made to match; the
  readers of T29.2 and T29.3 are tested on crafted MAT, EEGLAB and SNIRF files and on MNE-Python's files changed one
  key at a time (`src/tests/common/h5io_variants.h`). The HDF5 core rises from 85.5 % to 93.3 % line coverage, the
  new readers to 85-100 % (llvm-cov, without MNE-Python's testing data), which restores the mne_io floors.
- The parity matrix counts 264 APIs at parity (247 before), 28.1 % of the 940 in scope (26.3 % before);
  time_frequency 14.9 % (3.0 %), source_imaging 32.7 % (25.5 %), io 19.2 % (17.3 %). dipy 1.12.1 and pymatreader 1.3.2
  join the reference environment of the fixture generators.
- `mne_base`: `deflate_compress()` and `deflate_decompress()` (`byte_stream.h`), on the zlib it already links; no new
  dependency, the SOUP list is unchanged. h5py 3.16.0 and h5io 0.2.6 join the reference environment of the fixture
  generators (`reference_lock.json`). Developer page: [HDF5](doc/website/docs/development/hdf5.mdx).

### SDL3 pinned, CI configurations by what they build, Qt vs SDL3 benchmark (D65)

- External dependencies stay few and small: each needs a reason, is pinned, built from source where shipped, confined
  to one target and trimmed to what is used (D65).
- SDL3 3.4.22 is pinned (`SDL_VERSION`) and built by the Toolchain workflow (`toolchain sdl`) with only what
  `mne_viz_sdl` calls: video, GPU, the software renderer, the file dialog and the tray; audio, camera, joystick,
  haptic, HIDAPI, power, sensor and OpenGL are off. Release packages and the launcher runtime ship it;
  WebAssembly keeps Emscripten's SDL3 port. `./init.sh --with-sdl` downloads it.
- CI jobs are named by what they build: UI build (Qt backend), UI build (SDL backend), No UI, WebAssembly (SDL
  backend) and Docs build (formerly Build & Test, Qt-free Linux, WebAssembly and NativeBuild). The new UI build (SDL
  backend) builds every application without Qt on Linux, macOS and Windows.
- `test_viz_backend_conformance --bench` (`run_benchmarks.py --suites viz`) draws the same 2-D and 3-D scenes through
  Qt and SDL3; SDL3 becomes the default backend once it is at least as fast in every scene (median and p95, D65).
  Qt stays the default until then.

### Update round before 3.0: MNE-Python 1.13.2 as the reference

- The MNE-Python reference of every oracle is mne 1.13.2 with mne-bids 0.21.0, numpy 2.5.5, scipy 1.18.1,
  scikit-learn 1.10.0 and nibabel 5.5.0 on Python 3.13 (from mne 1.11.0, mne-bids 0.17.0, numpy 2.2.6, scipy 1.15.3,
  scikit-learn 1.7.2 and nibabel 5.4.2 on Python 3.10, which is end of life; `scripts/parity/reference_lock.json`).
  Every fixture and oracle was regenerated, and every changed value traced to its cause (D45).
- **Breaking:** the standard montages are `colin27_1005`, `colin27_1020` and MNE-CPP's `colin27_1010`, as MNE-Python
  1.13 renamed `standard_1005` and `standard_1020` (`make_standard_montage()`, `digitize.montage` of MNE Digitize and
  MNE Scan). The positions are unchanged.
- MNE-CPP follows three fixes of MNE-Python: `FineCalibration::write` writes the bare channel number (`113`) as
  MaxFilter reads it; Maxwell filtering with fine calibration normalizes the coil axes (the calibrated basis moves by
  3e-5, tSSS by 4e-4 per channel; the bad channels found are the same); `ICA.find_bads_ecg` with ctps takes the fixed
  threshold 0.3 (`ICA::CTPS_AUTO_THRESHOLD`; `ICA::ctps_threshold()` is gone), so the infomax fits of the sample
  data mark 9 heart-beat components instead of 10 and 11.
- MNE-Python 1.13 maps fields with the Legendre series itself instead of a table, as MNE-CPP does: MNE Analyze's MEG
  field now agrees 70 to 110 times better (1.4e-6 of the largest value on the helmet). Dipole fits move by up to
  0.1 mm with SciPy's new COBYLA (same vertex and label); the EEG sphere forward of MNE-Python moves by 3e-4 with
  its looser Berg fit (MNE-CPP fits as MNE-C).
- MNE-Python 1.13.2 has a regression in the cross-validated log-likelihood of the `diagonal_fixed` covariance (its
  estimator loses `assume_centered` when scikit-learn clones it); the covariance oracle records the corrected value,
  which MNE-CPP computes.
- The parity matrix covers the 36 new APIs of the reference (1190); with the same 223 at parity the share is 23.7 % of
  940 in scope, and the ratchet floors are re-based to the new reference.

### The new APIs of MNE-Python 1.12/1.13 and MNE-BIDS 0.18-0.21

19 of the 27 new APIs in scope are at parity, each with an oracle test of MNE-Python 1.13.2 (mne-bids 0.21.0). The
parity share rises from 23.7 % to 25.9 % of 940 (243 at parity), the gap analysis from 53.8 % to 55.1 %, and the
ratchet floors with them.

- **ERP measures** (`stats/erp_measures.h`): `compute_erp_peak`, `compute_erp_area`,
  `compute_erp_fractional_peak_latency` and `compute_erp_fractional_area_latency` (`mne.stats.erp`).
- **Preprocessing:** `find_blinks` of eye-tracking pupil data (`mne.preprocessing.eyetracking.find_blinks`);
  `GradientRemover` and `remove_fmri_gradient_artifact` (average artifact subtraction of the fMRI gradient artifact);
  `reconstruct_proj` (`dsp/projection_reconstruction.h`) of raw data, epochs and evoked data, through the field of a
  sphere (`FieldMap::computeSensorMapping`) or the field covariance of a forward solution
  (`FieldMap::computeFieldCovarianceMapping`, `ReconstructionRank`).
- **Raw and epochs:** `read_raw_fif` reads the annotations of the file into `Raw::annotations` and MNE Browse shows
  them; `Raw::get_annotation_spans`; `Epochs::selection`, the drop log, `Epochs::artifactChannels` and
  `Epochs::resetIndex` (`mne.Epochs.reset_index`).
- **Anatomy and channels:** `label_adjacency` and `volume_label_adjacency` (the source spaces reader now reads the
  volume grid and its MRI); `read_meg_canonical_info` of the canonical MEG sensor sets.
- **io and BIDS:** `BCI2000Reader` and `read_raw_bci2k` (`read_raw` opens `.dat`); `read_participants` of
  `participants.tsv` with typed values; `deface_mri`; `copyfile_mef`.
- MNE-CPP computes what MNE-Python 1.13.2 intends where it errs, and the oracle tests document each case:
  `compute_frac_peak_latency` takes the first sample of the window above the fraction instead of the onset of the
  peak's deflection; `read_raw_bci2k` returns raw A/D values as volts (no `SourceChGain`/`SourceChOffset`) and
  ignores `ChannelNames`; `GradientRemover` reads a negative TR onset from the end of the data;
  `Raw.reconstruct_proj` and `Epochs.reconstruct_proj` raise `AttributeError`; `reconstruct_proj(forward=...)`
  forms the field covariance in float32 (a few percent off at the estimated rank) and adds the ranks of all channel
  types of a rank dict, also of those it does not reconstruct.
- **HED** (`core/hed_annotations.h`, `hed_schema.h`, `hed_string.h`): `HEDAnnotations` (`mne.HEDAnnotations`) keeps
  annotations with a HED string each, validated against the HED 8.3.0 schema bundled in `resources/hed` (CC BY 4.0,
  SOUP `hed-schema`) by `HEDSchema` and `HEDString` as hedtools 1.3.0 validates them (errors only, no definitions);
  error codes, messages and the sorted short and long forms equal hedtools' on 4460 strings.
- **MEF 3.0** (`io/mef/mef_reader.h`): `read_raw_mef` and `MEFReader` (`mne.io.read_raw_mef`) read MEF 3.0 sessions
  natively - RED blocks, AES-128 (FIPS 197, private to the reader) of level 1 and level 2 - and `read_raw` opens
  `.mefd`; native samples bit-exact with pymef 1.4.8.
- **Epochs files** (`io/fiff/fiff_epochs_io.h`, `io/bids/bids_epochs.h`): `read_epochs` (`mne.read_epochs`) reads
  `-epo.fif` with metadata, drop log, annotations and projectors into `EpochsFile`; `read_epochs_bids`
  (`mne_bids.read_epochs_bids`) reads epoched BIDS recordings (FIFF and EEGLAB epochs, EDF, BDF and BrainVision cut
  into trials). `ex_read_epochs --epo` shows it.
- **MATLAB v5 to v7** (`io/matlab/matlab_file.h`): `read_mat_v5` (and `read_mat`, which chooses it or
  `read_mat_v73`) reads level 5 MAT-files, so `read_raw_eeglab` and `read_epochs_eeglab` read EEGLAB files of every
  MATLAB version (compared with `scipy.io.loadmat` and MNE-Python). Damaged files are refused before anything is
  sized from them.
- **EDF and BDF in double precision:** `EDFReader` scales samples in double, as `mne.io.read_raw_edf`, instead of
  up to 1.3e-7 off in float.
- **`mne.gui.dipolefit`:** MNE Analyze's Dipoles step fits to chosen channels (`meg_type`, Vectorview `selection`,
  `channels`, `exclude`; bad channels left out) as `mne.fit_dipole(evoked.pick(...))`, keeps dipoles of several fits,
  compares them (`analyze.dipoles.keep`, `.kept`, `.forget`) and refits them together as xfit's multi-dipole model
  (`analyze.dipoles.refit`, `DipoleFit::calculateFixedFit`), in the panel, headless and for agents; within 0.14 mm of
  MNE-Python on the same channel subsets.
- With these (and `read_csp`, `read_spoc`, `read_ssd` and `read_xdawn_transformer` of TASK 29) all 27 new APIs in scope
  are at parity; the parity share of all APIs rises from 28.1 % to 28.8 % of 940
  (264 to 271 at parity, `read_raw_eeglab` and `read_epochs_eeglab` too), the gap analysis from 59.4 % to 60.3 %.
- Where MNE-Python 1.13.2 deviates from the MEF 3 specification `read_raw_mef` follows the specification: a negative
  units conversion factor inverts the values (MNE-Python takes 1.0), and records after a time discontinuity lie at
  their sample (MNE-Python places them later and drops one beyond the end); pymef cannot open level-1 passwords.
  `repr(mne.HEDAnnotations)` appends " ..." also to strings it did not shorten; `HEDAnnotations::summary()` does not.

### Release gates before 3.0

- **Damaged files:** `read_raw_mef` refuses a segment that claims more samples than its blocks hold; FIFF matrix tags
  are byte-swapped only within the tag (a damaged matrix tag of a big-endian file swapped past its end);
  `read_mat_v5` bounds the inflated size in 64 bits (WebAssembly).
- **Connectivity (FIX):** `GrangerCausality`, `PartialDirectedCoherence` and `DirectedTransferFunction` fit their
  MVAR model to all trials (`MVARModel::fit(std::span<const Eigen::MatrixXd>, int)`, each trial demeaned, no sample
  predicted from another trial) instead of to the trial average, which kept only the phase-locked part; Granger
  causality fits the two-channel model of each pair, as mne-connectivity does for one seed and one target, instead
  of using the model of all channels in Geweke's two-channel formula. `test_connectivity_directed` compares them
  with the closed forms of simulated VAR(1) processes (GC within 4e-4 nats, PDC 8e-3, DTF 5e-3) and Granger
  causality with `mne_connectivity.spectral_connectivity_epochs(method='gc')` 0.9.0 (within 0.02). PDC and DTF no
  longer claim a mne-connectivity counterpart, which has none.
- **Evidence (G6):** `InfoId` is compared with `info["meas_id"]` and `info["file_id"]`, `ConnectivityData` with
  `spectral_connectivity_epochs` (seven methods, within 2e-16), `EpochsSpectrum::fromArray` and
  `EpochsTFR::fromArray` (new, as `EpochsSpectrumArray` and `EpochsTFRArray`; `EpochsSpectrum::instType`) with
  MNE-Python 1.13.2, and `test_tool_conversion_extended` with MNE-Python's reading of the tool outputs stored in the
  tree, so CI no longer runs Python for it: 0 unverified claims and none compared live (270 cross-validated, 171
  tested).
- **Public API (G3):** `mne::BrainFlowStreamer` (`acq/devices/brainflow/brainflow_streamer.h`) is public, with a
  test and the BrainFlow round trip of `ex_acq_devices --brainflow`; `SharedLibrary`, `BeamformerCompute`,
  `EvokedValues`, `FilteredRawReader` and `AES128`, used only inside their libraries, are no longer exported. Every
  exported class is registered and every eligible API has an example.
- **Gallery (G11):** `ex_viz_sdl` publishes its views (raw browser, average layout, Welch spectra in 0.2 Hz bins,
  projectors panel) through the software renderer; every example publishes a figure.
- **Screenshots (G4):** 23 documentation screenshots are compared with goldens rendered in CI
  (`doc/website/screenshots/goldens`).
- **Evidence re-pinned (G1, G2)** from Staging run 50243551682: 92.41 % line and 70.16 % branch coverage
  (libraries 93.04 %, applications 89.78 %, tools 92.94 %), every registered test run on Linux, macOS and Windows;
  the coverage floors rose with it.

### Update round before 3.0: Qt 6.12.1, ONNX Runtime 1.32.0, the website and CI actions

- Qt 6.12.1, built by the Toolchain workflow with only qtbase and qtshadertools (D64); ONNX Runtime 1.32.0 built
  from microsoft/onnxruntime at v1.32.0 (fab30a4649, review approved in `scripts/ci/onnxruntime_pin.json`). Their
  archives are verified against `scripts/ci/toolchain_checksums.sha256`. The pin check of ONNX Runtime hashes the
  committed `cmake/deps.txt`, which Windows checks out with CRLF.
- The website on Docusaurus 3.10.2 and React 19; `npm audit` reports nothing (the Dependabot alerts of
  `doc/website/package-lock.json`).
- GitHub Actions on their current majors (checkout v7, setup-python v7, cache v6, codecov v7, setup-node v7).

### Update round before 3.0: Emscripten 7.0.5

- The browser builds use Emscripten 7.0.5 (from 6.0.12); its SDL3 port stays at SDL 3.4.2. Nothing in the flags or
  the code had to change (libc++ 23 drops transitive includes; MNE-CPP includes what it uses), and every target builds
  without a warning: the WebAssembly branch of `SharedMemorySegment` no longer has unreachable code. Emscripten 7
  targets Chrome 93, Firefox 92 and Safari 15.4 or newer.
- The pages draw pixel-identical frames in headless Chromium, MNE Analyze's dSPM of the sample data still peaks at lh
  vertex 70819 on the superior temporal gyrus (99.9 ms, 33.17), the first frame comes after 0.3 to 0.6 s as before,
  and the `.wasm` files grow by 0.4 to 0.7 % (MNE Analyze 11.29 to 11.35 MB, 3.91 to 3.92 MB compressed).
- ONNX Runtime stays off in the browser (D51); its WebAssembly archive is built with `EMSCRIPTEN_VERSION` and has to
  be rebuilt with 7.0.5 before a browser build links it (T20.10).

### CI: eight workflows, one pipeline (D64)

GitHub Actions is down from 24 workflows in the sidebar to eight: Staging, Pull Request, Release, Release Candidate,
Static Analysis, Dependency Guard, Toolchain and Signing Check; everything else is a `_reusable-*.yml`. Every pull
request and every push to `staging` runs one pipeline (`_reusable-ci.yml`) of five groups: Quality (all static gates,
now with the Qt usage ceilings on staging too and the SDL shader digest), Build & Test (Linux, macOS and Windows with
the one pinned Qt 6.12 and, on macOS and Windows, the SDL backend; Linux with the header check, the access header cost,
clang-tidy and on staging the coverage floor and regression gate), Qt-free Linux (the embedded build, the Qt-free SDK,
the static build with its size ratchet, the real-time standard and AcqBench in one job), Sanitizers and Browser & Docs
(WebAssembly with the Playwright smoke test, and one native build for the screenshots, the example figures and the
workflow scenarios, then the website). The minimum-Qt matrix (`QT_MIN_VERSION`, TestsMinQt, BuildMinQt) is gone; the
Qt-free SDK runs on Linux only (macOS and Windows build the same libraries in Build & Test).

Nightly, when `staging` moved, and on manual dispatch, Staging also runs AcqSoak, Benchmarks, the bit-for-bit SDL shader
check, onboarding (G8, was `onboarding.yml`) and the workflow agent (skipped with a notice: GitHub Models is retired),
and rebuilds `dev_build` once every Build & Test configuration compiled; a push no longer hands a release to a second
run. Release (`main.yml`) runs on tags only and also deploys the stable website and API docs and syncs the wiki (was
`wiki.yml`); its dispatch syncs the wiki, re-verifies a release or builds the SDK packages, which the Release Candidate
now gates on (was `sdk-packages.yml`). The release builds are `_reusable-release-{linux,macos,windows,installer,sdk}.yml`.
Toolchain (dispatch only) replaces BuildQtBinaries, BuildEigenArtifacts, BuildOnnxRuntimeArtifacts and Parity Fixtures;
its Qt is qtbase and qtshadertools only (the deployment tools are part of qtbase), without the Installer Framework Qt.
Static Analysis runs CodeQL and Coverity weekly; Coverity is skipped with a notice where `COVERITY_TOKEN` is missing
(the scheduled runs of forks failed with "Username/Password Authentication Failed"). Signing Check replaces the macOS
signing pipeline test and the SignPath test signing. Screenshot Regression (superseded by the doc shots, the example
figures and `test_tool_screenshot_regression`) and WasmTest (superseded by the SDL WebAssembly build) are deleted, and
Pull Request no longer runs on pushes to `feature/**` (forks dispatch it).

### Documentation

Every library has a module page, as Qt has per module: purpose, imported target and component, access header,
dependencies, class inventory and an example, in `doc/api_overviews/<library>.mdx`, which becomes the library's API
landing page (`/docs/api/<library>/`). New pages for `base`, `math`, `pybridge`, `lsl`, `bids`, `fs`, `mri`,
`network`, `acq`, `acq_fiff`, `acq_lsl` and `viz_sdl`; the existing pages use `find_package` and `MNE-CPP::<name>`, and
their examples compile (`io`, `fwd` fixed). `acq_fiff` and `acq_lsl` are modules of `doc/api_registry.json`; a library
without documented classes (`acq_lsl`) is its overview page in the API sidebar. `scripts/doxy2mdx/doxy2mdx.py` takes
the page of each library from `doc/api_overviews/<module>.mdx` and fails when one is missing;
`test_api_overviews.py` checks that every library under `src/libs/mne` has a registry module and a page with its
imported target, access header and an example.

### io holds data at rest, acq data in motion (D35)

`io` and `acq` serve the data model of `core`: `io` holds it at rest (files and datasets: `io/fiff`, `io/edf`,
`io/brainvision`, `io/bids`), `acq` holds it in motion (devices and live streams in both directions: `acq/devices`,
`acq/lsl`). The libraries `mne_lsl`, `mne_acq_lsl` and `mne_bids` (CMake components and imported targets `lsl`,
`acq_lsl`, `bids`, `MNE-CPP::lsl`, `MNE-CPP::acq_lsl`, `MNE-CPP::bids`) are removed; 3.0 has 23 libraries. Link
`mne_acq` (`MNE-CPP::acq`) for LSL and `mne_io` (`MNE-CPP::io`) for BIDS. Class and function names are unchanged.

LSL is standard C++ without exceptions like the rest of `mne_acq`: where liblsl throws, `LSLStreamInlet` returns an
error value. `mne_acq` gains no dependency (it links `mne_base` and `mne_network` already); `lsl://` is still
registered explicitly, so a static program that does not call `register_lsl_scheme()` contains no LSL code.
`mne_io` gains no dependency either: reading an iEEG implantation from BIDS, which needs `mne_channels`, moves to
`mne_channels`, which now links `mne_io` (privately) and is on level 4 of the layout, as is `mne_acq_fiff`, which
links `mne_io` instead of `mne_bids`.

| Before | Now |
|---|---|
| `mne_lsl`, `<mne/lsl/lsl.h>` | `mne_acq`, `<mne/acq/acq.h>` |
| `LSLStreamInfo`, `LSLChannelDescription`, `LSLChannelFormat`, `local_clock()` (`<mne/lsl/lsl_stream_info.h>`) | `<mne/acq/lsl/lsl_stream_info.h>` |
| `LSLStreamInlet` (`<mne/lsl/lsl_stream_inlet.h>`) | `<mne/acq/lsl/lsl_stream_inlet.h>` |
| `LSLStreamOutlet` (`<mne/lsl/lsl_stream_outlet.h>`) | `<mne/acq/lsl/lsl_stream_outlet.h>` |
| `resolve_streams()`, `resolve_stream()` (`<mne/lsl/lsl_stream_discovery.h>`) | `<mne/acq/lsl/lsl_stream_discovery.h>` |
| `void LSLStreamInlet::open_stream()`, throws `std::runtime_error` | `StreamError LSLStreamInlet::open_stream()`: `InvalidParameter` (no data host or port, no channel format), `DeviceNotFound` (outlet unreachable), `DeviceIo` (refused, protocol mismatch) |
| `LSLStreamInfo LSLStreamInlet::info(double)`, throws `std::runtime_error` | `StreamExpected<LSLStreamInfo> LSLStreamInlet::info(double)`, with the same error codes |
| `<mne/lsl/lsl_global.h>` (`LSLSHARED_EXPORT`) | removed (`ACQSHARED_EXPORT` of `<mne/acq/acq_global.h>`) |
| `mne_acq_lsl`, `<mne/acq/lsl/acq_lsl.h>` | `mne_acq`, `<mne/acq/acq.h>`; `register_lsl_scheme()` in `<mne/acq/lsl/lsl_backend.h>` |
| `<mne/acq/lsl/acq_lsl_global.h>` (`ACQLSLSHARED_EXPORT`) | removed (`ACQSHARED_EXPORT`) |
| `mne_acq_bench` without `lsl://` when `mne_acq_lsl` was not built | `--soak lsl` always available |
| `mne_bids`, `<mne/bids/bids.h>` | `mne_io`, `<mne/io/io.h>` |
| `BIDSPath`, `BIDSRawData`, `BIDSDatasetDescription`, `BIDSChannel`, `BIDSEvent`, `BIDSElectrode`, `BIDSCoordinateSystem`, `BIDSTSVFile` and the constants of `bids_const.h` (`<mne/bids/...>`) | `<mne/io/bids/...>` |
| `<mne/bids/bids_global.h>` (`BIDSSHARED_EXPORT`) | removed (`IOSHARED_EXPORT` of `<mne/io/io_global.h>`) |
| `read_implantation_bids()` (`<mne/bids/bids_implantation.h>`, `mne_bids`) | `<mne/channels/ieeg/bids_implantation.h>`, `mne_channels` (`<mne/channels/channels.h>`) |
| `mne_acq_fiff` links `mne_bids` | links `mne_io` |

The module pages of `lsl` and `acq_lsl` are part of the acquisition page, the BIDS page is part of the IO page, and
the Library Architecture page records the change. The quality policies move with the code: the traceability floor of
`acq` is the sum of `acq` and `lsl` (59), that of `io` the sum of `io` and `bids` (10); the coverage unit floors of
`lsl` (88) and `bids` (91) stay as floors of `src/libs/mne/acq/lsl/` and `src/libs/mne/io/bids/`; the access-header
ceilings of `mne_acq` grow with the LSL headers (27 headers, 1,700 lines) and its relative-include ceiling by the 15
includes of `acq/lsl`.

### A real-time capable ThreadPool; mne_base builds without exceptions (T14.3, D21)

`mne::ThreadPool` (`<mne/base/thread_pool.h>`) keeps its workers for its whole life and runs parallel loops without
allocating or locking: a loop is described in one of a fixed number of slots the pool allocates once and handed out
through atomics, the body is called through a function pointer instead of a `std::function`, idle workers spin for
`spin_duration()` (50 µs by default, `set_spin_duration()`; the spin yields the core every 64 rounds) and then sleep
on an atomic wait (futex on Linux, ulock on macOS, `WaitOnAddress` on Windows), and the caller wakes them with one
system call only if one sleeps. After the first loop, `parallel_for()` and `parallel_for_partitions()` allocate
nothing and take no mutex; `test_base_thread_pool` proves it with a counting `operator new` and, on macOS and Linux,
a library that counts every `pthread_mutex_lock` of the process. `submit()` and `parallel_map()` still allocate and
are for offline work.

Next to the guided scheduling (shrinking chunks, now taken with `fetch_add` instead of a compare-exchange loop),
`ThreadPool::Schedule::Fixed` gives every participating thread one contiguous partition, and the new
`parallel_for_partitions(begin, end, partitions, body)` calls `body(partition, first, last)` once per non-empty
partition whose bounds depend only on the range and the number of partitions; each thread works through its own
block of partitions first and then helps with the others, so a busy worker never holds a loop up. A reduction that
stores one partial result per partition and adds them in partition order is bit-identical for 1, 2, 4 and 8 threads
(tested). `pin_worker()`, `pin_workers()` and the free function `pin_current_thread()` pin threads to cores where
the platform allows it (Linux `pthread_setaffinity_np`, Windows `SetThreadAffinityMask`; macOS only takes an
affinity tag, which Apple silicon ignores) and report whether it worked.

A loop body must not throw: like a `std::thread` function, a body that throws now calls `std::terminate` (before,
`parallel_for()` rethrew the first exception). The pool has no `try` left, so `mne_base` builds with
`-fno-exceptions -fno-rtti` (D21); `Expected::value()` on an error logs the message as critical and aborts in such
builds. The new CI step "Embedded build without exceptions and RTTI" of the `StaticBuild` job builds `mne_base`,
`mne_network` and `mne_acq` statically with these flags (`scripts/ci/embedded`) and runs a program that uses them
(AC-T2.1-4). The sanitizer jobs run `test_base_thread_pool` under ThreadSanitizer and Address/UB sanitizers.

Offline users are not slower (`benchmarkAgainstReferencePool`, 10 threads on an Apple M-series machine shared with
other builds, median wall time): a 64-tap FIR filter over 306 channels of 20 000 samples takes the same time
(18-27 ms with either pool, within 5 % of each other in every run), 2 000 loops of 256 small items in a row take
15-32 ms instead of 38-88 ms.

| Before | Now |
|---|---|
| `parallel_for(begin, end, const std::function<void(std::size_t)>&)` rethrows the first exception of a body | `parallel_for(begin, end, body, schedule = Schedule::Guided)` takes any callable; a throwing body calls `std::terminate` |
| `ThreadPool` workers block on a mutex and condition variable per task and per loop | workers spin, then sleep on an atomic wait; loops take no lock and allocate nothing |
| - | `ThreadPool::Schedule`, `parallel_for_partitions()`, `pin_worker()`, `pin_workers()`, `set_spin_duration()`, `spin_duration()`, `pin_current_thread()` |
| `Expected::value()` needs exceptions | without exceptions it logs the error and aborts |

### The engine's core: Engine API, node interface, compiled executor (T14.4a)

`mne_engine` runs graphs of nodes block by block, offline and in real time, with the same nodes and the same
blocks. A node (`Node`, `<mne/engine/node.h>`) follows the real-time standard of T14.2 from the start:
`prepare(inputs, max_samples)` configures and allocates and returns its output signals or an `EngineError`;
`process(inputs, outputs)` runs once per block, is `noexcept` and `MNE_NONBLOCKING`, allocates nothing and returns a
`BlockResult` (`std::expected<void, EngineErrorCode>`); `reset()` clears the state without allocating; `spec()` names
the node's type and ports, its delay and whether its `process()` is allocation-free. `MNE_NONBLOCKING`
(`<mne/base/realtime.h>`) expands to `[[clang::nonblocking]]` where the compiler has it (Clang 20 and later) and to
nothing elsewhere. A block is a view of channels by samples in physical units and double precision, contiguous and
column major (`BlockView`, `BlockWriteView`, read as an `Eigen::Map` without a copy), with the index of its first
sample in the source stream and the sampling rate; the engine owns the memory. Sources (`SourceNode`) add
`acquire(timeout)`, where a real-time thread waits for the next block.

A graph is built in code (`NodeGraph`) or from an MNA document and compiled once (`CompiledGraph::compile`): every
input connected once, one source, no cycle, the nodes ordered and prepared, one buffer per output port allocated for
the longest block. `BlockExecutor::run()` then acquires and processes blocks on the calling thread until the stream
ends, `stop()` is called or a block limit is reached; a node that fails a block has its outputs zeroed and its error
counted (`RunStats`). `BlockExecutor::swap()` takes a graph compiled off the running thread and swaps it in between
two blocks: it must read from the same source node, so no sample is lost or repeated, and the nodes both graphs share
carry their state over; `CompileOptions::running` refuses to prepare a running node again. Graphs that no longer run
are freed on the control path, never on the running thread.

New nodes: `StreamSource` reads an `mne_acq` stream losslessly in blocks of the graph's length and decodes it into
physical units (`StreamSource::open(uri)` opens and owns the device, e.g. `fiff://file.fif?realtime=1`);
`RecordingSource` reads a raw file block by block with `Raw::read_raw_segment`, or data in memory, as fast as the
nodes compute; `FilterStream` filters causally with Butterworth sections (low-, high-, band-pass, band-stop), stimulus
channels unfiltered, and equals `IIRFilter::applySos` over the whole recording bit for bit for any block length.
`mne_engine` links `mne_acq` and `mne_acq_fiff` privately; its public headers include neither.

The stream nodes are nodes: `EvokedStream`, `CovarianceStream`, `NoisePSDStream`, `ConnectivityStream`,
`HeadPositionStream` and `SourceEstimateStream` derive from `Node`; their own API and numerics are unchanged.
`EvokedStream` averages without allocating: the recent samples sit in a ring, the epochs of every declared event code
in storage that `prepare()` allocates. Its new setting `event_codes` declares the codes, as `event_id` of
`mne.Epochs`; as a node it ignores other codes, and without declared codes it drops and counts them (`dropped()`),
while `update()` still adds a code when it first occurs. The evoked responses are computed when `evoked()` is read.
`EvokedStream(Settings)`, `CovarianceStream(double halfLife)` and `NoisePSDStream(fftLength, 0.0, blocks)` take the
measurement info or the sampling rate from their input in `prepare()`. `CovarianceStream::update()` takes an
`Eigen::Ref`; `EvokedStream::reset()`, `CovarianceStream::reset()`, `ConnectivityStream::reset()` and
`HeadPositionStream::reset()` are `noexcept` and allocate nothing (`HeadPositionStream` restarts its next fit from the
sensors). `CovarianceStream` (Eigen's rank update allocates its blocking buffers), `NoisePSDStream`,
`ConnectivityStream`, `HeadPositionStream` and `SourceEstimateStream` still allocate per block and say so
(`NodeSpec::allocation_free`), which `CompiledGraph::allocation_free()` reports; they are converted with T14.2.

MNA graphs run on the executor. `NodeRegistry` creates nodes by type from the attributes of an MNA node
(`stream_source`, `recording_source`, `filter_stream`, `evoked_stream`, `covariance_stream`, `noise_psd_stream`, and
`filter_bandpass`, the streaming form of the batch operation) and builds a `NodeGraph` from a `PipelineGraph`;
against a running graph it takes over the nodes whose id, type and attributes are unchanged, so a parameter change
replaces only the nodes it touches. `GraphExecutor::compile_stream()` checks a streaming graph, applies its parameter
tree and compiles it. Whole-recording operations stay batch operations of `GraphExecutor::execute()`, which now feeds
a graph-level input to the entry port that names it (`source_port_name`, or the port's own name).

| Before | Now |
|---|---|
| `GraphExecutor::start_stream(graph, factory)`, `GraphExecutor::stop_stream(context)`, `GraphExecutor::StreamContext`, `GraphExecutor::PluginFactory` | `GraphExecutor::compile_stream(graph, options, running, registry)` and `BlockExecutor` |

`Engine` (`<mne/engine/engine_api.h>`) is the one API of every frontend: it holds named data (`put`, `get`,
`get_as`, `release`, `handles`, `inspect` for a JSON summary without bulk data), runs commands of the
`OperationRegistry` on the calling thread (`dispatch(CommandInvocation)`: parameters checked and defaulted from the
schema, outputs held as `<id>/<port>`), records them (`history()`) and returns the history as an MNA graph that
`GraphExecutor::execute()` replays (`history_graph()`); `compile()` compiles a streaming MNA graph with its node
types. Jobs with progress and cancellation, setups, events and worker teams follow with T14.4b.

The acceptance of T14.4a is tested (`test_engine_executor`): the sample recording runs through a band-pass filter
into the averaging offline (from the file) and in real time (an unpaced and a paced `fiff://` replay) with
bit-identical evoked responses; two graphs swapped in during the real-time run lose no sample and the result stays
bit-identical; `process()` of the source, filter and averaging nodes allocates nothing, counted with a malloc hook
(macOS, glibc) and a replaced `operator new`. `test_engine_api` covers the `Engine`, the `NodeRegistry`, MNA graphs
and the remaining stream nodes as nodes. The example `ex_engine` builds and runs the graph both ways, swaps a node of
its own in during the run, builds the graph from an MNA document and draws both evoked responses on top of each other.

### One real-time standard, first part: acq, dsp and the engine nodes (T14.2)

The per-block functions of `mne_acq`, `mne_dsp` and the engine nodes are `noexcept` and `MNE_NONBLOCKING`
(`<mne/base/realtime.h>`, `[[clang::nonblocking]]` on Clang 20 and later): Clang's function effect analysis
(`-Wfunction-effects`) rejects allocation, locks and blocking calls in them at compile time, and RealtimeSanitizer
(`-fsanitize=realtime`) at run time. `mne_acq`: `StreamReader::release()`, `consumeIdle()`, `available()`,
`stats()`, `SampleBlockLease::release()` and its destructor, `StreamWriter::commit()`, `grant()`, `pushEvent()`,
`pushSegment()`, `setClock()`, `finish()`, `writePosition()`, `devicePosition()`, `space()`,
`earliestWritableSample()`, and `decode()`, `encode()`, `decode_bits()`, `encode_bits()`, `decode_part()`. The calls
that wait by contract (`acquire()`, `lease()`, `read()`, `beginWrite()`, `beginWriteAt()`, `waitForSpace()`) are not
marked. `StreamWriter::grant()` no longer waits at all: without space it returns `Timeout` at once (before, it made
one zero-length wait). `StreamError` declares its copy, move and destructor; the destructor is
`MNE_NONBLOCKING_CALLEE` (checked as nonblocking where a per-block function destroys an error, which never carries
context there, but no real-time entry point of its own). `mne_dsp`: `IIRFilter::runSection()`,
`IIRStreamFilter::process()` and `reset()` are `noexcept` and `MNE_NONBLOCKING` (the constructor is the prepare
step); the new `find_trigger_flanks_max()` and `find_trigger_flanks_grad()` find the flanks of one channel into
caller-owned storage without allocating, and `detect_trigger_flanks_max()` and `detect_trigger_flanks_grad()` are
built on them (same flanks; a negative burst length no longer loops forever).

The covariance, noise spectrum and source estimate nodes allocate nothing per block (`NodeSpec::allocation_free`
is true): `CovarianceStream` adds the outer products column by column instead of Eigen's rank update, which
allocated its blocking buffers on the heap for large blocks (equal to before within 1e-12, relative);
`NoisePSDStream::prepare()` allocates the samples of one estimate, the spectrum and the FFT plan (results
bit-identical); `SourceEstimateStream::prepare()` allocates the intermediate products, and the operator is applied in
64 x 64 tiles that Eigen packs on the stack (`apply()` uses the same kernel, so the node and `apply()` agree exactly;
equal to `MinimumNorm` within 1e-6 as before). `ConnectivityStream` and `HeadPositionStream` keep
`allocation_free = false`: the connectivity metrics keep running sums over the trials of the window and transform
each trial, with allocations, when it arrives, and the coil fit is an iterative solver; both run their per-block work
in a `RealtimeExemption` until their redesign (streaming cross-spectra, T14.5; the fit on an asynchronous side branch,
T14.4b).

`<mne/base/realtime.h>` documents the policy for Eigen, which the analysis cannot see through: per-block Eigen code
uses coefficient-wise expressions, assignments into preallocated blocks and maps, `lazyProduct()` and products of
tiles below `EIGEN_STACK_ALLOCATION_LIMIT`, in kernels between the new `MNE_NONBLOCKING_UNCHECKED_BEGIN` and
`MNE_NONBLOCKING_UNCHECKED_END`, so the compiler checks their callers and RealtimeSanitizer the kernels.
`MNE_NONBLOCKING_CALLEE` marks a function that is nonblocking when a real-time function calls it but may do more on
the control path, `RealtimeExemption` marks known allocations in nodes that are not allocation-free yet, and
`MNE_REALTIME_SANITIZER` is defined when RealtimeSanitizer is on. The new CI job `Realtime` (`_reusable-realtime.yml`, on pull requests,
staging and main) builds the real-time libraries and tests with Clang 21, `-Werror=function-effects` and
`-fsanitize=realtime`, and runs the acquisition replay, dsp, engine and real-time inverse tests and `ex_engine` under
RealtimeSanitizer; the one allowed call it would report, the futex wake-up of a waiting reader or writer, is listed
in `scripts/ci/realtime/rtsan_suppressions.txt`. `test_engine_executor` counts the allocations of a replayed graph with a covariance and a noise
spectrum node and of a source estimate graph: none.

`mne_ml` and `mne_inv` follow in the next part: the only `InferenceModel` is the ONNX Runtime model, whose `Run`
allocates and locks (stateful ONNX nodes with bound buffers, T14.5), and the per-block minimum-norm apply is
`SourceEstimateStream`'s; `OverlapAddFilter` (FFT blocks on the thread pool) gets its streaming FIR counterpart with
T14.5.

### The engine's executor: worker teams, parallel chains, several sources, degradation order, watchdog, setups (T14.4b)

With a thread pool (`CompileOptions::pool`, a `std::shared_ptr<ThreadPool>`), a compiled graph runs nodes that do not
depend on each other at the same time: per block, a fixed number of lanes (`CompileOptions::lanes`, by default as
many as the graph has nodes side by side, at most the pool's threads + 1) claims the nodes whose inputs are ready and
releases the nodes that read from them, with one barrier per block. A node may declare that its work splits into
independent units (`Node::partition_units()`, `Node::process_partition(inputs, outputs, first, end)`, both
`noexcept`, the latter `MNE_NONBLOCKING`); the executor then runs it on a team of the pool with fixed partitions
(`CompileOptions::team_size`, by default the pool's threads + 1). `FilterStream` declares its channels. Every node
still computes what it computes on one thread, so results are bit-identical to the sequential schedule, and a
block allocates nothing on any thread. On the acceptance graph (the sample recording through four band-pass filters
into four averages, blocks of 100 samples) four threads process the blocks 2.6–3.4 times faster than one (Apple M4,
under load from other builds). `CompiledGraph::lanes()` and `team(id)` say how a graph runs.

A graph may have several sources. The reference source (the first one added, or `CompileOptions::reference`) forms
the blocks; every other source delivers, per block, its samples in the time span of the reference's block through
the new `SourceNode::acquire_samples(samples, timeout)` (implemented by `RecordingSource` and `StreamSource`):
exactly by their clocks with `map_range_exact()` of `mne_acq` when both are phase-locked in one clock domain
(`SourceClock`, from `SourceNode::clock()` or declared with `NodeGraph::set_clock()`), otherwise nominally, with
samples 0 at the same instant and the nominal rates. Spans of successive blocks are adjacent, so no sample is lost
or repeated; samples of a source that started earlier are read and dropped. Every node reads from the nodes of one
source (blocks of different sources have different lengths); a swap keeps every source and the reference
(`CompiledGraph::same_sources()`); `SourceStats` counts what each source delivered. A graph with one source behaves
as before; a graph with several no longer fails to compile.

Each node carries a `NodePolicy` (`NodeGraph::set_policy()`, `<mne/engine/node_policy.h>`). Degradation order: with
`RunOptions::block_budget`, a run that exceeds the budget in `overload_blocks` blocks in a row degrades the graph one
step (`CompiledGraph::degrade()`), the nodes of degradation level 1 first, then level 2, each skipped or decimated
(`OverloadAction`) with every node that reads from it; `recovery_blocks` blocks under half the budget recover one
step. Sources and essential nodes are never degraded; a graph in which they would be does not compile. Watchdog: a
node with a budget is timed with the steady clock; after `overrun_limit` overruns in a row it is reported and, as
configured (`OverrunAction`), bypassed (its first input passes on) or stopped (its outputs are zero); essential nodes
are only reported. A node with a hang timeout that stays in `process()` longer is reported by the executor's watchdog
thread (`CompiledGraph::check_hangs()`) and stopped once it returns; an isolated node (`NodePolicy::isolated`, sinks
only) runs on a thread of its own with copies of its inputs and misses blocks while it is busy, so even a node that
never returns blocks nothing. Everything is reported as an `ExecutionEvent` through a lock-free ring
(`CompiledGraph::take_events()`, `BlockExecutor::take_events()`), with `NodeStats` per node (`node_stats(id)`) and the
new `RunStats` counters `overloads`, `degradations`, `recoveries` and `degradation`.

Setups are MNA documents. `EngineSetup` (`<mne/mna/engine_setup.h>`) holds a setup's sources (`SetupSource`: node
type, attributes, reference, declared clock), its streaming graph with the parameter tree, the policy of each node
(JSON, read by `node_policy_from_json()`), its named outputs (`SetupOutput`) and how it runs (`SetupExecution`:
block length, parallel, threads, lanes, team size, block budget, waits); `Project::setups` stores them in the same
`.mna` and `.mnx` files, under `"setups"` (projects without setups are written as before). `Engine::load_setup(setup)`
and `Engine::load_setup(file, name)` compile a setup into a `CompiledSetup` that runs (`run()`) and names its outputs
(`output(name)`). `GraphExecutor::instantiate_stream()` is the first half of `compile_stream()`, so a node graph can
get policies and clocks before it is compiled.

The acceptance of T14.4b is tested (`test_engine_scheduling`, `test_engine_setup`): the four-band graph is
bit-identical in every mode (teams and lanes, lanes only, teams only, pools of 1 to 5 workers) and allocates nothing
on any thread; two sources align nominally (1000 and 250 Hz, 1000 and 300 Hz) and by their clocks (an origin 12 ms
later and 8 ms earlier); an injected overload degrades level 1, then level 2 (decimated with the node that reads from
it), recovers in reverse order and never touches the source or the essential nodes; an overrunning node is bypassed,
stopped or reported; a hanging isolated node is reported and stopped while the graph runs on, a hanging node in the
chain is stopped once it returns; a setup with two sources round-trips through `.mna` and `.mnx` and runs from the
file, sequentially and on a pool, with the results of the same graph built in code. The new example
`ex_engine_setup` saves, loads and runs such a setup on the thread pool and draws the evoked responses of four bands.

### Examples renamed by what they do

Ten examples are named by what they do, as in the MNE-Python gallery. The CMake
target, the binary, the CTest entries (`ex_viz_sdl_panel`, `ex_viz_sdl_figure`, ...)
and the gallery page (`doc/website/docs/examples/<library>/<name>`) follow the new name.

| Before | Now |
|---|---|
| `ex_disp` | `ex_plot_raw` |
| `ex_disp_3D` | `ex_plot_source_estimate` |
| `ex_disp3d_scene` | `ex_brain_scene` |
| `ex_disp_plots` | `ex_plot_widgets` |
| `ex_read_fwd_disp_3D` | `ex_plot_forward` |
| `ex_mne_api` | `ex_bem_source_spaces` |
| `ex_fiff_api` | `ex_core_api` |
| `ex_dsp_rt` | `ex_engine_streams` |
| `ex_scene` | `ex_viz_figures` |
| `ex_scene_sdl` | `ex_viz_sdl` |

The qmake Qt Creator wizard for tests (`resources/wizards/mnecpp/test`) is removed;
the class, static class and CMake example wizards remain.

### Safety mechanisms for outputs to a person: detection, limits, fail silent, underrun to zero (T14.6, D36)

The engine and `mne_acq` provide mechanisms with safe defaults; the end application, a medical one in particular,
owns its risk controls (IEC 62304, ISO 14971) and may change them, and every change is declared in the setup document
so it can be audited. Every safety action is reported as an `ExecutionEvent`, whatever the settings.

Declarations. A node declares in its `NodeSpec` whether it is a model (`model`: its outputs are learned or estimated
decisions, such as ML inference or a decoder), which of its outputs carries its confidence in [0, 1] (`confidence`),
and what it delivers to a person (`person_output`, the new `PersonOutput`: `None`, `Sensory` for sound, light, images
and neurofeedback, `Stimulation` for electrical and magnetic stimulation). The new fields have defaults, so existing
nodes are unchanged.

Model-driven stimulation is the application's decision. `CompiledGraph::compile()` finds every path from a model node
to a stimulation output, directly or through other nodes, and lists one per model and output
(`CompiledGraph::model_stimulation_paths()`). By default the graph compiles; an application that must not stimulate
from a model sets `CompileOptions::safety` (`SafetyPolicy`) to `ModelStimulationRule::Refuse`, and the compile then
fails with `InvalidGraph` and a message that names the path (`decoder -> gain -> tacs`). Setup documents carry the
policy as `safety: {"model_to_stimulation": "refuse"}` (`EngineSetup::safety`, `safety_policy_from_json()`,
`safety_policy_to_json()`).

Outputs to a person are essential: neither they nor the nodes they read from are degraded, the watchdog never bypasses
or stops them, and they are neither sources nor isolated. A confidence port must be an output of a model;
`NodePolicy::confidence_threshold` (0: none) needs one.

Incidents and reactions. An output to a person is in an incident from the block in which it or a node it reads from
fails a block, exceeds its watchdog budget, hangs, is bypassed or stopped, or is a model whose confidence falls below
its threshold (NaN counts as below), or in which it would exceed the energy cap of its limit. By default it then
receives zeros instead of its inputs, so its device plays silence, until the explicit command
`CompiledGraph::resume_person_outputs()`; `BlockExecutor::swap()` keeps the incidents of the outputs a new graph shares
(`CompiledGraph::inherit_incidents()`). Per output, `NodePolicy::output` (`OutputSafety`) may choose another reaction
per cause (`on_fault`, `on_deadline`, `on_confidence`, `on_limit`: `SafetyReaction::Silence`, `Hold` the last value,
`Continue`, or `Handler`, the application's allocation-free `SafetyHandler` called in the block with what the output
would receive, set in `SafetyPolicy::handler` or `Engine::set_safety_handler()` for setups) and an automatic resume in
the first block without a cause (`ResumeMode::Automatic`). `CompiledGraph::in_incident(id)` and `person_outputs()`
show the state.

Limits. `OutputSafety::limit` (`OutputLimit`) clamps samples above an amplitude (NaN to 0) in the output's own copy of
its inputs, and caps the energy (sum of the squared samples of all channels times the sample period, unit^2 s) over
every sliding window of the given length: a block that would exceed it is an incident (`IncidentLimit`), by default
withheld. All checks run in the block before the readers are released, allocate nothing and are covered by
RealtimeSanitizer in the `Realtime` job.

Events: `IncidentFault`, `IncidentDeadline`, `IncidentConfidence`, `IncidentLimit` (node: the output, value: the node
that caused it), `ReactionTaken` (value: the `SafetyReaction`), `Resumed` (value: the `ResumeMode`), `Clamped` (once
per run of clamped blocks) and `HoldDeclared` (at compile). The JSON of a node policy reads and writes
`amplitude_limit`, `energy_limit`, `energy_window_ms`, `on_fault`, `on_deadline`, `on_confidence`, `on_limit`,
`resume` and `hold_on_underrun`.

`mne_acq`: outputs to a person underrun to zero by default. `reaches_person(StreamChannelKind)` and
`reaches_person(const StreamInfo&)` name the output kinds that reach a person (stimulation current and voltage, magnetic
stimulation, audio, light, MR transmit and gradient); `StreamWriter::create()`, `DeviceBackend::addOutputStream()` and
`StreamWriter::updateInfo()` refuse an implicit `UnderrunFill::HoldLast` for such a stream with `InvalidParameter` and
accept it when the application declares it (`StreamInfo::holdLastDeclared`; `OutputSafety::hold_on_underrun` in the
setup).

The acceptance is tested on a replay of the sample recording (`test_engine_safety`): a test per rule and policy, the
defaults (a fault, a missed deadline, a confidence below threshold and an exceeded energy cap each silence the output
in that very block, sequentially and on lanes of a thread pool, while a display branch goes on), each alternative
reaction, the automatic resume, the amplitude clamp, and the round trip of the policies through setup JSON.
`ex_engine` shows a listed and an application-refused model-to-stimulation graph and clamped neurofeedback that goes
silent when its decoder loses confidence.

### End-to-end latency: outputs recorded back, per-node timing, a budget ratchet in CI (T14.1)

Outputs are recorded back as channels. `mne::OutputCapture` (`<mne/acq/output_capture.h>`) plays an output stream
for its device and records every sample it emits, the underrun fill included, into an input stream
`<name>_capture` with the same channels, at the same sample index, together with the events pushed to the output
(`OutputCaptureStats` counts played, filled, recorded and lost samples). A backend creates it while opening with
`DeviceBackend::addCapturedOutputStream()` and calls `play()` on its device thread once per period, allocation-free
and without waiting. `synthetic://` has a new parameter `trigger_out` (default 0): with `trigger_out=1` it adds the
output stream `trigger_out` (one line `TRG OUT`, kind `TriggerOut`, at `sfreq`) and records it in
`trigger_out_capture` on the clock of the EEG/MEG stream; like a device with an output FIFO of one block it takes the
output of the next block's period before it hands over a block. The latency from an input sample to the output it
caused is then the difference of two sample indices on one clock.

Per-node timing from the cycle counter. `mne::CycleClock` (`<mne/base/cycle_clock.h>`) reads the processor's cycle
counter (rdtsc on x86-64, `cntvct_el0` on 64-bit ARM, the steady clock elsewhere) inline, without a system call, and
converts ticks to nanoseconds on the control side (`ns_per_tick()`, `to_nanoseconds()`). `mne::DurationHistogram`
(`<mne/base/duration_histogram.h>`) records durations into log-linear buckets in fixed memory (30 KiB, every value
within 1/128) and reports `DurationSummary`: count, min, p50, p99, p99.9, max and mean. A graph compiled with the new
`CompileOptions::timing` times every node's `process()` and every block on the cycle counter; the thread that ran
them writes the record into a single-producer ring of its own (one per lane, one per isolated node, one for the
blocks), allocating nothing and taking no lock. `CompiledGraph::collect_timing()` drains the rings into a histogram
per node and one for the blocks; the `BlockExecutor`'s watchdog thread calls it every `watchdog_period` and once at
the end of a run, so `NodeStats::timing` and `CompiledGraph::block_timing()` give the percentiles of the run, and
`lost_timings()` counts records a full ring dropped. The executor's block budget, the per-node watchdog and the
deadline incident of an output to a person (T14.6) now share one measurement per call on the cycle counter; the
steady clock is read only for nodes with a hang timeout. Budgets per node are declared in their `NodePolicy`
(`budget`), as before.

The new sink node `mne::TriggerOutput` (`<mne/engine/nodes/trigger_output.h>`, type `trigger_output`) watches one
channel (by default the first stimulus channel) and, at every rise to its threshold, writes a pulse of
`pulse_samples` samples and an event into an `mne_acq` output stream at the earliest sample the device still takes;
`fired()` and `missed()` count the pulses written and those without space. A trigger line marks time for devices
and reaches no person by itself, so its `NodeSpec::person_output` is `PersonOutput::None` and the safety rules for
outputs to a person (T14.6) do not apply to it; a device that turns pulses into stimulation is driven by a node that
declares `PersonOutput::Stimulation`. It is minimal on purpose, to be unified with the output sink of T14.5.

`mne_acq_bench --latency synthetic` (in builds with `mne_engine`) runs the graph replay -> filter -> trigger on
`synthetic://?trigger_out=1` (blocks of 10 samples at 5 kHz, a trial every 50 ms) paced in real time for
`--paced-seconds`, pairs every captured pulse with its trigger on the device clock, and reports the
amplifier-to-output latency as p50, p99 and p99.9, the time per block and per node with their budgets and overruns,
and the deadline misses (`missed`, `spurious`, pulses not written in time or committed after the device had passed
them); `--json` writes the report. The new `scripts/quality/check_latency_budget.py` checks a report against
`scripts/quality/latency_budget_policy.json`: per platform, ceilings for the gated percentiles of the end-to-end
latency, the block and each node with a headroom per group, the allowed share of missed and spurious pulses, and a
minimum number of trials; `--update` only lowers ceilings. The AcqSoak job of the staging workflow runs the bench for
two minutes on the synthetic leg and fails on a regression; the values are provisional (Darwin measured on an Apple
M4 under heavy load from parallel builds, Linux generous until the first CI runs re-pin it). Measured there: p50
3.19 ms (the block has to fill and the device's FIFO holds one block, so 2-4 ms is the floor of this setup), p99
8.0-8.6 ms, p99.9 16-23 ms; filter 2.0-2.3 us at p50 and 10-11 us at p99 per 2 ms block; 1.5% of the pulses were
committed too late under that load.

Compiled graphs pass the function effect analysis of the Realtime job again, including the safety code of T14.6:
the pool loops, the wake-up of an isolated node and the hang clock are explicit unchecked calls (they had made the
job fail since T14.4b). The Realtime job also runs `test_base_timing`, `test_acq_output_capture` and
`test_engine_latency` under RealtimeSanitizer.
Tests: `test_base_timing`, `test_acq_output_capture`, `test_engine_latency`, `test_mne_acq_latency`, and
`scripts/quality/tests/test_check_latency_budget.py`; `ex_base` shows `CycleClock` and `DurationHistogram`, `ex_engine`
the `OutputCapture` and the closed loop with its timing and latency.

### Streaming kernels and models (T14.5, and the rest of T14.2)

Causal streaming kernels in `mne_dsp`, each equal to its block-free reference and allocation-free per block (counted
in `test_dsp_streaming_kernels`): `minimum_phase_fir()` (`<mne/dsp/filter/fir_stream_filter.h>`) turns a linear-phase FIR design into the minimum-phase filter
of the same magnitude by the homomorphic method of `scipy.signal.minimum_phase` (equal to scipy within 3e-13; MNE-Python's
default 1-40 Hz band-pass at 1 kHz then peaks after 22 ms instead of 1650 ms). `FIRStreamFilter` filters blocks
causally with a history per channel, directly (bit-identical to the new block-free `fir_filter_causal()`) or, for
kernels longer than 64 taps, by FFT overlap-add on a plan made in the constructor (within 1e-12 of the output's
largest magnitude; 2e-15 measured for 3301 taps). `RecursiveCovariance` keeps a weighted mean and scatter with
exponential forgetting, updated block by block (equal to the new `exponentially_weighted_covariance()`, i.e.
`numpy.cov` with `aweights`, within 1e-12 for any split into blocks), on the rank-one kernels
`symmetric_rank_update()`, `symmetric_rank_one_update()`, `cholesky_rank_one_update()` (LINPACK update and downdate
of a Cholesky factor) and `inverse_rank_one_update()` (Sherman-Morrison). `CovarianceStream` is built on
`RecursiveCovariance` (results unchanged). `ex_dsp_streaming` shows them.

Denormals are flushed to zero on real-time threads: `DenormalFlushScope`, `denormals_flushed()` and
`flush_denormals()` in `<mne/base/denormal_flush.h>` set FTZ and DAZ in MXCSR on x86 and FZ in FPCR on arm64 (no-op
elsewhere), and `BlockExecutor::run()` holds a scope on its thread, the pool's workers while they run a block (lanes
and worker teams) and the threads of isolated nodes (`RunOptions::flush_denormals`, on by default; checked per thread
in `test_engine_scheduling`). A decaying IIR tail produces denormals without it and none with it; Apple silicon
computes with denormals at full speed, x86 does not.

`HeadPositionStream` fits asynchronously in engine graphs (`Settings::asynchronous`, on by default): `process()` writes
the block into the window and posts a due window to a fit thread of the node without allocating or waiting, so the
node is allocation-free; a fit due while one runs moves to a later block (`skipped_fits()`), fits come from
`take_fits()` (`HeadPositionFit`: the fit, its window's end sample, whether it was accepted), and waiting for each fit
(`wait_for_fits()`) gives exactly the fits of `update()`. `head_transform()` returns a copy. With
`asynchronous = false` the node fits on the engine's thread as before, for reproducible offline runs.
`ConnectivityStream` stays `allocation_free = false`: its metrics need every trial in order, and an allocation-free
version needs preallocated streaming spectra for every metric of `mne_connectivity`.

Stateful models with bound buffers: `InferenceModel::bind()` binds caller-owned buffers to the inputs and outputs
of a model once (`TensorBinding`, `TensorPort`, `InferencePlacement`) and returns a `BoundInference` whose `run()`
reads and writes them in place; `ONNXModel` does it with a session of its own and an ONNX Runtime IoBinding
(`input_ports()`, `output_ports()` describe the model). The engine node `InferenceStream` (`inference_stream` in the
node registry) copies each block into the data input, runs the model, writes the data output and carries state
outputs into state inputs, so a recurrent model continues across blocks (equal to the whole recording: exactly for a
model in memory, within 4e-15 for a float64 ONNX model, 1.2e-7 for float32); `prepare()` times each candidate
placement (operator threads, spinning) and keeps the fastest. The node's own work allocates nothing per block; ONNX
Runtime allocates inside `Run` (18 allocations per block for a small recurrent model, arena and memory pattern on),
so with an ONNX model the node reports `allocation_free = false` and runs the model in a `RealtimeExemption`.
`ex_engine_inference` runs a stateful ONNX model in a compiled graph.

Audio output as a clocked `mne_acq` output stream, on one output path with the trigger output of T14.1:
`simulated-audio://` (standard C++, registered by the new `register_simulated_audio_scheme()` or
`register_device_schemes()`, so a static program without it stays as small as before) plays one output stream,
"audio", period by period on a device clock through an `OutputCapture`, as `synthetic://?trigger_out=1` does: what the
application committed in time, zeros for the rest, recorded back in "audio_capture" and, given a target, written into a
file. It reports the jitter of its clock (p50, p99, p99.9, maximum) and the underrun frames as status controls.
`OutputCapture::setClock()` now publishes the device's clock to the output stream as well (as an output clock), the
one way a backend clocks an output stream, whose writer belongs to the application; `SampleStream` compares by
identity (`operator==`).

The engine's output sinks are one family: `StreamOutput` holds the stream's writer, never waits (a block without space
is dropped, `dropped_samples()`; a gap the device played as fill is counted, `underrun_samples()`), writes
`StreamOutputSettings::lead_samples` of silence before the first block and after a gap (for triggers: the delay of a
pulse after the earliest writable sample), and copies `StreamOutputSettings::hold_on_underrun`, set like the node's
`NodePolicy::output.hold_on_underrun`, into `StreamInfo::holdLastDeclared`. Nodes that write one stream share its
writer, so a graph swap may replace the node without ending the stream; the stream ends with the last of them (before,
destroying a `TriggerOutput` ended its stream for good, and a second node for the stream was refused). `SignalOutput`
plays rows of its input, scaled, continuously, and declares what it delivers to a person from its settings or from
the stream's channel kinds (`person_output_of()`: stimulation, else sensory for sound and light, else none);
`TriggerOutput` (T14.1) is built on the same base and declares `PersonOutput::None`. Both are in the node registry
(`signal_output`, `trigger_output`) and open their device by URI. `InferenceStream` is a model node
(`NodeSpec::model`), so a path from it to a stimulation output is listed by `model_stimulation_paths()` and its
fault silences the outputs to a person it feeds (tested with a `SignalOutput` on a stimulation stream).
`test_engine_signal_output` checks that the device plays exactly what the graph wrote and zeros elsewhere, that a
swap keeps the stream, and measures the output jitter of a real-time graph (synthetic:// to simulated-audio://,
periods of 8 ms, time-constraint thread on an Apple M-series machine: p50 11-15 us, p99 17-42 us, p99.9 34-120 us;
normal priority: p99 about 4 ms); `ex_engine_audio_output` plays EEG.

The `Realtime` CI job also builds and runs `test_dsp_streaming_kernels`, `test_engine_inference_stream`,
`test_engine_signal_output` and `ex_dsp_streaming` with `-Werror=function-effects` and under RealtimeSanitizer.

### Real-time wait on the thread pool (T14.2, T14.3, T14.4)

- **ENH:** `ThreadPool::parallel_for_partitions()` has an overload with a deadline for real-time callers: the calling
  thread works through its own partitions and every partition no other thread has started, then waits for the rest by
  spinning with the CPU's pause instruction (`pause` on x86, `isb` on AArch64). It never sleeps, yields or makes a
  blocking system call, however loaded the machine is, and returns whether the loop finished by the deadline. It
  allocates nothing and takes no lock; waking sleeping workers is one atomic notify that never waits. The offline
  path keeps spin-then-sleep; the thread that finishes a loop now wakes its caller only if the caller announced a
  sleep. Same partitions, bit-identical results.
- **ENH:** Compiled graphs run their lanes and teams on the real-time wait. `CompiledGraph::process()` takes the block
  budget (`RunOptions::block_budget`, passed by `BlockExecutor`) as the block's deadline: a node that returns later,
  on any thread, puts the outputs to a person downstream in a deadline incident (`IncidentDeadline`) within the block,
  as a node over its own budget does.
- **TEST:** The pool's real-time loop is tested for its partitions, bit-identical reductions, no allocation, a worker
  that returns past the deadline (the caller spins; no voluntary context switch on Linux) and more busy threads than
  cores; a two-branch graph on lanes and teams under that load equals the sequential schedule bit for bit
  (`test_engine_executor`); a late lane silences the output to a person within the block (`test_engine_safety`).
  The workarounds are gone: `test_engine_safety` runs its lanes case under RealtimeSanitizer, and
  `test_engine_latency` no longer exempts the barrier or restricts the graph to lanes.
- **CI:** The `Realtime` job also runs `test_base_thread_pool` and `test_engine_setup`; waking sleeping pool workers is
  suppressed by name (`mne::ThreadPool::State::wake_sleeping_workers`), like the wake-up of a waiting reader.
- **DOC:** `base/realtime.h`, `ThreadPool`, `CompiledGraph`, `BlockExecutor` and the neural-interface design page
  describe the real-time wait and the block deadline.

<!-- Fragment for CHANGELOG.md (CI fix of staging 30934e1802), section mne_base -->
- `<mne/base/error.h>` no longer includes `<mne/base/log.h>`: `Expected::value()` on an error in a build without
  exceptions calls the new `Error::log_and_abort()` (defined in mne_base), which logs the message as critical and
  aborts. Code that used `Log` through `error.h` alone includes `<mne/base/log.h>` itself. Every access header that
  includes `error.h` pulls in about 70 MNE-CPP lines less (mne_channels and mne_fs are back under their
  access-header ceilings).

### Closed-loop MRI prototype (TASK 4, N9a/P8)

New example `ex_mri_closed_loop`: a closed-loop MRI acquisition in one file, written against the C++23 standard
library only (no MNE-CPP library, no Eigen, no Qt), as the blueprint of the MRI streams of MNE Scan 3.0. Three
threads talk through lock-free SPSC rings:

- a reactive sequence engine (namespaces `units`, `reactive`, `solver`, `seq`): physical quantities whose dimension
  is part of the type (`10.0_us`, `15.0_deg`, `40.0_mT_per_m`, `150.0_T_per_m_per_s`), a graph of input and computed
  signals with dirty flags that recomputes only what a feedback value changes, without allocation, and a solver that
  fits every gradient lobe to the amplitude and slew-rate limits on the raster, derates the lobes that play at once on
  rotated axes, and keeps TE at its minimum. It emits one hardware block per TR (RF, gradient and ADC events) with an
  ISMRMRD-style trajectory header (k start and step, read/phase/slice directions, flags);
- a Bloch simulator server (`bloch`): a 16 x 16 brain phantom (gray matter, white matter, CSF at 3 T) of
  isochromats across the slice, RF nutation, gradient precession and relaxation on the 10 us raster, head motion,
  noisy complex k-space lines and a gradient monitor;
- an MNE Scan style client (`mnescan`): a sensor -> trajectory verification -> closed-loop feedback -> reconstruction
  plugin pipeline per line and a simulated EEG and head-tracking stream. A 15 degree head turn at TR 8 is corrected
  prospectively by rotating the gradient axes; an EEG trigger raises the flip angle from 15 to 30 degrees from TR 16 on.

The example compares the closed loop with an open loop and still-head scans (signal of the moved head 1.000 of the
still head, boost 1.41 after the trigger, fidelity 1.000 against 0.967 without correction), checks every trajectory
and the gradient limits, and writes its figure as a PNG of its own. Its ctest checks the exit code and these facts;
the Realtime CI job runs it under RealtimeSanitizer.

Tooling: `audit_example_figures.py` also counts an example's own `PNGFigureWriter::save` as a figure, and
`generate_examples.py` files an example that includes no MNE-CPP library under its registry `library`
("Libraries: none, the C++ standard library only").

### Workbench of the new MNE Scan, Clinical Calm design system (TASK 4, N9a/P2; T18.5, D37)

**Clinical Calm design tokens.** `viz::Theme` now holds the whole token set of the 3.0 applications: surfaces
(background, surface, raised, sunken, chrome, field), text levels, the MNE-blue accent with hover/pressed/subtle
variants, brand ice and lime, text-safe semantic colours (positive, warning, negative, info), the three IEC 60601-1-8
alarm priorities with their text colours, trace colours per channel type (`TraceType`, `trace_color()`), a spacing
scale (`space()`), radii, type sizes and elevations (`Elevation`, `ThemeShadow`, `shadow()`). The default theme is
**Clinic Light** (previously a neutral light theme); `Theme::dark()` is **Recording Dark** for dim rooms. Every text
token reaches WCAG AA (4.5:1) and every trace colour 3:1 on every surface of both themes, checked by
`test_viz_workbench` with the new free functions `relative_luminance()`, `contrast_ratio()`, `blend_over()` and
`with_alpha()`. FormView, SettingsForm panels and FigureView selection colours follow the new tokens (their goldens were
regenerated). `Canvas::draw_closed_bezier()` draws smooth closed outlines.

**Toolkit-free workbench (new `viz/workbench/`).** The Scan UI is drawn entirely by mne_viz; Qt and SDL only host it:
- `TileLayout`: the tile tree (split, tabbed stacks) with add, move, remove, maximise, detach/redock, arrange, divider
  drag and a versioned JSON form (`to_json()`/`from_json()`).
- `TileWorkspace`: a `RenderSurfaceClient` of tiles with header, tabs, view-kind switch, status chip and stream badge,
  floating quick controls (`QuickControl`: toggle, stepper, choice, action), tab drag and drop with dock targets,
  dividers, overflow menu (maximise, detach, split, close and custom entries), keyboard focus, and
  `DetachedTileView` for a tile in a window of its own (Dock button asks the host to dock it again).
- `WorkbenchShell`: application chrome around a workspace: identity, workflow steps, health chips, one Record control
  (idle/armed/recording/paused with elapsed time), icon rail with animated side panels, inspector with collapsible
  sections, event strip with markers, status bar, toasts, alert centre with the alarm priorities, modal confirmation
  dialogs with an acknowledgement for safety-critical actions, welcome screen with preset cards and recent setups,
  tooltips, shortcuts and Ctrl/Cmd+K.
- `CommandPalette`: fuzzy search (`fuzzy_match_score()`) over `PaletteEntry` (id, label, group, shortcut, enabled,
  description, icon), recently used first, keyboard navigation.
- Building blocks: `ChromePainter` (surfaces, buttons, chips, keycaps, focus rings, icons), an own SVG-path icon set
  (`Icon`, `draw_icon()`), `PopupMenu` with `MenuItemDescription` (also the source of native menus),
  `HitRegions`, `SurfaceCompositor` + `EmbeddedSurface` (composes child clients and cached layers into one frame).

**Controls generated from descriptions.** `ControlDescription` (new `<mne/viz/forms/control_description.h>`; bool,
int/double with range and unit, choice, text, command, status with severity) becomes SettingsForm fields with
`add_controls()`, is updated live with `update_control()`; `setting_field_of()` gives the field of one description. SettingsForm gains
the styles `Switch`, `Segmented` and `Select` and per-field `enabled`/`set_enabled()`; FormView draws them as switch,
slider with numeric field and unit, segmented control and select popup, with Tab focus traversal.

**Hosts.** `SDLHost` runs several windows in one event loop (`open_window()`, `close_window()`,
`set_window_closed_handler()`, `window_count()`), for detached tiles. New `viz::qt::WorkbenchWindow`
(`<mne/viz/backends/qt/kit/workbench_window.h>`): one RenderSurfaceView filling a QMainWindow, the native menu bar
(macOS global menu) built from `MenuItemDescription`, native file dialogs (`openFile()`, `saveFile()`) and a top-level
window per detached tile (`setWorkspace()`). `TileWorkspace::callbacks()` lets hosts chain their callbacks.

**Software renderer.** Full-viewport overlay quads are copied without the rasterizer (pixel-for-pixel textures and
single-texel fills), the depth buffer is made on first use and the final conversion writes bytes directly; opaque
display lists are rasterized in one pass. An unchanged 1600 x 1000 workbench frame drops from 3.8 s to about 90 ms at
a device pixel ratio of 2 and 21 ms at 1.

**Example and tests.** New `ex_viz_workbench`: the Record screen headless with frame times, `--mockups DIR` (the six
review screens in both themes at 1600 x 1000 @2x from the MNE sample data), `--window` in SDL windows and
`--detach TILE`. New `test_viz_workbench` (layout tree and JSON, divider and tab drag, maximise, detach/redock,
palette search and keys, generated controls, contrast, chrome goldens in both themes); `test_viz_qt_render_surface_view`
covers WorkbenchWindow.

**T18.5.** `ScaleControl` was already gone; `TimeRulerWidget` stays (used by mne_analyze_studio), as do MultiView,
MultiViewWindow, ProgressView and AbstractView (mne_analyze) and QuickControlView (2.x MNE Scan, until P7).

### Live engine: parameters, views, results, command registry, stream geometry (TASK 4, N9a/P1; T15.1, D38, D40)

**Typed live node parameters.** A node describes what may change while it runs as `NodeParameterInfo` (new
`<mne/engine/node_parameter.h>`, shaped like `DeviceControlInfo`: id, label, group, description, type `Bool`, `Int`,
`Double`, `Choice`, `Text` or `List`, unit, range, step, options, default, and `ParameterApply`: `Immediate`,
`BlockBoundary` or `Restart`). `Node` gains `parameters()`, `parameter()`, `stage_parameter()`, `replacement()`,
`published_results()` and `result_summary()` (defaults: none). A change never blocks the real-time thread: it is staged
on the caller's thread into a `ParameterChange` (which may allocate and compute, e.g. new filter sections), carried by
a preallocated lock-free mailbox of the `CompiledGraph` (`set_parameter(node, parameter, value, at)`, `at` = `kNow` or
a sample index), committed at the start of the first block at or after `at` (noexcept, `MNE_NONBLOCKING`, a swap),
reported as `ExecutionEventKind::ParameterCommitted` with its first sample and by `retire_parameters()` as a
`ParameterCommit`, and the replaced state is released on the control side. At most `kParameterCapacity` (64) changes
wait per graph; beyond, `set_parameter()` returns the new `EngineErrorCode::Busy`. A `Restart` parameter is applied by
`BlockExecutor::set_parameter()`: `CompiledGraph::rebuild()` compiles the graph again with a replacement node, every
other node taken over with its state, and swaps it in between two blocks without losing a sample. A swap commits the
pending changes of the graph it replaces. Changed values are kept in the node's attributes, so a graph compiled against
the running one takes the node over, and `CompiledGraph::store_parameters(ParameterTree&)` saves them into the setup,
which reloads with them. `NodeGraph::replace()` swaps a node of a graph. `NodeRegistry::register_node()` takes the
parameter descriptions of a type (`NodeRegistry::parameters(type)`), known before a node exists.

Adopted by `FilterStream` (type, order, cut-offs; the filter keeps its state when the number of sections stays),
`EvokedStream` (trigger threshold, averages (keeping the newest epochs), baseline and `reject_grad`, `reject_mag`,
`reject_eeg`, `reject_eog` at a block boundary; pre/post-stimulus, trigger channel and event codes by restart),
`CovarianceStream` (`publish_interval`, `half_life` by restart; the factory takes `half_life` 0 as unweighted),
`NoisePSDStream` (FFT length and blocks by restart) and `TriggerOutput` (threshold, event code). The `evoked_stream`
factory also reads `reject_<type>` attributes.

**Results without blocking.** `LatestValue<T>` (new `<mne/base/latest_value.h>`): a triple buffer with one real-time
writer and readers on any thread, preallocated, versioned and tagged. `EvokedStream` publishes its evoked responses
whenever an epoch is added (`latest(EvokedSet&)`), `CovarianceStream` its running covariance every
`publish_interval` seconds (`latest(Covariance&)`), each declared as a `PublishedResultInfo` (`ResultKind`) with a JSON
`result_summary()`.

**Views without blocking.** `DisplayOutput` (new node type `display_output`): a sink that copies its input, decimated
and reduced to a channel subset, into a `DisplayRing`, a single-producer single-consumer ring of frames with their
sample indices that a view reads on another thread; it never waits and counts overruns. The ring lives in a
`DisplayMemory` block from a `DisplayMemoryProvider` (heap by default); its header uses lock-free 64-bit atomics, so a
provider of named shared memory lets a reader in another process attach (`DisplayRing::attach()`).

**Command registry (T15.1, D40).** `CommandRegistry`, `CommandEntry`, `CommandError` (new
`<mne/engine/command_registry.h>`): one entry shape (id, label, group, menu path, default shortcut, description, kind,
parameters and result as JSON Schema 2020-12, user-interface hints, `when`, `enabled`, effects, apply, examples,
version, binding, handler); add, find, list by prefix or group, invoke with validated parameters and defaults,
structured errors (code, message, hint), a version counter with listeners, and `to_json()`. Adapters:
`add_operations()` (the `OperationRegistry`, run through an `Engine`), `add_device_controls()` (an opened
`AcquisitionDevice`, `devices/<device>/<control>`) and `add_node_parameters()` (the live parameters and published
results of a `BlockExecutor`'s graph, `pipeline/<node>/<parameter>`, through the mailbox). JSON Schema helpers in
`<mne/engine/command_schema.h>`: `node_parameter_schema()`, `check_json_schema()`, `apply_schema_defaults()`. CI
exports the registry (`ex_engine_live --registry-json`) and validates it with the new
`scripts/validate_command_registry.py`.

**Stream geometry (D38).** `StreamInfo::geometry` (`StreamGeometry`, `StreamGeometryKind`: none, image frame, volume,
k-space; frame shape, voxel size, voxel-to-millimetre affine, frame, k-space trajectory hook; channels are voxels, x
fastest) and `SignalInfo::geometry` (`SignalGeometry`); `StreamSource` carries it into the engine, and
`StreamWriter::create()` and `updateInfo()` refuse a geometry that does not fit the channels (`geometry_fits()`). FIFF
has no geometry: converted streams have none. `SignalInfo` has a fourth member: aggregate initialisations list
`.geometry = {}`.

New example `ex_engine_live`; new tests `test_engine_live`, `test_engine_command_registry`, `test_base_latest_value`
(also in the Realtime job under RealtimeSanitizer).

### For developers

**Tests**

The outputs of the MNE Scan 2.x processing plugins (averaging, covariance, hpi,
noisereduction, rtfwd, rtclustmne, neuronalconnectivity, writetofile) on a fixed
FIFF replay are kept as reference outputs in
`src/tests/test_scan2x_references/data` (1.4 MB; FIFF evoked/covariance files,
little-endian float64 arrays, one `manifest.json` per plugin with input range,
block size, settings, tolerances and what a replacement must reproduce). The
engine nodes that replace the plugins (`EvokedStream`, `CovarianceStream`,
`HeadPositionStream`, `NoiseReductionStream`, `ForwardStream`,
`SourceEstimateStream`, `ConnectivityStream`, `RecordingOutput`) are checked
against them (T4.2).

- `test_scan2x_capture` runs the 2.x plugins and compares with the references
  (label `parity`); with `MNE_SCAN2X_CAPTURE=<dir>` it writes them again. It is
  removed together with the plugins.
- `test_scan2x_references` checks every manifest and array without the plugins.
- `src/tests/common/scan2x_reference.h` loads the references and compares
  results with them, per row (`abs + rel * max|row|`) or over the whole array.
- The reference files are checksummed in `scripts/parity/fixtures.json`.

### MNE Scan icon (TASK 4)

- The macOS bundle icon of MNE Scan showed "Mx" (MNE-X, the application's name before 2014). It now shows the "Sc" icon
  of Windows and Linux, rendered from the original vector artwork and laid out on the rounded macOS tile with its blue
  frame (`mne_scan.icns`, `icon_mne_scan_1024x1024.png`).

### MNE Scan 3.0 acquisition service: `mne_scan --headless`, control channel, shared-memory views, recording (TASK 4/15, N9b/P5; T4.1–T4.5, T15, D37, D39–D42)

**`mne_scan` is now the Qt-free acquisition service of MNE Scan 3.0; the 2.x application is `mne_scan2`.** The new
`src/apps/mne_scan/core` (`mne_scan_core`: `ScanSession`, `ScanPresetTable`, `ScanEventLog`, `ScanClient`) and
`src/apps/mne_scan/app` (the `mne_scan` executable) build with and without Qt (`src/apps` is now added also when
`MNE_BUILD_QT=OFF`, then with `mne_scan` only). The 2.x executable, its libraries and plugins are unchanged apart from
the target name (`mne_scan` -> `mne_scan2`, bundle `mne_scan2.app`; `scripts/deploy/deploy.sh` follows).
`mne_scan --headless [project.mna] [--setup name] [--uri device] [--duration s] [--record file] [--output dir]
[--control [--port n]] [--json] [--registry-json file] [--presets file]` runs a setup without a window: with a project
it starts it, records from the start with `--record`, stops after `--duration` or at the end of a replayed file, writes
`<node>-ave.fif` and `<node>-cov.fif` into `--output` and exits; with `--control` and no project it serves until
`scan.quit`, SIGINT or SIGTERM. Progress and errors are text on stderr or JSON lines on stdout (`--json`: `event`,
`status`, `error`, `result`); exit codes 0 success, 1 failure, 2 usage, 3 control channel. Without `--headless`
`mne_scan` says that the window is not built yet and exits with 2.

**`ScanSession`** owns an acquisition: the engine with its node types (its own `NodeRegistry`, whose `stream_source`
reads the session's devices by URI and whose `display_output` writes shared memory), the opened devices, the MNA
project with the loaded setup, the `BlockExecutor` on a thread of its own, the event log and a `CommandRegistry` with
`scan.*`, `setup.*`, `workspace.*` (the window's workspace stored in the project, D42), `device.*`, `preset.list`,
`recording.*`, `marker.add`, `observe.*` (status, events, alerts, latency, buffers, results, result as base64 CBOR) and
`stream.list`, plus live `devices/<device>/<control>` and `pipeline/<node>/<parameter>` entries. States idle, ready,
running, stopped; a stopped setup starts again from its beginning. Alerts carry IEC 60601-1-8 style priorities.
`resources/mne_scan/presets.json` holds 13 device presets (synthetic, FIFF replay, LSL, FieldTrip buffer, BrainFlow,
BrainAmp, g.USBamp, TMSi, eego, BabyMEG, Natus, Neuromag, rtserver, D41); `resources/mne_scan/setups` the setups
`scan_default.mna` (synthetic EEG) and `mna_scan_auditory.mna` (sample_audvis replay: filter, averages, covariance,
recording). `SetupExecution` gains `timing` (written only when set).

**Control channel and discovery (`mne_engine`, new).** `ControlServer` serves a `CommandRegistry` as
newline-delimited JSON-RPC 2.0 on loopback TCP with a random token (`control.hello` first; `control.registry`,
`control.subscribe`/`unsubscribe`, `control.clients`, `control.grant`/`revoke`; notifications `registry.changed`,
`observe.status`, `events.appended`, `control.access`; errors -32700/-32600/-32601/-32602, -32000 command error,
-32001 unauthorized, -32003 forbidden). Agents connect observe-only until an operator grants them to act; every change
made by a client is reported (`ControlChange`) and the session logs it and writes it into the recording as an
annotation. `ControlClient` is the matching client. `ApplicationInstance` writes, reads and finds the instance files
`instances/<application>-<pid>.json` (owner-only, written atomically, stale files removed) in the per-user settings
folder. Not yet: local socket and WebSocket transports.

**Live views in other processes.** `SharedMemorySegment` (`mne_base`, new): named shared memory (POSIX `shm_open`,
Windows file mappings) without Qt. `SharedDisplayMemory` and `SharedDisplayMemoryProvider` (`mne_engine`) put the
display rings of `DisplayOutput` into shared memory; `stream.list` names them and `ControlClient`/`ScanClient` attach a
`DisplayRing` reader to them in another process without copying data over the channel.

**Recording.** `RecordingOutput` (node type `recording_output`, `RecordingStatus`, `RecordingOutputState`) records the
signal reaching it to FIFF through `FIFFRecorder` off the real-time thread: start, pause, resume, stop, split size,
annotations at an input sample, losses marked `BAD_ACQ_SKIP`. `FIFFRecorder::annotate()` adds notes, written into the
annotations and the BIDS events.

**Processes (`mne_base`).** `start_detached_process()`, `current_process_id()`, `process_running()` and
`user_settings_dir()` (overridable with `MNE_CPP_SETTINGS_DIR`).

**Tests and CI.** New `test_base_shared_memory`, `test_engine_control_channel`, `test_engine_recording_output`,
`test_scan_session` and `test_scan_headless`; the latter is the T4.5 acceptance: `mne_scan --headless` on
`sample_audvis_raw.fif` gives averages of the four auditory/visual conditions that correlate ≥ 0.98 with
`sample_audvis-ave.fif` on the good gradiometers (measured 0.988–0.996), with ±3 averages and a 4–10 sample causal
filter delay. The Qt-free CI job (`scripts/ci/qt_free_sdk.sh`) runs `mne_scan --headless` on the default setup with a
recording and validates its command registry. Coverage scopes `src/apps/mne_scan/core/` and `src/apps/mne_scan/app/`
(units ≥ 60 %). Examples: `ex_engine_live` shows the shared display ring, the control channel and `RecordingOutput`;
`ex_base` the shared memory segment.

### MRI, real-time fMRI, fNIRS and functional ultrasound in acquisition and the engine (TASK 4, N9b/P9)

**MRI: `blochsim://` and its engine nodes.** The closed-loop MRI prototype `ex_mri_closed_loop` (P8) is now available as a library device and engine nodes:

- `blochsim://` (mne_acq, registered by `register_device_schemes()` / `register_blochsim_scheme()`) simulates an MR scanner. It plays a FLASH sequence on a Bloch-simulated brain phantom.
  - Streams: complex k-space readouts (`kspace`, Triggered segments with one `MRReadoutHeader` per line, KSpace geometry), the head tracker (`tracker`), and the sequence state (`sequence`: flip angle, TE, RF duration, peak gradient and slew rate, rotation, parameters recomputed, late feedback).
  - Feedback outputs: `pmc`, a head pose for prospective motion correction, and `rf`, a flip-angle request declared as MR transmit, so `PersonOutput` = Stimulation. Each has a capture stream.
  - Controls: `flip`, `max_flip`, `tr`, `te`, `readout_dwell`, `pmc`, `scanning`. Status: `tr_index`, `late_feedback`, `echo_time`.
  - Pacing: `realtime` (feedback is read `feedback_lead` ms before each TR, never waits), `lockstep` (waits up to `lockstep_timeout` for the feedback of every TR) or `free`.
  - A head motion script (`motion=tr:yaw[:pitch[:roll[:x[:y[:z]]]]];...`) and seeded noise.
  - Its unit types, reactive parameter graph and gradient solver are private to the device. With the prototype's settings it reproduces the prototype's numbers within 1e-6.
- `MRReadoutHeader` / `MRReadoutDecoder` (mne_acq, `acq/mr_readout.h`): the public layout of an MR readout segment (schema `mne.MRReadout/1`, 192 bytes) and its decoding into real rows (re/im per coil + 10 trajectory rows).
- `KSpaceReconstruction` (mne_mri): incremental Cartesian reconstruction, line by line, into a magnitude image.
- Engine:
  - `StreamSource` decodes k-space streams through `MRReadoutDecoder`.
  - New node `MRIReconstructionStream`: k-space in, latest image published as the result `image` (`MRIImageFrame`, ResultKind::ImageFrame), trajectory check of every line.
  - New node `SequenceFeedbackOutput`: a `StreamOutput` that turns head poses or EEG triggers into `pmc`/`rf` feedback.
  - New `StreamOutput::write_state`.
  - Node registry entries `mri_reconstruction_stream`, `sequence_feedback_output`, `volume_folder_source`.

**Real-time fMRI by folder watch.**

- New engine source node `VolumeFolderSource`. It watches a folder for the volumes a scanner exports and delivers each as one sample of a volume stream: channels = voxels, Volume geometry with the voxel-to-mm affine, sfreq = 1/TR, acquisition times.
  - Inputs: DICOM slices, Siemens mosaics and NIfTI (via `NIfTIReader`).
  - It is an engine node rather than an acq backend, so acq stays format-free (D35).
- New in mne_io (`io/dicom/dicom_file.h`): `DICOMImage`, `read_dicom()`, `write_dicom()` and `DICOMWriteOptions`, a minimal at-rest DICOM reader and writer.
  - Supports uncompressed explicit/implicit VR little endian, Part 10 or a bare data set.
  - Reads rows/columns, pixel spacing, slice position, orientation and location, rescale, acquisition time and Siemens mosaic.

**fNIRS and functional ultrasound in `synthetic://`.**

- fNIRS:
  - Optodes are now placed on a 9 cm head: long pairs at 30 mm.
  - New parameters: `fnirs_short` (8 mm short-separation channels with scalp physiology only), `heart_rate` (cardiac pulsation, before: fixed 1 Hz), `fnirs_motion` (spikes and decaying baseline shifts per minute) and `design=blocks` with `task_block` (block-design haemodynamics, task onsets as events with code 3).
  - Default fNIRS output is unchanged.
- Functional ultrasound: power-Doppler frames (`fus`, `fus_depth`, `fus_sfreq`; stream `fus`, ImageFrame geometry of 0.1 mm pixels) with a seeded vessel tree and a task-evoked region.
- `StreamChannelInfo` gains `location` (new `StreamChannelLocation`: sensor position and, for fNIRS, source and detector, in metres in the head frame) and `wavelength`.
- acq_fiff carries them to and from MNE-Python's FIFF `loc` of fNIRS channels and EEG positions. fNIRS channels without a haemoglobin suffix get coil type `FIFFV_COIL_FNIRS_OD` when unitless (before: always CW amplitude).

**Examples.**

- New `ex_acq_mri`: blochsim:// -> MRIReconstructionStream, a synthetic EEG trigger and the head tracker -> SequenceFeedbackOutput, compared with an open loop and a still head. It also covers real-time fMRI from a folder the example fills with DICOM mosaics. Figures `closed_loop_mri` and `rt_fmri_activation`.
- `ex_acq_devices --modalities` prints the streams of simulated fNIRS, fUS and MRI.

**Tests.**

- New: `test_acq_blochsim`, `test_engine_mri`, `test_io_dicom`, `test_engine_volume_folder_source`.
- Extended: `test_acq_acquisition_device`, `test_acq_fiff_recorder`.
- The Realtime CI job also runs `test_acq_blochsim`, `test_engine_mri` and `ex_acq_mri` under RealtimeSanitizer.

### MNE Scan processing as engine nodes (TASK 4, N9b/P4; T4.2, D37–D42)

**The 2.x processing plugins as registered nodes.** The processing of the MNE Scan 2.x plugins runs as engine nodes, each
with typed live parameters (`NodeParameterInfo`), its results published into `LatestValue` slots (`published_results()`,
`result_summary()`), and registered in `NodeRegistry` with its attributes, so a setup document names it by type:

| Type | Node | 2.x plugin | Published |
|---|---|---|---|
| `noise_reduction_stream` | `NoiseReductionStream` (new) | Noise Reduction | block output |
| `evoked_stream` | `EvokedStream` | Averaging | `evoked` |
| `covariance_stream` | `CovarianceStream` | Covariance | `covariance` |
| `head_position_stream` | `HeadPositionStream` | HPI fitting | `head_position` (new) |
| `forward_stream` | `ForwardStream` (new) | RtFwd | `forward` |
| `source_estimate_stream` | `SourceEstimateStream` | RtcMne | `estimate`, `evoked_estimate` |
| `connectivity_stream` | `ConnectivityStream` | Neuronal Connectivity | `network` |

`NodeRegistry` lists 16 built-in types (was 11). Each node is checked against the outputs captured from the 2.x plugin it
replaces (`test_engine_scan2x_equivalence`, three ctest processes labelled `integration`: the sensor-level plugins, RtcMne,
RtFwd); the parameters, allocation-free processing and parameter switches at a block boundary are covered by
`test_engine_scan_nodes`, which also runs under RealtimeSanitizer in the Realtime CI job.

- `NoiseReductionStream` (new, `<mne/engine/nodes/noise_reduction_stream.h>`): the display correction of 2.x (every SSP
  projector, bad channels zeroed, the CTF/4D compensator), the causal FIR filter of the 2.x filter panel (`FilterKernel`,
  `FIRStreamFilter`; channels that are not filtered are delayed by the group delay so all stay aligned) and SPHARA, each
  switched on or off, and its settings changed, at a block boundary without allocating per block. `filter_channels`
  selects by channel kind (2.x: by a substring of the name); the default SPHARA system is VectorView (2.x: BabyMEG).
- `ForwardStream` (new, `<mne/engine/nodes/forward_stream.h>`): computes a forward solution (`ForwardSolver`) from the
  measurement info, source space, BEM and MRI-head transform, on a side thread recomputes it when the observed head position
  moved by more than `movement_threshold` (mm) or rotated by more than `rotation_threshold` (degrees) (2.x: a flag set by
  the HPI plugin), optionally clusters it by the cortical parcellation, and publishes it (`forward`) for
  `SourceEstimateStream`.
- `SourceEstimateStream`: the inverse operator is built on a side thread from the forward solution (a file or the
  published one of a `ForwardStream`) and the latest published covariance, and handed to the real-time thread by a pointer
  swap; the method (`MNE`, `dSPM`, `sLORETA`; default dSPM, which 2.x used while showing MNE), `lambda2`, `loose`, `depth`,
  `pick_normal`, `channel_types` (default `meg`, which 2.x forced), `time_point`, the EOG rejection limit (2.x: fixed) and
  the event code are live parameters. The average of the chosen event an observed `EvokedStream` publishes is localized as
  `evoked_estimate`. `prepare()` without a covariance now succeeds (the output stays zero until one arrives; was an error).
- `HeadPositionStream`: registered with an info-free constructor; the coil frequencies, window, hop, continuous fitting,
  maximal error, movement and rotation thresholds, SSP and compensator are live parameters, and every accepted fit is
  published (`head_position`: device-to-head transform, errors, goodness of fit, movement, rotation, whether it moved
  beyond the threshold). The movement threshold is compared in mm (2.x compared the movement in metres with the threshold in
  millimetres, so a threshold of 3 mm acted as 3 m and no movement was large). `take_fits()` also returns the fits of the synchronous mode.
- `ConnectivityStream`: registered; estimates on a worker thread from trials of `trial_length` seconds cut from blocks of
  any size (was: one block, one trial), handed over through a preallocated ring so `process()` allocates nothing; the
  metric, number of trials and band are live (a new metric republishes the window), and the network is published.

**Data dependencies in a setup.** An attribute that names a file is a path (`forward`, `covariance`, `digitizer`, `bem`,
`src`, `mri_head`, `meas`, `atlas`, `sphara_dir`); an attribute `<data>_from` names the node of the graph that publishes the
data. `NodeRegistry::bind_observers(const NodeGraph&)` (new) hands each observer its publisher through the new virtual
`Node::observe(data, publisher)` once every node exists, and `CompiledGraph::rebuild()` binds them again after a restart.
`resources/examples/scan/inverse_dspm.mna` recreates the 2.x dSPM pipeline as a setup (noise reduction, covariance,
averaging, dSPM following both); the new example `ex_engine_scan` runs it and a head-tracking setup (head position, a
forward solution that follows the head, coherence of the gradiometers) and changes parameters while they run.

**Other changes.**
- `add_tiled_product()` (new, `<mne/math/tiled_product.h>`): a dense product accumulated in column tiles into
  preallocated storage, for per-block matrix products without temporaries.
- `cluster_forward_solution()` takes a `seed` (default 0) and clusters deterministically (was seeded from
  `std::random_device`, so two runs differed); `ForwardSolver` keeps its surface source spaces as `SourceSpaceHemisphere`
  (new constructor from a `SourceSpace`), which fixes clustering a computed forward solution (crashed in 2.x RtFwd).
- Memory: the inverse operators a `SourceEstimateStream` builds for successive covariances share their lead fields; a
  solution `ForwardStream` recomputes for a new head position shares the source spaces (the complete cortical surfaces)
  of the one it replaces, and the published slot releases older solutions. `ex_engine_scan` peaks at 0.6–0.9 GB.
- `mne_engine` links `mne_fs` (for the parcellation `ForwardStream` clusters by).

### MCP gateway `mne_mcp` (`mne mcp`): agents observe and, when granted, control MNE Scan (TASK 4/15, N9c/P10; T15.2 server part, T15.4, T15.5, D23, D26, D39, D40)

**New tool `mne_mcp`** (`src/tools/server/mne_mcp`, Qt-free; `mne mcp` once the `mne` dispatcher exists, T15.1): an
MCP server on standard input and output that reaches every running MNE-CPP application with a control channel through
its instance file (`instances/<application>-<pid>.json`), connects as an **agent** client with the token from that file
and generates its tools from the applications' command registries. One entry in an MCP client (Claude Desktop, Claude
Code, VS Code, Cursor, Codex, Gemini CLI, the MCP Inspector) reaches every running application; client configurations
hold no port and no token. `mne_mcp [--name text] [--scan mne_scan] [--poll ms] [--timeout s] [--no-cache]`,
`mne_mcp --list-tools`; exit codes 0 (standard input closed) and 2 (usage).

- **Protocol.** The stateless MCP revision 2026-07-28 (per-request `_meta` with protocol version and client
  capabilities, `server/discover`, `resultType`, `UnsupportedProtocolVersion` -32022, `subscriptions/listen` with
  `notifications/tools/list_changed`, `notifications/resources/list_changed` and `notifications/resources/updated`,
  `notifications/cancelled`, `ttlMs`/`cacheScope`) and, for today's clients, the `initialize` handshake of 2025-11-25,
  2025-06-18, 2025-03-26 and 2024-11-05 (with `ping`, `resources/subscribe` and unsolicited list notifications). Calls
  run on threads of their own and can be cancelled.
- **Tools**, consolidated per resource with an `action` parameter: `mne_instances` (`list`, `launch` of
  `mne_scan --headless --control`), `mne_setup`, `mne_device` (presets, open/close, `controls`, `get`/`set`/`invoke` of
  `devices/<device>/<control>`), `mne_pipeline` (`parameters`, `get`/`set` of `pipeline/<node>/<parameter>`),
  `mne_acquisition` (start, stop, recording, markers, quit), `mne_observe` (status, events, alerts, latency, buffers,
  recording, result summaries, streams, `wait` for a status value) and `mne_command` (`search`, `describe`, `run` of any
  registry entry), so every MNE Scan command is reachable. Parameters, result schemas (`outputSchema`), descriptions,
  examples and annotations (`readOnlyHint` for observe-only tools, `destructiveHint` for record/stimulate/write_file,
  `idempotentHint`, `openWorldHint` false) come from the registry entries; results are `structuredContent` with a
  `detail` level (`summary`, `normal`, `full`). When an application opens a device or loads a setup the tool list
  changes and subscribed clients are told. The static part of each registry is remembered in
  `<settings>/mcp/<application>.registry.json`, so the tools stay described while the application is not running.
- **Resources** `mne://instances` and `mne://instances/{instance}/status|alerts|results`, with subscriptions fed by the
  application's pushed status and alerts.
- **Safety (D40).** Agents observe until the operator grants them to act in the session (`control.grant` from an
  operator client); a refused action is a tool error that says how to get the grant. Every change the agent makes is
  logged by the service and written into the recording as an annotation (`agent 'mne mcp': pipeline/filter/h_freq
  {"value":30}`), verified end to end.

**Tests and CI.** New `test_mne_mcp` (integration): the protocol of both eras against fake applications in the test
process (discovery, versions, malformed messages, tools generated from the registry, refusal and grant, device
controls and node parameters, search/describe/run, resources and subscriptions, `wait` and cancellation, several
applications, the registry cache) and an agent session on the MNE Scan service started by `mne_instances launch`:
refused until an operator grants, then loads the auditory setup on a looped replay, starts, records, changes the
filter, adds a marker, and the recording holds the agent's changes as annotations. `test_tool_exit_codes` has a row
for `mne_mcp`. The Qt-free CI job starts `mne_scan --headless --control`, checks that `mne_mcp --list-tools` describes
the service's registry and, where Node.js is installed (Linux, macOS), observes the service through the MCP Inspector
CLI (`@modelcontextprotocol/inspector@2.18.0`, CI only). Coverage unit `src/tools/server/mne_mcp/` (floor 90 %;
96.7 % lines measured locally). Docs: manual page `mne_mcp` with client configurations; the automation design records
what the gateway implements.

### Fixes found by CI and the integration (TASK 4, N9b)

- GCC 14 at -O2 reported a false `-Wstringop-overflow` in the Neuromag FIFF writer and a false `-Wmaybe-uninitialized`
  in a test helper; both are written the way GCC follows.
- The 2.x reference tolerances hold across compilers (MSVC, GCC, clang): forward gains and source estimates compare within
  1e-5 of their largest magnitude, channels projected out by SSP or SPHARA within an absolute 1e-20.
- `NoiseReductionStream` and `ForwardStream` name the authors of the 2.x plugins they were adapted from; "johaenns" is
  Johannes Vorwerk in every header.

### Rendering: damage-region redraw, SDL GPU renderer and SDL host parity (TASK 4, N9c/P6b; T18.5, D29, D37)

**Damage regions.** A `GPUFrame` now carries its damage (`std::optional<std::vector<GPURect>> damage`: the pixels that
may differ from the producer's previous frame; absent = unknown, draw everything). New free functions
`rect_intersection()`, `rect_union()` and `add_damage()` (merges touching rectangles, at most a few per frame).
`SurfaceCompositor` computes the damage of every composed frame from its items: layers drawn again, fills, items that
appeared, went, moved or changed their order, and children - their own damage when they report one, else their whole
rectangle when their draws, uniforms or resource revisions differ from the last frame (`add_damage_rect()` marks extra
pixels). Nested compositors (WorkbenchShell -> TileWorkspace -> tiles) pass damage up, so an unchanged workbench frame
has empty damage and a live trace view damages only its tile. `GPUResources::set_buffer_data()`/`set_texture()` keep
the revision when the contents are equal (`DisplayList`, its shapes and `Image` gained `operator==`), so clients that
rebuild unchanged content every frame (FormView) no longer cause redraws or uploads.

**SoftwareRenderer.** `render()` (whole frame) is joined by `redraw()`, which draws only the frame's damage into the
image it keeps and reports the drawn rectangles in `redrawn()`; large regions are drawn in horizontal bands and changed
figure textures are rasterized in parallel on `mne::ThreadPool::global()` (`set_threads()`; results do not depend on
the thread count). Triangles skip the columns outside their edges per row, texture sampling reads bytes directly, and
large figures are rasterized in bands. `mne::RasterImage` fills polygons with an active edge list and visits only the
pixel spans a polygon covers (same pixels as before).

**SDL GPU renderer (new `sdl::SDLGPURenderer`).** Executes `GPUFrame`s with the SDL3 GPU API (Metal on macOS, Vulkan on
Linux and Windows): buffers, textures (figure textures rasterized by mne_viz, i.e. the text atlases), pipelines with
depth for the brain view, and only the damage of a frame (fills of cleared rectangles, scissored draws) into a target
it keeps; `present()` copies it to a swapchain texture, `download()` reads it back. The shaders are the views' Vulkan
GLSL, precompiled to SPIR-V and MSL with SDL's resource layout by the new `scripts/viz/generate_sdl_shaders.py` (Qt's
`qsb`) into the committed `sdl_gpu_shaders.inc`, so building needs no shader compiler; `--check` (and
`scripts/quality/tests/test_generate_sdl_shaders.py`) fails when a GLSL source changed without regenerating. D3D12 is
not targeted (DXIL needs dxc on Windows); SDL picks Vulkan there.

**SDLHost.** Draws with `SDLGPURenderer` when a GPU device can claim the window (`Options::rendering`: `Automatic`,
`GPU`, `Software`; environment `MNE_VIZ_SDL_RENDERING=software|gpu`), else with the software renderer, now uploading
only the redrawn rectangles; `uses_gpu()`, `renderer_name()`, `last_frame_ms()`. New `RenderSurface` services, with
defaults for hosts that lack them and forwarded by `EmbeddedSurface` (which now knows its child's offset):
`show_file_dialog()` (`FileDialogRequest`, `FileDialogFilter`, `FileDialogCallback`; SDL's native dialogs, answered in
the event loop), `set_clipboard_text()`/`clipboard_text()`, `set_text_input()` (IME on/off and candidate window at the
caret); `RenderSurfaceClient::handle_text_editing()` with `TextEditingEvent` (IME composition). `CursorShape` gained
`Text`, `Pointer`, `Crosshair`, `Wait`, `Busy`, `Forbidden`, `SizeDiagonalDown`, `SizeDiagonalUp` (system cursors in
SDL). HiDPI changes per window (display scale, pixel size) redraw at once; `Options::icon` sets the window icon.

**Qt host.** `RhiFrameRenderer` draws frames with damage into a texture it keeps (`PreserveColorContents`; clears become
fills of the damaged rectangles, draws are scissored) and copies it to the widget's target; `redrawnRegions()`.
Fixed: `RenderSurfaceView` did not find the `screen_overlay` shader (it registered only the trace shader prefix), so
composed layers - the whole workbench chrome - were missing in the Qt host; it now also registers the brain view's
prefix. `RenderSurfaceView` - and so `WorkbenchWindow` and its detached tiles - implements the RenderSurface services
like the SDL host: clipboard (`QClipboard`), text input with input methods (`inputMethodEvent()` hands commits to the
client as characters and the composition as `TextEditingEvent`, `inputMethodQuery()` answers `ImEnabled` and the caret
rectangle), every `CursorShape`, and window-modal `QFileDialog`s for `show_file_dialog()`;
`setFileDialogHook()` lets tests take the dialog instead of opening it. By maintainer decision (6 Dec 2026) this raised
the Qt usage ceilings of `viz_qt` once (tokens 2487 -> 2538, recorded in `qt_usage_policy.json`).

**Measurements** (`ex_viz_workbench --bench`, Record screen 1600 x 1000 with a live raw tile, Apple M-series, under
load of parallel builds). Before: first frame 3.7 s, every frame a full repaint (unchanged 108-112 ms at 2x, 25-26 ms
at 1x). After, software p50/p99: unchanged 0.05/0.3 ms, live traces 28-32/35-44 ms at 2x and 15-18/21 ms at 1x, full
repaint 40-45/48-60 ms at 2x; first frame 0.7-0.85 s at 2x. SDL GPU (Metal): unchanged 0.09 ms, live traces 2.2/6.6 ms
at 2x, full repaint 1.6-2.0 ms, first frame 0.38-0.44 s at 2x. In an SDL window at 2x: GPU 8.3 ms per frame (vsync),
software 27.8 ms.

**Examples and tests.** `ex_viz_workbench --bench` (frame times, GPU vs software comparison); the Record screen of the
SDL and Qt windows streams live raw data (`make_screen(..., live)`); `--window` prints the renderer and frame times.
New `test_viz_sdl` (host on the dummy video driver: software fallback, input, text editing, cursors, clipboard, windows)
and `test_viz_sdl_gpu` (SDLGPURenderer against the software renderer, composed layers with damage and lit meshes with
depth; skips without a GPU device); `test_viz_gpu_frame`, `test_viz_workbench` and `test_viz_qt_render_surface_view`
test damage, incremental redraw against whole repaints and the QRhi path (Metal) against the software renderer.
`test_viz_trace_view` and `test_viz_brain_view` now expect equal contents to keep their revision.

### Fixes for staging CI (6 Dec 2026)

- `blochsim://` draws the real part of each complex noise sample first: the order of the two draws in one
  `std::complex` constructor call is unspecified, and GCC and clang took them in different orders.
- `ex_viz_workbench` builds without a window host; the Qt-free CI job leaves tests that need recordings to the test jobs;
  `test_scan2x_capture` builds with GCC 14 at -O2.


### The MNE Scan 3.0 window: a client of the acquisition service on the workbench (TASK 4, N9c/P6a; T4.4, D37-D42, T15.6)

**New library `mne_scan_ui`** (`src/apps/mne_scan/ui`, static, Qt-free and SDL-free): `ScanWindow`, the window of MNE Scan
3.0, built on mne_viz's `WorkbenchShell` and `TileWorkspace` and driven entirely by the acquisition service through
`ScanClient`. The window attaches to a running `mne_scan --headless --control` service or starts one; closing it never
stops the acquisition or a recording (it asks while recording: keep recording and close, or stop and close).

- **Workflow** Session -> Devices -> Check -> Record -> Review in the top bar. The welcome screen offers sample replay,
  connect device, MEGIN TRIUX/Vectorview and open project, plus the recent setups. Devices lists the service's presets
  (`preset.list`) with a generated connection form. Check shows traces and spectrum. Record applies the layout of the
  modality. Review opens the recording in `TraceBrowserClient` next to the session's results.
- **Generated from the command registry.** The command palette (Ctrl+K), the menus (native in Qt, drawn under SDL) and
  every device and node panel come from the service's registry JSON (`ScanCommandModel`). Schemas become
  `ControlDescription`s with units for display (T/m -> fT/cm, T -> fT, V -> µV, M -> µM). Parameter changes go back as
  service calls and live `parameter` events update the open panels. A registry change (device opened, setup loaded)
  refreshes them.
- **Live data.** Display rings are attached by `stream.info` + `SharedDisplayMemory` (`ScanStreamData`: history,
  triggers, channel types and positions, image geometry). Results come through `observe.results` / `observe.result`.
- **Views** (painted `RenderSurfaceClient`s in the Clinical Calm tokens, both themes):
  - signals: sweep traces with trigger chips, spectrum, evoked butterfly/layout per condition (tabs named by the
    setup's `event_names`), topography, covariance;
  - head position: coil goodness and the last minute of displacement; the coil list sits beside the head from 360 px,
    otherwise below it, so the rows no longer overlap in narrow windows;
  - MRI: k-space, reconstructed frame and the closed loop with stage latencies;
  - rt-fMRI: axial, sagittal and coronal slices;
  - fNIRS: optode map at the montage positions with SCI quality ("Measuring" until enough heart beats are seen),
    HbO/HbR traces and block average;
  - fUS: power-Doppler frames;
  - connectivity, and impedances with their legend at the top, where toasts cannot cover it.
- **Layouts per modality** (MEG/EEG evoked, EEG clinical, HPI, MRI closed loop, rt-fMRI, fNIRS, fUS). The modality is
  detected from the setup and the streams; the layout waits for every display stream before it is applied. The
  workspace (tiles, view kinds, layout, theme, trace scale) is saved in the project through `workspace.set` and
  restored.
- **Safety UX (D36, D40).** Record/stop confirmations, alarms with priorities in the alert centre, a marker strip with
  the setup's condition names, the observe-only indicator, and the operator's grant of `act` to agents. The grant
  needs an explicit acknowledgement. Every agent change appears as an event.
- **The window's own control endpoint** (`ScanUIEndpoint`, instance `mne_scan_window`, T15.6): `ui.inspect` (state,
  tiles, views, forms, dialogs as JSON), `ui.screenshot` (an offscreen render of the window or one view, PNG at any size
  and pixel ratio), `ui.invoke` (any window, palette or menu command, as the user would) and `ui.commands`. Agents
  observe until the operator grants them to act. `mne_mcp` discovers it through its instance file.
- **Credits.** The About panel lists MNE Scan's contributors of all eras, from MNE-X through the 2.x application to
  3.0, and its scientific direction, read from `resources/mne_scan/contributors.json`. The file is generated by
  `scripts/generate_contributors.py --scan` from the git history of the MNE Scan paths, plus the developers named on
  the 2.x splash screen.

**Hosts.**
- `mne_scan` without `--headless` opens the window in a Qt host (`viz::qt::WorkbenchWindow`, native menus and file
  dialogs). `--headless`, `--version` and the service options behave as before. A Qt-free build prints how to reach
  the window and exits 2.
- New `mne_scan_sdl` hosts the same window under SDL3 (`BUILD_VIZ_SDL`), with detached tile windows.
- Window options of both hosts: `[<project.mna>] [--dark] [--service PATH] [--attach] [--no-control] [--size WxH]
  [--frames N]`.
- Behaviour change: `mne_scan` with no arguments opens the window; before, it exited 2 ("no window yet").

**Service additions (`mne_scan --headless`).**
- `stream.info {node}`: channels with name, type, kind, coil type, unit, unit multiplier, coordinate frame, `loc`
  and bad flag; sampling rate, decimation, `dev_head_t` and image geometry.
- `device.impedances {name}`, in the menu as Devices/Measure Impedances.
- Binary forms of head-position, image, network and source-estimate results in `observe.result` (`encoding: cbor`),
  next to evoked and covariance. **Decision:** results travel as CBOR over the control channel, not through a second
  shared-memory slot. They are small, published at most a few times per second and versioned, so the window fetches
  only what changed.
- A `stream_source` takes a `stream` attribute to read a named input stream of its device, e.g. `fnirs` or `fus` of
  `synthetic://`, or `kspace` of `blochsim://`.

**Presets and setups.**
- New presets `synthetic_fnirs`, `synthetic_fus` and `blochsim` (simulated MRI scanner), with the setups
  `scan_fnirs.mna`, `scan_fus.mna` and `scan_mri.mna` (k-space reconstructed line by line, and EEG in the scanner).
- `mna_scan_auditory.mna` names its conditions (`event_names`).

**Library additions (mne_viz, additive).**
- `WorkbenchShell::set_brand_image()`: a raster logo in the top bar; MNE Scan shows its 2.x "Sc" artwork.
- `TraceBrowserClient::Colors` and `set_colors()`: the chrome around the traces (rulers, labels, bars, overview) takes
  an application's colours. The defaults are unchanged.

**Fixes.** ex_viz_workbench's MNE Scan mockups show their own project in the status bar (the MRI and fNIRS screens
showed `oddball-study.mna`).

**Tests and quality.**
- New `test_scan_window` (integration) covers:
  - the command model, the live data and every view in both themes;
  - the full workflow on the looped sample replay;
  - a node parameter changed from its generated panel;
  - the control endpoint with refusal and grant;
  - record, stop, review and closing while recording;
  - every modality preset with its layout;
  - both hosts run headless against a live service.
- `MNE_SCAN_SCREENSHOT_DIR` writes the documentation screenshots: every step and modality, both themes, 1280x800 and
  1920x1200, 1x and 2x.
- Updated `test_scan_headless`, `test_scan_session` (16 presets) and `test_viz_trace_browser` (`set_colors`).
- Coverage scopes `src/apps/mne_scan/ui/` and `src/apps/mne_scan/sdl/` (G2 floor 60 %).
- The Qt usage policy keeps the Qt host of the window: mne_scan ceiling 1764 -> 1774 tokens.

### MNE Scan 3.0 window finished: source estimates, live raw browser, rt-fMRI out of the box, host services, app bundle (N9c/P6c)

**Source estimate on the cortex.** New `ScanSourceView` (mne_scan_ui) shows the live or evoked estimate of an inverse
node on the inflated cortex of the forward solution's subject (inferred from the subjects directory when the forward
file names none): `BrainFrameComposer` frames on both hosts, smoothed curvature, the hot colour map fading in at the
96/97.5/99.95 percentiles, captions and a colour bar; drag orbits, the wheel zooms, a double click resets; the tile
offers Left, Right, Top and Free views. The MEG layout adds a "sources" tile when the setup has an `estimate` result
(EEG: beside the spectrum); palette command `view.add.sources`. New service command `stream.source_space {node}`
(CBOR per hemisphere: vertices - the sources first, then the mesh vertices that close it -, positions, triangles).
The `forward` and `covariance` file attributes of nodes resolve against the project directory, then resources/data.
New example setup `resources/mne_scan/setups/scan_dspm.mna` (dSPM on the sample data); every bundled example setup is
a window command `example.<stem>` and the welcome screen lists them in a fixed order (dspm, mri, rtfmri, fnirs, fus).
mne_viz: `BrainSurface::setCurvature()`, `Icon::Brain`.

**Live raw data in `RawStreamBrowser`.** The live traces are now mne_viz's `RawStreamBrowser` (2.x: RtRawBrowser),
fed from the window's copy of the display ring (no second attach), with a running-mean DC removal of about 2 s for
non-stimulus channels and a 52 px header with the colours of the channel types shown, left of the tile's quick
controls. A sweep damages only the columns it wrote: new `TraceBrowserClient::samples_changed(first, last)`
(`set_events()` and `set_sweep_cursor()` are tracked; any other change redraws everything), `RawStreamBrowser::add_data()`
reports the strip, `RawStreamBrowser::set_channel_colors()` / `SweepTraceSource::set_channel_colors()`; the scale map
falls back to a key per channel kind.

**Real-time fMRI out of the box.** Preset "Real-time fMRI (simulated scanner export)" (`rtfmri_simulated`) loads
`scan_rtfmri.mna`: a `volume_folder_source` with the new attribute `simulated_export` gets a simulated scanner of the
service (`ScanSimulatedExport`, mne_scan_core: a head phantom with bilateral motor activation in 20 s blocks, convolved
with a gamma HRF, written as Siemens DICOM mosaics `bold_%05d.dcm` at the TR into a folder the service owns; started
and paused with the run). The slices go through the peak of a robust activation map (z of the mean of the last 4
volumes against a slow baseline, threshold z > 4), in millimetres, with live captions. Setup presets: a preset with a
`setup` and no device (`ScanPreset::opens_device()`); `open_preset` refuses them with a hint, the window loads the setup.

**Host services.** `FormView`: Path and Directory fields browse with the host's file dialog (`Part::Browse`; filters
from `file_filter`, Save for `save_path`, Folder for directories); text fields paste (Ctrl/Cmd+V), copy, cut and show
input-method compositions; `CommandPalette::set_composition()`/`composition()`/`search_rect()`, and `WorkbenchShell`,
`TileWorkspace` and detached tiles forward `handle_text_editing()`. The MNE Scan window opens and saves projects
through `RenderSurface::show_file_dialog()` of both hosts (new `file.save_as`, Ctrl+Shift+S, service `setup.save`);
`ScanWindow::HostHooks::open_file`/`save_file` were removed (hooks: `menus_changed`, `close`). Preset file parameters
are Path fields with a FIFF filter.

**Frame times.** `mne_scan --stats` and `mne_scan_sdl --stats` draw every frame and print p50/p90/p99/max per kind
(unchanged, live data on the Record screen, other) at exit (`ScanFrameStatistics`, `ScanWindow::last_frame_unchanged()`,
`qt::RenderSurfaceView::lastFrameMs()`). Record screen, auditory replay, 1600 x 1000 on a 2x display (Apple M-series):
Qt host (CPU of frame and recording) unchanged p50 1.31 / p99 2.59 ms, live p50 1.36 / p99 2.77 ms; SDL host (GPU
metal/msl, including present and vsync) unchanged p50 8.08 / p99 9.51 ms, live p50 9.73 ms. Live views redraw at most
20 times a second.

**Quality pass.** Review channel colours follow a later theme switch; the trace legend, the evoked legend (elided), the
topography caption and the covariance colour bar label no longer run under the tile's quick controls; a segmented
choice of `FormView` whose labels do not fit becomes a select box. Fixed a crash after loading a setup (node forms
destroyed while the inspector still referred to them). `mne_scan` links `mne_scan_core` once.

**SDL only through mne_viz_sdl.** The public headers of `mne_viz_sdl` name no SDL type (`SDLHost` keeps its SDL objects
behind a pimpl; `SDLGPURenderer` is internal, its header no longer installed). New `sdl::SDLOffscreenRenderer` (draws
`GPUFrame`s on a GPU device it owns, without a window: `render()` waits, `download()`, `redrawn()`, `backend_name()`,
`is_available()`/`error()`) and `SDLHost::sdl_version()`. `ex_viz_sdl`, `ex_viz_workbench` and `mne_scan_sdl` include
only access headers and link only `mne_viz_sdl`. New `check_headers.py` rule `toolkit`: no `<SDL3/...>` include,
`find_package(SDL3)` or `SDL3::SDL3` outside `src/libs/mne/viz/backends/sdl` (exception: `test_viz_sdl`). The SDK
exports `MNE-CPP::viz_sdl`; `MNE-CPPConfig.cmake` looks up SDL3 (hinted with the build's `SDL3_DIR`) and ZLIB for
consumers of a static SDK (a static SDK failed to configure before: `ZLIB::ZLIB` of mne_base).

**macOS app bundle and Windows icon.** With the Qt host, `mne_scan` is the app bundle `bin/mne_scan.app` (Info.plist,
bundle id `org.mne-cpp.mne-scan`, the "Sc" icon) whose executable also runs the service (`--headless`); the window
starts the service from there, `bin/mne_scan` links to it, and `mne::scan_service_executable()` finds it for
`mne_scan_sdl`. `mne::resource_path()` treats `bin/X.app/Contents/MacOS` as `bin`. On Windows `mne_scan.exe` carries
the MNE Scan icon.

### MNE Scan 2.x retired (TASK 4, N9d/P7; T4.6, T6.4 Scan part, T18.5 part; D25, D28, D37-D42)

**MNE Scan 2.x is removed; MNE Scan 3.0 replaces it** (no compatibility layer, D28). About 56,000 lines and 470 files go:
the 2.x application `mne_scan2` (`src/apps/mne_scan/mne_scan`), its libraries `scShared`, `scMeas` and `scDisp`
(`src/apps/mne_scan/libs`), the 20 plugins (`src/apps/mne_scan/plugins`) and their tests. The new MNE Scan
(`src/apps/mne_scan/{core,ui,app,sdl}`: `mne_scan`, `mne_scan --headless`, `mne_scan_sdl`) is the only one; no `sc*`
target and no acquisition code outside `mne_acq` remain. 2.x pipelines are not converted (D42): the shipped examples
are recreated as setups.

| 2.x | 3.0 |
|---|---|
| `mne_scan2` (2.x window), `bin/mne_scan_plugins/` | `mne_scan` (window, Qt host), `mne_scan --headless` (acquisition service), `mne_scan_sdl` |
| `scShared`: `PluginManager`, `AbstractPlugin`, `AbstractSensor`, `AbstractAlgorithm` | `NodeRegistry`, `Node` (`mne_engine`); devices: `DeviceRegistry`, `DeviceBackend` (`mne_acq`) |
| `scShared`: `PluginConnector`, `PluginInputConnector`, `PluginOutputConnector`, `PluginInputData`, `PluginOutputData`, `PluginConnectorConnection`, `PluginConnectorConnectionWidget` | edges of a setup's graph, compiled to a `NodeGraph` and run by the block executor |
| `scShared`: `PluginSceneManager`, `DisplayManager`, `mna_scan_types.h` | `ScanSession` (service) and `ScanWindow` (window) |
| `scMeas`: `Measurement`, `MeasurementTypes`, `Numeric`, `RealTimeMultiSampleArray`, `RealTimeSampleArrayChInfo`, `RealTimeEvokedSet`, `RealTimeCov`, `RealTimeSpectrum`, `RealTimeHpiResult`, `RealTimeFwdSolution`, `RealTimeSourceEstimate`, `RealTimeConnectivityEstimate` | blocks with `StreamInfo` / `SignalInfo`; results published by nodes (`observe.result`, `pipeline/<node>/results/<name>`) |
| `scDisp`: `MeasurementWidget`, `RealTimeMultiSampleArrayWidget`, `RealTimeEvokedSetWidget`, `RealTimeCovWidget`, `RealTimeSpectrumWidget`, `RealTime3DWidget` | views of the MNE Scan window, fed by `display_output` through shared memory |
| Plugin settings in `QSettings`; window layout in `QSettings` | node and device parameters in the setup's `ParameterTree`; workspace under `applications.mne_scan.workspace` of the project |
| `fiffsimulator` | presets "FIFF replay" (`fiff://`) and "Remote mne_rt_server" (`rtserver://`) |
| `ftbuffer`, `lsladapter`, `brainflowboard`, `brainamp`, `gusbamp`, `tmsi`, `eegosports`, `babymeg`, `natus`, `neuromag` | presets on `ftbuffer://`, `lsl://`, `brainflow://`, `brainamp://`, `gusbamp://`, `tmsi://`, `eego://`, `babymeg://`, `natus://`, `neuromag://` |
| `averaging`, `covariance`, `noisereduction`, `hpi`, `rtfwd`, `rtclustmne`, `neuronalconnectivity`, `writetofile` | nodes `evoked_stream`, `covariance_stream`, `noise_reduction_stream`, `head_position_stream`, `forward_stream`, `source_estimate_stream`, `connectivity_stream`, `recording_output` |
| `dummytoolbox` (plugin template) | "Write a processing node" guide |
| Link of a recording to MNE Analyze (Write To File) | removed; recordings are FIFF files |

- **Removed tests:** `test_mne_scan_plugins`, `test_scmeas_measurements`, `test_scshared_management`,
  `test_scdisp_widgets`, `test_writetofile_status`, `test_scan2x_capture` (the captured references in
  `src/tests/test_scan2x_references` stay, with `test_scan2x_references` and `test_engine_scan2x_equivalence`). `RawStreamBrowser`, `SweepTraceSource` and `SweepBuffer` stay in `mne_viz`: the
  new window's live traces use them.
- **Removed from `mne_viz_qt`** (T18.5): `QuickControlView` and its base `DraggableFramelessWidget`
  (`viewers/quickcontrolview.h`, `viewers/helpers/draggableframelesswidget.h`).
- **Removed from `mne_viz`** (reached only by the 2.x Scan, D31): the plugin panels `ArtifactPanel`, `CovariancePanel`, `ForwardPanel`, `HPIPanel`, `MinimumNormPanel`,
  `ProjectPanel`, `SPHARAPanel` (`panels/*_panel.h`). The new window generates its panels from the parameters of
  devices and nodes.
- **Moved:** the app icons `src/apps/mne_scan/mne_scan/images/appIcons` -> `src/apps/mne_scan/app/resources/images/appIcons`;
  the SPHARA bases `resources/mne_scan/plugins/noisereduction/SPHARA` -> `resources/general/sphara` (the default of
  `NoiseReductionStream::Settings::sphara_dir`, installed with `mne_scan`); the offline dSPM MNA project
  `resources/examples/mna_inverse_dspm.mna` -> `src/tests/test_mna_inverse_pipeline/mna_inverse_dspm.mna` (test data of
  `test_mna_inverse_pipeline`; the streaming dSPM setup is `resources/examples/scan/inverse_dspm.mna`).
- **Removed resources:** `resources/examples/mna_scan_auditory.mna` (now `resources/mne_scan/setups/mna_scan_auditory.mna`),
  `resources/mne_scan/plugins/{FiffSimulator,babymeg,tmsi}`, the splash image and icons of the 2.x window, the
  `mne_scan_app` shots of `mne_doc_shots` with their goldens (MNE Scan renders its screenshots through `ui.screenshot`),
  and the 2.x screenshots of the website.
- **Build and packaging:** `NO_MNE_SCAN_PLUGINS` is gone; `MNE_BRAINAMP_SDK_DIR` defaults to
  `src/libs/mne/acq/devices/brainamp`; `deploy.sh`/`deploy.bat` no longer bundle `mne_scan2.app` or
  `mne_scan_plugins`; the installer stages no `mne_scan_plugins`.
- **Policies:** the coverage scope `src/apps/mne_scan/plugins/` and the unit floors of the plugins and of the 2.x
  application are removed with their code; Qt usage ceilings tightened (`mne_scan` tokens 1774 -> 10, `viz/backends/qt`
  2538 -> 2409, public header includes 78 -> 77); relative-include ceilings `mne_viz` 215 -> 202 and `mne_viz_qt`
  78 -> 76; tidy and header baselines lose the entries of the removed files.
- **Credits:** `scripts/generate_contributors.py --scan` also counts the 2.x tests of every era, so the About panel of
  MNE Scan lists every author of the removed code; the MNE Scan manual has a "History and contributors" section
  (MNE-X 2013-2016, MNE Scan 2016-2022, MNE Scan 2.x 2022-2026, MNE Scan 3.0).
- **Documentation (T6.4):** the MNE Scan manual is rewritten for 3.0: overview with history, quick start, devices and
  presets (one page per device family), processing nodes (with head position, forward solution and source
  localization), setups, projects and the service (headless options, control channel, agents, safety), modalities
  (MRI, rt-fMRI, fNIRS, fUS) and **Migrating from MNE Scan 2.x**; the developer guides become "Write a processing node"
  and "Add a device". "Linking to MNE Analyze" is removed.

### Fixes for staging CI (6 Dec 2026, evening)

- The 2.x equivalence tests find MNE-sample-data in `~/mne_data`, where the CI runners keep it, and report themselves
  skipped without it instead of "not run"; the blochsim real-time test times from the device start, so a slow runner
  cannot make it fail; access header ceilings for the N9 interfaces (`mne_base`, `mne_engine`, `mne_mri`, `mne_viz_sdl`).
- The thread pool's no-sleep check counts context switches only without ThreadSanitizer and AddressSanitizer, whose
  runtimes wait on locks of their own; the cortical-surface tests copy their plugin in one shared build step instead of
  two racing ones.


### One MNE Scan, the window backend chosen at runtime (D43, N9/P11)

**`mne_scan --backend qt|sdl`.** The SDL host of the MNE Scan window is no longer a separate executable: `mne_scan`
runs the acquisition service with `--headless` (unchanged) and otherwise the window, in Qt (`--backend qt`, the default
of a build with Qt) or in SDL3 (`--backend sdl`, the default of a build without Qt). An unknown backend, or one the
executable is not built with, is a usage error (exit code 2, `ScanExitUsage`) that names the backends built; a window
that does not open exits with 1. `mne_scan --help` lists the backends built, then the options of the service. Both
backends show the same window and print their renderer with `--stats`; Escape in SDL and closing the window in either
backend ask before a running recording would be left. The macOS bundle `mne_scan.app`, `bin/mne_scan` and the Windows
icon are unchanged; a Qt-free build now opens the window in SDL instead of only running the service.

| Before | Now |
|---|---|
| `mne_scan_sdl [options]` | `mne_scan --backend sdl [options]` |
| `mne_scan [options]` (Qt host) | `mne_scan [options]` or `mne_scan --backend qt [options]` |
| Qt-free build: `mne_scan` without `--headless` printed "open the window with mne_scan_sdl" | Qt-free build: `mne_scan` opens the window in SDL |
| `mne_scan_sdl` exited with 2 on a wrong command line, `mne_scan` with `ScanExitUsage` | both: `ScanExitUsage` (2) |
| target `mne_scan_sdl`, `src/apps/mne_scan/sdl`, `src/apps/mne_scan/app/qt_host.{h,cpp}` | removed; `src/apps/mne_scan/app/scan_backend_qt.cpp`, `scan_backend_sdl.cpp` and a CMake-generated backend table |

**`viz::WorkbenchHost` (mne_viz, new).** A toolkit-free interface of an application window for any application drawn
by mne_viz (`viz/workbench/workbench_host.h`): `run(root, tick)` until the window closes, `close()`, windows for
detached tiles (`open_window()`, `close_window()`, `set_window_closed_handler()`), native menus where the toolkit has
them (`native_menus()`, `set_menus()`, `set_command_handler()`), a close request the application may refuse
(`set_close_handler()`), `post()` of a task after the current event, `last_frame_ms()`, `frame_count()` and
`renderer_name()`; `show_detached_tiles(TileWorkspace*, const TextMetrics*)` undocks and docks the tiles of a
workspace once for every backend. `viz::WorkbenchHostOptions` names the application, title, size and icon.
- `viz::qt::QtWorkbenchHost` (mne_viz_qt, new) implements it with a `WorkbenchWindow` and the Qt event loop (makes the
  `QApplication` if there is none).
- `viz::sdl::SDLHost` implements it directly: its own `set_window_closed_handler()` is now the one of `WorkbenchHost`;
  `close()` before `run()` makes `run()` return at once; closing the main window, Escape or a quit request ask the
  close handler first and the loop runs on while it refuses; new `post()`, `frame_count()`, `native_menus()` (false)
  and `set_menus()` (ignored: the application draws its menu).
- `viz::qt::WorkbenchWindow` gained `openWindow()`, `closeWindow()`, `setWindowClosedHandler()` and
  `setCloseHandler()`; the windows of detached tiles are built on them. `viz::qt::RenderSurfaceView` gained
  `frameCount()` and `rendererName()`.
- `ex_viz_workbench --qt-host` runs the screens through `QtWorkbenchHost` with the same code as `--window` (SDL).

**MNE Scan window code (mne_scan_ui).** All window logic of the hosts exists once in `scan_window_host.h`:
`run_scan_window(viz::WorkbenchHost&, ScanWindowArguments)` (menus, detached tiles, the close request while recording,
the service executable, `--frames`, `--stats`) and `run_scan_window(const ScanWindowArguments&,
std::span<const ScanWindowBackend>)` (usage, errors, backend choice). `ScanWindowArguments`,
`parse_scan_window_arguments()`, `scan_window_usage()` and `ScanFrameStatistics` moved there from `scan_window.h`;
`parse_scan_window_arguments(argc, argv)` no longer takes the host name and reads `--backend` into
`ScanWindowArguments::backend`; `scan_window_usage(program, backends)` lists the backends built. `ScanExitCode` moved
from the application's `headless.h` to `mne_scan_core` (`scan_exit_code.h`).

**Quality.** mne_scan's Qt usage fell to zero (tokens 10 -> 0, no Qt module); the viz/backends/qt ceilings rose once
for `QtWorkbenchHost` (tokens 2409 -> 2434, reason in `qt_usage_policy.json`). The coverage scope
`src/apps/mne_scan/sdl/` is gone with its code. New tests: the `WorkbenchHost` logic with a fake host
(test_viz_workbench), `QtWorkbenchHost` (test_viz_qt_render_surface_view), `SDLHost` as a `WorkbenchHost`
(test_viz_sdl), `run_scan_window()` with a fake host and both backends as processes (test_scan_window). Documentation:
the MNE Scan manual (`--backend`), the library architecture page (application hosts of the workbench) and the
backends README.

### Fixes for staging CI (7 Dec 2026)

- MNE Scan reads its recent setups from a named document instead of a reference into a destroyed temporary (GCC
  `-Wdangling-reference`); `ScanSession::stream_info` appends named JSON values (GCC 14 `-Wmaybe-uninitialized`).


### MNE Scan visual polish and documentation screenshots (T4.4, G4; N9/P12)

**Welcome screen.** The examples carry the modality of their setup, read from its sources and nodes
(`scan_setup_modality()`, also for sources such as `volume_folder_source`): "Real-time fMRI" now says fMRI (was EEG),
the head-position example MEG and HPI. The hero between the subtitle and the cards gives way in a short window, so the
hint "Every action is also in the command palette" stays above the event strip at 1280 x 800 (was clipped by it).

**No local paths on screen.** The Pipeline rail shows a source by its scheme and file name
(`fiff://sample_audvis_raw.fif`, was `fiff:///Users/.../sample_audvis_raw.fif?realtime=1`); the full URI is the row's
tooltip (`scan_source_label()`, new `ScanListRow::tooltip`, `ScanListPanel::tooltip()`).

**Narrow tiles.** A tile header without room for its title shows its first part ("Evoked · Auditory left" to
"Evoked"), then its short title, then a few letters, then the icon alone, with the full title as tooltip; it gives the
room of its maximise button to the title (the overflow menu still maximises). New field `WorkbenchTile::short_title`
(MNE Scan: Topo, Cov, HPI, Hb, Blocks, Frame, Sources, Network, Loop, PSD, Doppler, Raw, EEG, fNIRS); "To..." and
"Co..." are gone. Quick controls that do not fit whole are hidden instead of drawing an empty group. The colour bars of
the topography and the covariance keep their values readable: beside the bar where it leaves 60 units, below its ends
otherwise (`scan_draw_colour_bar()`; was "-487 ▌▌ 487 fT" over the bar); the low value has a proper minus sign.

**Modalities.** fNIRS: the haemoglobin traces fill the window from the left, the window grows in steps of 30 s up to
the history and then scrolls, and the time axis has round, distinct ticks (`scan_time_ticks()`; was "0 s 0 s 0 s 0 s
0 s 0 s 5 s" with the traces at the right edge). Real-time fMRI: the tiles are titled Axial, Sagittal and Coronal
(was "Volume" three times) and follow the plane chosen in the switcher. MRI: the arrows of the closed-loop diagram
shorten before the boxes, a name too long for its box takes a smaller size, the detail wraps to two lines, and a short
tile makes the boxes lower so "Loop latency" stays in view.

**Head position example.** New example setup `resources/mne_scan/setups/scan_hpi.mna` ("Head position", window
command `example.scan_hpi`): `head_position_stream` fits the coils of `mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif`
(replayed in a loop) on the raw data, the live view shows the MEG band-passed 1 to 40 Hz, and the head-position layout
follows. Listed on the manual's modalities, shipped-setups and head-position pages.

**Traces.** The live trace browser marks every second with a faint grey hairline (14 %) instead of darkening every
other second by 8 %, as in the Clinical Calm design (overlay.frag, its software twin in mne_viz, the regenerated SDL
GPU shaders). The image export of `TraceGeometry` (`style.grid`) keeps its lane lines and time ticks and drops the
bands. Goldens `trace_browser.png`, `trace_frame.png` and `trace_figure.svg` updated.

**Errors instead of a crash.** `source_estimate_stream` reads its `forward` file with `Forward::read()`: a file that
cannot be read is an `InvalidParameter` error naming it (setup.load fails, the event log says why, the service goes on)
instead of an uncaught exception that ended the acquisition service.

**Documentation screenshots (G4).** New `mne_doc_shots` kind `mne_scan_window`: it starts the acquisition service with
private settings, attaches the MNE Scan window without a host, runs window commands and waits for facts of the window
(`trigger`, `wait_s`, `wait_for` step/modality/state/tiles/view key), dismisses the toasts and draws the window through
the software renderer (`test_doc_shots` covers it). Eleven manifest entries at 1440 x 900 (`mne-scan/session`, `devices`, `check`, `record-meg`,
`inspector-parameters`, `pipeline`, `layout-hpi`, `layout-mri`, `layout-rtfmri`, `layout-fnirs`, `layout-fus`) replace
the `TODO(screenshot P6c)` placeholders of the MNE Scan manual pages. The DocShots job clones mne-cpp-test-data, links
the cached MNE-sample-data (`mne-sample-data-v4`) and sets `MNE_DOC_SHOTS_HAVE_SAMPLE_DATA` for the shots that replay
recordings; the others use the synthetic and simulated devices. The hardware page now says where impedances are
measured (the device controls on the Devices step, not the Check step). The retired 2.x shots (`mne-scan/main-window`,
`plugin-toolbar`, `pipeline-fiffsim-writetofile`, `writetofile-setup`) are gone from the 3.0 visual baseline.


### Shaders in mne_viz, a Qt-free shader toolchain, Direct3D 12 and symmetric backends (D44, T18.8; N10/P13)

**Shaders belong to mne_viz.** The GLSL sources (Vulkan dialect, one `.vert`/`.frag` per shader id of `GPUFrame`) moved
from the Qt backend to `src/libs/mne/viz/gpu/shaders` (was `viz/backends/qt/3d/shaders` and
`viz/backends/qt/viewers/helpers/shaders`). `mne_viz_qt` compiles them from there with `qt_add_shaders` under the same
resource paths, so `RhiFrameRenderer` finds them as before.

**SDL shaders without Qt.** `scripts/viz/generate_sdl_shaders.py` compiles the GLSL with glslang (SPIR-V) and
SDL_shadercross (SPIRV-Cross for MSL, DirectXShaderCompiler for DXIL) instead of Qt's `qsb`; the committed
`src/libs/mne/viz/backends/sdl/renderer/sdl_gpu_shaders.inc` (was `sdl/sdl_gpu_shaders.inc`, SPIR-V and MSL) now holds
SPIR-V, MSL and DXIL, and the resource counts of every stage are checked against SDL_shadercross' reflection. The tools
are pinned in `scripts/viz/shader_tools.json` (glslang 16.7.0, SDL_shadercross 44d743a8 with its vendored SPIRV-Cross,
SPIRV-Tools and DirectXShaderCompiler, SDL 3.4.20) and built from source by the new `scripts/viz/build_shader_tools.sh`;
the generator fails with a clear message when a tool is missing or built from other pins (`--qsb` is gone; new
`--tools`, `--glslang`, `--shadercross`, `--unpinned`, `--verify`). A new CI job (`_reusable-sdl-shaders.yml`, Linux,
the tools cached by their pins) regenerates the file bit for bit; `--check` compares the digest of the sources and pins.
`check_headers.py` (rule `toolkit`) now also fails on any mention of Qt in `viz/backends/sdl`, the generator, the tool
builder and their workflow. glslang and SDL_shadercross are in the SOUP catalog as build tools.

**Direct3D 12.** `SDLGPURenderer` draws with DXIL on Direct3D 12 (`SDLGPURenderer::shader_formats()` adds DXIL; the
format is MSL on Metal, DXIL on Direct3D 12, SPIR-V on Vulkan); SDL picks Direct3D 12 before Vulkan on Windows.
`renderer_name()`/`backend_name()` report e.g. "direct3d12/dxil". `SDLOffscreenRenderer` takes an SDL GPU driver
(`SDLOffscreenRenderer("vulkan")`, default SDL's choice) and lists the usable ones (`SDLOffscreenRenderer::gpu_drivers()`);
`test_viz_sdl --gpu` runs on every one of them. `test_viz_sdl` and the new conformance test are built in the Qt-free
configuration too (they were QtTest-free but only built with Qt), and the Windows Qt-free CI job now builds
`mne_viz_sdl` with the pinned SDL 3.4.20 and runs the GPU tests on Direct3D 12 with the WARP software adapter (the
runners have no GPU).

**Every backend draws every shader the same.** New `test_viz_backend_conformance` draws one scene per shader (traces
with their overlay, screen overlay, lit meshes with depth, anatomical, holographic, channel data on a surface,
normals, electrodes, dipoles, MRI slice, video disk, video decal with and without relief) with the software renderer,
SDL GPU on every usable driver and QRhi offscreen, and compares the images within recorded tolerances
(`src/tests/common/backend_conformance.h`): SDL Metal, SDL Vulkan (MoltenVK) and QRhi Metal draw identical bytes; the
software renderer differs in single edge pixels and on one-pixel lines. It also checks that the SPIR-V of `qsb` and of
glslang have the same entry points, inputs, outputs, uniform block layouts and samplers. Fixed on the way: the
software renderer blended a fragment's colour before clamping it, so translucent glyphs brighter than white (dipoles)
differed from the GPU on 1.5 % of the pixels; `video_decal_depth` had no software twin (new, with
`SoftwareBindings::sample_level()` for GLSL's `textureLod()`).

**Symmetric backends.** Both backends consist of `host/`, `renderer/` and `services/` (D44):
`viz/backends/sdl/sdl_host.h` -> `sdl/host/sdl_host.h`, `sdl/sdl_offscreen_renderer.h` ->
`sdl/renderer/sdl_offscreen_renderer.h` (also `sdl_gpu_renderer`, the shaders), new internal
`sdl/services/sdl_host_services`; `viz/backends/qt/kit/{qt_workbench_host,workbench_window,render_surface_view}.h`,
`plots/helpers/sceneinput.h` and `qtdispatcher.h` -> `qt/host/`, `plots/helpers/{rhiframerenderer,scenepainter}.h` ->
`qt/renderer/`, `kit/qttheme.h`, `qtsettingsstore.h` and `qtconversions.h` -> `qt/services/`. The access headers `viz_qt.h` and
`viz_sdl.h` include the new paths. New `scripts/quality/check_backend_structure.py` (Quality job) fails on any other
file in a backend; the legacy files of `viz_qt` (the Qt-only 3-D stack and the QWidget forms and views, retired by
T18.9 and T18.10) are listed in `scripts/quality/backend_structure_policy.json` and may only become fewer. The Widgets-free
files of `qt_usage_policy.json` follow (`renderer/*`, the dispatcher, conversions and settings store). Documented in
`src/libs/mne/viz/backends/README.md` and on the library architecture page (shader pipeline).


### MNE Scan: event strip time axis, narrow tile headers, task blocks of fNIRS and fUS (T4.4; N9/P16)

**Event strip time axis.** The time labels of the event strip no longer run into each other in narrow windows (was
"-58 s-48 s-38 s..." with the Pipeline rail open at 1440 x 900). The new free function `event_strip_ticks()` (with
`EventStripTick`, `<mne/viz/workbench/workbench_shell.h>`) places the ticks like a time axis: in whole steps back from
the current time (1, 2, 5, 10, 15, 30 s, 1, 2, 5, 10, 15, 30 min, 1 h; labels in the unit of the step, "-30 s",
"-20 min"), the step the shortest whose labels keep a gap; a label that would overlap its neighbour or leave the axis
is left out. The ticks stay in place while the window moves (was: ticks at absolute times with labels relative to now,
changing every second). A narrow strip first hides its summary (shown as the axis' tooltip then), then the labels of its
marker keys. `TimelineMarker::duration` (new) draws an event with a length as a box; `WorkbenchShell::event_strip()`
(new) returns the shown content. MNE Scan keeps the triggers of the last minute for the strip (was: only those still
in the 12 s sample history, so a "last minute" strip showed triggers in its last 12 s only), counts only the markers
of the current run, and says "1 block", "1 trigger", "1 marker" (was "1 blocks").

**Narrow tile headers.** A tile header chooses what to keep by importance (was: the title took the room first, and a
tab stack whose tabs did not fit showed neither icon nor title, e.g. the evoked responses of four conditions in the
Record step with the Pipeline rail and the Session inspector at 1440 x 900): it gives up the maximise button, then the
title (first part, short title, a few letters, nothing; the full title is the tooltip), the badge (to its short form)
and last the view-kind switcher, whose kinds the overflow menu then lists. A tab stack without room for its tabs shows
its active tile with a switcher ("1/4 v") that lists the stacked tiles. New field `WorkbenchTile::short_badge`: a tile
with a short badge keeps it before its title (MNE Scan: "11 avg" for evoked responses and averaged source estimates,
"HbO/HbR"); other badges shorten to their first part ("MEG 306 · 600 Hz" to "MEG 306") and are dropped before the
title. The badge shows its full text as tooltip. The overflow menu handles split right/down from the keyboard too.

**fNIRS and fUS task blocks reach the window.** Sources without a stimulus channel describe their triggers as events
of their stream (the synthetic fNIRS and fUS sources mark each task block with code 3, "task", and its length; a
stimulus channel is impossible on an image stream such as fUS). The acquisition service (`ScanSession`) now reads the
events of every such stream of its devices that a `stream_source` reads (a reader of its own, without gating) and logs
them as `"trigger"` events (sample of the reference source, code, label, duration in seconds and samples, source,
stream); an active recording keeps them as annotations with their length ("task", 15 s). Streams with a stimulus
channel are unchanged (their triggers stay in the samples). The window gives these triggers to its streams without a
stimulus channel (`ScanStreamData::add_trigger()`, `has_stimulus_channel()`, `Trigger::duration`), also those logged
before a stream was shown: the event strip shows the task blocks as boxes ("2 blocks · 0 markers in the last minute"),
the haemoglobin traces the block lengths, and the fNIRS block average fills after the first task block and its
recovery (was: always "No complete block yet"), with the block length the triggers give. The event log shows them with
a bolt icon; `ui.inspect` reports the strip (`strip.markers`, `strip.blocks`, `strip.summary`) and the block average
the complete blocks independent of painting.

**Documentation.** The fNIRS screenshot waits for the first filled block average instead of a fixed 40 s; the manual's
modalities page explains how the task blocks of fNIRS and fUS reach the event strip and recordings.

### Fixes for staging CI (7 Dec 2026, afternoon)

- The shader tools are built with clang on Linux, as on macOS (DirectXShaderCompiler built with GCC failed on
  `dipole.vert`); `find_shader()` returns the element instead of an iterator (MSVC); the backend conformance test keeps
  `mne_viz_qt` loaded on Linux to read its shader resources.
- MNE Scan keeps the operator's theme when a saved workspace arrives later, and `ui.screenshot` waits up to two minutes
  for a whole window drawn in software.


### One 3-D path: the toolkit-free brain scene replaces the Qt-only 3-D stack (TASK 14, N10/P14; D44, T18.9)

**New in `mne_viz` (`src/libs/mne/viz/brain`, no Qt, `@since 3.0.0`).**

- **`BrainSceneView`**, the interactive 3-D brain scene of MNE Inspect, MNE Align, MNE Analyze, MNE Analyze Studio,
  `mne_dipole_fit` and the examples, as a `RenderSurfaceClient`: `qt::RenderSurfaceView` draws it with QRhi,
  `sdl::SDLHost` with SDL GPU, `snapshot()`/`savePng()` with the software renderer (headless, no GPU). It shows the
  objects of a `BrainSceneTree` (cortical surfaces and annotations, BEM, MEG/EEG sensors and the helmet, digitizer
  points, dipoles, source spaces, networks) plus intracranial electrodes, up to three MRI slices, a video billboard or
  decal with a depth frame, live/static markers, a live ray, a probe and the head movement path; one view or two to
  four panes with their own camera preset and render state, persisted through a `SettingsStore`; orbit, pan, zoom,
  splitter drags, auto-rotation (`tick()`); hover labels and picks (`PickResult`: cortical vertex, electrode contact,
  MRI voxel with voxel/orientation/intensity, sensor, BEM, dipole); source estimates and sensor fields from files or
  real-time streams, delivered through the constructor's `Dispatcher`. Everything it reports is a callback in
  `callbacks()` instead of a Qt signal. A click on a pane's name opens a **menu of camera presets drawn by the view
  itself** (`PopupMenu`), the same in Qt and SDL; an application can take the request with `preset_menu_requested`.
- **`BrainSceneTree`**: the scene's objects as an `ItemTree` with visibility (passed on to children), colour, opacity
  and a transform per node, listeners for inserted/changed/removed nodes; `addSurface`, `addAnnotation`,
  `addBemSurface`, `addSensors`, `addDipoles`, `addDigitizerData`, `addSourceSpace`, `addNetwork`, `find`, `remove`.
- **`MRISliceObject`**: an MRI slice as a textured quad; `orthogonal(volume, point)` cuts the three slices MNE Inspect
  shows, with `intersect()`, `voxelAt()`, `intensityAt()` and window/level.
- **`BrainMarker`** (a transient sphere) and **`SceneState` listeners** (`addListener`/`removeListener`), which the
  MNE Inspect plugins follow instead of the Qt signals of `MultimodalScene`.
- `qt::QtSettingsStore()` stores in the application's own `QSettings`.

**Removed from `mne_viz_qt`** (`src/libs/mne/viz/backends/qt/3d`, about 10,500 lines, the `MNE_VIZ_QT_3D` define and
21 API classes). Old -> new:

| Removed (`mne::viz::qt`) | Use instead (`mne::viz`) |
|---|---|
| `BrainView`, `BrainViewCore`, `BrainViewHost` | `BrainSceneView` in `qt::RenderSurfaceView` or `sdl::SDLHost` |
| `BrainWindow` (QWindow host) | `qt::RenderSurfaceView` / `sdl::SDLHost`, which host every `RenderSurfaceClient` |
| `BrainTreeModel`, `AbstractTreeItem`, `SurfaceTreeItem`, `BEMTreeItem`, `SensorTreeItem`, `DipoleTreeItem`, `SourceSpaceTreeItem`, `NetworkTreeItem`, `DigitizerTreeItem`, `DigitizerSetTreeItem` | `BrainSceneTree` |
| `MultimodalScene` | `SceneState` with listeners |
| `SliceObject` | `MRISliceObject` |
| `VideoOverlay` | `BrainSceneView::pushVideoOverlayFrame()`, `pushVideoDepthFrame()`, `setVideoOverlay...()` |
| `RayPicker`, `RayHit` | `BrainSceneView::castRay()`, `PickResult`, `intersectWorldRay()` |
| `MultiViewLayout` | `PaneLayout` |
| `LiveMarker` | `BrainMarker` |
| `SourceEstimateManager`, `SensorStreamManager` | `SourceEstimateSession`, `SensorStreamSession` (owned by `BrainSceneView`) |
| Qt signals of `BrainView` (`timePointChanged`, `hoveredRegionChanged`, `surfacePointClicked`, ...) | `BrainSceneView::callbacks()` (`time_point_changed`, `hovered_region_changed`, `surface_point_clicked`, ...) |

**Applications.** MNE Inspect (main window, pick read-out, electrodes and MRI slices plugins), MNE Align (3-D view;
`Align3DView::followViewState()` keeps the pane and shader combos in step), MNE Analyze (3-D view plugin; the control
manager's data tree mirrors the `BrainSceneTree` with check boxes for visibility and Remove), MNE Analyze Studio
(3-D extension) and `mne_dipole_fit` show `BrainSceneView`. Voxel picks in MNE Inspect's 3-D view now move the MRI
crosshair. MNE Inspect, Align and Analyze use less Qt than before (ceilings lowered: Align 626 -> 603 tokens,
Analyze 3215 -> 3214, Inspect 1173 -> 1159; `mne_viz_qt` 2434 -> 1658, public Qt header includes 77 -> 42).

**Examples and tools.** `ex_brain_scene` is Qt-free and opens MNE Inspect's multimodal scene (MRI slices of a
phantom volume, two depth leads and a grid, a video overlay) with `--show qt|sdl` (`--frames N`, `--png file`); the
Qt examples with a 3-D view (`ex_fs_surface`, `ex_plot_source_estimate`, `ex_plot_forward`, `ex_coreg`,
`ex_connectivity`, `ex_connectivity_comparison`, the inverse and clustered-inverse examples) take
`--backend qt|sdl`. `mne_screenshot_regression` renders the brain view with `BrainSceneView` and needs no Qt
(`--renderer view|software`; `qt` is accepted as an alias of `view`).

**Tests.** New `test_viz_brain_scene_view` (Qt-free; also in the Qt-free build, like the ported
`test_multimodal_scene`): tree, slices, panes and settings, frames, picking, overlay labels, the drawn preset menu.
`test_viz_qt_brainview` became `test_viz_brain_scene_integration` (sample data; the view, tree, sessions, workers and
renderables, no `mne_viz_qt`); `test_viz_qt_brain_window` was removed, its shader check and a `BrainSceneView` hosted
in `RenderSurfaceView` moved to `test_viz_qt_render_surface_view`. `test_mne_inspect_multimodal` checks that a voxel
pick moves the crosshair.

**Documentation.** The 3-D brain scene is documented with `mne_viz` (old -> new table on the Visualization page); the
`scene_only` screenshot kind renders MNE Inspect's multimodal scene with the software renderer instead of a
placeholder (new shot `inspect-multimodal/scene` on the multimodal manual page).


### One form and view path: MNE Browse, the tools and the examples leave the QWidget plots and views of `mne_viz_qt` (TASK 15, N10/P15; D44, T18.10)

**New in `mne_viz` (no Qt, `@since 3.0.0`).**

- **`ChartFigure`** (`figures/chart_figure.h`), a `SceneFigure` that draws any chart through a painter function.
  `ChartFigure::painter_of(chart)` makes that function for `LineChart`, `ImagePlot`, `BarChart`, `SplinePlot`,
  `VectorPlot` and the other charts that draw into a `Canvas`. A `FigureView` shows the figure on screen, in
  `qt::RenderSurfaceView` or `sdl::SDLHost`, and `picture()` renders it at any size for `FigureWriter`.
- **`PanelView`** (`panels/panel_view.h`), a `RenderSurfaceClient` that shows a `Panel` in one surface: its form in a
  `FormView` at the top (at most 60 % of the height) and its figure, if it has one, in a `FigureView` below. It is
  the toolkit-free counterpart of `qt::PanelWidget`.
- **`RawTraceBuffer`** (`views/raw_trace_buffer.h`), a `TraceBuffer` that describes its channels with a measurement
  info: FIFF kinds, units, scales and bad channels, plus virtual channels. `set_info()` also takes over the sampling
  rate, and `mark_bad()` updates the info. It is ported from `qt::ChannelDataModel`.
- `ImagePlot::set_data(const Eigen::MatrixXd&)` and
  `ImagePlot::set_time_frequency(tf, sample_rate, lower_hz, upper_hz, tmin)`, which draws a time-frequency map with
  axes in seconds and Hz.

**Removed from `mne_viz_qt`.** About 2,700 lines and 9 API classes were removed. Old -> new:

| Removed (`mne::viz::qt`) | Use instead (`mne::viz`) |
|---|---|
| `LinePlot` | `LineChart`, on screen as `ChartFigure` in a `FigureView` |
| `HeatmapPlot` | `ImagePlot` (`set_data(matrix)`) |
| `TimeFrequencyPlot` | `ImagePlot::set_time_frequency()` |
| `Plot`, `AxesWidget` | `VectorPlot` / `LineChart` |
| `FilterPlot` | `FilterResponsePlot`, on screen as `FilterResponseFigure` |
| `FigureExporter` | `FigureWriter` (`FigureWriter::save(chart.render(...))`) |
| `ChannelDataModel`, `ChannelDisplayInfo`, `DetrendMode` | `RawTraceBuffer`, `TraceBuffer::ChannelSpec`, `viz::Detrend` |
| `PanelWidget` (outside MNE Analyze) | `PanelView` in `qt::RenderSurfaceView` or `sdl::SDLHost` |
| `SceneViewport` (MNE Browse) | `FigureView` in `qt::RenderSurfaceView` |
| `detail/layout_reset.h`, `detail/scoped_flag.h` | not needed |
| `plots/helpers/svg_writer.h` | `services/svg_writer.h` (same class `qt::SVGWriter`, now a Qt host service for the vector export of QPainter-drawn widgets) |

`viz_qt` now holds its host, its renderer and its services. The only other files left are the QWidget forms, views and
Qt item models that MNE Analyze 2.x and MNE Analyze Studio still use: `kit/` (`PanelWidget`, `SettingsPanel`,
`ItemListView`, `ItemTreeView`, `SceneViewport`), `viewers/` (`AbstractView`, `MultiView`, `MultiViewWindow`,
`ProgressView`, `BidsViewModel`, `ChannelInfoModel`, `EvokedSetModel`, `PreprocessingOperator`, `SelectionItem`,
`TimeRulerWidget`) and `detail/map_value.h`. `backend_structure_policy.json` lists these 31 files under
"TASK 16 (MNE Analyze 2.x) / T15.7 (MNE Analyze Studio)", and the list may only shrink.

**MNE Browse.**
- The raw view draws a `RawTraceBuffer`.
- The channel selection dock is a `PanelView` and the average window's layout is a `FigureView`, each in a
  `qt::RenderSurfaceView`.
- The channel tables show a `viz::ChannelTable`. The channel info window keeps the table and shows it in a
  `QStandardItemModel`, with cells centred and no row header.
- Selections are `SensorLayout::Sensor` and `AverageLayoutFigure::Channel` instead of `SelectionItem`.
- `FilterOperator` stands alone and needs no Qt (`std::string` name, `int` FFT length).
- The `assignedOperatorsChanged` signal of `RawModel` was never connected and is gone.
- The channel selection panel now stores its settings in the application's own settings under `ChannelSelection`,
  instead of `QSettings("MNECPP")/MNEBrowse`.
- Qt use went down from 4,512 to 4,499 tokens.

**Examples.**
- The example window library (`ex_brain_scene_window`) shows any render surface client (`show_surface`), or several
  as workbench tiles (`show_tiles`), in Qt or SDL; `--backend qt|sdl` picks the backend.
- `ex_plot_widgets` needs no Qt. It shows the chart types of `mne_viz` as `ChartFigure` tiles (`--show qt|sdl`,
  `--frames N`) and was moved to the Qt-free examples. `ex_acq_oddball` needs no Qt either.
- The examples that saved `LinePlot` or `HeatmapPlot` figures now draw `LineChart` or `ImagePlot` and save with
  `FigureWriter`: `ex_dsp_filter`, `ex_read_evoked`, `ex_read_raw`, `ex_averaging`, `ex_inverse_mne`,
  `ex_inverse_cmne`, `ex_acq_record`, `ex_read_epochs`, `ex_connectivity_metrics` and `ex_dsp_spectral`.
- The following examples show their plots and panels as tiles of one workbench in Qt or SDL: `ex_plot_raw`,
  `ex_spectral`, `ex_tf_plot` (a `TimeFrequencyPanel` in a `PanelView`), `ex_histogram`, `ex_connectivity` and
  `ex_connectivity_comparison` (a `ConnectivityPanel` next to the brain scene). The connectivity examples no longer
  open their unused Qt plot windows.
- `ex_acq_devices` feeds its trace browser from a `RawTraceBuffer`. `ex_viz_figures` shows a panel through a
  `PanelView`. `ex_acq_scope` saves its scope widget through `FigureWriter`, at a device pixel ratio of 1.
- The gallery moved `ex_plot_raw`, `ex_plot_widgets`, `ex_spectral` and `ex_tf_plot` from the `viz_qt` category to
  `viz`.

**Tests.**
- `test_viz_qt_plots` became `test_viz_charts`, which tests the charts without Qt.
- `test_viz_figure_view` tests `ChartFigure` and `PanelView`, and `test_viz_trace_buffer` tests `RawTraceBuffer`.
- `test_viz_qt_viewers2` runs the trace browser on `RawTraceBuffer`.
- `test_engine_evoked_stream` uses the Qt-free `FilterOperator`.
- `audit_example_figures.py` looks for `FigureWriter::save` only.

**Ceilings (only down).**
- Qt usage: `mne_viz_qt` went from 1,658 to 1,485 tokens, and its public Qt header includes from 42 to 34. MNE Browse
  went from 4,512 to 4,499.
- Access headers of `mne_viz_qt`: 180 includes / 9,800 lines down to 74 / 4,400.
- Relative includes of `mne_viz_qt`: 16 down to 11.
- Traceability: the floor of `viz_qt` falls with its 9 removed tested classes, from 32 to 23. The floor of `viz`
  rises from 226 to 237: `ChartFigure`, `PanelView` and `RawTraceBuffer`, plus eight classes whose tests already
  existed and are now named in the registry (`ElectrodeObject`, `GeometryInfo`, `MeshInterpolation`,
  `SourceDataWorker`, `SensorInterpolationMatrixWorker`, `SourceInterpolationMatrixWorker`, `PickResult`,
  `SceneLayer`). In total, 645 classes name their test instead of 643.

### Fixes for staging CI (8 Dec 2026)

- The brain scene tree walks its subtrees recursively and MNE Analyze's data tree appends child ids one by one (GCC 14
  false `-Wstringop-overflow`); `ex_brain_scene`'s window library is built in WebAssembly too, its plain executable not.
- `blochsim://` publishes a TR's echo time and count before its samples, so a reader that sees the samples reads the
  matching status (a race in `test_acq_blochsim` under RealtimeSanitizer).


### Fixes for the connectivity examples (8 Dec 2026)

- **viz (brain)**: `GeometryInfo::scdcInterpolationMat` and `GeometryInfo::scdc` no longer index out of bounds when a
  source vertex or a neighbour index is not on the mesh (for example the label ids that a clustered source space keeps
  as its `vertno`). Such sources keep an empty interpolation column (an infinite distance column in `scdc`) and are
  reported with one warning. Previously the brain scene crashed with `EXC_BAD_ACCESS` while loading the source
  estimate of `ex_connectivity` and `ex_connectivity_comparison` (Qt and SDL windows).
- **examples**: `ex_connectivity` and `ex_connectivity_comparison` place the sources of a clustered inverse at their
  cluster centroids (`cluster_info.centroidVertno`) in the brain scene instead of using the label ids as vertices.


### MNE Analyze Studio retired; MNE Browse plots and exports through mne_viz (T15.7, T18.10; D24, D44)

**MNE Analyze Studio is removed** (D24). Its agent host is replaced by the command registry and the MCP gateway
`mne_mcp`, its workflows by MNA pipelines and setups. The application (`src/apps/mne_analyze_studio`: Workbench,
Neuro Kernel, Skill Host, the SDK, the extensions and skills, the demo workflows and `run.sh`) and its tests are gone;
there is no `mne_analyze_studio*` target and no `BUILD_MNE_ANALYZE_STUDIO` option any more.

| Analyze Studio | Now |
|---|---|
| Skill Host and skills (`mne.skills.temporal_filter`, `mne.skills.source_estimation`) | commands in the registry, exposed to agents by `mne_mcp` |
| MNA project skills `read_mna`, `write_mna`, `run_mna_graph` | `mne_show_mna`, `MnaFile::read()`/`MnaFile::write()` (`mne_mna`), MNA graph execution in `mne_engine` |
| Neuro Kernel; MCP router and JSON-RPC sockets | the engine in each application; the control channel and `mne_mcp` |
| Workbench chat and LLM tool planner | the user's MCP client |
| `doc/website/docs/manual/analyze-studio.mdx`, `mne-analyze-studio.mdx` | short "retired" pages pointing to the [Automation Architecture](https://mne-cpp.github.io/docs/development/automation-architecture) (new section "Migration from MNE Analyze Studio") and `mne_mcp` |

- **Removed tests:** `test_studio_core`, `test_studio_raw_model`, `test_studio_neuro_kernel`, `test_studio_skill_host`,
  `test_studio_mna_skills`, `test_studio_extension_widgets`, `test_studio_dummy3d_view`,
  `test_mne_analyze_studio_core_capabilities`, `test_mne_analyze_studio_workflow_integration`,
  `test_mne_analyze_studio_workbench`, `test_mne_analyze_studio_scene_jsonrpc`, `test_mna_skill_graph_equivalence`;
  the `mne_analyze_studio_app` kind of `mne_doc_shots` with its three screenshots and goldens.
- **Removed from `mne_viz_qt`** (used only by the Studio): `TimeRulerWidget`, `TimeRulerEventMark`,
  `TimeRulerReferenceMark` (`viewers/helpers/timerulerwidget.h`), `PreprocessingOperator`
  (`viewers/helpers/preprocessing_operator.h`) and `ChannelInfoModel::assignedOperatorsChanged()`. What remains of
  the QWidget forms and views in `mne_viz_qt` is listed for MNE Analyze 2.x (TASK 16) only.
- **SOUP:** `curl`, which only the Studio's assistant called, leaves the SOUP list and the privacy notes.

**MNE Browse draws its filter and butterfly plots with `mne_viz`** (T18.10, D44). Both were `QGraphicsScene`s
exported by painting on `SVGWriter`; they are now `mne_viz` figures in a `FigureView` hosted by `RenderSurfaceView`,
the same in every backend, and **Export plot** writes SVG or PNG with the toolkit-free `FigureWriter::write()` (the
menu entries and formats are unchanged; a file name without extension gets the one of the chosen filter).

| Before | Now |
|---|---|
| `FilterPlotScene` (MNE Browse) | `viz::FilterResponseFigure::set_plot()` with a `FilterResponsePlot` that draws the phase beside the magnitude (`set_phase()`, `set_phase_color()`) |
| `ButterflyScene`, `ButterflySceneItem`, `LayoutScene` (MNE Browse) | `viz::ButterflyFigure` with `set_axes()` (title, time axis in ms, amplitude axis in fT/cm, fT or µV, crosshair readout under the pointer), `set_gfp()` (global field power per average) and `Channel::color`; `ButterflyPlot::Axes`, `set_gfp()`, `plot_area()`, `time_at()`, `value_at()` |
| `qt::SVGWriter` + `QPainter`, `QImage::save()` for plot exports | `viz::FigureWriter::write(figure, path, scale)`: `.svg` with `write_svg()`, `.png` with `to_raster()` and the bundled fonts |

- With several evoked sets selected the butterfly plot now shows all of them, one colour per set (before, the
  topmost set covered the others); a single set keeps one colour per channel.
- `SVGWriter` stays in `mne_viz_qt` for the raw data view of MNE Analyze 2.x (TASK 16).
- Qt usage ceilings: `viz_qt` 1,485 -> 1,384 tokens, `mne_browse` 4,499 -> 4,180 tokens; traceability floor of
  `viz_qt` 23 -> 19 with its deleted classes, `mri` 1 -> 6 and `fs` 4 -> 5 by naming their existing tests.

### Fixes for staging CI (8 Dec 2026, second round)

- MNE Browse's butterfly scene no longer names the `mne::viz` namespaces that none of its headers declare (MSVC and
  GCC builds of its moc sources); `ImagePlot::set_time_frequency` finds the largest power in a loop (GCC 14 false
  `-Wmaybe-uninitialized` in Eigen's `maxCoeff`); `ex_engine` bounds the median closed-loop latency instead of the
  minimum, because a pulse delayed past the next trigger on a loaded runner is measured from that trigger.
- The `mne-cpp-test-data` submodule is restored after a commit had replaced it by a local link.


### Brain scene: BEM compartments and clustered estimates (8 Dec 2026)

- **viz (brain)**: `BrainSceneView` keys a BEM surface by its compartment (`bem_head`, `bem_outer_skull`,
  `bem_inner_skull`, from the BEM id) instead of the node's name. Callers that named all layers alike (`"BEM"`) kept only
  the last one, which ignored the BEM visibility and was always drawn; now each layer is kept, `setBemVisible()`
  reaches it, and its pick label is the compartment ("BEM: Head").
- **examples, mne_dipole_fit**: `ex_plot_source_estimate` and `mne_dipole_fit` draw the BEM as translucent shells
  (holographic shader), so that the estimate on the cortex and the dipoles inside stay visible. The clustered-inverse
  examples (`ex_plot_source_estimate`, `ex_clustered_inverse_*`, `ex_inverse_rap_music`, `ex_inverse_pwl_rap_music`,
  `ex_roi_clustered_*`, `ex_st_clustered_*`) place their sources at the cluster centroids in the brain scene, as
  `ex_connectivity` does; before, the label ids in `vertno` left almost all sources off the mesh.


### Placement parity of the source estimates, fields and figures with MNE-Python (T19.1, D45)

- **Helmet field maps in the brain view** (`SensorFieldMapper`): with a head-to-MRI transform the helmet is shown in
  MRI coordinates, but its field was computed with coils and sphere origin in head coordinates (up to 60x off).
  Coils and origin now go to the frame of the surface for the helmet as for the head. `BrainSceneView::loadSensors()`
  moves a helmet loaded after `loadTransformation()` into MRI coordinates.
- **Cluster centroids** (`Forward::cluster_forward_solution`): the centroid vertex of a cluster is chosen among the
  sources of that cluster; it could be a source of another cluster of the same label (2 of 405 clusters on the aparc
  parcellation of mne-cpp-test-data), which the brain view, figures, RAP-MUSIC dipoles and connectivity nodes use.
- **Examples**: the evoked sets are read with the -200..0 ms baseline (without it the dSPM of the auditory response
  peaked in the left inferior frontal cortex, now in superior/transverse temporal cortex, as MNE-Python); the raw
  examples average every epoch (no random selection) starting at the rounded sample; the RAP-MUSIC examples whiten
  with the noise covariance as `mne.beamformer.rap_music` (their pairs now lie in both auditory cortices);
  `ex_plot_source_estimate` shows the inflated surfaces.
- **New tests**: `test_inv_source_placement` (parity, dSPM peak source, label and position vs. MNE-Python; clustered
  row k = cluster k inside its label), `test_viz_brain_placement` (rendering oracle for BrainSnapshot,
  SourceEstimateOverlay and BrainSceneView; view-preset anatomy), `TestSensorFieldMapper::fieldMapsInMriFrame`,
  helmet ordering in `test_viz_brain_scene_integration`; `scripts/parity/check_example_placement.py` runs the
  source-estimate examples against MNE-Python.
- **Top view preset follows MNE-Python's dorsal view**: from above with anterior up and the left hemisphere on the
  left (camera on +z, +y up); it was turned by 180 degrees (anterior down). Affects BrainSnapshot figures,
  BrainSceneView panes, MNE Scan, MNE Inspect and MNE Align wherever "Top" is chosen; Bottom already matched the
  ventral view (anterior up, the left hemisphere on the right).

### Scientific correctness is the first priority (D45, G19, TASK 19)

- Every result MNE-CPP shows - its values and where they land on the anatomy - is checked against an independent
  truth (MNE-Python, closed forms); this ranks above every other goal of 3.0. `AGENTS.md` has a section
  "Scientific correctness"; TASK 19 plans typed indices and coordinate frames, one library mapping of estimates onto
  surfaces, expected anatomy per gallery figure, failing example runs on placement warnings, rendering oracles and a
  figure review gate. T10.11 plans Qt-free examples.


### One library placement of source and sensor values on surfaces (T19.3, D45)

- **`map_source_values()` / `spread_over_surface()`** (mne_viz, `viz/brain/source_surface_mapping.h`, new): the values
  of the sources of a `SourceSpaces`, clustered or not, on a FreeSurfer surface of the same subject (white, pial,
  inflated share their vertices), spread as `SurfaceSpread` chooses (`fill_then_smooth` as mne_render,
  `nearest_within(reach, smoothing)`, `grow(steps)`). A clustered source space's vertno holds label ids; its values
  land on the vertices of each cluster. Wrong input is an `ErrorCode::InvalidArgument` instead of a silently empty
  patch: a vertex off the mesh, a cluster without vertices, a surface of another size or hemisphere, a missing
  hemisphere, values of another length.
- **`SourceSpaces::locate()` / `SourceLocation`, `SourceSpaces::hemiOf()`, `SourceSpaceHemisphere::sourceVertex()` /
  `sourceVertices()`** (mne_fwd): the hemisphere, vertex (cluster centroid), vertices, position and name of a source
  row; `ConnectivityData::setNodePositions(Forward, ...)` uses them.
- **`BrainSceneView::loadSourceEstimate(const SourceEstimate&, const SourceSpaces&)`**: shows an estimate in memory with
  its source spaces, placing the rows of a clustered estimate on their centroids itself; no more temporary .stc
  files with centroids written into the vertices by the examples. `SourceEstimateSession::load()` and
  `STCLoadingWorker` take estimates in memory.
- **`NoiseWhitener`** (mne_inv, new): the whitener of the good channels a forward solution, measurement and noise
  covariance share (names matched by `same_channel()`), applied alike to the gain matrix, evoked data or a data
  matrix with named rows, as `mne.beamformer.rap_music` whitens before its scan; replaces the whitening blocks of
  the RAP-MUSIC examples.
- **`GeometryInfo::channelPositionsInMri()`** (MEG through dev_head_t and head->MRI, EEG through head->MRI) and
  **`topomap_position()`** (the azimuthal projection of `mne.viz.plot_topomap`) replace the transformations and
  `project_sensor` of ex_interpolation, ex_fwd_api and ex_compute_forward; ex_interpolation now stops with an error
  instead of leaving the sensors in device coordinates when the transform cannot be read.
- **`ErrorCode::InvalidArgument`** added to `mne::ErrorCode`.
- **Examples**: the 4 MNE, 6 RAP-MUSIC, 5 forward/inverse and 2 connectivity examples drop their own
  sourceVertices/sourceVerticesOf/spreadOverSurface/spread_over_surface/growRegions/locateSource/centroid code;
  every gallery figure is unchanged pixel for pixel (the RAP-MUSIC dipole arrows keep their random colours).
- **New tests**: `test_viz_source_surface_mapping` (locate, placement on vertices and clusters, both hemispheres,
  bit-identical to the former example helpers, errors, inflated = white, BrainSceneView with clustered source spaces,
  sensors in MRI coordinates, topomap projection), `test_inv_noise_whitener`.

### Source interpolation without dense tables (8 Dec 2026)

- `SourceEstimateOverlay` uses the fused sparse SCDC, and `GeometryInfo::scdcInterpolationMat` fills its matrix column
  by column without second copies of its entries; the peak memory of `test_viz_brain_placement` falls from 4.3 GB to
  2.8 GB (it was stopped by CI's 6 GB guard), and the interactive brain view needs less for a full cortex.


### Deterministic dipole figures, clustered estimates in the brain view, RAP-MUSIC on whitened data (P19b, D45)

- **RAP-MUSIC signal subspace** (mne_inv, fix): `RAPMUSIC`/`PowellRAPMUSIC` took every singular value above an
  absolute 1e-5 as signal; for whitened data (unit-variance noise) that is the whole channel space and every pair
  had a subspace correlation of 1. The subspace is now the min(rank, n) largest components, as
  `mne.beamformer.rap_music`. All RAP-MUSIC figures change; the auditory examples now land within about 7 mm of
  MNE-Python (lh G_temp_sup-Lateral, rh S_temporal_transverse / G_temp_sup-Plan_tempo).
- **`DipoleObject`** (mne_viz, fix): deterministic colours: `load(ecdSet, colors)` takes one colour per dipole and
  falls back to a fixed tab10 palette by index (`paletteColor()`, `color()`); dipole figures are pixel-identical from
  run to run. The RAP-MUSIC examples draw the arrows of a pair in a darker shade of the pair colour.
- **`source_value_matrix()`** (mne_viz, new): `map_source_values()` as a sparse vertex × source matrix.
  `BrainSceneView::loadSourceEstimate(stc, src, spread)` streams the estimate through it, so the interactive view
  shows each cluster's value on all vertices of its cluster, then the spreading, exactly as the figures
  (`STCLoadingWorker` / `SourceEstimateSession::load()` take an interpolation builder).
- **`GeometryInfo::scdcInterpolationMat()`** (mne_viz, fix): assembled without triplet copies (chunked per-thread
  column blocks, compressed matrix filled directly): peak memory of one hemisphere 1.29 GB → 0.81 GB, same weights.
- **`ex_roi_clustered_inverse_pwl_rap_music`**: the raw EEG is referenced to the average and whitened with the noise
  covariance (`NoiseWhitener`, new `--cov`), as `mne.beamformer.rap_music`.
- **`scripts/parity/check_example_placement.py`** (fix): positions labelled MRI were head coordinates; they are now
  transformed with the inverse of `mri_head_t`.


### RAP-MUSIC evoked examples verified against MNE-Python on the same grid (P19c, D45)

- **RAP-MUSIC rank** (mne_inv, fix): the numerical rank of the data, the projected signal subspace and the pair
  lead fields counts singular values above 1e-6 times the largest (as `mne.beamformer.rap_music`) instead of above
  an absolute 1e-5, so results no longer depend on units (data in tesla had rank 1). Whitened results unchanged.
- **`Evoked::crop(tmin, tmax)`** (mne_core, new): as `mne.Evoked.crop` (bounds rounded to the nearest sample,
  first/last follow; an empty or inverted window is an `InvalidArgument` error).
- **`ex_inverse_rap_music`, `ex_inverse_pwl_rap_music`**: scan 50 to 150 ms (new `--tmin`, `--tmax`), the window of
  MNE-Python's RAP-MUSIC example. Over the whole epoch the strongest component of Right Auditory is the response
  around 170 ms, not the N100, and one sought pair localized it (lh S_temporal_sup + rh S_central), as MNE-Python
  with one dipole does. Now Right Auditory: lh G_temp_sup-Lateral + rh S_temporal_transverse; Left Auditory: lh
  G_temp_sup-Lateral + rh G_temp_sup-Plan_tempo. On the unclustered oct-6 grid with identical whitened inputs
  (difference 3e-13), the pairs land 0–9 mm (MRI) from MNE-Python's dipoles, in the same or adjacent labels.

### Every example without Qt (T10.11)

- **Examples**: all 92 examples are free of Qt and build in the Qt-free build (`MNE_BUILD_QT=OFF`): options through
  `mne::CommandLineParser`, paths through `std::filesystem`, text through `std::string`/`std::format`, timers through
  `std::chrono`. The window examples choose `--backend qt|sdl` through the toolkit-free host
  (`make_window_host()` of ex_brain_scene_window: `viz::qt::QtWorkbenchHost` or `viz::sdl::SdlWorkbenchHost`) and
  have no Qt code of their own; the brain-scene examples dispatch through the host, so `--backend sdl` now runs
  their loads. Gallery figures and console output are unchanged except for timings, temporary paths and the
  random RAP-MUSIC arrow colours.
- **ex_acq_scope** draws its sweep with mne_viz (a `SceneFigure` in a `FigureView`) instead of a QPainter widget; the
  first sweep no longer shows stale flat lines right of the cursor.
- **ex_acq_devices** is an mne_viz panel (`Panel`/`PanelView`) beside the live trace browser in a `TileWorkspace`
  instead of a QMainWindow; its screenshots are rendered by the software renderer.
- **ex_connectivity, ex_connectivity_comparison** keep their panel settings in a JSON file under
  `user_settings_dir()/examples` (`viz::FileSettingsStore`) instead of QSettings.
- **ex_inverse_rap_music, ex_read_evoked**: the `--doMovie` and `--useCTFComp` options, read but never registered,
  are registered (defaults unchanged).
- **`mne::TemporaryDirectory`** (mne_base, `base/temporary_directory.h`, new): a uniquely named directory under the
  system temporary directory, removed with its contents on destruction unless `set_auto_remove(false)`.
- **`mne::open_with_default_application()`** (mne_base, `base/process.h`): opens a file or folder with the
  application the desktop associates with it.
- **`viz::FileSettingsStore`** (mne_viz, `viz/host/settings_store.h`, new): a `SettingsStore` persisted to a JSON file.
- **Quality**: `audit_qt_usage.py` gains the `examples` scope, Qt-free (`qt_free: true`): every example, also a new
  one, must have no Qt token, include or CMake module; only the host files of the example window helper may name
  the Qt backend. `generate_examples.py` reads the options of examples from `add_option()`.


### Expected anatomy for every spatial gallery figure, placement warnings fail example runs (T19.4, T19.6, D45)

- **`viz::FigurePlacement` / `viz::PlacementPoint`** (mne_viz, `viz/figures/figure_placement.h`, new): the record of
  where a figure places its data - points with a role (`peak`, `dipole`, `sensor`, ...) on a vertex of a hemisphere, at
  a position in MRI, head or device coordinates, at a channel, in a voxel or on a 2-D layout, with value, name and
  time - written next to the figure as `NN_<name>.placement.json`. `add_peak()` records the vertex with the largest
  value a figure draws on a hemisphere.
- **`mne::PlacementIssue` / `mne::placement_issue_tag()`** (mne_base, `base/placement_issue.h`, new): stable codes for
  the warnings that data may land in the wrong place - `[placement/source-off-mesh]`,
  `[placement/vertex-not-in-source-space]`, `[placement/empty-cluster]`, `[placement/missing-transform]`,
  `[placement/frame-mismatch]`. 36 warnings of fwd, inv, core, io, dsp, connectivity and viz (missing device/head or
  head/MRI transforms, mismatched coil, source-space and BEM frames, vertices off the mesh or out of range, labels
  without sources) now start with their tag.
- **`run_examples.py --check`** (and so the `ExampleFigures` CI job) checks every placement record against
  `src/examples/<example>/expected_anatomy.json` with the new `scripts/doxy2mdx/placement.py`, which reads the
  FreeSurfer surfaces and annotations, BEM surfaces, head/MRI transform, channels, digitizer points and T1 volume
  itself: labels of peaks and dipoles (auditory responses on the superior/transverse temporal cortex of both
  hemispheres, V1 on the occipital cortex), distances to MNE-Python's peaks, sensors 15 to 50 mm outside the scalp,
  field extrema at MNE-Python's channels, layouts that keep left/right and front/back, voxels at their surface RAS
  position, vertices at their positions. The run fails when an expectation fails, a figure that places data has no
  expectation, an example using a spatial API has no `expected_anatomy.json`, or a placement warning appears that
  the example does not list with a reason. 39 examples declare their figures (37 figures with expectations, 20
  without, each with the reason).
- **Fix**: `ex_evoked_grad_amp` subtracts the baseline -200 to 0 ms, as MNE-Python's examples read the averages; the
  'Left Auditory' gradient amplitude now peaks with 228 fT/cm at MEG 133x at 82 ms, as in MNE-Python, instead of
  279 fT/cm at MEG 132x at 78 ms with the DC offsets.
- **New tests**: `scripts/quality/tests/test_placement.py` (every check fails on broken input: label ids or source
  indices as vertices, swapped hemispheres, mirrored layouts, positions in the wrong frame, a missing head/MRI or
  device/head transform, a missing baseline, unlisted or stale placement warnings), an end-to-end `--check` case in
  `test_run_examples.py`, `test_figure_placement` in `test_viz_figure_view`, the tagged off-mesh warning in
  `test_geometryinfo`.

### Typed indices and frame-tagged positions (T19.2, D45)

**Added**

- **base**: `mne::VertexIndex`, `mne::SourceIndex` and `mne::LabelId` (`base/strong_index.h`, T19.2): the vertex of a
  surface, the source of a source space (a row of a source estimate) and the id of a label or cluster are each their
  own type. They are constructed explicitly from an `int`, do not convert to `int` or into each other, compare and
  order with their own type only, hash (`std::unordered_map`/`set`), format (`std::format`, `mne::Log`) and are as
  cheap as an `int` (`.value()`). Passing a label id where a vertex is expected no longer compiles. `make_indices()`,
  `index_values()` and `index_range()` convert lists at the boundaries to files and Eigen.
- **core**: `mne::Position` and `mne::PositionSet` (`core/position_set.h`): positions that carry their coordinate
  frame (`FIFFV_COORD_*`), and `Transform::apply()` for them. Combining positions of two frames, applying a transform
  whose `from` is another frame or drawing positions on a surface of another frame returns
  `ErrorCode::InvalidArgument` tagged `[placement/frame-mismatch]` (`mne::frame_mismatch()`).
- **connectivity**: `ConnectivityNetwork::frame()`, `set_frame()` and `transformed()`.
- **inv**: `SourceSpaces::all_vertices()`, `SourceEstimate::row_hemispheres()`, `SourceLocation::label`.

**Changed**

- **fwd**: a clustered source space keeps the vertex of each cluster's centroid as its `vertno` and the label id of
  each cluster in `cluster_info.clusterLabelIds` (`LabelId`). Before, `vertno` held the label ids, so the vertices of
  a clustered forward solution, inverse operator or source estimate (and the vertices of clustered `.stc` files) were
  label ids, which no reader can place on the cortex.
- **connectivity**: `ConnectivityData::setNodePositions(info, picks)` places the nodes in head coordinates: MEG
  sensors are moved from the device with the info's device to head transform (before, MEG nodes stayed in device
  coordinates next to EEG nodes in head coordinates). It returns `Expected<void>`.
- **viz**: the brain view draws sensors, digitizer points and networks in the frame they state: MEG sensors of a
  measurement without a device to head transform, digitizer points of two frames and networks of an unknown frame are
  refused with a `[placement/frame-mismatch]`/`[placement/missing-transform]` warning instead of being drawn at
  wrong positions. MRI-frame digitizer points (e.g. MRI fiducials) are no longer moved by the head to MRI transform.
- **viz**: `SensorFieldMapper` refuses a field map whose sensors do not reach the frame of the surfaces (MEG without a
  device to head transform, electrodes not in head coordinates).
- **viz**: a `FigurePlacement` record refuses a point whose position is in another frame than the record; positions
  are recorded at float precision, as the data they come from.
- **inv**: `MxNE`, `GammaMAP`, `TFMxNE`: `activeVertices` is `activeSources` (`SourceIndex`, columns of the gain), and
  their estimates, like those of `CMNE`, name no vertices (before, the gain columns were stored as vertices).

**Fixed**

- **viz**: in a macOS application bundle the Qt and SDL hosts keep the bundle's icon in the Dock instead of replacing
  it by the plain PNG of `WorkbenchHostOptions::icon`; `viz::runs_in_macos_bundle()` (`viz/workbench/workbench_host.h`)
  tells them.
- **inv**: `LabelTimeCourse::extract()` takes the rows of a label from the label's own hemisphere; a right-hemisphere
  label was matched against the left hemisphere's rows of the same vertex numbers.
- **inv**: the token stream of a `SourceEstimate` (`tokenize()`) leaves out positions and focal dipoles that are not in
  head coordinates instead of writing them as head coordinates, and counts only the dipoles it writes.

**API changes (old -> new, no aliases)**

| Old | New |
| --- | --- |
| `SourceSpace(Hemisphere)::vertno` (`Eigen::VectorXi`; label ids when clustered) | `std::vector<VertexIndex>` (cluster centroids when clustered) |
| `ForwardClusterInfo::clusterLabelIds` / `centroidVertno` / `clusterVertnos` | `std::vector<LabelId>` / `std::vector<VertexIndex>` / `std::vector<std::vector<VertexIndex>>` |
| `SourceSpaces::get_vertno()` -> `std::vector<VectorXi>` | -> `std::vector<std::vector<VertexIndex>>`; new `all_vertices()` |
| `SourceSpaces::label_src_vertno_sel(label, VectorXi&)` | `(label, std::vector<SourceIndex>&)` -> `std::vector<std::vector<VertexIndex>>` |
| `SourceSpaces::locate(Eigen::Index)` | `locate(SourceIndex)` |
| `SourceLocation::index/vertex/vertices/position` | `SourceIndex` / `VertexIndex` / `std::vector<VertexIndex>` / `Position`; new `label` |
| `SourceSpaceHemisphere::sourceVertex(Eigen::Index)` -> `Expected<int>` | `sourceVertex(SourceIndex)` -> `Expected<VertexIndex>` |
| `SourceSpaceHemisphere::sourceVertices()`, `SourceSpace::gradeToVertices()` | `std::vector<std::vector<VertexIndex>>` |
| `SourceEstimate::vertices` (`VectorXi`), constructors of `SourceEstimate`/`VolSourceEstimate`/`VectorSourceEstimate` | `std::vector<VertexIndex>` |
| `SourceEstimate::positions` (`MatrixX3f`) | `PositionSet` |
| `SourceEstimate::indices_by_label(labels, clustered)` -> `VectorXi` | `indices_by_label(labels)` -> `std::vector<SourceIndex>` |
| `FocalDipole::position` (`Vector3f`), `gridIndex` (`int`) | `Position`, `SourceIndex` |
| `SourceCoupling::gridIndices` (`std::vector<int>`) | `std::vector<SourceIndex>` |
| `MxNE/GammaMAP/TFMxNE::activeVertices` (`std::vector<int>`) | `activeSources` (`std::vector<SourceIndex>`) |
| `Beamformer::vertices`, `SourceMorph::compute(VectorXi, VectorXi, ...)` | `std::vector<VertexIndex>` |
| `InverseOperator::assemble_kernel(..., std::vector<VectorXi>& vertno)` | `std::vector<std::vector<VertexIndex>>&` |
| `simulate_stc()`, `simulate_stc_from_waveforms()` (`VectorXi` vertices) | `std::vector<VertexIndex>` |
| `ConnectivityData::setNodePositions(info, picks)` -> `void` | -> `Expected<void>` |
| `ConnectivityData::setNodePositions(MatrixX3f)`, `getNodePositions()` -> `MatrixX3f` | `PositionSet` |
| `ConnectivityMetric::add_nodes(network, count, MatrixX3f)` | `(network, count, PositionSet)` |
| `GeometryInfo::projectSensors(MatrixX3f, MatrixX3f)` -> `VectorXi` | `(PositionSet, PositionSet)` -> `Expected<std::vector<VertexIndex>>` |
| `GeometryInfo::scdc()`, `scdcInterpolationMat()` (`VectorXi` subset) | `std::vector<VertexIndex>` |
| `GeometryInfo::channelPositionsInMri()` -> `Expected<MatrixX3f>` | -> `Expected<PositionSet>` |
| `MeshInterpolation::createInterpolationMat(VectorXi, ...)` | `std::vector<VertexIndex>` |
| `spread_over_surface(surface, std::vector<VectorXi>, ...)` | `std::vector<std::vector<VertexIndex>>` |
| `SourceStream`/`SourceInterpolationMatrixWorker::setInterpolationInfo*/setAnnotationInfo*(..., VectorXi)` | `std::vector<VertexIndex>` |
| `BrainSceneTree::addSensors(type, sensors)` -> `int` | `addSensors(type, sensors, frame)` -> `Expected<int>` |
| `BrainSceneTree::addDigitizerData(points)` -> `int` | -> `Expected<int>` |
| `BrainSceneView::cardinalFiducialsInMri()` -> `std::map<int, Vector3f>` | `cardinalFiducials()` -> `std::map<int, Position>` |
| `FigurePlacement::Frame`, `FigurePlacement(Frame)` | `FigurePlacement(std::int32_t frame)` (`FIFFV_COORD_*`), `frame()` |
| `PlacementPoint::on_vertex(int, int)`, `vertex()` -> `int` | `on_vertex(int, VertexIndex)`, `vertex()` -> `VertexIndex` |
| `PlacementPoint::at(Vector3d)`, `position()` -> `optional<Vector3d>` | `at(Position)`, `position()` -> `optional<Position>` |
| `FigurePlacement::to_json()` -> `std::string` | -> `Expected<std::string>` |

### CI (9 Dec 2026)

- The QtFreeSDK job may take 90 minutes: since T10.11 it builds all 92 examples without Qt.

### Rendering oracles on every renderer and a figure review gate (T19.5, T19.7, D45; N11)

- `test_viz_brain_placement_renderers` draws aparc labels of both hemispheres (lateral, medial and the Top view) through
  `BrainSnapshot` and `BrainSceneView` with the software renderer, SDL GPU on every driver and QRhi, and checks on every
  image the label against its projected vertices (IoU >= 0.98, centroid <= 0.5 px; measured >= 0.995 and <= 0.08 px), the
  anterior/superior/left-right conventions, a lateral label hidden from medial, and the GPU images against the software
  image (<= 0.1 % of pixels; measured 0.007 %). Mirrored, flipped and depth-inverted images are rejected. Without a GPU
  renderer the software part runs and the test reports itself skipped. `BrainSnapshot::frame()` and `resources()` give
  any `GPUFrame` renderer its frame; the oracle helpers are in `src/tests/common/brain_placement.h`.
- `scripts/doxy2mdx/figure_review.py` and the `FigureReview` job: on a pull request the gallery figures are compared with
  the base branch's (before | after | difference, index, placement-record diffs; artifact `figure-review`, 90 days), and
  the job fails until the box of [figure-review-checklist.md](doc/dev-notes/figure-review-checklist.md) is ticked in the
  pull request; the release notes link the reviewed figures. Example-figure artifacts of `main` are kept 90 days (was 30).

### Results equal on every platform (T19.1, D45; N11)

The new figure review found the gallery of macOS differing from the one of Linux CI. Both causes were real:

- **Seeded random draws** (`<mne/base/portable_random.h>`): `std::uniform_int_distribution`, `std::normal_distribution`
  and `std::shuffle` are not specified to the bit, so libc++, libstdc++ and MSVC turned the same seed into different
  k-means starts, clusters, ICA initialisations, cross-validation folds and permutations. KMeans, the simulation, ICA,
  `CovarianceEstimator` and `TTest` now draw with `random_index`, `random_uniform` and `random_normal` on `std::mt19937`
  by a fixed recipe (`test_base_portable_random` pins the values).

| Quantity | Before | Now |
|---|---|---|
| `ex_plot_source_estimate`, lh peak dSPM (clustered) | 15.44 (Linux) / 15.11 (macOS) | 15.547 on both |
| the same, unclustered, against MNE-Python | 30.053312 vs 30.053311 | unchanged (now checked by `check_example_placement.py`) |

- **Topomap triangulation**: four points on one circle made the triangulation depend on the sign of a rounding error
  (fused multiply-adds on ARM); sign tests are now exact with a tie-break by point index and the ring of extra points is
  exactly symmetric. `ex_viz_figures` uses MNE's projected 10-20 positions and equals MNE-Python's map to 4.2e-4 of
  the range (`test_viz_topomap_python`).

### Ground truth for the clustered RAP-MUSIC examples (T19.1, D54; N11)

`ex_st_clustered_inverse_pwl_rap_music` and `ex_roi_clustered_inverse_pwl_rap_music` run on noise drawn from the noise
covariance of the sample data plus sources simulated at known vertices through the example's forward solution (both
transverse temporal gyri; left precentral and right precuneus with nothing in the other six ROI labels), in four phases
(both, left, right, none). `expected_anatomy.json` requires a dipole of every strong pair within 10 mm of a source that is
on (the nearest cluster centres are 4.8-7.9 mm away) and no strong pair where none is; `check_example_placement.py`
rebuilds the same data in MNE-Python (`apply_forward` equal to 1e-7) and runs `mne.beamformer.rap_music` on the same
grid.

| Source | mne-cpp to truth (median) | MNE-Python to truth | mne-cpp vs MNE-Python (figure window) |
|---|---|---|---|
| left Heschl's gyrus | 4.8 mm | 4.8 mm | 0.0 mm |
| right Heschl's gyrus | 7.9 mm | 7.9 mm | 0.0 mm |
| left precentral | 7.9 mm | 7.9 mm | 0.0 mm |
| right precuneus | 6.3 mm | 6.3 mm | 0.0 mm |

Defects found on the way and fixed at the root:

- `simulate_stc()` and `simulate_stc_from_waveforms()` put a right-hemisphere source on the left hemisphere when its
  vertex number also exists there, and dropped a vertex missing from the source space without a word. They take one
  vertex list per hemisphere now and refuse a vertex that is not in its hemisphere
  (`[placement/vertex-not-in-source-space]`); `apply_forward()` splits an estimate by `row_hemispheres()`.
- `Forward::write()` of a clustered forward solution wrote all original sources against the clustered gain columns, so
  MNE-Python read an inconsistent file; it writes the cluster centroids with their own columns.

| Before | Now |
|---|---|
| `simulate_stc(activeVertices, allVertices, params)` (flat lists) | `simulate_stc({lhActive, rhActive}, {lhVertno, rhVertno}, params)` |
| `simulate_stc_from_waveforms(waveforms, activeVertices, allVertices, tmin, tstep)` (flat lists) | `simulate_stc_from_waveforms(waveforms, {lhActive, rhActive}, {lhVertno, rhVertno}, tmin, tstep)` |

`placement.py` selects points by value (`with_value`) and checks the dipoles of a pair as one group (`per_name`).

### Backend-neutral inference in mne_ml (T20.1, D47, D52; N11)

- `BackendDescription` per backend (formats, devices with run-time availability: CPU, CUDA, TensorRT, Core ML, Metal,
  Vulkan, DirectML, WebGPU; precisions; dynamic shapes, streaming state, portable files), `ModelVariant`s of a model,
  `rank_variants()` with a deterministic order and a reason, and `InferenceBackendRegistry::load(variants)` that loads the
  best variant on any backend and falls back along the ranking, the CPU last (`LoadedModel`). ONNX Runtime runs the
  devices through its execution providers; `InferenceStream` is unchanged. `test_ml_inference_backends`: one linear
  layer through every backend and device equals x W + b exactly.
- ONNX Runtime is built from source in our CI: `scripts/ci/onnxruntime_pin.json` pins the mirror
  [chdinh/onnxruntime](https://github.com/chdinh/onnxruntime) (tag v1.31.0 at the upstream commit
  402979ac1b), its submodules and `cmake/deps.txt`, with telemetry off; `onnxruntime_build.py` and
  `buildonnxruntimeartifacts.yml` refuse a different source, and archives are published only after the review recorded
  in the pin. `download_toolchain.sh`/`.bat` verify archives against `scripts/ci/toolchain_checksums.sha256`.

| Ratchet | Before | Now |
|---|---|---|
| traceability floor `mne_ml` | 8 | 18 |
| access header `mne_ml` (headers / lines) | 18 / 530 | 22 / 630 (new public API) |

### Shared application frame (T18.11, D49, D50; N11)

MNE Scan's frame is a toolkit-free module of `mne_viz`, `viz/app`, that every application uses: `ApplicationWindow`,
`WindowArguments` and `run_application_window()` (`--backend qt|sdl`, `--size`, `--frames`, `--stats`), `FrameStatistics`,
`CommandModel` (registry entries into palette, menus and generated controls), `WindowEndpoint` (`ui.inspect`,
`ui.screenshot`, `ui.invoke`, `ui.commands`, `ui.menus`, `ui.tiles`), `CommandHistory` (undo and redo),
`ApplicationSession`, `Application` (every action a registry command; common `app.*`, `view.*`, `edit.undo`/`edit.redo`;
`--headless --control [--grant-agents]`; `--registry-json`) and `ApplicationFrame`. `cmake/MneApplication.cmake`
(`mne_add_application()`) builds an application with one host registration per available backend
(`qt::make_workbench_host()`, `sdl::make_workbench_host()`). MNE Scan runs on it unchanged (tests, documentation
screenshots and frame statistics); `ex_viz_application` shows a minimal application in Qt, SDL and headless.

| Before | Now |
|---|---|
| `ScanWindowArguments`, `parse_scan_window_arguments()`, `run_scan_window()` | `viz::WindowArguments`, `viz::parse_window_arguments()`, `viz::run_application_window()` |
| `ScanFrameStatistics` | `viz::FrameStatistics` |
| `ScanCommandModel` (generic part), `ScanCommand`, `ScanWindowCommand` | `viz::CommandModel`, `viz::RegistryCommand`, `viz::WindowCommand` |
| `ScanUIEndpoint`, `scan_png_of()` | `viz::WindowEndpoint`, `viz::png_of()` |
| `make_scan_qt_host()`, `make_scan_sdl_host()`, `scan_backends.cpp.in` | `qt::make_workbench_host()`, `sdl::make_workbench_host()`, `mne_add_application()` |

| Ratchet | Before | Now |
|---|---|---|
| traceability floor `viz` | 241 | 258 |
| access header `mne_viz` lines | 15000 | 16000 (14585 -> 15808 measured, new public API) |

### One MCP gateway for every tool and application (T15.1, T15.2, T15.3, D50; N11)

- Every command-line tool describes itself: `CommandLineParser` answers `--describe-json` (name, version, options and
  positional arguments as JSON Schema 2020-12 with types, defaults, enums, required, read/write effects), writes `--json`
  results, `--progress json` on stderr and structured errors that name the `ErrorCode`. 85 of 85 tools validate
  (`scripts/validate_tool_descriptions.py` in `test_tool_smoke` and the Qt-free CI job); the information tools
  `mne_check_eeg_locations`, `mne_check_surface`, `mne_compare_fif_files`, `mne_evoked_data_summary`,
  `mne_list_coil_def`, `mne_list_proj`, `mne_make_morph_maps`, `mne_show_fiff` and `mne_show_mna` write `--json`
  results.
- `mne_mcp` is the one gateway: the command-line tools beside it are MCP tools `mne_tool_*` (from `--describe-json`,
  cached by path and modification time, run with a timeout, writing only into granted write roots); the applications
  of `mne_mcp.json` are listed as `mne_app_*` from `--registry-json` before they run, started on demand with
  `--headless --control --grant-agents`, and stopped when idle and at exit if the gateway started them (an instance the
  user started is never stopped); long jobs run as MCP Tasks, else with progress notifications.
  `mne_scan --headless --registry-json` writes the service's registry and exits.
- `process.h`: cancellation and `terminate_process()`. A moved-from `JSONStreamParser` may only be destroyed or
  assigned to (its state moved behind the header, mne_base access header 2230 -> 2158 lines).
- Documentation: [automation architecture](doc/website/docs/development/automation-architecture.mdx) and the `mne_mcp`
  manual page with "Connect your MCP client".

### Fixes for staging CI (10 Dec 2026)

- MNE Scan: a live value read of a node form wrote into a form replaced meanwhile (SIGSEGV in `test_scan_window` under
  load); the answer goes to the node's form of that time.
- GCC 14 and MSVC: `WorkbenchTile` without designated initializers, a registry kept alive in its loop, a shadowed
  parameter in the clustered RAP-MUSIC examples, command registration results checked; MNE Scan's Qt-usage ceiling is
  `qt_free`.

### MNE Analyze 3.0 on the shared frame; MNE Inspect absorbed (TASK 16 A1, D46, D55; N11)

The 2.x MNE Analyze (`anShared`, `mne_events`, its 13 plugins and their tests) and MNE Inspect are retired. The new
`mne_analyze` runs on the shared frame (Qt, SDL, headless, `--registry-json`; Qt-free core, `qt_free` in the Qt-usage
policy) with the look of the MNE Scan hub in the colours of its icon (Analyze Light and Analyze Dark, its "An" icon as
the brand mark): a welcome screen (the MNE sample data in one click, a subject, a measurement or result, a session),
the steps of the MNE cookbook (Data and Results work, Anatomy to Inverse follow in A2-A5), 44 `analyze.*` commands, and
tiles for the brain (estimate, parcellation, sensors and digitizer in the head frame through the transform, dipoles),
the MRI in three planes linked to the brain pick, evoked responses, raw data and MNE Inspect's multimodal scene. It
opens MNA projects (`.mna`, `.mnx`) with every file they hold or name, and inspects every file MNE reads (FIFF of every
kind as a tag tree, FreeSurfer surfaces, annotations, labels and volumes, STC, `.dip` and `.bdip`, electrodes): its
structure, its metadata and coordinate frames, and a view. `mne_mcp` serves it and starts it on demand.

| dSPM, SNR 3, 'Left Auditory' | Peak (MNE Analyze = MNE-Python) |
|---|---|
| `sample_audvis-meg-oct-6-meg-inv.fif` | lh vertex 70819, superior temporal, 99.9 ms, 33.1681, MRI (-42.7, -20.7, 29.9) mm |
| `sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif` | lh vertex 66907, superior temporal, 104.9 ms, 28.9157, MRI (-40.9, -24.5, 31.6) mm |

The evoked tile equals MNE-Python's `Evoked.plot()`: 203 gradiometers with the bad MEG 2443 left out, the baseline
including t = 0 (it left that sample out, 0.24 % off), values at 99.9 ms equal to 4.7e-21 T/m.

- Fixed in `mne_viz`: butterfly plots drew only as many samples as the plot had pixels, so traces ended early.
- New: `Dipole::read_dipoles_bdip()` (xfit's binary dipoles); `ThemeAccent` and `ApplicationDescription::accent`;
  `ApplicationDescription::icon_png` with `mne_embed_resource()` (the brand mark compiled in, averaged to 2x);
  `ApplicationFrame::set_chrome_handler()`/`set_inspect_handler()`; `BrainSceneView::setTransformation()`.
- Retired with them: `test_events` and the `mne_events` link of `mne_dipole_fit`; the MNE Inspect browser build.
  Migration: [MNE Analyze 2.x and MNE Inspect](doc/website/docs/manual/mne-analyze-migration.mdx).

| Ratchet | Before | Now |
|---|---|---|
| Qt usage `mne_inspect` | 1,159 tokens | removed |
| Qt usage `mne_analyze` | 2.x ceilings | `qt_free` |
| coverage floor `src/apps/mne_inspect` | 67 % | removed |
| coverage floor `src/apps/mne_analyze` | 65 % (2.x) | 80 % (measured 89.7 % locally) |

### MNE Browse 3.0 on the shared frame (TASK 21, D46, D48; N11)

The 2.x MNE Browse (its Qt windows, models, views, delegates and utilities, `mne_browse.qrc`, its tests and the Qt for
WebAssembly template) is retired. The new `mne_browse` is MNE-C's `mne_browse_raw` on the shared frame (Qt, SDL,
headless, `--registry-json`; Qt-free core): the Scan hub look in green (Browse Light and Browse Dark), its icon as the
brand mark and a rounded macOS icon, 74 commands (53 `browse.*`) with undo, and the steps of raw data review - bad
channels, filtering, events and annotations, SSP, averaging, noise covariance - on `BrowseSession` and the library.
`mne_mcp` serves it as `mne_app_browse`. Every result equals MNE-Python 1.11 (`scripts/parity/check_browse_parity.py`,
54 comparisons, oracle from the pinned reference environment):

| Step | mne-cpp vs MNE-Python |
|---|---|
| Events of the sample recording | 320, all equal |
| Bad channels written to a text file and into the raw file | read back equal, data unchanged |
| Band-pass 1-40 Hz and notch 60/120/180 Hz (FIR, firwin, Hamming, zero phase, 5947 taps) | max abs difference 1.3e-25 T/m, 7.3e-27 T, 3.7e-19 V (relative 2e-15) |
| Projectors of the file applied | relative 7e-24 |
| `compute_proj_raw` | relative 4e-8 (single-precision file) |
| Evoked responses of the four conditions | nave 55/59/64/56 as MNE, relative 5e-8 in `-ave.fif` |
| With a BAD annotation | nave 52 as MNE |
| Covariance from epochs / from raw | nfree 28313 / 166559, relative 9e-15 / 2e-15 |

- `FIRFilter` designs MNE's notch filter; `ThemeAccent::Green`; outlined secondary form actions in `mne_viz`.
- Migration: [MNE Browse 2.x](doc/website/docs/manual/mne-browse-migration.mdx). Removed tests: `test_mne_browse_app`,
  `test_mne_browse_data`, `test_browse_virtual_channels` and the 2.x filter cases of `test_engine_evoked_stream`.

| Ratchet | Before | Now |
|---|---|---|
| Qt usage `mne_browse` | 4,180 tokens | `qt_free` |
| coverage floor `src/apps/mne_browse` | 64 % | 80 % (measured 90.9 % locally) |

### MNE Scan keeps the results of a finished run (N11)

- Going to the Check or Record step started a finished acquisition again, which reloaded the setup and threw its
  averages and source estimates away (seen in CI, where the window learned of the end before the next step). The steps
  start only a setup that has not run yet, and the window asks the service for its state first.

### MNE Browse, MNE Analyze and MNE Anonymize in the browser, without Qt (D51; N11)

- The browser builds use plain Emscripten with the SDL backend of `mne_viz`: the software renderer draws into the
  canvas, the SDL host runs from the browser's event loop, files come through the browser's file picker and go back as
  downloads; threads with the COI service worker. MNE Browse, MNE Analyze, MNE Anonymize and `ex_viz_sdl` are each a
  PWA page (`mne_add_browser_page()`): MNE Browse reads the sample raw as MNE-Python does and writes it back equal; MNE
  Anonymize's output is byte-identical to the desktop's; MNE Analyze opens a picked sample-data folder and its dSPM
  peaks at lh vertex 70819 on the superior temporal gyrus, as MNE-Python. First frame in about 1 s; `.wasm` 3.6 to
  10.6 MB (1.4 to 3.7 MB compressed).
- One CI job builds them and smoke-tests every page in headless Chromium (`scripts/wasm/smoke_test.py`).
- Qt for WebAssembly is removed: its binaries, the `qtLoad` post-build step and the QRhi WebGL tests.
- Raw files written in WebAssembly keep the subject, HPI, digitizer points and the device to head transform (a 2.x
  WebAssembly workaround in `fiff_stream.cpp` dropped them).

### Preprocessing at parity with MNE-Python (T24.4; N11)

- Maxwell filtering and tSSS (equal to `mne.preprocessing.maxwell_filter` to 1e-8, with MNE-Python's re-orthonormalised
  head transform), `find_bad_channels_maxwell` (MEG 2443 found bad on the sample data, as MNE-Python), fine
  calibration files, head position and movement (`compute_average_dev_head_t`, `annotate_movement`).
- Filtering as MNE-Python: FIR band-pass, band-stop and notch (`firwin`, the same lengths and transition bands), IIR
  Butterworth (band-pass and band-stop with n sections, it gave 2n), resampling (FFT with `npad`, polyphase,
  `resample_raw`), `detrend`, `savgol_filter`, `apply_hilbert`.
- ICA as `mne.preprocessing.ICA` (fastica, infomax: sources, components, explained variance, the EOG and ECG
  components found as MNE-Python finds them, apply); SSP projectors (equal up to sign); EEG `interpolate_bads`
  (MNE-Python's weights to 1e-9); `create_ecg_epochs`, `create_eog_epochs`; raw editing (`Info::pick`,
  `rename_channels`, `set_channel_types`); `annotate_nan`, `annotate_break`, `annotate_muscle_zscore` (with `ch_type`).
- MNE Analyze: `analyze.preprocess.filter`, `.resample`, `.maxwell`, `.ssp`, `.ica`, `.interpolate_bads` as jobs that
  write a file beside the input and can be undone.
- The parity matrix: preprocessing 15.7 % -> 57.9 % (81 of 140), overall 17.3 % -> 24.4 % (223 of 913); the floors are
  raised.

**Breaking:** `find_bad_channels_lof` works on the channel time courses of one channel type with threshold 1.5 and
`fix_stim_artifact` applies MNE-Python's (1 - Hann) taper, both as MNE-Python, and return `Expected`
(`bMegOnly`/`bEegOnly` removed; `baseline`, `first_samp` and `picks` added).

| Ratchet | Before | Now |
|---|---|---|
| access header `mne_math` | 16 headers | 17 (`RandomState`) |

### MNE-CPP in the menu bar; one family of icons (D63; N11)

- MNE Launcher appears as **MNE-CPP**: an app bundle with the brain of the MNE-CPP logo and the logo's blue-teal
  (`ThemeAccent::Logo`, `#00648C`), managed from its menu-bar or tray icon, which shows whenever it runs, exactly once
  (the background process owns it while it runs, otherwise the window): Open MNE-CPP, the installed applications,
  the updates and Update all, Check for updates, *Update MNE-CPP to x.y and restart*, Settings, Quit. On macOS the
  icon is a template image tinted by the menu bar. The launcher has no card of its own in the catalog any more.
- The icons of every application and component come from one generator (`scripts/packaging/make_launcher_icons.py`,
  `--check` in the tests): one font (Source Sans 3), cap height, left edge and baseline for the two letters, one frame,
  each icon's own artwork below; the components in the family (Tl orange, Sd slate, Da indigo, Ml green, Py purple, Li
  the brown library icon of the website). Application icons are drawn as rounded squares everywhere
  (`Canvas::draw_image(..., radius)`, `ChromePainter::application_icon()`). Applications with the SDL backend only are
  app bundles on macOS. The `.eps` sources of the old app icons are removed (they no longer matched).

### MNE Scan in the workflow scenarios (T23.4; N11)

- The replay runner drives MNE Scan: `mne-scan/digitize-and-record` and the new `mne-scan/replay-average-source`
  (the sample data replayed, the left-ear tones averaged, the dSPM of the sample's MEG inverse operator) pass. The
  averages equal MNE-Python 1.11 (55 epochs; peaks MEG 1332 at 84.9 ms, MEG 1441 at 78.3 ms, EEG 011 at 93.2 ms),
  the dSPM peaks at lh vertex 70819 on the superior temporal gyrus at 101.6 ms, as in MNE-Python.
- `mne_scan --headless --control --grant-agents`: a replay or test without an operator may act, on simulated devices
  and file replays only (anything else is refused with `simulation_only`); without it agents only observe (D23).
  `--window` serves the window's `ui.*` commands headless. `observe.result` names the peaks of evoked responses and
  source estimates (vertex, aparc label, position). Setup `scan_sample_inverse.mna`. Scenario steps can wait (`until`).

### MNE Launcher: the window and the background process (T28.3, T28.4, D63; N11)

- `mne_launcher_gui`, Qt-free on the SDL backend, Light and Dark in its own orange (`ThemeAccent::Orange`): the
  components as cards in a grid or a list (Install, Update to x.y with progress, Open; a "..." menu with release notes,
  repair, roll back, remove and scope), Installed and Available, Update all, the channel, search (Ctrl+K), and settings
  with the background process and the switch *Let AI agents use MNE-CPP apps* with the Add buttons for Claude Desktop,
  Claude Code, VS Code, Cursor and LM Studio; the MCP tool `mne_app_launcher`; scenario `mne-launcher/install-and-update`.
- A background process per user, on by default, started at login (LaunchAgent on macOS, XDG autostart on Linux, the
  Run key on Windows) with a tray and menu-bar icon (`viz::TrayIcon`, `SDL_CreateTray`): update checks at most daily
  with back-off, downloads staged (not on metered connections unless allowed), installs only when asked and never while
  a component runs or MNE Scan acquires, the MCP gateway only while agents are allowed; no CPU when idle.
  `mne_launcher background on|off|status`, `mne_launcher open`, `launcher.background.*`. `mne::process_cpu_time()`.

### Command references of every application; the website without unused images (N11)

- Command references of MNE Inspect, MNE Browse, MNE Anonymize, MNE Digitize and MNE Scan (`<app>-commands.mdx`),
  generated by `scripts/doc/command_reference.py` from their registries (MNE Scan: `mne_scan --headless
  --registry-json <file>`) and checked against the built applications by the Workflow Scenarios job.
- 18 unused images of the 2.x applications removed from `doc/website/static/img`; `check_static_images.py` (a step of
  `doc/check-docs.sh`) fails on an image nothing references.
- mne-cpp-test-data without the two stray outputs of `MEG/sample` that no test reads (one of them read 3276.8 times
  too small).

### MNE Launcher: the core and `mne_launcher` (T28.1, T28.2, D63; N11)

- `mne_engine/launcher`: install, update, remove, repair and roll back MNE-CPP components from a manifest per channel
  (stable, beta, nightly; schema `mne-cpp.launcher-manifest/1`), signed with Ed25519 and checked before it is read, each
  archive by its SHA-256; versioned folders per user (or for everyone) switched in one rename, the previous version
  kept for rollback; never while a program of the component runs or MNE Scan acquires (`--wait` waits); native
  installs adopted; `launcher.*` commands.
- `mne_launcher` (headless): `install`, `update [--all]`, `remove`, `repair`, `rollback`, `status`, `list`, `channel`,
  `agents on|off|status`, `add-to <client>`, JSON output and exit codes; `mne_mcp` serves agents only while the
  agents switch is on. `scripts/release/make_manifest.py` builds and signs a channel from a staged install.
- New in `mne_base`: SHA-512 and Ed25519 (RFC 8032), `extract_tar_gz()` (refuses paths that leave the folder),
  `running_processes()`.

| Ratchet | Before | Now |
|---|---|---|
| access header `mne_base` | 27 headers, 2180 lines | 31, 2220 (`sha512.h`, `ed25519.h`, `tar_archive.h`, `running_process.h`) |

### MNE Analyze 2.x retired (A7, T16.2, T18.10; N11)

- No code of the 2.x MNE Analyze, MNE Inspect, MNE Align or the `mne_dipole_fit` window is left. The command
  reference of MNE Analyze is generated from its registry ([analyze-commands](doc/website/docs/manual/analyze-commands.mdx),
  checked against the built application), and the migration page lists every 2.x feature and where it is in 3.0.
- `viz_qt` holds only its host, renderer and services.

**Breaking (removed):** `PanelWidget`, `SettingsPanel`, `ItemListView`, `ItemTreeView`, `SceneViewport`,
`AbstractView`, `MultiView`, `MultiViewWindow`, `ProgressView`, `ChannelInfoModel`, `EvokedSetModel`, `BIDSViewModel`,
`SelectionItem`, `QtSettingsStore`, `SVGWriter`, `qt::theme_style_sheet()`, `qt::apply_theme()` (viz_qt) and
`DipoleFitPanel`, `Control3DPanel`, `BIDSPanel`, `BIDSTree`, `ButterflyPanel`, `AveragingPanel`,
`AverageSelectionPanel`, `TriggerDetectionPanel`, `FilterDesignPanel`, `FilterSettingsPanel`, `ScalingPanel`,
`ModalitySelectionPanel`, `RawViewPanel`, `ApplyToPanel` (viz); the 2.x style sheet, fonts and filter presets. Use
`FormView`, `PanelView`, `FigureView`, `FileSettingsStore`, `FigureWriter` and `write_svg()`, and the panels generated
from the registry.

| Ratchet | Before | Now |
|---|---|---|
| Qt usage `viz/backends/qt` | 1393 tokens, 30 public includes | 538, 11 |
| tests on Qt Test | 10 | 6 |
| access header `viz_qt` | 72 headers, 4300 lines | 28, 1600 |
| traceability floors | `viz_qt` 19, `viz` 258 | 5, 251 (14 tested classes deleted in each) |

### The truncated sample recording of the test data is correct again (N11)

- `mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif` is again byte-identical to the one of MNE-testing-data
  (channel range 1.0): a 2026 patch had set the range of its 376 channels to that of `sample_audvis_raw.fif`, so it was
  read 3276.8 times too small (gradiometers 1e-14 T/m peak to peak). Every reference computed from it is recomputed
  with MNE-Python 1.11; rejection limits in tests and `ex_bem_source_spaces` are realistic again (EEG 46.5 uV, grad
  5300e-13 T/m), and `compute_proj_ecg`'s default rejection now drops 3 of 19 ECG epochs as in MNE-Python.

### The library of MNE Inspect (T27.2, D62; N11)

- MNE Inspect opens a folder or a BIDS dataset as a library: its recordings with the metadata mne-bids reads (entities,
  channels by type, bad channels, sampling rate, line frequency, duration, digitization, events; equal to mne-bids
  0.17 on a dataset of three subjects), search and filters, a grid of previews or a list, two recordings compared side
  by side, and flags, stars and notes kept in `.mne_inspect.json` beside the dataset (never in its files). Previews
  (a raw excerpt, the evoked butterfly, the estimate on the cortex) are drawn in the background and cached per user;
  `inspect.library.*` commands; scenario `mne-inspect/library`.
- `mne_raw_to_bids` writes a raw recording into a BIDS dataset with its sidecars, as `mne_bids.write_raw_bids`;
  `BIDSDataset`, `BIDSRecording`, `BIDSPath::from_file`; the BIDS writer types MEG channels by their coil and lists
  participants and scans. `mne::user_cache_dir()`.
- MNE Analyze and MNE Inspect open EDF, BDF and BrainVision recordings as raw data; their raw view shows each channel
  without its offset, as `raw.plot(remove_dc=True)`. A command whose one parameter without a default is a folder asks
  the folder dialog for it. Workflow scenarios prepare their data with MNE-CPP's tools (`data.prepare`).

| Ratchet | Before | Now |
|---|---|---|
| access header `mne_io` (lines) | 3600 | 3700 (`BIDSDataset`, `BIDSRecording`) |

### MNE Scan digitizes the head before it records (T25.3, D59; N11)

- MNE Scan has a *Digitize* step between Devices and Check on the core and views of MNE Digitize (the same
  `digitize.*` commands, hosted by the acquisition service). A recording made after it holds the digitized points and
  the head position fitted with the digitized HPI coils, with its `-dig.fif` saved beside it: MNE-Python 1.11 reads
  the recording's `info["dig"]` equal to `read_dig_fif` of the saved file within 1e-6 m and `dev_head_t` equal to the
  fit within 1e-6 (0.8 mm and 0.5 degrees from the file's own head position). A recording without a digitization is
  allowed and says so (D36).
- MNE Digitize: `digitize.load` uses a saved digitization (`-dig.fif`, a raw `.fif`, BIDS electrodes and coordinate
  system) instead of digitizing; `digitize.session` mirrors the session of another process; the MEG helmet is shown
  where an HPI fit places it, as `mne.surface.get_meg_helmet_surf` (within 1e-6 m).
- `RecordingOutput::start(file, RecordingHeadInfo)`; `FIFFRecorderOptions::dig` and `devHeadT`.

**Breaking:** `mne::TRAPMUSIC` is removed; use `fit_music_dipoles(fwd, evoked, noise_cov, n, MusicScan::Trap)`, which
follows `mne.beamformer.trap_music` (whitening, amplitudes, goodness of fit). `RAPMUSIC` and `PowellRAPMUSIC` stay as
the dipole-pair scan on clustered forward solutions that MNE-Python lacks, no longer listed as `mne.beamformer.rap_music`.

### The parity matrix (T24.1, D58; N11)

- Every public API of MNE-Python 1.11, mne-bids 0.17 and mne-connectivity 0.9 (1155) is mapped to its MNE-CPP
  commands, library API and oracle tests, or marked out of scope with a reason (`doc/parity/`,
  `scripts/parity/parity_matrix.py`, [Parity Matrix](doc/website/docs/development/parity-matrix.mdx)). The status is
  computed: parity needs a command or API and an oracle test that compares with MNE-Python and names the API. Today
  158 at parity, 308 partial, 447 missing, 242 out of scope: 17.3 % of the 913 APIs in scope.
- The Quality job fails on drift (an API classified nowhere, a mapping to a command, API or test that is gone, an
  inventory that differs from the pinned MNE-Python) and when the share at parity falls below its floor, overall or
  per area (`scripts/quality/parity_matrix_policy.json`, a ratchet that only rises).
- The gap analysis no longer claims `concatenate_raws`, `read_epochs` and `grade_to_tris` (55.7 % -> 55.3 %).

### Noise covariance estimators as mne.compute_covariance (A6b; N11)

- `estimate_covariance()` in `mne_stats`: every method of `mne.compute_covariance` (empirical, diagonal_fixed,
  shrinkage, shrunk, ledoit_wolf, oas, pca, factor_analysis, auto), with MNE-Python's rank handling, scaling per channel
  type and the choice between several methods by cross-validated log-likelihood; `Covariance::method` and `loglik` as
  `cov["method"]` and `cov["loglik"]`. On data of full rank every method equals MNE-Python to 3e-12; the empirical
  covariance always. With projectors, MNE-Python fits shrunk, ledoit_wolf, oas and diagonal_fixed in a basis of the
  projected subspace that its LAPACK chooses, and moves by 0.8 % between its own drivers; MNE-CPP is within 2.4 %.
- MNE Analyze: `analyze.covariance.compute` takes `method` (default `["empirical"]`, as MNE-Python), `rank` and
  `channels`, and shows the method kept and every method's score; `analyze.evoked.average` averages epochs into the
  evoked response as `epochs.average()` (to 3e-8). The cookbook walk-through follows the tutorial
  (`["shrunk", "empirical"]`, shrunk kept as by MNE-Python; dSPM at lh vertex 70819, superior temporal, as MNE-Python).

### Long commands compute in the background; RAP-MUSIC and TRAP-MUSIC (N11)

- Commands that compute long run in the background when started from the window (a form's Apply, menus, the
  palette, `ui.invoke`): planned and committed on the application's thread, computed as a job while the window keeps
  drawing, the button busy ("Running..."), one run of a command at a time (a second is refused with `busy`),
  cancellable (`app.cancel`: the result is not committed). `Application::start(id, params, done)`; `ui.invoke` waits
  for the jobs it started (`wait_s`, default 600 s). MNE Analyze no longer freezes while it computes an estimate.
- RAP-MUSIC and TRAP-MUSIC as `mne.beamformer.rap_music` and `trap_music` (`fit_music_dipoles()`; MNE Analyze
  `analyze.dipoles.music`): positions within 3e-6 mm, amplitudes within 7e-8 nAm, subspace correlations identical;
  the two dipoles of the sample's left auditory response land in the left (bankssts) and right (superior temporal)
  auditory cortex on MNE-Python's vertices.

### The MNE cookbook in MNE Analyze, end to end against MNE-Python (A6; N11)

- The workflow scenario `cookbook-walkthrough` runs the whole cookbook from the subject's anatomy: oct6 source space,
  1- and 3-layer BEM, head surface, coregistration as the automated-coregistration tutorial (ICP, omitted points),
  forward, covariance, inverse operator, MNE, dSPM, sLORETA and eLORETA, label time courses, morphing to fsaverage and
  a movie. Every step equals MNE-Python 1.11 (source vertices identical, BEM 3e-8, coregistration 3e-8 mm, gain 7e-7,
  inverse 6e-7, peak values below 3e-6 relative) with the peaks on the same vertices: dSPM on the left transverse
  temporal gyrus at 100 ms, sLORETA and eLORETA on the left superior temporal gyrus. Oracle generator
  `make_walkthrough_oracle.py` in the pinned environment.
- The Anatomy, Forward and Covariance results carry values to compare them by (source-vertex hash, BEM solution norm,
  gain norms, noise variance per channel type).
- A refused command says what its parameters may be (`json_schema_hint()`), in every application.
- MNE Analyze shows the first estimate on the inflated cortex after its own Anatomy step, marks Anatomy and Alignment
  done in the stepper, and refuses digitized points from a missing file as `not_found`.
- Manual: [the cookbook in MNE Analyze](doc/website/docs/manual/analyze-cookbook.mdx).
- Morphing to fsaverage (`SourceMorph::computeSurface`) takes 12 s instead of 64 s on the sample data, with the same matrix.

### Views undock into windows on any screen (T18.12, D61; N11)

- Every tile header has an *Undock* button next to *Hide* and *Maximise*, and its "..." menu *Undock into a window*.
  The window shows the same view, live, under the tile's title bar in the workspace's theme; its *Dock* button, the
  layout popover or closing the window dock it back where it was. Undocking and docking are undoable.
- The layout of a step remembers the undocked tiles with the screen, position and size of their windows
  (`layout.json`, `"windows"`) and opens them there again, at start only on a screen that is still connected.
  In the browser (WebAssembly) a tile is maximised instead.
- Commands `ui.tiles.undock` and `ui.tiles.dock` (errors `unknown_tile`, `already_undocked`, `hidden`,
  `no_window_support`, `not_undocked`); `ui.tiles.list` and `ui.inspect` report `undocked`, `window` and
  `can_undock`; hide, show, focus and maximise of an undocked tile fail with `undocked`; `ui.screenshot` draws an
  undocked tile as its window.
- `WorkbenchHost::screens()`, `window_placement()`, `place_window()`, `tile_window_placement()`, `dock_tile()` and
  `WindowPlacement` in the Qt and SDL hosts.
- Long dropdown lists (the colour maps) open above their control or scroll instead of running off the window
  (`RenderSurfaceClient::set_visible_rect()`).
- Manual: [the application window](doc/website/docs/manual/app-window.mdx), shots `undocked-brain` and
  `layout-popover-undocked`.

### MNE Analyze has every capability of MNE Inspect, inspected beautifully (T16.3; N11)

- Views: every FreeSurfer surface (pial, white, inflated, sphere, orig, smoothwm) and shading; each BEM layer on its
  own and in a fixed colour; sensors by type and digitizer points by kind; the MEG field on the helmet and the MEG and
  EEG field on the scalp with contour lines of both signs, equal to `mne.make_field_map(mode="accurate")` within
  0.1 % of the largest value; playback of the estimate (0.25 to 4 times, real time, loop) with a scrubbable timeline
  and switching between opened estimates; up to four views, each looking along the subject's Talairach axes; the
  functional connectivity network of the label time courses (`mne_connectivity`, checked against the Pearson
  correlation). New commands: `analyze.view.playback`, `shading`, `bem_layer`, `bem_color`, `sensors`, `digitizer`,
  `field`, `views`, `viewport`, `network`, `analyze.results.show_estimate`, `analyze.connectivity.compute`.
- Colour maps: one list in `mne_viz` (`colormap_names()`) for every selector and command, with a gradient swatch per
  map; MNE-Python's figure maps added (`RdBu_r`, `coolwarm`, `magma`, `inferno`, `plasma`, `cividis`, `Reds`,
  `Blues`) and every map equal to matplotlib's table at its 256 points, blended linearly between them.
  **Breaking:** the maps are named as MNE-Python users know them (`hot`, `mne`, `viridis`, `viridis_r`, `jet`, `bone`,
  `cool`, `red_blue`, `hot_negative_1`, `hot_negative_2`); `hot`, `mne` and `jet` now give matplotlib's colours (the
  old `jet` differed by up to 33 levels) and values above the range white instead of wrapped colours.
- Design pass of every inspection view: empty states with a hint, a wider file inspector and tag tree, opened files as
  a full-width list, no peak position without a subject.
- Workflow scenario `mne-analyze/inspect-files` (43 steps, a file of every kind); tests `test_viz_colormap_python`,
  `test_analyze_view`.

### Tests without Qt Test (TASK 26, D60; N11)

Every test of Qt-free code runs on `mne_test.h`: tests on Qt Test 285 -> 10 (the doc shots, the resumed layout and
the eight `test_viz_qt_*` tests test Qt code), Qt tokens in tests 40,304 -> 3,059. `mne::run_process` writes a
program's standard input (`ProcessOptions::input`), removes environment variables and reports the process id;
`common/child_process.h`, `common/call_recorder.h` and `common/test_files.h` help the tests; `port_qtest.py`
converts what is left; `audit_tests.py` finds tests that start programs without `QProcess`.

### MNE Analyze: the Dipoles step; the mne_dipole_fit GUI retired (TASK 16, A5; N11)

- The Dipoles step (`analyze.dipoles.fit`, `list`, `inspect`, `select`, `save`, `load`; the fit a background job with
  progress and cancel; select and load undoable) with the brain, MRI and dipole time-course tiles. Against
  `mne.fit_dipole` (MNE-Python 1.11, the tutorial's N100 window, MEG): positions within 0.11 mm, orientations within
  0.08 degrees, amplitudes within 0.5 %, goodness of fit within 0.05 %. The best dipole of the left-ear tones lies in the
  **right** superior temporal gyrus (73.3 ms, GOF 52.8 %, MRI (50.2, -21.4, 29.2) mm), that of the right-ear tones in
  the left bank of the superior temporal sulcus, contralateral as in MNE-Python and MNE-C's `sample_audvis_set1.dip`
  (33 of 34 dipoles within 0.02 mm with MNE-C's settings).
- `DipoleFit` refines positions to an accuracy (`mne_dipole_fit --tol`, default 0.05 mm), reports progress, can be
  cancelled and computes xfit's confidence volume, which `.bdip` files now carry.
- The `mne_dipole_fit` GUI is retired; the command-line tool lives in `src/tools/inverse/mne_dipole_fit`, Qt-free,
  with `--describe-json`. Migration: "From the mne_dipole_fit GUI". Removed with the unit: its Qt ceiling and modules,
  its codecov component and 60 % coverage floor, its deploy, installer and `mne_mcp` entries.
- The workbench stepper keeps every step when crowded (the farthest show only their number).
- Workflow scenario `mne-analyze/dipole-fitting`; test `test_analyze_dipoles` (on `mne_test.h`).

### Long commands off the application's thread; eLORETA faster (N11)

- `Application::add_compute_command()` with a `ComputePlan`: a command plans on the application's thread from
  read-only snapshots, computes on the caller's thread and commits on the application's thread, so the window keeps
  updating and a control-channel call is limited only by its own timeout. `on_application_thread()` waits
  `wait_limit()` for a task to start; a task that did not start never runs later. MNE Analyze computes source
  estimates this way (the eLORETA calls of `test_analyze_headless` timed out in the coverage build).
- eLORETA: G R G^T as a symmetric product on all cores (`Linalg::parallel_gram()`), N G once per iteration, and the
  converged weights kept per operator and SNR (`ELoretaWeights`) for further evoked responses: 4-5 s -> 1.3 s, a
  further condition 0.5 s, the same values to 12 digits.
- MSVC: no implicit `std::filesystem::path` to `std::string` in the ported tests.

| Ratchet | Before | Now |
|---|---|---|
| tests on Qt Test | 235 | 234 (`test_inv_loreta`) |

- The tests of `mne_dsp`, `mne_fwd`, `mne_inv`, `mne_stats`, `mne_connectivity`, `mne_ml`, `mne_engine` and
  `mne_network` and `python_guard.h` run without Qt (133 more programs, every check kept); the framework gained
  `fuzzy_compare`, `fuzzy_is_null`, `home_path()`, `set_environment()` and `unset_environment()` (T26.3). Tests on Qt
  Test 234 -> 101, Qt tokens in tests 33,734 -> 21,742.
- `test_base_process` ends its crashing child with `SIGKILL`, so no crash report and no crash dialog opens.
- The tests of `mne_core`, `mne_acq`, BIDS and MNA, the `mne_acq` tools and `mne_rt_server`'s commands run without Qt
  too (43 more programs, every check kept); `common/child_process.h` (`ChildProcess`, `find_executable()`,
  `sibling_executable()`) talks to a program while it runs. Tests on Qt Test 101 -> 58, Qt tokens in tests 21,742 ->
  13,830. `port_qtest.py` never links the libraries of optional dependencies always.
- The brain view maps a source estimate on an immutable copy of the surfaces as loaded (`SurfaceGeometry`,
  `BrainSurface::loadedGeometry()`), not on the live surfaces the drawing thread moves: 29 data races under
  ThreadSanitizer -> 0, and the mapping no longer depends on display transforms (on the inflated surface the 52 mm
  display shift changed two weights at the cutoff by up to 1.1e-4); the white surface is bitwise unchanged.

### MNE Digitize: live head digitization (TASK 25, T25.1, T25.2, D59, D62)

MNE Digitize is the application for digitizing a head before a measurement that the retirement of MNE Align left
missing. One Qt-free core, which MNE Scan's Digitize step (T25.3) will share:

- `mne_acq_fiff` gains `HeadDigitization`: the points of a head taken with a stylus relative to a head reference
  sensor, in the order fiducials (LPA, nasion, RPA), HPI coils, EEG electrodes of a montage and head shape points; head
  coordinates from the fiducials as `mne.transforms.get_ras_to_neuromag_trans` (`ras_to_neuromag_transform()`); repeat,
  remove and skip of a point; checks as structured warnings (`fiducial_asymmetry`, `far_from_head_shape`,
  `far_from_montage`, `reference_moved`); saved as `mne.io.write_dig` writes a `-dig.fif` and as MNE-BIDS writes the
  electrodes and coordinate systems (EEG in CapTrak, MEG in ElektaNeuromag with the head shape in a CTF `.pos` file).
  `SimulatedDigitizer` places a head of known points in front of the transmitter with a seeded rigid transform
  (SplitMix64 and Shoemake, the same on every platform), moves it and lets the reference sensor slip.
- `src/apps/mne_digitize`: the session over `PolhemusDigitizer` (`polhemus://`, stylus on station 1, head reference
  sensor on station 2, its button takes points) or the simulated digitizer, 19 `digitize.*` registry commands with undo
  (the points of one command are one change) and structured errors with hints, and the window on the shared frame in
  Qt, SDL and headless: steps Connect, Fiducials, HPI coils, EEG, Head shape, Save; the head in 3-D (fsaverage fitted
  to the points, or the subject's scalp with its `-trans.fif`) with the points, the next point where it should be and
  the live stylus; the next point with the progress and the checks; the list of points with their distances. Its own
  colour scheme: `ThemeAccent::Teal` (`#007A74`, Light and Dark), a hue no other application uses (D59, revised by
  D62: MNE Inspect keeps its gold); the Dg icon. `mne_mcp` serves it as `mne_app_digitize`; installers (IFW, Linux
  packages, macOS bundle) list it.
- Parity (oracle `make_digitize_oracle.py`, pinned MNE-Python 1.11.0 with MNE-BIDS 0.17.0): the MNE sample subject
  digitized by the simulated stylus while the head moves comes back within 7.3e-9 m of `mne.channels.read_dig_fif`,
  in the order and idents of `make_dig_montage`; MNE-Python reads the `-dig.fif` and the `.pos` back; the BIDS values
  are within 8.3e-9 m of `mne_bids.write_raw_bids`; every check fires on a constructed head and none on the sample.
- **Fix**: `make_standard_montage("standard_1020")` returned 21 electrodes and every standard montage the Nz, LPA and
  RPA of its table; MNE-Python's has 94 electrodes (its own `standard_1020.elc`, now embedded) and takes the fiducials
  of fsaverage, so the montages in their head frame lay up to 12 mm off. Now within 7.4e-9 m.
- Tests `test_acq_fiff_head_digitization`, `test_digitize_core`, `test_digitize_window` and the executable's registry,
  headless, Qt and SDL runs; the workflow scenario `mne-digitize/digitize-head`; doc shots `mne_digitize_window`; the
  manual page [MNE Digitize](doc/website/docs/manual/digitize.mdx).

| Ratchet | Before | Now |
|---|---|---|
| Qt usage `src/apps/mne_digitize`, `test_acq_fiff_head_digitization`, `test_digitize_core`, `test_digitize_window` | - | `qt_free` |
| coverage floor `src/apps/mne_digitize/` | - | the G2 application floor (60 %) until measured |

### The workflow agent on the GitHub Copilot CLI (TASK 23, T23.3, D56; N11)

GitHub Models is retired (30 Jul 2026), so the agent runner of the workflow scenarios moves to GitHub Copilot.

- `scripts/workflows/run_agent.py --backend copilot` (the default) drives the GitHub Copilot CLI (`@github/copilot`,
  pinned to 1.0.127) in its programmatic mode: one `copilot -p` per step, all steps of a run in one session, given only
  the task, the files, what it did so far and the goal of the step. Its only MCP server is the built `mne_mcp`
  (`--additional-mcp-config`, `--disable-builtin-mcps`, other configured servers disabled, `--allow-tool=mne`, the
  CLI's shell, write, read, url and memory tools denied); `--model` picks the model (`claude-sonnet-5` by default).
  Each step has a time (`--step-timeout` plus its `budget_s`), turn (`--max-turns`) and call (`--max-calls`) budget;
  the transcript, the CLI's JSON events and its usage stay with the report. The token comes from `COPILOT_TOKEN`,
  `COPILOT_GITHUB_TOKEN`, `GH_TOKEN` or `gh auth token` and reaches only the CLI; without one the CLI uses its own
  login. `--backend replay-check` runs the same plumbing without a model. The GitHub Models client, `--model
  reference`, `--endpoint`, `--catalog`, `--max-input-tokens`, `--max-wait` and `--max-requests` are gone.
- `--mode window` starts the application with its window, lets agents act as its operator would and adds a screenshot of
  the window after every step; `--mode headless` (the default) starts it headless as the replay does.
- The metrics (success rate, calls against the shortest path, rejected commands and recovery, searches, time per step)
  come from `mne_mcp --log`, a new option of the gateway that appends one JSON line per tool call (tool, arguments,
  seconds, result or structured error, the instance and command that answered); turns and tokens from the CLI's
  events. `report.json` (schema `mne-cpp.workflow-agent/2`) adds the backend, the mode, the CLI version and the
  transcripts; `compare_agent_report.py` reads it unchanged.
- The `WorkflowAgent` job installs the pinned Copilot CLI and runs the agent nightly on `staging` (1 run) and in the
  Release Candidate (2 runs) when the repository secret `COPILOT_TOKEN` (a fine-grained personal access token with the
  Copilot Requests permission) is set; otherwise it skips with a notice before building. The developer page *Writing
  Tests* describes the local runs (headless and with the window) as the fallback.

### Agents on the workflow scenarios (TASK 23, T23.3; N11)

- `scripts/workflows/run_agent.py` lets an LLM agent reach the goals of every workflow scenario over `mne_mcp` from
  the goals and the files alone (`mne_command` search and describe, the application's tool, `step_done`), never the
  reference commands; the replay expectations decide, judged on what the agent did (a reading reference command is
  asked again, otherwise the agent's own result; *not judged* where neither exists, never counted as passed). It
  reports per step the verdict, tool calls against the shortest path, rejected commands and whether the next call
  recovered, registry searches, time and tokens, with the screenshots, and writes every stuck point as a ready-to-file
  issue (`--file-issues`: label `agent-workflow`, deduplicated by title). The model is `openai/gpt-4.1` of GitHub
  Models (`--model`, `--endpoint`), with `GITHUB_TOKEN` or `gh auth token` (a fine-grained token needs `models:read`);
  `--model reference` runs the reference commands through the same tools.
- `scripts/workflows/compare_agent_report.py` compares a report with the baseline of the previous release
  (`doc/release/v<version>/agent-baseline.json`) and writes the baseline of a release.
- The `WorkflowAgent` job (`_reusable-workflow-agent.yml`, `permissions: models: read`) runs it nightly on `staging`
  (1 run per scenario), in the Release Candidate workflow and on dispatch (2 runs), uploads the `workflow-agent`
  artifact with the job summary and files the stuck points.

### Workflow replay in Staging, and what it found in MNE Analyze (TASK 23, T23.2; N11)

- `scripts/workflows/run_scenarios.py` replays the workflow scenarios headless through `mne_mcp` and checks every
  expectation (values against the MNE-Python oracles, placement and `[placement/...]` warnings, UI state, screenshots
  with their expected anatomy, undo and redo, structured errors, time budgets); the `WorkflowScenarios` job of Staging
  runs it and uploads `report.md` with the screenshots for the figure review.
- MNE Analyze, found by the first replay of the cookbook:
  - `analyze.results.apply_inverse` is undoable (estimate, labels, view, morph and subject swapped back, nothing large
    copied); `AnalyzeSession::apply_inverse` returns the state it replaced (**breaking** for callers of the core).
  - Each failure of `apply_inverse` and `analyze.labels.time_courses` has its own hint (the valid conditions, the
    label list, the files to open); a refused command changes nothing.
  - `analyze.coreg.trans` takes a `-trans.fif` without digitized points.
  - A screenshot or movie frame right after an estimate is computed shows it
    (`ApplicationFrame::set_settle_handler()`, `SourceEstimateSession::finishLoading()`).
  - The view directions face the subject's Talairach-aligned axes as `mne.viz.Brain`'s (`read_mri_to_mni()`,
    `estimate_talairach_rigid()`; to 1.1e-7 of MNE-Python's rotation): the sample head is pitched 23.5 degrees in its
    MRI, so the lateral view was rolled.

### Qt-free test framework (TASK 26, T26.1, D60; N11)

`src/tests/common/mne_test.h`: suites with Qt Test's hooks, data-driven functions, `MNE_VERIFY`, `MNE_COMPARE` (Qt
Test's floating-point comparison), `MNE_SKIP`, `MNE_FAIL`, `MNE_FETCH`, `MNE_CHECK`, `MNE_TRY_VERIFY` and Qt Test's
output lines, without Qt; `test_mne_test` checks it with a passing and a failing suite.

- `scripts/quality/port_qtest.py` converts a Qt Test program mechanically and lists the Qt types left; the `tests`
  scope of `audit_qt_usage.py` keeps the tests from using more Qt (T26.2). `MNE_TRY_COMPARE` and
  `MNE_VERIFY_THROWS_EXCEPTION`; `MNE_COMPARE` compares integers of different signedness by value.
- The tests of `mne_base`, `mne_math`, `mne_io`, `mne_fs`, `mne_channels` and `mne_mri` run without Qt, also in the
  Qt-free SDK (51 tests, every check kept; where Qt was the reference, its results are fixed values now) (T26.3).
- The inventory gate counts `MNE_VERIFY(true)` as a placeholder and finds scratch files at fixed names under the
  temporary directory (two fixed, in `test_network` and `test_viz_form_view`).

| Ratchet | Before | Now |
|---|---|---|
| tests on Qt Test | 285 | 235 |
| Qt tokens in tests | 40,304 | 33,912 |

### Window management of the shared frame; themes called Light and Dark (D57; N11)

- Every step of an application on the shared frame opens only the tiles it needs (`StepLayout`, `WindowLayout`); a
  person's changes are kept per application and step (`layout.json` in the application's settings folder) and can be
  undone. MNE Analyze: Labels shows the brain with the estimate and the label time courses, the coregistration scene
  only Alignment; each step panel shows its own last job; the inspector is titled by what it shows.
- A layout button next to the search opens a popover with an eye per tile and side panel, the inspector mode
  (*Automatic*, *Always*, *Hidden*) and *Reset layout*; a dot tells that views are hidden. Every tile header has a
  *Hide* button next to maximise. Clicking the active rail icon collapses the side panel.
- Commands: `ui.tiles.show`, `ui.tiles.hide`, `ui.inspector.mode`, `ui.sidebar.toggle`; `ui.inspect` reports the
  layout. **Renamed without aliases (D28):** `ui.tiles` -> `ui.tiles.list`, `view.reset_layout` -> `ui.layout.reset`.
- The themes are called *Light* and *Dark* in every application (before: Clinic Light, Recording Dark, Analyze, Browse
  and Anonymize Light and Dark); the accent colours per application are unchanged.
- `TileLayout::DetachedTile` is renamed `ParkedTile`; new icons EyeOff, Panels, PanelLeft, PanelRight; new manual page
  "The application window".
- The command search stays in the top bar when the stepper is long (it gives way only when the current step would lose
  its place, as the layout button).

### Workflow scenarios (TASK 23, T23.1, D56; N11)

Documented workflows of the applications become tests: `src/tests/workflows/<application>/<name>.scenario.json`
with a JSON Schema (`scenario.schema.json`): the application, the data, the MNE-Python oracles and ordered steps,
each with a goal in user words, the reference command and expectations (values against the oracle, placement and
frame, UI state, screenshots with the expected anatomy, undo and redo, structured errors with hints, time budgets).
`scripts/quality/validate_workflow_scenarios.py` checks them in the Quality jobs (and with `--registry` against the
registries of the built applications). The first scenario is the MNE Analyze cookbook on the auditory responses of
the sample data (forward to movie, 11 steps). Documented in "Writing a Unit Test".

### MNE Analyze: Forward, Covariance, Inverse, Labels, Morph and Movie (TASK 16, A4; N11)

The cookbook of MNE Analyze continues after Alignment with six steps, each as undoable `analyze.*` commands with
background jobs: the forward solution (from the transform in memory, `ForwardSolverSettings::mri_head_t`), the noise
covariance, the inverse operator and estimates (MNE, dSPM, sLORETA, eLORETA), label time courses of the aparc labels
(`mean`, `mean_flip`, `pca_flip`, `max`), the morph to fsaverage (`SourceMorph::computeSurface`, as
`mne.compute_source_morph`) and movies (PNG frames and an animated PNG, `RasterImage::encode_apng`). Against MNE-Python
1.11 on the sample data: forward gain within 6e-6 of the largest entry with the same 3732/3766 sources; covariances
within 5e-9; the operator's singular values within 4e-7; every method with the same peak sample, vertex and label;
label time courses within 3e-8; the morph matrix with the same 668249 non-zeros. The auditory N100 (Left Auditory,
dSPM, shipped MEG operator) peaks at lh vertex 70819 in the superior temporal gyrus at 99.9 ms, and on fsaverage at
lh vertex 7718, superior temporal, as in MNE-Python.

**Breaking changes and fixes**
- eLORETA estimates are no longer noise-normalised (they came out like dSPM), as `mne.minimum_norm.apply_inverse`.
- `LabelTimeCourse::extract`: sign flips from the source normals (`mne.label_sign_flip`), `pca_flip` scaled by the
  singular values, `max` unsigned, as `mne.extract_label_time_course`.
- `FreeSurferAnnotation::toLabels` indexed the colour list from the label list's position and wrote past its end when
  appending to a list that already held labels (heap overflow, crashed MNE Analyze).
- The raw processing of MNE Browse moved into `mne_dsp` (`raw_processing.h`); generated forms edit lists of names.
- New tests: `test_fwd_sample_forward`, `test_inv_sample_results`; new cases in `test_analyze_core`,
  `test_fs_annotation_labels`; nine doc shots of the new steps.

| Ratchet | Before | Now |
|---|---|---|
| access header `mne_dsp` (`raw_processing.h`, new public API, core types forward-declared) | 65 headers, 2700 lines | 66 headers, 2800 lines (measured 2771) |

### Online installer, Linux packages, in-app update check and MCP client entries (TASK 17; N11)

- `mne_engine` checks for updates (`UpdateChecker`, `UpdatePolicy`, `UpdateInstallation`): the commands
  `app.update.status`, `app.update.check` and `app.update.settings` in the command registry; every application on the
  shared frame offers *Help > Check for Updates* and checks at startup at most once a day, never headless, never under
  `CI` or `MNE_CPP_UPDATE_CHECK=0`, and never while a device is open or a recording runs (`locked_out` with a hint).
  Nothing is installed by the check: the notice names the maintenance tool command with the channel's repository.
- Settings shared by the applications under `user_settings_dir()` and an administrator's `policy.json` that overrides
  them (disable the check, channel, version pin, mirror, interval).
- `mne_mcp --add-to`, `--remove-from`, `--clients` and `--agents allow|refuse` (each with `--dry-run`) write and remove
  the `mne_mcp` entry in the configuration of MCP clients; other entries are kept, the original is backed up once and
  an unchanged file is not rewritten (`McpClientEdit`, `AgentConsent`).
- The installer follows a channel and names its online repository; CI publishes an IFW repository per channel next to
  the offline installers (offline installers are built with `--offline-only`).
- Linux: AppImage with `.zsync`, `.deb` and `.rpm` from the dynamic archive, smoke-tested and published by the release
  workflow and covered by `SHA256SUMS`.
- `mne_add_test` sets `MNE_CPP_UPDATE_CHECK=0`. New tests: `test_engine_update_check` (injected fetcher, no network),
  `test_engine_mcp_clients`; new cases in `test_mne_mcp` and `test_viz_application`.

### Fixes for staging CI (11 Dec 2026)

- `ex_viz_figures` timed out under heavy load: to find the default font it opened every installed font file (666 on
  macOS), and each open waited for the on-access virus scan. `SystemFonts` keeps an index file
  (`SystemFonts::default_index_file()`, in `user_settings_dir()`) and reads a font file only when its size or
  modification time changed; the faces equal a full scan (944), the example opens 1 font file instead of 666
  (`test_viz_fonts`). The thread pool was not the cause (34 million nested rounds and ThreadSanitizer clean).
- MSVC C4456 in the MRI view of MNE Analyze.
- `test_ml_ubm_encoder` checks `UniversalBrainEncoder` on every ONNX Runtime build against a closed-form stand-in of
  the exported encoder (token order, padding, refusals); with new cases in `test_ml_model_store` and
  `test_ml_inference_backends`, `src/libs/mne/ml/` is back above its 92 % coverage floor (86.6 % in CI before).

| Ratchet | Before | Now |
|---|---|---|
| relative includes `mne_viz` | 206 | 205 |
| traceability `mne_engine` classes | 79 | 90 |

### MNE Analyze: the Alignment step, MNE Align retired (TASK 16, A3; N11)

Coregistration is the Alignment step of MNE Analyze: `analyze.coreg.*` commands (undoable; the ICP fit as a job) load
the digitization, take the MRI fiducials from `bem/<subject>-fiducials.fif` or estimate them through fsaverage as
MNE-Python does, fit to the fiducials, fit the head shape by ICP, omit points by distance, nudge, show the distances and
save `-trans.fif`. The brain tile shows the scalp with the points coloured by distance, the digitized and MRI fiducials
and the helmet, with a legend; the MRI planes show the points near each plane. `HeadToMriFit` (mne_fwd) works as
`mne.coreg.Coregistration`. On the sample subject against MNE-Python 1.11 (estimated fiducials):

| Stage | mean / median / max distance (mm), equal in both |
|---|---|
| Start | 16.2049 / 17.2878 / 32.8336 |
| `fit_fiducials` | 12.1600 / 11.1143 / 32.3756 |
| `fit_icp` (11 iterations) | 2.2606 / 1.5927 / 27.8903 |
| omit 5 mm (4 points), `fit_icp` (3 iterations) | 1.8980 / 1.6917 / 5.6726 |
| the shipped `sample_audvis_raw-trans.fif` | 2.0275 / 1.5487 / 9.6614 |

- Transforms agree to 4e-11 rad and 5e-12 m. The automated fit lies 11.4 degrees and 9.3 mm from the shipped transform
  (MNE-Python's own result): it puts the digitized nasion 4.3 mm under the skin of the nose, about 2 cm below the bridge,
  while the shipped transform puts it on the bridge. MNE-Python's fsaverage estimate of the MRI nasion lies 5.8 mm in
  front of the skin; the panel shows these distances and the guide explains them. With a nasion picked on the scalp the
  fit comes within 3.4 degrees and 5.0 mm of the shipped transform.
- The window test checks that every marker is drawn where its MRI position projects.
- `mne::PolhemusDigitizer` moves from MNE Align to mne_acq (opt-in header, `ex_acq_polhemus`); MNE Align, its fixtures,
  installer, deploy and `mne_mcp` entries and the unused `CoregistrationPanel` are removed. Migration: "From MNE Align".

| Ratchet | Before | Now |
|---|---|---|
| traceability floor fwd | 8 | 15 |
| coverage floor `src/apps/mne_align/` | 48 % | removed with the unit |
| Qt usage `mne_align` | ceilings | removed with the unit |

### Universal Brain Model encoder on ONNX Runtime and the model store (TASK 20, T20.6 and T20.4; N11)

- `scripts/ml/export_ubm_onnx.py` (pinned in `ubm_lock.json`) exports the encoders of every size for EEG and MEG to ONNX
  (opset 21, byte-reproducible) from the MIT code with deterministic weights; the CC-BY-NC weights are neither
  downloaded nor shipped. Shapes are fixed (batch 1, 1600 samples, 129 EEG / 306 MEG channels padded as in pretraining).
- `UniversalBrainEncoder` (mne_ml, opt-in header) runs them through `InferenceBackendRegistry`; `ONNXModel::bind()` runs
  on the device `load_variant()` chose; `peak_memory_bytes()` in mne_base. Against PyTorch on the MNE sample data:
  1.7e-6 to 2.9e-6 on the same inputs, 8.8e-6 to 2.3e-5 from the C++ preprocessing (float32 positions), 1 - cosine
  below 9e-12; Core ML within 4e-4 (`test_ml_ubm_encoder_python`, skips without its generated cache).
- `ex_ubm_encoder` is the benchmark harness (`DurationHistogram` p50/p99/p99.9, peak memory); the report
  `doc/dev-notes/ubm-encoder-benchmark.md` (Apple M4, measured under load, so upper bounds): EEG xtiny p50 0.62 s on CPU,
  MEG xtiny 1.6 s with 4 threads, base sizes offline only; Core ML is slower except for EEG xtiny, so the CPU is the
  default on macOS.
- `ModelManifest` (`mne-cpp.model-manifest/1`) and `ModelStore` (mne_ml, opt-in headers): install from a URL or file with
  resume and SHA-256 check, offline use, removal and disk use; a licence is accepted only through a person's
  `HumanConsent` and refused inside an `UnattendedScope` (D53); `add_model_store()` exposes `models.list`,
  `models.install`, `models.verify` and `models.remove` without a licence command. The manifest of the eight UBM
  encoders names `github.com/mne-cpp/models` (D52) and marks them unpublished.

| Ratchet | Before | Now |
|---|---|---|
| traceability floor ml | 19 | 34 |

### Tests of the --json results of the information tools (N11)

- `test_tool_check_eeg_locations` (new), `test_tool_show_fiff` and `test_mna_bids` check the `--json` results and error
  objects of `mne_check_eeg_locations`, `mne_show_fiff` and `mne_show_mna`; `mne_show_fiff`'s counts agree with
  `mne.io.show_fiff`. Line coverage on Linux CI was below the floors (76.5 %, 77.0 %, 81.9 % against 78/82/82 %).
- The BrainFlow streaming test waits for BrainFlow's streamer after `stop_stream`, pins its batch size and requires
  exactly the whole batches; every sample is still compared exactly.

### SDK profiles, consumption matrix, vcpkg and conda (T5.3-T5.5; N11)

- Every library installs as components of its own; the profiles `core`, `acquisition`, `neuro`, `signal` (contains
  `neuro`, as `mne_dsp` links `mne_inv`, `mne_fwd` and `mne_connectivity`) and `full` are defined in
  `scripts/packaging/sdk_profiles.json`, checked against the dependency graph by `check_sdk_profiles.py` and installed
  by `install_sdk_profile.cmake`. `MNE-CPPConfig.cmake` finds a component only when it and everything it links are
  installed and names a missing one; a static SDK passes `STATICBUILD` to its consumers. `qt_free_sdk.sh` installs,
  checks and consumes every profile; `release-sdk.yml` builds one archive per profile and OS
  (`mne-cpp-sdk-<profile>-<version>-<os>`), each consumed on a fresh runner. `MNECPPTargets.cmake` is replaced by
  `mne_<library>Targets.cmake`.
- The Debug/Release and shared/static matrix is recorded in the new SDK guide (`doc/website/docs/sdk.mdx`); Debug and
  Release cannot share a prefix.
- A vcpkg overlay port (`packaging/vcpkg/ports/mne-cpp`, features per profile) and a conda-forge recipe
  (`packaging/conda/recipe`, rattler-build) build the Qt-free SDK without bundling Eigen (`MNE_CPP_INSTALL_EIGEN`);
  `update_package_hashes.py` writes the hashes of a release tag into both. `sdk-packages.yml` runs the consumption
  matrix, vcpkg and conda on three OSes on dispatch and on `v*` tags. Built and consumed on macOS; the submissions to
  microsoft/vcpkg and conda-forge are open.
- The topomap interpolator uses `std::numeric_limits` instead of `DBL_EPSILON`, which conda-forge's clang lacks with the
  macOS 26 SDK.

### Universal Brain Model preprocessing in C++ (TASK 20, T20.5; N11)

`UniversalBrainPreprocessor` (mne_dsp) turns EEG and MEG recordings into the inputs of the Universal Brain Model as
`universal_brain.load_processor` gives them: FIR notches at 50 and 60 Hz and their harmonics, a 0.1-75 Hz FIR band-pass,
frequency-domain resampling to 200 Hz, median/IQR scaling per channel over the recording, windows clipped at +/-20 in
0.5-s tokens, and per channel the position, direction (gradiometer gradient or magnetometer normal) and type in MNI305.
Positions go device -> head -> MNI305 through frame-tagged transforms; by default through MNE-Python's
`fsaverage-trans.fif` as UBM does, optionally through the subject's `talairach.xfm` chain; mismatched frames are refused.
Against universal_brain 0.1.1 (NeuralSet 0.5, MNE-Python 1.13) on the MNE sample data:

| Stage | EEG | MEG |
|---|---|---|
| Notch / band-pass / resampled, max relative difference | 7.4e-13 / 3.3e-12 / 2.1e-12 | 1.6e-12 / 2.8e-12 / 2.1e-12 |
| Model input, max absolute difference | 5e-9 | 5e-9 |
| Positions in MNI305 | 8e-6 mm | 1.2e-4 mm |

- EEG electrodes lie -4.5 to +6.8 mm from the fsaverage scalp, MEG sensors 21-40 mm outside it; the subject's own
  chain equals `mne.head_to_mni` to 4e-5 mm and lies about 2 cm from the model's fiducial alignment.
- New: `Resample::resampleFft` (as `mne.io.Raw.resample`), `RobustScaler` (mne_ml, as scikit-learn's),
  `TransformSet::headToMniTransform`; the example `ex_ubm_preprocessing`; tests
  `test_dsp_universal_brain_preprocessor` and `test_dsp_universal_brain_python` (oracle from its own pinned
  environment, as neuralset needs MNE-Python 1.13). No weights are used or shipped.

| Ratchet | Before | Now |
|---|---|---|
| traceability floor dsp | 52 | 57 |
| traceability floor ml | 18 | 19 |

### Use-after-free of replaced form views (N11)

MNE Analyze, MNE Anonymize and MNE Browse replaced a generated form while its old view still listened to it, or left
the inspector holding a freed view; `mne_doc_shots` crashed on Linux. Found with AddressSanitizer on `mne_doc_shots`;
the old view now goes before its form and the inspector gets the new view first.

### MNE Analyze: the Anatomy step (TASK 16, A2; N11)

The cookbook steps "Setting up the source space", "Creating the BEM model meshes", "Setting up the head surface" and
"Setting up the boundary-element model" are `analyze.anatomy.*` commands of MNE Analyze with panels generated from
their schemas. They run as background jobs with progress and Cancel, write into the subject's `bem` folder (an existing
file only with `overwrite`) and open the result: sources on the white surface and the BEM as glass around the brain in
the brain tile, the BEM outlines and the nearby sources on the MRI planes. `analyze.anatomy.watershed` and `recon_all`
run FreeSurfer when `FREESURFER_HOME` is set and explain why not otherwise; `analyze.anatomy.status` lists what the
subject has. On the sample subject, against MNE-Python 1.11:

| Step | mne-cpp vs MNE-Python |
|---|---|
| `setup_source_space` oct6 and ico4, lh and rh | 4098 / 2562 sources per hemisphere; sources, triangles, nearest source per vertex and patches identical |
| `make_bem_solution`, ico4, one layer | Frobenius norm 51.8775224 vs 51.8775226, max entry difference 1.7e-7 |
| `make_bem_solution`, ico4, three layers (0.3 / 0.006 / 0.3 S/m) | 51.7859321 vs 51.7859334, max entry difference 2.7e-8 |
| Dense head surface | 267122 vertices and 539108 triangles, identical |

- Placement: for 2477 of 2562 scalp vertices the T1 is brighter 4 mm inside than outside; scalp, outer and inner skull
  lie on the skin and the tables of the skull in the MRI, the sources in the cortex.
- Library (`mne_fwd`): `setup_source_space()`, `tessellate_octahedron()`, `nearest_sources_on_surface()`,
  `surface_vertex_normals()`, `make_bem_model()`, `make_bem_solution()`, `make_head_surface()`, with progress and
  cancellation (`ErrorCode::Cancelled`). The linear collocation BEM solution runs in parallel: the three-layer ico4
  solution takes 20 s instead of 463 s, with the same result.
- Shared frame: `Application::add_job_command()` runs a long command as a job; `app.jobs`, `app.job` (optionally
  waiting) and `app.cancel`; views hear of job progress. Long butterfly titles drop trailing parts and end in an
  ellipsis instead of being clipped.
- The MNE-Python reference environment adds nibabel 5.4.2, which reads the FreeSurfer surfaces for the anatomy oracles.
- Open: the medium and sparse head surfaces; the FreeSurfer steps are tested with a stand-in FreeSurfer only.

### MNE Anonymize 3.0 on the shared frame (TASK 22, D46, D48; N11)

The Qt Widgets `mne_anonymize_gui` is retired. MNE Anonymize now has a Qt-free core in `src/apps/mne_anonymize/core`
(`FiffAnonymizer`, moved from the tool, the options, the catalogue of replaced fields, file access through an
interface for native and later browser files, the session and ten `anonymize.*` registry commands) and a window on the
shared frame (Qt, SDL, headless, `--registry-json`): the Scan hub look in violet, open one or several FIFF files, review
every field as before -> after, options from the `anonymize.options` schema, output by suffix, folder or overwrite after
confirmation, and a log. The command-line `mne_anonymize` keeps its options and writes through `anonymize.run`;
`mne_mcp` serves the window as `mne_app_anonymize_gui`.

- The window, the command line and an MCP session write byte-identical files (`test_anonymize_paths`);
  `scripts/parity/check_anonymize.py` has MNE-Python 1.11 read every output and finds the identifying fields removed or
  shifted as the options say, equal to `anonymize_info(daysback=N)` where the conventions overlap.
- `FiffAnonymizer` reports every censored tag, works on byte streams, fails cleanly on a file that ends within a tag and
  accepts FIFF 1.4, the version MNE-Python writes.
- Shared frame: an inspector section taller than the space left is drawn clipped in the first frame instead of being
  skipped until the user scrolls; the Qt host registers the bundled fonts (Source Sans 3, Source Code Pro).
- Tests: every test registered with `mne_add_test` gets a settings folder of its own (`MNE_CPP_SETTINGS_DIR` under
  `<build>/test-settings/<test>`), so tests do not touch the user's settings and `mne_mcp` in one test does not connect
  to an application another test started in parallel.
- Migration: [MNE Anonymize](doc/website/docs/manual/anonymize-migration.mdx); a user guide with screenshots rendered
  by `mne_doc_shots`.

| Ratchet | Before | Now |
|---|---|---|
| Qt usage `mne_anonymize_gui` | 191 tokens | removed; unit `mne_anonymize` `qt_free` |
| coverage floor `src/apps/mne_anonymize_gui/` | 98 % (a 19-file Widgets dialog) | removed |
| coverage floor `src/apps/mne_anonymize/` | - | 94 % (core and window) |

### macOS application icons with rounded corners (N11)

`scripts/packaging/make_macos_app_icon.py` turns the square icon of an application into a macOS icon on Apple's grid
(a superellipse body of 824 on 1024, the frame along the outline, a soft shadow) and writes the iconset and `.icns`;
MNE Scan, MNE Analyze and MNE Browse use it, Windows and Linux keep the square icons.

### Test data and toolchain links (N11)

- `scripts/data/link_test_data.py` links `resources/data/mne-cpp-test-data` to a local clone and marks it skip-worktree;
  `git reset --hard`, `git checkout -- .` and `git stash` had replaced the link with an empty folder on 9 Dec, after which
  the tests that need data skipped silently. Configure warns when the folder holds no data.
- `.gitignore` ignores `src/3rdparty/qt`, `eigen` and `onnxruntime` also as links.
- CI: the Windows Qt-free job extracts SDL3 with `7z`; the runner image no longer has `unzip`.

### MNE Inspect 3.0, the quick viewer beside MNE Analyze (T27.1, D62)

MNE Inspect comes back as the light application beside MNE Analyze (as Lightroom beside Photoshop): `mne_inspect`
(`src/apps/mne_inspect`, a main and the profile) runs MNE Analyze's core, views and file inspector on the shared frame
with its 2.x name, the gold icon and a gold scheme (`ThemeAccent::Gold`, Light and Dark). `mne_inspect <file>...`,
files dropped on the window and a double click open every file kind MNE reads side by side, each in the view that suits
it (raw and evoked in their signal views, estimates, anatomy, transforms and solutions in the 3-D scene, the MRI in its
slices, the rest in the file inspector); a file in the MNE layout also opens its subject. It has no cookbook and writes
nothing: its registry withholds every command that writes files or talks to the network (`read_only`) and the steps
of the analysis (`analysis_only`), with a hint to continue in MNE Analyze. *Continue in MNE Analyze*
(`inspect.handover.analyze`) and *Open in MNE Browse* (`inspect.handover.browse`) start the sibling program with the
subject and the opened files. `mne_mcp` serves it as `mne_app_inspect`.

- Every file kind of the inspect-files scenario opens in 0.03 to 0.48 s (budget 1 s each in the scenario
  `mne-inspect/quick-view`); the dSPM of the sample data dropped on the window peaks at 100 ms on left vertex 70819,
  superiortemporal, at the position MNE-Python reads (`test_inspect_profile/data/inspect_oracle.json`).
- Engine: `CommandRegistry::set_admission()` withholds entries now and later; invoking one, also over the control
  channel, answers with the admission's error (`withheld()`).
- Shared frame: `WorkbenchHost::set_drop_handler()` (Qt: drag and drop and the file the desktop opens with the
  application; SDL: drop events), `ApplicationFrame::set_drop_handler()`, `ui.drop`; `ui.inspect` reports the focused
  tile.
- MNE Analyze opens files and subject folders given on its command line (`analyze_command_line()`) and dropped on its
  window, focuses the view of a file's kind (`analyze_view_of()`), and its window takes a profile
  (`AnalyzeWindowProfile`). Its raw data tile uses the amplitude scales of MNE Browse (3 to 4 times larger than before).
- Fixed: a source estimate opened while another was still loading on a newly opened subject was dropped
  ("STC loading already in progress"), leaving the first on the cortex with the thresholds of the second.
- Packaging: the IFW installer (menu entries, finish page, `RegisterFileType` on Windows), the Linux `.deb`/`.rpm`
  (desktop entry with MIME types, `org.mnecpp.mne-cpp.xml`), the macOS bundle (`CFBundleDocumentTypes` through
  `mne_add_application(DOCUMENT_NAME, DOCUMENT_EXTENSIONS)`) and the deploy scripts make MNE Inspect the default viewer
  of `.fif`, `.stc`, `.mgz`, `.mgh`, `.dip`, `.bdip` and `.mna`.
- Workflow scenarios: the runner checks the focused tile (`ui` `focused`) and drives `mne_inspect`; the validator checks
  that a command an `error` expectation names as `withheld` is absent from the registry.
- Docs: [MNE Inspect](doc/website/docs/manual/inspect.mdx) with six `mne-inspect/*` doc shots (`mne_inspect_window`).

| Ratchet | Before | Now |
|---|---|---|
| Qt usage `viz/backends/qt` | 1384 tokens (other 430, files 40, global 271, objects_signals 153) | 1393 (436, 41, 272, 154): drop and file-open events of the Qt window |
| Qt usage `test_viz_qt_render_surface_view` | 272 tokens | 312: drops and the file-open event tested on the Qt window |
| Qt usage `test_doc_shots` | 236 tokens | 239: the MNE Inspect shot and its refused write |
| Qt usage `mne_inspect`, `test_inspect_profile` | - | `qt_free` |

Visualization is one toolkit-free library with backends, the way MNE-Python
has `mne.viz` and its backends:

```text
src/libs/mne/viz/            mne_viz      mne::viz      figures/, views/, gpu/, forms/, models/
  backends/qt/               mne_viz_qt   mne::viz::qt  plots/, viewers/, 3d/
```

`mne_viz` describes what the viewers show and how they behave without a GUI
toolkit (figures as display lists, the trace and brain view logic, GPU frame
descriptions with a software renderer, settings forms and view models).
`mne_viz_qt` is its Qt backend and the only library that uses Qt. A backend
depends on `mne_viz` only, never on another backend; `dependency_policy.json`
enforces this. The former `mne_scene` and `mne_viewmodels` are `mne_viz`, and
`mne_disp` and `mne_disp3D` are `mne_viz_qt`; the 3-D view lives in its `3d/`.

| Before | Now |
|---|---|
| `mne_scene`, `mne_viewmodels` (`mne::scene`, `mne::viewmodels`) | `mne_viz` (`mne::viz`) |
| `mne_disp`, `mne_disp3D` (`mne::disp`) | `mne_viz_qt` (`mne::viz::qt`) |
| `<mne/scene/canvas.h>`, `<mne/scene/trace_view.h>`, `<mne/scene/gpu_frame.h>`, ... | `<mne/viz/figures/canvas.h>`, `<mne/viz/views/trace_view.h>`, `<mne/viz/gpu/gpu_frame.h>`, ... |
| `<mne/viewmodels/channel_table.h>` | `<mne/viz/models/channel_table.h>` |
| `<mne/disp/...>` | `<mne/viz/backends/qt/...>` |
| `<mne/disp3D/...>` | `<mne/viz/backends/qt/3d/...>` |
| `DISPSHARED_EXPORT`, `DISP3DSHARED_EXPORT`, `SCENESHARED_EXPORT` | `VIZQTSHARED_EXPORT`, `VIZSHARED_EXPORT` |
| `MNE_DISP3D` (defined when the 3-D view is available) | `MNE_VIZ_QT_3D` |

The base library's functions are snake_case like the standard library's:

| Before | Now |
|---|---|
| `toInt`, `toDouble`, `toLower`, `indexOf`, `equalsIgnoreCase` | `to_int`, `to_double`, `to_lower`, `index_of`, `iequals` |
| `pathFromUtf8`, `utf8FromPath` | `path_from_utf8`, `utf8_from_path` |
| `contains(list, name)` | `std::ranges::contains(list, name)` (C++23, `<algorithm>`) |
| `ByteStream::isOpen`, `atEnd`, `readBigEndian`, `writeBigEndian` | `is_open`, `at_end`, `read_big_endian`, `write_big_endian` |
| `byteSwap`, `byteSwapInPlace`, `toBigEndian`, `fromBigEndian` | `byte_swap`, `byte_swap_in_place`, `to_big_endian`, `from_big_endian` |
| `ThreadPool::parallelFor`, `parallelMap`, `threadCount` | `parallel_for`, `parallel_map`, `thread_count` |
| `buildDateTime`, `buildHash`, `buildHashLong` | `build_date_time`, `build_hash`, `build_hash_long` |
| `timeNowNow`, `dateToday`, `dateTimeNow`, `gitHash`, `gitHashLong` (`utils/buildinfo.h`, removed) | `build_date_time`, `build_hash`, `build_hash_long` (`base/base_global.h`), the date and commit of the build |
| `IeegImplantation::indexOf` | `IeegImplantation::index_of` |

The library interfaces use the C++ standard library instead of Qt for strings,
paths, containers, smart pointers and logging. There are no compatibility
aliases; replace the old spelling as below.

| Before | Now |
|---|---|
| `QString` names, comments and descriptions | `std::string` (UTF-8) |
| `QString` file names, `QFile&` / `QIODevice&` readers | `std::filesystem::path` |
| `QList`, `QVector`, `QStringList`, `QMap`, `QHash` in signatures | `std::vector`, `BASELIB::StringList`, `std::map` |
| `bool read(..., T& out)` and filled `std::unique_ptr` out-parameters | `BASELIB::Expected<T>` / `std::optional<T>` return values |
| `T::SPtr`, `T::ConstSPtr` (`QSharedPointer`) | `std::shared_ptr<T>`, `std::shared_ptr<const T>`, `std::make_shared<T>()` |
| `T::UPtr` | `std::unique_ptr<T>` |
| `ptr.data()`, `ptr.isNull()`, `ptr.clear()` | `ptr.get()`, `!ptr`, `ptr.reset()` |
| `QJsonDocument`, `QJsonObject`, `QJsonArray`, `QJsonValue`, `QJsonParseError` | `BASELIB::JsonDocument`, `JsonObject`, `JsonArray`, `JsonValue`, `JsonParseError` in `base/json.h`, with snake_case methods (`from_json()`, `to_json()`, `to_int()`, `is_undefined()`, ...); incremental NDJSON / SAX parsing with `BASELIB::JsonStreamParser` in `base/json_stream_parser.h` |
| `QCommandLineParser`, `QCommandLineOption` | `mne::CommandLineParser`, `CommandLineOption` in `base/command_line.h` (`add_option()`, `process()`, `is_set()`, `value()`, `positional_arguments()`) |
| `qInstallMessageHandler(MNELogger::customLogWriter)` | nothing: programs log through `mne::Log` (`qDebug()` / `qWarning()` → `mne::Log::debug()` / `warning()`); a log window installs `mne::Log::set_sink()` |
| `MNELogger::setLogFile(QString)`, `logFile()` | `BASELIB::Log::set_file(path)`, `Log::file()` |
| `utils/generics/mne_logger.h`, `utils/generics/log.h` | `base/log.h` |
| `qWarning() << ...` in library code | `BASELIB::Log::warning("... {}", value)` (std::format syntax) |
| `QTest::ignoreMessage` for library messages | `BASELIB::LogCapture` |
| `utils/error.h`, `byte_stream.h`, `endian.h`, `string_utils.h`, `thread_pool.h` and `UTILSLIB::Expected`, `Error`, `ByteStream`, `StringList`, `ThreadPool`, ... | `base/...` and `BASELIB::...`, in the new `mne_base` library |
| `utils/layoutloader.h`, `layoutmaker.h`, `selectionio.h`, `montage/standard_montage.h` and `UTILSLIB::LayoutLoader`, `LayoutMaker`, `SelectionIO`, `StandardMontage` | `channels/...` and `CHANNELSLIB::...`, in the new `mne_channels` library |
| `LayoutLoader::readAsaElcFile(path, names, loc3D, loc2D, unit)` | `LayoutLoader::read_elc(path)` → `std::optional<ElectrodeLayout>` (`names`, `positions_3d`, `positions_2d`, `unit`); `parse_elc(text)` |
| `LayoutMaker::makeLayout(in, out, names, file, do_fit, prad, w, h, writeFile, mirrorX, mirrorY)` | `LayoutMaker::make_layout(positions, LayoutOptions)` → box corners; `write_lout(path, corners, names, options)` |
| `SelectionIO::readMNESelFile`, `readBrainstormMonFile`, `writeMNESelFile`, `writeBrainstormMonFiles` (`QMultiMap` / `std::multimap`) | `SelectionIO::read_sel`, `read_mon`, `write_sel`, `write_mon` with `std::vector<ChannelSelection>` in file order |
| `StandardMontage::getMontage`, `getElectrodeNames`, `findElectrode(name, pos)`, `electrodeCount` | `montage`, `electrode_names`, `find_electrode(name)` → `std::optional<Eigen::Vector3d>`, `electrode_count` |
| `utils/ioutils.h`, `IOUtils::write_eigen_matrix(m, path, desc)`, `IOUtils::read_eigen_matrix(m, path)` | `math/matrix_io.h`, `MATHLIB::write_matrix(m, path, desc)`, `MATHLIB::read_matrix(m, path)` |
| `utils/python_runner.h`, `python_test_helper.h`, `UTILSLIB::PythonRunner`, `PythonTestHelper` | `pybridge/...`, `PYBRIDGELIB::...`, in the new `mne_pybridge` library |
| `PythonRunner::runCode`, `isPackageAvailable`, `ensureVenv`, ...; `result.stdOut`, `exitCode`, ...; `config.pythonExe`, `timeoutMsec`, `extraEnv` (`KEY=VALUE` list), ... | `run_code`, `is_package_available`, `ensure_venv`, ...; `std_out`, `exit_code`, ...; `python_exe`, `timeout` (`std::chrono`), `extra_env` (map), ... |
| `PythonTestHelper::evalDouble(code, &ok)`, `evalVector`, `evalMatrix`, `evalMatrixViaFile` | `eval_double(code)` etc., returning `std::optional` |
| `PythonTestHelper::writeMatrix`, `readMatrix` | `MATHLIB::write_matrix`, `MATHLIB::read_matrix` |
| `GUARD_PYTHON`, `GUARD_PYTHON_PACKAGE` from `pybridge/python_test_helper.h` (QtTest macros) | removed from the library, which no longer needs QtTest: skip or fail with your test framework when `!helper.is_available()`, failing when `PythonTestHelper::is_python_required()`; MNE-CPP's own tests take the macros from `src/testframes/common/python_guard.h` |
| `PythonRunner` signals `lineReceived`, `progressUpdated`, `finished` | the line and progress callbacks; `PythonRunner` is no longer a `QObject` |
| `MLTrainer::checkPrerequisites(QStringList)`, `InvCMNE::trainLstm(QString...)` | `check_prerequisites(StringList)`, `train_lstm(std::filesystem::path...)` |
| `utils/report.h`, `UTILSLIB::Report` (`QString`, `QList<QPair>`); `addText`, `addTable`, `addKeyValue`, `addCode`, `sectionCount`, `toHtml`; `ReportSection` | `report/report.h`, `REPORTLIB::Report` (`std::string`, `std::vector<std::pair>`), in the new Qt-free `mne_report` library; `add_text`, ..., `to_html`; the section type is private |
| `utils/generics/observerpattern.h`, `commandpattern.h`, `UTILSLIB::Subject`, `IObserver`, `ICommand` | removed from the libraries; `mne_rt_server` keeps them for its commands |
| `Subject::t_Observers` (`QSet`), `observerNumDebug()`, the global `Subject::notifyEnabled` | `observers()` (`std::vector`, attach order), `observers().size()`, per-subject `set_notify_enabled()` |
| `ex_utils` | `ex_channels`; the other sections moved to `ex_base`, `ex_math`, `ex_pybridge`, `ex_report` and `ex_com` |
| `UTILSLIB::KMeans`, `Linalg`, `Numerics`, `SimplexAlgorithm`, `Spectral`, `Sphere`, `Warp` (in `math/`) | `MATHLIB::...` |
| `UTILSLIB::` and `RTPROCESSINGLIB::` names in `dsp/` (`FilterKernel`, `ICA`, `RtAveraging`, ...) | `DSPLIB::...` |
| `mne_utils`, `utils/utils_global.h`, `UTILSLIB::buildDateTime()` | removed: link the library you use; build stamps come from each library's `<NS>::buildDateTime()` |
| `utils/generics/circularbuffer.h`, `CircularBuffer_Matrix_double` | `base/circular_buffer.h`, `BASELIB::CircularBuffer<Eigen::MatrixXd>` |
| `CircularBuffer::push(ptr, n)`, `getFreeElementsRead()`, `pause()` | `push(std::span)`, `size()`; `pause` is removed |
| `MNE_LOG_LEVEL=FATAL` | removed; `CRIT` is the highest level |
| `ACQLIB::PolhemusConnection`, `PolhemusSerialConfig`, `FastrakParser`, `FastrakSample` (Qt SerialPort) | `AcqDevice::open("polhemus://<port>?stations=1,2")`: a stream of positions and quaternions per station, stylus button presses as event code 1 |
| `PolhemusCoregistration::setConnection(conn)`, `connection()` | feed the stream: `on_pose(station, position, orientation)`, `on_button(station, position, orientation)` |
| `com/rt_client/`: `COMLIB::RtClient`, `RtCmdClient`, `RtDataClient`, `MetaData` (Qt Network) | `AcqDevice::open("rtserver://host:4217?simfile=...&buffer=...")`: the measurement info as `fiff.MeasInfo/1` extension (`toFiffInfo()`), calibrated samples, `STI 014` changes as events |
| `com/rt_command/`: `COMLIB::Command`, `CommandManager`, `CommandParser`, `RawCommand`, `Subject`, `IObserver`, `ICommand` | removed from the libraries: the command vocabulary of `mne_rt_server` lives in its `rtserver_connector` (`RTSERVER::...`); clients send commands through `rtserver://` |

- FIFF channel names are read as stored: `"MEG 0113"`, `"STI 014"`, as in
  MNE-Python and MNE-C. They used to lose their spaces (`"MEG0113"`). Look-ups
  match the way MNE-C does, ignoring spaces and case, so files that spell a
  channel differently still combine (for example a forward solution written
  with `"MEG0113"` and a raw file with `"MEG 0113"`). Compare names with
  `FIFFLIB::same_channel(a, b)` and find them with
  `FIFFLIB::channel_index(names, name)` or `has_channel` (`fiff_ch_name.h`)
  instead of `==`, `BASELIB::indexOf` or stripping spaces.
- The test of the MNE Scan plugins links with MSVC again: it used the
  EEGoSports and TMSI impedance widgets and electrode items, which their
  plugins did not export. The plugins now hide what they do not export on
  every platform, as Windows does, so such a test fails on macOS and Linux
  too; the connector templates that MNE Scan casts across plugins keep one
  type identity per process (`SCSHARED_TEMPLATE_VISIBLE`).
- `Log` keeps working while the program exits: a message that Qt or another
  library logged after static destruction had begun locked a destroyed mutex
  and aborted the program (`mne_anonymize --help` with Qt 6.10 on macOS,
  where `QCommandLineParser` exits with the `QApplication` still alive).
- `run_process()` builds with GCC's `-Wmaybe-uninitialized` in the coverage
  configuration; it held its deadline in a `std::optional` that GCC 14
  misread.
- On Windows, `FileByteStream` opens files shared, as on the other
  platforms: it locked out every other handle, so a FIFF file could not be
  read twice at once (reading an evoked file with its projections crashed),
  and a file held by a `QFile` or `QTemporaryFile` could not be written
  (`filterFile`, `mne_cov2proj`, `mne_make_source_space`).
- Text files written by the libraries (events, selections, layouts, matrices,
  dipoles, source-estimate CSV, cluster info, the log file) end their lines
  with LF on Windows too, like the files of MNE-C, MNE-Python and FreeSurfer;
  a quality test refuses a text-mode `std::ofstream` in the libraries.
- `os_pretty_name()` names Windows Server by its year, like QSysInfo
  (`Windows Server 2025 (10.0.26100)`); it reported Windows 11.
- `PythonRunner` hands out the lines of a Python child without the CR that
  Python on Windows writes before each LF, in `std_out`, `std_err`, the line
  callback and the progress parser; results compared with `"5"` or matrices
  parsed from the output failed on Windows.
- `FileByteStream::resize()` cuts the file through the stream's own handle.
  It used to resize through the path, which Windows refuses while the stream
  has the file open, so FIFF writing could not drop an old directory there,
  and which hit another file once the open one had been renamed.
- The acquisition benchmark gate no longer fails on the slow and fast phases
  of the shared runner, which moved ring, DMA and sustained throughput by up
  to 2x for both builds alike and failed commits that did not touch
  `mne_acq`. A gated metric compares the median over the rounds of head
  relative to base within a round (both run back to back), not the best of
  each; a regression must also show in five further rounds before it fails.
  `acq-bench.json` keeps every run's value.
- Every include sits under the banner of its kind: INCLUDES (the file's own
  header, then headers next to the file, then MNE-CPP and other headers),
  QT INCLUDES, EIGEN INCLUDES and STL INCLUDES, in that order; 980 files had
  standard headers under INCLUDES, Qt or Eigen headers under the wrong banner,
  empty banners, duplicate includes or the old STD/C++/MNE INCLUDES banners.
  `check_format.py` checks it (`scripts/quality/include_sections.py`) and
  `--fix` regroups the includes.
- `M_PI` is replaced by `std::numbers::pi` everywhere, so no file defines
  `_USE_MATH_DEFINES` before `<math.h>` any more and the build no longer
  defines it for MSVC: a C++ standard library without the POSIX constants,
  as on embedded targets, compiles MNE-CPP. Code that used `M_PI` through an
  MNE-CPP header defines it itself or uses `std::numbers::pi`.
- The libraries need nothing beyond Eigen and the standard library, so they
  can also be built for embedded targets: Skigen is no longer a dependency.
  The Ledoit-Wolf and OAS shrinkage and the Factor Analysis EM of `mne_sts`
  and the Local Outlier Factor of `mne_dsp` are implemented in those
  libraries (adapted from Skigen; the results agree to 1e-12) and work on the
  `(n_channels, n_samples)` data directly instead of a transposed copy. They
  are header templates on the scalar type, so an embedded target estimates
  float data in float: `ledoit_wolf_covariance()`, `oas_covariance()` and
  `factor_analysis_covariance()` (which also returns the loadings, the noise
  variances and the iterations) in `sts/sts_cov_estimators.h`, and
  `local_outlier_factor()` in `dsp/bad_channels_lof.h`. `StsCovEstimators`
  and `computeLofScores()` call them in double precision.
  `init.sh`/`init.bat` and CI no longer clone Skigen, `SKIGEN_RELEASE_REF` and
  `SKIGEN_DEV_REF` are gone from `src/external/external_deps.env`, and the
  dependency audit refuses a `Skigen::Skigen` link. The API registry no
  longer records Skigen ports: `skigen_candidate` and `skigen_target` are
  gone from `doc/api_registry.json`, `validate_api_registry.py` rejects them
  and no longer cross-checks a Skigen registry (`--skigen-registry` is gone).
  Migration: delete an old `src/external/skigen` clone.
- Compiler caches work across commits. Every library and plugin had the git
  hash in its compile definitions, and `base/base_global.h` expanded
  `__DATE__` and `__TIME__` in every file that included it, so each commit
  and build changed nearly every compile and ccache hit about 2 % of the
  files in CI. Only `base_global.cpp` and `acq_global.cpp` see them now;
  `base/buildinfo.h` is gone. `scripts/quality/tests/test_compiler_cache.py`
  keeps it that way.
- Medical-device readiness (IEC 62304, ISO 14971): a SOUP inventory of every
  third-party component with version, license, purpose, failure effect and
  mitigation (`scripts/compliance/soup_catalog.json`, generated into
  `doc/compliance/soup.json`, a CycloneDX SBOM and the "Third-Party Software"
  page); CI refuses a third-party CMake target the catalog does not list and
  uploads an SBOM with the versions the Linux build used. A class-to-test
  traceability matrix from `doc/api_registry.json` with per-library floors
  that may only rise (`scripts/compliance/traceability.py`). The
  "Medical-Device Readiness" page lists what is in place and the roadmap.
- `scripts/bench/` measures MNE-CPP for the website's Performance page:
  acquisition throughput, wake-up latency and loss-free paced rates
  (`mne_acq_bench`), forward and inverse computation against MNE-Python on
  the same sample data, and start-up time and memory. `refresh.sh` measures,
  writes the results JSON, renders SVG charts that name the machine, OS,
  compiler, commit and the command to reproduce them, and regenerates the
  page. A run that loses samples is reported on the chart, not hidden.
  The forward comparison runs MNE-Python both serially and with one job per
  core. On every push to staging, CI measures the acquisition suite and keeps
  results and charts as the `benchmarks` artifact.
- `mne::CommandLineParser` (`base/command_line.h`) parses a tool's options
  in standard C++ and agrees with `QCommandLineParser` on the forms the tools
  use. `mne_acq_bench` uses it and no longer needs Qt, so the benchmark job
  builds without downloading Qt.
- `mne::format_number()` formats a number like `QString::number()`, and
  `mne::tie_away_from_zero()` lets `std::format` round decimal ties away from
  zero as Qt does (`base/string_utils.h`). They replace eleven copies in the
  ported command-line tools.
- `mne::to_little_endian()`, `from_little_endian()` (`base/endian.h`) and
  `ByteStream::read_little_endian()` replace the byte-order code of six
  conversion tools.
- `mne::RasterImage` (`base/raster_image.h`) fills anti-aliased polygons,
  draws text in a built-in bitmap font and writes PNG files, without a window
  system or Qt. Fills take an opacity, `fill_polygons()` fills overlapping
  polygons as one area and `blend_pixel()` mixes a colour into a pixel;
  `decode_png()` and `load_png()` read 8-bit RGB and RGBA PNG files, e.g.
  golden images of the Qt-free tests.
- New library `mne_viz` (`mne/viz/`), Qt-free: `mne::viz::Canvas`
  records drawing calls that follow `QPainter` (pens, brushes with linear
  gradients, fonts, transforms, clips, opacity, cubic curves, text and images)
  into a `DisplayList`, which `to_svg()` writes as a deterministic SVG document
  and `to_raster()` renders into a `RasterImage`. It holds the plot models
  `LineChart`, `BarChart`, `SplinePlot`, `ImagePlot`, `VectorPlot`,
  `ButterflyPlot` and `AverageTile`, axis ticks (`nice_ticks()`,
  `tick_label()`) and the colour maps (`map_color()`, moved from
  `viz::qt::ColorMap`, which now calls them). `ex_scene` writes a plot as SVG and
  PNG without Qt.
- The plot widgets of `mne_viz_qt` (`LinePlot`, `Bar`, `Spline`, `ImageSc`,
  `TFplot`, `Plot`, `ButterflyView` and the channel tiles of
  `AverageLayoutView`) draw their `mne_viz` model through a QPainter backend
  (`viz/backends/qt/plots/helpers/scenepainter.h`: `paintScene()`, `QtTextMetrics`). On
  screen they draw the same pixels as before; `test_viz_render` compares
  every model's SVG and PNG output with golden files. `ButterflyView` saves
  SVG screenshots as vector graphics instead of an embedded bitmap. Removed
  with the move: `Graph::drawLabels()`, the protected data members of `Plot`
  and `ImageSc` (`ImageSc::normalize()`, `updateMaps()`), the public members
  `Spline::m_dMinAxisX` and `m_dMaxAxisX`, the protected helpers of
  `ColorMap` and `plots/detail/niceticks.h` (use `viz::nice_ticks()`).
  The Qt usage ceilings of `disp` drop accordingly (tokens 5149 to 4883).
- The coverage gate holds acq, dsp, fiff, fwd, inv and mne to their own line
  coverage floors (`library_floors` in `scripts/quality/coverage_policy.json`),
  so a weak library on the signal path cannot hide behind the total.
- The examples gallery is generated on the fly (G11): the `ExampleFigures`
  CI job (`_reusable-example-figures.yml`) builds and runs every example with
  the sample and test data, checks its figures (`run_examples.py --check`:
  exit 0, figures that decode, are at least 400 x 300, not of one colour and
  captioned) and hands them to the docs job as the `example-figures`
  artifact. The 83 committed gallery images and console outputs are gone and
  `doc/website/static/img/examples/` is git-ignored; example pages show the
  run through `<ExampleResults>` from the generated
  `src/data/example-results.json`, and `doc/check-docs.sh` (which runs the
  built examples locally, or takes `--example-figures`) fails on an example
  that has to publish a figure and has none. The examples still without a
  figure are listed in `scripts/quality/example_figures_policy.json` (65 of
  82) and may only become fewer (`audit_example_figures.py --check`, shown on
  the quality dashboard).
- `test_tool_exit_codes` is a command-line contract table over every tool in
  `src/tools`: `--help` names the tool, `--version` reports the release
  version, and unknown options, missing inputs and nonexistent input files
  exit non-zero with a message on stderr; a tool without a table row fails
  the test. The sweep fixed 18 tools: eleven that crashed on a nonexistent
  input (`mne_check_eeg_locations`, `mne_check_surface`, `mne_convert_ncov`,
  `mne_raw2mat`, `mne_list_proj`, `mne_compensate_data`,
  `mne_dacq_annotator`, `mne_insert_4D_comp`, `mne_make_eeg_layout`,
  `mne_render`, `mne_volume_source_space`), the `--version` output of
  `mne_surf2bem`, `mne_anonymize`, `mne_dipole_fit`, `mne_rt_server` and
  `mne_screenshot_regression`, `mne_show_fiff --help` exiting 1, eight tools
  that reported a missing input on stdout only, `mne_dacq_annotator`
  exiting 0 without arguments, and `mne_flash_bem` creating a mistyped
  subjects directory.
- Conversion tools are tested against MNE-Python read-backs of synthetic
  fixtures (T1.2; all eight above 96% line coverage) and nine defects are
  fixed: `mne_ctf2fiff` reads the CTF res4 layout of MNE-C and MNE-Python and
  calibrates with 1/(proper gain x Q gain), matching `mne.io.read_raw_ctf`;
  `mne_convert_ctf_markers` reads real `MarkerFile.mrk` files and gives event
  samples from trial, time and the dataset timing (`--ds`, `--sfreq`);
  `mne_tufts2fiff` writes standard raw buffers that MNE-Python reads, without
  double calibration; `mne_ctf_dig2fiff` uses the Neuromag head frame and the
  FIFF fiducial identifiers; `mne_make_cor_set` writes FreeSurfer's
  voxel-to-surface-RAS transform; `mne_convert_lspcov` reads `#2A((...))`
  LISP arrays; `mne_mna_bids_converter pack` stores paths relative to the
  packed directory; `mne_kit2fiff` rejects headers it cannot read instead of
  running on (the real KIT/Ricoh format is still open).
- `mne_rt_server` and `mne_acq_bench` are tested over loopback (T1.6; 95%
  line coverage each, from 30% and 3%): the streamed samples are compared bit
  for bit with `FiffRawData::read_raw_segment`. `mne_rt_server` gains
  `-p/--port` (0 picks a free pair; it exits with 1 instead of hanging when
  the ports are taken), `--file` applies to the run and no longer rewrites
  `FiffSimulation.cfg`, every command is answered (also with missing or
  invalid parameters) and `measinfo` accepts aliases. `mne_acq_bench` gains
  `--rows` to run rows by name prefix and reports samples, blocks and lost
  samples of single-stream runs.
- Forward and surface tools are tested against MNE-Python and MNE-C
  conventions (T1.3; all ten above 88% line coverage, `mne_watershed_bem`
  and `mne_flash_bem` from 35% and 65%): `mne_watershed_bem` and
  `mne_flash_bem` run on every platform against a FreeSurfer stub
  (`mne_freesurfer_stub`) that logs each call and writes its outputs, and
  `test_tool_forward_surface` checks `mne_forward_solution`,
  `mne_average_forward_solutions`, `mne_make_morph_maps`,
  `mne_morph_labels`, `mne_volume_source_space` and
  `mne_fit_sphere_to_surf`. Seven defects are fixed: `mne_watershed_bem` and
  `mne_fit_sphere_to_surf` read surfaces whose names name no hemisphere;
  `mne_flash_bem` and `mne_surf2bem` read the numbered `.tri` files of
  `mri_make_bem_surfaces`; `mne_flash_bem` writes its surfaces in
  millimetres; `mne_surf2bem` keeps each surface's conductivity when it
  reorders the layers; `mne_morph_labels` writes label positions in
  millimetres. `mne_surf2bem --ico` stops with an error instead of being
  ignored (decimation is not implemented).
- Inverse tools are tested against `mne.minimum_norm` and MNE-C's sample
  inverse operators (T1.4; all seven at 89% line coverage or more):
  `mne_inverse_operator`, `mne_compute_mne`, `mne_compute_raw_inverse`,
  `mne_make_movie`, `mne_map_data`, `mne_smooth` and `mne_inverse_pipeline`.
  Ten defects are fixed: `mne_compute_raw_inverse` took the first raw
  channels instead of the operator's and ignored the number of averages for
  labels; `mne_compute_mne --baselines` ignored channel names with spaces;
  `mne_inverse_operator` built a rank-1 whitener from a diagonal noise
  covariance and aborted on a missing one; `mne_make_movie` read label
  vertices as data rows, drew both hemispheres as the left one and exited 0
  on a failed read or write; `mne_map_data` failed on real data and ignored
  the inverse operator (it now applies the MNE estimate and projects it
  through the forward solution, as `mne.apply_forward`);
  `mne_inverse_pipeline` reported success for nodes it cannot run.
- The project version is 3.0.0 (`MNE_CPP_VERSION`; the website still offers
  the released 2.4.0 as stable, read from the newest dated CHANGELOG section).
  The quality evidence is re-pinned into `doc/release/v3.0.0` from Staging run
  `46225758279` (T0.2): `generate_quality_report.py`, the quality page, the
  MNE-Python gap report and the evidence bundle take their release directory
  from the project version, and the dashboard reads its coverage targets from
  the G2 table of `doc/dev-notes/v3.0.0-requirements.md` (combined 82%,
  libraries 90%, applications 70%, tools 85% line). `doc/release/v2.4.0` stays
  as the record of 2.4.0. The coverage floors are ratcheted to that run.
- Preprocessing and info tools are tested against MNE-Python and MNE-C
  conventions (T1.5; all eleven above 86% line coverage, `mne_add_to_meas_info`
  and `mne_change_baselines` from 19% and 18%). `mne_anonymize` and
  `mne_anonymize_gui` (offscreen) are checked against `Raw.anonymize()`; the
  remaining differences to MNE-Python are listed on its manual page. Fixed:
  `mne_anonymize` crashed on every MNE-Python file with annotations, kept the
  device serial number and site, the helium file GUID and the microseconds of
  a replaced measurement date, and exited 0 on option errors;
  `mne_anonymize_gui` wrote the subject's real birthday into the output, its
  MNE-environment checkbox did nothing, it built wrong output paths, reported
  success after a failed write and cut IDs, weights and heights at 99;
  `mne_compensate_data` calibrated its output twice; `mne_add_to_meas_info`
  appended its tags after the end of the file, where no reader finds them;
  `mne_process_raw` weighted covariances of several definitions wrongly and
  included the stim channel, and ignored `--allevents`, `--grad` and (for the
  saved data) `--projon`; `mne_create_comp_data` failed on comment lines and
  stored the weights unnegated and uncalibrated; `mne_dacq_annotator` named
  its text event file `-eve.fif` and took `--add`/`--remove` only once.
  `mne_process_raw` still parses but does not apply its filter options and
  `--split`.
- The Qt usage of command-line tools and applications is measured and may
  only fall (T10.8): `audit_qt_usage.py` reports every tool and application
  (each MNE Scan plugin on its own) with Qt tokens by category, linked Qt
  modules and the files that use Qt, split into user-interface files and the
  rest; `qt_usage_policy.json` holds a ceiling per tool and application, and a
  Qt-free tool fails CI on a single Qt token, include or link. The quality
  dashboard shows one G13 row each for libraries, tools and applications
  (T10.1).
- Every acquisition error has a documentation page and a test (T2.6): the
  manual page *Acquisition Errors* is generated from the `AcqError`
  catalogue by `scripts/doxy2mdx/generate_acq_errors.py`, so every
  `acq-errors#...` anchor resolves and `doc/check-docs.sh` fails when page and
  catalogue differ. Every error path of the public `mne_acq` API, the FIFF
  recorder and replay and the scheme registry is asserted with its code and
  context, and a quality test fails when a code has no test assertion. The
  documented return codes of `AcqReader::acquire`, `AcqWriter::create`,
  `AcqStream::writer`, `AcqRecorder::start` and `toFiffInfo` now match the
  code.
- Command-line tools build without Qt (T10.9): the Qt-free build
  (`MNE_BUILD_QT=OFF`) builds every tool, and `test_tool_smoke` runs each
  with `--help` and `--version` in both builds. A tool uses Qt only for a
  window it opens: `mne_screenshot_regression` reads its options and surfaces
  and compares PNG files with `mne_base` (`CommandLineParser`, `RasterImage`)
  and keeps Qt only for the offscreen brain render; `mne_acq view` draws its
  traces with `mne_viz` in an SDL3 window (`mne_viz_sdl`, new
  `SdlHost::close()` and `SdlHost::size()`), or in a Qt window where SDL is not
  built. Six inverse and forward tools no longer link the Qt library
  `mne_events`, which they did not use.
- The SDK archives are consumed as users get them (T5.2): `release-sdk.yml`
  runs in nightly and release runs (job `SDK` of `staging.yml` and
  `main.yml`), and its new `ConsumeSDK` job unpacks each archive on a fresh
  runner and builds and runs `scripts/ci/sdk_consumer` with only the unpacked
  SDK on the prefix path, on Linux, macOS and Windows. This found that the
  archives held headers and CMake files but no libraries: they now install
  the `runtime` component as well as `sdk`.
- A fork runs the Staging pipeline without the secrets of `mne-tools`
  (T0.1): its Codecov upload authenticates with GitHub's OIDC token where
  `CODECOV_TOKEN` is missing, and the dev website is deployed only from
  `mne-tools/mne-cpp`, like the WebAssembly build. The coverage report no
  longer fails on two translation units the coverage build does not compile:
  the SDL window of `mne_acq view` and the Qt-free stand-in of
  `mne_screenshot_regression`'s brain render are listed in
  `coverage_policy.json` with their reason, as the SDL backend already was.
- Acquisition sources are soaked for ten minutes in CI (T3.1, G10):
  `mne_acq_bench --soak synthetic,fiff,lsl` reads each source by URI at its
  nominal rate through a lossless reader and checks every sample: contiguous
  indices, every lost sample reported, delivered plus lost equal to
  committed, and data equal to the reference (the unpaced session, the file,
  or the sample-index payload of an in-process LSL outlet over loopback).
  `--soak-gap n` drops exactly n samples on purpose and requires them to be
  reported as one discontinuity of that size. The Staging job `AcqSoak`
  (`_reusable-acq-soak.yml`) soaks each source for 600 s on Linux and runs
  the gap runs; `test_mne_acq_soak` runs the same checks for a few seconds
  per source. New manual page: `mne_acq_bench`. Gap runs hold the producer
  with a gating reader that moves with the checked reader (synthetic, fiff)
  or at the LSL outlet (lsl, at 1 kHz), so they cannot overshoot on a loaded
  machine, and they do not check the rate; the outlet keeps at most 1,024
  samples in flight, and samples that never reached `lsl://` are reported as
  `upstream`. `--soak-min-rate` sets the rate a run must reach (98% of the
  nominal rate by default); the few-second runs of `test_mne_acq_soak` check
  every sample but not the rate, which the ten-minute job checks.
- `lsl://` estimates the LSL time correction on a clock thread of its own:
  on a loaded host one estimate takes up to 2 s, and on the data thread it
  let one pull through per estimate, so the source fell to about 10 samples
  per second.
- `mne_acq view` closes when its source ends, as documented; it asked for at
  least 0 samples, which returns an empty view instead of the end of the
  stream, and ran until the window was closed or `--duration` passed. The
  tool's `info`, `view`, `record` and `stream` are tested against MNE-Python
  fixtures (`test_mne_acq_tool_oracle`) and on synthetic sources.
- `mne_screenshot_regression --renderer software` renders the surfaces on
  the CPU with `mne_viz`'s `BrainSnapshot`: no Qt and no GPU, the same image
  on every run, also in the Qt-free build (`qt`, the brain view, stays the
  default). `--width`/`--height` that are not positive are a usage error
  instead of a failed render. `test_tool_screenshot_regression` compares
  against a committed golden image and deliberate mismatches (T1.7).
- `eego://` holds at least 4 s of samples, as the other amplifiers do; it
  held 1 s (1,024 samples at 500 Hz), so MNE Scan's EEGoSports plugin, which
  reads blocks of up to 1,000 samples, lost samples whenever its thread was
  late by a few tens of milliseconds.
- The quality evidence is re-pinned from Staging run 46365195762 (T0.2):
  combined line coverage 82.17% and branch coverage 62.16%, libraries
  91.92%, applications 60.77%, tools 92.29%. The combined floor rises to the
  G2 minimum of 82%, and the scope and unit floors to the measured values.
- `FwdProjectToSurface` normalises the triangle normals it derives when a
  surface has none, so closest-point distances are no longer scaled by twice
  the triangle area; `FwdSourceSpaces::operator[]` returns the last source
  space with a warning for a negative index instead of reading outside the
  list; `InvRawInfo::load` reports "No raw data in this file." instead of
  crashing on a file without a raw or MaxShield block.
- Class names are checked in CI: every name is defined once across the SDK and carries no library abbreviation (`check_duplicate_symbols.py --classes`, D30), and `audit_reachability.py` reports library classes that no tool, application or example reaches (D31); both hold a ratchet list that the renames of T13.8 and T13.10 shrink.
- The coverage gate also holds every library, application, MNE Scan plugin
  and tool to a floor of its own (`unit_floors` in `coverage_policy.json`,
  whole percents seeded from the last coverage run); a unit without a floor
  must reach the G2 minimum of its scope (`scope_minimums`: libraries 80%,
  applications 60%, plugins 50%, tools 80%). `check_coverage_gate.py
  --update-floors` raises floors and never lowers them.
- `scripts/quality/check_dead_code.py` counts TODO/FIXME/HACK markers and
  commented-out code per library and area; the Quality job fails when a count
  rises above its ceiling in `dead_code_policy.json` (today 76 markers and 961
  commented-out lines, down from 114 and about 2,170 on 8 Nov 2026), and
  `--update` lowers the ceilings after a clean-up.
- `scripts/quality/check_headers.py` checks that each library's access header
  `<mne/<lib>/<lib>.h>` includes every header the library installs and no
  private one (enforced for acq, connectivity, fiff, fwd, lsl and mne; the
  others are reported until T13.2), that no library includes another
  library's access header, and caps cross-library include style and relative
  `../` includes per library so they can only fall (`header_policy.json`).
  `--fix` regenerates the enforced access headers.
- `dependency_policy.json` describes the 27 libraries of the 3.0 layout with
  their levels and the 2.x libraries they are made of; `audit_dependencies.py
  --check` fails when a library maps to no 3.0 library, a merge adds anything
  other than the foundation dependencies it lists (`base`, `math`,
  `network`, `python`), or a dependency does not point to a lower level.
- Packages and the Qt builds leave out Qt Svg: the deploy scripts drop the
  svg image format and icon engine plugins (and with them QtSvg), and the Qt
  configure steps skip `qtsvg`. MNE-CPP writes SVG with its own writer and
  uses no SVG icons.
- The SOUP inventory lists the Qt modules the libraries, applications and
  tools request (also as sub-components in the CycloneDX SBOM) and the system
  `curl` program that MNE Analyze Studio's assistant runs.
- The GPU views run without Qt Widgets in their core: `viz::qt::ChannelRhiRenderer`
  holds the state, input handling and QRhi rendering of the raw-data trace
  view, and `disp3D::BrainViewCore` those of the 3-D brain view. Each has two
  hosts: the existing `ChannelRhiView` and `BrainView` (still `QRhiWidget`s,
  same API) and the new `QWindow` hosts `ChannelWindow` and `BrainWindow`,
  which create their own QRhi and swap chain (embed them with
  `QWidget::createWindowContainer()`). The crosshair, scalebars and ruler of
  the trace view and the FPS, info and viewport labels and separators of the
  brain view are drawn in the GPU pass instead of by child widgets.
  `LiveMarker` moved to `viz/backends/qt/3d/view/brainviewcore.h`.
- `audit_qt_modules.py --check` keeps the rendering code of `mne_viz_qt` and
  `mne_viz_qt` free of Qt Widgets: the colour maps, scene painter, SVG writer,
  item models, `ChannelRhiRenderer`, `BrainViewCore` and the `QWindow` hosts
  (`widgets_free` in `scripts/quality/qt_usage_policy.json`).
- The sensor-layout views of `mne_viz_qt` no longer use `QGraphicsView`:
  `mne::viz::SensorLayout` (sensors as labelled dots, with click and
  rubber-band selection as in a `QGraphicsScene`) and
  `mne::viz::AverageLayout` (an `AverageTile` per channel at its layout
  position) are the Qt-free models; `viz::qt::SceneViewport` shows such a model
  with wheel and pinch zoom, right-button panning, a rubber band and
  double-click fitting, and keeps it fitted until the user zooms or pans.
  `ChannelSelectionView` picks sensors in a `SensorLayoutWidget`,
  `AverageLayoutView` and mne_browse's average window draw an
  `AverageLayoutWidget`, and their SVG export writes vector graphics.
  Breaking: `ChannelSelectionView::selectionChanged()` and
  `AverageLayoutView::channelSelectionManagerChanged()` take a
  `SelectionItem` instead of a list of `QGraphicsItem`; `SelectionItem` moved
  to `viz/backends/qt/viewers/helpers/selectionitem.h` and copies all its fields;
  `LayoutScene`, `SelectionScene`, `SelectionSceneItem`, `AverageScene` and
  `AverageSceneItem` are removed (mne_browse keeps a private `LayoutScene`
  for its butterfly plot). Highlighted sensors now show an orange ring.
- `mne::viz::FilterResponsePlot` draws the magnitude response of a filter
  in dB with its cut-off frequencies; the new `viz::qt::FilterPlot` widget shows
  it, and `FilterDesignView` uses that widget instead of a `QGraphicsView`.
  Its plot export writes vector SVG. Removed: `FilterPlotScene` and
  `FilterDesignView::resizeEvent()`.
- `mne::viz::TraceView` (`viz/views/trace_view.h`) holds the viewport and
  interaction state of the raw-data trace view without a GUI toolkit: scroll
  position, zoom, file bounds and clamping, the channel window, wheel zoom and
  scrolling, drag scrolling with inertia, the ruler with its axis snapping,
  annotation range selection and boundary resizing, and the crosshair. Input
  arrives as toolkit-neutral `PointerEvent` and `WheelEvent`
  (`viz/views/input_event.h`) with timestamps; what the host has to do (animate a
  scroll or zoom, change the cursor, redraw, report clicks and edits) comes
  back through callbacks. `draw_overlays()` draws the crosshair, scalebars,
  ruler and annotation selection into a `Canvas`. `viz::qt::ChannelRhiRenderer`
  delegates to it and paints the overlays with `paintScene()`; its API and
  signals are unchanged. `test_viz_trace_view` tests it without Qt, with
  golden SVG files of the overlays. The Qt usage ceiling of `disp` drops
  accordingly (tokens 4885 to 4680).
- The rest of the trace view's logic moved to `mne_viz` as well:
  `decimate_trace()` (the min/max decimation and detrending that
  `ChannelDataModel::decimatedVertices()` now calls), `visible_channels()`,
  and `TraceGeometry` (`viz/views/trace_geometry.h`), which streams the trace
  vertices over the prefetch window and lists the traces of a frame with
  their shader parameters (`TraceUniforms`, the 52-byte uniform block of the
  trace shader). `TraceSource` (now `viz/views/trace_source.h`) supplies colours,
  bad flags and vertices, and computes the butterfly lanes by default.
  `TraceMarkers` draws the annotation, event and epoch overlay into a
  `Canvas`; `draw_trace_figure()` draws the whole view as a display list.
  `ViewAnimator` runs the scroll, inertial and zoom animations (cubic
  ease-out) over explicit timestamps. `viz::qt::ChannelRhiRenderer` only uploads
  vertices and uniforms, paints the display lists into its textures and
  `renderToImage()` result, and ticks the animator per frame and on a timer
  instead of using `QPropertyAnimation`; its API and signals are unchanged.
  The dotted guide lines of `renderToImage()` use the scene's dot pattern.
- The trace view no longer refetches all trace vertices on every scroll step:
  the refetch margin equalled the prefetch, so any scroll left it. It now
  refetches once half of the prefetch on a side is used up, and never on a
  side where the fetched window already ends with the data.
- `mne_viz` describes GPU frames without a graphics API (`viz/gpu/gpu_frame.h`):
  a view keeps its vertex and index buffers, textures (RGBA pixels or a
  `DisplayList` the backend rasterizes) and pipelines (shader id, vertex
  layout, topology, blending, culling, depth state) in `GpuResources` with
  per-resource revisions, and builds one `GpuFrame` per frame from passes and
  draws (uniform blocks in std140 layout, textures, viewport, scissor,
  instancing). `SoftwareRenderer` (`viz/gpu/software_renderer.h`) executes
  frames on the CPU into an RGBA `Image`: clipped, perspective-correct
  triangles with depth testing, culling and blending, one-pixel lines and
  points, and C++ counterparts of the shaders (`channeldata` and `overlay` of
  the trace view so far). `to_rgba_image()` rasterizes a figure with its
  opacity. `TraceFrameBuilder` (`viz/gpu/trace_frame.h`) describes the frames
  of the trace view: traces, the marker overlay with the per-second bands
  and the crosshair, scalebar, ruler and selection overlay.
  `test_viz_gpu_frame` tests the software backend; `test_viz_trace_view`
  renders a trace view headless against a golden PNG.
- `viz::qt::RhiFrameRenderer` (`viz/backends/qt/plots/helpers/rhiframerenderer.h`) is the
  QRhi backend of the GPU frame description: one QRhi buffer, texture and
  pipeline per resource handle, uploads of what changed, the uniform blocks
  of all draws in one dynamic buffer, shaders as precompiled `.qsb` files
  found by id, figure textures painted with `QPainter`. `checkShaders()`
  compares a frame with the reflection of its shaders (uniform block sizes,
  samplers, vertex inputs). `ChannelRhiRenderer` renders the frames of
  `viz::TraceFrameBuilder` through it instead of its own QRhi code; its API
  is unchanged except that `hudImage()` returns the image by value.
- `viz::BrainFrameBuilder` (`viz/gpu/brain_frame.h`) describes frames of the
  3-D brain view as `GpuFrame`: surfaces with the standard, holographic
  (back faces, then front faces), anatomical, x-ray and normals shaders,
  instanced dipole and electrode glyphs, and a screen overlay, pane by pane;
  mesh streams are uploaded only when their generation changes. The software
  backend gains C++ counterparts of these disp3D shaders, so the brain view
  renders headless (`test_viz_brain_view` compares a golden PNG), and
  `test_viz_qt_brain_window` checks the frames against the reflection of the
  `.qsb` shaders.
- `viz::BrainFrameBuilder` also draws MRI slices, the video disk and video
  decals on surfaces (flat or following a depth frame) from `viz::Image`
  textures that are uploaded only when their revision changes; textures can
  request mipmaps (`GpuTexture::mipmaps`), which `RhiFrameRenderer` generates.
  The software backend renders slices, the video disk and flat decals.
- `viz::BrainFrameComposer` (`viz/brain/brainframecomposer.h`) turns the
  brain view's scene (surfaces, glyphs, MRI slices, video overlay, pointer)
  and its panes into `GpuFrame`s with the drawing order and shaders of the
  view, so every backend renders the same frames; `test_viz_brain_view`
  renders a two-pane scene headless against a golden PNG.
  `BrainFrameBuilder::draw_video_billboard()` takes the key of the texture
  the disks of all panes share.
- The 3-D brain view (`BrainViewCore`, hence `BrainView` and `BrainWindow`)
  renders through `viz::BrainFrameComposer` and `RhiFrameRenderer`: one
  frame description for the QRhi and the software backend, slice and video
  pixels are converted only when they change, and the overlay is uploaded
  only when its labels change. `BrainFrameBuilder::redraw_overlay()` and
  `BrainFrameComposer::redraw_overlay()` draw an unchanged overlay again.
  `BrainRenderer` is no longer used by the view and is deprecated; it will be
  removed in a later release.
- Tool panels become toolkit-free: `viz::Panel` (`viz/panels/panel.h`) holds
  a tool's state, rules and `SettingsForm`, its GUI and processing modes and
  its persistence through a `viz::SettingsStore`; each backend shows every
  panel with one generic host (`viz::qt::PanelWidget` for Qt) instead of a
  hand-written view per tool, so the tools look alike in every backend. The
  generic Qt building blocks move to `viz/backends/qt/kit/` (`SettingsPanel`,
  `PanelWidget`). `CompensatorView` and `ProjectorsView` are replaced by
  `viz::CompensatorPanel` and `viz::ProjectorsPanel` (their settings are
  stored under new keys), and `FwdSettingsView` by `viz::ForwardPanel`.
  `SettingsForm` gains read-only Info fields with a tone, Directory and Color
  fields, `add_path()` and `remove()`; `SettingsPanel` rebuilds its rows when
  fields are added or removed.
- `viz::FormView` (`viz/panels/form_view.h`) lays out, draws and edits any
  `SettingsForm` without a toolkit (check boxes, steppers, choice cyclers,
  text fields, buttons, toned status texts, scrolling), styled by
  `viz::Theme` (`viz/figures/theme.h`, light and dark). Any backend that hosts
  a `SurfaceClient` shows every panel through it: `ex_scene_sdl --panel`
  shows the projector or compensator panel in an SDL window, and `SdlHost`
  now passes typed text to its client. `test_viz_form_view` drives the view
  with synthetic input and compares a golden PNG.
- Text without Qt is drawn with real typefaces: mne_viz bundles the
  unmodified Source Sans 3 (Regular, Semibold) and Source Code Pro (SIL OFL
  1.1, `resources/fonts`) and renders them with its own TrueType reader
  (`viz::FontFace`: outlines, cmap, GPOS and `kern` kerning, collections),
  `viz::FontLibrary` (bundled faces, installed fonts as fallback for missing
  glyphs, `viz::SystemFonts`) and `viz::FontTextMetrics`. The software
  renderer, `SdlHost` and `mne_render --fonts` use them; `RasterOptions` and
  `SoftwareRenderer` keep the bitmap font unless fonts are set. Vertically
  centred text has its capitals centred (`FontFace::cap_height()`,
  `TextMetrics::cap_height()`), so labels in Source Sans 3 and values in
  Source Code Pro line up instead of sitting up to a pixel apart.
- A clinical look for panels: `viz::Theme` gets calm neutrals with one blue
  accent, hairline borders, check boxes, status chips and Source Sans 3;
  `FormView` draws it, and the Qt kit applies the same theme
  (`viz::qt::applyTheme()`, `PanelWidget::setTheme()`, the bundled fonts
  registered with Qt), with labels left and editors right-aligned in
  `SettingsPanel`.
- Interactive figures without a toolkit: `viz::SceneFigure`
  (`viz/figures/scene_figure.h`) is the contract of a figure (bounds,
  drawing, presses, hovers, double clicks and rubber bands in scene
  coordinates), and `viz::FigureView` (`viz/panels/figure_view.h`) fits,
  zooms, pans and scrolls any figure for any host, as a `SurfaceClient` or
  inside a widget. `viz::qt::SceneViewport` moves to
  `viz/backends/qt/kit/sceneviewport.h` and hosts any figure through it;
  `SensorLayoutWidget` and `AverageLayoutWidget` are replaced by
  `viz::SensorLayoutFigure` and `viz::AverageLayoutFigure`. Panels may have a
  figure, which `PanelWidget` shows below the form. `AverageLayoutView` is
  replaced by `viz::AverageLayoutPanel`, fed by
  `EvokedSetModel::evokedAverages()` and `SelectionItem::averageChannels()`,
  in mne_scan and mne_analyze; `ex_scene_sdl --panel average` shows it in an
  SDL window. The channel scales move to `viz::default_channel_scale()` and
  `viz::channel_scale()` (`viz/figures/channel_scale.h`).
  `test_viz_figure_view` drives the view with synthetic input and compares
  golden PNGs.
- `SpectrumView` with `FrequencySpectrumModel` and `FrequencySpectrumDelegate`
  is replaced by `viz::SpectrumPanel` and its `viz::SpectrumFigure`
  (`viz/figures/spectrum_figure.h`): one row per channel scrolled by the
  host, the bin under the pointer read out, a double click freezing the
  spectra. mne_scan's spectrum display uses it; `ex_scene_sdl --panel
  spectrum` shows it in an SDL window. The read-out names the frequency where
  the axis places the bin, and the grid labels the frequencies of the lines
  instead of their normalised positions.
- Item lists without a toolkit: `viz::ItemList` (`viz/models/item_list.h`)
  holds a list's items, its single or multiple selection and whether Delete
  removes items. Panels add lists in custom fields (`Panel::add_list()`);
  `PanelWidget` shows them as `viz::qt::ItemListView`, and `FormView` draws
  them as list boxes (click, Ctrl+click, wheel, arrow keys, Delete). Path
  fields can ask where to save (`SettingField::save_path`).
  `ChannelSelectionView` is replaced by `viz::ChannelSelectionPanel` in
  mne_browse, mne_scan and mne_analyze: layout and group files, the groups,
  their channels and the picked channels as lists, and the sensor layout as
  its figure; the layout and group files keep their settings keys.
  `ChannelInfoModel::table()`, `sharedTable()` and `setLayout()` and
  `SelectionItem::fromSensors()` connect it to the Qt models;
  `ex_scene_sdl --panel channels` shows it in an SDL window.
- More mne_scan settings are toolkit-free panels: `viz::CovariancePanel`,
  `viz::SpharaPanel`, `viz::MinimumNormPanel`, `viz::ConnectivityPanel` and
  `viz::TimeFrequencyPanel` replace `CovarianceSettingsView`,
  `SpharaSettingsView`, `MinimumNormSettingsView`,
  `ConnectivitySettingsView` and `TfSettingsView` and keep their settings
  keys. The plugins and the connectivity examples host them in
  `PanelWidget`s and get callbacks instead of signals.
  `SpectrumSettingsView` and the F12 action of the spectrum display are gone:
  `viz::SpectrumPanel` shows the frequency band as sliders above the spectra
  (`set_boundaries()`, `set_bounds_callback()`, `lower_bound()`,
  `upper_bound()`).
- The trigger detection, artifact rejection and averaging settings are
  toolkit-free panels too: `viz::TriggerDetectionPanel`, `viz::ArtifactPanel`
  and `viz::AveragingPanel` replace `TriggerDetectionView`,
  `ArtifactSettingsView` and `AveragingSettingsView` in mne_scan and
  mne_analyze and keep their settings keys. Trigger colours are edited in a
  colour field and stored as text per trigger type; colours stored by the old
  view are not read. The detected trials of the averaging panel are a list.
- Filter settings and design are toolkit-free panels: `viz::FilterSettingsPanel`
  and `viz::FilterDesignPanel` replace `FilterSettingsView` and
  `FilterDesignView` and keep their settings keys. The design panel plots the
  kernel's magnitude response in a `viz::FilterResponseFigure`, writes the
  coefficients and the plot (SVG or PNG) to files, loads filter files and
  offers the filter type (low-pass, high-pass, band-pass, notch). The
  mne_analyze filtering and mne_scan noise reduction plugins host the panels
  and open the design in a window of its own. `mne_viz` links `mne_dsp`.
- The recording, HPI, co-registration and dipole fit settings are toolkit-free
  panels: `viz::ProjectPanel`, `viz::HpiPanel`, `viz::CoregistrationPanel` and
  `viz::DipoleFitPanel` replace `ProjectSettingsView`, `HpiSettingsView`,
  `CoregSettingsView` and `DipoleFitView` in the mne_scan writetofile and hpi
  and the mne_analyze coregistration and dipolefit plugins. The HPI settings
  keep their keys; coil frequencies are typed as a list ("none" for a coil
  without one) and the fit results are a list. File choices are path fields.
- The display settings of mne_scan, mne_analyze and mne_browse are toolkit-free
  panels: `viz::ScalingPanel`, `viz::ModalitySelectionPanel`,
  `viz::AverageSelectionPanel`, `viz::ApplyToPanel` and `viz::RawViewPanel`
  replace `ScalingView`, `ModalitySelectionView`, `AverageSelectionView`,
  `ApplyToView` and `FiffRawViewSettings` and keep their settings keys.
  Scales show in readable units (pT, fT/cm, µV, mV) in spin boxes.
  `qt::getScalingValue()` and `qt::getDefaultScalingValue()` are gone; use
  `viz::channel_scale()` and `viz::default_channel_scale()`.
  `SettingsStore::child_keys()` lists the keys of a group;
  `viz::parse_setting_color()` and `viz::setting_color()` convert colour field
  values.
- `mne::RtRawDisplay` also writes the filter output and applies SPHARA directly
  in the wrapping display buffer of the real-time raw view, so
  `RtFiffRawViewModel` only manages the Qt model and the sweep; the display
  pre-processing of the viewers is Qt-free. `test_dsp_display_preprocessing`
  runs the former model code next to `DisplayCorrection` and `RtRawDisplay`
  and checks identical output.
- The 3D view controls are a toolkit-free panel: `viz::Control3DPanel`
  replaces `Control3DView` with the view options (full screen, rotation,
  coordinate axis, single or multiple views, scene colour, screenshot) and the
  light options (colour, intensity). The mne_analyze control manager hosts it
  with the tree of the loaded 3D data in a custom field; the mne_scan 3D
  display uses it for screenshots and single or multiple views.
- Panels get tree lists: `viz::ItemTree` is a toolkit-free tree model
  (nodes, expansion, selection), added with `Panel::add_tree()` and shown by
  `viz::qt::ItemTreeView` in Qt and by `FormView` without a toolkit (indented
  rows with expand and collapse markers, clicks, double clicks and arrow
  keys). `viz::BidsPanel` replaces `BidsView` in the mne_analyze data manager:
  it browses a `BidsTree` and adds subjects and sessions, renames, moves and
  removes nodes through panel actions instead of a context menu.
- The butterfly plot is a toolkit-free panel: `viz::ButterflyPanel` with its
  `viz::ButterflyFigure` replaces `ButterflyView` and keeps its id. It draws
  the selected channels of the shown modalities with their active, coloured
  averages, the stimulus line, the baseline and the time axis, in
  configurable background and foreground colours (`ButterflyPlot::
  set_foreground()`). mne_scan's evoked display and mne_analyze's averaging
  plugin host it in a `PanelWidget`, freeze on double click through a
  callback and export screenshots from the figure's picture as SVG or PNG.
  `EvokedSetModel::butterflyTiming()` gives the figure its time axis.
- The raw data browser is toolkit-free: `viz::TraceBrowserClient` draws the
  traces with the channel labels (type colours, bad channels, drag to reorder,
  tooltips, butterfly lanes), the time ruler (seconds, clock or sample labels,
  event chips, reference marks), the overview bar and the scroll bars into one
  GPU frame for any backend; its parts (`TraceBrowserLayout`,
  `TraceScrollBar`, the ruler ticks, `TraceChannelOrder`) are tested on their
  own. `qt::SurfaceView` hosts any `viz::SurfaceClient` in Qt, and
  `ex_scene_sdl --browser` shows the browser in SDL3 without Qt.
- `ChannelDataView` and its Qt helpers `ChannelRhiView`, `ChannelRhiRenderer`,
  `ChannelWindow`, `ChannelLabelPanel` and `OverviewBarWidget` are removed:
  mne_browse, `mne_acq view` and `ex_acq_devices` show a
  `viz::TraceBrowserClient` in a `qt::SurfaceView` on the `TraceBuffer` of
  `ChannelDataModel`. Keyboard shortcuts, label clicks that mark channels bad,
  the ruler's marker menu and mne_browse's `DataWindow/…` window size, zoom and
  colour settings keep working; `mne_acq view --screenshot` renders on the CPU,
  so it also works offscreen.
- The mne_scan real-time raw view is toolkit-free: `viz::RtRawBrowser` shows a
  `viz::SweepTraceSource` (projection, compensation, SPHARA and filtering
  through `mne::RtRawDisplay`, trigger flanks, freezing, per-type scaling and
  bad marking) in a `TraceBrowserClient` hosted by `qt::SurfaceView`, and
  replaces `RtFiffRawView`, `RtFiffRawViewModel` and `RtFiffRawViewDelegate`.
  The sweep cursor, freezing by double click, trigger lines in the
  TriggerDetectionPanel colours, channel selection, time spacers, colours,
  zoom, window size and PNG/SVG screenshots keep working. `TraceBrowserClient`
  gains a locked time axis, a sweep cursor, time spacers and a trace
  double-click callback. Channel labels now show, an empty channel selection
  shows all channels, and the view's context menu and threshold line are gone.
- `ChannelRhiRenderer` hosts a `viz::TraceViewClient`, the same trace view
  client the SDL example runs, instead of wiring its own view, animator,
  markers and frame builder; its host becomes the client's `viz::Surface`.
  Its API is unchanged.
- The tests of `mne_viz` are named `test_viz_*` and those of `mne_viz_qt`
  `test_viz_qt_*` (formerly `test_scene_*`, `test_viewmodels`, `test_disp_*`
  and `test_disp3d_*`).
- New tool `mne_render` renders raw data traces (PNG through the trace view's
  GPU frames, or SVG) or a FreeSurfer surface with a source estimate (PNG)
  headless, without Qt, a window system or a GPU, on the software backend of
  `mne_viz`; `--autoscale` scales channel types to their signals.
- Every new example comes with a figure (T8.6): the example template in
  `resources/wizards/mnecpp/example` is a CMake project whose Qt-free
  `main.cpp` computes a result from data and saves it as a captioned figure
  with `viz::FigureWriter`, and the new guide *Writing an Example* covers
  where examples live, the file comment the gallery page is built from, the
  G11 figure rules, `run_examples.py --check`, the figure ratchet and the
  registry entries. `test_example_template` keeps the template free of qmake
  files and placeholders and checks that it writes a figure.
- The remaining 28 console-only examples publish figures of what they
  compute (T8.4 batch 2), with estimate and ground truth together where one
  exists: forward and inverse (sensitivity maps, dipole fields as TopoMaps,
  sphere vs BEM, dSPM, LCMV and RAP-MUSIC on the cortex, dipole and HPI coil
  fits, head positions against MaxFilter, ICP convergence, source-space
  filtering, parcel clusters), `ex_cancel_noise` (CTF compensation),
  `ex_mri` (orthogonal slices), `ex_warp`, `ex_bids` (BrainVision and EDF
  round trips), `ex_decoding` (CSP/SPoC patterns, ICA labels, SSD),
  `ex_math`, `ex_ml` (ONNX output against the reference), `ex_mna`,
  `ex_sts_statistics` (cluster map), the acquisition examples
  (`ex_acq_devices` records a short `synthetic://` session instead of
  opening its window when figures are requested), `ex_base`, `ex_channels`,
  `ex_com`, `ex_pybridge` and `ex_report` (its evoked figure is a
  `viz::LineChart` embedded as SVG). Only `ex_scene_sdl`, an SDL3 window,
  remains without a figure; options added for the figures: `--maxfilter`
  (`ex_hpiFit`), `--ctf` (`ex_cancel_noise`).
- The 3-D examples that ended in an interactive view publish figures, and
  the gallery runs every example except `ex_scene_sdl` (T8.5): the
  minimum-norm examples show the estimate at its peak on the cortex and the
  peak time course, the RAP-MUSIC examples the localized dipole pairs on each
  hemisphere (and the pair correlation per window), `ex_connectivity` and
  `ex_connectivity_comparison` the network over the cortex and the matrix per
  metric, `ex_coreg` the digitizer points on the scalp after the fiducial
  alignment and after ICP, `ex_read_fwd_disp_3D` and `ex_fs` the
  parcellation, `ex_disp3d_scene` the interpolated grid, a picked sEEG contact
  and an MRI slice, `ex_ieeg` a lead with painted values and bipolar traces,
  `ex_interpolation` the evoked magnetometer field on the head surface, and
  `ex_lsl` published against received samples over loopback.
  `ex_connectivity_performance` runs a short sweep by default (`--full` for
  the original one) and `ex_connectivity_comparison` computes only the
  frequency bins it uses (seconds instead of about 10 minutes). Fixed along
  the way: epoch times relative to the event and a pre-stimulus baseline in
  the raw inverse examples, the `doMovie` option of
  `ex_clustered_inverse_pwl_rap_music_raw`, the forward solution restricted to
  the channels read in the ROI and single-trial RAP-MUSIC examples, and the
  sensors of `ex_interpolation` moved into MRI coordinates (`--trans`). 29 of
  82 examples remain without a figure.
- Fourteen more examples publish figures of what they compute, through the
  Qt-free `viz::FigureWriter` (T8.4, first batch): `ex_dsp_analysis` (Welch
  peaks, envelope correlation), `ex_dsp_artifacts` (planted defects, detected
  spans, repaired EEG), `ex_dsp_maxwell` (raw before and after SSS against the
  true dipole, bad-channel scores), `ex_dsp_preprocessing` (ICA, epochs and
  xDAWN against the planted ground truth), `ex_dsp_rt` (running average,
  noise spectrum), `ex_filtering` (band-passed raw, filter response),
  `ex_make_layout` (the projected layout), `ex_fiff_api` (sensors and
  digitizer points in head coordinates, 3-D), `ex_fiff_io` and
  `ex_read_write_raw` (source and copy), `ex_fiff_sniffer` (both byte
  orders), `ex_fiff_structure` (fixed-length epochs, CTF compensation),
  `ex_find_evoked` (a butterfly per condition) and `ex_evoked_grad_amp`
  (gradiometer amplitude topomap at the peak, matching MNE-Python). 49 of 82
  examples remain without a figure. `ex_fiff_io` writes its copy to a
  temporary directory instead of a missing `sample_write/`.
- Headless figures for examples, 3-D scenes included: `viz::FigureWriter`
  writes the figures of examples and tools as captioned PNG files to
  `MNE_CPP_FIGURE_DIR` without Qt, numbered `NN_<name>.png` per process with
  the caption in the PNG's `Description` chunk; `viz::qt::FigureExporter`
  writes through it, so Qt and Qt-free figures share one order.
  `viz::BrainSnapshot` renders a brain scene (cortical surfaces with source
  estimates, BEM, sensors, digitizers, electrodes, dipoles, MRI slices) on the
  CPU through `BrainFrameComposer` and `SoftwareRenderer`, without a window
  system or GPU. `RasterImage` writes and reads PNG text chunks (`PngText`,
  `png_text()`). `ex_scene` writes a line chart, a topomap and a brain
  snapshot, and `ex_fs_surface` writes its pial, inflated and white surfaces
  instead of opening the 3-D view when figures are requested.
- New figure `viz::TopoMapFigure`, the counterpart of `mne.viz.plot_topomap`:
  sensor values of a `SensorLayout` interpolated over the head, with contour
  lines at round values, head, nose and ears, sensor markers (bad ones red)
  and a colour bar, drawn headless like every `SceneFigure`. The field comes
  from `viz::TopoInterpolator`, which reproduces MNE's interpolation: the
  extra points of its "head", "local" and "box" extrapolation with the
  "mean" border, the Delaunay triangulation and SciPy's Clough-Tocher,
  linear or nearest interpolation. `test_viz_topomap_python` compares it
  with MNE-Python 1.11 on a fixed grid (largest difference 1e-12 of the
  range).
- `mne_viz` sits in its own "visualization" layer above the data and
  processing libraries, like MNE-Python's `mne.viz`, so the content of the
  brain view can move out of the Qt backend into `viz/brain/`. First moved:
  `GeometryInfo` (surface-constrained distances) and `Interpolation`
  (sensor-to-surface interpolation matrices), from
  `viz/backends/qt/3d/helpers/` to `viz/brain/` (`mne::viz`).
- `BrainSurface`, `MeshFactory` and the render types (`rendertypes.h`) moved
  to `viz/brain/` and no longer use Qt: positions, normals and transforms are
  `Eigen::Vector3f`/`Eigen::Matrix4f`, colours are `viz::Color`. Qt code
  converts with the public `viz/backends/qt/qtconversions.h` (`toEigen`,
  `toQVector3D`, `toQMatrix`, `toColor`, `toQColor`).
- The instanced glyphs of the brain view, `DipoleObject`, `ElectrodeObject`,
  `NetworkObject` and `PolylineObject`, moved to `viz/brain/` without Qt
  (Eigen positions and transforms, `viz::Color`); `viz/brain/instancing.h`
  builds their model matrices, and `viz::color_from_hsl` and `viz::darker`
  join the colour maps in `viz/figures/colormap.h`.
- Real-time sensor streaming draws its default "MNE" colour map as MNE's
  diverging field map, as the static field map does, instead of Jet: the map
  is now `viz::Colormap::Mne` ("MNE" in `viz::map_color`), and
  `mneAnalyzeColor` uses it.
- Views persist their state through `viz::SettingsStore`
  (`viz/host/settings_store.h`): typed reads of key/value pairs from any
  storage, with `MemorySettingsStore` in memory and `qt::QtSettingsStore` on a
  `QSettings`. The per-pane state of the brain view, `SubView` and
  `ViewVisibilityProfile`, moved to `viz/brain/viewstate.h` and loads and
  saves through it; `perspectivePresetRotation`/`multiViewPresetOffset`
  return `Eigen::Quaternionf` and `mneAnalyzeColor` a `viz::Color`.
- `SourceEstimateOverlay` (source estimates coloured onto the cortex) and
  `SensorFieldMapper` (MEG/EEG field maps and contours on the helmet and head)
  moved to `viz/brain/` without Qt; `mne_viz` links `mne_fwd` for the field
  mapping.
- The surface-key constants of the brain view moved to `viz/brain/surfacekeys.h`
  (namespace `mne::viz::surface_keys`); its Qt matrix helper
  `toQMatrix4x4` is gone, use `qt::toQMatrix` from `qtconversions.h`.
- `DataLoader` moved to `viz/brain/` without Qt: `loadSensors` returns the
  MEG gradiometers, magnetometers and EEG electrodes as
  `DataLoader::SensorPlacement` (name, position, coil orientation in head
  coordinates) instead of Qt tree items, which `BrainView` now builds, and
  `loadHelmetSurface` takes an `Eigen::Matrix4f`.
- The real-time workers of the brain view (`RtSensorDataWorker`,
  `RtSensorInterpolationMatWorker`, `RtSourceDataWorker`,
  `RtSourceInterpolationMatWorker`, `StcLoadingWorker`) and `PeriodicTask`
  moved to `viz/brain/realtime/` and are no longer `QObject`s: their results
  go to `std::function` callbacks (`setNewRtSensorColorsCallback`, ...) on the
  thread that produced them. The Qt controllers own them and re-emit the
  results as signals on their own thread.
- The real-time controllers have Qt-free cores, `viz::RtSensorStream` and
  `viz::RtSourceStream` (`viz/brain/realtime/`): they own the workers and
  threads and report results to callbacks. `qt::RtSensorDataController` and
  `qt::RtSourceDataController` derive from them, keep their API, and emit the
  results as signals on their own thread.
- Background work of the brain view reaches its owner through a
  `viz::Dispatcher` (`viz/host/dispatcher.h`) that the host provides:
  `qt::queuedDispatcher(QObject*)` posts to a Qt event loop,
  `viz::immediate_dispatcher()` runs tasks at once. With it,
  `viz::SourceEstimateSession` (loading, time navigation and streaming of
  `.stc` files) and `viz::SensorStreamSession` (streaming a sensor field map)
  are Qt-free; `qt::SourceEstimateManager` and `qt::RtSensorStreamManager`
  derive from them, keep their API and emit their signals.
- The state of a multimodal scene is Qt-free: `viz::SceneState`
  (`viz/brain/scenestate.h`) holds the layer stack (`SceneLayer`,
  `SceneLayerKind`), the shared time, overlay thresholds and the last pick,
  and reports changes to callbacks; `qt::MultimodalScene` derives from it and
  emits them as signals. `worldBounds` and the bounds functions use
  `Eigen::Vector3f`. `PickResult` (`viz/brain/pickresult.h`) holds
  `Eigen::Vector3f` positions, `std::string` labels and ids, a
  `std::int64_t` object id and `std::map<std::string, std::string>` extras
  instead of Qt types.
- Views run in any backend through `viz/host/surface.h`: a backend implements
  `viz::Surface` (redraw requests, clock, pointer shape) and drives a
  `viz::SurfaceClient` (resize, pointer, wheel and key events, animation
  ticks, GPU frames). `viz::TraceViewClient` (`viz/host/trace_view_client.h`)
  is the trace view as such a client, with its animator, markers, style and
  frame builder wired once.
- New backend `mne_viz_sdl` (`viz/backends/sdl`, `-DBUILD_VIZ_SDL=ON`, needs
  SDL3): `viz::sdl::SdlHost` shows any `SurfaceClient` in an SDL3 window,
  translates SDL input to `mne_viz` input events and draws the frames with the
  software renderer, without Qt or a GPU. Example `ex_scene_sdl` streams a
  synthetic recording into a `TraceViewClient` hosted by it; the Qt-free CI
  job builds and runs it on macOS (SDL's dummy video driver).
- Settings panels are described without a GUI toolkit: `viz::SettingsForm`
  (`viz/forms/settings_form.h`) lists the fields of a panel (bool, int and double
  with range, step, unit and spin box or slider, choice, text, file path,
  action button, or a host-provided custom widget), their groups, and
  enabled/visible conditions, keeps the values valid and tells listeners
  about changes. `viz::qt::SettingsPanel` builds the Qt Widgets of any form and
  persists its values in `QSettings`, so another toolkit needs one builder
  instead of a hand-written view per panel. Flags (`add_flag()`) hold host
  modes that conditions refer to without being shown or stored, fields can
  opt out of persistence, and group boxes hide while none of their fields
  shows. `CovarianceSettingsView`, `SpectrumSettingsView`,
  `AveragingSettingsView`, `FilterSettingsView`, `ArtifactSettingsView` and
  `TfSettingsView` are built from forms; their APIs, signals and `QSettings`
  keys are unchanged and three `.ui` files are gone. The Qt usage ceiling of
  `disp` drops to 4519 tokens.
- `SpharaSettingsView`, `MinimumNormSettingsView`, `ConnectivitySettingsView`
  and `TriggerDetectionView` are built from `viz::SettingsForm`s by
  `SettingsPanel` as well; their APIs, signals, `QSettings` keys and
  mode-dependent fields are unchanged and four more `.ui` files are gone. The
  widgets are named after the form keys (e.g. `triggerChannel`,
  `detectionThresholdFirst`). `FwdSettingsView` stays a `.ui` form: its
  read-only information fields, directory chooser and colored status label
  have no form counterpart. The Qt usage ceiling of `viz/backends/qt` drops
  to 5743 tokens.
- The display pre-processing of the raw and evoked viewers moved out of Qt
  into `mne_dsp`: `DisplayCorrection` (`dsp/display_correction.h`) builds and
  applies the SSP projector (bad channels zeroed) and the CTF compensator,
  and `RtRawDisplay` (`dsp/rt/rt_raw_display.h`) adds SPHARA, FIR filtering
  of a channel selection with overlap-add across blocks, and trigger
  detection for streamed blocks. `viz::qt::RtFiffRawViewModel` and
  `viz::qt::EvokedSetModel` are adapters that place the results into their
  buffers.
- `mne_viz` holds toolkit-independent view models (`models/`): `ChannelTable` (channel information table
  with layout name mapping), `SpectrumTable` (spectra, channel selection,
  frozen copy, linear or log frequency axis and band) and `BidsTree`
  (subjects, sessions, data-type folders and items with the BIDS naming
  rules). `viz::qt::ChannelInfoModel`, `viz::qt::FrequencySpectrumModel` and
  `viz::qt::BidsViewModel` adapt them to Qt item models; items of the BIDS model
  carry their tree node in `BIDS_ITEM_NODE`. The Qt usage ceiling of `disp`
  drops to 4403 tokens.
- The data behind the raw-data views moved to `mne_viz` as well.
  `TraceBuffer` (`viz/views/trace_buffer.h`) stores the samples of the trace view
  (replaced, or appended to with a capacity), resolves the channel
  descriptions a host gives (`ChannelSpec`: name, type, colour, scale keys,
  bad flag, virtual) against a scale map and a signal colour, computes the
  RMS, and is a `TraceSource` that decimates and detrends its traces; changes
  reach listeners as callbacks. `viz::qt::ChannelDataModel` wraps it, describes
  the channels of its `FiffInfo` (per-kind scales, colours and type labels)
  and turns the callbacks into its unchanged signals; its API is unchanged
  apart from the new `buffer()`, which `ChannelRhiRenderer` now reads as its
  trace source. `SweepBuffer` (`viz/views/sweep_buffer.h`) is the sweeping window
  of the real-time view: raw and filtered layers written at a wrapping write
  position, new sweeps, the last block, the frozen copy and the sample under
  a column; `viz::qt::RtFiffRawViewModel` keeps its SSP, compensator, SPHARA,
  filter and trigger processing (they need `mne_fiff` and `mne_dsp`) and
  writes into it. `reconcile_conditions()` and `pre_stimulus_samples()`
  (`viz/models/evoked_conditions.h`) do the per-condition colour and visibility
  bookkeeping and the onset search of `viz::qt::EvokedSetModel`.
  `test_viz_trace_buffer` tests them without Qt. The Qt usage ceiling of
  `disp` drops to 4529 tokens.
- The camera, input handling, pane layout and head-up display of the 3-D brain
  view moved to `mne_viz` (which now links Eigen): `OrbitCamera`
  (`viz/views/camera.h`) computes the projection, view and model matrices, the
  seven view presets and the orbit and pan of a drag; `PaneCamera` holds the
  preset, zoom, pan and rotation of a pane (`viz::qt::SubView` derives from it,
  so its `perspectiveRotation` and `QVector2D pan` are now the Eigen
  `rotation` and `pan`, and `SubView::load()` takes an `Eigen::Quaternionf`
  fallback). `ray_from_pixel()`, `intersect_ray_triangle()` and
  `intersect_ray_sphere()` (`viz/views/ray_picking.h`) do the picking maths of
  `BrainSurface`, `DipoleObject`, `ElectrodeObject` and `RayPicker`.
  `PaneLayout` (`viz/views/pane_layout.h`) lays out 1 to 4 panes with
  their separators and splitters. `BrainViewInteraction` is the input state
  machine (orbit, pan, wheel zoom per pane, pane selection, preset-menu
  clicks, splitter drags, R and S keys) with effects through callbacks, and
  `BrainViewOverlay` draws the FPS, info, region and pane-name labels and the
  separators as a display list. `viz/views/input_event.h` gains `KeyEvent` and the
  buttons held during a pointer event; `toScenePointerEvent()` and
  `toSceneWheelEvent()` (`viz/backends/qt/plots/helpers/sceneinput.h`) translate Qt
  events for the trace and brain views. `viz::qt::BrainViewCore` translates
  events, converts the matrices for its QRhi uniforms and paints the overlay
  with `paintScene()`; the APIs and signals of `BrainViewCore`, `BrainView`
  and `BrainWindow` are unchanged, and `CameraController`, `RayPicker` and
  `viz::qt::MultiViewLayout` remain as Qt-typed adapters. `test_viz_brain_view`
  tests it without Qt, with a golden SVG of the overlay. The Qt usage ceiling
  of `disp3D` drops to 1807 tokens.
- `mne::write_mat_file()` (`math/mat_file.h`) writes matrices to a MATLAB
  Level 5 MAT-file; `mne_raw2mat` and `mne_epochs2mat` use it instead of two
  copies of the writer (their files are byte-identical).
- The inverse operator's decomposition of the whitened lead field uses Eigen's
  divide-and-conquer SVD, as MNE-Python uses LAPACK's: about 2.5 times less
  CPU time for the MNE sample data, with the same source estimates to single
  precision.
- `Linalg::thin_svd()` decomposes strongly rectangular matrices on all cores
  (blocked tall-skinny QR, then a divide-and-conquer SVD of the small factor)
  and `Linalg::parallel_product()` multiplies by column blocks. The inverse
  operator uses both, reads and assembles without copying the source spaces,
  and `FiffStream` writes arrays and matrices in one call instead of one per
  value. Building the MNE sample inverse operator takes about 0.7 s instead of
  5 s, faster than MNE-Python on the same machine. The benchmark disables the
  tool's MNE-C style noise-covariance regularisation, so both compute the same
  operator.
- The BEM forward model multiplies its coil and electrode solution matrices
  with the infinite-medium potentials in one matrix-vector product instead of
  one strided dot product per sensor. The MNE sample forward solution (oct-6,
  MEG and EEG, three-layer BEM) takes 3.5 s instead of 19 s and 7 s of CPU
  time instead of 93 s; MNE-Python takes 13 s. With `--accurate`, the coil
  definitions MNE-Python uses, both agree to 2e-5; the benchmark passes it.
- Reading source spaces computes the triangle geometry and the vertex and
  triangle neighbours on all cores and moves each hemisphere into place
  instead of copying it; named matrices are transposed while they are
  widened, and the inverse operator writes its eigenleads with one copy
  instead of three. `thin_svd()` and `parallel_product()` split their work
  into a fixed number of blocks, so the result no longer depends on the
  number of cores.
- Comparing two hemispheres (`==`) turned the sparse source-space distance
  matrix into a dense np x np matrix, which for a full cortical surface does
  not fit in memory. It compares the sparse matrices.
- `FiffRawData::read_raw_segment()` skipped the buffer a segment starts in
  when the segment starts on that buffer's last sample, and returned
  uninitialised data for it.
- The command-line tools are standard C++: they parse their options with
  `mne::CommandLineParser` and use `std::filesystem`, `std::print` and
  `mne::Json` instead of Qt Core, and link only the MNE-CPP libraries they
  need. Their options, output files and exit codes are unchanged; the help
  text is laid out differently. Number output rounds halfway values away from
  zero as before. Only `mne_screenshot_regression`, which renders with
  disp3D, and the live `view` of `mne_acq` still need Qt.
- `mne_make_movie` renders its frames with `mne::RasterImage` instead of
  `QPainter` and no longer needs Qt; frames differ from before only at
  anti-aliased triangle edges and in the font of the time stamp.
- `mne_acq` is standard C++; only its `view` command, built with the display
  library, uses Qt Widgets.
- `mne_rt_server` is standard C++ on `mne_com` sockets and threads. The FIFF
  simulator is built in instead of being loaded as a Qt plugin, so the
  `mne_rt_server_plugins` folder is gone; commands and wire protocol are
  unchanged, and replies go out when a command finishes instead of on the
  next 100 ms poll.
- `mne_anonymize` is a Qt-free command-line tool; its graphical interface is
  the new application `mne_anonymize_gui`. `--no-gui` is still accepted.
  `-md`, `-mdo`, `-sb` and `-sbo` also work with a single dash, and a file
  that cannot be opened is reported instead of crashing the tool.
- A default-constructed `FiffInfo` left `proj_id` and the microseconds of
  `meas_date` uninitialised, so the raw files the converters write differed
  from run to run in `FIFF_PROJ_ID`. They start as -1 and 0.
- `mne_make_cor_set` read float (`MRI_FLOAT`) mgh voxels as 8-byte doubles
  and could not read gzipped `.mgz` volumes; it reads 4-byte floats and
  decompresses `.mgz`.
- `mne_volume_data2mri` read the values of `.w` files as 8-byte doubles; they
  are 4-byte floats, as MNE-Python reads them.
- Completing a volume source space, which has no triangles, read past the
  per-vertex triangle lists and crashed `mne_list_source_space` and
  `mne_make_uniform_stc`; the lists have one entry per vertex.
- `MNESourceSpace::filter_source_spaces()` crashed on a bounding surface
  without triangle geometry, as `mne_volume_source_space` builds it; the
  geometry is computed when missing.
- Reading a source space ignored its type, so volume and discrete source
  spaces came back as surfaces; `FIFF_MNE_SOURCE_SPACE_TYPE` is read, and a
  space without it is a surface, as in MNE-Python.
- `mne_volume_source_space` wrapped the source space in a second source-space
  block, so readers found an empty source space; it writes one block.
- Volume source spaces are written with their parent-MRI block, as
  MNE-Python writes and requires it; without an MRI it holds the grid's voxel
  transform and dimensions and an empty interpolator. MNE-Python reads the
  output of `mne_volume_source_space`, which matches MNE-C's
  `volume-7mm-src.fif` point for point.
- `mne_convert_lspcov` aborted with an uncaught exception when `--meas`
  could not be read; it reports the file and exits with 1.
- `mne_mna_bids_converter pack` built every session it scanned in a BIDS
  tree without a project sidecar but never added it to its subject, so the
  packed project was empty.
- Minimum-norm estimates on a volume source space listed every vertex
  twice, so the `.stc` written by `mne_compute_mne` could not be read back.
  `InvMinimumNorm` takes the vertices of all source spaces, and
  `InvSourceEstimate::write` refuses data whose rows do not match the vertices.
- `mne_compute_mne` names a volume estimate `<out>-vl.stc`, which MNE-Python
  reads as a `VolSourceEstimate`.
- `mne_compute_mne --pred` multiplied a forward solution with the normalised,
  orientation-combined estimate, which crashed or wrote wrong values, and
  skipped the output for measured data. It predicts the data from the inverse
  operator as MNE-C does; `--predfwd` is gone.
- Every object created with `new` has an owner: a Qt parent, an
  ownership-taking Qt call, or a `std::unique_ptr` that hands it over with
  `release()`. The maintainability audit counts raw `new`, raw `delete` and
  unowned Qt objects, and all three ceilings are 0. MNE Scan plugins offer
  their settings widgets with `AbstractPlugin::offerControlWidgets()`, which
  keeps the ones no control view adopted instead of leaking them; MNE Analyze
  plugins hand out the menus, docks and views they built the same way.
- The `USE_FFTW` option is gone. It never reached the compiler (no build
  defined `EIGEN_FFTW_DEFAULT`), so every FFT has always run on Eigen's
  built-in KISS FFT; the dead FFTW plumbing in the build is removed.
- `disp3D` uses the standard library wherever Qt is not the API it talks to.
  Data, keys, names and paths are `std::` types: `std::shared_ptr` instead of
  `QSharedPointer` (`GeometryInfo`, `Interpolation`, the source workers and
  controller, `SourceEstimateOverlay`, `StcLoadingWorker`), `std::vector`,
  `std::map`, `std::unordered_map` and `std::pair` instead of the Qt
  containers, `std::string` keys (the surface map of `BrainView`,
  `SensorFieldMapper`, `RayPicker`/`RayHit`, `SceneLayer::id`/`displayName`,
  `MultimodalScene`, `surface_keys`, colormap, shader and overlay names) and
  `std::filesystem::path` for every file `DataLoader`, `BrainView`,
  `SourceEstimateManager`, `SourceEstimateOverlay`, `BrainSurface` and
  `StcLoadingWorker` read or write; `probeEvokedSets` returns
  `std::vector<std::string>`. The signals carrying colours, keys and picks
  use the same types. Signals consumed by widgets (`stcLoadingProgress`,
  `hoveredRegionChanged`, `electrodeContactClicked`, `shaderModeChanged`),
  the tree model and `PickResult` keep `QString`. The real-time controllers
  stream on a `mne::viz::qt::PeriodicTask` (`std::jthread`) and recompute
  interpolation matrices in order on a one-thread `mne::ThreadPool` instead of
  `QThread`s; locks are `std::mutex`, timing `std::chrono`, logging
  `mne::Log`.
- `disp` uses the standard library wherever Qt is not the API it talks to.
  Scale maps are `std::map<int, float>` (`ScalingView`, `getScalingValue`,
  `ButterflyView`, `AverageLayoutView`, `RtFiffRawView`, `ChannelDataView`);
  average colours and activations, modality, projector, compensator and
  artifact-threshold maps, layout maps and stim-channel maps are `std::map`
  keyed by `std::string`; channel names and selections are
  `std::vector<std::string>` and `std::vector<int>` (`ChannelInfoModel`,
  `ChannelSelectionView`, `SelectionItem`, `ApplyToView::getSelectedViews`,
  `showSelectedChannelsOnly`, `selectRows`, `setChannelFilter`); `LinePlot`
  takes `std::vector<double>`; `ChannelDisplayInfo`, `EventMarker`,
  `AnnotationSpan` and the time-ruler marks carry `std::string` labels;
  `RtFiffRawViewModel::addData` and `RtFiffRawView::addData` take a
  `std::span<const Eigen::MatrixXd>`; detected triggers are
  `std::map<int, std::vector<std::pair<int, double>>>`; the trigger and stim
  channel names, `EvokedSetModel::getBaselineInfo` (`std::pair<float, float>`),
  the HPI coil frequencies and errors (`std::vector`) follow. Files are
  `std::filesystem::path`: `FigureExporter::directory`/`save`, the coregistration
  file signals, `HpiSettingsView::digitizersChanged`/`loadCoilPresets`,
  `FwdSettingsView::atlasDirChanged` and the CMNE model checkpoint of
  `MinimumNormSettingsView`; `SvgWriter` takes UTF-8 `std::string` file names,
  titles and descriptions and writes through `std::ofstream`. Widget text,
  model data, `QSettings` and signals consumed by widgets keep `QString`;
  logging is `mne::Log`, locks `std::shared_mutex`, timing `std::chrono`.
- Qt Concurrent, Qt Network, Qt Multimedia, Qt XML, Qt Print Support and Qt
  SVG are no longer needed; MNE-CPP builds against Qt Core, Gui, Widgets and
  Shader Tools (plus Qt Test for the tests). The SVG export of the viewers,
  MNE Browse, MNE Analyze and the impedance widgets of MNE Scan goes through
  the new `mne::viz::qt::SvgWriter`, a paint device that writes SVG 1.1 with Qt
  Gui only, in place of `QSvgGenerator`. Background work runs on
  `mne::ThreadPool` (new: `active_count()`), sockets are `mne_com`'s:
  `mne_rt_server` serves its command and data ports through them, and MNE
  Analyze Studio's services talk over loopback TCP whose port and access
  token the server writes to an owner-only file in the user's runtime
  directory. Studio's LLM requests go through the system `curl` (7.76 or
  newer), with the API key and body in owner-only temporary files so they do
  not show in the process list. MNE Browse requested Print Support without
  using it. Every target of `disp`, `disp3D`
  and the applications has an allowlist of Qt modules (`qt_modules` in
  `scripts/quality/qt_usage_policy.json`), which
  `scripts/quality/audit_qt_modules.py --check` enforces in CI, together with
  the per-file audit of what each module is used for.
- macOS packages need macOS 26 or later (was 14.4). The libraries parse
  floating-point numbers with `std::from_chars`, which Apple's C++ library
  provides from macOS 26 on. `scripts/quality/tests/test_macos_availability.py`
  compiles every unit that uses it for the minimum macOS.
- The libraries build, install and link without Qt. `MNE_BUILD_QT` (default
  `ON`) builds the Qt-based parts: `mne_viz_qt`, `mne_viz_qt`, the applications
  with their plugins, the CLI tools and the QtTest tests and examples. With
  `-DMNE_BUILD_QT=OFF`, or when CMake does not find Qt (it says so and
  switches the option off), every other library is built and installed with
  the examples that use the libraries only, which then run as the tests. The
  installed `MNE-CPPConfig.cmake` looks for Qt only for `disp` and `disp3D`,
  so `find_package(MNE-CPP COMPONENTS ...)` of any other component needs no
  Qt, also from an SDK built with Qt. `scripts/ci/qt_free_sdk.sh` builds,
  tests and installs the libraries with Qt hidden from CMake and builds a
  consumer against the install tree; CI runs it on Linux, macOS and Windows,
  and the SDK consumer of the Qt builds no longer has Qt on its prefix path.
  The dependency audit refuses a Qt link outside the display layers
  (`DEP022`, `qt_layers` in `dependency_policy.json`) and allows only the Qt
  modules the display libraries use.
  Migration: a downstream project that relied on MNE-CPP's package to bring
  Qt along (for example `Qt6::Core` through `MNE-CPP::mne_fiff`) calls
  `find_package(Qt6 ...)` itself.
- 3D View builds with MSVC again: the real-time source interpolation worker
  kept FreeSurfer labels in vectors of a type its header only declared, which
  MSVC rejects in an exported class. A quality test finds exported classes
  that hold forward-declared types without declaring their destructor.
- The Windows build and test run get further: MNE Analyze's `EventGroup`
  defines its destructor in the events library, so the events test links
  with MSVC; the real-time DSP and FIFF sniffer examples, `mne_map_data` and
  a label test no longer hide locals or narrow `size_t`; and the base example
  closes its log file and its byte stream before it removes its directory,
  which Windows refused (the example now checks that the removal succeeds).
- The BrainAmp and EEGoSports MNE Scan plugins export their classes again on
  Windows: their export macro waited for a definition that no build set, so
  the plugins declared their own classes as imported. A quality test now
  checks that the build defines every plugin's and application's export
  macro.
- More of what only CI's compilers reject, now also checked locally: MSVC's
  narrowing of `size_t` (C4267) in the MNE-C raw-data buffer sizes and cluster
  counts, names that hide a local or a member (C4456, C4458) in `BidsRawData`
  and `MNEChSelection`, glibc's unchecked `write()` and a `qint64*` passed as
  `std::int64_t*` (different types on Linux) in tests, and stale API uses in
  the WebAssembly-only code of MNE Browse, MNE Analyze, MNE Inspect and MNE
  Anonymize (which now reports a file it cannot write or read in the browser).
- `lsl://` maps LSL time to the host clock from one instant: it reads the
  steady clock between two LSL clock readings and takes their midpoint, the
  narrowest of three tries. It read them one after the other, so a reader
  thread preempted in between shifted the stream's clock by the wait (5.6 ms
  on a loaded CI runner). `test_acq_lsl` computes its expected values the same
  way.
- `lsl://` uses only the in-tree LSL implementation (`mne_lsl`): liblsl is no
  longer loaded, and the `library=` parameter is gone (it is now rejected as
  unknown; `mne::lslRuntime()` is removed). Channel labels, types and units
  come from the stream description and samples keep their native format
  (float32, double64, int32, int16), as they did with liblsl; the in-tree path
  used to name channels `EEG 1..n` and read everything as float. For this
  `mne_lsl` gained `stream_info::channels()` / `set_channels()` and
  `as_xml()` (the full info with `desc/channels/channel`, served to fullinfo
  requests), `stream_inlet::info()` (fetches the full info),
  `stream_inlet::pull_chunk_double()` and `pull_chunk<T>` for any numeric
  type, and `stream_outlet::push_chunk_double()` and `push_sample<T>` /
  `push_chunk<T>`. liblsl and pylsl remain only in `test_acq_lsl`, as the
  reference peer whose outlets the in-tree inlet must read.
- The `run_mna_graph` skill of MNE Analyze Studio reads its graph inputs from
  a JSON document it keeps alive; it iterated over the members of a temporary
  that compilers before C++23's lifetime extension (GCC 14) destroy first.
- The libraries build with MSVC, GCC 14 and Emscripten, checked locally now
  against MSVC's standard library and with GCC 14 (the oldest compiler the build
  guide supports). The JSON and CBOR containers export their functions one by
  one: exporting the whole class made MSVC instantiate their vectors while the
  element type was still incomplete. `std::filesystem::path` is converted to
  UTF-8 with `mne::utf8_from_path` where a `std::string` takes it (on Windows a
  path is not a `std::string`), headers include `FiffChInfo` where exported
  classes hold it, the BrainVision codepage pattern no longer needs
  `std::regex::multiline` (missing in MSVC's library), and `mne::executable_dir()`
  compiles for WebAssembly. A missing channel in `MNEInverseOperator` is logged
  without formatting a `std::vector`, which libstdc++ 14 cannot.
- `test_com` skips its two multicast cases on a host without a route for
  multicast, such as the macOS CI runners, instead of failing them.
- The sanitizer job (`scripts/ci/sanitizers`) builds again: it compiled
  `test_acq_devices` without `mne_acq_devices` and its stand-in SDK
  libraries. In that static build the test found no `streaming_board://` or
  `brainflow_file://` source, because it registered every scheme but those
  two by hand; it registers them and checks `register_device_schemes()`.
- The libraries build again with the compilers CI uses. Including Qt used to
  switch off MSVC's warnings about implicit narrowing (C4244), members without
  dll-interface (C4251, C4275), assignments in conditions (C4706) and forcing
  values to bool (C4800) and to set `/utf-8`; the Qt-free libraries lost both.
  The build now sets them itself, with `_CRT_SECURE_NO_WARNINGS`, and the
  public headers no longer narrow implicitly in inline code (`fiff_cov.h`,
  `linalg.h`, `simplex_algorithm.h`, `inv_rap_music.h`, the `float` defaults of
  `MNEForwardSolution::compute_orient_prior` and `MNEIcp`), so MSVC users of
  the SDK see no such warnings either. GCC 14 rejected a redundant `std::move`
  in the CBOR parser, a false `-Wmaybe-uninitialized` in the JSON stream
  parser and designated initializers of `MNEForwardSolution::ReadOptions` and
  `RtAveraging::Settings` that left members without defaults; WebAssembly
  rejected an unused helper of `hardware_addresses()`.
- `test_api_registry` reads the registry from the source tree it was
  configured from; it used to look for the repository above its own binary and
  failed when `BINARY_OUTPUT_DIRECTORY` was outside the repository.
- A build with tests but without applications (`-DBUILD_APPLICATIONS=OFF
  -DBUILD_TESTS=ON`) configures, builds and passes. 95 tests and
  examples linked `mne_events`, a library of MNE Analyze that none of them
  used; the tests built on MNE Analyze Studio and MNE Scan libraries, and
  `test_mne_surf2bem`, now skip themselves where those are not built, and
  `mne_doc_shots` is built only with the application cores it links. The test
  inventory check rejects a test (`TI015`) or example (`TI016`) that depends on
  an application or tool target without such a guard.
- The pull request, staging and main workflows run again: a step name with
  an unquoted `mne::` made the shared test workflow invalid YAML, so every
  run failed before starting a job. The quality unit tests reject such values.
- `mne_base` no longer falls back to Qt's private zlib (`Qt::ZlibPrivate`)
  when the system has no zlib. It downloads the zlib release pinned by
  `MNE_CPP_ZLIB_VERSION` (1.4, checked against `MNE_CPP_ZLIB_SHA256`) at
  configure time instead and links it statically, so configuring the libraries
  does not need Qt. Offline builds set `FETCHCONTENT_SOURCE_DIR_MNECPP_ZLIB`
  to an unpacked zlib source tree.
- `mne_utils` is gone. Its contents moved to `mne_base`, `mne_math`,
  `mne_channels`, `mne_pybridge`, `mne_report` and `mne_com`, so each library
  has one purpose and one namespace.
- `mne_base` is the new lowest library: logging, error results, byte streams,
  string and path helpers, the thread pool and the circular buffer. It depends
  on the standard library, zlib and Qt Core only, so `mne_lsl` logs through it.
- `MNE_LOG_LEVEL` now sets the initial `Log::level()`; it can be changed at
  run time with `Log::set_level`, and messages below it are not formatted.
- `MATHLIB::write_matrix` accepts any dense Eigen expression and writes the
  shortest text that reads back bit-identical (it used to round to 6 digits).
  `read_matrix` is locale-independent, reads `nan`/`inf`, and fails instead of
  crashing on ragged rows, non-numeric values or a fixed-size target that does
  not fit.
- `PythonTestHelper::eval` and `run_script` honour their timeout; it used to be
  ignored. `PythonRunner` installs venv packages with `python -m pip`, and
  `MATHLIB::read_matrix` also reads from a `std::istream`.
- `Report` embeds figures (`add_image`, `add_image_file` for PNG, JPEG and SVG)
  as base64 data, so the page stays one self-contained file, and links its
  sections from a table of contents. It escapes single quotes too, and its
  footer shows the generation time in UTC.
- `mne_channels` no longer depends on Qt; the standard_1005 table is compiled
  in. `LayoutLoader` also reads MNE-Python's `.elc` layout (plain coordinates,
  one label per line) and Windows line ends, and fails on malformed numbers
  instead of reading them as zero. `SelectionIO::write_mon` refuses group names
  that would leave the target directory.
- `ex_make_layout` honours `--mirrorY`; it used to mirror x twice.
- Device control in `mne_acq` (`acq/acq_control.h`): a device publishes the
  parameters, commands and status values it offers while open
  (`AcqDevice::controls()`), which programs `read()`, `write()` and
  `invoke()` by id, with type, range and device state checked first.
  Changes, status updates, alerts and finished commands arrive as
  `AcqControlEvent` records through `pollControlEvents()`, published by the
  backend from any thread without locks or allocation, and a change that
  applies to samples names the first sample it applies to. `synthetic://`
  offers `gain`, `inject_event`, `refresh_info` (a new stream description
  version) and the `samples` status.
- New `mne_acq_devices` library with the `brainamp://` source for Brain
  Products BrainAmp amplifiers. `brainamp://?simulate=1` emits the amplifier's
  int16 wire format from `synthetic://` signals, so it runs without hardware
  on every platform; on Windows the source talks to the BrainAmp driver when
  `BrainAmpIoCtl.h` is in `MNE_BRAINAMP_SDK_DIR`.
- The BrainAmp MNE Scan plugin reads through `brainamp://` and is built by
  default; its setup has a simulate switch, the channel count and the
  resolution. It delivers the amplifier's native 5 kHz instead of dropping
  samples to lower rates, which aliased, and the marker channel holds the
  marker codes instead of codes scaled as volts.
- `tmsi://` streams TMSi Refa and Porti amplifiers, with each channel's
  gain, offset and exponent as its scale, and measures their impedances;
  `tmsi://?simulate=1` simulates a Refa on every platform. On Windows it
  loads the TMSi SDK from the system directory only.
- The TMSI MNE Scan plugin reads through `tmsi://` and is built by default,
  with a simulate switch. The impedance view is updated from the GUI thread
  instead of the acquisition thread. Trigger codes are no longer rewritten
  for display (254, 253 and 252 became 4000, 8000 and 2000 in recordings),
  the placeholder projectors (all-ones vectors named PCA-v1 to PCA-v3) are
  gone, and the beep interval starts at 5 s instead of an uninitialised
  value. The samples always apply the channels' gain, offset and exponent;
  the options to skip them and the driver debug file are removed.
- `gusbamp://` streams up to four synchronised g.tec g.USBamp amplifiers,
  the master's inputs first, as floats in microvolts, with the master's
  trigger line and the electrode impedances. `gusbamp://?simulate=1`
  simulates them on every platform. On Windows it loads `gUSBamp.dll` from
  the system directory, so the g.tec header and import libraries are no
  longer needed to build.
- The GUSBAmp MNE Scan plugin reads through `gusbamp://` and is built by
  default (`WITH_GUSBAMP` is gone). It used to dereference a measurement
  info it never created on start, ignore the chosen sampling rate (its slot
  matched no Qt 6 signal) and print every sample. Its setup takes the serial
  numbers and inputs as text, the block size, the trigger line and a
  simulate switch; the empty project dialog is removed.
- `eego://` streams ANT Neuro eego amplifiers as doubles in volts: the
  referential and bipolar inputs, the trigger input as `STI 014` with its
  changes as events, and the sample counter. It measures impedances and
  checks the rate and input ranges against the amplifier. It loads the eego
  SDK library at run time on Windows and Linux (`sdk=` or
  `MNE_CPP_EEGO_SDK`), so building no longer needs the SDK; it is tested
  against a stand-in SDK library. `eego://?simulate=1` simulates an
  amplifier on every platform.
- The EEGoSports MNE Scan plugin reads through `eego://` and is built by
  default (`WITH_EEGO` is gone), with a simulate switch instead of the driver
  debug file. Its streams no longer carry an `EEG REF` channel that was
  always zero. The impedance view used to stay empty unless MNE Scan was
  started from `bin/` and the cap had no more electrodes than the amplifier
  inputs; it now finds its layouts next to the application and colours the
  measured electrodes.
- `neuromag://` reads Neuromag / MEGIN Vectorview and TRIUX systems from
  their acquisition software, as the Neuromag plugins of `mne_rt_server` and
  MNE Scan did until they were removed in 2020: it registers with the data
  server, takes the buffers from its shared memory or files, and starts and
  stops measurements through the collector. The channels and their
  calibration come from the measurement info, `STI 014` (or `STI101`)
  changes become events. `neuromag://?simulate=1` simulates a system on
  every platform.
- The Neuromag MNE Scan plugin is back and reads through `neuromag://`.
- `polhemus://` reads Polhemus Fastrak and FastSCAN digitizers on a serial
  port without Qt: the positions in metres and orientation quaternions of
  every station, and stylus button presses as events. It sets up the
  stations, the output list and the tracking hemisphere.
  `polhemus://?simulate=1` sweeps a stylus over a head. MNE Align reads its
  digitizer through it; `mne_acq_polhemus` no longer needs Qt SerialPort.
- Channel kinds `Position` and `Orientation` and the unit `Meter` describe
  tracked sensors.
- `ftbuffer://` reads FieldTrip buffer servers without Qt. With the Neuromag
  header of `neuromag2ft` it carries the acquisition's channels, measurement
  info and digitizer points, and `STI 014` changes as events; numeric events
  of the buffer become events. `ftbuffer://?simulate=1` relays a simulated
  Neuromag system. The FtBuffer MNE Scan plugin reads through it; it used to
  treat every sample as float32 whatever the buffer held, call every
  channel MEG without the Neuromag header, and hand on half a second of
  samples at a time.
- `mne_com` is a standard-C++ transports library without Qt: `TcpSocket`
  (connect, read and write with timeouts), `UdpSocket` (receive datagrams)
  and `SerialPort` (raw 8N1, `list_serial_ports()`), each reporting
  `std::error_code`s through `std::expected`. The acquisition devices use it
  for their network and serial connections; `ex_com` shows it.
- `brainflow://<board>` opens any board BrainFlow supports through an
  installed BrainFlow 5, whose `BoardController` library is loaded at run
  time (`library=`, `MNE_CPP_BRAINFLOW_LIB`, `pip install brainflow`, the
  system loader) and never built or shipped with MNE-CPP. The board is a
  BrainFlow id or name, the parameters are BrainFlow's input parameters.
  Every row is a channel in BrainFlow's units, the timestamp row is the
  clock and the marker row gives events. Other BrainFlow versions and
  boards this platform's BrainFlow lacks are refused with the reason.
- `streaming_board://<address>:<port>?board=<id or name>` receives what a
  BrainFlow session streams with `add_streamer`, without BrainFlow: the
  channels of `brainflow://`, the sender's markers as events. The layouts of
  the synthetic board, Cyton, Ganglion and Cyton + Daisy are built in,
  generated from BrainFlow by `scripts/acq/generate_brainflow_boards.py`;
  other boards take theirs from an installed BrainFlow. `simulate=1` streams
  a synthetic session to itself. `mne_acq stream --brainflow-multicast`
  sends with the same code and no longer needs Qt Network, and knows the
  same boards without BrainFlow.
- `brainflow_file:///<file>?board=<id or name>` replays a file BrainFlow
  wrote (its file streamer or `DataFilter.write_file`) without BrainFlow,
  paced (`realtime`, `speed`) or as fast as it is read, once or in a
  `loop`; `mne_acq record "brainflow_file://...&realtime=0" out.fif`
  converts it to FIFF with the markers as events.
- `COMLIB::UdpSocket::bind` joins a multicast group given as address,
  sharing its port, on the system's multicast interface and on that of the
  default route, which differ behind a VPN (BrainFlow's streamer sends on
  the first, its receiver listens on the second); `send_to` sends a
  datagram, to a group through the interface of the default route.
- `mne_com` serves too: `mne::TcpServer` listens and accepts connections
  with a timeout; `TcpSocket::read_some()` reads what has arrived,
  `is_open()` and `close()`; `UdpSocket::receive_from()` reports the
  sender (`mne::UdpDatagram`) so a service can answer it, `bind(..., shared)`
  lets several services share a port, `join_group()` joins further groups
  on a chosen interface, `set_multicast_interface()` picks the interface
  multicast leaves through, and datagrams can go to the broadcast address.
- Device URI schemes may contain `_`, as BrainFlow's `streaming_board://`
  does.
- The BrainFlow MNE Scan plugin is back as a client of `brainflow://`: it
  streams any BrainFlow board through an installed BrainFlow, set up by
  board name or id and BrainFlow's input parameters, with every row of the
  board as a channel. It no longer builds BrainFlow as a submodule.
- `mne_acq` offers the device schemes (`brainflow://`, `eego://`,
  `natus://`, ...); it registered only `synthetic://`, `fiff://` and
  `lsl://`. Its BrainFlow output finds BrainFlow through
  `MNE_CPP_BRAINFLOW_LIB`, formerly `MNE_CPP_BRAINFLOW`.
- `babymeg://` reads the acquisition server of a BabyMEG system without Qt:
  its channels, sensor positions, coil types and current gains from the
  command port, the data from the data port, and the trigger lines
  `TRG001` to `TRG008` as a trigger word in `DTRG01` and as events.
  `babymeg://?simulate=1` serves a synthetic session. The BabyMEG MNE Scan
  plugin reads through it and gains host, port and simulation settings; it
  used to connect only to `localhost` and to give every sensor the x
  coordinate as its whole position in the coil transform. Its SQUID control
  dialog, which no button opened, and the `Update Fiff Info` action are
  gone: the gains are read at every start.
- `natus://` receives a Natus Quantum amplifier from the UDP datagrams of
  its streaming machine without Qt, in volts, and stops with a message when
  the machine sends other channels than set. `natus://?simulate=1` streams a
  synthetic session. The Natus MNE Scan plugin reads through it; it used to
  start every block one sample late and drop the samples of the datagram
  that completed a block.
- `rtserver://` reads the active connector of an `mne_rt_server` without Qt:
  it selects the connector, the replayed file and the buffer size, takes the
  measurement info with projectors, compensators and digitizer points, and
  streams the calibrated buffers with `STI 014` changes as events; the end of
  the measurement ends the stream. `rtserver://?simulate=1` replays a
  simulated Neuromag recording. The FiffSimulator MNE Scan plugin reads
  through it; it used to wait a fixed second for its data connection, spin
  on an empty buffer, and need a separate connect step before starting.
- `acq_fiff` maps channel kinds, units and coordinate frames through one
  table shared with the devices that speak FIFF.
- The TMSI impedance view finds its cap layouts wherever MNE Scan was
  started; it stayed empty unless the working directory was `bin/`. With a
  cap of more electrodes than the amplifier measures it colours the measured
  ones instead of none.
- `ACQLIB::start_thread(policy, body)` starts a thread under an
  `AcqThreadPolicy` and returns it, or the error of a refused policy without
  running `body`. Every acquisition backend and the recorder start their
  threads with it.
- `Sphere::fit_sphere_simplex` returns a zero centre when the fit fails; it was
  uninitialised. `LayoutMaker` then projects around the origin, as MNE-C does.
- The export macros of `mne_bids`, `mne_com`, `mne_connectivity`, `mne_dsp`,
  `mne_fiff`, `mne_fs`, `mne_fwd`, `mne_inv`, `mne_lsl`, `mne_mna` and `mne_mne`
  no longer come from Qt. Libraries whose public headers still include Qt
  headers now link Qt publicly, so code using them no longer has to add Qt to
  its own link line.
- `Subject::detach` of an observer that is not attached no longer crashes, and
  observers may detach themselves while they are notified.
- `mne_rt_server` no longer aborts in debug builds when a client requests the
  measurement info: the connector interface `RTSERVER::IConnector` lives in the
  new `rtserver_connector` library, so the server and its plugins share one
  type. Its ids are `FIFF_SIMULATOR_CONNECTOR` and `DEFAULT_CONNECTOR`.
- `RtCmdClient` returns an empty reply when the server closes the connection or
  does not answer within 30 s; it used to spin forever.
- `FiffTag::toInt`, `toJulian`, `toIntMatrix` and `toFloatMatrix` are no longer
  inline.
- The `fiff` headers use `std::int32_t` and the other `<cstdint>` types instead
  of `qint32`, ..., and include no Qt header they do not need (Qt includes in
  public headers 56 -> 13); `fiff_long_t` is `std::int64_t`. Their
  `Q_DECLARE_METATYPE` declarations are gone: Qt 6 puts the types into a
  `QVariant` without them. Code that took `QString`, `QSharedPointer` or
  `QDebug` from a `fiff` header includes them itself.
- `FiffCov` and `FiffNamedMatrix` are plain value types; their `SDPtr`
  aliases and `QSharedData` base are gone. `FiffProj::data`,
  `FiffCtfComp::data`, `MNEForwardSolution::sol`/`sol_grad` and the
  `MNEInverseOperator` matrices and covariances (`eigen_leads`,
  `eigen_fields`, `noise_cov`, `source_cov`, `orient_prior`, `depth_prior`,
  `fmri_prior`) are members, not shared pointers, and compare by value.
  Migration: `x.sol->data` becomes `x.sol.data`, `*x.noise_cov.data()`
  becomes `x.noise_cov`, a null check `if (x.sol)` becomes
  `if (!x.sol.empty())`, and `FiffCov::SDPtr(new FiffCov(c))` becomes `c`.
  `SCMEASLIB::RealTimeFwdSolution` loses `setSol`, `getSol`, `setSolGrad`
  and `getSolGrad` (`setSolGrad` overwrote `sol`); use `getValue()->sol`.
- `FiffStream`, `FiffIO` and `DSPLIB::filterFile` take a
  `std::filesystem::path` or a `BASELIB::ByteStream` instead of a `QIODevice`;
  `fiff_stream.h` and `fiff_io.h` no longer include Qt. `FiffStream(path)`
  reads a file, `FiffStream(std::make_unique<BASELIB::MemoryByteStream>(bytes))`
  bytes in memory; `start_file` and `open_update` take a path (or bytes for
  `start_file`), `open()` takes no mode, and `byte_stream()` replaces
  `device()`. `FiffStream(QByteArray*, mode)` and `FiffStream::byteStream` are
  gone. `FiffIO` reads paths or bytes, its lists are `raw` and `evoked`
  (were `m_qlistRaw`, `m_qlistEvoked`), it is no longer a `QObject`, and
  `write(path, FIFFB_EVOKED)` now writes the evoked sets instead of nothing.
  Migration: `QFile f(name); FiffStream s(&f);` becomes
  `FiffStream s(name.toStdU16String());`, and
  `start_writing_raw(FiffStream::byteStream(file, QIODevice::WriteOnly), ...)`
  becomes `start_writing_raw(file.fileName().toStdU16String(), ...)`.
  `BASELIB::FileByteStream::resize` cuts or extends a file.
- `FIFFLIB::FiffFileSharer` is a plain class without Qt and no longer watches
  its directory: `copy_realtime_file(path)` shares a recording and returns
  the shared file (or an `Io` error), `new_files()` lists the files shared
  since the last call, and `clear()` empties the directory. A shared file
  only appears under its name once it is complete. Migration: replace
  `copyRealtimeFile` with `copy_realtime_file`, and `initWatcher()` plus the
  `newFileAtPath` signal with `clear()`, a `QFileSystemWatcher` on
  `directory()`, and `new_files()` in its `directoryChanged` handler.
  The fiff library no longer runs moc.
- `FiffTag` is no longer a `QByteArray`: it holds its payload in a
  `std::vector<std::byte>`, with `data()` (now `std::byte*`), `size()`
  (`std::size_t`), `empty()`, `resize()`, `bytes()` (a `std::span`) and
  `assign(span)`. `fiff_tag.h` no longer includes Qt. Migration:
  `tag.append(ptr, n)` becomes `tag.assign(std::as_bytes(std::span(values)))`,
  `tag.left(n)` becomes `tag.bytes().first(n)`, `*a == *b` becomes
  `std::ranges::equal(a->bytes(), b->bytes())`, `QString(tag.data())` becomes
  `QString::fromStdString(tag.toString())`, and `char* p = tag.data()` becomes
  `std::byte* p = tag.data()`.
- `FiffTag`, `FiffStream` and the FIFF record types use snake_case member
  names, without aliases. Migration on `FiffTag`: `getType` -> `data_type`,
  `isMatrix` -> `is_matrix`, `getMatrixCoding` -> `matrix_coding`,
  `getMatrixDimensions` -> `matrix_dimensions`, `getInfo` -> `info`, and every
  decoder `toXxx` -> `to_xxx` (`toInt` -> `to_int`, `toFloatMatrix` ->
  `to_float_matrix`, `toSparseFloatMatrix` -> `to_sparse_float_matrix`,
  `toFiffID` -> `to_fiff_id`, `toChInfo` -> `to_ch_info`, `toDauPack16` ->
  `to_dau_pack16`, ...). On `FiffStream`: `isOpen` -> `is_open`,
  `streamName` -> `stream_name`, `setLittleEndian`/`isLittleEndian` ->
  `set_little_endian`/`is_little_endian`, `copyProcessingHistory` ->
  `copy_processing_history`, `seekTo` -> `seek`, `seekToEnd` -> `seek_to_end`,
  `readRaw`/`writeRaw` -> `read_raw`/`write_raw`. `storageSize()` of `FiffTag`,
  `FiffId`, `FiffTime`, `FiffChInfo`, `FiffChPos`, `FiffDigPoint`,
  `FiffDirEntry` and `FiffDataRef` is `storage_size()`, and `FiffId::toString`
  is `to_string`.
- The average colour and activation maps of `AverageSelectionView`,
  `AverageLayoutView`, `ButterflyView`, `EvokedSetModel` and `AverageScene`
  (`getAverageColor`, `setAverageColor`, `newAverageColorMap`, ...) are
  `std::shared_ptr<QMap<...>>` instead of `QSharedPointer<QMap<...>>`.
  Migration: `QSharedPointer<QMap<QString, QColor>>::create()` becomes
  `std::make_shared<QMap<QString, QColor>>()`. The `mne` and `inv` headers
  no longer include `<QSharedPointer>`, `InvGuessData` takes its guess and
  surface files as `std::filesystem::path`, and `MNEClusterInfo` uses
  `std::int32_t` instead of `qint32`.
- `MNERawData::pick_data`, `pick_data_proj` and `pick_data_filt` fill an
  `Eigen::Ref<MNERawData::RowMajorMatrixXf>` (channels x samples) instead of a
  `float**` of caller-built row pointers plus a sample count; the number of
  samples is the number of columns. A buffer whose row count does not match
  the channel selection is refused with `FAIL` and a warning; it used to be
  written past its end. Migration: `std::vector<float*> rows{...};
  raw.pick_data(sel, first, ns, rows.data())` becomes
  `MNERawData::RowMajorMatrixXf values(nchan, ns); raw.pick_data(sel, first, values)`.
- `MNEMeasDataSet::getValuesFromChannelData` reads a row-major channels x
  samples Eigen matrix and writes an `Eigen::Ref<Eigen::VectorXf>` instead of
  taking `float** data, int nsamp, int nch` and a `float*` output. An output
  vector without one element per channel is refused with -1 and a warning.
  Migration: `getValuesFromChannelData(t, integ, rows, ns, nch, tmin, sfreq,
  abs, out)` becomes `getValuesFromChannelData(t, integ, values, tmin, sfreq,
  abs, out)`, with `values` a `MNERawData::RowMajorMatrixXf` and `out` an
  `Eigen::VectorXf(nch)`.
- `MNEMeasDataSet::getValuesAtTime(time, integ, use_abs, value)` writes an
  `Eigen::Ref<Eigen::VectorXf>` instead of taking a channel count and a
  `float*`; it picks the first `value.size()` channels and refuses a vector
  longer than the data has channels, which used to be read past its end.
  Migration: `ds.getValuesAtTime(t, integ, nch, abs, out.data())` becomes
  `ds.getValuesAtTime(t, integ, abs, out)` with `out` an
  `Eigen::VectorXf(nch)`.
- `MNERawData::nbad`, `MNEMeasData::nbad` and `MNECovMatrix::nbad` are gone;
  they duplicated the size of `badlist` / `bads`. Migration: use
  `badlist.size()` (`bads.size()` for the covariance). Raw files read their
  bad channels through `FiffStream::read_bad_channels` on the already open
  stream instead of reopening the file, and the bad-channel names are logged
  on the same line as the count instead of one log message per name.
- `MNERawInfo::ndir` is gone; it always equalled `rawDir.size()`. Migration:
  use `rawDir.size()`.
- `MNEProjOp` and `MNEProjItem` take channel lists as `std::span` instead of a
  list plus a count, `MNEProjItem::affect` returns `bool`, and `MNEProjOp`
  loses `nitems` and `nch` (use `items.size()` and `names.size()`).
  `assign_channels` returns nothing. `makeProjection(files, chs, nch, result)`
  is `make_projection(files, chs)` and returns
  `BASELIB::Expected<std::unique_ptr<MNEProjOp>>`: nullptr when the projection
  would not affect the channels, an `Io` error for an unreadable file.
  Migration: `op.affect(list, n)` becomes `op.affect(list)` (or
  `op.affect(std::span(list).first(n))` for a prefix);
  `MNEProjOp::makeProjection(files, chs, nch, proj)` becomes
  `auto proj = MNEProjOp::make_projection(files, chs)`.
- `MNEProjOp::add_item` takes the vectors by reference and an optional
  `is_active` (was `add_item_active`); `combine` takes a `const MNEProjOp&` and
  returns nothing; `make_proj(bad = {})` replaces `make_proj_bad`;
  `make_proj`, `project_vector`, `project_dvector` and `apply_cov` return
  `bool` instead of `OK`/`FAIL` and are `[[nodiscard]]`; the projections are
  `const`, and `apply_cov` takes the covariance by reference. Migration:
  `op.add_item_active(&m, kind, desc, a)` becomes `op.add_item(m, kind, desc, a)`,
  `op.combine(&other)` becomes `op.combine(other)`,
  `op.make_proj_bad(bad) == FAIL` becomes `!op.make_proj(bad)`.
- `MNEProjItem::vecs` is an `MNENamedMatrix` value instead of a
  `std::unique_ptr`, and `MNEProjItem::nvec` is the function `nvec()`
  (`vecs.nrow`) instead of a second copy of the count. `MNENamedMatrix` and
  `MNEProjItem` no longer declare their own copy constructors and destructors,
  so both are cheap to move. Migration: `item.vecs->data` becomes
  `item.vecs.data`, `item.nvec` becomes `item.nvec()`.
- `MNENamedVector::pick(names, require_all, res)` takes the names as a
  `std::span` instead of a list plus a count and returns `[[nodiscard]] bool`
  instead of `OK`/`FAIL`. A result vector that does not hold one value per
  name is refused; it used to be written past its end. `MNENamedVector::nvec`
  is gone (use `names.size()`), and the header no longer includes
  `QStringList`. Migration: `vec.pick(names, n, all, res) == FAIL` becomes
  `!vec.pick(names, all, res)`.
- `MNECovMatrix::pick_chs_omit(names, omit_meg_eeg, chs = {})` takes the names
  and channel infos as `std::span` instead of a list plus a count, and
  `omit_meg_eeg` as `bool`. Fewer channel infos than names are refused; they
  used to be read past their end. `mne_cov_matrix.h` no longer includes
  `QStringList`. Migration: `cov.pick_chs_omit(names, n, omit, chs)` becomes
  `cov.pick_chs_omit(names, omit, chs)` (or `std::span(names).first(n)`).
- `MNENamedMatrix::nrow` and `ncol` are the functions `nrow()` and `ncol()`
  (the dimensions of `data`) instead of separately stored counts that could
  disagree with it. `build(rowlist, collist, data)` drops the count
  arguments and refuses name lists that do not fit the data, and
  `pick(rows, cols)` takes the names as `std::span` without counts.
  `MNEProjOp::read` refuses a projection item whose stored vectors do not
  match its vector and channel counts. Migration: `m.nrow` becomes
  `m.nrow()`, `MNENamedMatrix::build(r, c, rows, cols, data)` becomes
  `MNENamedMatrix::build(rows, cols, data)`, `m.pick(rows, nr, cols, nc)`
  becomes `m.pick(rows, cols)`.
- `MNESparseNamedMatrix::nrow` and `ncol` are the functions `nrow()` and
  `ncol()` (the dimensions of `data`), and `data` is a `FiffSparseMatrix`
  value instead of a `std::unique_ptr`, so copying an `MNEDeriv` copies its
  derivation matrix without hand-written cloning. `mne_sparse_named_matrix.h`
  no longer includes `QStringList`. Migration: `m.nrow` becomes `m.nrow()`,
  `m.data->eigen()` becomes `m.data.eigen()`; drop assignments to the counts.
- `InvSourceEstimateIO::writeCsv`, `readCsv` and `writeMatrix` are
  `write_csv`, `read_csv` and `write_matrix`, take a `std::filesystem::path`
  and use the standard library instead of `QFile`/`QTextStream`. Values are
  written in the shortest form that reads back exactly (they were rounded to
  9 digits), and `read_csv` returns an empty estimate for a row that is not
  a number or lacks values (such rows used to be skipped silently, shifting
  the time axis). The write functions are `[[nodiscard]]`. Migration:
  `writeCsv(stc, qpath)` becomes `write_csv(stc, qpath.toStdU16String())`.
- `InvEcdSet::read_dipoles_dip` reads `.dip` files written by
  `mne.Dipole.save`: it read none of their dipoles because they carry extra
  `khi^2` and `free` columns, which are now read into `khi2` and `nfree`.
  Data lines need no leading blank, and a malformed line yields an empty
  set instead of being skipped. `save_dipoles_bdip` writes the record's
  `end` time and zeros in the error-analysis fields it does not compute
  (they held whatever was in memory) and is `const`. The three functions
  take a `std::filesystem::path` and use the standard library instead of
  `QFile`/`QTextStream`; the save functions are `[[nodiscard]]`.
  Migration: pass `qpath.toStdU16String()`.
- `MNEEventList` methods are snake_case: `read_fif`, `read_text`,
  `write_fif` (now `[[nodiscard]]`), `select_onsets`, `max_onset`,
  `to_matrix` and `from_matrix`. The text reader uses the standard library
  instead of `QFile`/`QTextStream`, and the header no longer includes
  `QString`. Migration: rename the calls, for example
  `MNEEventList::readFif(path)` becomes `MNEEventList::read_fif(path)`.
- `MNESourceSpace::read_label(path)` returns
  `std::optional<Eigen::VectorXi>` instead of filling an out-parameter and
  returning a status code, and reads with `std::ifstream` instead of
  `QFile`/`QTextStream`. A label file with a negative point count is
  refused; it used to resize the vertex vector to a negative size.
  Migration: `read_label(path, sel) == 0` becomes
  `const auto sel = read_label(path); if (sel) ...`.
- `MNEDescriptionParser::parseAverageFile(path, desc)` and
  `parseCovarianceFile(path, desc)` are `read_average(path)` and
  `read_covariance(path)` and return the description as a
  `std::optional`; `mne_description_parser.h` no longer includes
  `QString`/`QTextStream`. Migration: `AverageDescription d;
  parseAverageFile(path, d)` becomes
  `const auto d = MNEDescriptionParser::read_average(path); if (d) ...`.
- `mne_bem.h` no longer declares Qt metatypes for `MNEBem` and
  `std::shared_ptr<MNEBem>`, and `mne_surface_or_volume.h` no longer
  includes `QStringList` and `QDebug` (both unused). Migration: code that
  stores an `MNEBem` in a `QVariant` declares the metatype itself.
- The fs library headers are Qt-free: `qint16`/`qint32`/`qint64` are
  `std::int16_t`/`std::int32_t`/`std::int64_t`, and `fs_label.h` no longer
  declares a Qt metatype for `FsLabel`. `mne_inverse_operator.h` no longer
  declares metatypes for `MNEInverseOperator` and its `std::shared_ptr`;
  `rt_inv_op.h`, whose queued signals carry it, declares the by-value one.
  Unused `QSharedPointer` includes are gone from the fs, fwd and
  `filter_thread_arg.h` headers. Migration: code that put these types in a
  `QVariant` declares the metatype itself.
- New `MATHLIB::KMeans::seed(value)` makes a clustering reproducible, like
  scikit-learn's `random_state`; the preliminary clustering of the
  `"cluster"` start draws its seed from the object's engine instead of its
  own random device. `test_math_kmeans` failed in about 1 of 200 runs
  because every replicate landed in a local minimum.
- `filterkernel.h`, `inv_ecd_set.h`, `inv_hpi_fit.h` and `rt_inv_op.h` no
  longer declare Qt metatypes for `FilterKernel`, `FilterParameter`,
  `InvEcdSet`, `HpiFitResult` and `MNEInverseOperator`: Qt 6 registers a
  type on its first use in a `QVariant`, `qRegisterMetaType<T>()` or a
  signal, so the declarations were redundant. Migration: none.
- `MNEClusterInfo::write(path)` returns `[[nodiscard]] bool` (it returned
  nothing, so a file that could not be written went unnoticed) and writes with
  `std::ofstream` instead of `QFile`/`QTextStream`. Migration: check the
  result, e.g. `if (!info.write(path)) ...`.
- `MNELayout` and `MNELayoutPort` use Eigen geometry instead of Qt:
  `channelPositions()` maps to `Eigen::Vector2d`, `portAt` takes an
  `Eigen::Vector2d`, `confine` takes an `Eigen::AlignedBox2d`, and
  `extent()`, `visibleArea()` and `MNELayoutPort::rect()` return
  `Eigen::AlignedBox2d` (min/max corners) instead of `QRectF`. `confine` no
  longer swaps corners given in the wrong order: pass a box whose `min()` is
  below its `max()`. Migration: `QPointF(x, y)` becomes
  `Eigen::Vector2d(x, y)`, `QRectF(x, y, w, h)` becomes
  `Eigen::AlignedBox2d(Eigen::Vector2d(x, y), Eigen::Vector2d(x + w, y + h))`,
  `rect.left()`/`top()` become `box.min().x()`/`min().y()`.
- `MNEEpochDataList` derives from `std::vector` instead of `QList`.
  Migration: `isEmpty()` becomes `empty()`, `first()`/`last()` become
  `front()`/`back()`, `append(epoch)` and `list << epoch` become
  `push_back(epoch)`; `size()` is unsigned, so compare it with
  `std::ssize(list)` in signed loops.
- The mne library no longer uses Qt outside the remaining public headers:
  forward- and inverse-operator clustering and the HPI coil fit run on
  `BASELIB::ThreadPool` instead of `QtConcurrent`, the artifact check of
  `MNEEpochDataList` loops over the channels directly, and the remaining
  `QString`, `QStringList`, `QFile`, `Q_UNUSED` and `Q_ASSERT` uses in the
  CTF compensation, covariance, forward-solution and raw-data code are std
  code. Headers that included `QString`, `QList` or `QDebug` without using
  them no longer do. Migration: code that relied on those headers for its
  own `QDebug`/`QString` includes them itself.
- The remaining `Q_DECLARE_METATYPE` declarations in the connectivity and
  disp libraries, MNE Scan (`scMeas`, LSL adapter), MNE Analyze
  (`anShared`), MNE Browse, the MNE Analyze Studio browser extension and
  `mne_rt_server` are gone, and so is `anShared/Utils/metatypes.h`, which held
  only such declarations. Qt 6 registers a type on first use; the named
  `qRegisterMetaType` calls that `QMetaType::fromName` relies on stay.
  Migration: code that included `anShared/Utils/metatypes.h` for its
  transitive includes includes the headers it uses.
- New `BASELIB::executable_dir()` (directory of the running executable,
  without a `QCoreApplication`) and `BASELIB::resource_path(relative)`
  (`<executable_dir>/../resources/<relative>`, else relative to the working
  directory). The forward, inverse, HPI, disp3D and test-helper code finds
  `coil_def.dat`, `icos.fif` and the test data with them instead of
  `QCoreApplication::applicationDirPath()`, so these lookups also work in
  programs without a Qt application object.
- New `BASELIB::read_text_file(path)` and `write_text_file(path, text)` read
  and replace a whole file byte for byte (no line-ending or encoding
  conversion) and report failures as `BASELIB::Expected`.
- The BIDS library's sidecar API uses std types instead of Qt, and its JSON
  goes through `BASELIB::JsonDocument`. Migration:
  - `BIDSPath` takes and returns `std::string` labels and a
    `std::filesystem::path` root; `file_path()` and `directory()` return
    `std::filesystem::path`; methods are snake_case (`set_subject`,
    `file_path`, `with_suffix`, `channels_tsv_path`, `electrodes_tsv_path`,
    `events_tsv_path`, `coordsystem_json_path`, `sidecar_json_path`,
    `is_valid_entity_value`); `match()` returns `std::vector<BIDSPath>`.
  - `BidsChannel`, `BidsElectrode`, `BidsEvent`, `BidsDatasetDescription`
    and `BidsCoordinateSystem` hold `std::string` fields; their
    `read_tsv`/`write_tsv`, `read`/`write` and `read_json`/`write_json`
    take `std::filesystem::path` and `std::vector`/`std::span`;
    `to_fiff_dig_points` and `to_fiff_coord_trans` replace the camelCase
    names.
  - `BidsTsv::read_tsv`/`write_tsv` work on `std::vector<BidsTsvRow>` with
    `BidsTsvRow = std::map<std::string, std::string>`; `BidsTsv::value(row,
    column, fallback)` looks a cell up.
  - `BidsRawData` events and electrodes are `std::vector`, `eventIdMap` is a
    `std::map<std::string, int>`, the metadata fields are `std::string`,
    `write` takes the source as `std::filesystem::path`, and `isValid`,
    `setValid`, `createReader` are `is_valid`, `set_valid`, `create_reader`.
  - `bids_const.h` holds `constexpr` tables (`BIDS_DATATYPES`,
    `FIFF_KIND_TO_BIDS_TYPE`, `BIDS_COORD_TO_FIFF_FRAME`, ...) looked up
    with `bids_lookup(table, key)` instead of functions returning `QMap`
    and `QStringList`.
- `EDFReader` and `BrainVisionReader` set `FiffInfo::meas_date` like
  MNE-Python; it was left unset. EDF takes the EDF+ "Startdate" field, else
  the two-digit header year (85-99 is 1985-1999, 00-84 is 2000-2084; the old
  parser put every year in 2000-2099 and never used it). BrainVision takes the
  first dated "New Segment" marker, to the microsecond.
  `BrainVisionMarker::date` is a
  `std::optional<std::chrono::sys_time<std::chrono::microseconds>>` instead of
  a `QDateTime`, empty for the all-zero placeholder. New
  `FiffInfo::set_meas_date(time)` sets the date from a UTC time point.
- `DISP3DLIB::SliceOrientation` is removed; `SliceObject` takes the
  `MRILIB::SliceOrientation` that `MriSlicer` already returns (same
  enumerators and values), so no conversion is needed between them.
  Migration: replace `DISP3DLIB::SliceOrientation` with
  `MRILIB::SliceOrientation`.
- New `BASELIB::CborValue`, `CborArray`, `CborMap` and `CborParseError`
  (`base/cbor.h`): CBOR (RFC 8949) values in standard C++, the counterpart
  of Qt's `QCborValue`, `QCborArray` and `QCborMap`, with the same encoded
  bytes and JSON conversion. Decoding rejects malformed input, trailing
  bytes and nesting deeper than 1024 without throwing.
- New `mne::Sha256` (`base/sha256.h`) and `mne::to_hex()`
  (`base/string_utils.h`): SHA-256 digests in one call or incrementally,
  the counterpart of `QCryptographicHash::Sha256` and `QByteArray::toHex()`.
  The MNA graph executor fingerprints node inputs with it.
- New `mne::write_file_bytes()` (`base/byte_stream.h`) writes a whole file
  from bytes, the counterpart of `read_file_bytes()`.
- New `mne::split_whitespace()` (`base/string_utils.h`) splits a line of a
  whitespace-separated table into views of its fields, the counterpart of
  `QString::split(QRegularExpression("\\s+"), Qt::SkipEmptyParts)`.
- New `JsonArray::from_string_list()` / `to_string_list()`,
  `CborArray::from_string_list()` and `JsonObject::without(keys)`, the
  counterparts of `QJsonArray::fromStringList()` and
  `QCborArray::fromStringList()`; `CborMap::to_json_object()` takes keys to
  leave out, so large byte strings need not become base64 text.
- New `mne::to_base64()` and `mne::from_base64()` (`base/string_utils.h`):
  base64 in the standard or URL-safe alphabet, the counterpart of
  `QByteArray::toBase64()` / `fromBase64()`; decoding rejects invalid text
  instead of skipping characters.
- New `mne::format_iso8601()` and `mne::parse_iso8601()` with `mne::UtcTime`
  (`base/string_utils.h`): ISO 8601 text for UTC times with millisecond
  resolution, the counterpart of `QDateTime::toString(Qt::ISODate)` /
  `Qt::ISODateWithMs` and `QDateTime::fromString()`. Text without an offset
  is read as UTC.
- New `mne::run_process()` with `ProcessOptions` and `ProcessResult`
  (`base/process.h`): runs a program without a shell, with working
  directory, extra environment, timeout and a live output callback, the
  counterpart of `QProcess`; `host_name()`, `os_pretty_name()` and
  `cpu_architecture()` replace `QSysInfo`. `PythonRunner` and the MNA graph
  executor use them, so `mne_pybridge` no longer links Qt.
- New `mne::hardware_addresses()` (`base/process.h`): the 48-bit hardware
  addresses (`mne::HardwareAddress`) of the running network interfaces that
  are neither loopback nor point-to-point, in interface order, the
  counterpart of `QNetworkInterface::hardwareAddress()`.
- New `mne::parse_xml()` and `mne::read_xml_file()` with `mne::XmlElement`
  (`base/xml.h`): reads a well-formed XML document into an element tree
  (name, attributes, text, children), the counterpart of
  `QXmlStreamReader`. Malformed documents give a `Format` error with the
  line; UTF-8 and ISO-8859-1 documents are read.
- MNA script and IPC nodes whose program cannot be started report exit code
  -1 and the reason in `stderr`; they reported a made-up exit code before.
- The `mna` library uses standard C++ only and links just `mne_base`; the
  `.mna` and `.mnx` files are unchanged. Migration:
  - All structs hold `std::string`, `std::vector`, `mne::StringList`,
    `std::optional<mne::UtcTime>` and `std::vector<std::byte>` instead of
    Qt types. Node attributes, port extras and provenance attributes are
    `mne::JsonObject`; runtime port values are `mne::MnaValues`
    (`std::map<std::string, std::any>`, read with `std::any_cast`).
  - Fields and methods are snake_case: `opType` → `op_type`, `execMode` →
    `exec_mode`, `dataKind` → `data_kind`, `sizeBytes` → `size_bytes`,
    `toJson`/`fromJson`/`toCbor`/`fromCbor` → `to_json`/`from_json`/
    `to_cbor`/`from_cbor`, `addNode` → `add_node`, `paramTree` →
    `param_tree`, `setParam` → `set_param`, `evaluateExpression` →
    `evaluate_expression`, and so on.
  - `mnaFileRoleToString`, `mnaFileRoleFromString`, `mnaDataKindToString`,
    `mnaDataKindFromString` are `to_string`, `file_role_from_string` and
    `data_kind_from_string`; `data_kind_key` gives the snake_case file
    spelling.
  - `MnaIO::read`/`write` and `MnaProject::read`/`write` take a
    `std::filesystem::path` and return `mne::Expected`, so the reason of a
    failure reaches the caller. New `MnaIO::to_mnx()` encodes a project in
    memory, and `MnaFileRef::embed()`/`extract()` move file content in and
    out of a project.
  - `MnaOpSchema::validate()` returns the list of problems instead of
    filling an out-parameter; attribute types are `MnaAttrType`.
    `MnaGraph::validate()`, `topological_sort()`, `upstream_nodes()`,
    `downstream_nodes()` and `dirty_nodes()` return `StringList`;
    `MnaGraph::node()` throws `std::out_of_range` for an unknown id and
    `find_node()` returns a pointer or `nullptr`.
  - `MnaOpRegistry::OpFunc` is
    `std::function<MnaValues(const MnaValues&, const JsonObject&)>`.
    `MnaGraphExecutor::set_progress_callback()` takes a plain
    `std::function`; the stream plugin factory returns
    `std::shared_ptr<void>`.
  - `MnaProvenance::qtVersion` is removed; `compiler_info` and `os_info`
    identify the build.
- `mne_inverse_pipeline` exits with code 1 when a node aborts the pipeline,
  and the MNE Studio MNA skills, MNE Inspect, MNE Browse and
  `mne_mna_bids_converter` report why a project could not be read or
  written.
- `RtNoise` is a synchronous class with no Qt; callers that want a worker
  thread run it on theirs. It accepts blocks of any length: before, every
  block had to be as long as the first one, and a block of another length
  was written past the end of its buffer. Migration:
  `RtNoise(nfft, std::shared_ptr<FiffInfo>, blocks)` →
  `RtNoise(nfft, sfreq, blocks)`; `append()` plus the `SpecCalculated`
  signal → `estimate_spectrum(block)`, which returns
  `std::optional<Eigen::MatrixXd>`; `start`, `stop`, `wait`, `isRunning` and
  `RtNoiseWorker` are removed.
- `RtHpi` (`dsp/rt/rt_hpi.h`, was `rt_hpis.h`) tracks the head position of a
  stream with no Qt: it keeps the newest `window` samples, fits the HPI coils
  every `hop` new samples, so the position is current to within one hop
  instead of one window, and starts each fit from the last accepted position.
  A fit with a mean coil error above `max_error` is returned but neither moves
  the head nor seeds the next fit; with fewer than three coil frequencies
  nothing is fitted. The MNE Scan HPI plugin uses it and fits every half
  window. Migration: `RtHpi(sensorSet)` plus `setModelParameters`,
  `setProjectionMatrix`, `setHpiDigitizer`, `append(data)` and the
  `newHpiFitResultAvailable` signal → `RtHpi(info, {.coil_frequencies,
  .window, .hop, .max_error})` and `update(data)`, which returns the fit when
  one is due; `accepted(fit)`, `head_transform()`, `set_projectors`,
  `set_coil_frequencies`, `order_coil_frequencies`, `set_info`, `set_window`,
  `set_max_error` and `reset()`; `restart`, `stop` and `RtHpiWorker` are
  removed.
- `EogRegression::apply()` finds the fitted channels by name in the info of
  the data, like `mne.preprocessing.EOGRegression.apply`. Before, it reused
  the row numbers of the fitted data and ignored the info, so data with
  another channel order was corrected on the wrong channels. Data missing a
  fitted channel is left unchanged with a warning.
- `filterChpi(data, info, sfreq)` removes the HPI coil frequencies of the
  measurement info (`FiffInfo::hpi_coil_freqs`); before, it only warned.
- The dsp library no longer uses or links Qt. Programs that got Qt through
  `mne_dsp` link it themselves. `Spectrogram::make_spectrogram` computes
  the windows on the global thread pool, each straight into its column,
  instead of one full-size matrix per task summed up afterwards; a window
  size of 0 is the default. Migration: `Spectrogram::makeSpectrogram` →
  `Spectrogram::make_spectrogram`; `SpectogramInputData`, `FilterObject` and
  `filterChannel` are removed; `computeFilteredAverage` takes the event type
  as `int`.
- Coherence and imaginary coherence list the edges of the network row by row,
  like every other metric. Before, the rows were added by parallel tasks in
  whatever order they finished, so `Network::edges()[k]` was a different
  channel pair from run to run.
- The connectivity library no longer uses or links Qt itself. The metrics run
  their trials on the global `mne::ThreadPool` instead of `QtConcurrent`, and
  correlation sums the trials in trial order, so it gives the same result on
  every run. `Network` and `ConnectivitySettings` are no longer registered
  with `QMetaType`. Programs that got Qt through `mne_connectivity` link it
  themselves. Migration: the protected per-trial helpers of the metrics
  (`PhaseLagIndex::compute` and the like) take a `std::mutex&` instead of a
  `QMutex&`; call `qRegisterMetaType<mne::Network>()` yourself before sending
  a `Network` through a queued Qt connection.
- The forward library no longer uses or links Qt itself. The MEG and EEG
  field computations run their source-space slices on the global
  `mne::ThreadPool` instead of `QtConcurrent`. Migration: `fwd_eeg_sphere_model.h`
  and `fwd_eeg_sphere_layer.h` no longer include `<QDebug>`; programs that got
  Qt through `mne_fwd` link it themselves.
- The mne library no longer uses or links Qt itself; its public headers spell
  `qint32` as `std::int32_t` (the same type, so callers compile unchanged).
  Programs that got Qt through `mne_mne` link it themselves.
- The fiff library no longer uses or links Qt, so `mne_fiff`, `mne_mne`,
  `mne_fwd`, `mne_dsp` and `mne_connectivity` no longer link Qt
  themselves (`mne_base` still does, for its logging). The machine
  identifier of a new file ID comes from `mne::hardware_addresses()` and
  skips interfaces without a hardware address instead of giving up on the
  first one; BrainVision CapTrak and EGI montages are read with
  `mne::read_xml_file()`; the `FiffExplain` table is compiled in by CMake
  instead of a Qt resource. Migration: `FiffDirNode::print(QTextStream&)` →
  `print(std::ostream&)`; `FiffEvokedFile::size()` returns `std::size_t`;
  `FiffCov` and `FiffEvokedSet` are no longer registered with `QMetaType`
  (Qt 6 registers types of signal arguments itself); programs that got Qt
  through `mne_fiff` link it themselves.
- The session state of `PolhemusCoregistration` keeps the probe station, and
  restoring a state without stations keeps the current assignment. Before,
  the probe station was lost and a missing entry swapped pen and tracker
  (station 1 became the tracker).
- The session state of `PolhemusCoregistration` stores each fiducial under
  its own name. Before, the LPA was stored as `NAS`, the NAS as `RPA` and the
  RPA as `CZ`; a state written by hand or another tool was read shifted.
- The Polhemus coregistration library (`mne_acq_polhemus`) no longer uses or
  links Qt. `AcquiredPoints` and `PolhemusCoregistration` are plain classes
  with snake_case members; events arrive through callbacks, and the session
  state is a `mne::JsonObject`. MNE Align wraps the points in a QObject
  (`AlignPoints`) that turns the change callback into its `pointsChanged`
  signal. Migration:
  - `AcquiredPoints`: `pointsChanged` signal → `set_on_changed(callback)`;
    `emitChanged()` → `notify_changed()`; `points()` returns
    `std::vector<DigitizedPoint>`; `hasFiducial`, `countOf`, `undoLast`,
    `removeFiducial`, `hasAllFiducials`, `setPosition`, `setTwinFiducial`,
    `clearTwinFiducial`, `hasTwinFiducial`, `twinFiducial`,
    `hasAllTwinFiducials` → `has_fiducial`, `count_of`, `undo_last`, … .
    `DigitizedPoint::label` is `std::string`, `identNumber` → `ident_number`.
  - `PolhemusCoregistration`: no `QObject` parent; every member is
    snake_case (`computeRegistration()` → `compute_registration()`,
    `penPosition()` → `pen_position()`, …); `acquiredPoints()` returning a
    pointer → `acquired_points()` returning a reference; the nine signals →
    the members of `PolhemusCoregistration::Listener`, set with
    `set_listener()`; `saveSessionState(QSettings&, prefix)` /
    `restoreSessionState(QSettings&, prefix)` → `session_state()` /
    `restore_session_state(const JsonObject&)`;
    `OpticalCalibSample::trackerPos`, `trackerOri`, `focusPoint` →
    `tracker_pos`, `tracker_ori`, `focus_point`.
- The acquisition FIFF bridge (`mne_acq_fiff`) no longer uses or links Qt:
  the recorder and the FIFF replay source write and read with standard C++
  streams and buffers.
- The MRI, iEEG and statistics libraries (`mne_mri`, `mne_ieeg`, `mne_sts`) no
  longer link Qt.
- `mne_base` no longer links Qt, so the libraries that do not use Qt
  themselves load without it. Without a sink, `mne::Log` prints every
  message itself (results to stdout, diagnostics to stderr, the log file
  and colours as before) instead of handing it to Qt's message handler; the
  new `Log::print()` prints a message that way. There is no bridge to Qt's
  message handler: the applications, tools, examples and tests log through
  `mne::Log` instead of `qDebug()` / `qInfo()` / `qWarning()` /
  `qCritical()`, and MNE Analyze and MNE Browse install a `Log` sink that
  writes to their log windows. Migration: `Log::install_qt_message_handler()`
  is gone, log with `mne::Log`; code that read library messages through Qt
  (`QTest::ignoreMessage`, `QTest::failOnWarning`, a custom
  `qInstallMessageHandler`) installs a sink with `mne::Log::set_sink()` or
  records them with `mne::LogCapture` (the test frames use
  `ScopedLogCapture` from `src/testframes/common/scoped_log_capture.h`).
- The LSL library (`mne_lsl`) and the `lsl://` source (`mne_acq_lsl`) no
  longer use or link Qt. Outlets, inlets, discovery and time correction run
  on the sockets of `mne_com`, stream infos are parsed with
  `mne::parse_xml()`, and new streams get their UUID and host name without
  Qt; the wire protocol is unchanged and still interoperates with liblsl.
  `mne_lsl` moves from the core to the support layer of the dependency
  policy, above `mne_com`.
  With this, no library outside `disp` and `disp3D` links Qt.
- `RtAveraging` is a synchronous streaming average with no Qt: `update(block)`
  cuts an epoch at every onset of the stim channel and returns the event
  codes whose moving mean of the newest `averages` epochs changed, read from
  `evoked()`. The running sum costs one epoch per update instead of summing
  the whole window, and is summed up afresh once per window so it does not
  drift. Fixes of the streamed result: a second onset of a code before its
  epoch was complete, an onset on the first sample of a block, and a pulse
  longer than 100 samples were lost or counted twice; an epoch whose
  pre-stimulus part lies before the first sample was averaged with zeros
  and is now dropped, like `mne.Epochs`. Another window length, baseline or
  rejection updates the evoked responses at once. Event codes are integers.
  The MNE Scan averaging plugin runs it on its processing thread, and each
  evoked set travels with the codes that changed it. Migration:
  `RtAveraging(numAverages, pre, post, baselineFromMs, baselineToMs,
  triggerRow, info)` plus `append`, the `evokedStim` signal and the setters →
  `RtAveraging(info, {.pre_stim, .post_stim, .trigger_channel,
  .trigger_threshold, .averages, .baseline, .reject})`, `update(block)`,
  `evoked()`, `settings()`, `set_settings()` and `reset()`; the baseline is
  in seconds and `reject` holds peak-to-peak limits without an `Active` key;
  `restart`, `stop` and `RtAveragingWorker` are removed.
- The MNE Scan connectivity plugin no longer warns on every network of a
  time-domain metric such as correlation, which has no frequency band to
  select, and computes each trial with the settings current when it arrives.
- `HpiFitResult` starts without head movement: `bIsLargeHeadMovement`,
  `fHeadMovementDistance` and `fHeadMovementAngle` were left uninitialized.
- `RtInvOp` is a synchronous streaming inverse with no Qt: it computes the
  MNE, dSPM or sLORETA source estimates of each block and follows each new
  noise covariance. It does the forward-only work once per channel set and
  applies the kernel in factored form, so a new covariance costs one
  channels × channels eigendecomposition plus the noise normalization
  instead of the SVD of the whitened gain: 130 ms instead of 3.1 s for the
  305 sample MEG channels and 7928 sources. The estimates equal those of
  `MNEInverseOperator` and `InvMinimumNorm` to 1e-6. The MNE Scan source
  localization plugin uses it on its processing thread, so the newest
  covariance applies to the next block, and localizes averages at SNR 3
  (lambda2 1/9) as `mne.minimum_norm.apply_inverse` does instead of SNR 1.
  Its CMNE path now gets the gain, covariances and data of the operator's
  channels; it got the gain of every forward channel and a source covariance
  vector where a matrix is expected. Migration: `RtInvOp(info, fwd)` →
  `RtInvOp(info, fwd, {.method = ..., .lambda2 = ...})`; `append(cov)` and
  the `invOperatorCalculated` signal → `update(cov)`, then `apply(data, nave)`
  for the source estimates; `restart`, `stop`, `setFwdSolution` (construct a
  new one), `RtInvOpWorker` and `RtInvOpInput` are removed.
- `MNEForwardSolution::pick_channels` and `pick_types` left the names of every
  channel in `info.ch_names`, so code matching channels by name against a
  picked forward solution still found the dropped ones.
- `Linalg::get_whitener`, used by `FiffCov::prepare_noise_cov`, takes the
  rank from the eigenvalues instead of a second SVD of the covariance: a
  305-channel covariance is prepared in 10 ms instead of 104 ms.
- The MNE Analyze Studio workflow test filtered the shared test recording and
  wrote its output into the shared test data, where `test_fiff_rwr`, running
  in parallel, listed the file and then failed to open it once removed. It
  now filters a copy in its own temporary directory.
- The frequency bins of the spectral connectivity metrics and whether they
  keep the per-trial spectra belong to each `ConnectivitySettings` instead of
  being process-wide statics, so two analyses (e.g. two MNE Scan plugins) no
  longer change each other's band, and a metric no longer resets the band of
  every other analysis to the whole spectrum. Changing the bins drops the kept
  spectra. Migration: `AbstractMetric::m_iNumberBinStart` /
  `m_iNumberBinAmount` → `settings.set_frequency_bins(start, count)` and
  `settings.frequency_bins()`; `AbstractMetric::m_bStorageModeIsActive` →
  `settings.set_keep_trial_data(keep)` and `settings.keeps_trial_data()`.
- With the per-trial spectra kept, coherence and imaginary coherence after a
  phase-lag metric (PLI, wPLI, USPLI, dwPLI) on the same trials skipped the
  power spectra the phase-lag metric does not compute and divided by an empty
  sum: the MNE Scan connectivity plugin showed wrong coherence after switching
  from a phase-lag metric.
- `RtConnectivity` is a synchronous streaming estimator with no Qt: it keeps
  a sliding window of trials, and each `update(trial)` computes only that
  trial's spectra, takes the oldest trial out of the running sums and returns
  the networks, which equal those of `compute_connectivity` for the trials in
  the window. The MNE Scan connectivity plugin runs it on its processing
  thread: it no longer copies all trials to a worker for every block, nor
  drops the trials that arrived while the worker was busy when the worker's
  copy came back. Migration: `RtConnectivity()` plus `append(settings)` and
  the `newConnectivityResultAvailable` signal → `RtConnectivity(settings,
  trials)` and `update(trial)`, which returns the networks; `networks()`,
  `set_trial_count`, `settings()` and `reset()`; `restart`, `stop` and
  `RtConnectivityWorker` are removed.
- `RtCov` is a plain class with no Qt that follows the noise as it changes.
  With a half-life, older samples count exponentially less (the weighted
  numpy.cov with aweights); without one, every sample counts the same. Each
  block is one rank update of the running mean and centred scatter, so memory
  no longer grows with the number of samples, and a large DC offset no longer
  costs precision: the old sums of raw outer products lost a fifth of a 1 nV
  covariance on a 10 mV offset. The MNE Scan covariance plugin uses a
  half-life of about its sample count and keeps estimating instead of
  starting over after each estimate. Migration:
  `RtCov(std::shared_ptr<FiffInfo>)` → `RtCov(const FiffInfo&, halfLife)`;
  `estimateCovariance(data, n)` → `update(data)`, then `covariance()`, which
  returns `std::optional<FiffCov>`, and `reset()` to start over.
  `RtCovComputeResult` is removed.
- Trigger detection (`dsp/rt/rt_detect_trigger.h`) uses standard C++ only.
  The gradient detector subtracted the first sample's value from every
  sample-to-sample change when asked to remove an offset, so on a trigger
  line idling above 0 V it missed flanks; a change has no offset, and the
  parameter is gone. Migration: `detectTriggerFlanksMax` /
  `detectTriggerFlanksGrad` / `toEventMatrix` are
  `detect_trigger_flanks_max` / `detect_trigger_flanks_grad` /
  `to_event_matrix`; a flank is a `TriggerFlank{sample, value}` instead of a
  `QPair<int, double>`, results are `std::vector` and `std::map` instead of
  `QList` and `QMap`, channel lists are `std::span<const int>`, and the
  gradient detector takes `FlankDirection::Rising`/`Falling` instead of the
  strings "Rising"/"Falling" and no `bRemoveOffset`.
- `FilterKernel` reports the pass band of low-pass and high-pass filters the
  right way round: a 100 Hz low-pass runs from 0 to 100 Hz, a high-pass from
  its cutoff to the Nyquist frequency. Before, `highpass_freq()` and
  `lowpass_freq()` were swapped for them, so the description read "100Hz to
  0Hz" and the filter design view showed a loaded low-pass as *from* 100 *to*
  0 Hz.
- `FilterKernel`, `FilterParameter`, `FilterIO` and `ParksMcClellan` use
  standard C++ only. `FilterIO` writes coefficients with all their digits,
  so they read back exactly, keeps spaces in filter names, and rejects a
  value that is no number. `FilterKernel::prepare_filter` no longer
  re-transforms the coefficients on every call. Migration:
  - `FilterKernel` methods are snake_case: `getName`/`setName` →
    `name`/`set_name` (`std::string`), `getSamplingFrequency` →
    `sampling_frequency`, `getFilterOrder` → `filter_order`,
    `getCoefficients` → `coefficients` (a const reference),
    `getDesignMethod`/`getFilterType` → `design_method`/`filter_type`,
    `getShortDescription` → `short_description`, `prepareFilter`,
    `applyConvFilter`, `applyFftFilter` → `prepare_filter`,
    `apply_conv_filter`, `apply_fft_filter`, and so on for every getter and
    setter. `designMethodIndex`/`filterTypeIndex` →
    `design_method_index`/`filter_type_index` (take `std::string_view`),
    `m_designMethods`/`m_filterTypes` → `design_methods`/`filter_types`.
    `FilterParameter::getName` → `name`.
  - `FilterIO::readFilter(QString, FilterKernel&)` → `read_filter(path)`
    returning `Expected<FilterKernel>`; `writeFilter(QString, kernel)` →
    `write_filter(path, kernel)` returning `Expected<void>`.
  - `ParksMcClellan` is no `QObject`; `FirCoeff` → `coefficients`, and the
    Remez exchange steps (`init`, `CalcParkCoeff2`, `Remez2`, ...) are
    private.
- Cosine FIR filters (`FilterKernel` with the "Cosine" design method) match
  MNE-C `mne_apply_filter` again: the lower band edge had no cos² taper but
  a hard step one half-width above the edge, so band-pass and high-pass
  filters were narrower than asked for. A cosine notch filter is the
  complement of the band-pass; it read past the end of an empty kernel
  before. Kernels of odd order were missing their centre tap, and a band
  above the Nyquist frequency wrote past the end of the frequency response.
- `MaxwellMovementComp` reads and writes MaxFilter head position files
  (`maxfilter -headpos`) like `mne.chpi.read_head_pos` and
  `write_head_pos`. Before, it wrote eight columns that MNE-Python cannot
  read, dropped error and velocity, and wrote a rotation whose quaternion
  had a negative scalar part as a different rotation. Migration:
  `readHeadPos(QString)` / `writeHeadPos(QString, ...)` are
  `read_head_pos(path)` returning `Expected<std::vector<HeadPosEntry>>`
  (an error for a line without ten values) and `write_head_pos(path, span)`
  returning `Expected<void>`; `HeadPosEntry` gained `dError` and
  `dVelocity`.
- `FineCalibration::write` writes bare channel numbers (`113`) like
  MaxFilter and `mne.preprocessing.write_fine_calibration`, not `0113`, and
  `read` rejects a line without 14 or 16 values like MNE-Python instead of
  skipping it. Migration: `read(QString)` / `write(QString)` take a
  `std::filesystem::path` and return `Expected<FineCalibration>` /
  `Expected<void>`; `findEntry(n, entry)` is `find(n)` returning a pointer
  or `nullptr`, `addEntry` is `push_back`, `gainVector` and
  `imbalanceMatrix` are `gain_vector` and `imbalance_matrix`.
- The MNE Scan HPI plugin offers the Neuromag VectorView coil-frequency
  presets again; its preset file has not been installed since the move to
  CMake, so the list was empty. `HpiSettingsView` now has them built in, and
  `loadCoilPresets()` returns whether the file could be read, keeps the
  presets if not, and refreshes the list for the loaded coils.
- `BrainVisionReader` decodes `.vhdr` and `.vmrk` files like MNE-Python:
  UTF-8, Windows-1252 for `Codepage=ANSI`, and Latin-1 when the bytes are
  not valid in that encoding. Latin-1 headers from older recorders kept raw
  bytes, so a `µV` unit was not recognised and those channels were read
  10^6 times too large.
- New `BASELIB::latin1_to_utf8(text)` and `BASELIB::is_utf8(text)` for
  headers stored in Latin-1 (EDF) or of unknown encoding.
- The BIDS format readers use std types, and `mne_bids` no longer links Qt
  itself. Migration:
  - `AbstractFormatReader`, `EDFReader`, `BrainVisionReader`: `open()` takes a
    `std::filesystem::path`; `getInfo`, `readRawSegment`, `getSampleCount`,
    `getFrequency`, `getChannelCount`, `toFiffRawData`, `formatName`,
    `supportsExtension` are `info`, `read_raw_segment`, `sample_count`,
    `sfreq`, `channel_count`, `to_fiff_raw_data`, `format_name` (returns
    `std::string_view`) and `supports_extension` (takes
    `std::string_view`). `read_raw_segment` takes `long` sample indices.
  - `EDFReader::getAllChannelInfos`/`getMeasurementChannelInfos` and
    `BrainVisionReader::getChannelInfos`/`getMarkers` are
    `all_channel_infos`, `measurement_channel_infos`, `channel_infos` and
    `markers`, returning `const std::vector<...>&` instead of a `QVector`
    copy.
  - `EDFChannelInfo`, `BrainVisionChannelInfo` and `BrainVisionMarker` hold
    `std::string` fields in UTF-8; `toFiffChInfo`, `toSi`, `unitScale`,
    `isVoltageUnit` are `to_fiff_ch_info`, `to_si`, `unit_scale`,
    `is_voltage_unit`.
- FIFF annotation channel names and extras, and `FiffAnnotations::read_json`/
  `write_json`, use `BASELIB::JsonDocument` instead of Qt's JSON classes; the
  files are unchanged. The helpers in `fiff/fiff_annotations_json.h` are now
  `names_to_json`, `names_from_json`, `extras_to_json` and `extras_from_json`
  and take or return `BASELIB::JsonArray`/`JsonObject`.
- The inv library no longer uses or links Qt; it reads the CMNE model
  metadata with `BASELIB::JsonDocument`. Migration, per class:
  - `InvMinimumNorm(inverse, lambda, method)` and `setMethod(method)` take
    `std::string_view`; `doInverseSetup` takes `int`. Pass
    `method.toStdString()` for a `QString`.
  - The convenience functions are snake_case and use std types:
    `apply_inverse_epochs(std::vector<MatrixXd>, ...)` returns
    `std::vector<InvSourceEstimate>`, `apply_inverse_raw`, `apply_forward`,
    `estimate_snr`, `compute_whitener` and `compute_source_psd` return
    `std::pair`, `compute_source_band_power` takes and returns `std::map`
    keyed by `std::string`; `method` is a `std::string_view`.
  - `InvVolumeSourceEstimate`: `set_shape(Eigen::Vector3i)`, `shape()`,
    `has_shape()`, `to_volume()`, `centre_of_mass()` (was `setShape(QVector)`,
    `hasShape`, `toVolume`, `centreOfMass`).
  - `InvLabelTimeCourse::extract` takes the mode as `std::string_view`.
  - `activeVertices` of `InvMxne`, `InvGammaMap` and `InvTfMxne` results,
    `InvTrapMusic::compute` results and the RAP-MUSIC dipole lists are
    `std::vector`; `InvLCMV::applyLCMVEpochs`/`InvDICS::applyDICSEpochs`
    take and return `std::vector`; `InvBeamformer::kind`, `srcType` and
    `subject` are `std::string`.
  - `InvHpiModelParameters` takes the coil frequencies as
    `std::vector<int>` and is a plain value type with defaulted `==`;
    `HpiFitResult::hpiFreqs`/`errorDistances` are `std::vector`, and
    `sFilePathDigitzers` is now `digitizerFile` (`std::filesystem::path`).
  - `InvDipoleFitSettings` file names, `projnames`,
    `InvDipoleFitData::setup_dipole_fit_data` and `bemname`, and
    `InvDipoleFit::fit_dipoles(_raw)` data names are `std::string` (UTF-8).
  - `InvCMNESettings::onnxModelPath` and `InvCMNE::applyCmne` take a
    `std::string`.
- `InvEcdSet` is a `std::vector`-backed container: `addEcd(ecd)` and
  `set << ecd` become `push_back(ecd)`, `empty()`, `begin()` and `end()`
  are new, `size()` returns `int`, and `dataname` is a `std::string`. The
  index operator no longer returns the first dipole with a warning for an
  index past the end (it could not on an empty set); like `std::vector` it
  requires a valid index. The header no longer includes `QList`/`QString`.
  Migration: `set.addEcd(ecd)` becomes `set.push_back(ecd)`,
  `set.dataname.isEmpty()` becomes `set.dataname.empty()`.
- `mne_fs` no longer links Qt Core. Migration: targets that used Qt only
  through `mne_fs` link `Qt::Core` themselves.
- `MNEMghTag` is a plain struct whose `data` is a `std::vector<std::byte>`
  instead of a `QByteArray`, and `MNEMghTagGroup::tags` holds the tags by
  value (`std::vector<MNEMghTag>`) instead of through `std::unique_ptr`.
  The FreeSurfer surface, curvature and tag readers behind
  `MNESourceSpace::load_surface` use `std::ifstream` instead of `QFile`,
  and `filter_source_spaces` runs its per-hemisphere work on `std::jthread`
  instead of `QtConcurrent`. `find_source_space_hemi()` returns `int`.
  Migration: `tag->data.constData()` becomes `tag.data.data()`.
- `MNESourceSpace::load_surface` refuses surface and curvature files whose
  vertex, triangle, quad or value counts are negative or exceed the file;
  a negative count used to throw `std::bad_alloc` out of the reader, and a
  huge one allocated memory for data the file did not hold.
- New `MNEChSelection::these(name, channels)` and
  `MNEChSelection::assign_channels(chs, deriv = nullptr)` (MNE-C
  `mne_ch_selection_these`, `mne_ch_selection_assign_chs` and
  `mne_ch_selection_assign_chs_info`) build a channel selection and match it
  to a recording; they were private helpers of the dipole fit. The retry
  that matches a channel by the part of its name before a dash (`EEG 001`
  for `EEG 001-REF`) compared the whole name again and never matched; it now
  matches like MNE-C. `mne_ch_selection.h` no longer includes `QString`.
- `MNEChSelection::ndef` is gone (use `chdef.size()`), and `nchan` is the
  function `nchan()` returning `chspick.size()` instead of a count kept next
  to the picked names. Migration: `sel.nchan` becomes `sel.nchan()`; a
  selection built by hand sets `chspick` (and `pick`) instead of `nchan`.
- `MNEChSelection::nderiv` is the function `nderiv()` counting the entries of
  `pick_deriv` that pick a derivation. A selection built by hand used to read
  no derived channels unless it also set the count. Migration: `sel.nderiv`
  becomes `sel.nderiv()`; drop assignments to it.
- `mne/mne_types.h` holds only the MNE-C constants and no longer includes
  20 other headers (fiff stream, projection, covariance, CTF compensation,
  layout, events, filter, ...) and `<QStringList>`. `MNE_DEFAULT_TRIGGER_CH`
  is a `std::string_view` and `MNE_ENV_TRIGGER_CH` a `const char*` constant
  instead of macros; the unused `MNE_ENV_ROOT` is gone. Migration: include
  the headers you use (for example `mne/mne_proj_op.h`) yourself.
- `MNEMshDisplaySurface` loses `user_data` and `user_data_free`, and
  `mne_types.h` loses `mneUserFreeFunc`: MNE-C's `mne_analyze` cached a contour
  map there, nothing in mne-cpp set them. Migration: keep per-surface state in
  your own map keyed by the surface.
- A default-constructed `MNEMshLight`, `MNEMshPicked` or `MNEMshColorScaleDef`
  is zero-initialised (light off at the origin, vertex 0, empty scale); their
  members used to hold whatever was in memory. The `MNEMshLight` constructor
  takes `state` as a `bool`.
- `MNEProjOp` tells MEG, EEG and stimulus channels apart by the name prefix
  (`MEG...`, `EEG...`, `STI...`) like MNE-C. It used to match the text anywhere
  in the name, so a projector zeroed its weights on channels such as `REF_EEG`
  or `TRIG_STI` and could classify an item as EEG.
- `InvDipoleFitData::print_fields` writes to a `std::ostream` instead of a
  `QTextStream`; `inv_dipole_fit_data.h` no longer includes Qt's text stream.
- `MNESourceSpace::filter_source_spaces` writes the omitted points to a
  `std::ostream`, one `%10.3f %10.3f %10.3f` line per point like MNE-C (the
  `--mindistout` file of the forward solution padded its separators too). With
  threads, both source spaces wrote to the stream at once and their lines could
  interleave; each now logs into its own buffer, so the file matches a serial
  run.
- `MNEProjOp::report`, `MNEProjOp::report_data` and `MNESssData::print` write
  to a `std::ostream` instead of a `QTextStream` and print exactly what MNE-C
  prints (`%-10s` channel names, `%10.5g` weights). The library logs these
  reports through `BASELIB::Log` instead of writing to `stderr`. Migration:
  `QTextStream s(&str); op.report(s, tag);` becomes
  `std::ostringstream s; op.report(s, tag);`.
- `mne_doc_shots` no longer captures a window before its pending timers have
  run: when grabbing a frame was slower than the settle time, a repaint that
  fell due during the grab was skipped, so screenshots on a loaded machine
  could show an earlier state and differ between runs.
- `MNEMeasData` and `MNERawData` find the trigger channel (`STI 014` or
  `MNE_TRIGGER_CH_NAME`) with `FIFFLIB::same_channel`, like every other
  channel lookup: spaces and case are ignored.
- `FiffStream::read_rt_tag` is gone: nothing called it, and the real-time
  server reads its socket with `read_tag_info(false)` and `read_tag_data`.
- `fiff/fiff.h`, `connectivity/connectivity.h` and `mne/mne.h` are umbrella
  headers for their library.
- `lsl://?simulate=1` publishes a synthetic EEG session as an LSL stream
  (`channels=`, `sfreq=`, `seed=`) and reads it. It used to fail for want of a
  stream.
- `ChannelDataView` draws magnetometers at their own default scale (1.2 pT);
  they used the gradiometer scale, 33 times larger, so the traces of
  magnetometer systems such as BabyMEG looked flat.
- `mne_fix_stim14` does what MNE-C's tool does: in place, `STI 014` gets the
  range 1 and keeps the low byte of its 16-bit samples; `--32` keeps the low
  16 bits of `STI101` and `STI201`. It used to rebuild `STI 014` from
  `STI 001` to `STI 006` into a copy, with a threshold the calibrated lines
  never reached, and so cleared `STI 014`. A refused file stays unchanged and
  the tool exits with 1. Migration: `mne_fix_stim14 --raw in.fif --out
  out.fif` becomes `cp in.fif out.fif && mne_fix_stim14 out.fif`.
- `mne_toggle_skips` turns skips off and on as MNE-C does, by renaming
  `FIFF_DATA_SKIP` to `FIFF_MNE_DATA_SKIP_NOP` and back. It used to write the
  negated skip count in host byte order, which a skip of one buffer read back
  as -1 and others as garbage.
- The MNE Scan acquisition plugins keep streaming when a block is
  overwritten before they read it (the computer was busy); they used to stop
  for good.
- The raw data browser of MNE Analyze Studio saves samples at their true
  scale; it divided them by the channel range (3276.8 for most channels of
  the sample data).
- `mne_anonymize` writes replacement texts with characters outside ASCII
  whole; it cut each of them short by one byte per such character, leaving
  invalid UTF-8 (a HIS ID `Jörg-Müller-ß` became `Jörg-Müller`).
- `mne_anonymize --help` names the value of `--measurement_date` and
  `--subject_birthday` a date and of the two offsets a number of days; the
  first two were swapped.
- RAP-MUSIC takes the vertices of every source space of the forward solution;
  with a single (volume) space it read a second hemisphere that does not exist
  and returned estimates without vertices.
- The Options tables of the command-line tool manual pages list the options
  the tools have (`mne_compute_mne`, `mne_inverse_operator`,
  `mne_make_source_space`, `mne_convert_surface` and others documented
  options that do not exist or missed ones that do).
  `scripts/doc/sync_tool_options.py` rewrites them from `--help`; `--check`
  lists differences.

## [2.4.0] - 2026-10-27

**Theme: correctness you can check.** v2.4.0 compares MNE-CPP against
MNE-Python 1.11 wherever both compute the same thing. That comparison found and
fixed more than 20 numerical defects in inverse, forward, beamformer, filtering
and spectral code and more than 200 other bugs. The release adds sEEG/ECoG
support, about 60 new MNE-Python ports, a WebAssembly renderer that matches the
desktop, and a signing pipeline for the Windows and macOS installers. 970
commits since v2.3.0.

This release replaces the v2.4.0 tag of 2026-10-22, which was withdrawn before
its Windows downloads could be signed.

### Highlights

- **Code signing** — every Windows executable and DLL carries a version
  resource with product name MNE-CPP and the release version, checked before
  each SignPath request against the artifact configurations in `.signpath/`.
  The macOS apps, `.dmg` images and installer are Developer ID signed and
  notarized. The Windows downloads of 2.4.0 are not yet Authenticode signed;
  signed Windows builds follow with 2.4.1 once the SignPath certificate is
  issued. The
  [code signing policy](https://mne-cpp.github.io/code-signing-policy/) states
  what is signed, by whom, and what the applications send over the network.
- **Connected documentation** — the manual, API reference and examples link to
  each other by scientific topic; the examples page can be filtered by task,
  recording type, level and library; a new Get Started guide builds a first
  program against an installed MNE-CPP, and every example states what it
  computes.
- **sEEG and ECoG** — new `mne_ieeg` library (implantations, leads, bipolar
  montages, projection of contact values onto the cortex). MNE Inspect draws
  and picks depth and grid electrodes from BIDS `*_electrodes.tsv` and paints
  per-contact values onto the brain, on the desktop and in the browser.
- **Validated against MNE-Python** — about 60 cross-validation test suites
  compare MNE-CPP with MNE-Python 1.11, SciPy, NiBabel and MNE-BIDS on committed
  reference values, from FIFF reading to inverse solutions. A versioned
  inventory lists, for 443 MNE-Python functions, whether MNE-CPP has an
  equivalent, a partial port or nothing yet, with the test that proves it.
- **Inverse and forward results corrected**:
  - Minimum-norm kernels were 0.8 % off.
  - eLORETA was off by a factor of 2 to 4; loose eLORETA was 24 % off.
  - Loose dSPM norms were 17 % off.
  - LCMV/DICS whitening was wrong.
  - The sphere-model forward crashed.
  - Magnetic-dipole fits ended 18 mm off.
  - Details are listed under *Fixed*.
- **File formats corrected**:
  - EDF channels were scaled by 1e6, and BDF was decoded as 16-bit.
  - MNE Browse saved EEG/EOG/STI channels 3276.8 times too large.
  - FIF event files were written scrambled.
  - Raw files with acquisition skips crashed.
  - FIFF writes used host byte order.
- **New MNE-Python ports** — FIR filter design (`create_filter`, `filter_data`,
  `firwin2`), ECG/EOG detection and projectors, Welch, multitaper and Morlet
  PSD/CSD/TFR, muscle and amplitude annotation, EOG regression, permutation
  t-test, `combine_evoked`, `apply_forward`, `compute_proj_evoked`,
  `estimate_snr`, `grade_to_vertices`, `grow_labels`, event utilities and six
  digitizer formats.
- **3D in the browser** — WebAssembly and OpenGL now use the same rendering path
  as the desktop. A long-standing cause of garbled or blank WebGL frames is
  fixed. Source-estimate animation is about twice as fast and picking is about
  1000 times faster.
- **MNE Scan** shows the head-movement path from continuous HPI in 3D.
- **MNE Analyze** gains event durations and trigger codes, averaging per
  condition, and saving of averages.
- **Documentation you can run** — every public class has a compiled, tested
  example (29 new example programs). The API reference has zero Doxygen
  warnings. Manual screenshots are generated by CI from the current build.
- **Trustworthy releases** — signed Windows installers and archives, signed and
  notarized macOS disk images, published SHA-256 checksums, and CI that
  installs MNE-CPP on clean Linux, macOS and Windows machines following the
  build guide.

### New library: `mne_ieeg`

- `IeegImplantation`:
  - Groups contacts into leads.
  - Reads and writes the BIDS iEEG `group` and `dimension` columns.
  - Transforms between coordinate frames.
  - Supports declared lead types (depth, strip, grid).
- `IeegReference` builds bipolar montages along each lead, named as in
  MNE-Python (`LA1-LA2`), as a sparse derivation matrix.
- `IeegSurfaceMap` projects contact values onto the cortex like
  `mne.stc_near_sensors` (sum, single, nearest and weighted modes).
- Example `ex_ieeg`.

### New APIs

**Reading and writing data**
- `FiffExplain` names FIFF tag kinds, block kinds, units, unit multipliers
  and channel kinds; `FiffDirNode::print` writes the block tree to a stream.
- Digitizer readers on `FiffDigPointSet`:
  - Polhemus Isotrak (`.elp`/`.hsp`/`.eeg`) and Polhemus FastSCAN.
  - BrainProducts CapTrak (`.bvct`).
  - EGI MFF.
  - Localite (`.csv`).
  - Neuroscan (`.dat`).
  - `transformToHead`.
- Head → MNI → Talairach transforms (`FiffCoordTransSet::readMniTransform`,
  `headToMni`, `mniToTalairach`); `mne_collect_transforms --mgh`.
- Events (`FiffEvents`): `pick`, `merge`, `count`, `concatenate`,
  `find_stim_steps`, `make_fixed_length`.
- Channels:
  - `channel_indices_by_type`, `pick_channels_regexp` and
    `pick_data_channels`.
  - Every MNE-Python channel type, including seeg, ecog, dbs, fNIRS and eye
    tracking.
- `FiffEvoked::combine` (`combine_evoked`), `FiffEvokedSet::save`,
  `FiffProj::compute_from_evoked`, `FiffCov::read` without exceptions, and
  covariance from epochs already in memory.
- HPI coil frequencies are read from the measurement info.
- MNE-C formats: layouts (`.lout`), event lists, derivations (`MNEDerivSet`),
  and morph maps (`MNEMorphMap`, used by `mne_make_morph_maps`).
- BEM solutions written by MNE-CPP are readable by MNE-C and MNE-Python.

**Source estimation**
- `applyForward`, `estimateSnr`, `MNEForwardSolution::convert_to_surf_ori`
  and `MNESourceSpace::gradeToVertices`.
- `InvSourceEstimate::writeHemispherePair` writes MNE-Python-compatible
  `-lh.stc`/`-rh.stc` files, also for LCMV and DICS results.
- The MNE-C minimum-norm quantities: eigenfield projection, SNR, lambda² and
  predicted data.

**Signal processing and statistics**
- `FirFilter::designMne`, `filterData` and `firwin2`, with window choice.
- `ArtifactDetect`: `computeProjEcg`/`computeProjEog` and `peakFinderMne`.
- `setEegReference` can add an average-reference projector instead of changing
  the data.
- Morlet wavelets (`MorletTfr::buildWavelet`), multitaper TFR on arrays,
  DPSS with `sym`/`lowBias` and concentration ratios, and Welch with DC
  removal.
- Statistics:
  - Permutation t-test.
  - `StatsAdjacency::combine` and `chain`.
  - Benjamini-Yekutieli FDR (`negcorr`) and reject masks.
  - `Numerics::chi2Isf`.
- `FsLabelUtils::growCircularLabel` (`grow_labels`). `KMeans` matches MATLAB
  for start centroids, Hamming distance and empty clusters.

**Workflows (MNA)**
- The graph executor runs verification checks and records provenance:
  versions, host, a SHA-256 hash per input, and timing.
- Parameter expressions support comparisons.

**Display**
- `BrainView`:
  - Electrodes: `setElectrodes`, `setElectrodeValues` and the
    `electrodeContactClicked` signal.
  - `setHeadMovementPath`, `takeScreenshot` and `setAutomatedRotation`.
- `RtFiffRawView` shows a crosshair with the value under the cursor.
  `ChannelDataView::renderToImage` renders traces without a GPU.
- Events carry a duration and a trigger code (`addRangedEvent`,
  `setEventDuration`, `setEventCode`).
- `MNELogger::setLogFile`. Debug and info messages go to stdout; warnings and
  errors go to stderr.

### Applications

**MNE Scan**
- Shows the head-movement path from continuous HPI fitting in the 3D view.
  Coil frequencies are taken from the recording. Digitizer points appear when
  the HPI view opens.
- Writes a log file. Plugin load errors are reported, and `MNE_SCAN_PLUGIN_DIR`
  overrides the plugin location.
- The clustered-MNE plugin is renamed `rtclustmne` and accepts unclustered
  forward solutions.
- Robustness:
  - Survives configurations naming unknown plugins.
  - Plugins stop cleanly before any data arrived.
  - Saving to an unwritable path is reported.
  - The dark theme and font are bundled again.

**MNE Analyze**
- Events have a duration, a trigger code and a type. Ranged annotations are
  drawn as bands, and codes are shared between instances.
- Averaging computes one evoked response per trigger code. *Save average* is
  implemented.
- Opens BEM files under any name and `.dip` dipole files.
- *View ▸ Plugins* menu. Automated 3D rotation works.
- Raw and event export work in the browser build.

**MNE Inspect** (desktop and browser)
- sEEG/ECoG electrodes, *File ▸ Load Electrode Values…*, dipoles placed in
  MRI coordinates.
- View layout and zoom are restored when you reopen a session.

**MNE Analyze Studio**
- Offline mode, a workflow preview, and FIFF files opening in the raw browser
  on Linux.
- Kernel and skill errors are reported instead of failing silently.

**MNE Browse**
- Event markers use the colours chosen for each event type.

**Command-line tools**
- `mne_edf2fiff` converts through the corrected EDF reader.
- `mne_eximia2fiff` works again; every conversion used to fail.
- `mne_prepare_bem_model` and `mne_setup_forward_model` write BEM solutions
  that other tools can read.
- `mne_make_morph_maps` writes real morph maps. `mne_make_derivations` writes
  the MNE-C format.
- `mne_collect_transforms` collects the full transform chain.
  `mne_transform_points` accepts multi-transform files.
- `mne_dipole_fit` honours `--grid`, the guess radius and `--magdip`.
- `mne_process_raw`'s grand average now matches MNE-C.
- Every tool returns a non-zero exit code on failure and writes errors to
  stderr.

**Real-time**
- `mne_rt_server` writes the UTC offset correctly, and the real-time client
  calibrates CTF compensators like the file reader.
- LSL streams are found on the same machine without multicast routing.

### Fixed

**Source estimation**
- Minimum-norm kernels:
  - 0.8 % off: the wrong noise eigenvalues were dropped.
  - eLORETA read its eigenfields transposed (off by a factor of 2 to 4).
  - Fixed-orientation dSPM/sLORETA had an empty noise normalisation.
  - The depth prior summed per channel instead of per source.
- Loose inverses on a Cartesian forward silently became loose = 1 (dSPM norms
  17 % off). Loose eLORETA lacked a renormalisation step (24 % off).
- Fixed-orientation solutions:
  - Forward reads used vertex instead of patch normals (1-2 % error).
  - Inverses built from free-orientation forwards were wrong.
  - `force_fixed` reads overwrote left-hemisphere rows.
- The sample-covariance whitener kept rank 58 of 360. CMNE whitening dropped
  every MEG direction.
- Beamformers:
  - Loading factor wrong.
  - `pick_ori="normal"` gave an empty filter.
  - NAI normalisation and rank handling wrong.
  - The whitener was transposed.
  - Max-power orientation signs were flipped.
  - LCMV used the wrong channels when the evoked channel order differed.
- Label-restricted inverses offset right-hemisphere vertices and kept one
  orientation instead of three.
- Sparse solvers:
  - MxNE stopped 43 % above the optimum.
  - Gamma-MAP pruned too early.
  - TF-MxNE converged short.
  - TRAP-MUSIC missed sources.
  - RAP-MUSIC read out of bounds.
- CMNE re-weighted the wrong quantity.

**Forward modelling and dipole fitting**
- Every sphere-model forward computation crashed.
- MEG/EEG gradients were stored in the wrong matrix.
- Magnetic-dipole fits computed fields at EEG electrodes and fitted current
  dipoles (ending 18 mm off).
- Icosahedron downsampling used the wrong base: only 63 of 2562 vertices
  matched.
- Volume source spaces listed excluded points.
- Volume centre of mass swapped x and z.
- Dipole fit:
  - Skipped or doubled the SSP projection.
  - The baseline used the end time for both bounds.
  - `--grid` and the guess radius were ignored.
  - MNE Analyze defaulted the sphere radius to 0.09 mm.
- On Windows, the Berg-Scherg sphere fit converged to a worse minimum.

**Preprocessing, epochs and averaging**
- SSP vectors from raw data spanned the wrong subspace. Covariance removed the
  grand mean instead of the evoked response, and ignored rejection limits.
- Epochs started one sample early. Baselines dropped the stimulus sample.
- Epoch rejection with a limit for only some channel types (e.g. gradiometers)
  rejected every epoch.
- Averages dropped their last sample, and the real-time average mixed stale
  pre-stimulus data across trigger codes (12 % error).
- Saved filtered raw files were shifted by half the filter length, and trigger
  channels were low-pass filtered with the data.
- SSS swapped its internal and external bases. Fine-calibration files now use
  the Elekta format.
- Spectra:
  - Morlet power was about 88 times too large.
  - PSD/CSD scaling and DC handling were wrong.
  - Real-time noise PSD used |X| instead of |X|².
- The surface Laplacian was centred on the electrodes instead of the head
  sphere.
- Standard montages used invented positions; they now use MNE-Python's
  `standard_1005`.
- Statistics:
  - The one-tailed cluster threshold was wrong.
  - The TFCE grid was wrong.
  - p-value tails below 1e-16 were wrong.
  - FDR ignored `alpha`.
  - Permutation p-values left out the observed statistic.
- Connectivity: correlation did not return Pearson r, and node positions came
  from the wrong channel.

**Files**
- `FiffDirNode::print` split every fragment into its own log line.
- EDF/BDF:
  - Every EDF channel was divided by 1e6.
  - Padded header fields read as 0.
  - BDF was decoded as 16-bit.
  - Channel kinds were wrong.
- BrainVision: unknown units read as zero, channel types were wrong, and ASCII
  files were read as binary.
- BIDS:
  - Electrode positions were attached to the wrong channels.
  - Units were wiped.
  - `recording` was written as `rec`.
  - Run numbers were padded.
  - The digitizer frame was wrong.
- FIFF:
  - Writes used host byte order.
  - UTF-8 strings were truncated.
  - Saving picked channels twice and calibrated evoked data twice.
  - Event files were scrambled.
  - The UTC offset and the inverse source unit were lost.
  - Old-style evoked files could not be read.
  - Corrupt tags were read out of bounds.
  - Files with acquisition skips or no data crashed.
- CTF compensation: the inverse transform was wrong, calibration was
  re-applied on write, and partial reads were returned silently.
- FreeSurfer:
  - Surface normals were overwritten instead of summed (affects
    `mne_surf2bem`).
  - Quad surfaces were scrambled.
  - Curvature or truncated files crashed the reader.
  - Asking for a hemisphere that was not loaded crashed.
- MRI: truncated `.nii.gz` files looped forever, and the Talairach transform
  frames were wrong.

**Applications**
- macOS (Apple silicon): the apps of the dynamic package and the installer were
  killed at launch because packaging invalidated their signatures.
- macOS and Linux dynamic packages: `resources` (layouts, styles, server
  configuration) was a link to the build machine instead of the files.
- macOS packages only started on the build machine's macOS (26); they now
  run on macOS 14.4 and later, the minimum of the bundled Qt.
- MNE Browse:
  - Saved EEG/EOG/STI channels 3276.8 times too large.
  - Could overwrite its own input.
  - Wrote empty annotation and event files.
  - Annotation durations grew on every save.
- MNE Analyze and MNE Scan: the butterfly plot showed an empty (on some screens
  magenta) area instead of the averages, and its screenshots were empty.
- MNE Analyze:
  - Events: event files never opened, trigger detection found no onsets, and
    reselecting a recording discarded its events.
  - Coregistration paired fiducials by position, ran ICP widgets from a
    worker thread, and read weights as 0 in decimal-comma locales.
  - Crashes fixed: adding an average without a recording, jumping to an event
    with nothing selected, channel selection, and a 13 GB allocation from an
    uninitialised pointer.
- MNE Scan:
  - Crashed on shutdown and on unknown plugins.
  - Reported 4294967295 channels before the channel info arrived.
  - Took screenshots of the wrong view.
  - Did not restore scalings.
- The real-time raw view drew markers offset after the buffer wrapped. The
  butterfly view compressed long averages. The spectrum view drew upside
  down. Several settings views lost their values without a settings file, and
  colour dialogs turned items black on *Cancel*.
- 3D view:
  - Thresholded source estimates showed the colormap's zero colour instead of
    the cortex.
  - Real-time sensor colouring never reached the head.
  - Dipoles were about 4 cm off in MRI coordinates.
  - Screenshots were written to `/`.
- Coregistration: the ICP nasion pin pulled exact alignments 25 mm off;
  optical calibration ended 24 mm RMS off.
- `FiffFileSharer` never delivered files (MNE Scan → MNE Analyze hand-over).

### Performance

- Source-estimate animation on two pial surfaces: 4.4 → 1.9 ms per frame.
  Hover highlighting: 10 ms → under 1 µs. Ray picking: 1.6 ms → about 1 µs.
- FIR filtering uses power-of-two FFTs (a test filter went from 13 s to 18 ms).
  The Hilbert envelope is FFT-based instead of O(n²).
- The browser build no longer re-uploads geometry every frame.

### For developers

**Breaking changes**
- Renamed:
  - macOS and Linux deploy with `scripts/deploy/deploy.sh`; `deploy.bat` is
    Windows only.
  - disp3D types live in the `DISP3DLIB` namespace; `PickResult` is now
    `RayHit`.
  - MNE Scan plugin `rtcmne` is now `rtclustmne` (`RtClustMne`).
- Changed defaults:
  - `FiffCoordTrans::read` returns the first transform in a file; use
    `readTransform(from, to)` to choose one.
  - `MNEForwardSolution::read` keeps bad channels by default.
  - `WelchPsd` removes the DC by default, and CSD no longer returns the DC bin.
  - `KMeans` uses the "singleton" empty-cluster action.
  - `StandardMontage` positions are now MNE-Python's.
- Changed values:
  - ECoG/sEEG/DBS channel kinds use the FIFF-standard values 902/802/803.
  - The BIDS entity is written as `recording`.
- Changed signatures:
  - FIFF writers, `checkIntegrity()` and `FiffEvokedSet::compensate_to` return
    `bool`.
  - Ownership-transferring factories return `std::unique_ptr`.
  - `CircularBuffer` cannot be copied.
- Removed:
  - `ElectrodeArray`/`ElectrodeContact`/`ElectrodeLayout` (use
    `IeegImplantation`).
  - `EDFReader` scale factor and `mne_edf2fiff --scaleFactor`.
  - `MNEHemisphere::getTriCoords`.
  - `FiffDirNode::explain`/`explain_block`/`get_tag_explanation`/
    `get_unit_name` and `FiffExplainEntry` (use `FiffExplain`).
  - mne_browse `MnxProject` (use the MNA project container).
  - Several unused internals.
- MNE Scan's bad-channel resource is renamed `babymeg_bad_channels.txt`. The
  MNE Analyze event shared-memory key is versioned.

**Quality**
- Every compiler warning is an error on all platforms, including the
  WebAssembly build.
- The source tree is formatted with clang-format 21.1.8 (one reformat commit,
  ignored by `git blame`), and clang-tidy findings may not grow.
- No raw `new`, `NULL`, C-style casts, `printf` or numeric `#define`s remain.
  Ownership uses smart pointers.
- Tests:
  - 34 tests that had never run in CI now run, and 26 unregistered tests were
    found.
  - Every test is registered with a label and a timeout.
  - Tests run against both the oldest and the newest supported Qt.
- Line coverage: libraries 89 %, applications 56 %, tools 61 %. Library branch
  coverage: 65 %.
- A layering check keeps the libraries free of dependency cycles.

**Build and release**
- Qt 6.10.0 to 6.12.0, Emscripten 6.0.12, ONNX Runtime 1.31.0. Versions are
  kept in `src/external/external_deps.env`.
- `doc/wiki/Release-Process.md` describes:
  - A release-candidate check before every release.
  - Windows Authenticode signing through SignPath, and macOS signing and
    notarization.
  - `SHA256SUMS` with per-file signing status.
  - Verification of the published downloads on all three platforms.
- A weekly onboarding job follows the build guide on clean Linux, macOS and
  Windows machines. It found three setup bugs, fixed in this release.
- `SECURITY.md` added.

### Documentation

- 29 new example programs, compiled and run by CI. Every public class has an
  example snippet in its API page; internal types show the examples that
  exercise them.
- The API reference builds with zero Doxygen warnings (1,726 fixed).
- Manual screenshots are generated from the current build in CI and compared
  against reference images.
- The website build uses a patched `braces` (nesting-depth bound for
  GHSA-vfj7-8cjw-p6xm, which upstream has not fixed), `follow-redirects`
  1.16.1 and `launch-editor` 2.14.2.
- The website fails to build on broken links or missing images, and has a
  generated quality page.
- The build guide is complete for all three platforms; CI runs exactly the
  commands it shows.

### Contributors

Christoph Dinh, Eric Larson (leaner CI on staging, #1013), ag-fieldline (FIFF
files without raw data no longer crash, #1003); dependency updates by
Dependabot.

## [2.3.0] - 2026-06-13

### Highlights

- **MNE Inspect multimodal visualization** — Unified `MultimodalScene` integrating sEEG depth electrodes, ECoG grids/strips (`ElectrodeObject`), MRI orthogonal slices (`SliceObject`), cortical surfaces with STC overlays, dipoles, connectivity arcs, and sensor locations; cross-modality picking with shared `PickResult` and timeline; data-driven colormap controls.
- **MNE Scan production hardening** — Plugin audit, real-time CMNE wiring (MNE/dSPM/sLORETA/CMNE method selector), recording/replay/resume, quickstart/hardware/deployment documentation, packaging refinements.
- **MNE Analyze cortical workflow** — FreeSurfer surface plugin, STC overlay with threshold/mid/max colormap and time slider, vertex picking and timecourse display.
- **MNE Align coregistration wizard** — 7-step wizard-guided coregistration tool with Polhemus FASTRAK serial driver, fiducial/HSP/EEG-cap digitization, Kabsch SVD + ICP alignment, `-trans.fif` export; session persistence; optical calibration engine with constrained solver.
- **Video overlay & probe tracking** — Tracker-driven video overlay projection on head surface with billboard fallback and vertex-displaced depth relief; catheter probe visualization (station 3) with tip-only crosshair, glow aura, and ethereal instrument shader.
- **MRI slice rendering** — 3D orthogonal MRI slice rendering with per-viewport visibility, intensity windowing controls, voxel-to-world transforms, and session persistence.
- **MNE-Python algorithm parity (~92%)** — Covariance estimation (auto/shrunk/OAS/FA/PCA), inverse convenience API, preprocessing & artifact detection, standard montages (10-20/10-10/10-05), Maxwell movement compensation, multitaper TFR, Picard ICA, surface Laplacian, auto ICA classification, depth priors, resolution metrics, SourceMorph, TRAP-MUSIC, TF-MxNE, CSP/SPoC/SSD decoding, simulation API.
- **Skigen integration** — ML algorithms (StandardScaler, MinMaxScaler, LOF, LedoitWolf, OAS, EmpiricalCovariance, FactorAnalysis, CSP, SPoC, SSD) delegated to skigen; API provenance registry with CI validation.
- **SPDX license-header normalization** — 1013 files migrated to unified SPDX+Doxygen headers; CI gate enforces compliance on every PR.
- **Doxygen-to-Docusaurus API docs** — Complete automated pipeline (`doxy2mdx.py`) generating 355 MDX pages (336 classes + 19 library indexes) with Mermaid inheritance diagrams and cross-reference hyperlinks.

### New Features

- **Covariance estimation parity**: Auto/shrunk/OAS/FA/PCA/regularize/whitener methods; `apply_inverse_epochs/raw/cov`, beamformer epochs, source PSD/power convenience API
- **Preprocessing & artifact detection parity**: Maxwell bad-channel detection, EOG regression, EEG re-referencing, cHPI filter, stim artifact removal, muscle/amplitude annotation, bridged electrode detection, LOF bad-channel detection, fine calibration, annotation↔event conversion
- **Source estimate types**: `VectorSourceEstimate`, `VolSourceEstimate`, `MixedSourceEstimate`; label operations (`extract_label_time_course` with 5 modes, stc↔label, grow/split labels)
- **Decoding**: CSP/SPoC/SSD/SlidingEstimator/GeneralizingEstimator/ReceptiveField; I/O export (EDF/BrainVision), AEC/PEC connectivity, HTML Report, linear regression, RM-ANOVA, bootstrap CI, fixed-length epochs
- **Standard montages**: 10-20/10-10/10-05 electrode montage support
- **Maxwell movement compensation**: Full Maxwell filter movement compensation
- **Multitaper TFR**: Multitaper time-frequency representation
- **Picard ICA**: Picard-based ICA decomposition algorithm
- **Surface Laplacian**: Current source density via surface Laplacian
- **Auto ICA classification**: Automated ICA component labeling
- **Depth priors & resolution metrics**: PSF/CTF resolution metrics for source estimation
- **Full SourceMorph**: Complete cross-subject cortical morphing
- **TRAP-MUSIC**: TRAP-MUSIC source localization algorithm
- **TF-MxNE**: Time-frequency mixed-norm estimates
- **Simulation API**: `simulate_raw`/`_stc`/`_evoked`, `addNoise`/`Ecg`/`Eog`/`Chpi` in new `sim` library
- **MNE Inspect plugins**: Electrode visualization plugin (`inspect_electrodes`), MRI slices plugin (`inspect_mri_slices`)
- **MNE Analyze Studio skills**: MNA-aware agent skills extension (`mna_skills`)
- **MNE Analyze cortical surface plugin**: STC load with fThresh/fMid/fMax colormap, time slider, play/pause
- **Real-time CMNE**: CMNE method added to MNE Scan minimum norm settings (combo: MNE/dSPM/sLORETA/CMNE) with model-checkpoint picker
- **Polhemus FASTRAK driver**: Serial backend with auto-detection, pivot calibration, optical path calibration engine, Kabsch SVD registration with vertex disambiguation
- **NIfTI reader**: NIfTI-1 single-file reader (`.nii`/`.nii.gz`) for MRI slice plugins
- **Documentation screenshot tool**: `mne_doc_shots` manifest-driven screenshot generation for manual pages
- **macOS .dmg generation**: `create-dmg` integration with codesign and notarization hooks
- **API provenance registry**: `doc/api_registry.json` with 90+ entries; `tools/validate_api_registry.py` CI validation

### MNE Inspect

- **Multimodal visualization** — Integrated `MultimodalScene` with electrode, MRI slice, brain surface, STC overlay, dipole, connectivity, and sensor renderables
- **Electrode plugin** — sEEG depth electrodes and ECoG grid/strip visualization with instanced contact spheres
- **MRI slices plugin** — 3D orthogonal MRI slice rendering with per-viewport visibility, intensity windowing controls, voxel-to-world transforms, and session persistence
- **Video overlay** — Tracker-driven video texture projection on head surface with billboard fallback and vertex-displaced depth relief
- **Probe tracking** — Catheter probe visualization (station 3) with tip-only rotating crosshair, glow aura, and ethereal instrument shader

### MNE Scan

- **Real-time CMNE** — Cascaded MNE method added to minimum norm plugin with MNE/dSPM/sLORETA/CMNE selector and ONNX model-checkpoint picker
- **Quickstart documentation** — Hardware setup, deployment, and quickstart manual pages

### MNE Align

- **New coregistration application** — 7-step wizard: Load FIFF digitizer points → Verify → Acquire fiducials → Acquire head shape → Acquire EEG cap → ICP alignment → Save `-trans.fif`
- **Polhemus FASTRAK integration** — Live serial acquisition with auto-detect, pivot calibration, hemisphere configuration
- **3D visualization** — Interactive BrainView with signal-driven sync, session persistence, marker rendering
- **Session persistence** — Full save/restore of coregistration state including acquired points and nested group prefixes
- **Optical calibration** — Constrained solver with known tracker-to-objective distance, sample persistence, direct objective center capture

### Skigen Integration

- **Delegated algorithms**: StandardScaler, MinMaxScaler, LOF, LedoitWolf, OAS, EmpiricalCovariance, FactorAnalysis, CSP, SPoC, SSD
- **Policy**: Never reimplement sklearn algorithms in mne-cpp; implement in skigen first
- **Init scripts**: Updated `init.sh`/`init.bat` to clone skigen automatically
- **CI**: API registry validation workflow

### CI/CD

- Fixed polyglot `.bat` SPDX headers causing bash syntax errors on Linux/macOS — `REM Copyright (c)` replaced with `:;#` comment style valid in both shells
- Fixed `mne_doc_shots` link errors on Linux with code coverage (`__gcov_exit` unresolved) — added `--coverage` compile/link flags
- Fixed `mne_doc_shots` MSVC RuntimeLibrary mismatch on Windows (`MD_DynamicRelease` vs `MT_StaticRelease`) — set `MSVC_RUNTIME_LIBRARY` to match project libraries
- Added SPDX license-header CI gate (`license-headers.yml`)
- Added API registry validation CI gate (`api-registry-validate.yml`)
- Added Doxygen API docs CI pipeline (`api-docs.yml`)
- Added screenshot regression CI (`screenshot-regression.yml`)
- Fixed CI deploy auth: replaced expired GIT_CREDENTIALS with GH_PAT
- Fixed Linux Qt builds: added XKB/XCB/EGL/GLES dev library dependencies
- Fixed Windows CI: use `vswhere` for VS toolchain discovery
- Fixed macOS CI: clear stale pip cache before setup-python
- Fixed 15 pipeline annotations in staging/codeql workflows
- Removed broken auto-fix-build workflow
- Consolidated license-headers workflow into staging pipeline
- Qt 6.11.2 toolchain across all CI workflows

### Documentation

- **SPDX license headers**: 1013 files migrated to unified SPDX+Doxygen format with chronological author order and rename history
- **Doxygen API docs pipeline**: `tools/doxy2mdx/doxy2mdx.py` (1394 lines) generating 355 MDX pages with Mermaid inheritance diagrams, XML-backed cross-references, and per-library indexes
- **MNE Align manual** (`mne-align.mdx`): 7-step wizard documentation
- **MNE Scan manual** (`mne-scan-hardware.mdx`, `mne-scan-quickstart.mdx`, `mne-scan-deployment.mdx`): 18 plugins enumerated
- **MNE Analyze Studio manual** (`mne-analyze-studio.mdx`): Agent-based workflow documentation
- **MNE Inspect multimodal manual** (`mne-inspect-multimodal.mdx`): Multimodal visualization guide
- **Build guide**: Updated for init-script workflow, Skigen dependency, and script paths
- **API sidebar**: Restructured — Namespaces/Classes/Files/Hierarchy/Members nested under Overview category
- **Thin-plate-spline warp example** (Closes #475)

### Refactoring

- Renamed `conn` library to `connectivity` to match mne-python naming
- Removed redundant null checks before `delete` (Closes #857)
- Modernized header format: unified v3 SPDX+Doxygen with `@author`/`@since`/`@date` tags
- Renamed FastTrak → Fastrak (correct product name)

### Bug Fixes

- Fixed `QWARN` deprecation warnings in `test_mne_io_coverage` (replaced with `qWarning()`)
- Fixed FIFF coordinate transformations: retain all transforms read from a file
- Fixed high-DPI rendering on fractional-scale monitors
- Fixed HPI digitizer sphere visibility in disp3D
- Fixed MNE Scan record action label/tooltip toggle
- Fixed stale static-analysis findings
- Fixed init.sh index error (#994)
- Fixed segfault when opening FIF files saved from MNE Python (gantry angle type mismatch, #993)
- Fixed cortical_surface plugin DLL resolution on Windows
- Fixed connectivity registry header paths after library rename
- Fixed WASM SerialPort, Doxygen MathJax, and deploy auth
- Fixed WASM file dialog guard for MRI loading (`onLoadMri`)
- Fixed Polhemus serial port disconnect, vertex-based frame flip, calibration flow
- Fixed session restore: group existence check for nested prefix, repopulate AcquiredPoints
- Fixed API docs: escaped `operator[]` headings causing broken Markdown links

## [2.2.1] - 2026-04-28

### Bug Fixes

- **mne_inspect — STC scrolling broken on desktop** (regression introduced in 2.2.0). Scrubbing the STC time-slider froze playback, produced flicker / "stretched-triangle" geometry artefacts, and could crash the application after a few seconds.
  - Root cause: commit `b58c18a8c2` ("Energy/computational savings…") switched the per-surface vertex buffer from `QRhiBuffer::Immutable` to `QRhiBuffer::Dynamic` to enable in-place colour updates. `Dynamic` is documented for *small, frequently-updated* payloads (UBOs, a few hundred bytes); using it for a multi-MB brain-surface VBO triggers two failure modes on Metal/Vulkan:
    1. Each in-flight frame slot keeps its own physical buffer. Skipping the per-frame `updateDynamicBuffer()` (because `m_gpu->dirty` was false) caused the GPU to sample the wrong slot — visible as stuck frames and wildly out-of-range vertex positions.
    2. Allocating a 4-5 MB Dynamic buffer × in-flight slots × every visible surface multiplied GPU memory pressure by roughly 3×, leading to allocation failures during interactive scrubbing.
  - The WebAssembly build was unaffected because the WASM merged-surface renderer uses `Immutable` buffers re-uploaded every frame.
  - Fix: revert just the desktop VBO type to `QRhiBuffer::Immutable` (re-created when vertex data is dirty). All other improvements from `b58c18a8c2` (demand-driven render, cached vertex count, IBO upload gating, removal of redundant `updateBuffers` in `renderSurface`) are kept.
  - Files: `src/libraries/disp3D/renderable/brainsurface.cpp`.

## [2.2.0] - 2026-04-26

### Highlights

- **MNX as MNE Scan project storage** — Pipeline configurations now load and save as `.mna` (JSON) or `.mnx` (CBOR) files via `MnaIO`; legacy XML pipeline format removed. Default auto-save path is `default.mna`.
- **Unified File-menu naming across applications** — `mne_scan`, `mne_inspect`, and `mne_browse` now use the same "Open Project… / Save Project… / Export Project as MNX…" pattern.
- **MNE-C CLI parity (82 tools)** — every command-line tool from MNE-C has a mne-cpp counterpart; final 4 ports landed in this release (`mne_make_movie`, `mne_convert_lspcov`, `mne_convert_ncov`, `mne_dacq_annotator`).
- **Lossless MNA / MNX round-trip** — every MNA struct preserves unknown JSON/CBOR keys via an `extras` field, so newer schema fields survive a round-trip through older software.
- **Performance as a co-equal optimization goal** — periodic `code-optimization` prompt and matching `optimization-requirements.md` doc cover both idiomatic-code refactors and quantitative perf wins (≥ 5 % wall-clock).

### New Features

- **MNA graph-execution library** (`mne_mna`): New library for the `.mna` analysis node-graph format with YAML-based operator definitions, topological execution, and `MnaOpRegistry` for built-in and user-registered operators
- **MNX binary container** — CBOR-based binary equivalent of `.mna` (`MNX1` magic header), with embedded-data support and identical key structure for lossless format conversion
- **MNA Scan integration** — `MnaGraph m_pPipelineGraph` mirrors the live plugin scene in `PluginSceneManager`; `MnaDataKind` ↔ `ConnectorDataType` mapping shipped in `mna_scan_types`; `PluginGui::loadConfig`/`saveConfig` route through `MnaIO::read`/`MnaIO::write`
- **Stream-mode MnaGraphExecutor** — `MnaGraphExecutor::startStream()` / `stopStream()` with `StreamContext` for real-time acquisition pipelines
- **Machine-learning library** (`mne_ml`): New library with `MlTrainer` for sklearn-compatible model training via embedded Python, supporting SVM, Random Forest, Logistic Regression, and custom estimators
- **STS covariance estimators**: Added Ledoit-Wolf and Oracle Approximating Shrinkage (OAS) estimators to the `sts` library with cross-validation support against scikit-learn
- **Source-space cluster permutation tests** — `StatsCluster::oneSamplePermutationTest()`, `fTestPermutationTest()`, `tfce()` (threshold-free cluster enhancement); `StatsAdjacency::fromSourceSpaceTemporal()` for spatio-temporal adjacency
- **Spectral connectivity expansion** — `GrangerCausality` (`"GC"`), `DirectedTransferFunction` (`"DTF"`), `PartialDirectedCoherence` (`"PDC"`); shared MVAR fitting via `MvarModel`
- **CMNE sparse inverse**: Added Cascaded MNE (`InvCMNE`) solver to the inverse library for spatially sparse source estimation
- **DSP Infomax ICA**: Extended the `dsp` library with an Infomax-based ICA decomposition algorithm
- **BIDS coordinate system**: Added `BidsCoordinateSystem` class for round-trip parsing and writing of `coordinatesystem.json`, and `BidsElectrode::toFiffDigPoints()` for converting BIDS electrodes to FIFF digitizer point sets
- **FreeSurfer atlas lookup**: Added `FsAtlasLookup` for Desikan-Killiany / Destrieux atlas region querying
- **MRI slicer**: Added `MriSlicer` class for extracting orthogonal slices (Axial/Sagittal/Coronal) from NIfTI volumes
- **3D electrode visualization**: `ElectrodeObject` now includes QRhi GPU buffer management (`updateBuffers`, `vertexBuffer`, `indexBuffer`, `instanceBuffer`) following the BrainSurface pattern; new `electrode.vert` / `electrode.frag` shaders with instanced contact spheres and Blinn-Phong lighting
- **3D MRI slice visualization**: New `SliceObject` renderable for textured MRI volume slices with voxel-to-world transforms and intensity windowing; new `slice.vert` / `slice.frag` shaders
- **FiffAnnotations integration**: `AnnotationModel` refactored to use `FiffAnnotations` as backing store instead of internal `QVector<AnnotationEntry>`, with `fiffAnnotations()` / `setFiffAnnotations()` public accessors
- **Python cross-validation tests**: Added `GUARD_PYTHON` / `GUARD_PYTHON_PACKAGE` macros ensuring Python-dependent tests fail in CI (`MNE_REQUIRE_PYTHON=true`) instead of silently skipping
- **PythonTestHelper extensions**: Added `writeMatrix()`, `readMatrix()`, and `evalMatrixViaFile()` convenience methods for Eigen↔NumPy round-trip validation
- **MNA Scan plugin registry**: Added `scan-plugins.json` schema and `MnaScanTypes` class for declaring MNE Scan plugins as MNA operator schemas
- **W-file I/O**: Added `read_w` and `write_w` methods to `FiffStream` for FreeSurfer `.w` format surface data
- **Cortical surface mapping**: New `MNECorticalMap` class with `icoDownsample()` for icosahedral downsampling, `smoothOperator()` for nearest-neighbor surface smoothing, and `computeMorphMaps()` for cross-subject cortical morphing
- **Scalp surface generation**: Added `makeScalpSurfaces()` to `MNEBemSurface` for creating decimated scalp meshes at multiple resolutions
- **Processing history**: Added `copyProcessingHistory()` to `FiffStream` for transferring processing provenance between FIFF files

### MNE Inspect

- **UI overhaul** — Native `QMenuBar` (File / View / Tools / Help) with macOS system-menu integration, Recent Projects submenu (max 10), Ctrl+O / Ctrl+Q / Space shortcuts; closable + movable Controls and Loaded Files dock widgets with custom flat title bars; status bar with progress; `saveState()` / `restoreState()` persistence
- **Loaded Files panel** — live `QTreeWidget` with Name / Type / Path columns and context menu (Remove, Copy Path, Show in Finder); double-click STC entry activates it in the source-estimate combo
- **Progressive-disclosure controls** — load buttons removed from sidebar; menu actions are the single entry point; control groups disabled until matching data loads; data unload via Loaded Files context menu
- **WASM compatibility** — menu bar renders inline; `QFileDialog` guarded for WASM; recent-files menu disabled on WASM

### MNE Scan

- **File menu uses Project terminology** — `&New Project` (Ctrl+N), `&Open Project…` (Ctrl+O, accepts `*.mna *.mnx`), `&Save Project…` (Ctrl+S, defaults `.mna`), `&Export Project as MNX…` (Ctrl+Shift+E, always binary CBOR)
- **Auto-save default path** — `default.xml` → `default.mna` (auto-loaded on startup if present)
- **Foreign-data preservation** — round-trip saves preserve unknown fields via `m_loadedMnaProject`
- **Modernised pipeline canvas** — rounded-rect nodes with gradient fills, drop shadows, type labels (`SENSOR` / `ALGORITHM`), centred name, hollow-input / filled-output ports, Bezier connections with tangent arrowheads, dot-grid background, Tailwind-inspired palette, selection glow

### MNE Browse

- **Project reset on standalone open** — opening a raw file without a project resets `m_mnxProject` to prevent stale-project contamination across all 5 file-open entry points (desktop menu, WASM picker, recent files, drag-drop, CLI)

### WASM Progressive Web App

- **PWA manifest + service worker** — `scripts/wasm/manifest.json`, `scripts/wasm/sw.js`, 192×192 / 512×512 icons; offline caching with versioned cache keys; combined COOP/COEP header injection
- **No server required** — deploy bundle to any static host; service worker injects required headers for `SharedArrayBuffer`

### Command-Line Tools

- **Final MNE-C CLI parity** (4 new): `mne_make_movie` (STC frames → PNG via `FsSurface` orthographic projection), `mne_convert_lspcov` (LISP S-expression covariance → FIFF `FiffCov`), `mne_convert_ncov` (ASCII ncov → FIFF), `mne_dacq_annotator` (event annotation replacing legacy Motif GUI)
- **Inverse tools** (7 new): `mne_compute_cmne`, `mne_inverse_pipeline`, `mne_label_ssp`, `mne_average_estimates`, `mne_process_stc`, `mne_make_uniform_stc`, `mne_map_data`
- **Preprocessing tools** (7 new): `mne_add_triggers`, `mne_change_baselines`, `mne_change_nave`, `mne_copy_processing_history`, `mne_fix_stim14`, `mne_make_derivations`, `mne_toggle_skips`
- **Info tools** (6 new): `mne_check_eeg_locations`, `mne_evoked_data_summary`, `mne_list_coil_def`, `mne_list_proj`, `mne_sensor_locations`, `mne_show_mna`
- **Forward tools** (3 new): `mne_fit_sphere_to_surf`, `mne_make_scalp_surfaces`, `mne_transform_points`
- **Conversion tools** (3 new): `mne_convert_ctf_markers`, `mne_epochs2mat`, `mne_mna_bids_converter`
- **Total CLI inventory: 82 tools** — full MNE-C feature parity

### CI/CD

- Upgraded `codecov/codecov-action` from v5 to v6 to resolve Node.js 20 deprecation warnings
- Added `MNE_REQUIRE_PYTHON: 'true'` environment variable to all platform test steps
- Added `scikit-learn` to Python test dependencies
- Updated lodash from 4.17.23 to 4.18.1 (Dependabot security fix)

### Bug Fixes

- Fixed potential silent test skips — Python-dependent tests now respect `MNE_REQUIRE_PYTHON` enforcement
- Fixed deprecated `qWarn` calls in `test_mne_source_analysis` (replaced with `qWarning()`)
- Fixed unused `[[nodiscard]]` return values in `test_tool_inverse_computation`

### Documentation

- Added 26 new command-line tool documentation pages
- Comprehensive MNA / MNX format manual page (`mna-format.mdx`, ~692 lines) — file types, BIDS-like data hierarchy, computational graph, execution modes, parameter system, op registry, verification & provenance, MNX byte layout, schema versioning, complete annotated JSON example
- Rewrote MNA API reference page (`api-mna.mdx`) with full class inventory (63 → 572 lines)
- Added ML library API reference page (`api-ml.mdx`)
- Added Statistics library API reference page (`api-sts.mdx`)
- Updated tools overview with all 26 new tools and new "Inspection and Information" section
- Updated overview and API pages with Mna, Ml, Sts library entries
- Expanded glossary with 14 new terms (CMNE, DICS, LCMV, MNA, MxNE, ONNX, etc.) and 3 file format entries (`.mna`, `.mnx`, `.onnx`)
- Fixed orphaned pages (`mna-format`, `api-mna`) by adding to sidebar navigation
- Added zero-tolerance warning policy to development conventions
- Added `mne_analyze` feature-parity gap analysis (Section 14 of `gap-analysis.md`); concrete plugin-level tasks moved to `optimization-requirements.md` § 15
- Added reusable `code-optimization` Copilot prompt (`.github/prompts/code-optimization.prompt.md`) and matching `optimization-requirements.md` backlog with explicit performance scope

## [2.1.0] - 2026-04-10

### New Features

- **MNE Browse overhaul**
  - QRhi-based 2D channel rendering for Metal/Vulkan/D3D12 performance
  - ICA browser with component visualization, rejection, and original-data reset
  - Epoch review workflow with evoked computation and histogram view
  - Annotation workflow with FIF interoperability and auto-merge
  - Virtual channel derivations with weighted reference workflows
  - Covariance matrix heatmap visualization and whitening controls (W key)
  - Projector dialog (J/Shift+J) and SSP toggle
  - 2D layout view with mouse-wheel zoom, auto-scale, and channel scaling spinboxes
  - Dark mode, drag-and-drop file open, recent files list
  - GPU clipping/z-score shaders, fullscreen (F11), zen mode (F)
  - Linear detrending (D key cycles None/DC/Linear)
  - GFP overlay on butterfly view
  - Interactive ruler tool with amplitude snap and semi-transparent overlay
  - Double-click bad-channel marking, click-to-toggle bad channels
  - Stimulus lane above time ruler with event markers
  - Per-description event/annotation filtering and visibility toggles
  - Channel sort by type, epoch grid lines (G), overview bar toggle (O), scroll speed control
  - Source-estimate export workflow
  - Session filtering workflow
  - Settings persistence across sessions via QSettings
  - Event file saving to FIF and ASCII formats
  - WASM loading screen and optimized WebAssembly build

- **MNE Analyze Studio**
  - Agent-based workflow engine with grounded LLM safety
  - Multi-provider planner profiles (OpenAI Responses API)
  - Reusable inspect 3D surface views
  - Extension-based view architecture with hosted view tooling
  - VS Code chat UX integration and `.mna` project format

- **BIDS library** (`mne_bids`): New library for reading and writing BIDS-formatted datasets with testframe

- **Beamformers**: Added beamformer classes to the `inv` library with testframes

- **DSP library enhancements**
  - `WelchPsd`: Welch power spectral density estimation
  - `MorletTfr`: Morlet wavelet time-frequency representation
  - `xDAWN`: xDAWN spatial filtering for ERP denoising
  - KMeans: Cosine and correlation distance normalization implemented
  - Real-time covariance: Channel picks applied (MEG/EEG only)

- **Logging**: Renamed `ApplicationLogger` to `MNELogger` with `MNE_LOG_LEVEL` and `MNE_LOG_MODE` environment variables

### CI/CD

- Qt 6.11 support with auto-detection in `init.sh`
- Build Qt Installer Framework 4.11.0 toolchains from source
- Offline self-contained installers (.run, .dmg, .exe)
- Nightly WASM builds deployed alongside stable releases
- Reusable Qt toolchain assets consumed by CI workflows
- Eigen downloaded at configure time (no longer bundled)

### Bug Fixes

- Fixed Metal/QRhi rendering on macOS: native window, infinite repaint loop
- Fixed butterfly whitening scale and circular channel arrangement
- Fixed 2D layout channel filtering, scale persistence, and item sizing
- Fixed crosshair repaint cascade, split MEG grad/mag scale labels
- Fixed DSP SSS and bad-channel regressions
- Fixed DSP pi constants on Windows, params defaults on Clang/GCC
- Fixed Windows linker error for nested `Params` struct exports
- Fixed macOS test flakiness and WASM build errors
- Fixed `mne_anonymize` unique_ptr usage
- Fixed ruler amplitude precision (1 → 3 decimal places)
- Fixed stim chip overlap, event line z-order, and resize resampling
- Fixed scroll pan boundary and smooth inertial scroll

### Documentation

- Updated website to reflect renamed/split libraries
- Updated build guide paths (`tools/` → `scripts/`)
- Fixed release download page for installers and WebAssembly
- Updated Zenodo DOI to 19139238

## [2.0.0] - 2026-03-20

### Versioning

- **MNE-CPP libraries**: Version 2.0.0
- **CLI tools** (51 ported MNE-C tools, `mne_dipole_fit`, `mne_inspect`): Derive version from the MNE-CPP project version (2.0.0) via CMake compile definition
- **MNE Scan**: Version 1.0.0 (first stable release as a standalone application)
- **MNE Analyze**: Version 1.0.0 (first stable release as a standalone application)
- **IConnector plugin interface**: Bumped to `mne_rt_server/2.0`

### Breaking Changes

- **Library renames**: `connectivity` → `conn`, `communication` → `com`, `rtprocessing` → `dsp`, `inverse` → `inv`, `disp3D_rhi` → `disp3D`
- **Class renames**: Inverse library classes now use `Inv` prefix (`InvRapMusic`, `InvMinimumNorm`, `InvSourceEstimate`, `InvHpiFit`, …)
- **Moved classes**: `InvInverseOperator`, `InvMeasData`, `InvMeasDataSet` moved from `inv` to `mne` library (as `MNEInverseOperator`, `MNEMeasData`, `MNEMeasDataSet`); backward-compatible forwarding headers provided
- **Moved classes**: `FwdForwardSolution` moved to `MNEForwardSolution` in the `mne` library; forwarding header in `fwd/` for backward compatibility
- **Removed**: `InvCorSourceEstimate` class (superseded by unified `InvSourceEstimate`)
- **Split**: `MNEMath` split into `Linalg` and `Numerics` in the `math` library
- **Moved**: `events` library moved into `mne_analyze` application (no longer a standalone library)
- **Qt requirement**: Qt 6.10.0 minimum (Qt 5 no longer supported)
- **Eigen upgrade**: Eigen 5.0.1

### New Features

- **51 CLI tools**: Ported all MNE-C command-line tools to modern C++ with `QCommandLineParser` and `ApplicationLogger`
  - Conversion: `mne_edf2fiff`, `mne_ctf2fiff`, `mne_kit2fiff`, `mne_brain_vision2fiff`, and more
  - Forward modeling: `mne_forward_solution`, `mne_setup_forward_model`, `mne_prepare_bem_model`, `mne_make_source_space`, `mne_make_sphere_bem`, `mne_average_forward_solutions`
  - Inverse: `mne_compute_raw_inverse`, `mne_compute_mne`, `mne_inverse_operator`
  - Preprocessing: `mne_anonymize`, `mne_process_raw`, `mne_compensate_data`
  - Surface: `mne_surf2bem`, `mne_check_surface`, `mne_watershed_bem`, `mne_flash_bem`
  - Info: `mne_show_fiff`, `mne_compare_fif_files`, `mne_list_source_space`, `mne_list_bem`
  - Server: `mne_rt_server`
  - Simulation: `mne_simulate_data`
- **Unified InvSourceEstimate**: Single class with composition layers for grid data, focal dipoles, couplings, connectivity, positions, and metadata; includes tokenization support for streaming
- **RHI-based 3D rendering**: Migrated from Qt3D to QRhi pipeline with holographic rendering mode, Fresnel effects, dipole overlay, and async STC loading
- **Flexible clustering**: Variable cluster sizes in source space computation
- **MNE Scan improvements**: Plugin loading progress on splash screen, macOS app bundle icons
- **LSL library modernized**: Added `lsl_` prefix, comprehensive tests, updated to LSL 1.17.5

### Refactoring & Modernization

- **Forward library (fwd)**: Removed ~700 lines of dead code; replaced `printf` → `qInfo`/`qWarning`; replaced `goto` → early return/lambdas; replaced C macros (`ARSINH`, `EPS`) → `constexpr`/`inline`; modernized `FwdBemModel` members from raw pointers to Eigen types and `std::shared_ptr`
- **FIFF I/O consolidation**: Moved duplicated FIFF reading functions to library classes (`FiffStream::read_bad_channels`, `MNECovMatrix::read`, `MNERawInfo::find_meas_info`)
- **Thread safety**: Fixed thread-unsafe `static float*` in `MNEProjOp::project_vector` using `thread_local`
- **Network input validation**: Added bounds checking in BabyMEG client byte conversion functions
- **Sparse matrix crash fix**: Guarded `MNEHemisphere::operator==` against segfault on default-constructed sparse matrices
- **Copyright**: Updated to 2026 across all library headers
- **Qt6 serialization**: Updated `QDataStream` version from `Qt_5_1` to `Qt_6_0` in rt_server
- **Centralized CLI versioning**: All 51 CLI tools now derive their `PROGRAM_VERSION` from the CMake project version (`MNE_CPP_VERSION`) instead of hardcoded strings
- **Format specifier fix**: Fixed `%d` → `%lld` for `qsizetype` in BabyMEG client warnings

### CI/CD

- Restructured to Main-Staging-Feature branch model
- Build matrix: Ubuntu 24.04, macOS 26, Windows 2025 with Qt 6.10.0 and Qt 6.10.2
- CodeQL and Coverity static analysis (weekly)
- Code coverage tracking with 35% library threshold
- CPackIFW-based installer generation (.run, .dmg, .exe)
- WebAssembly build support

### Documentation

- Docusaurus-based documentation site
- Organized CLI tools by domain category in sidebar
- Added MNE handbook reference pages (cookbook, FIFF format, sample dataset, data conversion)
- Completed Doxygen documentation for `InvRapMusic`, `InvMinimumNorm`, `InvDipole`

### Bug Fixes

- Fixed crash in `make_inverse_operator` with non-surface-oriented forward solutions
- Fixed segfault in forward computation
- Fixed FIFF double I/O, `make_dir` EOF, `write_cov` packing, and `source_cov` kind
- Fixed `MNECTFCompDataSet` copy constructor member initialization
- Fixed coordinate transformation handling in 3D visualization
- Fixed inflated brain alignment and surface projection tolerances
- Fixed floating-point comparison tolerances in forward solution tests
- Fixed sphere simplex test convergence
