# Unit tests for the scrubber, the sensor block validation, the vendor program table, the SDR
# content brightness announcement's timing and the screen port's "taken since" test (pure code;
# touches nothing).
# Run: out\lightswitch-tests.exe (exit code = number of failures)
add_executable(lightswitch-tests
               lightswitch-tests.cpp
               limited-start-tests.cpp
               pipe-watch-tests.cpp
               session-tests.cpp
               razer-level-tests.cpp
               razer-driver-tests.cpp
               lianli-tests.cpp
               usb-sim.cpp
               usb-sim.hpp
               ../ext/tinyuz/decompress/tuz_dec.c
               board-sensors-tests.cpp
               fake-buses.hpp
               ran-clock.hpp
               fan-process-tests.cpp
               fan-tests.cpp
               sim-chip.hpp
               music-tests.cpp
               update-tests.cpp
               ../Lightswitch/Update.cpp
               ../Lightswitch/Update.hpp
               ../Lightswitch/UpdateCore.cpp
               ../Lightswitch/UpdateCore.hpp
               ../Lightswitch/UpdateFiles.cpp
               ../Lightswitch/UpdateFiles.hpp
               ../Lightswitch/UpdateNet.cpp
               ../Lightswitch/UpdateNet.hpp
               signin-tests.cpp
               language-tests.cpp
               ../Lightswitch/Access.cpp
               ../Lightswitch/Access.hpp
               ../Lightswitch/AudioChoices.hpp
               ../Lightswitch/LimitedStart.cpp
               ../Lightswitch/LimitedStart.hpp
               key-colors-tests.cpp
               key-colors-view-tests.cpp
               ../Lightswitch/KeyColorsView.hpp
               ../Lightswitch/KeyNames.cpp
               ../Lightswitch/KeyNames.hpp
               availability-tests.cpp
               dark-window-tests.cpp
               ../Lightswitch/DarkWindow.hpp
               menus-tests.cpp
               ready-scenes-tests.cpp
               engine-tests.cpp
               screen-flash-tests.cpp
               screen-port-tests.cpp
               scene-hotkeys-tests.cpp
               remote-tests.cpp
               monitor-switch-tests.cpp
               ../Lightswitch/MonitorSwitch.cpp
               ../Lightswitch/MonitorSwitch.hpp
               ../common/DisplayHdr.cpp
               ../Lightswitch/Menus.cpp
               ../Lightswitch/Menus.hpp
               ../Lightswitch/MicMute.hpp
               ../Lightswitch/NovaLite.cpp
               ../Lightswitch/NovaLiteProtocol.hpp
               ../Lightswitch/PipeWatch.hpp
               ../Lightswitch/lighting/BrightnessKeys.hpp
               ../Lightswitch/Scrub.cpp
               ../Lightswitch/Scrub.hpp
               ../Lightswitch/SdrNotice.hpp
               ../Lightswitch/SignInEntry.hpp
               ../Lightswitch/TrayTip.hpp
               ../Lightswitch/lighting/Environment.cpp
               ../Lightswitch/lighting/LianLi.cpp
               ../Lightswitch/lighting/LianLiRadio.hpp
               ../Lightswitch/lighting/ScreenPicture.cpp
               smart-tests.cpp
               ../Lightswitch/lighting/net/Discovery.cpp
               ../Lightswitch/lighting/net/Drivers.cpp
               ../Lightswitch/lighting/net/Http.cpp
               ../Lightswitch/lighting/net/Json.cpp
               ../Lightswitch/lighting/net/Protocols.cpp
               ../Lightswitch/lighting/net/Secret.cpp
               ../Lightswitch/lighting/net/SmartLights.cpp
               ../Lightswitch/lighting/net/SmartStore.cpp
               ../Lightswitch/lighting/net/Udp.cpp
               ../Lightswitch/lighting/Log.cpp
               ../Lightswitch/lighting/LookAdoption.hpp
               ../Lightswitch/lighting/MusicMath.hpp
               ../Lightswitch/lighting/MusicSampler.cpp
               ../Lightswitch/lighting/MusicSampler.hpp
               ../Lightswitch/lighting/KeyColors.hpp
               ../Lightswitch/lighting/KeyEditor.hpp
               ../Lightswitch/lighting/KeyLayout.cpp
               ../Lightswitch/lighting/KeyLayout.hpp
               ../Lightswitch/lighting/OpenRGBClient.cpp
               ../Lightswitch/lighting/OpenRGBClient.hpp
               ../Lightswitch/lighting/ScreenColors.cpp
               ../Lightswitch/lighting/ScreenFlash.hpp
               ../Lightswitch/lighting/Timing.cpp
               ../Lightswitch/lighting/VendorPrograms.cpp
               ../Lightswitch/lighting/VendorPrograms.hpp
               ../Lightswitch/lighting/ClosePrograms.cpp
               ../Lightswitch/lighting/ClosePrograms.hpp
               closing-tests.cpp
               shown-texts-tests.cpp
               ../lsw-sensors/fan-control.cpp
               ../lsw-sensors/fan-process.cpp
               ../lsw-sensors/memory-temps.cpp
               ../lsw-sensors/superio.cpp
               ../common/MemorySensors.h
               ../common/ScreenPortMemory.h)
target_compile_definitions(lightswitch-tests PRIVATE UNICODE _UNICODE)
target_link_libraries(lightswitch-tests PRIVATE advapi32 bcrypt cfgmgr32 crypt32 d2d1 d3d11 dwrite dxgi hid iphlpapi ole32 oleaut32 setupapi shell32 tinyuz user32 version windowscodecs winhttp wintrust ws2_32 wtsapi32)
target_include_directories(lightswitch-tests PRIVATE ../Lightswitch ../common ../ext ../ext/libusb/libusb)
# (libusb-1.0.dll is loaded, as the Lian Li driver does before anything else, and never called:
# usb-sim.cpp has the functions)
add_dependencies(lightswitch-tests libusb Lightswitch) # (what an update brings: update-tests.cpp reads them)
# The language files are checked where they are
set_source_files_properties(language-tests.cpp PROPERTIES COMPILE_DEFINITIONS
                            "LANGUAGES_FOLDER=L\"${PROJECT_SOURCE_DIR}/Lightswitch/lang\"")
set_target_properties(lightswitch-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# (linked as the shipped files are, so that what the linker leaves out or folds is tested too)
lightswitch_shipped(lightswitch-tests)

# The proof that the mainboard always gets its fans back: the sensor helper's fan processes against a
# simulated chip, killed at every access and at random moments. It takes minutes, so it isn't part of the
# unit tests; run it after any change to lsw-sensors/fan-*.cpp or superio.cpp:
#   out\lightswitch-fan-proof.exe 5000 12
# No real bus is linked in: not pawnio.cpp, not the permission check it uses.
add_executable(lightswitch-fan-proof
               fan-proof.cpp
               sim-chip.hpp
               ../lsw-sensors/fan-control.cpp
               ../lsw-sensors/fan-control.h
               ../lsw-sensors/fan-process.cpp
               ../lsw-sensors/fan-process.h
               ../lsw-sensors/superio.cpp
               ../lsw-sensors/superio.h)
target_compile_definitions(lightswitch-fan-proof PRIVATE UNICODE _UNICODE)
target_include_directories(lightswitch-fan-proof PRIVATE ../common)
set_target_properties(lightswitch-fan-proof PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lightswitch_shipped(lightswitch-fan-proof)
if(MINGW)
    target_link_options(lightswitch-fan-proof PRIVATE -municode)
endif()
