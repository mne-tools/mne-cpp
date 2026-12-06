# MNE Scan 2.x reference outputs

The outputs of the MNE Scan 2.x processing plugins on a FIFF replay, captured before the plugins were removed
(TASK 4, T4.2). The engine nodes that replace them must reproduce these outputs within the recorded tolerances.

| Directory | 2.x plugin | Input | Output | Engine node (D39) |
|---|---|---|---|---|
| `averaging` | `AVERAGINGPLUGIN::Averaging` | RealTimeMultiSampleArray | RealTimeEvokedSet | `EvokedStream` |
| `covariance` | `COVARIANCEPLUGIN::Covariance` | RealTimeMultiSampleArray | RealTimeCov | `CovarianceStream` |
| `hpi` | `HPIPLUGIN::Hpi` | RealTimeMultiSampleArray | RealTimeHpiResult | `HeadPositionStream` |
| `noisereduction` | `NOISEREDUCTIONPLUGIN::NoiseReduction` | RealTimeMultiSampleArray | RealTimeMultiSampleArray | `NoiseReductionStream` |
| `rtfwd` | `RTFWDPLUGIN::RtFwd` | RealTimeMultiSampleArray, RealTimeHpiResult | RealTimeFwdSolution | `ForwardStream` |
| `rtclustmne` | `RTCLUSTMNEPLUGIN::RtClustMne` | RealTimeMultiSampleArray or RealTimeEvokedSet, RealTimeCov, RealTimeFwdSolution | RealTimeSourceEstimate | `SourceEstimateStream` |
| `neuronalconnectivity` | `NEURONALCONNECTIVITYPLUGIN::NeuronalConnectivity` | RealTimeMultiSampleArray | RealTimeConnectivityEstimate | `ConnectivityStream` |
| `writetofile` | `WRITETOFILEPLUGIN::WriteToFile` | RealTimeMultiSampleArray | FIFF raw file | `RecordingOutput` |

## Layout

`index.json` lists the plugin directories. Each directory holds a `manifest.json` and the files it names:

- `input`: the replayed file (relative to `resources/data`, or `$MNE_DATA` for `MNE-sample-data`), the first and last
  FIFF sample number, the block size and the number of blocks. Blocks are calibrated samples as
  `Raw::read_raw_segment()` returns them, without projectors.
- `captures`: one entry per run with its `settings` (as set through the plugin's control panels), the plugin's
  `getAttributes()` and `results` (counts, flags, sample numbers; compared exactly).
- `arrays`: little-endian float64 matrices in column-major order (Eigen's), `rows` x `cols`, one `.f64` file each.
- `files`: FIFF files, `kind` "evoked" (read without applying projectors) or "covariance"; channel subsets.
- `tolerances`: `abs + rel * max|expected|`, the maximum over the whole array (`scale` "all") or over each row
  (`scale` "row": rows are channels of different units).
- `reproduce`: what a replacement must reproduce exactly and what may differ; `notes`: 2.x behaviour that looks like a
  defect, settings that cannot be reached, non-determinism.

`src/tests/common/scan2x_reference.h` loads the references and compares results with them; `test_scan2x_references`
checks every manifest.

## Capturing again

While the 2.x plugins exist, `test_scan2x_capture` runs them, captures into a temporary directory and compares with
these files (CTest: `test_scan2x_capture`, `test_scan2x_capture_head`, `test_scan2x_capture_source`). To write the
references instead:

```bash
MNE_SCAN2X_CAPTURE=$PWD/src/tests/test_scan2x_references/data out/Release/tests/test_scan2x_capture
```

The capture needs `mne-cpp-test-data` and `MNE-sample-data`; run in one process it peaks at about 1.1 GB. The files
are checksummed in `scripts/parity/fixtures.json`; after capturing again run
`python3 scripts/parity/check_fixtures.py --update`.
