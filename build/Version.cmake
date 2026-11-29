# Program version.
#
# From the nearest "vMAJOR.MINOR.PATCH" git tag, in the form git describe gives
# ("MAJOR.MINOR.PATCH-COMMITS-gHASH", with "-dirty" when the tree has changes), when there is
# such a tag and the tagged commit has a VERSION file (tags from before this project's own
# history are ignored). Otherwise from the VERSION file in the source tree, so a source zip
# without git builds with the right number too.
#
# Sets LIGHTSWITCH_VERSION, LIGHTSWITCH_VERSION_MAJOR, _MINOR, _PATCH and _COMMITS.

set(LIGHTSWITCH_VERSION "")

find_package(Git QUIET)
if(GIT_EXECUTABLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --tags --long --match "v[0-9]*" --dirty
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    OUTPUT_VARIABLE described
                    RESULT_VARIABLE describe_result
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET)
    if(describe_result EQUAL 0 AND described MATCHES "^(v[0-9]+\\.[0-9]+\\.[0-9]+)-[0-9]+-")
        set(tag "${CMAKE_MATCH_1}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" cat-file -e "${tag}:VERSION"
                        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                        RESULT_VARIABLE tag_has_version_file
                        OUTPUT_QUIET ERROR_QUIET)
        if(tag_has_version_file EQUAL 0)
            string(REGEX REPLACE "^v" "" LIGHTSWITCH_VERSION "${described}")
        endif()
    endif()
endif()

if(LIGHTSWITCH_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)-([0-9]+)-")
    set(LIGHTSWITCH_VERSION_MAJOR ${CMAKE_MATCH_1})
    set(LIGHTSWITCH_VERSION_MINOR ${CMAKE_MATCH_2})
    set(LIGHTSWITCH_VERSION_PATCH ${CMAKE_MATCH_3})
    set(LIGHTSWITCH_VERSION_COMMITS ${CMAKE_MATCH_4})
    # A build exactly at the tag is just the number
    if(LIGHTSWITCH_VERSION_COMMITS EQUAL 0 AND NOT LIGHTSWITCH_VERSION MATCHES "-dirty$")
        set(LIGHTSWITCH_VERSION "${LIGHTSWITCH_VERSION_MAJOR}.${LIGHTSWITCH_VERSION_MINOR}.${LIGHTSWITCH_VERSION_PATCH}")
    endif()
else()
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" version_file)
    string(STRIP "${version_file}" version_file)
    if(NOT version_file MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
        message(FATAL_ERROR "VERSION must hold MAJOR.MINOR.PATCH, found \"${version_file}\"")
    endif()
    set(LIGHTSWITCH_VERSION "${version_file}")
    set(LIGHTSWITCH_VERSION_MAJOR ${CMAKE_MATCH_1})
    set(LIGHTSWITCH_VERSION_MINOR ${CMAKE_MATCH_2})
    set(LIGHTSWITCH_VERSION_PATCH ${CMAKE_MATCH_3})
    set(LIGHTSWITCH_VERSION_COMMITS 0)
endif()
message(STATUS "Lightswitch version ${LIGHTSWITCH_VERSION}")

# What every version resource (and the installer) says besides the numbers
set(LIGHTSWITCH_PRODUCT "Lightswitch")
set(LIGHTSWITCH_COMPANY "Data Tools for All")
set(LIGHTSWITCH_COPYRIGHT "Copyright (C) 2026 Data Tools for All and Lightswitch contributors. GPL-3.0-or-later.")
# The four-part number Windows shows as "File version"
set(LIGHTSWITCH_FILE_VERSION
    "${LIGHTSWITCH_VERSION_MAJOR}.${LIGHTSWITCH_VERSION_MINOR}.${LIGHTSWITCH_VERSION_PATCH}.${LIGHTSWITCH_VERSION_COMMITS}")

# Gives an executable target its version resource: build/VersionInfo.rc.in with this
# description and file name, as generated/version.rc in the target's build folder, which the
# target's own .rc file includes. Also passes the product version to the code as VERSION_STR.
function(lightswitch_version_info target description file_name)
    set(VI_DESCRIPTION "${description}")
    set(VI_FILE_NAME "${file_name}")
    configure_file("${PROJECT_SOURCE_DIR}/build/VersionInfo.rc.in" "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc" @ONLY)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(${target} PRIVATE VERSION_STR="${LIGHTSWITCH_VERSION}")
endfunction()
