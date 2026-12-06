# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# mne_mcp: the MCP gateway (`mne mcp` once the mne dispatcher exists, T15.1). Qt-free.
cmake_minimum_required(VERSION 3.14)
project(mne_mcp LANGUAGES CXX)

add_executable(${PROJECT_NAME}
    main.cpp
    instance_hub.cpp
    instance_hub.h
    mcp_server.cpp
    mcp_server.h
    tool_catalog.cpp
    tool_catalog.h
)

target_link_libraries(${PROJECT_NAME} PRIVATE mne_engine mne_base)

set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE FALSE
    WIN32_EXECUTABLE FALSE
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE STATICBUILD)
endif()

install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin COMPONENT applications
    LIBRARY DESTINATION lib COMPONENT applications
)
