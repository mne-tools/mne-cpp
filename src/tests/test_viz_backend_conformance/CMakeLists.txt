# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(test_viz_backend_conformance LANGUAGES CXX)

# Every shader of mne_viz draws the same with the software renderer and with each GPU backend of this build: SDL GPU
# (mne_viz_sdl: Metal, Direct3D 12, Vulkan where a device exists) and QRhi offscreen (mne_viz_qt: Metal on macOS).
# A backend that is not built contributes an empty source instead of its renderers, so the test runs in the Qt-free
# build as well
set(SOURCES test_viz_backend_conformance.cpp)
set(LIBS mne_viz mne_base)

if(TARGET mne_viz_sdl)
    list(APPEND SOURCES conformance_sdl.cpp)
    list(APPEND LIBS mne_viz_sdl)
else()
    list(APPEND SOURCES conformance_sdl_none.cpp)
endif()

if(TARGET mne_viz_qt)
    # QRhi lives in GuiPrivate; the qsb shaders are resources of mne_viz_qt
    set(QT_NO_PRIVATE_MODULE_WARNING ON)
    find_package(QT NAMES Qt6 REQUIRED COMPONENTS Core Gui)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui GuiPrivate)
    list(APPEND SOURCES conformance_qt.cpp)
    list(APPEND LIBS mne_viz_qt Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::GuiPrivate)
else()
    list(APPEND SOURCES conformance_qt_none.cpp)
endif()

# --bench runs the Qt vs SDL3 benchmark (D65) on the scenes of MNE Analyze, the trace view and the plot widgets
if(TARGET mne_analyze_app)
    list(APPEND SOURCES backend_bench.h backend_bench.cpp)
    list(APPEND LIBS mne_analyze_app)
else()
    list(APPEND SOURCES backend_bench.h backend_bench_none.cpp)
endif()

add_executable(${PROJECT_NAME} ${SOURCES})
target_link_libraries(${PROJECT_NAME} PRIVATE ${LIBS})

set_target_properties(${PROJECT_NAME} PROPERTIES
  WIN32_EXECUTABLE FALSE
  MACOSX_BUNDLE FALSE
)

enable_testing()
# The GPU devices need the platform's video driver (no SDL dummy driver); without one the software renderer is
# compared with nothing but the resources of the two shader compilers
mne_add_test(${PROJECT_NAME}
    ENVIRONMENT QT_QPA_PLATFORM=offscreen
    LABELS integration
    TIMEOUT 300)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

# The benchmark on a few small frames, so that it keeps working; it skips itself without a GPU renderer
mne_add_test(${PROJECT_NAME}_bench
    COMMAND $<TARGET_FILE:${PROJECT_NAME}> --bench --frames 3 --warmup 1 --width 320 --height 200 --ratio 1
            --out ${CMAKE_CURRENT_BINARY_DIR}/backend_bench.json
    ENVIRONMENT QT_QPA_PLATFORM=offscreen
    LABELS integration
    TIMEOUT 900
    REQUIRES_TARGETS mne_analyze_app
    REQUIRES_DATA
        MNE-sample-data/MEG/sample/sample_audvis_raw.fif
        MNE-sample-data/MEG/sample/sample_audvis-ave.fif
        MNE-sample-data/subjects/sample/mri/T1.mgz)
