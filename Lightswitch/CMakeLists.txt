add_executable(Lightswitch
               Main.cpp
               App.hpp
               App.cpp
               HdrWatch.hpp
               HdrWatch.cpp
               MonitorSwitch.hpp
               MonitorSwitch.cpp
               HdrPrograms.hpp
               HdrWish.hpp
               HdrProgramsCore.hpp
               Processes.hpp
               HdrPrograms.cpp
               Hotkeys.hpp
               Hotkeys.cpp
               SceneHotkeys.hpp
               NightLight.hpp
               NightLight.cpp
               Tray.hpp
               Tray.cpp
               MicMute.hpp
               TrayTip.hpp
               TrayTip.cpp
               Resources.rc
               ResourceIds.h
               Lightswitch.manifest
               Brightness.hpp
               Brightness.cpp
               SilentMonitors.hpp
               SdrNotice.hpp
               Access.hpp
               Access.cpp
               Flyout.hpp
               FlyoutKeys.hpp
               Flyout.cpp
               ColorTools.hpp
               KeyColorsView.hpp
               KeyColorsWindow.hpp
               KeyColorsWindow.cpp
               KeyNames.hpp
               KeyNames.cpp
               FlyoutUI.hpp
               UiTheme.hpp
               FlyoutPage.hpp
               Audio.hpp
               AudioChoices.hpp
               NovaLite.hpp
               NovaLite.cpp
               PipeWatch.hpp
               NovaLiteProtocol.hpp
               Audio.cpp
               AudioPanel.hpp
               AudioPanel.cpp
               LightingPanel.hpp
               LightingPanel.cpp
               LightingSetup.hpp
               LightingSetup.cpp
               Availability.hpp
               Availability.cpp
               Menus.hpp
               Menus.cpp
               Presets.hpp
               Presets.cpp
               Remote.hpp
               Remote.cpp
               SceneTimes.hpp
               SceneTimes.cpp
               ScreenBackground.hpp
               ScreenBackground.cpp
               SelfTest.hpp
               SelfTest.cpp
               Scrub.hpp
               Scrub.cpp
               Settings.hpp
               LimitedStart.hpp
               LimitedStart.cpp
               SessionCore.hpp
               SessionWatch.hpp
               SessionWatch.cpp
               SignInEntry.hpp
               Modal.hpp
               Lang.hpp
               LangFile.hpp
               LangUse.hpp
               Lang.cpp
               "${CMAKE_CURRENT_BINARY_DIR}/languages.rc"
               Settings.cpp
               SettingsFile.hpp
               SettingsFile.cpp
               InfoWindow.hpp
               InfoWindow.cpp
               Update.hpp
               Update.cpp
               UpdateCore.hpp
               UpdateCore.cpp
               UpdateFiles.hpp
               UpdateFiles.cpp
               UpdateNet.hpp
               UpdateNet.cpp
               UpdateWatch.hpp
               UpdateWatch.cpp
               UpdateWindow.hpp
               UpdateWindow.cpp
               ShellRun.hpp
               ShellRun.cpp
               Theme.hpp
               Theme.cpp
               DarkWindow.hpp
               DarkWindow.cpp
               WindowParts.hpp
               lighting/Lighting.hpp
               lighting/LookAdoption.hpp
               lighting/SameNames.hpp
               lighting/SlowBus.hpp
               lighting/OpenRGBBacklog.hpp
               lighting/BrightnessKeys.hpp
               lighting/GpuCounters.hpp
               lighting/KeyColors.hpp
               lighting/KeyEditor.hpp
               lighting/KeyLayout.hpp
               lighting/KeyLayout.cpp
               lighting/ReadyScenes.hpp
               lighting/SceneKeys.hpp
               lighting/SwitchOn.hpp
               lighting/IdlePace.hpp
               lighting/Lighting.cpp
               lighting/Environment.hpp
               lighting/Environment.cpp
               lighting/VendorPrograms.hpp
               lighting/VendorPrograms.cpp
               lighting/ClosePrograms.hpp
               lighting/ClosePrograms.cpp
               lighting/RazerDock.hpp
               lighting/RazerDock.cpp
               lighting/LampArray.hpp
               lighting/LampArray.cpp
               lighting/AlienwareMonitor.hpp
               lighting/AlienwareMonitor.cpp
               lighting/AlienwareKey.hpp
               lighting/AlienwareKey.cpp
               lighting/NvidiaDdc.hpp
               lighting/NvidiaDdc.cpp
               lighting/AmdGpu.hpp
               lighting/AmdGpu.cpp
               lighting/Sensors.hpp
               lighting/Sensors.cpp
               FirstRun.hpp
               FirstRun.cpp
               About.hpp
               About.cpp
               lighting/LianLi.hpp
               lighting/LianLi.cpp
               lighting/LianLiRadio.hpp
               lighting/ScreenPicture.hpp
               lighting/ScreenPicture.cpp
               lighting/ScreenPanel.hpp
               lighting/ScreenPanel.cpp
               lighting/Log.hpp
               lighting/Log.cpp
               lighting/Timing.hpp
               lighting/Timing.cpp
               lighting/MusicMath.hpp
               lighting/MusicSampler.hpp
               lighting/MusicSampler.cpp
               lighting/ScreenColors.hpp
               lighting/ScreenColors.cpp
               lighting/ScreenFlash.hpp
               lighting/OpenRGBClient.hpp
               lighting/OpenRGBClient.cpp
               lighting/RazerChroma.hpp
               lighting/RazerChroma.cpp
               SmartLightsWindow.hpp
               SmartLightsWindow.cpp
               lighting/net/Discovery.hpp
               lighting/net/Discovery.cpp
               lighting/net/Drivers.hpp
               lighting/net/Drivers.cpp
               lighting/net/Http.hpp
               lighting/net/Http.cpp
               lighting/net/Json.hpp
               lighting/net/Json.cpp
               lighting/net/PcGone.hpp
               lighting/net/Protocols.hpp
               lighting/net/Protocols.cpp
               lighting/net/Secret.hpp
               lighting/net/Secret.cpp
               lighting/net/SmartLights.hpp
               lighting/net/SmartLights.cpp
               lighting/net/SmartStore.hpp
               lighting/net/SmartStore.cpp
               lighting/net/Udp.hpp
               lighting/net/Udp.cpp)
# Smart lights: a few messages a second at most, so small counts for more than fast
if(NOT MSVC)
    set_source_files_properties(SmartLightsWindow.cpp lighting/net/Discovery.cpp lighting/net/Drivers.cpp lighting/net/Http.cpp
                                lighting/net/Json.cpp lighting/net/Protocols.cpp lighting/net/Secret.cpp lighting/net/SmartLights.cpp
                                lighting/net/SmartStore.cpp lighting/net/Udp.cpp PROPERTIES COMPILE_OPTIONS -Os)
    # So does it for windows opened now and then, reports, the settings file and updates: what they wait for is a person,
    # the disk or the network. (Not what draws the flyout, runs the lights or listens to the sound.)
    set_source_files_properties(About.cpp DarkWindow.cpp FirstRun.cpp HdrPrograms.cpp Hotkeys.cpp InfoWindow.cpp KeyColorsWindow.cpp Lang.cpp
                                LightingSetup.cpp LimitedStart.cpp Main.cpp Menus.cpp Presets.cpp Remote.cpp SceneTimes.cpp
                                ScreenBackground.cpp SelfTest.cpp SessionWatch.cpp Settings.cpp SettingsFile.cpp ShellRun.cpp Theme.cpp
                                TrayTip.cpp Update.cpp UpdateCore.cpp UpdateFiles.cpp UpdateNet.cpp UpdateWatch.cpp UpdateWindow.cpp
                                lighting/ClosePrograms.cpp lighting/Environment.cpp lighting/VendorPrograms.cpp
                                PROPERTIES COMPILE_OPTIONS -Os)
endif()
# The resource compiler's output depends on the icon files too (a new icon alone rebuilds it)
set_source_files_properties(Resources.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/icons/app.ico;${CMAKE_CURRENT_SOURCE_DIR}/icons/tray-hdr-on-dark.ico;${CMAKE_CURRENT_SOURCE_DIR}/icons/tray-hdr-on-light.ico;${CMAKE_CURRENT_SOURCE_DIR}/icons/tray-hdr-off-dark.ico;${CMAKE_CURRENT_SOURCE_DIR}/icons/tray-hdr-off-light.ico")

# The languages: lang-pack (a small program made and run here, not shipped) checks lang/*.txt and
# packs them into one resource. A mistake in one of them stops the build with its line.
# Only finished ones are named here, by their code (de fr ...): a program half in English helps nobody.
# With none the program is in English, and has a Language menu only for somebody trying a translation.
set(LANGUAGES_FINISHED )
set(LANGUAGE_FILES ${LANGUAGES_FINISHED})
list(TRANSFORM LANGUAGE_FILES REPLACE "(.+)" "${CMAKE_CURRENT_SOURCE_DIR}/lang/\\1.txt")
set(LANGUAGES_BIN "${CMAKE_CURRENT_BINARY_DIR}/languages.bin")
set(LANG_PACK_SOURCES "${PROJECT_SOURCE_DIR}/tools/lang-pack.cpp" LangFile.hpp Lang.hpp)
if(CMAKE_HOST_WIN32)
    add_executable(lang-pack ${LANG_PACK_SOURCES})
    target_include_directories(lang-pack PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(lang-pack PRIVATE cabinet)
    if(MINGW)
        target_link_options(lang-pack PRIVATE -municode)
    endif()
    set(LANG_PACK "$<TARGET_FILE:lang-pack>") # (by its path: the toolchain file makes this a cross build to CMake)
    set(LANG_PACK_NEEDS lang-pack)
else()
    # Built on another system, for Windows: that system's own compiler makes lang-pack, which then
    # leaves the texts as they are (only Windows has the compression; the program reads either)
    find_program(HOST_CXX NAMES c++ g++ clang++ REQUIRED)
    set(LANG_PACK "${CMAKE_CURRENT_BINARY_DIR}/lang-pack")
    add_custom_command(OUTPUT "${LANG_PACK}"
                       COMMAND "${HOST_CXX}" -std=c++20 -O1 -I "${CMAKE_CURRENT_SOURCE_DIR}" -o "${LANG_PACK}"
                               "${PROJECT_SOURCE_DIR}/tools/lang-pack.cpp"
                       DEPENDS ${LANG_PACK_SOURCES} VERBATIM)
    set(LANG_PACK_NEEDS "${LANG_PACK}")
endif()
add_custom_command(OUTPUT "${LANGUAGES_BIN}"
                   COMMAND "${LANG_PACK}" "${LANGUAGES_BIN}" ${LANGUAGE_FILES}
                   DEPENDS ${LANG_PACK_NEEDS} ${LANGUAGE_FILES}
                   COMMENT "Packing the languages" VERBATIM)
set(LANGUAGES_FILE "${LANGUAGES_BIN}")
configure_file(lang/languages.rc.in languages.rc @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/languages.rc" PROPERTIES OBJECT_DEPENDS "${LANGUAGES_BIN}")

target_compile_definitions(Lightswitch PRIVATE UNICODE _UNICODE)
target_include_directories(Lightswitch PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# Its version information names the library that belongs to it, with its digest: a signed copy loads and
# takes no other (UpdateFiles.cpp). pe-digest, made and run here like lang-pack, writes the line.
set(PE_DIGEST_SOURCES "${PROJECT_SOURCE_DIR}/tools/pe-digest.cpp" "${PROJECT_SOURCE_DIR}/common/PeDigest.hpp")
if(CMAKE_HOST_WIN32)
    add_executable(pe-digest ${PE_DIGEST_SOURCES})
    target_include_directories(pe-digest PRIVATE "${PROJECT_SOURCE_DIR}/common")
    set(PE_DIGEST "$<TARGET_FILE:pe-digest>")
    set(PE_DIGEST_NEEDS pe-digest)
else()
    set(PE_DIGEST "${CMAKE_CURRENT_BINARY_DIR}/pe-digest")
    add_custom_command(OUTPUT "${PE_DIGEST}"
                       COMMAND "${HOST_CXX}" -std=c++20 -O1 -I "${PROJECT_SOURCE_DIR}/common" -o "${PE_DIGEST}"
                               "${PROJECT_SOURCE_DIR}/tools/pe-digest.cpp"
                       DEPENDS ${PE_DIGEST_SOURCES} VERBATIM)
    set(PE_DIGEST_NEEDS "${PE_DIGEST}")
endif()
set(LIBRARIES_RC "${CMAKE_CURRENT_BINARY_DIR}/generated/libraries.rc")
add_custom_command(OUTPUT "${LIBRARIES_RC}"
                   COMMAND "${PE_DIGEST}" "${LIBRARIES_RC}" "libusb-1.0.dll=$<TARGET_FILE:libusb>"
                   DEPENDS ${PE_DIGEST_NEEDS} libusb "$<TARGET_FILE:libusb>"
                   COMMENT "Noting the library's digest" VERBATIM)
set_property(SOURCE Resources.rc APPEND PROPERTY OBJECT_DEPENDS "${LIBRARIES_RC}")
lightswitch_version_info(Lightswitch "Lightswitch: HDR, brightness and lighting from the notification area" "Lightswitch.exe" "libraries.rc")
target_link_libraries(Lightswitch PRIVATE common comctl32 comdlg32 iphlpapi pdh d2d1 d3d11 dxgi dwrite dwmapi dxva2 shcore wbemuuid
                      ole32 oleaut32 propsys shlwapi windowscodecs ws2_32 bcrypt hid setupapi cfgmgr32 version wtsapi32 uxtheme
                      winhttp wintrust crypt32 libusb tinyuz pathtrust)
set_target_properties(Lightswitch PROPERTIES
                      WIN32_EXECUTABLE ON
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lightswitch_shipped(Lightswitch)
if(MINGW)
    # wWinMain entry point; the manifest goes in through a resource script. Its imports are
    # resolved from System32 only, never from its own folder (not all of them are KnownDLLs)
    target_link_options(Lightswitch PRIVATE -municode -Wl,--dependent-load-flag=0x800)
    target_sources(Lightswitch PRIVATE Lightswitch-manifest.rc)
    # libusb-1.0.dll is loaded only by the Lian Li driver, from the program's folder (LianLi.cpp):
    # the program starts without it
    target_link_options(Lightswitch PRIVATE -Wl,--delayload=libusb-1.0.dll)
    # Windows' own, for smart lights and for updating from inside the program: loaded at the first
    # use only, from System32 (LoadParts in lighting/net/Http.cpp, UpdateNet.cpp, UpdateFiles.cpp)
    target_link_options(Lightswitch PRIVATE -Wl,--delayload=winhttp.dll -Wl,--delayload=wintrust.dll -Wl,--delayload=crypt32.dll)
elseif(MSVC)
    target_link_options(Lightswitch PRIVATE /DEPENDENTLOADFLAG:0x800 /DELAYLOAD:libusb-1.0.dll
                        /DELAYLOAD:winhttp.dll /DELAYLOAD:wintrust.dll /DELAYLOAD:crypt32.dll)
    target_link_libraries(Lightswitch PRIVATE delayimp)
endif()
