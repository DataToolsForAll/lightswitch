add_executable(lsw
               lsw.cpp
               Lights.cpp
               Lights.h
               lsw.rc
               lsw.manifest)
target_compile_definitions(lsw PRIVATE UNICODE _UNICODE)
lightswitch_version_info(lsw "Lightswitch command line: HDR and lighting" "lsw.exe")
target_link_libraries(lsw PRIVATE common)
set_target_properties(lsw PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lightswitch_shipped(lsw)
if(MINGW)
    # Its imports are resolved from System32 only, never from its own folder
    target_link_options(lsw PRIVATE -municode -Wl,--dependent-load-flag=0x800)
    target_sources(lsw PRIVATE lsw-manifest.rc)
elseif(MSVC)
    target_link_options(lsw PRIVATE /DEPENDENTLOADFLAG:0x800)
endif()
