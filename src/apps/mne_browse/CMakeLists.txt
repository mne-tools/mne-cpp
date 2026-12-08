# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_browse LANGUAGES CXX)

# Handle qt uic, moc, rrc automatically
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(QT_REQUIRED_COMPONENTS Core Widgets)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

set(APP_CORE_SOURCES
    Views/rawview.cpp
    Utils/datamarker.cpp
    Utils/rawsettings.cpp
    Utils/sessionfilter.cpp
    Utils/filteroperator.cpp
    Utils/filterplotscene.cpp
    Utils/butterflyscene.cpp
    Utils/layoutscene.cpp
    Utils/butterflysceneitem.cpp
    Models/averagesets.cpp
    Models/channeltablemodel.cpp
    Models/rawmodel.cpp
    Models/eventmodel.cpp
    Models/annotationmodel.cpp
    Models/epochreview.cpp
    Models/virtualchannelmodel.cpp
    Models/fiffblockreader.cpp
    Delegates/averagedelegate.cpp
    Delegates/rawdelegate.cpp
    Delegates/eventdelegate.cpp
    Windows/mainwindow.cpp
    Windows/filterwindow.cpp
    Windows/eventwindow.cpp
    Windows/annotationwindow.cpp
    Windows/covariancewindow.cpp
    Windows/icawindow.cpp
    Windows/epochwindow.cpp
    Windows/virtualchannelwindow.cpp
    Windows/datawindow.cpp
    Windows/aboutwindow.cpp
    Windows/informationwindow.cpp
    Windows/averagewindow.cpp
    Windows/scalewindow.cpp
    Windows/chinfowindow.cpp
    Utils/datapackage.cpp
    Windows/noisereductionwindow.cpp
)

set(HEADERS
    Views/rawview.h
    Utils/datamarker.h
    Utils/rawsettings.h
    Utils/sessionfilter.h
    Utils/filteroperator.h
    Utils/types.h
    Utils/info.h
    Utils/filterplotscene.h
    Utils/butterflyscene.h
    Utils/layoutscene.h
    Utils/butterflysceneitem.h
    Models/averagesets.h
    Models/channeltablemodel.h
    Models/rawmodel.h
    Models/eventmodel.h
    Models/annotationmodel.h
    Models/epochreview.h
    Models/virtualchannelmodel.h
    Models/fiffblockreader.h
    Delegates/averagedelegate.h
    Delegates/rawdelegate.h
    Delegates/eventdelegate.h
    Windows/mainwindow.h
    Windows/filterwindow.h
    Windows/eventwindow.h
    Windows/annotationwindow.h
    Windows/covariancewindow.h
    Windows/icawindow.h
    Windows/epochwindow.h
    Windows/virtualchannelwindow.h
    Windows/datawindow.h
    Windows/aboutwindow.h
    Windows/informationwindow.h
    Windows/averagewindow.h
    Windows/scalewindow.h
    Windows/chinfowindow.h
    Windows/noisereductionwindow.h
    Utils/datapackage.h
)

set(FORMS
    Windows/eventwindowdock.ui
    Windows/datawindowdock.ui
    Windows/mainwindow.ui
    Windows/aboutwindow.ui
    Windows/informationwindow.ui
    Windows/averagewindow.ui
    Windows/scalewindow.ui
    Windows/chinfowindow.ui
    Windows/filterwindowdock.ui
    Windows/noisereductionwindow.ui
)

set(RESOURCES
    mne_browse.qrc
    Resources/Images/ApplicationIcons/mne_browse.icns
)

set_source_files_properties(Resources/Images/ApplicationIcons/mne_browse.icns PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources)

if(APPLE)
    set(RESOURCE_GROUPS
        selectionGroups
        2DLayouts
        default_filters
        hpiAlignment
        sensorSurfaces
        coilDefinitions
        3DLayouts
    )

    foreach(GROUP ${RESOURCE_GROUPS})
        file(GLOB GROUP_FILES "${PROJECT_RESOURCES_DIR}/general/${GROUP}/*")
        set_source_files_properties(${GROUP_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION "MacOS/../resources/general/${GROUP}")
        list(APPEND SOURCES ${GROUP_FILES})
    endforeach()
endif()

set(QT_REQUIRED_COMPONENT_LIBS ${QT_REQUIRED_COMPONENTS})
list(TRANSFORM QT_REQUIRED_COMPONENT_LIBS PREPEND "Qt${QT_VERSION_MAJOR}::")

set(MNE_LIBS_REQUIRED
    mne_channels
    mne_base
    mne_math
    mne_fs
    mne_io
    mne_mna
    mne_fwd
    mne_inv
    mne_viz_qt
    mne_dsp
)

add_library(mne_browse_app_core STATIC ${APP_CORE_SOURCES} ${HEADERS} ${FORMS})
target_include_directories(mne_browse_app_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/mne_browse_app_core_autogen/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/mne_browse_app_core_autogen/include_$<CONFIG>>
)
target_link_libraries(mne_browse_app_core PUBLIC
    ${QT_REQUIRED_COMPONENT_LIBS}
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
  qt_add_executable(${PROJECT_NAME} MANUAL_FINALIZATION main.cpp ${RESOURCES})
else()
  add_executable(${PROJECT_NAME} main.cpp ${RESOURCES})
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE mne_browse_app_core)

set_target_properties(${PROJECT_NAME} PROPERTIES
  MACOSX_BUNDLE_GUI_IDENTIFIER org.mne-cpp.mne_browse
  MACOSX_BUNDLE ${BUILD_MAC_APP_BUNDLE}
  MACOSX_BUNDLE_ICON_FILE mne_browse.icns
  WIN32_EXECUTABLE TRUE
)

# Install
install(
  TARGETS ${PROJECT_NAME}
  BUNDLE DESTINATION . COMPONENT applications
  RUNTIME DESTINATION bin COMPONENT applications
  LIBRARY DESTINATION lib COMPONENT applications
)

if(QT_VERSION_MAJOR EQUAL 6)
  qt_finalize_executable(${PROJECT_NAME})
endif()

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(mne_browse_app_core PRIVATE STATICBUILD)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
