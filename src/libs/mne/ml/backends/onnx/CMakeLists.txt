# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_ml_onnx is the ONNX Runtime backend of mne_ml (ONNXModel, register_onnx_backend()) and the only library
# that links ONNX Runtime. It is built only when ONNX Runtime is found (USE_ONNXRUNTIME).

cmake_minimum_required(VERSION 3.14)
project(mne_ml_onnx LANGUAGES CXX)

if(NOT TARGET onnxruntime::onnxruntime)
  message(STATUS "mne_ml_onnx: ONNX Runtime not found, the ONNX backend of mne_ml is skipped")
  return()
endif()

set(SOURCES
  onnx_backend.cpp
  onnx_model.cpp
)

set(HEADERS
  ml_onnx.h
  ml_onnx_global.h
  onnx_backend.h
  onnx_model.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../../..> $<INSTALL_INTERFACE:include>)

# ONNXModel implements InferenceModel of mne_ml; ONNX Runtime stays private behind forward declarations.
target_link_libraries(${PROJECT_NAME} PUBLIC mne_ml)
target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_base
  Eigen3::Eigen
  onnxruntime::onnxruntime)

# Code that links mne_ml_onnx (directly) may register and use the ONNX backend.
target_compile_definitions(${PROJECT_NAME} PUBLIC MNE_USE_ONNXRUNTIME)
target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ML_ONNX_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
  target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

# Copy the ONNX Runtime shared library next to mne_ml_onnx, in the build and in the installed SDK, so the runtime
# linker can find it (via RPATH on macOS/Linux, or same-directory on Windows).
get_target_property(_ort_loc onnxruntime::onnxruntime IMPORTED_LOCATION)
if(NOT _ort_loc)
  get_target_property(_ort_loc onnxruntime::onnxruntime IMPORTED_LOCATION_RELEASE)
endif()
if(_ort_loc)
  get_filename_component(_ort_dir "${_ort_loc}" DIRECTORY)
  if(WIN32)
    file(GLOB _ort_libs "${_ort_dir}/*.dll")
    set(_ort_destination bin)
  elseif(APPLE)
    file(GLOB _ort_libs "${_ort_dir}/libonnxruntime*.dylib")
    set(_ort_destination lib)
  else()
    file(GLOB _ort_libs "${_ort_dir}/libonnxruntime*.so*")
    set(_ort_destination lib)
  endif()
  foreach(_ort_lib ${_ort_libs})
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_ort_lib}" "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
      COMMENT "Copying ONNX Runtime: ${_ort_lib}")
  endforeach()
  if(_ort_libs)
    install(FILES ${_ort_libs} DESTINATION ${_ort_destination} COMPONENT runtime)
  endif()
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
  RUNTIME DESTINATION bin COMPONENT runtime
  LIBRARY DESTINATION lib COMPONENT runtime
  ARCHIVE DESTINATION lib COMPONENT sdk
)

foreach(_header ${HEADERS})
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
    DESTINATION include/mne/ml/backends/onnx
    COMPONENT sdk
  )
endforeach()
