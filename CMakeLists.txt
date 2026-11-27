cmake_minimum_required(VERSION 3.21)

include(build/Version.cmake)

project(Lightswitch
        VERSION ${LIGHTSWITCH_VERSION_MAJOR}.${LIGHTSWITCH_VERSION_MINOR}.${LIGHTSWITCH_VERSION_PATCH}
        LANGUAGES C CXX RC)

# The numbers, for CI and the release script (tools/Build-Release.ps1): version.txt holds the
# plain MAJOR.MINOR.PATCH; version-info.txt the product and file version that every executable
# carries, which the installer is given too
file(WRITE "${CMAKE_BINARY_DIR}/version.txt" "${PROJECT_VERSION}\n")
file(WRITE "${CMAKE_BINARY_DIR}/version-info.txt"
     "ProductVersion=${LIGHTSWITCH_VERSION}\nFileVersion=${LIGHTSWITCH_FILE_VERSION}\n")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

if(MSVC)
    add_compile_options(/utf-8)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(MINGW)
    # Resource scripts are UTF-8; link the runtime in so the executables stand alone
    set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} --codepage=65001")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static")
endif()

add_subdirectory(ext)
add_subdirectory(common)
add_subdirectory(Lightswitch)
add_subdirectory(lsw)
add_subdirectory(lsw-sensors)
add_subdirectory(tests)

install(TARGETS Lightswitch lsw lsw-sensors libusb RUNTIME DESTINATION .)
install(FILES THIRD-PARTY-NOTICES.txt CREDITS.md DESTINATION .)
install(FILES LICENSE DESTINATION . RENAME LICENSE.txt)
