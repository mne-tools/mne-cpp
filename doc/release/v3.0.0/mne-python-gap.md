# MNE-CPP ↔ MNE-Python Gap Analysis (machine-rendered)

> **Do not hand-edit.** This is rendered from the qualitative parity data in `doc/api_registry.json` (`classes` + `parity`). To change a verdict, edit the registry and rerun `python3 scripts/parity/gap_analysis.py`.

- MNE-Python reference: **1.13.2** (pinned 1.13.x)
- Source of truth: `doc/api_registry.json`

## Summary

- **Total public MNE-Python APIs inventoried:** 455
- Implemented: **194**, of which **115** cross-validated against embedded MNE-Python values (`equivalent`/`exceeds`)
- Partial: **93**
- Missing: **160**
- Not-applicable: **8**
- **Parity** (implemented + ½·partial, excluding not-applicable): **53.8%** of 447 in-scope APIs

Every parity figure exposes its denominator (in-scope = implemented + partial + missing; not-applicable excluded) and the pinned reference version.

## Per-domain status

| Domain | Implemented | of which equivalent | Partial | Missing | N/A | Total |
|---|---:|---:|---:|---:|---:|---:|
| I/O & Readers | 17 | 7 | 2 | 42 | 0 | 61 |
| Core Data Containers | 40 | 25 | 14 | 7 | 3 | 64 |
| Preprocessing & Artifacts | 16 | 8 | 9 | 19 | 1 | 45 |
| Channels & Montages | 15 | 8 | 10 | 17 | 1 | 43 |
| Epochs & Evoked | 12 | 10 | 2 | 2 | 0 | 16 |
| Covariance & Whitening | 6 | 2 | 1 | 0 | 0 | 7 |
| Forward Modelling | 25 | 17 | 9 | 1 | 0 | 35 |
| Inverse & Source Estimation | 31 | 19 | 13 | 16 | 0 | 60 |
| Source Space & Morphing | 15 | 6 | 4 | 8 | 0 | 27 |
| Time-Frequency | 2 | 2 | 22 | 17 | 0 | 41 |
| Decoding & Machine Learning | 4 | 0 | 4 | 18 | 2 | 28 |
| Statistics | 11 | 11 | 0 | 6 | 0 | 17 |
| Simulation | 0 | 0 | 3 | 7 | 0 | 10 |
| Visualisation | 0 | 0 | 0 | 0 | 1 | 1 |

## Gaps (missing / partial), grouped by domain


### I/O & Readers

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.io.get_channel_type_constants` | partial | FIFFV_MEG_CH | macros only; no name→constants map |
| `mne.io.read_raw` | partial | read_raw | dispatch by extension to read_raw_fif (.fif), read_raw_edf (.edf), read_raw_bdf (.bdf) and read_raw_brainvision (.vhdr, .ahdr); the other formats of mne.io are not ported |
| `mne.concatenate_raws` | missing | — | no API joins recordings end to end |
| `mne.export.export_epochs` | missing | — | only mne_epochs2mat (.mat output) |
| `mne.export.export_evokeds` | missing | — |  |
| `mne.export.export_evokeds_mff` | missing | — | EGI-MFF evoked export not ported |
| `mne.export.export_raw` | missing | — | no EDF/BrainVision/EEGLAB writer |
| `mne.io.match_channel_orders` | missing | — |  |
| `mne.io.read_epochs_eeglab` | missing | — | EEGLAB epochs reader not ported |
| `mne.io.read_epochs_fieldtrip` | missing | — | FieldTrip epochs reader not ported |
| `mne.io.read_epochs_kit` | missing | — | KIT epochs reader not ported |
| `mne.io.read_evoked_besa` | missing | — | BESA evoked reader not ported |
| `mne.io.read_evoked_fieldtrip` | missing | — | FieldTrip evoked reader not ported |
| `mne.io.read_evokeds_mff` | missing | — | EGI-MFF evoked reader not ported |
| `mne.io.read_raw_ant` | missing | — | ANT Neuro reader not ported |
| `mne.io.read_raw_artemis123` | missing | — | Artemis123 reader not ported |
| `mne.io.read_raw_bci2k` | missing | — | BCI2000 .dat reader not ported |
| `mne.io.read_raw_boxy` | missing | — | BOXY fNIRS reader not ported |
| `mne.io.read_raw_bti` | missing | — | BTi/4D reader not ported (mne_insert_4D_comp exists) |
| `mne.io.read_raw_cnt` | missing | — | Neuroscan CNT reader not ported |
| `mne.io.read_raw_curry` | missing | — | Curry reader not ported |
| `mne.io.read_raw_eeglab` | missing | — | EEGLAB .set reader not ported |
| `mne.io.read_raw_egi` | missing | — | EGI-MFF reader not ported |
| `mne.io.read_raw_eyelink` | missing | — | EyeLink eye-tracking reader not ported |
| `mne.io.read_raw_fieldtrip` | missing | — | FieldTrip reader not ported |
| `mne.io.read_raw_fil` | missing | — | FIL OPM reader not ported |
| `mne.io.read_raw_gdf` | missing | — | GDF reader not ported |
| `mne.io.read_raw_hitachi` | missing | — | Hitachi fNIRS reader not ported |
| `mne.io.read_raw_mef` | missing | — | MEF3 reader not ported |
| `mne.io.read_raw_nedf` | missing | — | NEDF reader not ported |
| `mne.io.read_raw_neuralynx` | missing | — | Neuralynx reader not ported |
| `mne.io.read_raw_nicolet` | missing | — | Nicolet reader not ported |
| `mne.io.read_raw_nihon` | missing | — | Nihon Kohden reader not ported |
| `mne.io.read_raw_nirx` | missing | — | NIRx fNIRS reader not ported |
| `mne.io.read_raw_nsx` | missing | — | Blackrock NSx reader not ported |
| `mne.io.read_raw_persyst` | missing | — | Persyst reader not ported |
| `mne.io.read_raw_snirf` | missing | — | SNIRF fNIRS reader not ported |
| `mne.match_channel_orders` | missing | — |  |
| `mne.read_epochs_eeglab` | missing | — | EEGLAB epochs reader not ported |
| `mne.read_epochs_fieldtrip` | missing | — | FieldTrip epochs reader not ported |
| `mne.read_epochs_kit` | missing | — | KIT epochs reader not ported |
| `mne.read_evoked_besa` | missing | — | BESA evoked reader not ported |
| `mne.read_evoked_fieldtrip` | missing | — | FieldTrip evoked reader not ported |
| `mne.read_evokeds_mff` | missing | — | EGI-MFF evoked reader not ported |

### Core Data Containers

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.compute_proj_raw` | partial | mne::Projection::compute_from_raw | event-locked epochs only; no continuous segmenting |
| `mne.compute_rank` | partial | mne::Linalg::rank | matrix rank; no per-type/info/SSP handling |
| `mne.get_volume_labels_from_aseg` | partial | mne::AtlasLookup::load | loads aseg; no listing of present labels |
| `mne.grand_average` | partial | EvokedSet::computeGrandAverage | Evoked only, drop_bads=True path; interpolate_bads and AverageTFR/Spectrum inputs are not supported. |
| `mne.grow_labels` | partial | LabelUtils::growCircularLabel | one seed set per call; no overlap=False or colors |
| `mne.head_to_mni` | partial | mne (partial) | MNI transform limited |
| `mne.head_to_mri` | partial | Transform::apply_inverse_trans (head -> MRI) x 1000 | kind='mri' only; kind='ras' and unscale are not ported. |
| `mne.labels_to_stc` | partial | LabelUtils::labelsToStc | binary mask only; no per-label values |
| `mne.pick_types` | partial | InfoBase::pick_types | only meg/eeg/stim flags; no eog/ecg/seeg… |
| `mne.read_freesurfer_lut` | partial | AtlasLookup::initLookupTable | hard-coded subset; no LUT file parser |
| `mne.sensitivity_map` | partial | mne_sensitivity_map (CLI) | only norm/svd modes |
| `mne.split_label` | partial | mne (partial) | split limited |
| `mne.vertex_to_mni` | partial | TransformSet::headToMni | head points only; no vertex/surface-RAS input |
| `mne.write_label` | partial | writeLabel | tool-private writer; Label has no write |
| `mne.BiHemiLabel` | missing | — | Label is deliberately single-hemisphere (src/libs/mne/fs/label.h:170) |
| `mne.HEDAnnotations` | missing | — | no HED tags on annotations |
| `mne.label_adjacency` | missing | — | no adjacency of cortical labels |
| `mne.random_parcellation` | missing | — | random parcellation not ported |
| `mne.read_lta` | missing | — | FreeSurfer LTA transform reader not ported |
| `mne.volume_label_adjacency` | missing | — | no adjacency of volume labels |
| `mne.write_labels_to_annot` | missing | — | no .annot writer |

### Preprocessing & Artifacts

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.preprocessing.EOGRegression` | partial | mne::EOGRegression | matrix input; no Epochs/Evoked, picks argument, proj handling or saving |
| `mne.preprocessing.ICA` | partial | mne::ICA::run/excludeComponents, ExtendedInfomax | stateless functions; no info-aware object or save |
| `mne.preprocessing.create_ecg_epochs` | partial | detectEcg, Epochs::extractEpochs | no combined detect+epoch helper |
| `mne.preprocessing.create_eog_epochs` | partial | detectEog, Epochs::extractEpochs | no combined detect+epoch helper |
| `mne.preprocessing.find_bad_channels_maxwell` | partial | mne::BadChannelsMaxwell::find | robust z-score of the whole-recording SSS residual, not mne's chunk-wise limit/min_count; no flat channels |
| `mne.preprocessing.ica_find_ecg_events` | partial | detectEcg | needs an Info ECG channel; no ICA-source input |
| `mne.preprocessing.ica_find_eog_events` | partial | detectEog | needs an Info EOG channel; no ICA-source input |
| `mne.preprocessing.maxwell_filter` | partial | SSS/tSSS (mne) | no movement compensation |
| `mne.preprocessing.regress_artifact` | partial | mne::EOGRegression::fitApply | matrix input; no betas input or output |
| `mne.preprocessing.GradientRemover` | missing | — | no removal of fMRI gradient artifacts |
| `mne.preprocessing.annotate_break` | missing | — | break annotation not ported |
| `mne.preprocessing.annotate_movement` | missing | AnnotateMovementParams | movement annotation not ported |
| `mne.preprocessing.annotate_nan` | missing | — | NaN annotation not ported |
| `mne.preprocessing.apply_pca_obs` | missing | — | PCA-OBS cardiac removal not ported |
| `mne.preprocessing.compute_average_dev_head_t` | missing | — | average device->head transform not ported |
| `mne.preprocessing.compute_fine_calibration` | missing | — | fine calibration not ported |
| `mne.preprocessing.compute_proj_hfc` | missing | — | homogeneous field correction not ported |
| `mne.preprocessing.corrmap` | missing | — | ICA corrmap not ported |
| `mne.preprocessing.cortical_signal_suppression` | missing | — | CSS not ported |
| `mne.preprocessing.equalize_bads` | missing | — |  |
| `mne.preprocessing.interpolate_bridged_electrodes` | missing | — | bridged electrode repair not ported |
| `mne.preprocessing.maxwell_filter_prepare_emptyroom` | missing | — | empty-room Maxwell prep not ported |
| `mne.preprocessing.oversampled_temporal_projection` | missing | — | OTP not ported |
| `mne.preprocessing.read_eog_regression` | missing | — | EOG regression I/O not ported |
| `mne.preprocessing.read_ica` | missing | — | ICA solution I/O not ported |
| `mne.preprocessing.read_ica_eeglab` | missing | — | EEGLAB ICA reader not ported |
| `mne.preprocessing.realign_raw` | missing | — | raw realignment not ported |
| `mne.preprocessing.remove_fmri_gradient_artifact` | missing | — | no removal of fMRI gradient artifacts |

### Channels & Montages

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.channels.DigMontage` | partial | mne::DigPointSet | no channel-name→position montage API |
| `mne.channels.combine_channels` | partial | mne::ChannelDerivation::apply | weighted sums only; no median/std |
| `mne.channels.compute_dev_head_t` | partial | mne::fitMatchedPoints | rigid point fit; no montage-HPI extraction |
| `mne.channels.find_ch_adjacency` | partial | mne::Adjacency::fromChannelPositions | distance threshold (3x median nearest neighbour), not mne's Delaunay or system templates |
| `mne.channels.generate_2d_layout` | partial | mne::LayoutMaker::make_layout | projects 3-D points; no direct 2-D input |
| `mne.channels.make_dig_montage` | partial | mne::make_dig_montage | EEG electrodes and the three fiducials; no hpi or hsp arguments |
| `mne.channels.make_standard_montage` | partial | mne::make_standard_montage | colin27_1005 (and its 10-20/10-10 subsets) from mne's bundled table, with Nz, LPA and RPA as the cardinal points; the other kinds (fsaverage_*, spherical_*, biosemi, easycap, GSN-HydroCel, ...) are not bundled |
| `mne.channels.read_custom_montage` | partial | mne::ASAElectrodeReader::read_elc | .elc only (as head_size=None, Nz/LPA/RPA stay electrodes); no .sfp/.loc/.bvef |
| `mne.channels.read_vectorview_selection` | partial | mne::ChannelSelectionFile::read_sel | reads .sel; no name filter or space fixing |
| `mne.read_vectorview_selection` | partial | ChannelSelectionFile::read_sel | reads .sel; no name filter or space fixing |
| `mne.channels.compute_native_head_t` | missing | — | native->head transform not ported |
| `mne.channels.equalize_channels` | missing | — |  |
| `mne.channels.find_layout` | missing | — | no automatic layout selection |
| `mne.channels.get_builtin_ch_adjacencies` | missing | — | builtin adjacency database not ported |
| `mne.channels.get_builtin_montages` | missing | — | builtin montage database not ported |
| `mne.channels.make_1020_channel_selections` | missing | — | 10-20 channel selection groups not ported |
| `mne.channels.make_grid_layout` | missing | — |  |
| `mne.channels.read_ch_adjacency` | missing | — | no reader for FieldTrip neighbour templates |
| `mne.channels.read_dig_curry` | missing | — | Curry dig reader not ported |
| `mne.channels.read_meg_canonical_info` | missing | — | no canonical MEG sensor sets for interpolation across systems |
| `mne.channels.unify_bad_channels` | missing | — |  |
| `mne.equalize_channels` | missing | — |  |
| `mne.find_layout` | missing | — |  |
| `mne.scale_bem` | missing | — | BEM scaling not ported |
| `mne.scale_labels` | missing | — | label scaling not ported |
| `mne.scale_mri` | missing | — | MRI scaling coregistration not ported |
| `mne.scale_source_space` | missing | — | source space scaling not ported |

### Epochs & Evoked

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.BaseEpochs` | partial | mne::Epochs | no crop/resample/save/metadata |
| `mne.EpochsArray` | partial | mne::EpochData, mne::Epochs::makeFixedLengthEpochs | no info/events-bearing array constructor |
| `mne.AcqParserFIF` | missing | — | Elekta acquisition-parameter parser not ported |
| `mne.read_epochs` | missing | — | no reader of -epo.fif files; Epochs::readEpochs cuts epochs from raw data |

### Covariance & Whitening

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.whiten_evoked` | partial | mne::compute_whitener | builds whitener; not applied to evoked |

### Forward Modelling

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.apply_forward_raw` | partial | mne::apply_forward | returns evoked-shaped data, no Raw object |
| `mne.forward.apply_forward_raw` | partial | mne::apply_forward | returns evoked-shaped data, no Raw object |
| `mne.forward.make_field_map` | partial | mne::FieldMap::computeMegMapping/computeEegMapping | mapping matrices; no evoked/trans/subject wrapper |
| `mne.forward.make_forward_dipole` | partial | ForwardSolver (partial) | dipole forward limited |
| `mne.forward.restrict_forward_to_label` | partial | Forward (partial) | label restriction limited |
| `mne.forward.use_coil_def` | partial | SensorCoilSet::read_coil_defs | custom coil file readable; ForwardSolver path hard-coded |
| `mne.make_field_map` | partial | mne::FieldMap::computeMegMapping/computeEegMapping | mapping matrices; no evoked/trans/subject wrapper |
| `mne.make_forward_dipole` | partial | ForwardSolver (partial) | dipole forward limited |
| `mne.use_coil_def` | partial | SensorCoilSet::read_coil_defs | reader exists; ForwardSolver path hard-coded |
| `mne.forward.restrict_forward_to_stc` | missing | — | stc restriction not ported |

### Inverse & Source Estimation

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.VolSourceEstimate` | partial | mne::VolSourceEstimate | no NIfTI export |
| `mne.beamformer.Beamformer` | partial | mne::Beamformer | no save/read |
| `mne.beamformer.apply_lcmv_cov` | partial | Lcmv (partial) | covariance source power |
| `mne.inverse_sparse.gamma_map` | partial | GammaMAP::compute | solver only; no evoked/forward/whitening wrapper |
| `mne.inverse_sparse.mixed_norm` | partial | MxNE::compute | IRLS solver only; no whitening/depth/debias |
| `mne.inverse_sparse.tf_mixed_norm` | partial | mne::TFMxNE::compute | dictionary of 2*nFreqs atoms at one time point, not mne's STFT Gabor frame; no whitening/depth/loose |
| `mne.minimum_norm.compute_source_psd` | partial | mne::compute_source_psd | takes an STC; no raw→inverse→PSD pipeline |
| `mne.minimum_norm.get_cross_talk` | partial | mne::ResolutionMatrix::getCtf/getCtfs | raw rows only; no mode/n_comp/norm summaries or STC output |
| `mne.minimum_norm.get_point_spread` | partial | mne::ResolutionMatrix::getPsf/getPsfs | raw columns only; no mode/n_comp/norm summaries or STC output |
| `mne.minimum_norm.resolution_metrics` | partial | mne::ResolutionMatrix::peakLocalisationError/spatialSpread | peak_err and PSF spread only; no cog_err, maxrad_ext, sum_amp, peak_amp or CTF mode |
| `mne.read_dipole` | partial | Dipole::read_dipoles_dip | .dip only; .bdip is write-only |
| `mne.read_source_estimate` | partial | SourceEstimate::read, read_w | .stc/.w only; no .h5 |
| `mne.stc_near_sensors` | partial | IEEGSurfaceMap::weights | surface weights only; the caller multiplies them with the contact data |
| `mne.DipoleFixed` | missing | — |  |
| `mne.MixedSourceEstimate` | missing | — | mixed STC not ported |
| `mne.MixedVectorSourceEstimate` | missing | — | mixed vector STC not ported |
| `mne.VolVectorSourceEstimate` | missing | — | volume vector STC not ported |
| `mne.beamformer.apply_dics_tfr_epochs` | missing | — | TFR-epochs DICS not ported |
| `mne.beamformer.read_beamformer` | missing | — | Beamformer has no I/O |
| `mne.grade_to_tris` | missing | — | the icosahedron triangles are file-private (generateIcoVertices); no API returns them |
| `mne.inverse_sparse.make_stc_from_dipoles` | missing | — | no dipole-list→STC conversion |
| `mne.minimum_norm.apply_inverse_cov` | missing | — | covariance source power convenience |
| `mne.minimum_norm.apply_inverse_tfr_epochs` | missing | — | TFR-epochs inverse convenience not ported |
| `mne.minimum_norm.compute_source_psd_epochs` | missing | — | epochs source PSD convenience |
| `mne.minimum_norm.source_band_induced_power` | missing | — | banded source power convenience |
| `mne.minimum_norm.source_induced_power` | missing | — | source induced power convenience |
| `mne.spatial_dist_adjacency` | missing | — | no distance-based source adjacency |
| `mne.spatial_inter_hemi_adjacency` | missing | — | no inter-hemisphere adjacency |
| `mne.spatio_temporal_dist_adjacency` | missing | — | no distance-based source adjacency |

### Source Space & Morphing

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.compute_source_morph` | partial | mne::SourceMorph::computeSurface, MorphMap::compute | surface source spaces (spacing, smooth, morph maps); no volume or xhemi morph |
| `mne.decimate_surface` | partial | BEMSurface::makeScalpSurfaces | BEMSurface input only; vertex (not triangle) target |
| `mne.get_head_surf` | partial | BEMSurfaceSet(QIODevice&) | readable via BEMSurfaceSet; no subject/path lookup |
| `mne.write_surface` | partial | mne_flash_bem, mne_setup_forward_model (tool-private FreeSurfer writers) | tool-private FreeSurfer writers; no FreeSurferSurface write |
| `mne.add_source_space_distances` | missing | — | geodesic src distances not ported |
| `mne.dig_mri_distances` | missing | — | dig<->MRI distance QA not ported |
| `mne.get_volume_labels_from_src` | missing | — |  |
| `mne.morph_source_spaces` | missing | — |  |
| `mne.read_source_morph` | missing | — | no .h5 morph reader (only FIF morph maps: MorphMap::read src/libs/mne/fwd/surface/morph_map.h:120) |
| `mne.source_space.add_source_space_distances` | missing | — | geodesic src distances not ported |
| `mne.source_space.compute_distance_to_sensors` | missing | — | src-sensor distance not ported |
| `mne.source_space.get_decimated_surfaces` | missing | — | SourceSpace stores use_itris; no helper extracts the decimated surfaces |

### Time-Frequency

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.time_frequency.AverageTFR` | partial | AverageTFR | result struct only; no info/average/IO |
| `mne.time_frequency.AverageTFRArray` | partial | AverageTFR | result struct only |
| `mne.time_frequency.BaseTFR` | partial | AverageTFR | no common TFR base class |
| `mne.time_frequency.CrossSpectralDensity` | partial | mne::CrossSpectralDensity | no channel names/pick/IO |
| `mne.time_frequency.RawTFR` | partial | AverageTFR::morlet | result struct only |
| `mne.time_frequency.RawTFRArray` | partial | AverageTFR | result struct only |
| `mne.time_frequency.Spectrum` | partial | mne::Spectrum, Spectrum | PSD and frequencies only; no Info, plotting or I/O |
| `mne.time_frequency.SpectrumArray` | partial | mne::Spectrum, Spectrum | PSD and frequencies only; no Info, plotting or I/O |
| `mne.time_frequency.csd_array_fourier` | partial | CrossSpectralDensity::fourier | 2-D input; no averaging over epochs |
| `mne.time_frequency.csd_array_morlet` | partial | CrossSpectralDensity::morlet | 2-D input; no averaging over epochs |
| `mne.time_frequency.csd_array_multitaper` | partial | CrossSpectralDensity::multitaper | 2-D input; no averaging over epochs |
| `mne.time_frequency.csd_fourier` | partial | CrossSpectralDensity::fourier | matrix input; no Epochs object |
| `mne.time_frequency.csd_morlet` | partial | CrossSpectralDensity::morlet | matrix input; no Epochs object |
| `mne.time_frequency.csd_multitaper` | partial | CrossSpectralDensity::multitaper | matrix input; no Epochs object |
| `mne.time_frequency.morlet` | partial | AverageTFR::morletWavelet | one frequency per call; no sigma |
| `mne.time_frequency.psd_array_multitaper` | partial | mne::Spectrum::multitaper | normalization='full' only, no adaptive weights or fmin/fmax |
| `mne.time_frequency.psd_array_welch` | partial | mne::Spectrum::welch | overlap as a fraction, n_per_seg = n_fft, mean average only, no fmin/fmax |
| `mne.time_frequency.stft` | partial | Spectrogram::make_spectrogram | Gaussian-window magnitude only; no complex output/istft |
| `mne.time_frequency.tfr_array_morlet` | partial | AverageTFR::morlet | power only; single epoch; no complex/ITC |
| `mne.time_frequency.tfr_array_multitaper` | partial | mne::AverageTFR::multitaper | power for one epoch; no complex/ITC/decim |
| `mne.time_frequency.tfr_morlet` | partial | AverageTFR::morlet | no Epochs input, averaging or ITC |
| `mne.time_frequency.tfr_multitaper` | partial | mne::AverageTFR::multitaper | matrix input; no Epochs/Evoked, averaging or ITC |
| `mne.time_frequency.EpochsSpectrum` | missing | — | no per-epoch spectrum container |
| `mne.time_frequency.EpochsSpectrumArray` | missing | — | no per-epoch spectrum container |
| `mne.time_frequency.EpochsTFR` | missing | — | no per-epoch TFR container |
| `mne.time_frequency.EpochsTFRArray` | missing | — |  |
| `mne.time_frequency.combine_spectrum` | missing | — | no spectrum combination |
| `mne.time_frequency.combine_tfr` | missing | — |  |
| `mne.time_frequency.csd_tfr` | missing | — |  |
| `mne.time_frequency.fit_iir_model_raw` | missing | — | AR/IIR model PSD not ported |
| `mne.time_frequency.fwhm` | missing | — | wavelet FWHM helper not ported |
| `mne.time_frequency.istft` | missing | — | inverse STFT not ported |
| `mne.time_frequency.pick_channels_csd` | missing | — |  |
| `mne.time_frequency.read_csd` | missing | — |  |
| `mne.time_frequency.read_spectrum` | missing | — | no spectrum file I/O |
| `mne.time_frequency.read_tfrs` | missing | — |  |
| `mne.time_frequency.tfr_array_stockwell` | missing | — | Stockwell TFR not ported |
| `mne.time_frequency.tfr_stockwell` | missing | — | Stockwell TFR not ported |
| `mne.time_frequency.write_tfrs` | missing | — |  |

### Decoding & Machine Learning

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.decoding.FilterEstimator` | partial | FIRFilter::filterData | filters exist; no transformer wrapper |
| `mne.decoding.SpatialFilter` | partial | CSP::filters/patterns | no shared base class; each decoder has its own filters/patterns |
| `mne.decoding.TemporalFilter` | partial | FIRFilter::filterData | no transformer wrapper |
| `mne.decoding.TimeFrequency` | partial | AverageTFR::morlet | no transformer; power only |
| `mne.decoding.EMS` | missing | — | eigenvector method |
| `mne.decoding.GeneralizingEstimator` | missing | — | temporal generalization wrapper |
| `mne.decoding.LinearModel` | missing | — | no coef→patterns (Haufe) wrapper |
| `mne.decoding.PSDEstimator` | missing | — | no transformer wrapper |
| `mne.decoding.ReceptiveField` | missing | — | encoding/decoding TRF |
| `mne.decoding.Scaler` | missing | — | no scaler in MNE-CPP; skigen::StandardScaler (external) covers the generic case |
| `mne.decoding.SlidingEstimator` | missing | — | time-resolved decoding wrapper |
| `mne.decoding.TimeDelayingRidge` | missing | — | time-delaying ridge (TRF) not ported |
| `mne.decoding.UnsupervisedSpatialFilter` | missing | — | sklearn PCA/ICA wrapper |
| `mne.decoding.Vectorizer` | missing | — | flatten wrapper not ported |
| `mne.decoding.compute_ems` | missing | — | EMS not ported |
| `mne.decoding.cross_val_multiscore` | missing | — | cross-validation helper |
| `mne.decoding.get_coef` | missing | — | coefficient extraction helper |
| `mne.decoding.get_spatial_filter_from_estimator` | missing | — | sklearn helper not ported |
| `mne.decoding.read_csp` | missing | — | decoders are not saved or read |
| `mne.decoding.read_spoc` | missing | — | decoders are not saved or read |
| `mne.decoding.read_ssd` | missing | — | decoders are not saved or read |
| `mne.decoding.read_xdawn_transformer` | missing | — | decoders are not saved or read |

### Statistics

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.stats.bootstrap_confidence_interval` | missing | — | bootstrap CI not ported |
| `mne.stats.f_mway_rm` | missing | — | RM-ANOVA not ported |
| `mne.stats.f_threshold_mway_rm` | missing | — | RM-ANOVA threshold not ported |
| `mne.stats.linear_regression` | missing | — | channel-wise regression not ported |
| `mne.stats.linear_regression_raw` | missing | — | raw linear regression (rERP) not ported |
| `mne.stats.summarize_clusters_stc` | missing | — | cluster summary stc not ported |

### Simulation

| Python API | Status | MNE-CPP | Notes |
|---|---|---|---|
| `mne.simulation.simulate_evoked` | partial | mne::simulate_evoked | no iir_filter; STC rows must equal forward columns |
| `mne.simulation.simulate_sparse_stc` | partial | mne::simulate_stc | caller picks vertices; fixed Gaussian envelopes |
| `mne.simulation.simulate_stc` | partial | mne::simulate_stc_from_waveforms | vertex list + waveforms; no labels/src/value_fun |
| `mne.simulation.SourceSimulator` | missing | — | source simulator not ported |
| `mne.simulation.add_chpi` | missing | — | cHPI injection not ported |
| `mne.simulation.add_ecg` | missing | — | ECG injection not ported |
| `mne.simulation.add_eog` | missing | — | EOG injection not ported |
| `mne.simulation.add_noise` | missing | — | noise injection not ported |
| `mne.simulation.select_source_in_label` | missing | — | source selection in label not ported |
| `mne.simulation.simulate_raw` | missing | — | raw simulation not ported |

## Already implemented (do not re-implement)

194 MNE-Python APIs already have an MNE-CPP equivalent. See `mne-python-gap.json` (`status == "implemented"`) for the full mapping. New parity work must not target any API listed there.

