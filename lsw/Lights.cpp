// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Lights.h"

#include "AppIds.h"

#include <cstdio>

namespace lights {

namespace {

/// Long enough for a Lightswitch that is busy with a slow device
constexpr UINT kWaitMs = 5000;

/// Where the text goes while an answer is awaited; none at any other time
std::wstring* came = nullptr;

LRESULT CALLBACK AnswerProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_COPYDATA && came) {
        auto text = remote::ReadText(reinterpret_cast<const COPYDATASTRUCT*>(lparam));
        if (!text)
            return FALSE;
        *came = std::move(*text);
        return TRUE;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

/// A window that is never seen: the request says who asks by it, and the list of scenes comes to it
HWND MakeWindow()
{
    WNDCLASSW cls {};
    cls.lpfnWndProc = AnswerProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"LightswitchCommandLine";
    RegisterClassW(&cls);
    HWND window = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
    // From a prompt with administrator rights this program is above Lightswitch, whose answer
    // Windows would keep from it. It is text to print, checked for its size, and nothing else.
    if (window)
        ChangeWindowMessageFilterEx(window, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    return window;
}

/// This user's running copy on this desktop; `other`: there is one, of another user
HWND FindLightswitch(bool& other)
{
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, app_ids::window_class, nullptr)) != nullptr;) {
        if (remote::OfThisUser(w))
            return w;
        other = true;
    }
    return nullptr;
}

/// UTF-8 for the console, without anything a console would take for a command
std::string Printable(const std::wstring& text)
{
    std::wstring clean;
    for (wchar_t c : text)
        clean += (c < 0x20 && c != L'\n') || (c >= 0x7F && c < 0xA0) ? L' ' : c;
    int n = WideCharToMultiByte(CP_UTF8, 0, clean.data(), int(clean.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(n > 0 ? n : 0), '\0');
    WideCharToMultiByte(CP_UTF8, 0, clean.data(), int(clean.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void PrintScenes(const std::wstring& text)
{
    const Scenes scenes = Split(text);
    if (!scenes.saved.empty())
        std::printf("My scenes\n%s\n", Printable(scenes.saved).c_str());
    std::printf("Ready-made scenes (colors only)\n%s", Printable(scenes.ready).c_str());
}

int Say(int code, const char* why)
{
    std::fprintf(stderr, "lsw: %s\n", why);
    return code;
}

} // namespace

int Run(const remote::Request& request)
{
    using remote::Answer;
    bool other = false;
    const HWND asked = FindLightswitch(other);
    if (!asked)
        return Say(kNotRunning, other ? "Lightswitch is running for another user, so it can't be asked"
                                      : "Lightswitch isn't running. Start it first (scenes, lights, brightness and monitors need it)");
    HWND window = MakeWindow();
    if (!window)
        return Say(kNotRunning, "Windows refused what is needed to ask Lightswitch");
    std::wstring text;
    came = &text;
    remote::Request copy = request;
    COPYDATASTRUCT data { remote::kRequestMark, DWORD(sizeof(copy)), &copy };
    DWORD_PTR result = 0;
    SetLastError(ERROR_SUCCESS);
    // (without SMTO_BLOCK: the text comes to this thread's window while it waits)
    const LRESULT sent = SendMessageTimeoutW(asked, WM_COPYDATA, reinterpret_cast<WPARAM>(window), reinterpret_cast<LPARAM>(&data),
                                             SMTO_NORMAL | SMTO_ABORTIFHUNG, kWaitMs, &result);
    const DWORD error = GetLastError();
    came = nullptr;
    DestroyWindow(window);
    if (!sent)
        return Say(kNotRunning, error == ERROR_ACCESS_DENIED ? "Lightswitch runs with administrator rights. Run lsw from a prompt with them too"
                                                             : "Lightswitch is running but doesn't answer. Try again in a moment");
    if (int(result) & int(Answer::Status)) {
        const bool on = (int(result) & 0x100) != 0;
        std::printf("Lighting: %s, brightness %d%%\n", on ? "on" : "off", int(result) & 0xFF);
        return 0;
    }
    switch (Answer(int(result))) {
    case Answer::Done:
        if (request.verb == remote::Verb::ListScenes)
            PrintScenes(text);
        return 0;
    case Answer::NothingOn:
        return Say(kNoDeviceOn, "done, but no lighting device is switched on. Choose one on Lightswitch's Lighting page");
    case Answer::NoSuchScene:
        return Say(kNoSuchScene, "there is no scene of that name. \"lsw scene list\" shows them");
    case Answer::NoVirtualDisplay:
        return Say(kNoVirtualDisplay, "the monitors can only be switched while a virtual display is used, by a remote desktop program for example");
    case Answer::MonitorsSwitchedOff:
        return Say(kNotEnabled, "this is experimental. Switch it on first in Lightswitch's settings menu, under Experimental");
    case Answer::NoMonitor:
        return Say(kNoMonitor, "the monitors are off at their own buttons, or not connected. Only their buttons can turn them on");
    case Answer::MonitorsAreOn:
    case Answer::MonitorsAreOff:
        std::printf("Monitors: %s\n", Answer(int(result)) == Answer::MonitorsAreOn ? "on" : "off");
        return 0;
    case Answer::NoLighting:
        return Say(kNotRunning, "Lightswitch's lighting isn't running");
    case Answer::Refused:
        return Say(kNotRunning, "Lightswitch refused. Its diagnostics log says why");
    default:
        return Say(kNotRunning, "the Lightswitch that is running is an earlier version without these commands. Restart it after the update");
    }
}

} // namespace lights
