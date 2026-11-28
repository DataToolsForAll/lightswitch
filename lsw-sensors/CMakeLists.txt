# lsw-sensors: the sensor helper, memory temperatures and CPU fan (the only part that runs with administrator rights).
# Depends on nothing of the tray program: only the permission check and the block layout from
# common/, kernel32 and advapi32. COM (for its install and uninstall verbs) is loaded at run time
# from System32.
add_executable(lsw-sensors
               lsw-sensors.cpp
               lsw-sensors.rc
               lsw-sensors.manifest
               ../common/MemorySensors.h)
target_compile_definitions(lsw-sensors PRIVATE UNICODE _UNICODE)
lightswitch_version_info(lsw-sensors "Lightswitch sensor helper: memory temperatures and CPU fan (runs as a system task)" "lsw-sensors.exe")
target_link_libraries(lsw-sensors PRIVATE pathtrust advapi32)
set_target_properties(lsw-sensors PROPERTIES
                      WIN32_EXECUTABLE ON
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(MINGW)
    # Its imports resolve from System32 only (they are KnownDLLs and API sets anyway)
    target_link_options(lsw-sensors PRIVATE -municode -Wl,--dependent-load-flag=0x800)
    target_sources(lsw-sensors PRIVATE lsw-sensors-manifest.rc)
endif()
