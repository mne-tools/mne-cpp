# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2022-2026 MNE-CPP Authors
#   Gabriel Motta <gabrielbenmotta@gmail.com>
#   Johannes Vorwerk <j.vorw01@gmail.com>
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_viz_qt is the Qt backend of mne_viz: a host (RenderSurfaceView, WorkbenchWindow, QtWorkbenchHost), the QRhi
# renderer of GPU frames and host services. Figures, forms, panels, the workbench and the 3-D brain scene are
# toolkit-free in mne_viz; the host shows them like any other client.

cmake_minimum_required(VERSION 3.14)
project(mne_viz_qt LANGUAGES CXX)

# Handle qt uic, moc, rrc automatically
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(QT_REQUIRED_COMPONENTS Core Gui Widgets)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

if(NOT (Qt6_FOUND OR QT_VERSION_MAJOR EQUAL 6))
    message(FATAL_ERROR "mne_viz_qt requires Qt 6 for QRhi rendering.")
endif()

# QRhi currently relies on Qt private headers here by design; suppress the
# upstream reminder so real project warnings stay visible in configure output.
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 REQUIRED COMPONENTS GuiPrivate ShaderTools)

set(SOURCES
    host/sceneinput.cpp
    renderer/scenepainter.cpp
    renderer/rhiframerenderer.cpp
    services/qt_tray.cpp
    services/qttheme.cpp
    host/qt_workbench_host.cpp
    host/render_surface_view.cpp
    host/workbench_window.cpp
)

set(HEADERS
    viz_qt.h
    viz_qt_global.h
    host/sceneinput.h
    renderer/scenepainter.h
    renderer/rhiframerenderer.h
    services/qt_tray.h
    services/qttheme.h
    host/qt_workbench_host.h
    host/render_surface_view.h
    host/workbench_window.h
    services/qtconversions.h
    host/qtdispatcher.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})

# ── QRhi / shader compilation ───────────────────────────────────────────────
# The GLSL (Vulkan dialect) belongs to mne_viz (viz/gpu/shaders, one source per shader id); qsb compiles it here into
# the resources that RhiFrameRenderer looks up by id. mne_viz_sdl gets the same sources precompiled without Qt
# (scripts/viz/generate_sdl_shaders.py).
set(MNE_VIZ_SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../gpu/shaders")

# The 2-D views look them up under :/disp/shaders/viewers/helpers/shaders/
qt_add_shaders(${PROJECT_NAME} "channeldata_shaders"
    BATCHABLE
    PRECOMPILE
    PREFIX "/disp/shaders/viewers/helpers/shaders"
    BASE "${MNE_VIZ_SHADER_DIR}"
    FILES
        "${MNE_VIZ_SHADER_DIR}/channeldata.vert"
        "${MNE_VIZ_SHADER_DIR}/channeldata.frag"
        "${MNE_VIZ_SHADER_DIR}/overlay.vert"
        "${MNE_VIZ_SHADER_DIR}/overlay.frag"
)

# The 3-D views look them up under :/
qt_add_shaders(${PROJECT_NAME} "brain_shaders"
    PREFIX "/"
    BASE "${MNE_VIZ_SHADER_DIR}"
    FILES
        "${MNE_VIZ_SHADER_DIR}/standard.vert"
        "${MNE_VIZ_SHADER_DIR}/standard.frag"
        "${MNE_VIZ_SHADER_DIR}/holographic.vert"
        "${MNE_VIZ_SHADER_DIR}/holographic.frag"
        "${MNE_VIZ_SHADER_DIR}/anatomical.vert"
        "${MNE_VIZ_SHADER_DIR}/anatomical.frag"
        "${MNE_VIZ_SHADER_DIR}/dipole.vert"
        "${MNE_VIZ_SHADER_DIR}/dipole.frag"
        "${MNE_VIZ_SHADER_DIR}/shownormals.vert"
        "${MNE_VIZ_SHADER_DIR}/shownormals.frag"
        "${MNE_VIZ_SHADER_DIR}/electrode.vert"
        "${MNE_VIZ_SHADER_DIR}/electrode.frag"
        "${MNE_VIZ_SHADER_DIR}/slice.vert"
        "${MNE_VIZ_SHADER_DIR}/slice.frag"
        "${MNE_VIZ_SHADER_DIR}/video_overlay.vert"
        "${MNE_VIZ_SHADER_DIR}/video_overlay.frag"
        "${MNE_VIZ_SHADER_DIR}/screen_overlay.vert"
        "${MNE_VIZ_SHADER_DIR}/screen_overlay.frag"
        "${MNE_VIZ_SHADER_DIR}/video_decal.vert"
        "${MNE_VIZ_SHADER_DIR}/video_decal.frag"
        "${MNE_VIZ_SHADER_DIR}/video_decal_depth.vert"
        "${MNE_VIZ_SHADER_DIR}/video_decal_depth.frag"
)

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../../..> $<INSTALL_INTERFACE:include>)

target_include_directories(${PROJECT_NAME} PRIVATE .)

set(QT_REQUIRED_COMPONENT_LIBS ${QT_REQUIRED_COMPONENTS})
list(TRANSFORM QT_REQUIRED_COMPONENT_LIBS PREPEND "Qt${QT_VERSION_MAJOR}::")

set(MNE_LIBS_REQUIRED
    mne_channels
    mne_base
    mne_math
    mne_io
    mne_fs
    mne_mri
    mne_fwd
    mne_inv
    mne_connectivity
    mne_engine
    mne_dsp
)

# The public headers include Qt and mne_viz, whose figures, views and view models this library shows
target_link_libraries(${PROJECT_NAME} PUBLIC ${QT_REQUIRED_COMPONENT_LIBS} mne_viz)
target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Qt6::GuiPrivate
    Eigen3::Eigen
)

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_VIZ_QT_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
  target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)

  # Qt resource targets (e.g. from qt_add_shaders) must be exported for static builds
  foreach(_idx RANGE 1 10)
      if(TARGET ${PROJECT_NAME}_resources_${_idx})
          install(TARGETS ${PROJECT_NAME}_resources_${_idx} ${MNE_CPP_EXPORT_SET}
              ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk)
      endif()
  endforeach()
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
        DESTINATION include/mne/viz/backends/qt/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
