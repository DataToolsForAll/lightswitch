# Unit tests for the scrubber, the sensor block validation, the vendor program table, the SDR
# content brightness announcement's timing and the screen port's "taken since" test (pure code;
# touches nothing).
# Run: out\lightswitch-tests.exe (exit code = number of failures)
add_executable(lightswitch-tests
               lightswitch-tests.cpp
               ../Lightswitch/Access.cpp
               ../Lightswitch/Access.hpp
               ../Lightswitch/AudioChoices.hpp
               ../Lightswitch/MicMute.hpp
               ../Lightswitch/NovaLiteProtocol.hpp
               ../Lightswitch/Scrub.cpp
               ../Lightswitch/Scrub.hpp
               ../Lightswitch/SdrNotice.hpp
               ../Lightswitch/TrayTip.hpp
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
               ../Lightswitch/lighting/ScreenColors.cpp
               ../Lightswitch/lighting/VendorPrograms.cpp
               ../Lightswitch/lighting/VendorPrograms.hpp
               ../common/MemorySensors.h
               ../common/ScreenPortMemory.h)
target_compile_definitions(lightswitch-tests PRIVATE UNICODE _UNICODE)
target_include_directories(lightswitch-tests PRIVATE ../Lightswitch ../common)
target_link_libraries(lightswitch-tests PRIVATE d3d11 dxgi ole32 oleaut32 shell32 ws2_32 iphlpapi bcrypt winhttp crypt32)
set_target_properties(lightswitch-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
