# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_io LANGUAGES CXX)

set(SOURCES
    fiff/fiff_tag.cpp
    fiff/fiff_id.cpp
    fiff/fiff_stream.cpp
    fiff/fiff_evoked_file.h
    fiff/fiff_tag_values_p.h
    fiff/fiff_annotations_json.h
    fiff/fiff_file.cpp
    fiff/fiff_dir_node.cpp
    fiff/fiff_explain.cpp
    fiff/fiff_sparse_matrix.cpp
    fiff/fiff_file_sharer.cpp
    fiff/fiff_trans_io.cpp
    fiff/fiff_dig_io.cpp
    fiff/fiff_info_io.cpp
    fiff/fiff_annotations_io.cpp
    fiff/fiff_evoked_io.cpp
    fiff/fiff_raw_directory_p.h
    fiff/fiff_raw_io.cpp
    fiff/fiff_events_io.cpp
    fiff/fiff_cov_io.cpp
    fiff/fiff_epochs_io.cpp
    fiff/fiff_raw_writer.cpp
    edf/edf_reader.cpp
    edf/edf_writer.cpp
    dicom/dicom_file.cpp
    eeglab/eeglab_reader.cpp
    annotations_crop_p.h
    channel_kinds_p.h
    hdf5/h5io.cpp
    hdf5/h5io_info.cpp
    hdf5/hdf5_datatype.cpp
    hdf5/hdf5_file.cpp
    hdf5/hdf5_format_p.h
    hdf5/hdf5_reader.cpp
    hdf5/hdf5_storage.cpp
    hdf5/hdf5_value.cpp
    hdf5/hdf5_writer.cpp
    matlab/matlab_file.cpp
    mef/aes128.cpp
    mef/aes128_p.h
    mef/mef_reader.cpp
    snirf/snirf_channels_p.h
    snirf/snirf_reader.cpp
    snirf/snirf_writer.cpp
    raw_reader.cpp
    raw_writer.cpp
    xdf/xdf_format_p.h
    xdf/xdf_reader.cpp
    xdf/xdf_writer.cpp
    direct_file.cpp
    direct_file_p.h
    raw_writer_p.h
    bci2000/bci2000_reader.cpp
    brainvision/brainvision_reader.cpp
    brainvision/brainvision_writer.cpp
    bids/bids_path.cpp
    bids/bids_tsv_file.cpp
    bids/bids_channel.cpp
    bids/bids_electrode.cpp
    bids/bids_coordinate_system.cpp
    bids/bids_event.cpp
    bids/bids_copyfiles.cpp
    bids/bids_dataset.cpp
    bids/bids_participants.cpp
    bids/bids_dataset_description.cpp
    bids/bids_epochs.cpp
    bids/bids_raw_data.cpp
)

set(HEADERS
    io.h
    io_global.h
    fiff/fiff_explain.h
    fiff/fiff_types.h
    fiff/fiff_time.h
    fiff/fiff_data_ref.h
    fiff/fiff_id.h
    fiff/fiff_constants.h
    fiff/fiff_tag.h
    fiff/fiff_dir_entry.h
    fiff/fiff_raw_dir.h
    fiff/fiff_stream.h
    fiff/fiff_file.h
    fiff/fiff_dir_node.h
    fiff/fiff_sparse_matrix.h
    fiff/fiff_file_sharer.h
    fiff/fiff_byte_swap.h
    fiff/fiff_trans_io.h
    fiff/fiff_dig_io.h
    fiff/fiff_info_io.h
    fiff/fiff_annotations_io.h
    fiff/fiff_evoked_io.h
    fiff/fiff_raw_io.h
    fiff/fiff_events_io.h
    fiff/fiff_cov_io.h
    fiff/fiff_epochs_io.h
    fiff/fiff_raw_writer.h
    raw_reader.h
    raw_writer.h
    xdf/xdf_reader.h
    xdf/xdf_writer.h
    edf/edf_reader.h
    edf/edf_writer.h
    dicom/dicom_file.h
    eeglab/eeglab_reader.h
    hdf5/h5io.h
    hdf5/h5io_info.h
    hdf5/hdf5_datatype.h
    hdf5/hdf5_file.h
    hdf5/hdf5_value.h
    hdf5/hdf5_writer.h
    matlab/matlab_file.h
    mef/mef_reader.h
    snirf/snirf_reader.h
    snirf/snirf_writer.h
    bci2000/bci2000_reader.h
    brainvision/brainvision_reader.h
    brainvision/brainvision_writer.h
    bids/bids_const.h
    bids/bids_event.h
    bids/bids_channel.h
    bids/bids_electrode.h
    bids/bids_coordinate_system.h
    bids/bids_path.h
    bids/bids_tsv_file.h
    bids/bids_copyfiles.h
    bids/bids_dataset.h
    bids/bids_participants.h
    bids/bids_dataset_description.h
    bids/bids_epochs.h
    bids/bids_raw_data.h
)

# MNE-C's tag, block, unit and channel-kind names, behind FIFFExplain, compiled in as bytes
set(FIFF_EXPLANATIONS_TXT "${CMAKE_CURRENT_SOURCE_DIR}/fiff/resources/fiff_explanations.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FIFF_EXPLANATIONS_TXT}")
file(READ "${FIFF_EXPLANATIONS_TXT}" FIFF_EXPLANATIONS_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," FIFF_EXPLANATIONS_BYTES "${FIFF_EXPLANATIONS_HEX}")
configure_file(fiff/resources/fiff_explanations.cpp.in "${CMAKE_CURRENT_BINARY_DIR}/fiff_explanations.cpp" @ONLY)
list(APPEND SOURCES "${CMAKE_CURRENT_BINARY_DIR}/fiff_explanations.cpp")

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED 
    mne_base
    mne_math
)

# The file formats read and write the data model, so their API is in the types of mne_core.
target_link_libraries(${PROJECT_NAME} PUBLIC mne_core)
target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

# The public headers return std::expected.
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_23)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_IO_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT ${PROJECT_NAME}
    LIBRARY DESTINATION lib COMPONENT ${PROJECT_NAME}
    ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk
)

# Install public headers for SDK
foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/io/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()

