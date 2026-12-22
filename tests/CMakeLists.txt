# Unit tests for the scrubber, the sensor block validation, the vendor program table, the SDR
# content brightness announcement's timing and the screen port's "taken since" test (pure code;
# touches nothing).
# Run: out\lightswitch-tests.exe (exit code = number of failures)
add_executable(lightswitch-tests
               lightswitch-tests.cpp
               board-sensors-tests.cpp
               fake-buses.hpp
               fan-process-tests.cpp
               fan-tests.cpp
               sim-chip.hpp
               ../Lightswitch/Access.cpp
               ../Lightswitch/Access.hpp
               ../Lightswitch/AudioChoices.hpp
               ../Lightswitch/MicMute.hpp
               ../Lightswitch/NovaLiteProtocol.hpp
               ../Lightswitch/Scrub.cpp
               ../Lightswitch/Scrub.hpp
               ../Lightswitch/SdrNotice.hpp
               ../Lightswitch/TrayTip.hpp
               ../Lightswitch/lighting/Log.cpp
               ../Lightswitch/lighting/LookAdoption.hpp
               ../Lightswitch/lighting/ScreenColors.cpp
               ../Lightswitch/lighting/VendorPrograms.cpp
               ../Lightswitch/lighting/VendorPrograms.hpp
               ../lsw-sensors/fan-control.cpp
               ../lsw-sensors/fan-process.cpp
               ../lsw-sensors/memory-temps.cpp
               ../lsw-sensors/superio.cpp
               ../common/MemorySensors.h
               ../common/ScreenPortMemory.h)
target_compile_definitions(lightswitch-tests PRIVATE UNICODE _UNICODE)
target_include_directories(lightswitch-tests PRIVATE ../Lightswitch ../common)
target_link_libraries(lightswitch-tests PRIVATE d3d11 dxgi ole32 oleaut32 shell32)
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
