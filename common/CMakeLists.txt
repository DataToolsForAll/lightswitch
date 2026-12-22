# Shared by the tray program and the command-line tool: the Windows SDK setup, build checks,
# HDR and SDR white level through DisplayConfig, string table access, the program's names and the
# sensor helper's memory of the Universal Screen's port (read only)
add_library(common STATIC
            WinSdk.h
            WinBuild.h
            DisplayHdr.h
            DisplayHdr.cpp
            UiText.h
            UiText.cpp
            AppIds.h
            RemoteControl.h
            ScreenPortMemory.h)
target_compile_definitions(common PRIVATE UNICODE _UNICODE)
target_include_directories(common PUBLIC .)

# The permission check (shared by the tray and the memory sensor helper; nothing else in it)
add_library(pathtrust STATIC PathTrust.cpp PathTrust.h MemorySensors.h)
target_compile_definitions(pathtrust PRIVATE UNICODE _UNICODE)
target_include_directories(pathtrust PUBLIC .)
