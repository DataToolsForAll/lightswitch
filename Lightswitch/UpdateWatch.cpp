// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "UpdateWatch.hpp"

#include "Lang.hpp"
#include "Settings.hpp"
#include "Update.hpp"
#include "UpdateWindow.hpp"
#include "lighting/Log.hpp"

#include <bcrypt.h>

#include <algorithm>
#include <ctime>
#include <memory>
#include <thread>

namespace update_watch {

using settings::VersionNote;
using update::Version;

namespace {

struct Answer
{
    update::Problem problem;
    update::Release release;
};

/// How often at most the timer is set for: a PC that slept meanwhile counts by its clock again
constexpr uint64_t kLongestTimerS = 6 * 3600;
constexpr UINT kFinishFirstMs = 5000, kFinishAgainMs = 20000;
constexpr int kFinishTries = 6;

std::wstring ExeFolder()
{
    std::wstring exe = settings::ExePath();
    return exe.substr(0, exe.find_last_of(L'\\'));
}

std::optional<Version> Noted(const std::wstring& text) { return Version::Parse(update::Utf8(text)); }

} // namespace

std::wstring KnownVersion()
{
    std::wstring found = settings::GetVersionNote(VersionNote::Found);
    std::optional<Version> version = Noted(found);
    return version && update::WorthTelling(update_window::OwnVersion(), *version, update::Utf8(settings::GetSkippedVersion()), "")
        ? update::Wide(version->Text())
        : std::wstring();
}

Watcher::Watcher(const Wiring& wiring_)
    : wiring(wiring_)
    , started(GetTickCount64())
{
    BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&luck), sizeof(luck), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    // (the folder without the note: a portable copy on a stick, cut off at another PC)
    if (!settings::GetVersionNote(VersionNote::Running).empty() || update::LeftOver(ExeFolder())) {
        finishing = kFinishTries;
        SetTimer(wiring.window, wiring.timer, kFinishFirstMs, nullptr);
    } else {
        Arm();
    }
}

void Watcher::SettingChanged()
{
    hdrlog::Write("Update: Tell me about new versions is %s", settings::GetTellVersions() ? "on" : "off");
    if (!finishing)
        Arm();
}

void Watcher::Arm()
{
    if (!settings::GetTellVersions()) {
        KillTimer(wiring.window, wiring.timer);
        return;
    }
    if (looking)
        return; // (OnMessage goes on)
    uint64_t last = failures ? failed_at : uint64_t(std::max(0ll, _wtoi64(settings::GetVersionNote(VersionNote::Looked).c_str())));
    uint64_t in = update::LookIn(uint64_t(time(nullptr)), last, failures, luck);
    uint64_t up = (GetTickCount64() - started) / 1000, settled = update::FirstLookAfter(luck);
    in = std::clamp<uint64_t>(std::max(in, settled > up ? settled - up : 0), 1, kLongestTimerS);
    SetTimer(wiring.window, wiring.timer, UINT(in * 1000), nullptr);
}

/// The update an earlier copy began: this copy is what came of it
std::optional<Notice> Watcher::Finish()
{
    std::optional<Notice> notice;
    std::wstring running = settings::GetVersionNote(VersionNote::Running);
    size_t space = running.find(L' ');
    std::optional<Version> to = space == std::wstring::npos ? std::nullopt : Noted(running.substr(space + 1));
    if (!said) {
        said = true;
        // (one cut off while it was still downloading needs no word: nobody saw it end)
        if (to && running.rfind(L"install ", 0) == 0) {
            bool there = update_window::OwnVersion().Compare(*to) >= 0;
            hdrlog::Write("Update: this is " VERSION_STR ", the update was to %s: %s", to->Text().c_str(), there ? "done" : "not done");
            // (this one's own number: it may have been updated again since, by hand)
            std::wstring name = update::Wide((there ? update_window::OwnVersion() : *to).Text());
            if (there)
                notice = { lang::Fill(T(L"Lightswitch was updated to %1"), { name }), T(L"Your settings are as they were."), false, false };
            else
                notice = { T(L"Lightswitch was not updated"),
                           lang::Fill(T(L"The update to %1 didn't get through, so this is the version you had. If Lightswitch also runs for "
                                        L"another user of this PC, quit it there first, then try again."),
                                      { name }),
                           true, true };
        }
    }
    bool clear = false;
    if (!update_window::IsOpen()) {
        clear = update::RemoveDownloads(update_window::DownloadBase());
        clear &= update::Recover(ExeFolder());
    }
    if (clear || --finishing <= 0) {
        // (what could not be deleted by now is tried again at the next update)
        if (!clear)
            hdrlog::Write("Update: some of its files could not be deleted");
        finishing = 0;
        if (!update_window::IsOpen())
            settings::SetVersionNote(VersionNote::Running, L"");
        Arm();
    } else {
        SetTimer(wiring.window, wiring.timer, kFinishAgainMs, nullptr);
    }
    return notice;
}

std::optional<Notice> Watcher::OnTimer()
{
    if (finishing)
        return Finish();
    KillTimer(wiring.window, wiring.timer);
    if (!settings::GetTellVersions() || looking)
        return std::nullopt;
    uint64_t last = failures ? failed_at : uint64_t(std::max(0ll, _wtoi64(settings::GetVersionNote(VersionNote::Looked).c_str())));
    if (update::LookIn(uint64_t(time(nullptr)), last, failures, luck) > 0) {
        Arm();
        return std::nullopt;
    }
    looking = true;
    hdrlog::Write("Update: the weekly look (Tell me about new versions is on)");
    HWND window = wiring.window;
    UINT message = wiring.message;
    std::thread([window, message] {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch weekly look");
        auto answer = std::make_unique<Answer>();
        std::atomic<bool> never { false };
        answer->problem = update::LookUp(update::TheSource(), never, answer->release);
        if (PostMessageW(window, message, 0, reinterpret_cast<LPARAM>(answer.get())))
            (void)answer.release(); // (OnMessage has it now)
    }).detach();
    return std::nullopt;
}

std::optional<Notice> Watcher::OnMessage(LPARAM lparam)
{
    std::unique_ptr<Answer> answer(reinterpret_cast<Answer*>(lparam));
    if (!answer || !looking)
        return std::nullopt;
    looking = false;
    uint64_t now = uint64_t(time(nullptr));
    std::optional<Notice> notice;
    if (answer->problem) {
        failures++;
        failed_at = now;
        hdrlog::Write("Update: the weekly look got no answer (%d); tried again later", int(answer->problem.error));
    } else {
        failures = 0;
        settings::SetVersionNote(VersionNote::Looked, std::to_wstring(now));
        const Version& own = update_window::OwnVersion();
        const Version& found = answer->release.version;
        std::wstring name = update::Wide(found.Text());
        bool newer = found.Compare(own) > 0;
        settings::SetVersionNote(VersionNote::Found, newer ? name : L"");
        bool tell = settings::GetTellVersions()
            && update::WorthTelling(own, found, update::Utf8(settings::GetSkippedVersion()), update::Utf8(settings::GetVersionNote(VersionNote::Told)));
        hdrlog::Write("Update: the latest release is %s; %s", found.Text().c_str(), tell ? "a notice says so" : "nothing to say");
        if (tell) {
            settings::SetVersionNote(VersionNote::Told, name);
            notice = { lang::Fill(T(L"Lightswitch %1 is out"), { name }), T(L"Click here to see what's new and to update."), false, true };
        }
    }
    Arm();
    return notice;
}

} // namespace update_watch
