# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#[=======================================================================[.rst:
MneTesting
----------

Registers MNE-CPP tests with CTest so that every test states what it is, how
long it may run, and what it needs.

.. command:: mne_add_test

  ::

    mne_add_test(<name>
                 LABELS <label>...
                 TIMEOUT <seconds>
                 [COMMAND <command> [<arg>...]]
                 [WORKING_DIRECTORY <dir>]
                 [ENVIRONMENT <VAR=value>...]
                 [REQUIRES_DATA <path>...]
                 [REQUIRES_TARGETS <target>...]
                 [PLATFORMS <Linux|Darwin|Windows>... SKIP_REASON <text>])

  ``LABELS`` and ``TIMEOUT`` are mandatory. The label vocabulary and the timeout
  band are read from ``scripts/quality/test_inventory_policy.json``, the same file
  ``scripts/quality/validate_test_inventory.py`` enforces.

  Without ``COMMAND`` the test runs the executable target ``<name>`` exactly as
  a bare ``add_test(NAME <name> COMMAND <name>)`` would; the target's name and
  output location are not touched. The executable gets line-buffered stdout
  (``src/tests/common/line_buffered_output.cpp``, unbuffered on Windows), so the
  output of a test ended at its timeout shows how far it got; so does a test
  executable (``test_*``) that ``COMMAND $<TARGET_FILE:...>`` runs with arguments.
  Tests with matching compiler settings reuse a test-only object. Examples,
  standalone registrations and tests with special flags keep a private copy.

  Tests labelled ``gui`` run on the ``offscreen`` Qt platform unless
  ``ENVIRONMENT`` sets ``QT_QPA_PLATFORM`` itself. Every test gets a settings
  folder of its own (``MNE_CPP_SETTINGS_DIR``) and no update check at startup
  (``MNE_CPP_UPDATE_CHECK=0``) unless ``ENVIRONMENT`` sets them. ``MNE_TEST_TIMEOUT``
  tells the test its ``TIMEOUT``, from which its long waits derive their deadline
  (``mne::test::deadline()`` of ``src/tests/common/test_deadline.h``).

  ``REQUIRES_DATA`` paths are relative to ``MNE_TEST_DATA_DIR`` (default:
  ``resources/data``). They become ``REQUIRED_FILES``, so a missing file makes
  CTest report the test as not run, and the ``requires-data`` label is added.

  When ``REQUIRES_TARGETS`` names a target this configuration does not build,
  or ``PLATFORMS`` excludes the current platform, a placeholder test with the
  same name is registered and reported as *skipped* with the reason. The test
  stays visible in CTest and JUnit instead of disappearing. The caller's
  ``MNE_TEST_SKIPPED`` is set accordingly, so a leaf can register first and
  only then ``return()`` before building against targets that do not exist.

  Every test carries ``MNE_TEST_HELPER`` plus ``MNE_REQUIRES_DATA``,
  ``MNE_REQUIRES_TARGETS``, ``MNE_PLATFORMS`` and ``MNE_SKIP_REASON`` where set,
  all visible in ``ctest --show-only=json-v1``.
#]=======================================================================]

include_guard(GLOBAL)

if(CMAKE_VERSION VERSION_LESS 3.19)
    message(FATAL_ERROR "MneTesting.cmake needs CMake 3.19 or newer for string(JSON).")
endif()

get_filename_component(_mne_testing_repo_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_mne_testing_policy_file "${_mne_testing_repo_root}/scripts/quality/test_inventory_policy.json")

file(READ "${_mne_testing_policy_file}" _mne_testing_policy)
string(JSON _mne_testing_label_count ERROR_VARIABLE _mne_testing_json_error
       LENGTH "${_mne_testing_policy}" allowed_labels)
if(_mne_testing_json_error)
    message(FATAL_ERROR "${_mne_testing_policy_file}: cannot read 'allowed_labels': ${_mne_testing_json_error}")
endif()
set(_mne_testing_allowed_labels "")
math(EXPR _mne_testing_last_label "${_mne_testing_label_count} - 1")
foreach(_mne_testing_index RANGE ${_mne_testing_last_label})
    string(JSON _mne_testing_label GET "${_mne_testing_policy}" allowed_labels ${_mne_testing_index})
    list(APPEND _mne_testing_allowed_labels "${_mne_testing_label}")
endforeach()
string(JSON _mne_testing_timeout_min GET "${_mne_testing_policy}" timeout_seconds min)
string(JSON _mne_testing_timeout_max GET "${_mne_testing_policy}" timeout_seconds max)

set_property(GLOBAL PROPERTY MNE_TESTING_ALLOWED_LABELS "${_mne_testing_allowed_labels}")
set_property(GLOBAL PROPERTY MNE_TESTING_TIMEOUT_MIN "${_mne_testing_timeout_min}")
set_property(GLOBAL PROPERTY MNE_TESTING_TIMEOUT_MAX "${_mne_testing_timeout_max}")
set_property(GLOBAL PROPERTY MNE_TESTING_DEFAULT_DATA_DIR "${_mne_testing_repo_root}/resources/data")
set_property(GLOBAL PROPERTY MNE_TESTING_LINE_BUFFERED_OUTPUT "${_mne_testing_repo_root}/src/tests/common/line_buffered_output.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_mne_testing_policy_file}")

# An empty submodule directory makes every test that looks for data skip without a word. A link to a
# local clone is replaced by such a directory on 'git reset --hard' unless it is marked skip-worktree.
set(_mne_testing_data_probe "${_mne_testing_repo_root}/resources/data/mne-cpp-test-data")
if(IS_DIRECTORY "${_mne_testing_data_probe}" AND NOT EXISTS "${_mne_testing_data_probe}/MEG/sample")
    message(WARNING "resources/data/mne-cpp-test-data holds no test data, so the tests that need it will skip. "
                    "Run 'python3 scripts/data/link_test_data.py' (link a local clone) or "
                    "'git submodule update --init resources/data/mne-cpp-test-data'.")
endif()

function(mne_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg
        ""
        "TIMEOUT;WORKING_DIRECTORY;SKIP_REASON"
        "LABELS;COMMAND;ENVIRONMENT;REQUIRES_DATA;REQUIRES_TARGETS;PLATFORMS")

    set(where "mne_add_test(${name})")
    get_property(allowed_labels GLOBAL PROPERTY MNE_TESTING_ALLOWED_LABELS)
    get_property(timeout_min GLOBAL PROPERTY MNE_TESTING_TIMEOUT_MIN)
    get_property(timeout_max GLOBAL PROPERTY MNE_TESTING_TIMEOUT_MAX)
    string(REPLACE ";" ", " allowed_text "${allowed_labels}")

    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "${where}: unexpected argument(s): ${arg_UNPARSED_ARGUMENTS}")
    endif()
    if(arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "${where}: keyword(s) given without a value: ${arg_KEYWORDS_MISSING_VALUES}")
    endif()

    if(NOT arg_LABELS)
        message(FATAL_ERROR "${where}: LABELS is required. Allowed labels: ${allowed_text}.")
    endif()
    foreach(label IN LISTS arg_LABELS)
        if(NOT label IN_LIST allowed_labels)
            message(FATAL_ERROR "${where}: unknown label '${label}'. Allowed labels: ${allowed_text}.")
        endif()
    endforeach()

    if(NOT DEFINED arg_TIMEOUT)
        message(FATAL_ERROR "${where}: TIMEOUT is required, in whole seconds from ${timeout_min} to ${timeout_max}.")
    endif()
    if(NOT arg_TIMEOUT MATCHES "^[0-9]+$")
        message(FATAL_ERROR "${where}: TIMEOUT '${arg_TIMEOUT}' is not a whole number of seconds.")
    endif()
    if(arg_TIMEOUT LESS timeout_min OR arg_TIMEOUT GREATER timeout_max)
        message(FATAL_ERROR "${where}: TIMEOUT ${arg_TIMEOUT} is outside ${timeout_min}..${timeout_max} seconds.")
    endif()

    set(labels ${arg_LABELS})
    set(required_files "")
    if(arg_REQUIRES_DATA)
        if(DEFINED MNE_TEST_DATA_DIR)
            set(data_dir "${MNE_TEST_DATA_DIR}")
        else()
            get_property(data_dir GLOBAL PROPERTY MNE_TESTING_DEFAULT_DATA_DIR)
        endif()
        foreach(data_path IN LISTS arg_REQUIRES_DATA)
            if(IS_ABSOLUTE "${data_path}" OR data_path MATCHES "(^|[/\\\\])\\.\\.([/\\\\]|$)")
                message(FATAL_ERROR "${where}: REQUIRES_DATA '${data_path}' must be a relative path inside ${data_dir}.")
            endif()
            list(APPEND required_files "${data_dir}/${data_path}")
        endforeach()
        list(APPEND labels requires-data)
    endif()
    list(REMOVE_DUPLICATES labels)

    set(known_platforms Linux Darwin Windows)
    foreach(platform IN LISTS arg_PLATFORMS)
        if(NOT platform IN_LIST known_platforms)
            message(FATAL_ERROR "${where}: unknown platform '${platform}'. Use Linux, Darwin, or Windows.")
        endif()
    endforeach()
    if(arg_PLATFORMS AND NOT arg_SKIP_REASON)
        message(FATAL_ERROR "${where}: PLATFORMS needs a SKIP_REASON saying why other platforms cannot run it.")
    endif()
    if(arg_SKIP_REASON AND NOT arg_PLATFORMS)
        message(FATAL_ERROR "${where}: SKIP_REASON is only meaningful together with PLATFORMS.")
    endif()

    set(skip_reasons "")
    if(arg_PLATFORMS AND NOT CMAKE_SYSTEM_NAME IN_LIST arg_PLATFORMS)
        string(REPLACE ";" ", " platform_text "${arg_PLATFORMS}")
        list(APPEND skip_reasons "runs only on ${platform_text}: ${arg_SKIP_REASON}")
    endif()
    set(missing_targets "")
    foreach(target IN LISTS arg_REQUIRES_TARGETS)
        if(NOT TARGET ${target})
            list(APPEND missing_targets ${target})
        endif()
    endforeach()
    if(missing_targets)
        string(REPLACE ";" ", " missing_text "${missing_targets}")
        list(APPEND skip_reasons "this configuration does not build ${missing_text}")
    endif()

    if(skip_reasons)
        list(JOIN skip_reasons ". " skip_reason)
        string(REPLACE ";" "," skip_reason "${skip_reason}")
        add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}" -E echo "MNE_TEST_SKIPPED: ${skip_reason}")
        set_property(TEST ${name} PROPERTY SKIP_REGULAR_EXPRESSION "MNE_TEST_SKIPPED:")
        set_property(TEST ${name} PROPERTY MNE_SKIP_REASON "${skip_reason}")
        # A skipped gui test keeps the platform of a gui test, so the inventory reads it as one that runs headless
        if("gui" IN_LIST arg_LABELS)
            set_property(TEST ${name} PROPERTY ENVIRONMENT QT_QPA_PLATFORM=offscreen)
        endif()
        set(MNE_TEST_SKIPPED TRUE PARENT_SCOPE)
    else()
        if(arg_COMMAND)
            set(command ${arg_COMMAND})
            # A test executable that runs with arguments (one CTest per function or part) prints line by line as well
            list(GET arg_COMMAND 0 program)
            if(program MATCHES "^\\$<TARGET_FILE:(test_[A-Za-z0-9_]+)>$")
                cmake_language(EVAL CODE
                    "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _mne_testing_line_buffered [[${CMAKE_MATCH_1}]])")
            endif()
        else()
            set(command ${name})
            # The executable is usually created after registration, so check it once every target exists.
            # EVAL bakes in the name: DEFER CALL would expand variables only when it runs.
            cmake_language(EVAL CODE
                "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _mne_testing_check_executable [[${name}]])")
        endif()
        add_test(NAME ${name} COMMAND ${command})
        set(MNE_TEST_SKIPPED FALSE PARENT_SCOPE)
        if(arg_WORKING_DIRECTORY)
            set_property(TEST ${name} PROPERTY WORKING_DIRECTORY "${arg_WORKING_DIRECTORY}")
        endif()
        # A gui test must not depend on a desktop session; an explicit platform still wins.
        set(environment ${arg_ENVIRONMENT})
        if("gui" IN_LIST arg_LABELS AND NOT environment MATCHES "QT_QPA_PLATFORM=")
            list(APPEND environment QT_QPA_PLATFORM=offscreen)
        endif()
        # Settings, recent files and the instance files of applications with a control channel go to a folder of
        # the test's own, so a test neither reads nor changes the user's and parallel tests do not find each other's
        # applications (mne_mcp connects to every instance file it finds)
        if(NOT environment MATCHES "MNE_CPP_SETTINGS_DIR=")
            list(APPEND environment "MNE_CPP_SETTINGS_DIR=${CMAKE_BINARY_DIR}/test-settings/${name}")
        endif()
        # An application window checks for updates at startup; a test never reads the network for it
        if(NOT environment MATCHES "MNE_CPP_UPDATE_CHECK=")
            list(APPEND environment "MNE_CPP_UPDATE_CHECK=0")
        endif()
        # Nor does a test open the web browser (app.help)
        if(NOT environment MATCHES "MNE_CPP_OPEN_URLS=")
            list(APPEND environment "MNE_CPP_OPEN_URLS=0")
        endif()
        # The test's long waits end before its time limit, so it reports what it waited for (mne::test::deadline())
        if(NOT environment MATCHES "MNE_TEST_TIMEOUT=")
            list(APPEND environment "MNE_TEST_TIMEOUT=${arg_TIMEOUT}")
        endif()
        if(environment)
            set_property(TEST ${name} PROPERTY ENVIRONMENT ${environment})
        endif()
        if(required_files)
            set_property(TEST ${name} PROPERTY REQUIRED_FILES ${required_files})
        endif()
    endif()

    set_property(TEST ${name} PROPERTY LABELS ${labels})
    set_property(TEST ${name} PROPERTY TIMEOUT ${arg_TIMEOUT})
    set_property(TEST ${name} PROPERTY MNE_TEST_HELPER mne_add_test)
    if(arg_REQUIRES_DATA)
        set_property(TEST ${name} PROPERTY MNE_REQUIRES_DATA ${arg_REQUIRES_DATA})
    endif()
    if(arg_REQUIRES_TARGETS)
        set_property(TEST ${name} PROPERTY MNE_REQUIRES_TARGETS ${arg_REQUIRES_TARGETS})
    endif()
    if(arg_PLATFORMS)
        set_property(TEST ${name} PROPERTY MNE_PLATFORMS ${arg_PLATFORMS})
    endif()
endfunction()

function(_mne_testing_check_executable name)
    if(NOT TARGET ${name})
        message(FATAL_ERROR "mne_add_test(${name}): no executable target named '${name}' was created. "
                            "Create it, pass COMMAND, or declare REQUIRES_TARGETS.")
    endif()
    get_target_property(target_type ${name} TYPE)
    if(NOT target_type STREQUAL "EXECUTABLE")
        message(FATAL_ERROR "mne_add_test(${name}): target '${name}' is a ${target_type}, not an executable.")
    endif()
    _mne_testing_line_buffered(${name})
endfunction()

function(_mne_testing_line_buffered name)
    # One initializer per executable, however many CTest registrations run it.
    if(NOT TARGET ${name})
        return()
    endif()
    get_target_property(buffered ${name} MNE_LINE_BUFFERED_OUTPUT)
    if(buffered)
        return()
    endif()
    _mne_testing_stdout_source(${name} source)
    target_sources(${name} PRIVATE "${source}")
    set_target_properties(${name} PROPERTIES MNE_LINE_BUFFERED_OUTPUT TRUE)
endfunction()

function(_mne_testing_stdout_source name out)
    get_property(source GLOBAL PROPERTY MNE_TESTING_LINE_BUFFERED_OUTPUT)
    set(${out} "${source}" PARENT_SCOPE)
    if(NOT TARGET mne_test_stdout OR NOT name MATCHES "^test_")
        return()
    endif()

    # Keep the original private compile for a different language mode, PCH, runtime or platform.
    foreach(prop CXX_STANDARD CXX_STANDARD_REQUIRED CXX_EXTENSIONS COMPILE_FEATURES COMPILE_FLAGS COMPILE_OPTIONS
                 PRECOMPILE_HEADERS PRECOMPILE_HEADERS_REUSE_FROM MSVC_RUNTIME_LIBRARY OSX_ARCHITECTURES
                 POSITION_INDEPENDENT_CODE INTERPROCEDURAL_OPTIMIZATION)
        get_property(actual TARGET ${name} PROPERTY ${prop})
        get_property(common TARGET mne_test_stdout PROPERTY ${prop})
        if(NOT "${actual}" STREQUAL "${common}")
            return()
        endif()
    endforeach()
    get_property(test_dir TARGET ${name} PROPERTY SOURCE_DIR)
    get_property(common_dir TARGET mne_test_stdout PROPERTY SOURCE_DIR)
    foreach(config "" ${CMAKE_BUILD_TYPE} ${CMAKE_CONFIGURATION_TYPES})
        string(TOUPPER "${config}" suffix)
        if(suffix)
            set(suffix "_${suffix}")
        endif()
        get_directory_property(actual DIRECTORY "${test_dir}" DEFINITION CMAKE_CXX_FLAGS${suffix})
        get_directory_property(common DIRECTORY "${common_dir}" DEFINITION CMAKE_CXX_FLAGS${suffix})
        if(NOT "${actual}" STREQUAL "${common}")
            return()
        endif()
    endforeach()

    # Many tests repeat STATICBUILD ahead of the directory definitions. CMake emits it only once.
    get_property(local TARGET ${name} PROPERTY COMPILE_DEFINITIONS)
    get_property(definitions DIRECTORY "${common_dir}" PROPERTY COMPILE_DEFINITIONS)
    set(common "$<TARGET_PROPERTY:mne_test_stdout,COMPILE_DEFINITIONS>")
    if(local STREQUAL "STATICBUILD" AND "STATICBUILD" IN_LIST definitions)
        set(common "STATICBUILD;${common}")
    elseif(local)
        return()
    endif()

    # Check inherited definitions and options at generation time, including usage requirements of linked targets.
    # Only <cstdio> is included. Inject the object directly so the linker cannot omit the unreferenced initializer.
    set(actual "$<TARGET_PROPERTY:${name},COMPILE_DEFINITIONS>")
    set(same_definitions "$<STREQUAL:$<REMOVE_DUPLICATES:${actual}>,$<REMOVE_DUPLICATES:${common}>>")
    set(same_options "$<STREQUAL:$<TARGET_PROPERTY:${name},COMPILE_OPTIONS>,$<TARGET_PROPERTY:mne_test_stdout,COMPILE_OPTIONS>>")
    set(${out} "$<IF:$<AND:${same_definitions},${same_options}>,$<TARGET_OBJECTS:mne_test_stdout>,${source}>" PARENT_SCOPE)
endfunction()

#[=======================================================================[.rst:
.. command:: mne_test_private_sources

  ::

    mne_test_private_sources(<target> <library source>...)

  Compiles sources of a library class that the library does not export (a
  private class, as ``AES128`` of ``mne_io``) into the test ``<target>``, so the
  test can call it. With ``WITH_CODE_COV`` they get the instrumentation of
  ``src/libs``, so the lines the test runs count for the library in the coverage
  report as they would through the library itself.
#]=======================================================================]
function(mne_test_private_sources target)
    target_sources(${target} PRIVATE ${ARGN})
    if(WITH_CODE_COV)
        set_source_files_properties(${ARGN} PROPERTIES COMPILE_OPTIONS "--coverage;-O1;-g")
    endif()
endfunction()
