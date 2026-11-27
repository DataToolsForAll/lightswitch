add_executable(lsw
               lsw.cpp
               lsw.rc
               lsw.manifest)
target_compile_definitions(lsw PRIVATE UNICODE _UNICODE)
lightswitch_version_info(lsw "Lightswitch command line: switch HDR" "lsw.exe")
target_link_libraries(lsw PRIVATE common)
set_target_properties(lsw PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(MINGW)
    target_link_options(lsw PRIVATE -municode)
    target_sources(lsw PRIVATE lsw-manifest.rc)
endif()
