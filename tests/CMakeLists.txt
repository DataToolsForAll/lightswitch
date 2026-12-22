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
               ../Lightswitch/Access.cpp
               ../Lightswitch/Access.hpp
               ../Lightswitch/AudioChoices.hpp
               ../Lightswitch/LimitedStart.cpp
               ../Lightswitch/LimitedStart.hpp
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
               ../Lightswitch/lighting/Log.cpp
               ../Lightswitch/lighting/LookAdoption.hpp
               ../Lightswitch/lighting/ScreenColors.cpp
               ../Lightswitch/lighting/Timing.cpp
               ../Lightswitch/lighting/VendorPrograms.cpp
               ../Lightswitch/lighting/VendorPrograms.hpp
               ../Lightswitch/lighting/ClosePrograms.cpp
               ../Lightswitch/lighting/ClosePrograms.hpp
               closing-tests.cpp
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
set_target_properties(lightswitch-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
