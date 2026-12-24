// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What lsw may ask of the running Lightswitch (common/RemoteControl.h, lsw/Lights.h): a command
 * line's words, and that nothing but a whole, sensible request is taken. The window test sends one
 * to a message-only window of this process and gets the answer back the way lsw does. */

#include "../lsw/Lights.h"

#include <cstdio>

namespace {

int failed = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        failed++;
        std::printf("FAIL: lsw's requests: %s\n", what);
    }
}

std::optional<remote::Request> Sent(const remote::Request& r, DWORD size = sizeof(remote::Request), ULONG_PTR mark = remote::kRequestMark)
{
    remote::Request copy = r;
    COPYDATASTRUCT data { mark, size, &copy };
    return remote::Read(&data);
}

std::wstring got;

/// Lightswitch's side: takes a request, sends a text back to the asker and answers
LRESULT CALLBACK Server(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message != WM_COPYDATA)
        return DefWindowProcW(window, message, wparam, lparam);
    auto request = remote::Read(reinterpret_cast<const COPYDATASTRUCT*>(lparam));
    HWND from = reinterpret_cast<HWND>(wparam);
    if (!request)
        return LRESULT(remote::Answer::NotUnderstood);
    if (!remote::OfThisUser(from))
        return LRESULT(remote::Answer::Refused);
    std::wstring text = L"Evening\n\nOcean\n";
    COPYDATASTRUCT data { remote::kTextMark, DWORD(text.size() * sizeof(wchar_t)), text.data() };
    return SendMessageW(from, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) ? LRESULT(remote::Answer::Done) : 0;
}

LRESULT CALLBACK Client(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_COPYDATA) {
        auto text = remote::ReadText(reinterpret_cast<const COPYDATASTRUCT*>(lparam));
        got = text.value_or(L"");
        return text.has_value();
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

HWND MessageWindow(const wchar_t* cls, WNDPROC proc)
{
    WNDCLASSW wc {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    RegisterClassW(&wc);
    return CreateWindowExW(0, cls, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
}

} // namespace

int RemoteTests()
{
    using remote::Request;
    using remote::Verb;
    using Words = std::vector<std::wstring>;

    // The words
    auto verb = [](const Words& w) {
        auto p = lights::Parse(w);
        return p.request ? p.request->verb : Verb(0);
    };
    Check(!lights::Parse({}).ours && !lights::Parse({ L"on" }).ours && !lights::Parse({ L"hdr", L"on" }).ours && !lights::Parse({ L"status" }).ours,
          "HDR's words stay HDR's");
    Check(verb({ L"lights", L"on" }) == Verb::LightsOn && verb({ L"LIGHTS", L"Off" }) == Verb::LightsOff
              && verb({ L"lights", L"toggle" }) == Verb::LightsToggle && verb({ L"lights", L"status" }) == Verb::LightsStatus,
          "lights, in any case");
    Check(!lights::Parse({ L"lights" }).request && !lights::Parse({ L"lights", L"on", L"now" }).request && !lights::Parse({ L"lights", L"dim" }).request,
          "lights with anything else is refused");
    auto scene = lights::Parse({ L"scene", L"Warm", L"white" });
    Check(scene.request && scene.request->verb == Verb::ApplyScene && std::wstring(scene.request->name) == L"Warm white", "a name without quotes");
    Check(verb({ L"scene", L"List" }) == Verb::ListScenes && verb({ L"scene", L"list", L"one" }) == Verb::ApplyScene, "scene list, and a scene that begins so");
    Check(!lights::Parse({ L"scene" }).request && !lights::Parse({ L"scene", std::wstring(64, L'a') }).request
              && !lights::Parse({ L"scene", L"a\x1b[2J" }).request && lights::Parse({ L"scene", std::wstring(60, L'a') }).request,
          "no name, one that is too long, one with control characters");
    auto level = lights::Parse({ L"brightness", L"40%" });
    Check(level.request && level.request->value == 40 && lights::Parse({ L"brightness", L"0" }).request && lights::Parse({ L"brightness", L"100" }).request,
          "brightness with and without a percent sign");
    for (const wchar_t* bad : { L"101", L"-1", L"", L"%", L"4x", L"1000", L"+5", L"5.5" })
        Check(!lights::Parse({ L"brightness", bad }).request, "a brightness that isn't one");

    auto list_both = lights::Split(L"Movie\nWork\n\nOcean\nNeon\n"), list_ready = lights::Split(L"\nOcean\n");
    Check(list_both.saved == L"Movie\nWork\n" && list_both.ready == L"Ocean\nNeon\n" && list_ready.saved.empty() && list_ready.ready == L"Ocean\n"
              && lights::Split(L"").saved.empty() && lights::Split(L"\n").ready.empty(),
          "the list of scenes, with and without saved ones");

    Check(verb({ L"monitors", L"off" }) == Verb::MonitorsOff && verb({ L"Monitors", L"ON" }) == Verb::MonitorsOn
              && verb({ L"monitors", L"toggle" }) == Verb::MonitorsToggle && verb({ L"monitors", L"status" }) == Verb::MonitorsStatus
              && !lights::Parse({ L"monitors" }).request && !lights::Parse({ L"monitors", L"off", L"now" }).request,
          "monitors");
    Check(remote::AboutMonitors(Verb::MonitorsOff) && !remote::AboutMonitors(Verb::Brightness), "which are about the monitors");

    // What comes in
    for (const Words& w : { Words { L"lights", L"on" }, Words { L"scene", L"list" }, Words { L"scene", L"Ocean" }, Words { L"brightness", L"70" }, Words { L"monitors", L"off" } })
        Check(Sent(*lights::Parse(w).request).has_value(), "what lsw sends is taken");
    Request r;
    Check(Sent(r).has_value() && !Sent(r, sizeof(r) - 1) && !Sent(r, 0) && !Sent(r, sizeof(r), 0) && !remote::Read(nullptr), "only a whole one with its mark");
    COPYDATASTRUCT empty { remote::kRequestMark, sizeof(Request), nullptr };
    Check(!remote::Read(&empty), "no data");
    r.version = 2;
    Check(!Sent(r), "a later version's");
    for (uint32_t v : { 0u, uint32_t(Verb::Last) + 1, 0xFFFFFFFFu }) {
        r = {};
        r.verb = Verb(v);
        Check(!Sent(r), "a verb there isn't");
    }
    r = {};
    r.verb = Verb::Brightness;
    for (int v : { -1, 101, 0x7FFFFFFF, int(0x80000000) }) {
        r.value = v;
        Check(!Sent(r), "a brightness out of range");
    }
    r = {};
    r.verb = Verb::ApplyScene;
    Check(!Sent(r), "a scene without a name");
    for (wchar_t& c : r.name)
        c = L'a';
    Check(!Sent(r), "a name without an end");
    r = {};
    r.verb = Verb::ApplyScene;
    r.name[0] = 1;
    r.name[1] = L'x';
    Check(!Sent(r), "a ready scene's reference is not for others to send");
    r = {};
    r.name[0] = L'x';
    Check(!Sent(r), "a name where none belongs");

    // The text that comes back
    std::vector<wchar_t> long_text(remote::kMostText + 1, L'a');
    COPYDATASTRUCT text { remote::kTextMark, 5, long_text.data() };
    Check(!remote::ReadText(&text), "half a character");
    text.cbData = DWORD(long_text.size() * sizeof(wchar_t));
    Check(!remote::ReadText(&text), "too long");
    text.cbData = 4;
    Check(remote::ReadText(&text) == L"aa", "text");
    text.dwData = remote::kRequestMark;
    Check(!remote::ReadText(&text), "a request isn't text");
    Check(remote::StatusOf(true, 100) == 0x1164 && remote::StatusOf(false, 0) == 0x1000 && (remote::StatusOf(true, 500) & 0xFF) == 100, "the state in a number");

    // There and back, in this process
    HWND server = MessageWindow(L"LightswitchTestServer", Server), client = MessageWindow(L"LightswitchTestClient", Client);
    Request list;
    list.verb = Verb::ListScenes;
    COPYDATASTRUCT data { remote::kRequestMark, sizeof(list), &list };
    DWORD_PTR result = 0;
    Check(SendMessageTimeoutW(server, WM_COPYDATA, reinterpret_cast<WPARAM>(client), reinterpret_cast<LPARAM>(&data), SMTO_NORMAL, 2000, &result)
              && result == DWORD_PTR(remote::Answer::Done) && got == L"Evening\n\nOcean\n",
          "a request, its text and its answer");
    SendMessageTimeoutW(server, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_NORMAL, 2000, &result);
    Check(result == DWORD_PTR(remote::Answer::Refused) && !remote::OfThisUser(nullptr), "an asker that doesn't say who it is is refused");
    DestroyWindow(server);
    DestroyWindow(client);
    return failed;
}
