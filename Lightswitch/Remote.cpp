// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Remote.hpp"

#include "RemoteControl.h"
#include "lighting/Log.hpp"
#include "lighting/ReadyScenes.hpp"

namespace remote {

namespace {

Answer Lights(lighting::Engine& engine, bool on)
{
    engine.SetMaster(on);
    hdrlog::Write("lsw: lights %s", on ? "on" : "off");
    return on && !engine.AnyDeviceSwitchedOn() ? Answer::NothingOn : Answer::Done;
}

/// The scenes' names to the asker's window, which waits for the answer to its own message and takes
/// this one meanwhile. Not for long: a program that asks and then hangs must not hold this one up.
Answer SendScenes(HWND to, const lighting::Engine& engine)
{
    std::wstring text;
    for (const auto& name : engine.ListPresets())
        text += name + L"\n";
    text += L"\n"; // (then the ready-made ones)
    for (const auto& ready : lighting::ready_scenes::All())
        text += ready.name + L"\n";
    if (text.size() > kMostText)
        text.resize(kMostText);
    COPYDATASTRUCT data { kTextMark, DWORD(text.size() * sizeof(wchar_t)), text.data() };
    DWORD_PTR taken = 0;
    if (SendMessageTimeoutW(to, WM_COPYDATA, WPARAM(0), reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &taken)
        && taken)
        return Answer::Done;
    hdrlog::Write("lsw: the list of scenes wasn't taken");
    return Answer::Refused;
}

Answer Do(HWND from, const Request& request, lighting::Engine& engine, bool& moved)
{
    switch (request.verb) {
    case Verb::ApplyScene: {
        const std::wstring scene = lighting::ready_scenes::ByName(engine.ListPresets(), request.name);
        if (scene.empty())
            return Answer::NoSuchScene;
        const auto result = engine.ApplyPreset(scene);
        moved = result != lighting::SceneResult::Failed;
        // (never a scene's name in the log)
        hdrlog::Write(moved ? "lsw: a scene applied" : "lsw: a scene couldn't be applied");
        return result == lighting::SceneResult::Applied ? Answer::Done
            : result == lighting::SceneResult::NothingOn ? Answer::NothingOn
                                                         : Answer::Refused;
    }
    case Verb::ListScenes:
        return SendScenes(from, engine);
    case Verb::LightsOn:
    case Verb::LightsOff:
        moved = true;
        return Lights(engine, request.verb == Verb::LightsOn);
    case Verb::LightsToggle:
        moved = true;
        return Lights(engine, !engine.GetMaster());
    case Verb::LightsStatus:
        return Answer(StatusOf(engine.GetMaster(), engine.GetLook().brightness));
    case Verb::Brightness: {
        lighting::Look look = engine.GetLook();
        look.brightness = request.value;
        engine.SetLook(look);
        moved = true;
        hdrlog::Write("lsw: lighting brightness %d%%", int(request.value));
        return Answer::Done;
    }
    default: break;
    }
    return Answer::NotUnderstood;
}

} // namespace

LRESULT Carry(HWND from, const COPYDATASTRUCT* data, lighting::Engine* engine, const std::function<void()>& changed,
              const std::function<Answer(Verb)>& monitors)
{
    const std::optional<Request> request = Read(data);
    if (!request)
        return LRESULT(Answer::NotUnderstood);
    if (!OfThisUser(from)) {
        hdrlog::Write("lsw: a request from a program of another user, or none that can be told, was refused");
        return LRESULT(Answer::Refused);
    }
    if (AboutMonitors(request->verb))
        return LRESULT(monitors ? monitors(request->verb) : Answer::NotUnderstood);
    if (!engine)
        return LRESULT(Answer::NoLighting);
    bool moved = false;
    const Answer answer = Do(from, *request, *engine, moved);
    if (moved && changed)
        changed();
    return LRESULT(answer);
}

} // namespace remote
