# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/MneTesting.cmake)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/tests)
set(BUILD_MAC_APP_BUNDLE OFF)

if(WIN32)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BINARY_OUTPUT_DIRECTORY}/bin)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
endif()

if(APPLE)
    set(CMAKE_INSTALL_RPATH "@executable_path/../lib")
  if(NOT BUILD_MAC_APP_BUNDLE)
    set(CMAKE_MACOSX_RPATH TRUE)
  endif()
else()
    set(CMAKE_INSTALL_RPATH "\${ORIGIN}/../lib")
endif()
# The Qt that init.sh puts into src/3rdparty, which CMAKE_INSTALL_RPATH_USE_LINK_PATH skips as a project directory
list(APPEND CMAKE_INSTALL_RPATH ${MNE_QT_RPATH})

set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

# ── Code-coverage instrumentation ───────────────────────────────────────
# Some tests link coverage-instrumented application static libraries
# (e.g. the core of MNE Analyze). The final test
# executables must therefore link with --coverage so that the gcov runtime
# (__gcov_init/__gcov_exit/__gcov_merge_add) is pulled in; otherwise the
# link fails with undefined references to those symbols.
if(WITH_CODE_COV)
  add_link_options("--coverage")
endif()

add_subdirectory(test_mne_testing_helper)
# The test framework of MNE-CPP (D60), without Qt
add_subdirectory(test_mne_test)
# Every command-line tool, also without Qt
add_subdirectory(test_tool_smoke)
# The minimal acquisition program, without Qt; CI builds it statically and tracks its size (G15)
add_subdirectory(test_acq_minimal_program)
# The engine nodes of MNE Scan (T4.2): live parameters and published results, and their equivalence with the 2.x plugins
add_subdirectory(test_engine_scan_nodes)
add_subdirectory(test_engine_scan2x_equivalence)

# The SDL backend of mne_viz and the conformance of every renderer with the shaders of mne_viz, also without Qt: the
# Qt-free CI job runs them on Metal (macOS) and on Direct3D 12 with the WARP adapter (Windows)
add_subdirectory(test_viz_sdl)
add_subdirectory(test_viz_backend_conformance)
# The 3-D brain scene and the scene state of the multimodal applications, which every host shows, also without Qt
add_subdirectory(test_viz_brain_scene_view)
add_subdirectory(test_multimodal_scene)
# Values on cortical vertices drawn where the vertices project, and the anatomical directions of the view presets
add_subdirectory(test_viz_brain_placement)
# The same placement on every renderer: software, SDL GPU on every driver and QRhi
add_subdirectory(test_viz_brain_placement_renderers)
# Values of sources, clustered or not, and sensor positions placed on the surfaces of the subject
add_subdirectory(test_viz_source_surface_mapping)
# Vertex, source and label indices that cannot be mixed up, and positions that carry their coordinate frame (T19.2)
add_subdirectory(test_base_strong_index)
# Seeded random values that are the same with every standard library, e.g. the starting centroids of k-means
add_subdirectory(test_base_portable_random)
add_subdirectory(test_core_position_set)
# Backend descriptions, the variant chooser and one model through every registered inference backend (T20.1)
add_subdirectory(test_ml_inference_backends)
add_subdirectory(test_ml_model_store)
add_subdirectory(test_engine_model_store_commands)
# The update check against fixture feeds (no network): versions, channels, pins, the daily check, the acquisition lockout and the opt-out (T17.3)
add_subdirectory(test_engine_update_check)
# The `mne mcp` entry of MCP clients and the agent consent switch (T17.4)
add_subdirectory(test_engine_mcp_clients)
# MNE Launcher's core: manifests, signatures, install, update, rollback, repair, removal, discovery (T28.1)
add_subdirectory(test_engine_launcher)
# Source spaces, BEM models and solutions and the head surface of the sample subject against MNE-Python
add_subdirectory(test_fwd_anatomy_setup)
# The coregistration of the sample digitization with the scalp against MNE-Python's mne.coreg.Coregistration
add_subdirectory(test_fwd_head_to_mri_fit)
# The forward solution of the sample subject (MEG and EEG, mindist 5 mm) against mne.make_forward_solution
add_subdirectory(test_fwd_sample_forward)
# Label time courses and the morph to fsaverage of the sample dSPM against mne.extract_label_time_course and mne.compute_source_morph
add_subdirectory(test_inv_sample_results)

# The shared application frame of mne_viz (viz/app): command line, run loop, registry, undo, session and control channel
add_subdirectory(test_viz_application)
# MNE Analyze (D55), also without Qt: its core against MNE-Python, its window and its control channel
add_subdirectory(test_analyze_core)
add_subdirectory(test_analyze_dipoles)
add_subdirectory(test_analyze_view)
add_subdirectory(test_analyze_headless)
add_subdirectory(test_analyze_window)
# MNE Inspect (D62): the quick viewer as a profile of MNE Analyze's core and views
add_subdirectory(test_inspect_library)
add_subdirectory(test_inspect_profile)
# MNE Browse 3.0 (TASK 21): its core against MNE-Python, headless over the control channel, its window
add_subdirectory(test_browse_core)
add_subdirectory(test_browse_headless)
add_subdirectory(test_browse_window)
# MNE Anonymize (TASK 22), also without Qt: its core, its window and its control channel
add_subdirectory(test_anonymize_core)
add_subdirectory(test_anonymize_window)
add_subdirectory(test_anonymize_headless)
# MNE Digitize (TASK 25), also without Qt: its core against MNE-Python, its window, headless and its registry
add_subdirectory(test_digitize_core)
add_subdirectory(test_digitize_window)
# MNE Launcher's window and background process (TASK 28), without Qt
add_subdirectory(test_launcher_background)
add_subdirectory(test_launcher_window)

# Tests ported from Qt Test to the test framework of MNE-CPP (TASK 26), also without Qt
add_subdirectory(test_acq_acquisition_device)
add_subdirectory(test_acq_blochsim)
add_subdirectory(test_acq_devices)
add_subdirectory(test_acq_dlpack_export)
add_subdirectory(test_acq_fiff_head_digitization)
add_subdirectory(test_acq_fiff_recorder)
add_subdirectory(test_acq_fiff_replay)
add_subdirectory(test_acq_lsl)
add_subdirectory(test_acq_output_capture)
add_subdirectory(test_acq_sample_convert)
add_subdirectory(test_acq_sample_stream)
add_subdirectory(test_acq_stream_error)
add_subdirectory(test_acq_stream_timebase)
add_subdirectory(test_acq_thread_policy)
add_subdirectory(test_anonymize_paths)
add_subdirectory(test_api_registry)
add_subdirectory(test_atlas_lookup)
add_subdirectory(test_base_byte_stream)
add_subdirectory(test_base_cbor)
add_subdirectory(test_base_circular_buffer)
add_subdirectory(test_base_command_line)
add_subdirectory(test_base_ed25519)
add_subdirectory(test_base_json)
add_subdirectory(test_base_latest_value)
add_subdirectory(test_base_logger)
add_subdirectory(test_base_process)
add_subdirectory(test_base_raster_image)
add_subdirectory(test_base_sha256)
add_subdirectory(test_base_shared_memory)
add_subdirectory(test_base_string_utils)
add_subdirectory(test_base_tar_archive)
add_subdirectory(test_base_temporary_directory)
add_subdirectory(test_base_thread_pool)
add_subdirectory(test_base_timing)
add_subdirectory(test_base_xml)
add_subdirectory(test_batch_processor)
add_subdirectory(test_beamformer)
add_subdirectory(test_beamformer_python)
add_subdirectory(test_bids)
add_subdirectory(test_bids_coordinate_system)
add_subdirectory(test_channels_channel_derivation)
add_subdirectory(test_channels_ieeg)
add_subdirectory(test_channels_layout_selection)
add_subdirectory(test_channels_standard_montage)
add_subdirectory(test_cmne)
add_subdirectory(test_compute_raw_inverse)
add_subdirectory(test_connectivity_amplitude_envelope_correlation)
add_subdirectory(test_connectivity_metrics)
add_subdirectory(test_connectivity_network)
add_subdirectory(test_core_annotation_event_utils)
add_subdirectory(test_core_annotations)
add_subdirectory(test_core_covariance)
add_subdirectory(test_core_covariance_python)
add_subdirectory(test_core_dig_point_python)
add_subdirectory(test_core_digitizer)
add_subdirectory(test_core_epoch_extraction)
add_subdirectory(test_core_evoked_python)
add_subdirectory(test_core_info)
add_subdirectory(test_core_projection_python)
add_subdirectory(test_core_transform)
add_subdirectory(test_core_transform_ops)
add_subdirectory(test_coregistration)
add_subdirectory(test_crossval_covariance)
add_subdirectory(test_description_parser)
add_subdirectory(test_dipole_fit)
add_subdirectory(test_dipole_fit_python)
add_subdirectory(test_dsp_annotate_artifact)
add_subdirectory(test_dsp_artifact_detector)
add_subdirectory(test_dsp_average_tfr)
add_subdirectory(test_dsp_bad_channel_detector)
add_subdirectory(test_dsp_bad_channels_lof)
add_subdirectory(test_dsp_bad_channels_maxwell)
add_subdirectory(test_dsp_bridged_electrodes)
add_subdirectory(test_dsp_cross_spectral_density)
add_subdirectory(test_dsp_eeg_reference)
add_subdirectory(test_dsp_eog_regression)
add_subdirectory(test_dsp_filter_chpi)
add_subdirectory(test_dsp_filter_kernel_file)
add_subdirectory(test_dsp_fir_filter)
add_subdirectory(test_dsp_ica)
add_subdirectory(test_dsp_iir_filter)
add_subdirectory(test_dsp_infomax)
add_subdirectory(test_dsp_maxwell_filter)
add_subdirectory(test_dsp_movement_compensation)
add_subdirectory(test_dsp_multitaper)
add_subdirectory(test_dsp_peak_finder)
add_subdirectory(test_dsp_resample)
add_subdirectory(test_dsp_rt_extended)
add_subdirectory(test_dsp_simulate)
add_subdirectory(test_dsp_spectrogram)
add_subdirectory(test_dsp_spectrum)
add_subdirectory(test_dsp_sphara)
add_subdirectory(test_dsp_stim_artifact)
add_subdirectory(test_dsp_streaming_kernels)
add_subdirectory(test_dsp_xdawn)
add_subdirectory(test_edf2fiff_rwr)
add_subdirectory(test_electrode_object)
add_subdirectory(test_engine_api)
add_subdirectory(test_engine_command_registry)
add_subdirectory(test_engine_control_channel)
add_subdirectory(test_engine_covariance_stream)
add_subdirectory(test_engine_evoked_stream)
add_subdirectory(test_engine_executor)
add_subdirectory(test_engine_inference_stream)
add_subdirectory(test_engine_latency)
add_subdirectory(test_engine_live)
add_subdirectory(test_engine_mri)
add_subdirectory(test_engine_raw_display_buffer)
add_subdirectory(test_engine_recording_output)
add_subdirectory(test_engine_registry_loader)
add_subdirectory(test_engine_safety)
add_subdirectory(test_engine_scheduling)
add_subdirectory(test_engine_setup)
add_subdirectory(test_engine_signal_output)
add_subdirectory(test_engine_volume_folder_source)
add_subdirectory(test_epochs)
add_subdirectory(test_field_map)
add_subdirectory(test_fiff_byte_swap)
add_subdirectory(test_fiff_core_python)
add_subdirectory(test_fiff_coverage)
add_subdirectory(test_fiff_data_types)
add_subdirectory(test_fiff_extended)
add_subdirectory(test_fiff_fs_library)
add_subdirectory(test_fiff_io_evoked_info)
add_subdirectory(test_fiff_mne_types_io)
add_subdirectory(test_fiff_raw_formats_python)
add_subdirectory(test_fiff_raw_io)
add_subdirectory(test_fiff_raw_save_python)
add_subdirectory(test_fiff_rwr)
add_subdirectory(test_fiff_stream_python)
add_subdirectory(test_fiffsimulator_ssp)
add_subdirectory(test_filter_data)
add_subdirectory(test_filter_kernel)
add_subdirectory(test_filtering)
add_subdirectory(test_fine_calibration)
add_subdirectory(test_fs)
add_subdirectory(test_fs_annotation_labels)
add_subdirectory(test_fs_io)
add_subdirectory(test_fs_surface_annotation)
add_subdirectory(test_fwd_bem_data)
add_subdirectory(test_fwd_bem_driver_python)
add_subdirectory(test_fwd_bem_field_computation)
add_subdirectory(test_fwd_bem_field_integrals)
add_subdirectory(test_fwd_coregistration)
add_subdirectory(test_fwd_ctf_comp_python)
add_subdirectory(test_fwd_extended)
add_subdirectory(test_fwd_forward)
add_subdirectory(test_fwd_library)
add_subdirectory(test_fwd_models)
add_subdirectory(test_fwd_python)
add_subdirectory(test_fwd_source_space_ops_python)
add_subdirectory(test_fwd_source_space_python)
add_subdirectory(test_fwd_sphere_settings)
add_subdirectory(test_fwd_surface_projector)
add_subdirectory(test_geometryinfo)
add_subdirectory(test_hpi_data_updater)
add_subdirectory(test_hpi_fit)
add_subdirectory(test_hpi_fit_integration)
add_subdirectory(test_hpi_model_parameters)
add_subdirectory(test_hpi_sensor_set)
add_subdirectory(test_ica_label)
add_subdirectory(test_inv_channel_selection)
add_subdirectory(test_inv_convenience)
add_subdirectory(test_inv_cov_matrix)
add_subdirectory(test_inv_cov_python)
add_subdirectory(test_inv_dipole_rap_mne)
add_subdirectory(test_inv_eloreta_python)
add_subdirectory(test_inv_loreta)
add_subdirectory(test_inv_music_dipoles)
add_subdirectory(test_inv_noise_whitener)
add_subdirectory(test_inv_raw_data_python)
add_subdirectory(test_inv_raw_proj_comp)
add_subdirectory(test_inv_rt_library)
add_subdirectory(test_inv_source_placement)
add_subdirectory(test_inv_sparse)
add_subdirectory(test_inverse_data)
add_subdirectory(test_inverse_rap_dipole)
add_subdirectory(test_io_dicom)
add_subdirectory(test_io_read_raw)
add_subdirectory(test_label_time_course)
add_subdirectory(test_label_utils)
add_subdirectory(test_lcmv_python)
add_subdirectory(test_lsl)
add_subdirectory(test_math_kmeans)
add_subdirectory(test_math_matrix_io)
add_subdirectory(test_math_multitaper)
add_subdirectory(test_math_numerics)
add_subdirectory(test_math_sphere)
add_subdirectory(test_math_warp)
add_subdirectory(test_mesh_interpolation)
add_subdirectory(test_ml_csp)
add_subdirectory(test_ml_model_trainer)
add_subdirectory(test_ml_models)
add_subdirectory(test_ml_spoc)
add_subdirectory(test_ml_ssd)
add_subdirectory(test_mna_bids)
add_subdirectory(test_mna_file)
add_subdirectory(test_mna_inverse_pipeline)
add_subdirectory(test_mna_serialization)
add_subdirectory(test_mne_acq_bench)
add_subdirectory(test_mne_acq_latency)
add_subdirectory(test_mne_acq_soak)
add_subdirectory(test_mne_acq_tool)
add_subdirectory(test_mne_acq_tool_oracle)
add_subdirectory(test_mne_anonymize)
add_subdirectory(test_mne_compute_raw_inverse)
add_subdirectory(test_mne_data_types)
add_subdirectory(test_mne_extended)
add_subdirectory(test_mne_forward_ops)
add_subdirectory(test_mne_hemisphere_epoch)
add_subdirectory(test_mne_inv_coverage)
add_subdirectory(test_mne_io_coverage)
add_subdirectory(test_mne_label_python)
add_subdirectory(test_mne_launcher)
add_subdirectory(test_mne_library)
add_subdirectory(test_mne_mcp)
add_subdirectory(test_mne_projections)
add_subdirectory(test_mne_setup_mri)
add_subdirectory(test_mne_source_analysis)
add_subdirectory(test_mne_source_data)
add_subdirectory(test_mne_surf2bem)
add_subdirectory(test_mri_io)
add_subdirectory(test_mri_slicer)
add_subdirectory(test_mri_volume)
add_subdirectory(test_network)
add_subdirectory(test_network_visualization)
add_subdirectory(test_nifti_reader)
add_subdirectory(test_picard_ica)
add_subdirectory(test_pipeline_graph_execution)
add_subdirectory(test_polhemus_coregistration)
add_subdirectory(test_pybridge_python_runner)
add_subdirectory(test_rap_music_truth)
add_subdirectory(test_report)
add_subdirectory(test_resolution_matrix)
add_subdirectory(test_rtserver_commands)
add_subdirectory(test_rtserver_observer_pattern)
add_subdirectory(test_scan2x_references)
add_subdirectory(test_scan_digitize)
add_subdirectory(test_scan_headless)
add_subdirectory(test_scan_replay)
add_subdirectory(test_scan_session)
add_subdirectory(test_scan_window)
add_subdirectory(test_sensor_field_mapper)
add_subdirectory(test_sensor_streaming)
add_subdirectory(test_setup_forward_model)
add_subdirectory(test_signalModel)
add_subdirectory(test_source_estimate_io)
add_subdirectory(test_source_estimate_types)
add_subdirectory(test_source_morph)
add_subdirectory(test_source_streaming)
add_subdirectory(test_source_token)
add_subdirectory(test_spectral_connectivity)
add_subdirectory(test_stats_cluster_permutation_test)
add_subdirectory(test_stats_covariance_estimation)
add_subdirectory(test_stats_covariance_estimator)
add_subdirectory(test_surface_checks)
add_subdirectory(test_surface_laplacian)
add_subdirectory(test_tf_mxne)
add_subdirectory(test_tool_check_eeg_locations)
add_subdirectory(test_tool_compute_pipeline)
add_subdirectory(test_tool_conversion_extended)
add_subdirectory(test_tool_conversion_functions)
add_subdirectory(test_tool_data_pipeline)
add_subdirectory(test_tool_exit_codes)
add_subdirectory(test_tool_forward_generation)
add_subdirectory(test_tool_forward_surface)
add_subdirectory(test_tool_info_helpers)
add_subdirectory(test_tool_inverse_computation)
add_subdirectory(test_tool_inverse_estimates)
add_subdirectory(test_tool_inverse_operator)
add_subdirectory(test_tool_list_source_space)
add_subdirectory(test_tool_preproc_helpers)
add_subdirectory(test_tool_preprocessing)
add_subdirectory(test_tool_screenshot_regression)
add_subdirectory(test_tool_show_fiff)
add_subdirectory(test_tool_surface_math)
add_subdirectory(test_viz_brain_scene_integration)
add_subdirectory(test_viz_colormap_python)
add_subdirectory(test_viz_render)

# The tests of optional tools, without Qt as well
if(BUILD_MNE_WATERSHED_BEM OR BUILD_MNE_FLASH_BEM)
  add_subdirectory(common/freesurfer_stub)
endif()
if(BUILD_MNE_WATERSHED_BEM)
  add_subdirectory(test_mne_watershed_bem)
endif()
if(BUILD_MNE_FLASH_BEM)
  add_subdirectory(test_mne_flash_bem)
endif()
if(TARGET mne_rt_server)
  add_subdirectory(test_rt_server_fiff_replay)
endif()

# The tests below are QtTest programs. Without Qt, the Qt-free examples registered as tests in
# src/examples and test_tool_smoke cover the libraries and the tools.
if(NOT MNE_BUILD_QT)
  return()
endif()



add_subdirectory(test_viz_brain_view)
add_subdirectory(test_viz_trace_view)
add_subdirectory(test_viz_trace_browser)
add_subdirectory(test_viz_trace_buffer)
add_subdirectory(test_viz_charts)
add_subdirectory(test_viz_raw_stream_browser)
add_subdirectory(test_viz_gpu_frame)
add_subdirectory(test_viz_settings_form)
add_subdirectory(test_viz_figure_view)
add_subdirectory(test_viz_topomap_python)
add_subdirectory(test_viz_form_view)
add_subdirectory(test_viz_workbench)
add_subdirectory(test_viz_fonts)
add_subdirectory(test_viz_viewmodels)




# New comprehensive coverage tests
add_subdirectory(test_viz_qt_viewers2)
add_subdirectory(test_viz_qt_render_surface_view)
add_subdirectory(test_viz_qt_headless)

# DSP preprocessing gap closures (ICA, IIR, SSS/tSSS, artifact detection, FIR façade)
add_subdirectory(test_dsp_universal_brain_preprocessor)
add_subdirectory(test_dsp_universal_brain_python)
add_subdirectory(test_ml_ubm_encoder)
add_subdirectory(test_ml_ubm_encoder_python)
add_subdirectory(test_dsp_display_preprocessing)

# Coverage boost tests

# Data-driven coverage tests

# Library-level coverage tests (consolidated from boost + coverage tests)

# Communication library tests

# Utils, disp, and mne_viz_qt coverage tests
add_subdirectory(test_viz_viewstate)
add_subdirectory(test_viz_qt_brainsurface)

# v2.1.0 coverage gap-closing tests
# Where the dSPM estimate of the auditory response peaks, unclustered and clustered, against MNE-Python
# The whitening of the forward solution and the data before RAP-MUSIC

# Coverage boost tests (targeting 70% per-library)

# App/tool coverage tests (targeting 80-90% for tools)

# Library coverage enhancement tests (targeting 80-90%)

# v2.2.0 new library tests

# v2.2.0 gap-closing tests

# v2.3.0 DSP preprocessing tests

# v2.2.0 cross-validation tests (MNE-CPP vs MNE-Python)

# v2.3.0 inverse/beamformer convenience tests

# v2.3.0 Maxwell bad channels + simulation tests

# v2.3.0 Standard montages + source morph tests

# v2.3.0 Fine calibration + Maxwell movement compensation tests

# v2.3.0 TF-MxNE, source estimate I/O, report tests

# Surface Laplacian, resolution matrix, label time course

# TRAP-MUSIC, epochs convenience, label operations

# Picard ICA, ICA labeling, source estimate types, AEC connectivity

# ml/decoding tests (CSP, SPoC, SSD)

# Reference outputs of the 2.x processing plugins for the engine nodes (T4.2), captured before the plugins were removed (T4.6)
# Project-resume layout bytes and the SSP/bad-channel FIFF replay round trip
add_subdirectory(test_project_resume_layout)

