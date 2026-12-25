# Third-party libraries, built from source

# libusb (LGPL-2.1), for Lian Li devices. Built as libusb-1.0.dll and shipped next to
# Lightswitch.exe, so it can be swapped for any other build of the same library
# (a signed Lightswitch.exe loads only this one: see docs/CODE-SIGNING-POLICY.md).
add_library(libusb SHARED
            libusb/libusb/core.c
            libusb/libusb/descriptor.c
            libusb/libusb/hotplug.c
            libusb/libusb/io.c
            libusb/libusb/strerror.c
            libusb/libusb/sync.c
            libusb/libusb/os/events_windows.c
            libusb/libusb/os/threads_windows.c
            libusb/libusb/os/windows_common.c
            libusb/libusb/os/windows_usbdk.c
            libusb/libusb/os/windows_winusb.c
            libusb/libusb/libusb-1.0.def
            libusb/libusb/libusb-1.0.rc)
target_include_directories(libusb PRIVATE libusb PUBLIC libusb/libusb)
target_link_libraries(libusb PRIVATE advapi32)
set_target_properties(libusb PROPERTIES
                      OUTPUT_NAME libusb-1.0
                      PREFIX ""
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(NOT MSVC)
    target_compile_options(libusb PRIVATE -w)
    # No runtime DLLs: the library stands alone like the executables
    target_link_options(libusb PRIVATE -static $<$<CONFIG:Release>:-s>)
endif()

# tinyuz (MIT) compression, used for Lian Li wireless RGB uploads
add_library(tinyuz STATIC
            tuz_wrapper.cpp
            tinyuz/compress/tuz_enc.cpp
            tinyuz/compress/tuz_enc_private/tuz_enc_clip.cpp
            tinyuz/compress/tuz_enc_private/tuz_enc_code.cpp
            tinyuz/compress/tuz_enc_private/tuz_enc_match.cpp
            tinyuz/compress/tuz_enc_private/tuz_sstring.cpp
            HDiffPatch/libHDiffPatch/HDiff/private_diff/libdivsufsort/divsufsort.cpp)
target_include_directories(tinyuz PRIVATE .)
target_compile_definitions(tinyuz PRIVATE NDEBUG _IS_USED_MULTITHREAD=0)
if(NOT MSVC)
    target_compile_options(tinyuz PRIVATE -w)
endif()
