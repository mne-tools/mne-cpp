# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

cmake_minimum_required(VERSION 3.14)
project(mne_ml LANGUAGES CXX)

set(SOURCES
  backend_description.cpp
  bound_inference.cpp
  inference_tensor.cpp
  inference_backend_registry.cpp
  inference_model.cpp
  model_manifest.cpp
  model_store.cpp
  model_variant.cpp
  model_trainer.cpp
  robust_scaler.cpp
  universal_brain_encoder.cpp
  decoding/adaptive_lda_p.h
  decoding/universal_brain_probe_p.h
  decoding/universal_brain_probe.cpp
  decoding/csp.cpp
  decoding/riemannian_mdm.cpp
  decoding/spoc.cpp
  decoding/ssd.cpp
  decoding/ica_label.cpp
)

set(HEADERS
  ml.h
  ml_global.h
  ml_types.h
  backend_description.h
  bound_inference.h
  inference_tensor.h
  inference_model.h
  inference_backend_registry.h
  model_manifest.h
  model_store.h
  model_variant.h
  model_trainer.h
  robust_scaler.h
  universal_brain_encoder.h
  decoding/csp.h
  decoding/riemannian_mdm.h
  decoding/spoc.h
  decoding/ssd.h
  decoding/ica_label.h
)

add_library(${PROJECT_NAME} ${SOURCES} ${HEADERS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/MneWarnings.cmake)
mne_warn_on_narrowing(${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..> $<INSTALL_INTERFACE:include>)

set(MNE_LIBS_REQUIRED mne_base mne_math)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${MNE_LIBS_REQUIRED}
    Eigen3::Eigen)

# ModelTrainer exposes PythonRunner; WebAssembly cannot start processes
if(NOT WASM)
    target_link_libraries(${PROJECT_NAME} PUBLIC mne_pybridge)
endif()

# Inference backends are libraries of their own that register with InferenceBackendRegistry (ONNX Runtime:
# mne_ml_onnx in backends/onnx), so mne_ml and its users link no inference runtime.

target_compile_definitions(${PROJECT_NAME} PRIVATE MNE_ML_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME} ${MNE_CPP_EXPORT_SET}
    RUNTIME DESTINATION bin COMPONENT ${PROJECT_NAME}
    LIBRARY DESTINATION lib COMPONENT ${PROJECT_NAME}
    ARCHIVE DESTINATION lib COMPONENT ${PROJECT_NAME}_sdk
)

foreach(_header ${HEADERS})
    get_filename_component(_dir "${_header}" DIRECTORY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_header}"
        DESTINATION include/mne/ml/${_dir}
        COMPONENT ${PROJECT_NAME}_sdk
    )
endforeach()
