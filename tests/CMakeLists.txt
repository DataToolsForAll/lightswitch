# Unit tests for the scrubber, the sensor block validation, the vendor program table and the SDR
# content brightness announcement's timing (pure code; touches nothing).
# Run: out\lightswitch-tests.exe (exit code = number of failures)
add_executable(lightswitch-tests
               lightswitch-tests.cpp
               ../Lightswitch/Scrub.cpp
               ../Lightswitch/Scrub.hpp
               ../Lightswitch/SdrNotice.hpp
               ../Lightswitch/lighting/VendorPrograms.cpp
               ../Lightswitch/lighting/VendorPrograms.hpp
               ../common/MemorySensors.h)
target_compile_definitions(lightswitch-tests PRIVATE UNICODE _UNICODE)
target_include_directories(lightswitch-tests PRIVATE ../Lightswitch ../common)
set_target_properties(lightswitch-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
