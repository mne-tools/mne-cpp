# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) %{Year} MNE-CPP Authors
#   %{author} <%{eMail}>

cmake_minimum_required(VERSION 3.14)
project(%{ProjectName} LANGUAGES CXX)

add_executable(${PROJECT_NAME} %{CppFileName})

target_link_libraries(${PROJECT_NAME} PRIVATE
  mne_fiff
  mne_base
  mne_viz
  Eigen3::Eigen
)

install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()
