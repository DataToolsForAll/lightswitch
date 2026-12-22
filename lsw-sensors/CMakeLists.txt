# lsw-sensors: the sensor helper (the only part that runs with administrator rights).
# Depends on nothing of the tray program: only the permission check, the block layout and the
# memory of the Universal Screen's port (ScreenPortMemory.h) from common/, kernel32, advapi32 and
# cfgmgr32 (the device tree, for the Universal Screen's port reset). COM (for its install and
# uninstall verbs) is loaded at run time from System32.
add_executable(lsw-sensors
               lsw-sensors.cpp
               cpu-temp.h
               fan-control.cpp
               fan-control.h
               fan-process.cpp
               fan-process.h
               fan-service.cpp
               fan-service.h
               memory-temps.cpp
               memory-temps.h
               pawnio.cpp
               pawnio.h
               ports.h
               screen-port.cpp
               screen-port.h
               superio.cpp
               superio.h
               boards.inc
               nuvoton-boards.inc
               lsw-sensors.rc
               lsw-sensors.manifest
               ../common/FanSettings.h
               ../common/MemorySensors.h
               ../common/ScreenPortMemory.h)
target_compile_definitions(lsw-sensors PRIVATE UNICODE _UNICODE)
lightswitch_version_info(lsw-sensors "Lightswitch sensor helper: memory temperatures and CPU fan (runs as a system task)" "lsw-sensors.exe")
target_link_libraries(lsw-sensors PRIVATE pathtrust advapi32 cfgmgr32)
set_target_properties(lsw-sensors PROPERTIES
                      WIN32_EXECUTABLE ON
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lightswitch_shipped(lsw-sensors)
if(MINGW)
    # Its imports are resolved from System32 only, never from its own folder (not all of them
    # are KnownDLLs: cfgmgr32 and the C runtime's API sets are not)
    target_link_options(lsw-sensors PRIVATE -municode -Wl,--dependent-load-flag=0x800)
    target_sources(lsw-sensors PRIVATE lsw-sensors-manifest.rc)
elseif(MSVC)
    target_link_options(lsw-sensors PRIVATE /DEPENDENTLOADFLAG:0x800)
endif()
