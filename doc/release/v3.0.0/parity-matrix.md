# MNE-CPP parity matrix (machine-rendered)

> **Do not hand-edit.** Rendered by `scripts/parity/parity_matrix.py` from `doc/parity/mne_python_parity.json` (judgement), `doc/parity/mne_python_inventory.json` (pinned MNE-Python API), the command registries, `doc/api_registry.json` and the oracle tests. T24.1, D58.

- Reference: MNE-Python **1.13.2**, mne-bids **0.21.0**, mne-connectivity **0.9.0**.
- APIs: **1190**; at parity **272**, partial **264**, missing **404**, out of scope **250**.
- Machine-rendered share at parity: **28.9 %** of 940 in-scope APIs (out of scope excluded).

## By area

| Area | Workspace section | Parity | Partial | Missing | Out of scope | Total | Share at parity |
|---|---|---:|---:|---:|---:|---:|---:|
| Data I/O | Data | 13 | 12 | 27 | 3 | 55 | 25.0 % |
| Info, channels and montages | Data | 21 | 18 | 13 | 4 | 56 | 40.4 % |
| Preprocessing | Preprocessing | 87 | 22 | 36 | 10 | 155 | 60.0 % |
| Events, epochs and evoked | Epochs and Evoked | 26 | 42 | 61 | 14 | 143 | 20.2 % |
| Covariance | Source imaging | 8 | 6 | 2 | 1 | 17 | 50.0 % |
| Time-frequency | Time-frequency | 10 | 27 | 30 | 5 | 72 | 14.9 % |
| Connectivity | Connectivity | 1 | 6 | 20 | 0 | 27 | 3.7 % |
| Statistics | Statistics | 21 | 0 | 10 | 0 | 31 | 67.7 % |
| Anatomy, coregistration and forward | Source imaging | 32 | 39 | 22 | 12 | 105 | 34.4 % |
| Source imaging | Source imaging | 32 | 31 | 35 | 6 | 104 | 32.7 % |
| Dipoles | Dipoles | 6 | 2 | 4 | 2 | 14 | 50.0 % |
| Decoding | Decoding | 4 | 8 | 14 | 2 | 28 | 15.4 % |
| Simulation | Source imaging | 0 | 3 | 16 | 0 | 19 | 0.0 % |
| Visualisation | Views | 5 | 35 | 69 | 36 | 145 | 4.6 % |
| Reports | Reports | 0 | 6 | 19 | 1 | 26 | 0.0 % |
| BIDS | Data and Batch | 6 | 6 | 26 | 1 | 39 | 15.8 % |
| Datasets |  | 0 | 1 | 0 | 77 | 78 | 0.0 % |
| Python utilities |  | 0 | 0 | 0 | 76 | 76 | — |

| Package | Parity | Partial | Missing | Out of scope | Total | Share at parity |
|---|---:|---:|---:|---:|---:|---:|
| mne | 265 | 251 | 357 | 249 | 1122 | 30.4 % |
| mne-bids | 6 | 6 | 26 | 1 | 39 | 15.8 % |
| mne-connectivity | 1 | 7 | 21 | 0 | 29 | 3.4 % |

## Largest gaps

| Area | Missing | Partial |
|---|---:|---:|
| Visualisation | 69 | 35 |
| Events, epochs and evoked | 61 | 42 |
| Preprocessing | 36 | 22 |
| Source imaging | 35 | 31 |
| Time-frequency | 30 | 27 |
| Data I/O | 27 | 12 |
| BIDS | 26 | 6 |
| Anatomy, coregistration and forward | 22 | 39 |

## Data I/O

Readers of the recording formats, FIFF measurement info and exports.

13 at parity, 12 partial, 27 missing, 3 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.io.Raw` | parity | `mne_browse:browse.open`; `Raw` | `test_fiff_raw_formats_python` |  |
| `mne.io.read_info` | parity | `read_info()` | `test_io_read_raw` | the FIFFB_MEAS_INFO block through FIFFStream::read_meas_info |
| `mne.io.read_raw_bci2k` | parity | `read_raw_bci2k()`, `BCI2000Reader` | `test_io_bci2000` | the EEG in volts with the file's SourceChGain and SourceChOffset and the names of ChannelNames; MNE-Python 1.13.2 returns the A/D values as volts and names the channels EEG1, EEG2, ... (reported upstream) |
| `mne.io.read_raw_bdf` | parity | `mne_browse:browse.open`; `read_raw_bdf()`, `EDFReader` | `test_io_read_raw` | 24-bit BDF samples |
| `mne.io.read_raw_brainvision` | parity | `mne_browse:browse.open`; `read_raw_brainvision()`, `BrainVisionReader` | `test_io_read_raw` |  |
| `mne.io.read_raw_ctf` | parity | `cli:mne_ctf2fiff` | `test_tool_conversion_extended` |  |
| `mne.io.read_raw_edf` | parity | `mne_browse:browse.open`; `read_raw_edf()`, `EDFReader` | `test_io_read_raw` |  |
| `mne.io.read_raw_eeglab` | parity | `read_raw_eeglab()`, `EEGLABReader` | `test_io_eeglab_python` |  |
| `mne.io.read_raw_eximia` | parity | `cli:mne_eximia2fiff` | `test_tool_data_pipeline` |  |
| `mne.io.read_raw_fif` | parity | `mne_browse:browse.open`, `mne_analyze:analyze.file.open`; `read_raw_fif()` | `test_fiff_raw_formats_python` |  |
| `mne.io.read_raw_mef` | parity | `read_raw_mef()`, `MEFReader` | `test_io_mef_python` | native MEF 3.0 (no pymef): RED blocks, AES-128 levels 1 and 2. Where MNE-Python 1.13.2 deviates from the MEF 3 specification MNE-CPP follows it: a negative units conversion factor inverts the values, records after a time discontinuity lie at their sample; pymef cannot open level-1 passwords, MNE-CPP decrypts them |
| `mne.io.read_raw_snirf` | parity | `read_raw_snirf()`, `SNIRFReader` | `test_io_snirf_python` |  |
| `mne.read_epochs_eeglab` | parity | `read_epochs_eeglab()`, `EEGLABEpochs` | `test_io_eeglab_python` |  |
| `mne.export.export_epochs` | partial | `cli:mne_epochs2mat` | — | differs: MATLAB .mat only; no EEGLAB export |
| `mne.export.export_raw` | partial | `cli:mne_raw2mat` | — | differs: MATLAB .mat only; no EDF, BrainVision or EEGLAB writer |
| `mne.io.BaseRaw` | partial | `Raw` | — |  |
| `mne.io.RawArray` | partial | `Raw` | — | differs: Raw is filled in directly; no constructor from an array and Info |
| `mne.io.anonymize_info` | partial | `cli:mne_anonymize`, `mne_anonymize:anonymize.run` | — | anonymizes FIFF files (measurement info, subject info, dates) |
| `mne.io.read_fiducials` | partial | `mne_analyze:analyze.coreg.fiducials`; `read_dig_fif()`, `read_digitizer_data()` | — |  |
| `mne.io.read_raw` | partial | `read_raw()` | `test_io_read_raw` | differs: dispatch by extension to read_raw_fif (.fif), read_raw_edf (.edf), read_raw_bdf (.bdf) and read_raw_brainvision (.vhdr, .ahdr); the other formats of mne.io are not ported |
| `mne.io.read_raw_kit` | partial | `cli:mne_kit2fiff` | — |  |
| `mne.io.show_fiff` | partial | `cli:mne_show_fiff` | — |  |
| `mne.io.write_fiducials` | partial | `mne_analyze:analyze.coreg.fiducials.save`; `write_dig()` | — |  |
| `mne.io.write_info` | partial | `FIFFStream::write_info_base` | — | differs: writes the info block of a FIFF stream; no stand-alone -info.fif writer |
| `mne.what` | partial | `mne_analyze:analyze.file.contents` | — | differs: the File contents tile reports the kind of every file MNE Analyze opens; no function returns it |
| `mne.concatenate_raws` | missing | — | — | no API joins recordings end to end |
| `mne.export.export_evokeds` | missing | — | — |  |
| `mne.export.export_evokeds_mff` | missing | — | — | EGI-MFF evoked export not ported |
| `mne.io.read_raw_ant` | missing | — | — | ANT Neuro reader not ported |
| `mne.io.read_raw_artemis123` | missing | — | — | Artemis123 reader not ported |
| `mne.io.read_raw_boxy` | missing | — | — | BOXY fNIRS reader not ported |
| `mne.io.read_raw_bti` | missing | — | — | BTi/4D reader not ported (mne_insert_4D_comp exists) |
| `mne.io.read_raw_cnt` | missing | — | — | Neuroscan CNT reader not ported |
| `mne.io.read_raw_curry` | missing | — | — | Curry reader not ported |
| `mne.io.read_raw_egi` | missing | — | — | EGI-MFF reader not ported |
| `mne.io.read_raw_eyelink` | missing | — | — | EyeLink eye-tracking reader not ported |
| `mne.io.read_raw_fieldtrip` | missing | — | — | FieldTrip reader not ported |
| `mne.io.read_raw_fil` | missing | — | — | FIL OPM reader not ported |
| `mne.io.read_raw_gdf` | missing | — | — | GDF reader not ported |
| `mne.io.read_raw_hitachi` | missing | — | — | Hitachi fNIRS reader not ported |
| `mne.io.read_raw_nedf` | missing | — | — | NEDF reader not ported |
| `mne.io.read_raw_neuralynx` | missing | — | — | Neuralynx reader not ported |
| `mne.io.read_raw_nicolet` | missing | — | — | Nicolet reader not ported |
| `mne.io.read_raw_nihon` | missing | — | — | Nihon Kohden reader not ported |
| `mne.io.read_raw_nirx` | missing | — | — | NIRx fNIRS reader not ported |
| `mne.io.read_raw_nsx` | missing | — | — | Blackrock NSx reader not ported |
| `mne.io.read_raw_persyst` | missing | — | — | Persyst reader not ported |
| `mne.read_epochs_fieldtrip` | missing | — | — | FieldTrip epochs reader not ported |
| `mne.read_epochs_kit` | missing | — | — | KIT epochs reader not ported |
| `mne.read_evoked_besa` | missing | — | — | BESA evoked reader not ported |
| `mne.read_evoked_fieldtrip` | missing | — | — | FieldTrip evoked reader not ported |
| `mne.read_evokeds_mff` | missing | — | — | EGI-MFF evoked reader not ported |

Out of scope:

- lookup table of FIFF constants for Python; MNE-CPP's are the constants of fiff_constants.h: `mne.io.get_channel_type_constants`
- parses MNE-C's averaging configuration files for Python; MNE-CPP's mne_process_raw reads them itself: `mne.parse_config`
- reads the rejection parameters of MNE-C's mne_browse_raw configuration; MNE-CPP's applications keep them in their settings: `mne.read_reject_parameters`

## Info, channels and montages

Measurement info, channel picks and types, montages, digitization and layouts.

21 at parity, 18 partial, 13 missing, 4 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Info` | parity | `mne_analyze:analyze.file.contents`, `mne_browse:browse.info`, `cli:mne_show_fiff`; `Info` | `test_core_info` |  |
| `mne.Info.get_channel_types` | parity | `InfoBase::channel_type` | `test_core_info`, `test_fiff_core_python` |  |
| `mne.Info.rename_channels` | parity | `cli:mne_rename_channels`; `Info::rename_channels` | `test_dsp_preprocessing_python` |  |
| `mne.Info.set_channel_types` | parity | `Info::set_channel_types` | `test_dsp_preprocessing_python` |  |
| `mne.Info.set_meas_date` | parity | `Info::set_meas_date` | `test_dsp_preprocessing_python` |  |
| `mne.channel_indices_by_type` | parity | `InfoBase::channel_indices_by_type` | `test_fiff_core_python` |  |
| `mne.channel_type` | parity | `InfoBase::channel_type` | `test_fiff_core_python` |  |
| `mne.channels.read_dig_captrak` | parity | `read_dig_captrak()` | `test_core_dig_point_python` |  |
| `mne.channels.read_dig_dat` | parity | `read_dig_dat()` | `test_core_dig_point_python` | deprecated in MNE-Python |
| `mne.channels.read_dig_egi` | parity | `read_dig_egi()` | `test_core_dig_point_python` | positions in metres; mne.channels.read_dig_egi keeps the file's centimetres |
| `mne.channels.read_dig_fif` | parity | `mne_analyze:analyze.coreg.digitization`; `read_dig_fif()` | `test_core_dig_point_python` |  |
| `mne.channels.read_dig_hpts` | parity | `cli:mne_convert_dig_data` | `test_tool_conversion_extended` |  |
| `mne.channels.read_dig_localite` | parity | `read_dig_localite()` | `test_core_dig_point_python` |  |
| `mne.channels.read_dig_polhemus_isotrak` | parity | `read_dig_polhemus_isotrak()` | `test_core_dig_point_python` |  |
| `mne.channels.read_meg_canonical_info` | parity | `read_meg_canonical_info()` | `test_channels_meg_canonical_info` |  |
| `mne.channels.read_polhemus_fastscan` | parity | `read_polhemus_fastscan()` | `test_core_dig_point_python` |  |
| `mne.pick_channels` | parity | `InfoBase::pick_channels` | `test_core_info` |  |
| `mne.pick_channels_regexp` | parity | `InfoBase::pick_channels_regexp` | `test_fiff_core_python` |  |
| `mne.pick_info` | parity | `Info::pick_info` | `test_core_info` |  |
| `mne.pick_types` | parity | `InfoBase::pick`, `InfoBase::pick_types` | `test_core_info`, `test_dsp_preprocessing_python` | every channel type by InfoBase::pick(types, exclude_bads); InfoBase::pick_types keeps the meg/eeg/stim flags of MNE-C |
| `mne.rename_channels` | parity | `cli:mne_rename_channels`; `Info::rename_channels` | `test_dsp_preprocessing_python` | Info::rename_channels renames in the info; mne_rename_channels in a FIFF file |
| `mne.Info.anonymize` | partial | `cli:mne_anonymize`, `mne_anonymize:anonymize.run` | `test_mne_anonymize` | differs: anonymizes the info of FIFF files |
| `mne.Info.normalize_proj` | partial | `Projection` | — | differs: projectors are normalised when they are made |
| `mne.Info.save` | partial | `FIFFStream::write_info_base` | — | differs: no stand-alone -info.fif writer |
| `mne.channels.DigMontage` | partial | `DigMontage`, `DigPointSet`, `IEEGImplantation` | — | differs: no channel-name→position montage API |
| `mne.channels.Layout` | partial | `Layout` | — |  |
| `mne.channels.combine_channels` | partial | `ChannelDerivation::apply` | — | differs: weighted sums only; no median/std |
| `mne.channels.compute_dev_head_t` | partial | `fitMatchedPoints()` | — | differs: rigid point fit; no montage-HPI extraction |
| `mne.channels.find_ch_adjacency` | partial | `Adjacency::fromChannelPositions` | — | differs: distance threshold (3x median nearest neighbour), not mne's Delaunay or system templates |
| `mne.channels.generate_2d_layout` | partial | `LayoutMaker::make_layout` | — | differs: projects 3-D points; no direct 2-D input |
| `mne.channels.make_dig_montage` | partial | `make_dig_montage()` | `test_channels_standard_montage` | differs: EEG electrodes and the three fiducials; no hpi or hsp arguments |
| `mne.channels.make_eeg_layout` | partial | `cli:mne_make_eeg_layout`; `LayoutMaker::make_layout` | — |  |
| `mne.channels.make_standard_montage` | partial | `mne_digitize:digitize.montage`; `make_standard_montage()` | `test_channels_standard_montage` | differs: colin27_1005 (and its 10-20/10-10 subsets) from mne's bundled table, with Nz, LPA and RPA as the cardinal points; the other kinds (fsaverage_*, spherical_*, biosemi, easycap, GSN-HydroCel, ...) are not bundled |
| `mne.channels.read_custom_montage` | partial | `ASAElectrodeReader::read_elc` | — | differs: .elc only (as head_size=None, Nz/LPA/RPA stay electrodes); no .sfp/.loc/.bvef |
| `mne.channels.read_layout` | partial | `Layout` | — | differs: reads .lout and .lay layouts |
| `mne.channels.transform_to_head` | partial | `DigPointSet::transform_to_head` | `test_core_transform` | differs: Fiducials must be present (no sphere-projected fallback). |
| `mne.create_info` | partial | `Info` | — | differs: Info and its channel list are filled in directly; no constructor from names, rate and types |
| `mne.read_vectorview_selection` | partial | `ChannelSelectionFile::read_sel` | — | differs: reads .sel; no name filter or space fixing |
| `mne.use_coil_def` | partial | `SensorCoilSet::read_coil_defs` | — | differs: reader exists; ForwardSolver path hard-coded |
| `mne.Info.get_montage` | missing | — | — | no montage from the digitization of an Info |
| `mne.Info.set_montage` | missing | — | — | no set_montage on an Info |
| `mne.channels.compute_native_head_t` | missing | — | — | native->head transform not ported |
| `mne.channels.get_builtin_ch_adjacencies` | missing | — | — | builtin adjacency database not ported |
| `mne.channels.get_builtin_montages` | missing | — | — | builtin montage database not ported |
| `mne.channels.make_1020_channel_selections` | missing | — | — | 10-20 channel selection groups not ported |
| `mne.channels.make_grid_layout` | missing | — | — |  |
| `mne.channels.read_ch_adjacency` | missing | — | — | no reader for FieldTrip neighbour templates |
| `mne.channels.read_dig_curry` | missing | — | — | Curry dig reader not ported |
| `mne.channels.unify_bad_channels` | missing | — | — |  |
| `mne.equalize_channels` | missing | — | — |  |
| `mne.find_layout` | missing | — | — |  |
| `mne.match_channel_orders` | missing | — | — |  |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.Info.copy`, `mne.Info.from_json_dict`, `mne.Info.to_json_dict`, `mne.Info.update`

## Preprocessing

Filters, resampling, re-referencing, projectors, ICA, Maxwell filtering, head movement and artefact detection.

87 at parity, 22 partial, 36 missing, 10 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Projection` | parity | `mne_browse:browse.proj.list`; `Projection` | `test_core_projection_python` |  |
| `mne.add_reference_channels` | parity | `add_reference_channels()` | `test_dsp_eeg_reference` |  |
| `mne.chpi.head_pos_to_trans_rot_t` | parity | `head_pos_to_trans_rot_t()`, `HeadPositionTransforms` | `test_dsp_preprocessing_python` |  |
| `mne.chpi.read_head_pos` | parity | `MovementCompensation::read_head_pos` | `test_dsp_preprocessing_python` |  |
| `mne.chpi.write_head_pos` | parity | `MovementCompensation::write_head_pos` | `test_dsp_preprocessing_python` |  |
| `mne.compute_proj_epochs` | parity | `Projection::compute_from_raw` | `test_fiff_core_python` |  |
| `mne.compute_proj_raw` | parity | `mne_browse:browse.proj.compute`; `Projection::compute_from_raw` | `test_browse_core` | browse.proj.compute segments continuous data as MNE-Python; the library's Projection::compute_from_raw takes event-locked epochs |
| `mne.filter.construct_iir_filter` | parity | `IIRFilter::designButterworth`, `estimate_ringing_samples()` | `test_dsp_filter_python` | ftype 'butter' (the default) with output 'sos'; Chebyshev, elliptic and Bessel designs are not ported |
| `mne.filter.create_filter` | parity | `FIRFilter::designMne`, `IIRFilter::designButterworth`, `FilterKernel`, `FilterDesign`, `DesignedFilter` | `test_dsp_filter_python` | the FIR kernel (firwin, Hamming, automatic length and transition bands; low-, high-, band-pass and band-stop) and the Butterworth sections; firwin2 and minimum phase are FIRFilter::firwin2 and minimum_phase_fir() |
| `mne.filter.design_mne_c_filter` | parity | `CosineFilter` | `test_filtering` |  |
| `mne.filter.detrend` | parity | `detrend()` | `test_dsp_filter_python` |  |
| `mne.filter.estimate_ringing_samples` | parity | `estimate_ringing_samples()` | `test_dsp_filter_python` |  |
| `mne.filter.filter_data` | parity | `mne_browse:browse.filter`; `FIRFilter::filterData`, `iir_filter_data()`, `FIRFilter`, `IIRFilter` | `test_dsp_fir_filter`, `test_dsp_filter_python` |  |
| `mne.filter.notch_filter` | parity | `FIRFilter::notchData`, `FIRFilter::designMneNotch`, `NotchDesign` | `test_dsp_filter_python` | method 'fir' (the default); spectrum_fit is not ported |
| `mne.filter.resample` | parity | `Resample::resampleFft`, `Resample::resamplePolyphase`, `Resample` | `test_dsp_filter_python` |  |
| `mne.io.Raw.add_channels` | parity | `add_channels()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.add_proj` | parity | `mne_browse:browse.proj.load`; `add_proj()`, `Projection` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.add_reference_channels` | parity | `add_reference_channels()` | `test_dsp_eeg_reference` |  |
| `mne.io.Raw.anonymize` | parity | `cli:mne_anonymize`, `mne_anonymize:anonymize.run` | `test_mne_anonymize` |  |
| `mne.io.Raw.append` | parity | `append_raw()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.apply_gradient_compensation` | parity | `cli:mne_compensate_data`; `Raw::apply_gradient_compensation` | `test_fwd_ctf_comp_python` |  |
| `mne.io.Raw.apply_hilbert` | parity | `apply_hilbert()`, `hilbert_envelope()` | `test_dsp_filter_python` |  |
| `mne.io.Raw.apply_proj` | parity | `mne_browse:browse.proj.toggle`, `mne_browse:browse.proj.all`; `Raw::activate_projections` | `test_browse_core` |  |
| `mne.io.Raw.crop` | parity | `crop_raw()`, `crop_span()`, `Raw::read_raw_segment_times` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.crop_by_annotations` | parity | `crop_by_annotations()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.del_proj` | parity | `mne_browse:browse.proj.remove`; `del_proj()`, `Projection` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.drop_channels` | parity | `drop_channels()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.filter` | parity | `mne_browse:browse.filter`, `mne_analyze:analyze.preprocess.filter`, `cli:mne_process_raw`; `RawFilter`, `FIRFilter`, `filter_raw()`, `iir_filter_data()` | `test_browse_core`, `test_dsp_universal_brain_python`, `test_dsp_filter_python` |  |
| `mne.io.Raw.get_annotation_spans` | parity | `Raw::get_annotation_spans` | `test_core_annotation_spans` | read_raw_fif reads the annotations of the file into Raw::annotations as mne.io.read_raw_fif sets them; MNE Browse shows them |
| `mne.io.Raw.get_channel_types` | parity | `InfoBase::channel_type` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.get_data` | parity | `mne_browse:browse.data`; `Raw::read_raw_segment` | `test_fiff_raw_formats_python`, `test_io_read_raw` |  |
| `mne.io.Raw.load_bad_channels` | parity | `mne_browse:browse.bads.load`, `cli:mne_mark_bad_channels`; `load_bad_channels()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.notch_filter` | parity | `mne_browse:browse.filter`, `mne_analyze:analyze.preprocess.filter`; `FIRFilter::notchData`, `filter_raw()` | `test_browse_core`, `test_dsp_universal_brain_python`, `test_dsp_filter_python` |  |
| `mne.io.Raw.pick` | parity | `mne_browse:browse.selection`; `InfoBase::pick`, `pick_raw()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.pick_channels` | parity | `InfoBase::pick`, `pick_raw()` | `test_dsp_preprocessing_python` | deprecated in MNE-Python |
| `mne.io.Raw.pick_types` | parity | `InfoBase::pick`, `pick_raw()` | `test_dsp_preprocessing_python` | pick_types(meg='grad', eog=True) is InfoBase::pick({"grad", "eog"}, true); deprecated in MNE-Python |
| `mne.io.Raw.reconstruct_proj` | parity | `reconstruct_proj()`, `ReconstructionRank` | `test_dsp_reconstruct_proj` | on the data read without projectors and Raw::info. mne.io.Raw.reconstruct_proj of MNE-Python 1.13.2 raises AttributeError (it writes to self.data); the oracle is mne.Evoked.reconstruct_proj of the same data and info |
| `mne.io.Raw.rename_channels` | parity | `cli:mne_rename_channels`; `Info::rename_channels` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.reorder_channels` | parity | `reorder_channels()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.resample` | parity | `mne_analyze:analyze.preprocess.resample`; `resample_raw()`, `Resample`, `UniversalBrainPreprocessor` | `test_dsp_filter_python`, `test_dsp_universal_brain_python` | the stimulus channels and the events resampled with the data; annotations are not part of the recording in memory |
| `mne.io.Raw.rescale` | parity | `rescale_channels()` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.save` | parity | `mne_browse:browse.raw.save`, `cli:mne_process_raw`; `FIFFFile::write_raw` | `test_fiff_raw_save_python` |  |
| `mne.io.Raw.savgol_filter` | parity | `savgol_filter()` | `test_dsp_filter_python` |  |
| `mne.io.Raw.set_annotations` | parity | `mne_browse:browse.annotations.load`; `set_annotations()`, `Annotations` | `test_dsp_preprocessing_python` | the times as MNE-Python keeps them to a microsecond of the measurement date |
| `mne.io.Raw.set_channel_types` | parity | `Info::set_channel_types` | `test_dsp_preprocessing_python` |  |
| `mne.io.Raw.set_eeg_reference` | parity | `mne_browse:browse.proj.eeg_reference`; `set_eeg_reference()` | `test_dsp_eeg_reference` |  |
| `mne.io.Raw.set_meas_date` | parity | `mne_anonymize:anonymize.options`; `Info::set_meas_date` | `test_dsp_preprocessing_python` |  |
| `mne.preprocessing.GradientRemover` | parity | `GradientRemover` | `test_dsp_gradient_remover` |  |
| `mne.preprocessing.ICA` | parity | `mne_analyze:analyze.preprocess.ica`; `ICA`, `PicardICA`, `ExtendedInfomax`, `ICALabel`, `ICAParameters` | `test_dsp_ica_python` | ICA::fit with method fastica and infomax (extended) compared; picard (PicardICA) is not in the pinned reference environment; no save |
| `mne.preprocessing.ICA.apply` | parity | `mne_analyze:analyze.preprocess.ica`; `ICA::apply` | `test_dsp_ica_python` |  |
| `mne.preprocessing.ICA.find_bads_ecg` | parity | `mne_analyze:analyze.preprocess.ica`; `ICA::find_bads_ecg`, `ICALabel` | `test_dsp_ica_python` |  |
| `mne.preprocessing.ICA.find_bads_eog` | parity | `mne_analyze:analyze.preprocess.ica`; `ICA::find_bads_eog`, `ICALabel`, `ICABads` | `test_dsp_ica_python` |  |
| `mne.preprocessing.ICA.fit` | parity | `mne_analyze:analyze.preprocess.ica`; `ICA::fit`, `PicardICA`, `ExtendedInfomax` | `test_dsp_ica_python` | fastica and infomax (extended) compared; picard is not in the pinned reference environment |
| `mne.preprocessing.ICA.get_channel_types` | parity | `ICA::get_channel_types` | `test_dsp_ica_python` |  |
| `mne.preprocessing.ICA.get_components` | parity | `ICA::get_components` | `test_dsp_ica_python` |  |
| `mne.preprocessing.ICA.get_explained_variance_ratio` | parity | `ICA::get_explained_variance_ratio` | `test_dsp_ica_python` |  |
| `mne.preprocessing.ICA.get_sources` | parity | `ICA::get_sources` | `test_dsp_ica_python` |  |
| `mne.preprocessing.ICA.score_sources` | parity | `ICA::score_sources` | `test_dsp_ica_python` |  |
| `mne.preprocessing.annotate_break` | parity | `annotate_break()` | `test_dsp_preprocessing_python` |  |
| `mne.preprocessing.annotate_movement` | parity | `annotate_movement()`, `AnnotateMovementParams` | `test_dsp_preprocessing_python` | the HPI coil positions are given (Info holds no hpi_results) |
| `mne.preprocessing.annotate_muscle_zscore` | parity | `annotate_muscle_zscore()`, `AnnotateArtifact` | `test_dsp_annotate_artifact`, `test_dsp_preprocessing_python` | no BAD_ACQ_SKIP spans left out (reject_by_annotation) |
| `mne.preprocessing.annotate_nan` | parity | `annotate_nan()` | `test_dsp_preprocessing_python` |  |
| `mne.preprocessing.compute_average_dev_head_t` | parity | `compute_average_dev_head_t()` | `test_dsp_preprocessing_python` | one recording at a time (MNE-Python also averages over a list) |
| `mne.preprocessing.compute_maxwell_basis` | parity | `compute_maxwell_basis()`, `MaxwellFilter::computeBasis` | `test_dsp_maxwell_python` |  |
| `mne.preprocessing.compute_proj_ecg` | parity | `mne_analyze:analyze.preprocess.ssp`; `ArtifactDetector::computeProjEcg`, `ArtifactProjectionParams` | `test_dsp_artifact_detector`, `test_dsp_preprocessing_python` | average=True, meg='separate' and the FIR filter (the defaults); raw_event, avg_ref and the IIR filter are not ported |
| `mne.preprocessing.compute_proj_eog` | parity | `mne_analyze:analyze.preprocess.ssp`; `ArtifactDetector::computeProjEog`, `ArtifactProjectionParams` | `test_dsp_artifact_detector`, `test_dsp_preprocessing_python` | average=True, meg='separate' and the FIR filter (the defaults); raw_event, avg_ref and the IIR filter are not ported |
| `mne.preprocessing.create_ecg_epochs` | parity | `create_ecg_epochs()`, `ArtifactDetector::detectEcg`, `Epochs` | `test_dsp_artifact_detector`, `test_dsp_preprocessing_python` | the epochs of every channel without baseline (the defaults); reject, flat and keep_ecg are not ported |
| `mne.preprocessing.create_eog_epochs` | parity | `create_eog_epochs()`, `ArtifactDetector::detectEog`, `Epochs` | `test_dsp_artifact_detector`, `test_dsp_preprocessing_python` | the epochs of every channel without baseline (the defaults); reject and flat are not ported |
| `mne.preprocessing.eyetracking.find_blinks` | parity | `find_blinks()`, `FindBlinksParams` | `test_dsp_find_blinks` |  |
| `mne.preprocessing.find_bad_channels_lof` | parity | `find_bad_channels_lof()`, `BadChannelsLOFParams`, `local_outlier_factor()` | `test_dsp_preprocessing_python` | Euclidean metric only |
| `mne.preprocessing.find_bad_channels_maxwell` | parity | `mne_analyze:analyze.preprocess.maxwell`; `BadChannelsMaxwell::find`, `BadChannelsMaxwell` | `test_dsp_maxwell_python` |  |
| `mne.preprocessing.find_ecg_events` | parity | `ArtifactDetector::detectEcg` | `test_dsp_artifact_detector` |  |
| `mne.preprocessing.find_eog_events` | parity | `ArtifactDetector::detectEog` | `test_dsp_artifact_detector` |  |
| `mne.preprocessing.fix_stim_artifact` | parity | `fix_stim_artifact()`, `StimArtifact` | `test_dsp_preprocessing_python` | on the data matrix: the rows to repair are given (MNE-Python's default are the data channels); Raw only, no Epochs or Evoked |
| `mne.preprocessing.ica_find_ecg_events` | parity | `ica_find_ecg_events()`, `ArtifactDetector::detectEcg` | `test_dsp_ica_python`, `test_dsp_artifact_detector` |  |
| `mne.preprocessing.ica_find_eog_events` | parity | `ica_find_eog_events()`, `ArtifactDetector::detectEog` | `test_dsp_ica_python`, `test_dsp_artifact_detector` |  |
| `mne.preprocessing.infomax` | parity | `infomax()`, `ExtendedInfomax`, `InfomaxParameters` | `test_dsp_ica_python` |  |
| `mne.preprocessing.maxwell_filter` | parity | `mne_analyze:analyze.preprocess.maxwell`; `maxwell_filter()`, `MaxwellFilter`, `MovementCompensation` | `test_dsp_maxwell_python` | SSS and tSSS with fine calibration and cross-talk compared on the sample data; movement compensation (head_pos) is MovementCompensation |
| `mne.preprocessing.peak_finder` | parity | `peak_finder_mne()`, `PeakFinder` | `test_dsp_artifact_detector` |  |
| `mne.preprocessing.read_eog_regression` | parity | `read_eog_regression()` | `test_dsp_eog_regression_io_python` |  |
| `mne.preprocessing.read_fine_calibration` | parity | `FineCalibration::read`, `FineCalibration` | `test_dsp_maxwell_python` |  |
| `mne.preprocessing.remove_fmri_gradient_artifact` | parity | `remove_fmri_gradient_artifact()` | `test_dsp_gradient_remover` | TR onsets must increase and lie in the data (a negative onset is read from the end of the data by MNE-Python 1.13.2) |
| `mne.preprocessing.write_fine_calibration` | parity | `FineCalibration::write` | `test_dsp_maxwell_python` |  |
| `mne.read_proj` | parity | `mne_browse:browse.proj.load`; `FIFFStream::read_proj` | `test_fiff_stream_python` |  |
| `mne.set_bipolar_reference` | parity | `set_bipolar_reference()` | `test_dsp_eeg_reference` |  |
| `mne.set_eeg_reference` | parity | `mne_browse:browse.proj.eeg_reference`; `set_eeg_reference()`, `EegReference` | `test_dsp_eeg_reference` |  |
| `mne.write_proj` | parity | `mne_browse:browse.proj.save`; `FIFFStream::write_proj` | `test_fiff_stream_python` |  |
| `mne.channels.fix_mag_coil_types` | partial | `cli:mne_fix_mag_coil_types` | — |  |
| `mne.chpi.compute_chpi_amplitudes` | partial | `HPIFit::computeAmplitudes` | — | differs: the amplitudes of the coil frequencies inside the HPI fit; no time-resolved output |
| `mne.chpi.compute_chpi_locs` | partial | `HPIFit::fit` | — | differs: fits one buffer at a time (real-time HPI) |
| `mne.chpi.compute_head_pos` | partial | `HPIFit`, `HeadPositionStream` | — | differs: continuous head position of the real-time engine; no oracle against mne.chpi.compute_head_pos yet |
| `mne.chpi.filter_chpi` | partial | `FilterChpi` | — |  |
| `mne.chpi.get_chpi_info` | partial | `HPISensorSet` | — | differs: the coil frequencies come from the measurement info of the real-time HPI setup |
| `mne.compute_proj_evoked` | partial | `Projection::compute_from_evoked` | `test_fiff_core_python` | differs: meg='separate' only; explained_var is not stored. |
| `mne.io.Raw.add_events` | partial | `cli:mne_add_triggers` | — | differs: adds triggers to the stimulus channel of a FIFF file |
| `mne.io.Raw.compute_psd` | partial | `Spectrum::welch`, `Spectrum::multitaper` | — | differs: on the data matrix; no Raw-aware Spectrum |
| `mne.io.Raw.compute_tfr` | partial | `AverageTFR::morlet`, `AverageTFR::multitaper` | — | differs: on the data matrix; no RawTFR |
| `mne.io.Raw.describe` | partial | `mne_browse:browse.info` | — | differs: a summary of the recording; no per-channel statistics table |
| `mne.io.Raw.export` | partial | `cli:mne_raw2mat` | — | differs: MATLAB .mat only |
| `mne.io.Raw.fix_mag_coil_types` | partial | `cli:mne_fix_mag_coil_types` | — |  |
| `mne.io.Raw.interpolate_bads` | partial | `mne_analyze:analyze.preprocess.interpolate_bads`; `interpolate_bads()`, `make_interpolation_matrix()` | `test_dsp_preprocessing_python` | differs: EEG by spherical splines as MNE-Python; bad MEG channels are not interpolated by field mapping (maxwell_filter() reconstructs them) |
| `mne.io.Raw.set_montage` | partial | `DigMontage` | — | differs: montages fill the digitization; no set_montage on a Raw |
| `mne.preprocessing.EOGRegression` | partial | `EOGRegression` | `test_dsp_eog_regression` | differs: matrix input; no Epochs/Evoked, picks argument or proj handling |
| `mne.preprocessing.ICA.find_bads_muscle` | partial | `ICALabel` | — | differs: ICALabel labels muscle components; no spectral slope criterion |
| `mne.preprocessing.Xdawn` | partial | `Xdawn` | — |  |
| `mne.preprocessing.annotate_amplitude` | partial | `annotate_amplitude()`, `AnnotateArtifact` | `test_dsp_annotate_artifact` | differs: scalar thresholds for all data channels; BAD_ACQ_SKIP spans not skipped; a channel bad for both reasons listed once |
| `mne.preprocessing.compute_bridged_electrodes` | partial | `BridgedElectrodes` | — |  |
| `mne.preprocessing.compute_current_source_density` | partial | `SurfaceLaplacian::compute`, `SurfaceLaplacian` | `test_surface_laplacian` | differs: data matrix plus positions; no Info conversion |
| `mne.preprocessing.regress_artifact` | partial | `EOGRegression::fitApply` | — | differs: matrix input; no betas input or output |
| `mne.chpi.compute_chpi_snr` | missing | — | — | no cHPI SNR |
| `mne.chpi.extract_chpi_locs_ctf` | missing | — | — | CTF head localisation channels are not read |
| `mne.chpi.extract_chpi_locs_kit` | missing | — | — | KIT head localisation is not read |
| `mne.chpi.get_active_chpi` | missing | — | — | no count of active coils over time |
| `mne.chpi.refit_hpi` | missing | — | — | no refit of the digitized HPI coils |
| `mne.io.Raw.get_montage` | missing | — | — | no montage from a recording's digitization |
| `mne.io.Raw.interpolate_to` | missing | — | — | no interpolation to another montage |
| `mne.preprocessing.ICA.find_bads_ref` | missing | — | — | no reference-channel ICA criterion |
| `mne.preprocessing.ICA.save` | missing | — | — | no writer of ICA solutions |
| `mne.preprocessing.apply_pca_obs` | missing | — | — | PCA-OBS cardiac removal not ported |
| `mne.preprocessing.compute_fine_calibration` | missing | — | — | fine calibration not ported |
| `mne.preprocessing.compute_proj_hfc` | missing | — | — | homogeneous field correction not ported |
| `mne.preprocessing.corrmap` | missing | — | — | ICA corrmap not ported |
| `mne.preprocessing.cortical_signal_suppression` | missing | — | — | CSS not ported |
| `mne.preprocessing.equalize_bads` | missing | — | — |  |
| `mne.preprocessing.eyetracking.Calibration` | missing | — | — | eye-tracking processing is not ported |
| `mne.preprocessing.eyetracking.convert_units` | missing | — | — | eye-tracking processing is not ported |
| `mne.preprocessing.eyetracking.get_screen_visual_angle` | missing | — | — | eye-tracking processing is not ported |
| `mne.preprocessing.eyetracking.interpolate_blinks` | missing | — | — | eye-tracking processing is not ported |
| `mne.preprocessing.eyetracking.read_eyelink_calibration` | missing | — | — | eye-tracking processing is not ported |
| `mne.preprocessing.eyetracking.set_channel_types_eyetrack` | missing | — | — | eye-tracking processing is not ported |
| `mne.preprocessing.ieeg.make_montage_volume` | missing | — | — | iEEG montage registration and projection are not ported (IEEGImplantation holds contacts and leads) |
| `mne.preprocessing.ieeg.project_sensors_onto_brain` | missing | — | — | iEEG montage registration and projection are not ported (IEEGImplantation holds contacts and leads) |
| `mne.preprocessing.ieeg.warp_montage` | missing | — | — | iEEG montage registration and projection are not ported (IEEGImplantation holds contacts and leads) |
| `mne.preprocessing.interpolate_bridged_electrodes` | missing | — | — | bridged electrode repair not ported |
| `mne.preprocessing.maxwell_filter_prepare_emptyroom` | missing | — | — | empty-room Maxwell prep not ported |
| `mne.preprocessing.nirs.beer_lambert_law` | missing | — | — | fNIRS processing is not ported |
| `mne.preprocessing.nirs.optical_density` | missing | — | — | fNIRS processing is not ported |
| `mne.preprocessing.nirs.scalp_coupling_index` | missing | — | — | fNIRS processing is not ported |
| `mne.preprocessing.nirs.short_channels` | missing | — | — | fNIRS processing is not ported |
| `mne.preprocessing.nirs.source_detector_distances` | missing | — | — | fNIRS processing is not ported |
| `mne.preprocessing.nirs.tddr` | missing | — | — | fNIRS processing is not ported |
| `mne.preprocessing.oversampled_temporal_projection` | missing | — | — | OTP not ported |
| `mne.preprocessing.read_ica` | missing | — | — | ICA solution I/O not ported |
| `mne.preprocessing.read_ica_eeglab` | missing | — | — | EEGLAB ICA reader not ported |
| `mne.preprocessing.realign_raw` | missing | — | — | raw realignment not ported |

Out of scope:

- mixin of the Python classes; its methods are listed with Raw, Epochs and Evoked: `mne.filter.FilterMixin`
- FFT length helper of numpy/scipy; MNE-CPP's FFT sizes are internal: `mne.filter.next_fast_len`
- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.io.Raw.apply_function`, `mne.io.Raw.close`, `mne.io.Raw.copy`, `mne.io.Raw.load_data`, `mne.io.Raw.time_as_index`, `mne.preprocessing.ICA.copy`
- pandas export; MNE-CPP exports matrices (MatrixIo, MatFile) and FIFF: `mne.io.Raw.to_data_frame`
- sklearn score-func registry; Python helper: `mne.preprocessing.get_score_funcs`

## Events, epochs and evoked

Events, annotations, epochs, averaging and evoked responses.

26 at parity, 42 partial, 61 missing, 14 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Annotations` | parity | `mne_browse:browse.annotations.add`, `mne_browse:browse.annotations.list`; `Annotations`, `TimedAnnotations`, `BadSpan` | `test_browse_core` |  |
| `mne.Epochs` | parity | `mne_browse:browse.average.parameters`, `mne_analyze:analyze.evoked.average`; `Epochs`, `EpochParameters`, `EpochGroup`, `EpochsFile` | `test_epochs`, `test_browse_core` |  |
| `mne.Epochs.average` | parity | `mne_browse:browse.average`, `mne_analyze:analyze.evoked.average`; `Epochs::average` | `test_browse_core`, `test_analyze_core`, `test_stats_covariance_estimation` |  |
| `mne.Epochs.reconstruct_proj` | parity | `reconstruct_proj()`, `ReconstructionRank` | `test_dsp_reconstruct_proj` | one mapping for all epochs. mne.Epochs.reconstruct_proj of MNE-Python 1.13.2 raises AttributeError (it writes to self.data); the oracle is mne.Evoked.reconstruct_proj of every epoch |
| `mne.Epochs.reset_drop_log_selection` | parity | `Epochs::resetIndex` | `test_core_epochs_drop_log` | legacy name of reset_index in MNE-Python 1.13; one function in MNE-CPP (no alias, D28); deprecated in MNE-Python |
| `mne.Epochs.reset_index` | parity | `Epochs::resetIndex` | `test_core_epochs_drop_log` | Epochs::readEpochs keeps the selection and the drop log of mne.Epochs (IGNORED, NO_DATA, TOO_SHORT, USER, the channels over their limit) |
| `mne.Evoked` | parity | `mne_browse:browse.average.show`, `mne_analyze:analyze.view.condition`; `Evoked` | `test_fiff_io_evoked_info` |  |
| `mne.Evoked.apply_baseline` | parity | `cli:mne_change_baselines`; `Evoked::applyBaselineCorrection` | `test_tool_preproc_helpers` |  |
| `mne.Evoked.crop` | parity | `Evoked::crop` | `test_fiff_io_evoked_info` |  |
| `mne.Evoked.get_data` | parity | `mne_browse:browse.average.list`; `Evoked` | `test_browse_core` |  |
| `mne.Evoked.pick_channels` | parity | `Evoked::pick_channels` | `test_compute_raw_inverse`, `test_inv_cov_python` | deprecated in MNE-Python |
| `mne.Evoked.reconstruct_proj` | parity | `reconstruct_proj()`, `ReconstructionRank` | `test_dsp_reconstruct_proj` | geometry-based (accurate, fast, origin auto or given) and through a forward solution (rank estimated, info or per type); with a forward solution the field covariance is formed in float64 (MNE-Python 1.13.2: float32) and a rank dict counts only the types reconstructed (MNE-Python 1.13.2 adds all types of the dict) |
| `mne.HEDAnnotations` | parity | `HEDAnnotations`, `HEDSchema`, `HEDString` | `test_core_hed_python` | HED 8.3.0 schema bundled (validation as hedtools 1.3.0: errors only, no definitions). repr(mne.HEDAnnotations) appends ' ...' also to strings it did not shorten; HEDAnnotations::summary() marks only shortened ones |
| `mne.combine_evoked` | parity | `Evoked::combine` | `test_fiff_io_evoked_info` | weights="nave", "equal" or explicit weights; nave rounded to an integer as written to FIFF. |
| `mne.concatenate_epochs` | parity | `Epochs::concatenateEpochs` | `test_epochs` |  |
| `mne.concatenate_events` | parity | `Events::concatenate` | `test_fiff_core_python` |  |
| `mne.count_events` | parity | `Events::count` | `test_fiff_core_python` |  |
| `mne.find_events` | parity | `mne_browse:browse.events.find`; `Events::find_events` | `test_fiff_core_python` |  |
| `mne.make_fixed_length_events` | parity | `Events::make_fixed_length` | `test_fiff_core_python` |  |
| `mne.merge_events` | parity | `Events::merge` | `test_fiff_core_python` |  |
| `mne.pick_events` | parity | `Events::pick` | `test_fiff_core_python` |  |
| `mne.read_epochs` | parity | `read_epochs()`, `EpochsFile` | `test_io_epochs_python` | -epo.fif with metadata, drop log, annotations and projectors (proj applied as EpochsFIF does); Epochs::readEpochs cuts epochs from raw data |
| `mne.read_events` | parity | `mne_browse:browse.events.load`; `read_events()`, `read_events_fif()`, `read_events_ascii()` | `test_fiff_core_python` |  |
| `mne.read_evokeds` | parity | `mne_browse:browse.average.load`, `mne_analyze:analyze.file.open`; `read_evoked()`, `read_evokeds()` | `test_core_evoked_python` |  |
| `mne.write_events` | parity | `mne_browse:browse.events.save`; `write_events()`, `write_events_fif()`, `write_events_ascii()` | `test_fiff_core_python` |  |
| `mne.write_evokeds` | parity | `mne_browse:browse.average.save`; `write_evokeds()` | `test_fiff_io_evoked_info` |  |
| `mne.Annotations.append` | partial | `mne_browse:browse.annotations.add`; `Annotations::push_back` | — |  |
| `mne.Annotations.count` | partial | `count_annotations()` | — |  |
| `mne.Annotations.crop` | partial | `Annotations::crop` | — |  |
| `mne.Annotations.delete` | partial | `mne_browse:browse.annotations.remove`; `Annotations::erase` | — |  |
| `mne.Annotations.save` | partial | `mne_browse:browse.annotations.save` | — |  |
| `mne.BaseEpochs` | partial | `Epochs` | — | differs: no crop/resample/save/metadata |
| `mne.Epochs.add_reference_channels` | partial | `add_reference_channels()` | — | differs: on the data matrix of each epoch |
| `mne.Epochs.anonymize` | partial | `cli:mne_anonymize` | — | differs: anonymizes FIFF files of any kind |
| `mne.Epochs.apply_baseline` | partial | `mne_browse:browse.average.parameters`; `Epochs::applyBaselineCorrection` | — | differs: baseline as a parameter of the epochs and the averaging; mean subtraction only |
| `mne.Epochs.compute_psd` | partial | `Spectrum::welch` | — | differs: per epoch matrix; no EpochsSpectrum |
| `mne.Epochs.compute_tfr` | partial | `AverageTFR::morlet` | — | differs: per epoch matrix; no EpochsTFR |
| `mne.Epochs.drop` | partial | `Epochs::dropRejected` | — | differs: drops rejected epochs; no drop by index with a reason |
| `mne.Epochs.drop_bad` | partial | `mne_browse:browse.average.parameters`; `Epochs::dropRejected` | — | differs: peak-to-peak and flat rejection per channel type |
| `mne.Epochs.drop_log_stats` | partial | `mne_browse:browse.average.list` | — | differs: the dropped epochs with their reasons per condition; no percentage summary |
| `mne.Epochs.export` | partial | `cli:mne_epochs2mat` | — | differs: MATLAB .mat only |
| `mne.Epochs.filter` | partial | `mne_browse:browse.filter`; `FIRFilter` | — | differs: epochs are cut from filtered raw data; no filtering of epochs |
| `mne.Epochs.get_channel_types` | partial | `InfoBase::channel_type` | — |  |
| `mne.Epochs.get_data` | partial | `Epochs::matrices` | — | differs: one matrix per epoch |
| `mne.Epochs.pick` | partial | `Epochs::pick_channels` | — | differs: index vectors |
| `mne.Epochs.pick_channels` | partial | `Epochs::pick_channels` | — | differs: index vectors; deprecated in MNE-Python |
| `mne.Epochs.set_eeg_reference` | partial | `set_eeg_reference()` | — | differs: on the data matrix of each epoch |
| `mne.Epochs.standard_error` | partial | `Evoked` | — | differs: the standard error is read and written as an evoked aspect; not computed from epochs |
| `mne.EpochsArray` | partial | `EpochData`, `Epochs::makeFixedLengthEpochs` | — | differs: no info/events-bearing array constructor |
| `mne.Evoked.add_reference_channels` | partial | `add_reference_channels()` | — | differs: on the data matrix |
| `mne.Evoked.anonymize` | partial | `cli:mne_anonymize` | — | differs: anonymizes FIFF files of any kind |
| `mne.Evoked.apply_proj` | partial | `Info::make_projector` | — | differs: the caller applies the projector of the Info to the data |
| `mne.Evoked.compute_psd` | partial | `Spectrum::welch` | — | differs: on the data matrix |
| `mne.Evoked.compute_tfr` | partial | `AverageTFR::morlet` | — | differs: on the data matrix |
| `mne.Evoked.get_channel_types` | partial | `InfoBase::channel_type` | — |  |
| `mne.Evoked.get_peak` | partial | `mne_analyze:analyze.results.peak` | — | differs: the peak of the source estimate; no sensor-space peak finder for evoked data |
| `mne.Evoked.pick` | partial | `Evoked::pick_channels` | — | differs: by names; no picks by type |
| `mne.Evoked.save` | partial | `mne_browse:browse.average.save`; `write_evokeds()` | — |  |
| `mne.Evoked.set_eeg_reference` | partial | `set_eeg_reference()` | — | differs: on the data matrix |
| `mne.EvokedArray` | partial | `Evoked` | — | differs: Evoked is filled in directly; no constructor from an array and Info |
| `mne.annotations_from_events` | partial | `annotations_from_events()` | — |  |
| `mne.baseline.rescale` | partial | `Evoked::applyBaselineCorrection`, `Epochs::applyBaselineCorrection` | — | differs: mode 'mean' (subtraction) only; no ratio, logratio, percent, zscore or zlogratio |
| `mne.count_annotations` | partial | `count_annotations()` | — |  |
| `mne.events_from_annotations` | partial | `events_from_annotations()`, `AnnotationEventUtils` | — |  |
| `mne.find_stim_steps` | partial | `Events::find_stim_steps` | `test_fiff_core_python` | differs: takes the stimulus channel data instead of a Raw object |
| `mne.grand_average` | partial | `cli:mne_average_estimates`; `EvokedSet::computeGrandAverage` | `test_fiff_io_evoked_info` | differs: Evoked only, drop_bads=True path; interpolate_bads and AverageTFR/Spectrum inputs are not supported. |
| `mne.make_fixed_length_epochs` | partial | `Epochs::makeFixedLengthEpochs` | `test_epochs` | differs: matrix input; no reject_by_annotation |
| `mne.read_annotations` | partial | `mne_browse:browse.annotations.load`; `read_annotations()` | — |  |
| `mne.AcqParserFIF` | missing | — | — | Elekta acquisition-parameter parser not ported |
| `mne.Annotations.rename` | missing | — | — | no renaming of descriptions |
| `mne.Annotations.set_durations` | missing | — | — | no change of durations |
| `mne.Epochs.add_annotations_to_metadata` | missing | — | — | epochs have no metadata |
| `mne.Epochs.add_channels` | missing | — | — | no API appends channels to epochs |
| `mne.Epochs.add_proj` | missing | — | — | projectors are applied before epoching; no projectors on epochs |
| `mne.Epochs.apply_hilbert` | missing | — | — | no Hilbert transform of epochs |
| `mne.Epochs.apply_proj` | missing | — | — | projectors are applied before epoching; no projectors on epochs |
| `mne.Epochs.as_type` | missing | — | — | no virtual channel remapping |
| `mne.Epochs.crop` | missing | — | — | no cropping of epochs |
| `mne.Epochs.decimate` | missing | — | — | no decimation of epochs |
| `mne.Epochs.del_proj` | missing | — | — | projectors are applied before epoching; no projectors on epochs |
| `mne.Epochs.drop_channels` | missing | — | — | no drop of channels on epochs |
| `mne.Epochs.equalize_event_counts` | missing | — | — | no equalisation of event counts |
| `mne.Epochs.get_annotations_per_epoch` | missing | — | — | no annotations per epoch |
| `mne.Epochs.get_montage` | missing | — | — | no montage from epochs |
| `mne.Epochs.interpolate_bads` | missing | — | — | no interpolation of bad channels |
| `mne.Epochs.interpolate_to` | missing | — | — | no interpolation to another montage |
| `mne.Epochs.pick_types` | missing | — | — | use pick_channels with InfoBase::pick_types; deprecated in MNE-Python |
| `mne.Epochs.rename_channels` | missing | — | — | no renaming on epochs |
| `mne.Epochs.reorder_channels` | missing | — | — | no channel reordering |
| `mne.Epochs.resample` | missing | — | — | no resampling of epochs |
| `mne.Epochs.save` | missing | — | — | no writer of -epo.fif files |
| `mne.Epochs.savgol_filter` | missing | — | — | no Savitzky-Golay filter |
| `mne.Epochs.set_annotations` | missing | — | — | epochs have no annotations |
| `mne.Epochs.set_channel_types` | missing | — | — | no change of channel types |
| `mne.Epochs.set_meas_date` | missing | — | — | no change of dates |
| `mne.Epochs.set_montage` | missing | — | — | no montage on epochs |
| `mne.Epochs.shift_time` | missing | — | — | no time shift of epochs |
| `mne.Epochs.subtract_evoked` | missing | — | — | no subtraction of the evoked response |
| `mne.Evoked.add_channels` | missing | — | — | no API appends channels |
| `mne.Evoked.add_proj` | missing | — | — | no projector editing on evoked |
| `mne.Evoked.apply_hilbert` | missing | — | — | no Hilbert transform of evoked data |
| `mne.Evoked.as_type` | missing | — | — | no virtual channel remapping |
| `mne.Evoked.decimate` | missing | — | — | no decimation of evoked data |
| `mne.Evoked.del_proj` | missing | — | — | no projector editing on evoked |
| `mne.Evoked.detrend` | missing | — | — | no detrending of evoked data |
| `mne.Evoked.drop_channels` | missing | — | — | no drop of channels |
| `mne.Evoked.export` | missing | — | — | no EEGLAB or MFF export of evoked data |
| `mne.Evoked.filter` | missing | — | — | no filtering of evoked data |
| `mne.Evoked.get_montage` | missing | — | — | no montage from evoked data |
| `mne.Evoked.interpolate_bads` | missing | — | — | no interpolation of bad channels (EvokedSet drops them) |
| `mne.Evoked.interpolate_to` | missing | — | — | no interpolation to another montage |
| `mne.Evoked.pick_types` | missing | — | — | no picks by type on evoked; deprecated in MNE-Python |
| `mne.Evoked.rename_channels` | missing | — | — | no renaming |
| `mne.Evoked.reorder_channels` | missing | — | — | no channel reordering |
| `mne.Evoked.resample` | missing | — | — | no resampling of evoked data |
| `mne.Evoked.savgol_filter` | missing | — | — | no Savitzky-Golay filter |
| `mne.Evoked.set_channel_types` | missing | — | — | no change of types |
| `mne.Evoked.set_meas_date` | missing | — | — | no change of dates |
| `mne.Evoked.set_montage` | missing | — | — | no montage on evoked data |
| `mne.Evoked.shift_time` | missing | — | — | no time shift |
| `mne.epochs.EpochsFIF` | missing | — | — | no reader of -epo.fif files |
| `mne.epochs.average_movements` | missing | — | — | no movement-compensated averaging |
| `mne.epochs.bootstrap` | missing | — | — | no bootstrap of epochs |
| `mne.epochs.combine_event_ids` | missing | — | — | no merging of event ids of epochs |
| `mne.epochs.equalize_epoch_counts` | missing | — | — | no equalisation of epoch counts |
| `mne.epochs.make_metadata` | missing | — | — | epochs have no metadata |
| `mne.event.define_target_events` | missing | — | — | no target/reference event definitions |
| `mne.event.match_event_names` | missing | — | — | event names are not matched with tags |
| `mne.event.shift_time_events` | missing | — | — | no event time shift |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.Annotations.copy`, `mne.Epochs.apply_function`, `mne.Epochs.copy`, `mne.Epochs.iter_evoked`, `mne.Epochs.load_data`, `mne.Epochs.next`, `mne.Epochs.time_as_index`, `mne.Evoked.apply_function`, `mne.Evoked.copy`, `mne.Evoked.time_as_index`
- pandas export; MNE-CPP exports matrices (MatrixIo, MatFile) and FIFF: `mne.Annotations.to_data_frame`, `mne.Epochs.to_data_frame`, `mne.Evoked.to_data_frame`
- mixin of the Python classes; its methods are listed with mne.Epochs: `mne.annotations.EpochAnnotationsMixin`

## Covariance

Noise covariance estimation, regularisation, rank and whitening.

8 at parity, 6 partial, 2 missing, 1 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Covariance` | parity | `mne_browse:browse.covariance.info`; `Covariance` | `test_core_covariance_python` |  |
| `mne.Covariance.pick_channels` | parity | `Covariance::pick_channels` | `test_lcmv_python`, `test_inv_cov_python` |  |
| `mne.compute_covariance` | parity | `mne_analyze:analyze.covariance.compute`, `mne_browse:browse.covariance.epochs`; `estimate_covariance()`, `epochs_covariance()`, `CovarianceStream`, `CovarianceEstimation`, `CovarianceMethodParams`, `CovarianceRank`, `CovarianceEstimate` | `test_stats_covariance_estimation`, `test_browse_core`, `test_analyze_core` |  |
| `mne.compute_raw_covariance` | parity | `mne_browse:browse.covariance.raw`, `mne_analyze:analyze.covariance.compute`; `CovarianceEstimator` | `test_stats_covariance_estimation`, `test_browse_core` |  |
| `mne.cov.prepare_noise_cov` | parity | `Covariance::prepare_noise_cov` | `test_inv_cov_python` |  |
| `mne.cov.regularize` | parity | `Covariance::regularize` | `test_core_covariance_python`, `test_inv_source_placement` |  |
| `mne.pick_channels_cov` | parity | `Covariance` | `test_lcmv_python` |  |
| `mne.read_cov` | parity | `read_cov()` | `test_core_covariance_python` | FIFF covariance I/O |
| `mne.Covariance.save` | partial | `mne_browse:browse.covariance.save`; `write_cov()` | — |  |
| `mne.compute_rank` | partial | `Linalg::rank` | — | differs: matrix rank; no per-type/info/SSP handling |
| `mne.cov.compute_whitener` | partial | `compute_whitener()`, `NoiseWhitener` | — |  |
| `mne.make_ad_hoc_cov` | partial | `Covariance` | — | differs: the diagonal of the ad-hoc covariance is filled in by the caller |
| `mne.whiten_evoked` | partial | `compute_whitener()` | — | differs: builds whitener; not applied to evoked |
| `mne.write_cov` | partial | `mne_browse:browse.covariance.save`; `write_cov()` | — | FIFF covariance I/O |
| `mne.Covariance.as_diag` | missing | — | — | no diagonal covariance |
| `mne.rank.estimate_rank` | missing | — | — | the rank estimate of the beamformers is internal; no API |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.Covariance.copy`

## Time-frequency

Spectra, time-frequency representations and cross-spectral densities.

10 at parity, 27 partial, 30 missing, 5 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.time_frequency.AverageTFR.save` | parity | `write_tfr()` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.EpochsSpectrum` | parity | `read_spectrum()`, `write_spectrum()`, `EpochsSpectrum` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.EpochsTFR` | parity | `read_tfrs()`, `write_tfr()`, `EpochsTFR` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.Spectrum.save` | parity | `write_spectrum()` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.dpss_windows` | parity | `DPSS::compute`, `DPSS` | `test_dsp_multitaper` |  |
| `mne.time_frequency.read_csd` | parity | `read_csd()` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.read_spectrum` | parity | `read_spectrum()` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.read_tfrs` | parity | `read_tfrs()` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.stftfreq` | parity | `Multitaper::calculateFFTFreqs` | `test_math_multitaper` |  |
| `mne.time_frequency.write_tfrs` | parity | `write_tfrs()` | `test_dsp_tfr_io_python` |  |
| `mne.time_frequency.AverageTFR` | partial | `AverageTFR` | `test_dsp_average_tfr` | differs: no channel operations, cropping, decimation or baseline |
| `mne.time_frequency.AverageTFR.get_data` | partial | `AverageTFR` | — | differs: the power matrix |
| `mne.time_frequency.AverageTFRArray` | partial | `AverageTFR` | — | differs: result struct only |
| `mne.time_frequency.BaseTFR` | partial | `AverageTFR` | — | differs: no common TFR base class |
| `mne.time_frequency.CrossSpectralDensity` | partial | `CrossSpectralDensity` | `test_dsp_cross_spectral_density` | differs: no picking of channels or frequencies, no mean or sum over frequencies |
| `mne.time_frequency.EpochsSpectrumArray` | partial | `EpochsSpectrum::fromArray` | `test_dsp_tfr_io_python` | differs: it holds power spectra only: no complex (Fourier) data, taper or segment dimension, or weights |
| `mne.time_frequency.EpochsTFRArray` | partial | `EpochsTFR::fromArray` | `test_dsp_tfr_io_python` | differs: it holds power only: no complex data, taper dimension, metadata or weights |
| `mne.time_frequency.RawTFR` | partial | `AverageTFR::morlet`, `read_tfrs()` | `test_dsp_tfr_io_python` | differs: an AverageTFR without nave; no channel operations, cropping or baseline |
| `mne.time_frequency.RawTFRArray` | partial | `AverageTFR` | — | differs: result struct only |
| `mne.time_frequency.Spectrum` | partial | `Spectrum` | `test_dsp_spectrum` | differs: no channel operations or topographic plots |
| `mne.time_frequency.Spectrum.get_data` | partial | `Spectrum` | — | differs: the PSD matrix and its frequencies |
| `mne.time_frequency.SpectrumArray` | partial | `Spectrum` | — | differs: PSD and frequencies only; no Info, plotting or I/O |
| `mne.time_frequency.csd_array_fourier` | partial | `CrossSpectralDensity::fourier` | `test_dsp_cross_spectral_density` | differs: 2-D input; no averaging over epochs |
| `mne.time_frequency.csd_array_morlet` | partial | `CrossSpectralDensity::morlet` | `test_dsp_cross_spectral_density` | differs: 2-D input; no averaging over epochs |
| `mne.time_frequency.csd_array_multitaper` | partial | `CrossSpectralDensity::multitaper` | `test_dsp_cross_spectral_density` | differs: 2-D input; no averaging over epochs |
| `mne.time_frequency.csd_fourier` | partial | `CrossSpectralDensity::fourier` | `test_dsp_cross_spectral_density` | differs: matrix input; no Epochs object |
| `mne.time_frequency.csd_morlet` | partial | `CrossSpectralDensity::morlet` | `test_dsp_cross_spectral_density` | differs: matrix input; no Epochs object |
| `mne.time_frequency.csd_multitaper` | partial | `CrossSpectralDensity::multitaper` | `test_dsp_cross_spectral_density` | differs: matrix input; no Epochs object |
| `mne.time_frequency.morlet` | partial | `AverageTFR::morletWavelet` | `test_dsp_average_tfr` | differs: one frequency per call; no sigma |
| `mne.time_frequency.psd_array_multitaper` | partial | `Spectrum::multitaper` | `test_dsp_multitaper` | differs: normalization='full' only, no adaptive weights or fmin/fmax |
| `mne.time_frequency.psd_array_welch` | partial | `Spectrum::welch` | `test_dsp_spectrum` | differs: overlap as a fraction, n_per_seg = n_fft, mean average only, no fmin/fmax |
| `mne.time_frequency.stft` | partial | `Spectrogram::make_spectrogram` | — | differs: Gaussian-window magnitude only; no complex output/istft |
| `mne.time_frequency.tfr.cwt` | partial | `AverageTFR::morlet` | — | differs: Morlet wavelets of the library only; no user wavelets |
| `mne.time_frequency.tfr_array_morlet` | partial | `AverageTFR::morlet` | `test_dsp_average_tfr` | differs: power only; single epoch; no complex/ITC |
| `mne.time_frequency.tfr_array_multitaper` | partial | `AverageTFR::multitaper` | `test_dsp_multitaper` | differs: power for one epoch; no complex/ITC/decim |
| `mne.time_frequency.tfr_morlet` | partial | `AverageTFR::morlet`, `AverageTFR` | `test_dsp_average_tfr` | differs: no Epochs input, averaging or ITC; deprecated in MNE-Python |
| `mne.time_frequency.tfr_multitaper` | partial | `AverageTFR::multitaper` | `test_dsp_multitaper` | differs: matrix input; no Epochs/Evoked, averaging or ITC; deprecated in MNE-Python |
| `mne.time_frequency.AverageTFR.add_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.AverageTFR.add_reference_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.AverageTFR.apply_baseline` | missing | — | — | the TFR result is a matrix without baseline, cropping, decimation or figures |
| `mne.time_frequency.AverageTFR.crop` | missing | — | — | the TFR result is a matrix without baseline, cropping, decimation or figures |
| `mne.time_frequency.AverageTFR.decimate` | missing | — | — | the TFR result is a matrix without baseline, cropping, decimation or figures |
| `mne.time_frequency.AverageTFR.drop_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.AverageTFR.get_channel_types` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.AverageTFR.pick` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.AverageTFR.pick_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures; deprecated in MNE-Python |
| `mne.time_frequency.AverageTFR.pick_types` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures; deprecated in MNE-Python |
| `mne.time_frequency.AverageTFR.reorder_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.AverageTFR.shift_time` | missing | — | — | the TFR result is a matrix without baseline, cropping, decimation or figures |
| `mne.time_frequency.Spectrum.add_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.add_reference_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.drop_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.get_channel_types` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.pick` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.pick_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures; deprecated in MNE-Python |
| `mne.time_frequency.Spectrum.pick_types` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures; deprecated in MNE-Python |
| `mne.time_frequency.Spectrum.reorder_channels` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.units` | missing | — | — | no units of spectra |
| `mne.time_frequency.combine_spectrum` | missing | — | — | no spectrum combination |
| `mne.time_frequency.combine_tfr` | missing | — | — |  |
| `mne.time_frequency.csd_tfr` | missing | — | — |  |
| `mne.time_frequency.fit_iir_model_raw` | missing | — | — | AR/IIR model PSD not ported |
| `mne.time_frequency.fwhm` | missing | — | — | wavelet FWHM helper not ported |
| `mne.time_frequency.istft` | missing | — | — | inverse STFT not ported |
| `mne.time_frequency.pick_channels_csd` | missing | — | — |  |
| `mne.time_frequency.tfr_array_stockwell` | missing | — | — | Stockwell TFR not ported |
| `mne.time_frequency.tfr_stockwell` | missing | — | — | Stockwell TFR not ported; deprecated in MNE-Python |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.time_frequency.AverageTFR.copy`, `mne.time_frequency.AverageTFR.time_as_index`, `mne.time_frequency.Spectrum.copy`
- pandas export; MNE-CPP exports matrices (MatrixIo, MatFile) and FIFF: `mne.time_frequency.AverageTFR.to_data_frame`, `mne.time_frequency.Spectrum.to_data_frame`

## Connectivity

mne-connectivity: spectral, envelope and effective connectivity.

1 at parity, 6 partial, 20 missing, 0 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne_connectivity.envelope_correlation` | parity | `mne_analyze:analyze.connectivity.compute`; `AmplitudeEnvelopeCorrelation` | `test_connectivity_amplitude_envelope_correlation`, `test_analyze_core` |  |
| `mne_connectivity.Connectivity` | partial | `ConnectivityNetwork`, `ConnectivityData` | — | differs: a network of nodes and weighted edges; no xarray container or I/O |
| `mne_connectivity.SpectralConnectivity` | partial | `ConnectivityData` | — | differs: the result matrices of the metrics; no frequency axis object |
| `mne_connectivity.degree` | partial | `ConnectivityNetwork::degree` | — | differs: per node of a thresholded network |
| `mne_connectivity.spectral_connectivity_epochs` | partial | `mne_analyze:analyze.connectivity.compute`; `Coherence`, `Coherency`, `ImagCoherence`, `PhaseLockingValue`, `PhaseLagIndex`, `WeightedPhaseLagIndex`, `UnbiasedSquaredPhaseLagIndex`, `DebiasedSquaredWeightedPhaseLagIndex`, `GrangerCausality`, `ConnectivityData` | `test_spectral_connectivity`, `test_connectivity_directed`, `test_analyze_core` | differs: bivariate metrics of all pairs; no indices, multivariate methods (mic, mim, cacoh, gc_tr) or faverage options; Granger causality from a least-squares VAR fit of each pair, not by the state-space method; PartialDirectedCoherence and DirectedTransferFunction have no counterpart in mne-connectivity |
| `mne_connectivity.symmetric_orth` | partial | `AmplitudeEnvelopeCorrelation` | — | differs: pairwise orthogonalization inside the envelope correlation; no symmetric multivariate orthogonalization |
| `mne_connectivity.vector_auto_regression` | partial | `MVARModel` | — | differs: the MVAR model of the Granger, PDC and DTF metrics |
| `mne_connectivity.CoherencyDecomposition` | missing | — | — | no multivariate coherency decomposition |
| `mne_connectivity.EpochConnectivity` | missing | — | — | no per-epoch connectivity container |
| `mne_connectivity.EpochSpectralConnectivity` | missing | — | — | no per-epoch connectivity container |
| `mne_connectivity.EpochSpectroTemporalConnectivity` | missing | — | — | no per-epoch connectivity container |
| `mne_connectivity.EpochTemporalConnectivity` | missing | — | — | no per-epoch connectivity container |
| `mne_connectivity.SpectroTemporalConnectivity` | missing | — | — | no time-frequency connectivity container |
| `mne_connectivity.TemporalConnectivity` | missing | — | — | no time-resolved connectivity container |
| `mne_connectivity.check_indices` | missing | — | — | no seed/target indices |
| `mne_connectivity.make_signals_in_freq_bands` | missing | — | — | no simulated coupled signals |
| `mne_connectivity.make_surrogate_data` | missing | — | — | no surrogate data |
| `mne_connectivity.make_surrogate_evoked_data` | missing | — | — | no surrogate data |
| `mne_connectivity.make_surrogate_resting_data` | missing | — | — | no surrogate data |
| `mne_connectivity.phase_slope_index` | missing | — | — | no phase slope index |
| `mne_connectivity.phase_slope_index_time` | missing | — | — | no phase slope index |
| `mne_connectivity.read_connectivity` | missing | — | — | no reader of connectivity files |
| `mne_connectivity.seed_target_indices` | missing | — | — | no seed/target indices |
| `mne_connectivity.seed_target_multivariate_indices` | missing | — | — | no seed/target indices |
| `mne_connectivity.select_order` | missing | — | — | no model order selection of the MVAR model |
| `mne_connectivity.spectral_connectivity_time` | missing | — | — | no time-resolved spectral connectivity |
| `mne_connectivity.wsmi` | missing | — | — | no weighted symbolic mutual information |

## Statistics

Parametric tests, cluster permutation tests, multiple comparisons and adjacency.

21 at parity, 0 partial, 10 missing, 0 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.label_adjacency` | parity | `label_adjacency()` | `test_fwd_label_adjacency` |  |
| `mne.spatial_src_adjacency` | parity | `Adjacency::fromSourceSpace` | `test_stats_cluster_permutation_test` |  |
| `mne.spatial_tris_adjacency` | parity | `Adjacency` | `test_stats_cluster_permutation_test` |  |
| `mne.spatio_temporal_src_adjacency` | parity | `Adjacency::fromSourceSpaceTemporal` | `test_stats_cluster_permutation_test` |  |
| `mne.spatio_temporal_tris_adjacency` | parity | `Adjacency` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.bonferroni_correction` | parity | `MultipleComparisonCorrection::bonferroni`, `MultipleComparisonCorrection` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.combine_adjacency` | parity | `Adjacency::combine`, `Adjacency` | `test_stats_cluster_permutation_test` | integer dimensions via Adjacency::chain |
| `mne.stats.erp.compute_area` | parity | `compute_erp_area()`, `ErpArea` | `test_stats_erp_measures` |  |
| `mne.stats.erp.compute_frac_area_latency` | parity | `compute_erp_fractional_area_latency()`, `ErpFractionalArea` | `test_stats_erp_measures` |  |
| `mne.stats.erp.compute_frac_peak_latency` | parity | `compute_erp_fractional_peak_latency()`, `ErpFractionalPeak` | `test_stats_erp_measures` | the onset is that of the deflection of the peak (searched back from the peak, Luck 2014); MNE-Python 1.13.2 takes the first sample of the window at or above the fraction, an earlier deflection in 88 channel rows of the oracle (reported upstream) |
| `mne.stats.erp.compute_peak` | parity | `compute_erp_peak()`, `ErpPeak` | `test_stats_erp_measures` |  |
| `mne.stats.f_oneway` | parity | `ClusterPermutationTest`, `FTest` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.fdr_correction` | parity | `MultipleComparisonCorrection::fdr`, `MultipleComparisonCorrection` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.permutation_cluster_1samp_test` | parity | `ClusterPermutationTest::oneSamplePermutationTest` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.permutation_cluster_test` | parity | `ClusterPermutationTest::fTestPermutationTest`, `ClusterPermutationTest` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.permutation_t_test` | parity | `TTest::permutation` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.spatio_temporal_cluster_1samp_test` | parity | `ClusterPermutationTest` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.spatio_temporal_cluster_test` | parity | `ClusterPermutationTest` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.ttest_1samp_no_p` | parity | `ClusterPermutationTest`, `TTest` | `test_stats_cluster_permutation_test` |  |
| `mne.stats.ttest_ind_no_p` | parity | `ClusterPermutationTest` | `test_stats_cluster_permutation_test` |  |
| `mne.volume_label_adjacency` | parity | `volume_label_adjacency()`, `VolumeLabelAdjacency` | `test_fwd_label_adjacency` | returns every label of the atlas FreeSurferColorLUT knows, also those without a source, as MNE-Python 1.13.2 does (its docstring says only those with a source); label names as in MNE-Python's LUT (Left-Thalamus-Proper for id 10) |
| `mne.spatial_dist_adjacency` | missing | — | — | no distance-based source adjacency |
| `mne.spatial_inter_hemi_adjacency` | missing | — | — | no inter-hemisphere adjacency |
| `mne.spatio_temporal_dist_adjacency` | missing | — | — | no distance-based source adjacency |
| `mne.stats.bootstrap_confidence_interval` | missing | — | — | bootstrap CI not ported |
| `mne.stats.erp.compute_sme` | missing | — | — | no standardised measurement error |
| `mne.stats.f_mway_rm` | missing | — | — | RM-ANOVA not ported |
| `mne.stats.f_threshold_mway_rm` | missing | — | — | RM-ANOVA threshold not ported |
| `mne.stats.linear_regression` | missing | — | — | channel-wise regression not ported |
| `mne.stats.linear_regression_raw` | missing | — | — | raw linear regression (rERP) not ported |
| `mne.stats.summarize_clusters_stc` | missing | — | — | cluster summary stc not ported |

## Anatomy, coregistration and forward

Surfaces, BEM, source spaces, coordinate transforms, coregistration and the forward solution.

32 at parity, 39 partial, 22 missing, 12 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Forward` | parity | `mne_analyze:analyze.forward.compute`; `Forward` | `test_mne_forward_ops` |  |
| `mne.Forward.pick_channels` | parity | `Forward::pick_channels` | `test_lcmv_python`, `test_mne_label_python` |  |
| `mne.SourceSpaces.save` | parity | `SourceSpace::writeToStream` | `test_fwd_source_space_ops_python` |  |
| `mne.Transform` | parity | `Transform` | `test_core_transform` |  |
| `mne.apply_forward` | parity | `apply_forward()` | `test_mne_forward_ops` |  |
| `mne.average_forward_solutions` | parity | `cli:mne_average_forward_solutions` | `test_tool_forward_surface` |  |
| `mne.bem.fit_sphere_to_headshape` | parity | `cli:mne_fit_sphere_to_surf`; `fit_sphere_to_headshape()`, `SensorFieldMapper::fitSphereOrigin` | `test_dsp_maxwell_python` | fit_sphere_to_headshape() fits the head shape as MNE-Python (dig_kinds='auto'); mne_fit_sphere_to_surf fits a surface |
| `mne.bem.make_flash_bem` | parity | `cli:mne_flash_bem` | `test_mne_flash_bem` |  |
| `mne.bem.make_watershed_bem` | parity | `cli:mne_watershed_bem`, `mne_analyze:analyze.anatomy.watershed` | `test_mne_watershed_bem` |  |
| `mne.forward.compute_depth_prior` | parity | `Forward::compute_depth_prior` | `test_mne_forward_ops` |  |
| `mne.forward.is_fixed_orient` | parity | `Forward::isFixedOrient` | `test_mne_forward_ops` |  |
| `mne.get_meg_helmet_surf` | parity | `BrainDataLoader::loadHelmetSurface` | `test_field_map` |  |
| `mne.gui.dipolefit` | parity | `mne_analyze:analyze.dipoles.fit`, `mne_analyze:analyze.dipoles.select`, `mne_analyze:analyze.dipoles.inspect`, `mne_analyze:analyze.dipoles.save`, `mne_analyze:analyze.dipoles.keep`, `mne_analyze:analyze.dipoles.kept`, `mne_analyze:analyze.dipoles.forget`, `mne_analyze:analyze.dipoles.refit`; view: MNE Analyze: the Dipoles step (fit, keep, compare, refit; sources on the brain, the MRI and their courses) | `scenario:mne-analyze/dipole-fitting` | fits mne.fit_dipole's dipoles of a time window to chosen channels (types, Vectorview regions, names; bads left out), keeps dipoles of several fits, compares them and refits them together as a multi-dipole model (test_analyze_dipoles against MNE-Python on the same channel subsets) |
| `mne.make_bem_model` | parity | `cli:mne_surf2bem`, `mne_analyze:analyze.anatomy.bem_model`; `BEMSurfaceSet`, `ConductorModel`, `BEMModelSetup`, `BEMModel` | `test_fwd_anatomy_setup` |  |
| `mne.make_bem_solution` | parity | `cli:mne_setup_forward_model`, `mne_analyze:analyze.anatomy.bem_solution`; `ConductorModel` | `test_fwd_bem_driver_python` |  |
| `mne.make_forward_solution` | parity | `cli:mne_forward_solution`, `mne_analyze:analyze.forward.compute`; `ForwardSolver`, `ForwardStream` | `test_fwd_python`, `test_fwd_sample_forward`, `test_analyze_core` | forward pipeline |
| `mne.make_sphere_model` | parity | `cli:mne_make_sphere_bem`; `EEGSphereModel`, `Sphere` | `test_fwd_python` |  |
| `mne.pick_channels_forward` | parity | `Forward::pick_channels` | `test_lcmv_python` |  |
| `mne.pick_types_forward` | parity | `Forward::pick_types` | `test_mne_forward_ops` |  |
| `mne.read_bem_solution` | parity | `ConductorModel::fwd_bem_load_solution` | `test_analyze_core` |  |
| `mne.read_bem_surfaces` | parity | `cli:mne_list_bem`; `BEMSurfaceSet` | `test_fwd_source_space_ops_python` |  |
| `mne.read_forward_solution` | parity | `Forward::read` | `test_mne_forward_ops` | FIFF forward I/O |
| `mne.read_morph_map` | parity | `cli:mne_make_morph_maps` | `test_fwd_source_space_ops_python` |  |
| `mne.read_source_spaces` | parity | `SourceSpace::read` | `test_fwd_source_space_python` | FIFF source-space I/O |
| `mne.read_trans` | parity | `mne_analyze:analyze.coreg.trans`; `read_trans()` | `test_fiff_fs_library` |  |
| `mne.setup_source_space` | parity | `cli:mne_make_source_space`, `mne_analyze:analyze.anatomy.source_space`; `SourceSpacing`, `SourceSpaceSetup` | `test_fwd_anatomy_setup` | surface source space |
| `mne.setup_volume_source_space` | parity | `cli:mne_volume_source_space` | `test_fwd_source_space_ops_python` | volume source space |
| `mne.transforms.get_ras_to_neuromag_trans` | parity | `ras_to_neuromag_transform()` | `test_acq_fiff_head_digitization` |  |
| `mne.transforms.invert_transform` | parity | `Transform::invert_transform` | `test_core_transform` |  |
| `mne.write_bem_solution` | parity | `ConductorModel::fwd_bem_save_model` | `test_fwd_bem_driver_python` |  |
| `mne.write_forward_solution` | parity | `Forward::write` | `test_mne_forward_ops` | FIFF forward I/O |
| `mne.write_trans` | parity | `mne_analyze:analyze.coreg.save`; `write_trans()` | `test_core_transform` |  |
| `mne.Forward.save` | partial | `Forward::write` | — |  |
| `mne.SourceSpaces` | partial | `SourceSpace` | — |  |
| `mne.apply_forward_raw` | partial | `apply_forward()` | — | differs: returns evoked-shaped data, no Raw object |
| `mne.bem.ConductorModel` | partial | `ConductorModel` | — |  |
| `mne.bem.convert_flash_mris` | partial | `cli:mne_flash_bem` | — | differs: part of mne_flash_bem |
| `mne.bem.make_scalp_surfaces` | partial | `cli:mne_make_scalp_surfaces`, `mne_analyze:analyze.anatomy.head` | — |  |
| `mne.convert_forward_solution` | partial | `Forward` | `test_fwd_python` | differs: fixed/free orientation |
| `mne.coreg.Coregistration` | partial | `mne_analyze:analyze.coreg.fit_fiducials`, `mne_analyze:analyze.coreg.fit_icp`, `mne_analyze:analyze.coreg.omit`, `mne_analyze:analyze.coreg.reset`; `Coregistration`, `HeadToMriFit` | `test_fwd_head_to_mri_fit`, `scenario:mne-analyze/cookbook-walkthrough` | differs: no MRI scaling (scale_mri); fits rotation and translation |
| `mne.coreg.coregister_fiducials` | partial | `mne_analyze:analyze.coreg.fit_fiducials`; `HeadToMriFit` | — |  |
| `mne.decimate_surface` | partial | `BEMSurface::makeScalpSurfaces` | — | differs: BEMSurface input only; vertex (not triangle) target |
| `mne.dig_mri_distances` | partial | `mne_analyze:analyze.coreg.status`; `HeadToMriFit` | — | differs: the distances of the coregistration's points to the scalp, without the info/trans/subject wrapper |
| `mne.forward.compute_orient_prior` | partial | `Forward::compute_orient_prior` | `test_mne_forward_ops` | differs: a Cartesian forward with loose < 1 falls back to loose 1 and a fixed-orientation forward ignores loose (mne-python raises) |
| `mne.forward.restrict_forward_to_label` | partial | `Forward` | `test_mne_label_python` | differs: label restriction limited |
| `mne.get_head_surf` | partial | `BEMSurfaceSet` | — | differs: readable via BEMSurfaceSet; no subject/path lookup |
| `mne.get_volume_labels_from_aseg` | partial | `AtlasLookup::load` | — | differs: loads aseg; no listing of present labels |
| `mne.grade_to_vertices` | partial | `SourceSpace::gradeToVertices` | `test_fwd_source_space_ops_python` | differs: Integer grade; grade=None and vertex lists need no computation. |
| `mne.gui.coregistration` | partial | `mne_analyze:analyze.coreg.fiducials`, `mne_analyze:analyze.coreg.fit_icp`, `mne_analyze:analyze.coreg.nudge`, `mne_analyze:analyze.coreg.save`; view: MNE Analyze: the Alignment step (head, MRI fiducials, digitized points, fits) | — | differs: no MRI scaling |
| `mne.head_to_mni` | partial | `TransformSet::headToMni` | `test_fiff_core_python` | differs: head points only; MNI transform from talairach.xfm |
| `mne.head_to_mri` | partial | `Transform::apply_inverse_trans` | `test_core_transform` | differs: kind='mri' only; kind='ras' and unscale are not ported. |
| `mne.make_field_map` | partial | `mne_analyze:analyze.view.field`; `FieldMap::computeMegMapping`, `FieldMap::computeEegMapping` | `test_field_map` | differs: mapping matrices; no evoked/trans/subject wrapper |
| `mne.make_forward_dipole` | partial | `ForwardSolver` | — | differs: dipole forward limited |
| `mne.read_freesurfer_lut` | partial | `AtlasLookup`, `FreeSurferColorTable` | — | differs: hard-coded subset; no LUT file parser |
| `mne.read_surface` | partial | `FreeSurferSurface` | — |  |
| `mne.read_talxfm` | partial | `read_mni_transform()` | — | differs: Talairach xfm limited |
| `mne.read_tri` | partial | `cli:mne_convert_surface`, `cli:mne_flash_bem` | — | differs: read by the tools (tool-private readTriFile); no library reader |
| `mne.sensitivity_map` | partial | `cli:mne_sensitivity_map` | — | differs: only norm/svd modes |
| `mne.surface.complete_surface_info` | partial | `surface_vertex_normals()` | — | differs: vertex normals only |
| `mne.surface.mesh_dist` | partial | `nearest_sources_on_surface()` | — | differs: Dijkstra distances to the nearest source only |
| `mne.surface.read_curvature` | partial | `SourceSpace` | — | differs: read while setting up source spaces; no public reader |
| `mne.transform_surface_to` | partial | `BEMSurfaceSet::transform` | — |  |
| `mne.transforms.apply_trans` | partial | `Transform::apply_trans` | — |  |
| `mne.transforms.combine_transforms` | partial | `Transform::combine` | — |  |
| `mne.transforms.fit_matched_points` | partial | `fitMatchedPoints()` | — | differs: rigid fit; no scaling |
| `mne.transforms.read_ras_mni_t` | partial | `read_mni_transform()` | — |  |
| `mne.vertex_to_mni` | partial | `TransformSet::headToMni` | — | differs: head points only; no vertex/surface-RAS input |
| `mne.write_bem_surfaces` | partial | `BEMSurfaceSet::write` | — |  |
| `mne.write_head_bem` | partial | `mne_analyze:analyze.anatomy.head`; `BEMSurfaceSet::write` | — |  |
| `mne.write_source_spaces` | partial | `SourceSpace::writeToStream` | — | FIFF source-space I/O |
| `mne.write_surface` | partial | `cli:mne_flash_bem`, `cli:mne_setup_forward_model` | `test_mne_flash_bem` | differs: written by the tools (tool-private FreeSurfer writers); FreeSurferSurface has no write |
| `mne.SourceSpaces.export_volume` | missing | — | — | no NIfTI export of source spaces |
| `mne.add_source_space_distances` | missing | — | — | geodesic src distances not ported |
| `mne.bem.distance_to_bem` | missing | — | — | no distance of points to a BEM surface |
| `mne.bem.get_fitting_dig` | missing | — | — | no selection of the digitized points for the sphere fit |
| `mne.coreg.read_mri_cfg` | missing | — | — | the MRI scaling of a template is not ported |
| `mne.create_default_subject` | missing | — | — | the MRI scaling of a template (create_default_subject, scale_mri) is not ported |
| `mne.forward.restrict_forward_to_stc` | missing | — | — | stc restriction not ported |
| `mne.get_montage_volume_labels` | missing | — | — |  |
| `mne.get_volume_labels_from_src` | missing | — | — |  |
| `mne.grade_to_tris` | missing | — | — | the icosahedron triangles are file-private (generateIcoVertices); no API returns them |
| `mne.io.kit.read_mrk` | missing | — | — | KIT marker coil files are not read |
| `mne.morph_source_spaces` | missing | — | — |  |
| `mne.read_lta` | missing | — | — | FreeSurfer LTA transform reader not ported |
| `mne.scale_bem` | missing | — | — | BEM scaling not ported |
| `mne.scale_mri` | missing | — | — | MRI scaling coregistration not ported |
| `mne.scale_source_space` | missing | — | — | source space scaling not ported |
| `mne.source_space.compute_distance_to_sensors` | missing | — | — | src-sensor distance not ported |
| `mne.source_space.get_decimated_surfaces` | missing | — | — | SourceSpace stores use_itris; no helper extracts the decimated surfaces |
| `mne.surface.mesh_edges` | missing | — | — | no public mesh adjacency |
| `mne.transforms.apply_volume_registration` | missing | — | — | no volumetric (affine and SDR) registration |
| `mne.transforms.apply_volume_registration_points` | missing | — | — | no volumetric (affine and SDR) registration |
| `mne.transforms.compute_volume_registration` | missing | — | — | no volumetric (affine and SDR) registration |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.Forward.copy`, `mne.SourceSpaces.copy`
- numpy speed-up of cross products; Eigen's cross product: `mne.surface.fast_cross_3d`
- 4x4 matrix and quaternion helpers of numpy; MNE-CPP uses Eigen's geometry module (AngleAxis, Quaternion, Translation): `mne.transforms.angle_distance_between_rigid`, `mne.transforms.quat_to_rot`, `mne.transforms.rot_to_quat`, `mne.transforms.rotation`, `mne.transforms.rotation3d`, `mne.transforms.rotation3d_align_z_axis`, `mne.transforms.rotation_angles`, `mne.transforms.scaling`, `mne.transforms.translation`

## Source imaging

Minimum norm, beamformers, sparse solvers, source estimates, labels and morphing.

32 at parity, 31 partial, 35 missing, 6 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Label` | parity | `Label` | `test_fs_annotation_labels` | cortical ROI |
| `mne.Label.split` | parity | `LabelUtils` | `test_fs_annotation_labels` |  |
| `mne.MixedSourceEstimate` | parity | `MixedSourceEstimate` | `test_inv_source_estimate_h5_python` |  |
| `mne.SourceEstimate` | parity | `mne_analyze:analyze.results.show_estimate`; `SourceEstimate` | `test_source_estimate_types` |  |
| `mne.SourceEstimate.extract_label_time_course` | parity | `mne_analyze:analyze.labels.time_courses`; `LabelTimeCourse` | `test_inv_sample_results` |  |
| `mne.SourceEstimate.save` | parity | `SourceEstimate::write_hemisphere_pair`, `write_source_estimate_h5()` | `test_inv_source_estimate_h5_python` |  |
| `mne.SourceMorph` | parity | `SourceMorph` | `test_inv_sample_results` |  |
| `mne.SourceMorph.apply` | parity | `mne_analyze:analyze.morph.compute`; `SourceMorph::apply` | `test_inv_sample_results` |  |
| `mne.SourceMorph.save` | parity | `write_source_morph()` | `test_inv_source_morph_io_python` |  |
| `mne.VectorSourceEstimate` | parity | `VectorSourceEstimate` | `test_source_estimate_types` |  |
| `mne.beamformer.Beamformer` | parity | `Beamformer`, `write_beamformer()` | `test_lcmv_python`, `test_inv_beamformer_io_python` |  |
| `mne.beamformer.apply_dics` | parity | `DICS::applyDICS`, `DICS` | `test_lcmv_python` |  |
| `mne.beamformer.apply_dics_csd` | parity | `DICS::applyDICSCsd` | `test_lcmv_python` |  |
| `mne.beamformer.apply_lcmv` | parity | `LCMV` | `test_lcmv_python` |  |
| `mne.beamformer.make_dics` | parity | `DICS` | `test_lcmv_python` |  |
| `mne.beamformer.make_lcmv` | parity | `LCMV` | `test_lcmv_python` |  |
| `mne.beamformer.make_lcmv_resolution_matrix` | parity | `LCMV::makeLCMVResolutionMatrix` | `test_lcmv_python` | builds the LCMV filter from fwd/info/cov itself |
| `mne.beamformer.read_beamformer` | parity | `read_beamformer()` | `test_inv_beamformer_io_python` |  |
| `mne.extract_label_time_course` | parity | `mne_analyze:analyze.labels.time_courses`; `LabelTimeCourse` | `test_inv_sample_results`, `test_analyze_core` |  |
| `mne.label_sign_flip` | parity | `LabelTimeCourse::signFlip` | `test_inv_sample_results` | from the source normals as MNE-Python |
| `mne.minimum_norm.apply_inverse` | parity | `mne_analyze:analyze.results.apply_inverse`, `cli:mne_compute_mne`; `MinimumNorm` | `test_compute_raw_inverse`, `test_inv_eloreta_python`, `test_inv_source_placement`, `test_analyze_core` |  |
| `mne.minimum_norm.apply_inverse_epochs` | parity | `apply_inverse_epochs()`, `InvConvenience` | `test_inv_eloreta_python` |  |
| `mne.minimum_norm.apply_inverse_raw` | parity | `cli:mne_compute_raw_inverse`; `InvConvenience` | `test_inv_eloreta_python`, `test_tool_inverse_estimates` |  |
| `mne.minimum_norm.estimate_snr` | parity | `estimate_snr()`, `SNREstimate` | `test_inv_eloreta_python` |  |
| `mne.minimum_norm.make_inverse_operator` | parity | `mne_analyze:analyze.inverse.make`, `cli:mne_inverse_operator`; `InverseOperator` | `test_inv_eloreta_python`, `test_tool_inverse_operator`, `test_analyze_core` |  |
| `mne.minimum_norm.prepare_inverse_operator` | parity | `InverseOperator::prepare_inverse_operator` | `test_inv_eloreta_python` |  |
| `mne.minimum_norm.read_inverse_operator` | parity | `mne_analyze:analyze.file.open`; `InverseOperator::read` | `test_tool_inverse_operator` |  |
| `mne.minimum_norm.write_inverse_operator` | parity | `cli:mne_inverse_operator`; `InverseOperator::write` | `test_tool_inverse_operator` |  |
| `mne.read_label` | parity | `Label::read`, `Label` | `test_mne_label_python` |  |
| `mne.read_labels_from_annot` | parity | `cli:mne_annot2labels`, `mne_analyze:analyze.labels.list` | `test_fs_annotation_labels` |  |
| `mne.read_source_estimate` | parity | `mne_analyze:analyze.file.open`; `SourceEstimate::read`, `read_w()`, `read_source_estimate_h5()` | `test_inv_source_estimate_h5_python` |  |
| `mne.read_source_morph` | parity | `read_source_morph()` | `test_inv_source_morph_io_python` |  |
| `mne.Label.get_tris` | partial | `Label::selectTris` | — |  |
| `mne.Label.morph` | partial | `cli:mne_morph_labels` | — |  |
| `mne.Label.save` | partial | `cli:mne_annot2labels`, `cli:mne_morph_labels` | — | differs: written by the tools; Label has no write |
| `mne.MixedVectorSourceEstimate` | partial | `MixedSourceEstimate` | `test_inv_source_estimate_h5_python` | differs: a MixedSourceEstimate with three rows per vertex; no magnitude or normal projection |
| `mne.SourceEstimate.estimate_snr` | partial | `SNREstimate` | — |  |
| `mne.SourceEstimate.get_peak` | partial | `mne_analyze:analyze.results.peak` | — | differs: the peak after the stimulus of the estimate shown |
| `mne.SourceEstimate.in_label` | partial | `LabelTimeCourse` | — | differs: label time courses; no restricted estimate |
| `mne.VolSourceEstimate` | partial | `VolSourceEstimate` | `test_source_estimate_types` | differs: no NIfTI export |
| `mne.beamformer.apply_dics_epochs` | partial | `DICS::applyDICSEpochs` | — | epochs DICS |
| `mne.beamformer.apply_lcmv_cov` | partial | `LCMV` | `test_lcmv_python` | differs: covariance source power |
| `mne.beamformer.apply_lcmv_epochs` | partial | `LCMV::applyLCMVEpochs` | — |  |
| `mne.beamformer.apply_lcmv_raw` | partial | `LCMV::applyLCMVRaw` | — |  |
| `mne.compute_source_morph` | partial | `mne_analyze:analyze.morph.compute`; `SourceMorph::computeSurface`, `MorphMap::compute` | `test_inv_sample_results` | differs: surface source spaces (spacing, smooth, morph maps); no volume or xhemi morph |
| `mne.grow_labels` | partial | `LabelUtils::growCircularLabel`, `LabelUtils` | `test_fs_annotation_labels` | differs: one seed set per call; no overlap=False or colors |
| `mne.inverse_sparse.gamma_map` | partial | `GammaMAP` | `test_inv_sparse` | differs: solver only; no evoked/forward/whitening wrapper |
| `mne.inverse_sparse.mixed_norm` | partial | `MxNE` | `test_inv_sparse` | differs: IRLS solver only; no whitening/depth/debias |
| `mne.inverse_sparse.tf_mixed_norm` | partial | `TFMxNE::compute`, `TFMxNE` | — | differs: dictionary of 2*nFreqs atoms at one time point, not mne's STFT Gabor frame; no whitening/depth/loose |
| `mne.labels_to_stc` | partial | `LabelUtils::labelsToStc` | — | differs: binary mask only; no per-label values |
| `mne.minimum_norm.InverseOperator` | partial | `InverseOperator` | — |  |
| `mne.minimum_norm.apply_inverse_cov` | partial | `InvConvenience` | — | covariance source power convenience |
| `mne.minimum_norm.compute_rank_inverse` | partial | `InverseOperator` | — |  |
| `mne.minimum_norm.compute_source_psd` | partial | `compute_source_psd()` | — | differs: takes an STC; no raw→inverse→PSD pipeline |
| `mne.minimum_norm.get_cross_talk` | partial | `ResolutionMatrix::getCtf` | — | differs: raw rows only; no mode/n_comp/norm summaries or STC output |
| `mne.minimum_norm.get_point_spread` | partial | `ResolutionMatrix::getPsf` | — | differs: raw columns only; no mode/n_comp/norm summaries or STC output |
| `mne.minimum_norm.make_inverse_resolution_matrix` | partial | `ResolutionMatrix` | — |  |
| `mne.minimum_norm.resolution_metrics` | partial | `ResolutionMatrix::peakLocalisationError` | `test_resolution_matrix` | differs: peak_err and PSF spread only; no cog_err, maxrad_ext, sum_amp, peak_amp or CTF mode |
| `mne.morph_labels` | partial | `cli:mne_morph_labels` | — |  |
| `mne.split_label` | partial | `LabelUtils` | — | differs: split limited |
| `mne.stc_near_sensors` | partial | `IEEGSurfaceMap::weights`, `IEEGSurfaceMap` | — | differs: surface weights only; the caller multiplies them with the contact data |
| `mne.stc_to_label` | partial | `LabelUtils::stcToLabel`, `LabelUtils` | — | differs: stc->label limited |
| `mne.write_label` | partial | `cli:mne_annot2labels`, `cli:mne_morph_labels` | — | differs: the tools write .label files (tool-private writer); Label has no write; labels are written by tools (tool-private writeLabel); Label has no write |
| `mne.BiHemiLabel` | missing | — | — | Label is deliberately single-hemisphere (src/libs/mne/fs/label.h:170) |
| `mne.Label.center_of_mass` | missing | — | — | no centre of mass of a label |
| `mne.Label.compute_area` | missing | — | — | no label area |
| `mne.Label.distances_to_outside` | missing | — | — | no distances to the label border |
| `mne.Label.fill` | missing | — | — | no label filling |
| `mne.Label.get_vertices_used` | missing | — | — | no vertices-in-use helper |
| `mne.Label.restrict` | missing | — | — | no restriction to a source space on the label |
| `mne.Label.smooth` | missing | — | — | no label smoothing |
| `mne.SourceEstimate.apply_baseline` | missing | — | — | no baseline of source estimates |
| `mne.SourceEstimate.apply_hilbert` | missing | — | — | no Hilbert transform of estimates |
| `mne.SourceEstimate.bin` | missing | — | — | no time binning |
| `mne.SourceEstimate.center_of_mass` | missing | — | — | no centre of mass |
| `mne.SourceEstimate.crop` | missing | — | — | no cropping of estimates |
| `mne.SourceEstimate.expand` | missing | — | — | no expansion to more vertices |
| `mne.SourceEstimate.filter` | missing | — | — | no filtering of estimates |
| `mne.SourceEstimate.mean` | missing | — | — | no time average of estimates |
| `mne.SourceEstimate.resample` | missing | — | — | no resampling of estimates |
| `mne.SourceEstimate.save_as_surface` | missing | — | — | no GIfTI export |
| `mne.SourceEstimate.savgol_filter` | missing | — | — | no Savitzky-Golay filter |
| `mne.SourceEstimate.sqrt` | missing | — | — | no element-wise square root |
| `mne.SourceEstimate.sum` | missing | — | — | no time sum |
| `mne.SourceEstimate.to_original_src` | missing | — | — | no mapping back from a morphed source space |
| `mne.SourceEstimate.transform_data` | missing | — | — | no transformation by a kernel |
| `mne.SourceMorph.compute_vol_morph_mat` | missing | — | — | no volume morphs |
| `mne.VolVectorSourceEstimate` | missing | — | — | volume vector STC not ported |
| `mne.beamformer.apply_dics_tfr_epochs` | missing | — | — | TFR-epochs DICS not ported |
| `mne.inverse_sparse.make_stc_from_dipoles` | missing | — | — | no dipole-list→STC conversion |
| `mne.label.select_sources` | missing | — | — | no random source selection in a label |
| `mne.minimum_norm.apply_inverse_tfr_epochs` | missing | — | — | TFR-epochs inverse convenience not ported |
| `mne.minimum_norm.compute_source_psd_epochs` | missing | — | — | epochs source PSD convenience |
| `mne.minimum_norm.source_band_induced_power` | missing | — | — | banded source power convenience |
| `mne.minimum_norm.source_induced_power` | missing | — | — | source induced power convenience |
| `mne.random_parcellation` | missing | — | — | random parcellation not ported |
| `mne.scale_labels` | missing | — | — | label scaling not ported |
| `mne.write_labels_to_annot` | missing | — | — | no .annot writer |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.Label.copy`, `mne.SourceEstimate.apply_function`, `mne.SourceEstimate.copy`, `mne.SourceEstimate.time_as_index`, `mne.SourceEstimate.transform`
- pandas export; MNE-CPP exports matrices (MatrixIo, MatFile) and FIFF: `mne.SourceEstimate.to_data_frame`

## Dipoles

Equivalent current dipoles, RAP-MUSIC and TRAP-MUSIC.

6 at parity, 2 partial, 4 missing, 2 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Dipole` | parity | `mne_analyze:analyze.dipoles.list`; `ECD`, `Dipole` | `test_dipole_fit_python` |  |
| `mne.Dipole.save` | parity | `mne_analyze:analyze.dipoles.save`; `Dipole::save_dipoles_dip`, `Dipole::save_dipoles_bdip` | `test_analyze_core` |  |
| `mne.Dipole.to_volume_labels` | parity | `mne_analyze:analyze.dipoles.inspect` | `test_analyze_core` |  |
| `mne.beamformer.rap_music` | parity | `mne_analyze:analyze.dipoles.music`; `fit_music_dipoles()`, `NoiseWhitener`, `MusicDipole`, `MusicDipoles` | `test_inv_music_dipoles`, `test_analyze_dipoles` |  |
| `mne.beamformer.trap_music` | parity | `mne_analyze:analyze.dipoles.music`; `fit_music_dipoles()`, `MusicDipole`, `MusicDipoles` | `test_inv_music_dipoles` |  |
| `mne.fit_dipole` | parity | `cli:mne_dipole_fit`, `mne_analyze:analyze.dipoles.fit`; `DipoleFit` | `test_dipole_fit_python`, `test_analyze_dipoles` |  |
| `mne.Dipole.to_mri` | partial | `mne_analyze:analyze.dipoles.list` | — | differs: MRI surface RAS through the session's transform |
| `mne.read_dipole` | partial | `mne_analyze:analyze.dipoles.load`; `Dipole::read_dipoles_dip` | — | differs: .dip only; .bdip is write-only |
| `mne.Dipole.crop` | missing | — | — | no cropping of dipoles |
| `mne.Dipole.to_mni` | missing | — | — | no MNI coordinates of dipoles |
| `mne.DipoleFixed` | missing | — | — |  |
| `mne.dipole.get_phantom_dipoles` | missing | — | — | the dipoles of the phantoms are not tabulated |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.Dipole.copy`, `mne.Dipole.time_as_index`

## Decoding

Spatial filters, estimators and encoding models.

4 at parity, 8 partial, 14 missing, 2 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.decoding.read_csp` | parity | `read_csp()`, `write_csp()` | `test_dsp_decoder_io_python` |  |
| `mne.decoding.read_spoc` | parity | `read_spoc()`, `write_spoc()` | `test_dsp_decoder_io_python` |  |
| `mne.decoding.read_ssd` | parity | `read_ssd()`, `write_ssd()` | `test_dsp_decoder_io_python` |  |
| `mne.decoding.read_xdawn_transformer` | parity | `read_xdawn_transformer()`, `write_xdawn_transformer()` | `test_dsp_decoder_io_python` |  |
| `mne.decoding.CSP` | partial | `CSP` | — |  |
| `mne.decoding.FilterEstimator` | partial | `FIRFilter::filterData` | — | differs: filters exist; no transformer wrapper |
| `mne.decoding.SPoC` | partial | `SPoC` | — |  |
| `mne.decoding.SSD` | partial | `SSD` | — |  |
| `mne.decoding.SpatialFilter` | partial | `CSP` | — | differs: no shared base class; each decoder has its own filters and patterns |
| `mne.decoding.TemporalFilter` | partial | `FIRFilter::filterData` | — | differs: no transformer wrapper |
| `mne.decoding.TimeFrequency` | partial | `AverageTFR::morlet` | — | differs: no transformer; power only |
| `mne.decoding.XdawnTransformer` | partial | `Xdawn`, `XdawnTransformer` | — |  |
| `mne.decoding.EMS` | missing | — | — | eigenvector method |
| `mne.decoding.GeneralizingEstimator` | missing | — | — | temporal generalization wrapper |
| `mne.decoding.LinearModel` | missing | — | — | no coef→patterns (Haufe) wrapper |
| `mne.decoding.PSDEstimator` | missing | — | — | no transformer wrapper |
| `mne.decoding.ReceptiveField` | missing | — | — | encoding/decoding TRF |
| `mne.decoding.Scaler` | missing | — | — | no scaler of MEG/EEG channels; RobustScaler (mne_ml) scales features of the foundation models |
| `mne.decoding.SlidingEstimator` | missing | — | — | time-resolved decoding wrapper |
| `mne.decoding.TimeDelayingRidge` | missing | — | — | time-delaying ridge (TRF) not ported |
| `mne.decoding.UnsupervisedSpatialFilter` | missing | — | — | sklearn PCA/ICA wrapper |
| `mne.decoding.Vectorizer` | missing | — | — | flatten wrapper not ported |
| `mne.decoding.compute_ems` | missing | — | — | EMS not ported |
| `mne.decoding.cross_val_multiscore` | missing | — | — | cross-validation helper |
| `mne.decoding.get_coef` | missing | — | — | coefficient extraction helper |
| `mne.decoding.get_spatial_filter_from_estimator` | missing | — | — | sklearn helper not ported |

Out of scope:

- sklearn base class; Python framework: `mne.decoding.BaseEstimator`
- sklearn mixin; Python framework: `mne.decoding.TransformerMixin`

## Simulation

Simulated source estimates, evoked and raw data.

0 at parity, 3 partial, 16 missing, 0 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.simulation.simulate_evoked` | partial | `simulate_evoked()`, `Simulate` | `test_dsp_simulate` | differs: no iir_filter; STC rows must equal forward columns |
| `mne.simulation.simulate_sparse_stc` | partial | `simulate_stc()` | — | differs: caller picks vertices; fixed Gaussian envelopes |
| `mne.simulation.simulate_stc` | partial | `simulate_stc_from_waveforms()`, `Simulate` | `test_dsp_simulate` | differs: vertex list + waveforms; no labels/src/value_fun |
| `mne.simulation.SourceSimulator` | missing | — | — | source simulator not ported |
| `mne.simulation.add_chpi` | missing | — | — | cHPI injection not ported |
| `mne.simulation.add_ecg` | missing | — | — | ECG injection not ported |
| `mne.simulation.add_eog` | missing | — | — | EOG injection not ported |
| `mne.simulation.add_noise` | missing | — | — | noise injection not ported |
| `mne.simulation.metrics.cosine_score` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.f1_score` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.peak_position_error` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.precision_score` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.recall_score` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.region_localization_error` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.roc_auc_score` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.source_estimate_quantification` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.metrics.spatial_deviation_error` | missing | — | — | the source estimate quality metrics are not ported (ResolutionMatrix has peak localisation error and spatial spread of resolution matrices) |
| `mne.simulation.select_source_in_label` | missing | — | — | source selection in label not ported |
| `mne.simulation.simulate_raw` | missing | — | — | raw simulation not ported |

## Visualisation

Figures of MNE-Python and the MNE-CPP view that shows the same.

5 at parity, 35 partial, 69 missing, 36 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Evoked.plot` | parity | `mne_browse:browse.average.show`, `mne_analyze:analyze.view.condition`; `ButterflyFigure`; view: MNE Browse: butterfly plot; MNE Analyze: the evoked tile | `test_analyze_core` |  |
| `mne.Evoked.plot_field` | parity | `mne_analyze:analyze.view.field`; `SensorFieldMapper`, `FieldMap`; view: MNE Analyze: the field layer on the helmet and the head | `test_field_map` |  |
| `mne.SourceEstimate.plot` | parity | `mne_analyze:analyze.results.show_estimate`, `mne_analyze:analyze.view.thresholds`; `BrainSceneView`; view: MNE Analyze: the brain tile (cortex, estimate, layers) | `test_analyze_core` |  |
| `mne.viz.mne_analyze_colormap` | parity | `mne_analyze:analyze.view.colormap`; `colormap_stops()` | `test_viz_colormap_python` |  |
| `mne.viz.plot_topomap` | parity | `TopoMapFigure`, `TopoInterpolator`, `TopoInterpolatorOptions` | `test_viz_topomap_python` |  |
| `mne.Dipole.plot_locations` | partial | `mne_analyze:analyze.dipoles.select`, `mne_analyze:analyze.view.layer`; view: MNE Analyze: dipoles in the brain tile and the MRI | — |  |
| `mne.Epochs.plot_sensors` | partial | `mne_analyze:analyze.view.sensors`; view: MNE Analyze: sensors in 3-D | — |  |
| `mne.Evoked.animate_topomap` | partial | `mne_analyze:analyze.view.playback`; view: MNE Analyze: playback of the field layer | — | differs: plays the field on the helmet over time; no 2-D topomap animation |
| `mne.Evoked.plot_sensors` | partial | `mne_analyze:analyze.view.sensors`; view: MNE Analyze: sensors in 3-D | — |  |
| `mne.Evoked.plot_topo` | partial | `mne_browse:browse.average.show`; `AverageLayoutFigure`; view: MNE Browse: the topographic layout of the averages | — |  |
| `mne.Evoked.plot_topomap` | partial | `TopoMapFigure` | — | differs: no view command shows topomaps of evoked data |
| `mne.Info.plot_sensors` | partial | `mne_analyze:analyze.view.sensors`; view: MNE Analyze: sensors in 3-D | — |  |
| `mne.SourceSpaces.plot` | partial | `mne_analyze:analyze.view.layer`; view: MNE Analyze: the source space layer | — |  |
| `mne.io.Raw.plot` | partial | `mne_browse:browse.open`, `mne_browse:browse.view`; `RawStreamBrowser`; view: MNE Browse: the traces | — |  |
| `mne.io.Raw.plot_psd` | partial | `SpectrumFigure` | — | differs: no view command for a recording; deprecated in MNE-Python |
| `mne.io.Raw.plot_sensors` | partial | `mne_analyze:analyze.view.sensors`; view: MNE Analyze: sensors in 3-D | — |  |
| `mne.time_frequency.Spectrum.plot` | partial | `SpectrumFigure` | — | differs: no view command for a recording |
| `mne.viz.Brain` | partial | `mne_analyze:analyze.view.surface`, `mne_analyze:analyze.view.preset`, `mne_analyze:analyze.view.time`; `BrainSceneView`; view: MNE Analyze: the brain tile (cortex, estimate, layers) | — | differs: own renderer (Qt RHI, SDL) |
| `mne.viz.EvokedField` | partial | `mne_analyze:analyze.view.field`; `SensorFieldMapper`; view: MNE Analyze: the field layer on the helmet and the head | — |  |
| `mne.viz.compare_fiff` | partial | `cli:mne_compare_fif_files` | — | differs: text comparison of two FIFF files; no PDF or HTML |
| `mne.viz.link_brains` | partial | `mne_analyze:analyze.view.views`; view: MNE Analyze: several views of one scene | — | differs: the views of one tile share time and estimate; separate brains are not linked |
| `mne.viz.plot_alignment` | partial | `mne_analyze:analyze.view.layer`, `mne_analyze:analyze.view.digitizer`, `mne_analyze:analyze.view.sensors`; `BrainSceneView`; view: MNE Analyze: the Alignment step (head, helmet, sensors, digitized points, source space) | — |  |
| `mne.viz.plot_bem` | partial | `mne_analyze:analyze.view.bem_layer`, `mne_analyze:analyze.view.crosshair`; view: MNE Analyze: BEM layers in the brain tile and on the MRI slices | — | differs: 3-D and slice views, no contour plot |
| `mne.viz.plot_compare_evokeds` | partial | `mne_browse:browse.average.show`; `AverageLayoutFigure`; view: MNE Browse: every condition in the topographic layout | — | differs: no GFP comparison figure with confidence bands |
| `mne.viz.plot_dipole_locations` | partial | `mne_analyze:analyze.dipoles.select`, `mne_analyze:analyze.view.layer`; view: MNE Analyze: dipoles in the brain tile and the MRI | — |  |
| `mne.viz.plot_evoked` | partial | `mne_browse:browse.average.show`; `ButterflyFigure`; view: MNE Browse: butterfly plot of a condition with its global field power | — |  |
| `mne.viz.plot_evoked_field` | partial | `mne_analyze:analyze.view.field`; `SensorFieldMapper`; view: MNE Analyze: the field layer on the helmet and the head | — |  |
| `mne.viz.plot_evoked_topo` | partial | `mne_browse:browse.average.show`; `AverageLayoutFigure`; view: MNE Browse: the topographic layout of the averages | — |  |
| `mne.viz.plot_evoked_topomap` | partial | `TopoMapFigure` | — | differs: topographic maps are drawn by TopoMapFigure; no view command shows them for evoked data |
| `mne.viz.plot_filter` | partial | `mne_browse:browse.filter.response`; `FilterResponsePlot`, `FilterResponseFigure`; view: MNE Browse: the filter design | — | differs: the gain at the band edges, the kernel length and delay; no impulse response plot |
| `mne.viz.plot_layout` | partial | `SensorLayoutFigure` | — | differs: no view command |
| `mne.viz.plot_montage` | partial | `mne_digitize:digitize.montage`, `mne_digitize:digitize.view`; view: MNE Digitize: the montage on the head | — |  |
| `mne.viz.plot_raw` | partial | `mne_browse:browse.open`, `mne_browse:browse.view`, `mne_browse:browse.scroll`; `RawStreamBrowser`; view: MNE Browse: the traces | — |  |
| `mne.viz.plot_raw_psd` | partial | `SpectrumFigure` | — | differs: the spectrum figure of MNE Scan; no view command for a recording; deprecated in MNE-Python |
| `mne.viz.plot_sensors` | partial | `mne_analyze:analyze.view.sensors`; `SensorLayoutFigure`; view: MNE Analyze: sensors in 3-D; SensorLayoutFigure in 2-D | — |  |
| `mne.viz.plot_source_estimates` | partial | `mne_analyze:analyze.results.show_estimate`, `mne_analyze:analyze.view.time`, `mne_analyze:analyze.view.thresholds`; `BrainSceneView`, `SourceColorLimits`; view: MNE Analyze: the brain tile (cortex, estimate, layers) | — |  |
| `mne.viz.plot_vector_source_estimates` | partial | `mne_analyze:analyze.results.show_estimate`; view: MNE Analyze: the brain tile (cortex, estimate, layers) | — | differs: the amplitude of vector estimates; no arrows |
| `mne.viz.plot_volume_source_estimates` | partial | `mne_analyze:analyze.view.crosshair`; view: MNE Analyze: the MRI viewer | — | differs: the MRI slices; no volume estimate overlay |
| `mne.viz.set_3d_view` | partial | `mne_analyze:analyze.view.preset`, `mne_analyze:analyze.view.viewport`; view: MNE Analyze: view directions | — |  |
| `mne_connectivity.viz.plot_sensors_connectivity` | partial | `mne_analyze:analyze.view.network`; `ConnectivityNetwork`; view: MNE Analyze: the connectivity network | — | differs: network of labels; no sensor network |
| `mne.Covariance.plot` | missing | — | — | no covariance image (browse.covariance.info lists the noise levels) |
| `mne.Covariance.plot_topomap` | missing | — | — | no covariance topomaps |
| `mne.Dipole.plot_amplitudes` | missing | — | — | no amplitude plot (analyze.dipoles.list lists them) |
| `mne.Epochs.plot` | missing | — | — | no epoch browser |
| `mne.Epochs.plot_drop_log` | missing | — | — | no drop-log figure |
| `mne.Epochs.plot_image` | missing | — | — | no epochs image |
| `mne.Epochs.plot_projs_topomap` | missing | — | — | no projector topomaps |
| `mne.Epochs.plot_psd` | missing | — | — | no epochs spectrum figure |
| `mne.Epochs.plot_psd_topo` | missing | — | — | no spectrum topography; deprecated in MNE-Python |
| `mne.Epochs.plot_psd_topomap` | missing | — | — | no spectrum topomaps; deprecated in MNE-Python |
| `mne.Epochs.plot_topo_image` | missing | — | — | no epochs image topography |
| `mne.Evoked.plot_image` | missing | — | — | no evoked image |
| `mne.Evoked.plot_joint` | missing | — | — | no joint plot |
| `mne.Evoked.plot_projs_topomap` | missing | — | — | no projector topomaps |
| `mne.Evoked.plot_psd` | missing | — | — | no spectrum figure |
| `mne.Evoked.plot_psd_topo` | missing | — | — | no spectrum topography; deprecated in MNE-Python |
| `mne.Evoked.plot_psd_topomap` | missing | — | — | no spectrum topomaps; deprecated in MNE-Python |
| `mne.Evoked.plot_white` | missing | — | — | no whitened evoked figure |
| `mne.io.Raw.plot_projs_topomap` | missing | — | — | no projector topomaps |
| `mne.io.Raw.plot_psd_topo` | missing | — | — | no spectrum topography; deprecated in MNE-Python |
| `mne.io.Raw.plot_psd_topomap` | missing | — | — | no spectrum topomaps; deprecated in MNE-Python |
| `mne.preprocessing.ICA.plot_components` | missing | — | — | no ICA figures |
| `mne.preprocessing.ICA.plot_overlay` | missing | — | — | no ICA figures |
| `mne.preprocessing.ICA.plot_properties` | missing | — | — | no ICA figures |
| `mne.preprocessing.ICA.plot_scores` | missing | — | — | no ICA figures |
| `mne.preprocessing.ICA.plot_sources` | missing | — | — | no ICA figures |
| `mne.time_frequency.AverageTFR.plot` | missing | — | — | the TFR result is a matrix without baseline, cropping, decimation or figures |
| `mne.time_frequency.AverageTFR.plot_joint` | missing | — | — | the TFR result is a matrix without baseline, cropping, decimation or figures |
| `mne.time_frequency.AverageTFR.plot_topo` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.AverageTFR.plot_topomap` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.plot_topo` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.time_frequency.Spectrum.plot_topomap` | missing | — | — | the spectrum and TFR results are matrices without Info, channel operations, I/O or topographic figures |
| `mne.viz.eyetracking.plot_gaze` | missing | — | — | eye-tracking processing is not ported |
| `mne.viz.plot_arrowmap` | missing | — | — | no arrow map of planar gradients |
| `mne.viz.plot_brain_colorbar` | missing | — | — | no stand-alone colour bar |
| `mne.viz.plot_bridged_electrodes` | missing | — | — | no figure of bridged electrodes |
| `mne.viz.plot_ch_adjacency` | missing | — | — | no figure of channel adjacency |
| `mne.viz.plot_channel_labels_circle` | missing | — | — | no circle of channel labels |
| `mne.viz.plot_chpi_snr` | missing | — | — | no cHPI SNR figure |
| `mne.viz.plot_cov` | missing | — | — | no covariance image (browse.covariance.info lists the noise levels) |
| `mne.viz.plot_csd` | missing | — | — | no CSD figure |
| `mne.viz.plot_dipole_amplitudes` | missing | — | — | no amplitude plot (analyze.dipoles.list lists them) |
| `mne.viz.plot_drop_log` | missing | — | — | no drop-log figure (browse.average.list lists the dropped epochs with their reasons) |
| `mne.viz.plot_epochs` | missing | — | — | no epoch browser |
| `mne.viz.plot_epochs_image` | missing | — | — | no epochs image |
| `mne.viz.plot_epochs_psd` | missing | — | — | no epochs spectrum figure; deprecated in MNE-Python |
| `mne.viz.plot_epochs_psd_topomap` | missing | — | — | no spectrum topomaps; deprecated in MNE-Python |
| `mne.viz.plot_events` | missing | — | — | no events figure (the traces show events) |
| `mne.viz.plot_evoked_image` | missing | — | — | no evoked image |
| `mne.viz.plot_evoked_joint` | missing | — | — | no joint plot |
| `mne.viz.plot_evoked_white` | missing | — | — | no whitened evoked figure |
| `mne.viz.plot_head_positions` | missing | — | — | no head position figure |
| `mne.viz.plot_ica_components` | missing | — | — | no ICA figures |
| `mne.viz.plot_ica_overlay` | missing | — | — | no ICA figures |
| `mne.viz.plot_ica_properties` | missing | — | — | no ICA figures |
| `mne.viz.plot_ica_scores` | missing | — | — | no ICA figures |
| `mne.viz.plot_ica_sources` | missing | — | — | no ICA figures |
| `mne.viz.plot_ideal_filter` | missing | — | — | no ideal filter figure |
| `mne.viz.plot_projs_joint` | missing | — | — | no projector figures |
| `mne.viz.plot_projs_topomap` | missing | — | — | no projector topomaps (browse.proj.list lists them) |
| `mne.viz.plot_raw_psd_topo` | missing | — | — | no spectrum topography; deprecated in MNE-Python |
| `mne.viz.plot_regression_weights` | missing | — | — | no regression weights figure |
| `mne.viz.plot_snr_estimate` | missing | — | — | no SNR figure |
| `mne.viz.plot_source_spectrogram` | missing | — | — | no source spectrogram |
| `mne.viz.plot_sparse_source_estimates` | missing | — | — | no sparse estimate figure |
| `mne.viz.plot_tfr_topomap` | missing | — | — | no TFR topomap |
| `mne.viz.plot_topo_image_epochs` | missing | — | — | no epochs image topography |
| `mne.viz.snapshot_brain_montage` | missing | — | — | no 2-D snapshot of electrode positions |
| `mne_connectivity.viz.plot_connectivity_circle` | missing | — | — | no circular connectivity figure |

Out of scope:

- matplotlib layout helper of the Python figures, not an analysis: `mne.viz.ClickableImage`, `mne.viz.add_background_image`, `mne.viz.adjust_axes`, `mne.viz.centers_to_edges`, `mne.viz.circular_layout`, `mne.viz.concatenate_images`, `mne.viz.iter_topography`
- selects or drives the matplotlib, PyVista or Qt backend of the Python figures; MNE-CPP's views have their own Qt and SDL backends: `mne.viz.Figure3D`, `mne.viz.clear_3d_figure`, `mne.viz.close_3d_figure`, `mne.viz.close_all_3d_figures`, `mne.viz.create_3d_figure`, `mne.viz.get_3d_backend`, `mne.viz.get_brain_class`, `mne.viz.get_browser_backend`, `mne.viz.set_3d_backend`, `mne.viz.set_3d_options`, `mne.viz.set_browser_backend`, `mne.viz.use_3d_backend`, `mne.viz.use_browser_backend`
- the PyVista mesh of the Python Brain for streaming; MNE-CPP's brain views (BrainSceneView) stream source estimates with their own renderer: `mne.viz.LayeredMesh`
- title of a PyVista figure: `mne.viz.set_3d_title`
- event bus that links matplotlib and PyVista figures; MNE-CPP's views share state through the session and its commands: `mne.viz.ui_events.ChannelsSelect`, `mne.viz.ui_events.ColormapRange`, `mne.viz.ui_events.Contours`, `mne.viz.ui_events.FigureClosing`, `mne.viz.ui_events.PlaybackSpeed`, `mne.viz.ui_events.TimeChange`, `mne.viz.ui_events.UIEvent`, `mne.viz.ui_events.VertexSelect`, `mne.viz.ui_events.disable_ui_events`, `mne.viz.ui_events.link`, `mne.viz.ui_events.publish`, `mne.viz.ui_events.subscribe`, `mne.viz.ui_events.unlink`, `mne.viz.ui_events.unsubscribe`

## Reports

HTML reports.

0 at parity, 6 partial, 19 missing, 1 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.Report` | partial | `Report` | — | differs: HTML sections of text, tables, code and images; no sections made from MNE objects (raw, evoked, BEM, ...), no HDF5 |
| `mne.Report.add_code` | partial | `Report::add_code` | — |  |
| `mne.Report.add_figure` | partial | `Report::add_image` | — | differs: figures are added as rendered images |
| `mne.Report.add_html` | partial | `Report::add_section` | — |  |
| `mne.Report.add_image` | partial | `Report::add_image`, `Report::add_image_file` | — |  |
| `mne.Report.save` | partial | `Report::save` | — |  |
| `mne.Report.add_bem` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_covariance` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_custom_css` | missing | — | — | no custom CSS |
| `mne.Report.add_custom_js` | missing | — | — | no custom JavaScript |
| `mne.Report.add_epochs` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_events` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_evokeds` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_forward` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_ica` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_inverse_operator` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_projs` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_raw` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_stc` | missing | — | — | no report section made from an MNE object |
| `mne.Report.add_sys_info` | missing | — | — | no system information section |
| `mne.Report.add_trans` | missing | — | — | no report section made from an MNE object |
| `mne.Report.get_contents` | missing | — | — | no access to sections |
| `mne.Report.parse_folder` | missing | — | — | no report from a folder |
| `mne.Report.remove` | missing | — | — | no removal of sections |
| `mne.Report.reorder` | missing | — | — | no reordering of sections |

Out of scope:

- Python object protocol (copy, iteration, lazy loading, dict and JSON access, callbacks, index arithmetic); MNE-CPP has value types, explicit reads and Eigen matrices: `mne.Report.copy`

## BIDS

mne-bids: BIDS paths, reading, writing and inspecting BIDS datasets.

6 at parity, 6 partial, 26 missing, 1 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne_bids.BIDSPath` | parity | `mne_digitize:digitize.save_bids`; `BIDSPath` | `test_bids` |  |
| `mne_bids.copyfiles.copyfile_mef` | parity | `copyfile_mef()` | `test_io_bids_copyfile_mef` | a MEF3 session is a directory that is copied as it is (no internal links to rename); MNE-CPP does not read MEF3 |
| `mne_bids.deface_mri` | parity | `deface_mri()` | `test_mri_deface` | returns the defaced voxels of an MRIVolume (MNE-BIDS returns a nibabel image) |
| `mne_bids.read_epochs_bids` | parity | `read_epochs_bids()`, `EpochsFile` | `test_io_epochs_python` | FIFF and EEGLAB epochs and continuous EDF, BDF and BrainVision cut at the onsets of events.tsv, with channels.tsv, the sidecar and scans.tsv applied |
| `mne_bids.read_participants` | parity | `read_participants()`, `BIDSDataset::participants` | `test_io_bids_participants` |  |
| `mne_bids.read_raw_bids` | parity | `BIDSRawData`, `BIDSRecording` | `test_bids` |  |
| `mne_bids.events_file_to_annotation_kwargs` | partial | `BIDSEvent::read_tsv` | — | differs: reads events.tsv into events, not annotation arguments |
| `mne_bids.find_matching_paths` | partial | `BIDSPath::match` | — | differs: matches the entities of one BIDSPath; no lists of entity values |
| `mne_bids.get_entity_vals` | partial | `BIDSDataset` | — | no listing of the entity values of a dataset |
| `mne_bids.make_dataset_description` | partial | `BIDSDatasetDescription::write` | — |  |
| `mne_bids.mark_channels` | partial | `BIDSChannel::write_tsv` | — | differs: channels.tsv is written with the status of the channels; no update of an existing file |
| `mne_bids.write_raw_bids` | partial | `mne_digitize:digitize.save_bids`, `cli:mne_mna_bids_converter`; `BIDSRawData::write` | `test_acq_fiff_head_digitization` | differs: writes the raw data with channels, electrodes, events and coordinate system sidecars; the oracle compares the digitization sidecars |
| `mne_bids.anonymize_dataset` | missing | — | — | no anonymization of a BIDS dataset |
| `mne_bids.convert_montage_to_mri` | missing | — | — | no montage conversion to MRI coordinates |
| `mne_bids.convert_montage_to_ras` | missing | — | — | no montage conversion to scanner RAS |
| `mne_bids.copyfiles.copyfile_brainvision` | missing | — | — | copying vendor files into BIDS with their internal links renamed is not ported; MNE-CPP writes BIDS from FIFF |
| `mne_bids.copyfiles.copyfile_bti` | missing | — | — | copying vendor files into BIDS with their internal links renamed is not ported; MNE-CPP writes BIDS from FIFF |
| `mne_bids.copyfiles.copyfile_ctf` | missing | — | — | copying vendor files into BIDS with their internal links renamed is not ported; MNE-CPP writes BIDS from FIFF |
| `mne_bids.copyfiles.copyfile_edf` | missing | — | — | copying vendor files into BIDS with their internal links renamed is not ported; MNE-CPP writes BIDS from FIFF |
| `mne_bids.copyfiles.copyfile_eeglab` | missing | — | — | copying vendor files into BIDS with their internal links renamed is not ported; MNE-CPP writes BIDS from FIFF |
| `mne_bids.copyfiles.copyfile_kit` | missing | — | — | copying vendor files into BIDS with their internal links renamed is not ported; MNE-CPP writes BIDS from FIFF |
| `mne_bids.get_anat_landmarks` | missing | — | — | no anatomical landmarks of a T1 in BIDS |
| `mne_bids.get_anonymization_daysback` | missing | — | — | no BIDS anonymization |
| `mne_bids.get_bids_path_from_fname` | missing | — | — | no BIDSPath from a file name |
| `mne_bids.get_datatypes` | missing | — | — | no listing of the datatypes of a dataset |
| `mne_bids.get_entities_from_fname` | missing | — | — | no parser of BIDS file names |
| `mne_bids.get_head_mri_trans` | missing | — | — | no head to MRI transform from BIDS landmarks |
| `mne_bids.inspect_dataset` | missing | — | — | no interactive inspection of a BIDS dataset |
| `mne_bids.make_report` | missing | — | — | no BIDS dataset report |
| `mne_bids.print_dir_tree` | missing | — | — | no directory tree printing |
| `mne_bids.search_folder_for_text` | missing | — | — | no text search in a dataset |
| `mne_bids.stats.count_events` | missing | — | — | no event counts over a dataset |
| `mne_bids.template_to_head` | missing | — | — | no template montage to head conversion |
| `mne_bids.update_anat_landmarks` | missing | — | — | no update of anatomical landmarks |
| `mne_bids.update_sidecar_json` | missing | — | — | no update of sidecar JSON files |
| `mne_bids.write_anat` | missing | — | — | no writer of anatomical images into BIDS |
| `mne_bids.write_meg_calibration` | missing | — | — | no writer of the MEG fine calibration into BIDS |
| `mne_bids.write_meg_crosstalk` | missing | — | — | no writer of the MEG cross-talk into BIDS |

Out of scope:

- file lock helper of the Python package for parallel writes: `mne_bids.open_lock`

## Datasets

Fetchers of the example datasets of the Python tutorials.

0 at parity, 1 partial, 0 missing, 77 out of scope.

| MNE-Python | Status | MNE-CPP | Oracle | Remarks |
|---|---|---|---|---|
| `mne.datasets.sample.data_path` | partial | `mne_analyze:analyze.sample.open`, `mne_browse:browse.sample.open` | — | differs: finds the sample data where MNE-Python keeps it (MNE_DATASETS_SAMPLE_PATH, ~/mne_data, resources/data); does not download |

Out of scope:

- downloads and caches the example data of the Python tutorials; MNE-CPP reads local data (scripts/data, resources/data): `mne.datasets.brainstorm.bst_auditory.data_path`, `mne.datasets.brainstorm.bst_auditory.description`, `mne.datasets.brainstorm.bst_auditory.get_version`, `mne.datasets.brainstorm.bst_phantom_ctf.data_path`, `mne.datasets.brainstorm.bst_phantom_ctf.description`, `mne.datasets.brainstorm.bst_phantom_ctf.get_version`, `mne.datasets.brainstorm.bst_phantom_elekta.data_path`, `mne.datasets.brainstorm.bst_phantom_elekta.description`, `mne.datasets.brainstorm.bst_phantom_elekta.get_version`, `mne.datasets.brainstorm.bst_raw.data_path`, `mne.datasets.brainstorm.bst_raw.description`, `mne.datasets.brainstorm.bst_raw.get_version`, `mne.datasets.brainstorm.bst_raw.requires_bstraw_data`, `mne.datasets.brainstorm.bst_resting.data_path`, `mne.datasets.brainstorm.bst_resting.description`, `mne.datasets.brainstorm.bst_resting.get_version`, `mne.datasets.default_path`, `mne.datasets.eegbci.data_path`, `mne.datasets.eegbci.load_data`, `mne.datasets.eegbci.standardize`, `mne.datasets.epilepsy_ecog.data_path`, `mne.datasets.epilepsy_ecog.get_version`, `mne.datasets.erp_core.data_path`, `mne.datasets.erp_core.fetch_file`, `mne.datasets.erp_core.get_version`, `mne.datasets.eyelink.data_path`, `mne.datasets.eyelink.get_version`, `mne.datasets.fetch_aparc_sub_parcellation`, `mne.datasets.fetch_dataset`, `mne.datasets.fetch_fsaverage`, `mne.datasets.fetch_hcp_mmp_parcellation`, `mne.datasets.fetch_infant_template`, `mne.datasets.fetch_phantom`, `mne.datasets.fieldtrip_cmc.data_path`, `mne.datasets.fieldtrip_cmc.get_version`, `mne.datasets.fnirs_motor.data_path`, `mne.datasets.fnirs_motor.get_version`, `mne.datasets.has_dataset`, `mne.datasets.hf_sef.data_path`, `mne.datasets.kiloword.data_path`, `mne.datasets.kiloword.get_version`, `mne.datasets.limo.data_path`, `mne.datasets.limo.load_data`, `mne.datasets.lite_data.data_path`, `mne.datasets.lite_data.get_version`, `mne.datasets.misc.data_path`, `mne.datasets.mtrf.data_path`, `mne.datasets.mtrf.get_version`, `mne.datasets.multimodal.data_path`, `mne.datasets.multimodal.get_version`, `mne.datasets.opm.data_path`, `mne.datasets.opm.get_version`, `mne.datasets.phantom_4dbti.data_path`, `mne.datasets.phantom_4dbti.get_version`, `mne.datasets.phantom_kernel.data_path`, `mne.datasets.phantom_kernel.get_version`, `mne.datasets.phantom_kit.data_path`, `mne.datasets.phantom_kit.get_version`, `mne.datasets.refmeg_noise.data_path`, `mne.datasets.refmeg_noise.get_version`, `mne.datasets.sample.get_version`, `mne.datasets.sleep_physionet.age.fetch_data`, `mne.datasets.sleep_physionet.temazepam.fetch_data`, `mne.datasets.somato.data_path`, `mne.datasets.somato.get_version`, `mne.datasets.spm_face.data_path`, `mne.datasets.spm_face.get_version`, `mne.datasets.spm_face.requires_spm_data`, `mne.datasets.ssvep.data_path`, `mne.datasets.ssvep.get_version`, `mne.datasets.testing.data_path`, `mne.datasets.testing.get_version`, `mne.datasets.testing.requires_testing_data`, `mne.datasets.ucl_opm_auditory.data_path`, `mne.datasets.ucl_opm_auditory.get_version`, `mne.datasets.visual_92_categories.data_path`, `mne.datasets.visual_92_categories.get_version`

## Python utilities

Configuration, logging, CUDA and helpers of the Python code base.

0 at parity, 0 partial, 0 missing, 76 out of scope.

Out of scope:

- CUDA through CuPy for Python; MNE-CPP computes on the CPU with Eigen and renders on its own GPU backends: `mne.cuda.get_cuda_memory`, `mne.cuda.init_cuda`, `mne.cuda.set_cuda_device`
- configuration, logging, caching and documentation helpers of the Python package: `mne.get_config`, `mne.get_config_path`, `mne.open_docs`, `mne.open_report`, `mne.set_cache_dir`, `mne.set_config`, `mne.set_log_file`, `mne.set_log_level`, `mne.set_memmap_min_size`, `mne.sys_info`, `mne.use_log_level`, `mne.verbose`
- utilities of MNE-Python's own code base (logging, decorators, numpy and file helpers): `mne.utils.ArgvSetter`, `mne.utils.Bunch`, `mne.utils.BunchConst`, `mne.utils.BunchConstNamed`, `mne.utils.ClosingStringIO`, `mne.utils.ExtendedTimeMixin`, `mne.utils.GetEpochsMixin`, `mne.utils.NamedInt`, `mne.utils.ProgressBar`, `mne.utils.SizeMixin`, `mne.utils.TimeMixin`, `mne.utils.array_split_idx`, `mne.utils.assert_and_remove_boundary_annot`, `mne.utils.assert_dig_allclose`, `mne.utils.assert_meg_snr`, `mne.utils.assert_object_equal`, `mne.utils.assert_snr`, `mne.utils.assert_stcs_equal`, `mne.utils.buggy_mkl_svd`, `mne.utils.catch_logging`, `mne.utils.check_fname`, `mne.utils.check_random_state`, `mne.utils.check_version`, `mne.utils.compute_corr`, `mne.utils.copy_doc`, `mne.utils.copy_function_doc_to_method_doc`, `mne.utils.copytree_rw`, `mne.utils.create_slices`, `mne.utils.deprecated`, `mne.utils.deprecated_alias`, `mne.utils.eigh`, `mne.utils.fill_doc`, `mne.utils.filter_out_warnings`, `mne.utils.get_subjects_dir`, `mne.utils.has_freesurfer`, `mne.utils.has_mne_c`, `mne.utils.hashfunc`, `mne.utils.legacy`, `mne.utils.linkcode_resolve`, `mne.utils.object_diff`, `mne.utils.object_hash`, `mne.utils.object_size`, `mne.utils.pformat`, `mne.utils.pinv`, `mne.utils.pinvh`, `mne.utils.random_permutation`, `mne.utils.repr_html`, `mne.utils.requires_freesurfer`, `mne.utils.requires_good_network`, `mne.utils.requires_mne`, `mne.utils.requires_mne_mark`, `mne.utils.requires_openmeeg_mark`, `mne.utils.run_command_if_main`, `mne.utils.run_subprocess`, `mne.utils.running_subprocess`, `mne.utils.sizeof_fmt`, `mne.utils.split_list`, `mne.utils.sqrtm_sym`, `mne.utils.sum_squared`, `mne.utils.warn`, `mne.utils.wrapped_stdout`
