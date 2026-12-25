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
    # Configure again when HEAD moves (a commit, a checkout, a reset), so a build gets the number
    # of the commit it builds, not of the one built when the build folder was configured. Git
    # says where its files are: .git is a file in a worktree, and HEAD may name no branch
    # (detached) or a branch kept only in packed-refs; HEAD's log (kept by default) is written at
    # every move. A new tag on the commit already built is seen at the next configure
    # (tools/Build-Release.ps1 and the CI build always configure).
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --path-format=absolute --git-dir --git-common-dir
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    OUTPUT_VARIABLE git_dirs
                    RESULT_VARIABLE git_dirs_result
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --symbolic-full-name HEAD
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    OUTPUT_VARIABLE head_ref
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET)
    if(git_dirs_result EQUAL 0 AND git_dirs MATCHES "^([^\n]+)\n([^\n]+)$")
        set(git_dir "${CMAKE_MATCH_1}")
        set(git_common_dir "${CMAKE_MATCH_2}")
        set(watched "${git_dir}/HEAD" "${git_dir}/logs/HEAD" "${git_common_dir}/packed-refs")
        if(head_ref MATCHES "^refs/")
            list(APPEND watched "${git_common_dir}/${head_ref}")
        endif()
        foreach(path IN LISTS watched)
            if(EXISTS "${path}")
                set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
            endif()
        endforeach()
    endif()
endif()
set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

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
set(LIGHTSWITCH_COMPANY "Overbuilt Works")
set(LIGHTSWITCH_COPYRIGHT "Copyright (C) 2026 Overbuilt Works and Lightswitch contributors. GPL-3.0-or-later.")
# The four-part number Windows shows as "File version"
set(LIGHTSWITCH_FILE_VERSION
    "${LIGHTSWITCH_VERSION_MAJOR}.${LIGHTSWITCH_VERSION_MINOR}.${LIGHTSWITCH_VERSION_PATCH}.${LIGHTSWITCH_VERSION_COMMITS}")

# Gives an executable target its version resource: build/VersionInfo.rc.in with this
# description and file name, as generated/version.rc in the target's build folder, which the
# target's own .rc file includes. Also passes the product version to the code as VERSION_STR.
# A fourth argument is the name of a file with more values, included among the others.
function(lightswitch_version_info target description file_name)
    set(VI_DESCRIPTION "${description}")
    set(VI_FILE_NAME "${file_name}")
    set(VI_MORE "")
    if(ARGC GREATER 3)
        set(VI_MORE "#include \"${ARGV3}\"")
    endif()
    configure_file("${PROJECT_SOURCE_DIR}/build/VersionInfo.rc.in" "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc" @ONLY)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(${target} PRIVATE VERSION_STR="${LIGHTSWITCH_VERSION}")
endfunction()
