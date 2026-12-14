# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# MNE-CPP's Qt-free libraries as SDK profiles (scripts/packaging/sdk_profiles.json): the port builds the libraries
# and installs the profile of each requested feature (core always) with scripts/packaging/install_sdk_profile.cmake.
#
# The source is the release tag v${VERSION}, whose SHA512 scripts/packaging/update_package_hashes.py writes once the
# tag exists. MNE_CPP_SOURCE_DIR (passed through with VCPKG_KEEP_ENV_VARS=MNE_CPP_SOURCE_DIR) builds a local checkout
# instead, as the SDK packages jobs of the Release Candidate (_reusable-sdk-packages.yml) do to test the port before a
# release.

if(DEFINED ENV{MNE_CPP_SOURCE_DIR})
    file(TO_CMAKE_PATH "$ENV{MNE_CPP_SOURCE_DIR}" SOURCE_PATH)
    message(STATUS "Building MNE-CPP from the local checkout ${SOURCE_PATH}")
else()
    vcpkg_from_github(
        OUT_SOURCE_PATH SOURCE_PATH
        REPO mne-tools/mne-cpp
        REF "v${VERSION}"
        SHA512 0
        HEAD_REF main
    )
endif()

set(profiles core)
foreach(profile IN ITEMS acquisition neuro signal full)
    if(profile IN_LIST FEATURES)
        list(APPEND profiles ${profile})
    endif()
endforeach()

if(VCPKG_LIBRARY_LINKAGE STREQUAL "static")
    set(shared OFF)
else()
    set(shared ON)
endif()

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DBUILD_SHARED_LIBS=${shared}
        -DMNE_BUILD_QT=OFF
        -DBUILD_APPLICATIONS=OFF
        -DBUILD_EXAMPLES=OFF
        -DBUILD_TESTS=OFF
        -DBUILD_VIZ_SDL=OFF
        -DUSE_ONNXRUNTIME=OFF
        -DMNE_CPP_INSTALL_EIGEN=OFF
        -DMNE_DEAD_CODE_ELIMINATION=OFF
    # Build outputs default to <source>/out/<build type>, which a local checkout shares with its own builds
    OPTIONS_RELEASE
        "-DBINARY_OUTPUT_DIRECTORY=${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-rel/out"
    OPTIONS_DEBUG
        "-DBINARY_OUTPUT_DIRECTORY=${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-dbg/out"
)
vcpkg_cmake_build()

# install_sdk_profile.cmake comes with the source; one call per profile and configuration
set(configurations "")
if(NOT DEFINED VCPKG_BUILD_TYPE OR VCPKG_BUILD_TYPE STREQUAL "release")
    list(APPEND configurations "rel;${CURRENT_PACKAGES_DIR}")
endif()
if(NOT DEFINED VCPKG_BUILD_TYPE OR VCPKG_BUILD_TYPE STREQUAL "debug")
    list(APPEND configurations "dbg;${CURRENT_PACKAGES_DIR}/debug")
endif()
list(LENGTH configurations count)
math(EXPR last "${count} - 1")
foreach(index RANGE 0 ${last} 2)
    math(EXPR prefix_index "${index} + 1")
    list(GET configurations ${index} suffix)
    list(GET configurations ${prefix_index} prefix)
    foreach(profile IN LISTS profiles)
        vcpkg_execute_required_process(
            COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-${suffix}"
                    "-DPREFIX=${prefix}" "-DPROFILE=${profile}"
                    -P "${SOURCE_PATH}/scripts/packaging/install_sdk_profile.cmake"
            WORKING_DIRECTORY "${CURRENT_BUILDTREES_DIR}"
            LOGNAME "install-${profile}-${suffix}"
        )
    endforeach()
endforeach()

vcpkg_cmake_config_fixup(PACKAGE_NAME mne-cpp CONFIG_PATH lib/cmake/MNE-CPP)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
if(VCPKG_LIBRARY_LINKAGE STREQUAL "static")
    file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/bin" "${CURRENT_PACKAGES_DIR}/debug/bin")
endif()

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
