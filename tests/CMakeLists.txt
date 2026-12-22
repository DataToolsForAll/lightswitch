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
               fan-process-tests.cpp
               fan-tests.cpp
               sim-chip.hpp
               music-tests.cpp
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
               menus-tests.cpp
               ready-scenes-tests.cpp
               remote-tests.cpp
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
               ../Lightswitch/lighting/Timing.cpp
               ../Lightswitch/lighting/VendorPrograms.cpp
               ../Lightswitch/lighting/VendorPrograms.hpp
               ../Lightswitch/lighting/ClosePrograms.cpp
               ../Lightswitch/lighting/ClosePrograms.hpp
               closing-tests.cpp
               ../lsw-sensors/fan-control.cpp
               ../lsw-sensors/fan-process.cpp
               ../lsw-sensors/memory-temps.cpp
               ../lsw-sensors/superio.cpp
               ../common/MemorySensors.h
               ../common/ScreenPortMemory.h)
target_compile_definitions(lightswitch-tests PRIVATE UNICODE _UNICODE)
target_include_directories(lightswitch-tests PRIVATE ../Lightswitch ../common)
target_link_libraries(lightswitch-tests PRIVATE d3d11 dxgi ole32 oleaut32 shell32 hid setupapi cfgmgr32 wtsapi32)
target_include_directories(lightswitch-tests PRIVATE ../Lightswitch ../common ../ext ../ext/libusb/libusb)
target_link_libraries(lightswitch-tests PRIVATE advapi32 user32 d3d11 dxgi ole32 oleaut32 shell32 bcrypt cfgmgr32 setupapi wtsapi32 tinyuz windowscodecs)
# (libusb-1.0.dll is loaded, as the Lian Li driver does before anything else, and never called:
# usb-sim.cpp has the functions)
add_dependencies(lightswitch-tests libusb)
target_link_libraries(lightswitch-tests PRIVATE d2d1 d3d11 dwrite dxgi ole32 oleaut32 shell32 ws2_32)
target_link_libraries(lightswitch-tests PRIVATE d3d11 dxgi ole32 oleaut32 shell32 ws2_32 iphlpapi bcrypt winhttp crypt32)
set_target_properties(lightswitch-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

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
if(MINGW)
    target_link_options(lightswitch-fan-proof PRIVATE -municode)
endif()
