// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "UpdateWindow.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "Settings.hpp"
#include "ShellRun.hpp"
#include "Update.hpp"
#include "lighting/Log.hpp"

#include <algorithm>
#include <ctime>
#include <memory>
#include <thread>

namespace update_window {

using info_window::Page;
using lang::Fill;
using update::Copy;
using update::Error;
using update::Problem;
using update::Release;
using update::Version;

namespace {

enum
{
    BTN_UPDATE = 100,
    BTN_PAGE,
    BTN_SKIP,
    BTN_CLOSE,
    BTN_CANCEL,
    BTN_AGAIN,
    BTN_COPY,
    CHK_TELL,
};

constexpr int kWidth = 460;
constexpr UINT kMsgStepDone = WM_APP + 1; ///< wParam: the step's number
constexpr UINT_PTR kTimerProgress = 1;
/// The installer has closed this copy long before; past this it is no longer waited for
constexpr uint32_t kInstallerWaitMs = 15 * 60 * 1000;

std::wstring Name(const Version& v) { return update::Wide(v.Text()); }

/// "1.8", megabytes as people read them
std::wstring Megabytes(uint64_t bytes)
{
    uint64_t tenths = (bytes * 10 + 524288) / 1048576;
    wchar_t point[4] = L".";
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, point, 4);
    return std::to_wstring(tenths / 10) + point + std::to_wstring(tenths % 10);
}

/// "14:35", in this PC's own time and form; empty when it can't be told
std::wstring ClockTime(uint64_t unix_time)
{
    ULARGE_INTEGER t;
    t.QuadPart = (unix_time + 11644473600ull) * 10000000ull;
    FILETIME ft = { t.LowPart, t.HighPart };
    SYSTEMTIME utc {}, local {};
    wchar_t text[64] = {};
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)
        || !GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, text, 64))
        return {};
    return text;
}

/// What went wrong and what to do, in words
std::wstring Say(const Problem& p)
{
    std::wstring code = std::to_wstring(p.detail);
    switch (p.error) {
    case Error::Offline:
        return T(L"GitHub can't be reached. Check your internet connection, then try again.");
    case Error::TimedOut:
        return T(L"GitHub didn't answer in time. Try again in a moment.");
    case Error::Tls:
        return T(L"The secure connection to GitHub was refused, because its certificate isn't valid on this PC. Check that the PC's date "
                 L"is right. A program or network that inspects secure connections can cause this too.");
    case Error::Proxy:
        return T(L"The network's proxy asks for a sign-in, which Lightswitch doesn't do. Open the release page in your browser instead.");
    case Error::RateLimited:
        if (std::wstring time = p.detail ? ClockTime(p.detail) : std::wstring(); !time.empty())
            return Fill(T(L"GitHub has had too many questions from your internet address, and answers again after %1. The release page "
                          L"works meanwhile."),
                        { time });
        return T(L"GitHub has had too many questions from your internet address. Try again in an hour. The release page works meanwhile.");
    case Error::Server:
        return Fill(T(L"GitHub answered with an error (%1). Try again later."), { code });
    case Error::Address:
        return T(L"The answer led to an address that isn't GitHub's, so Lightswitch stopped there.");
    case Error::Malformed:
        return T(L"The answer wasn't what GitHub sends. A network that asks for a sign-in in the browser can cause this.");
    case Error::TooBig:
    case Error::Truncated:
        return T(L"The download didn't have the size it should have, so it was deleted. Try again.");
    case Error::NoFiles:
        return T(L"The files of this version are not all on GitHub yet. Try again later.");
    case Error::Checksum:
        return T(L"The download is not the file that was published (its checksum is different), so it was deleted. Try again. If it happens "
                 L"again, don't install that file.");
    case Error::OtherVersion:
        return T(L"The download is of another version than the release says, so it was not used.");
    case Error::Signature:
        return T(L"The download isn't signed by its publisher, so it was not used.");
    case Error::Disk:
        if (p.detail == ERROR_VIRUS_INFECTED || p.detail == ERROR_VIRUS_DELETED)
            return T(L"An antivirus program stopped the download. If you trust Lightswitch, allow it there, then try again.");
        return Fill(T(L"A file couldn't be written or read (error %1). Check that there is free space on the drive."), { code });
    case Error::ReadOnly:
        return T(L"The folder Lightswitch runs from can't be changed.");
    case Error::InUse:
        return Fill(T(L"A program file couldn't be replaced (error %1), so all of them were left as they were. Another program, such as an "
                      L"antivirus, may be using it."),
                    { code });
    case Error::Archive:
        return T(L"The zip couldn't be read, so nothing was changed.");
    case Error::NotStarted:
        return Fill(T(L"The new version couldn't be started (error %1). An antivirus program may have stopped it."), { code });
    case Error::Refused:
        return T(L"Administrator rights were not given.");
    case Error::Installer:
        if (p.detail == 5)
            return T(L"Lightswitch is still running, perhaps for another user of this PC. Quit it there, then try again.");
        if (p.detail == 2)
            return T(L"The installer refused the folder Lightswitch is in. Uninstall Lightswitch, then install the new version from the "
                     L"release page. Your settings stay.");
        return Fill(T(L"The installer stopped with code %1."), { code });
    case Error::None:
    case Error::Cancelled:
        break;
    }
    return {};
}

Page::Choice TellChoice(bool tell) { return { CHK_TELL, T(L"&Tell me about new versions (asks GitHub once a week)"), tell }; }

} // namespace

//---------------------------------------------------------------------------------------------
// This copy

const Version& OwnVersion()
{
    static const Version own = Version::Parse(VERSION_STR).value_or(Version {});
    return own;
}

std::wstring DownloadBase() { return hdrlog::Folder(); }

ThisCopy LookAtThisCopy()
{
    ThisCopy here;
    here.exe = settings::ExePath();
    here.folder = here.exe.substr(0, here.exe.find_last_of(L'\\'));
    auto same_folder = [](std::wstring a, std::wstring b) {
        for (std::wstring* s : { &a, &b }) {
            wchar_t whole[1024] = {};
            DWORD n = GetLongPathNameW(s->c_str(), whole, 1024);
            if (n && n < 1024)
                *s = whole;
            while (!s->empty() && s->back() == L'\\')
                s->pop_back();
        }
        return !a.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
    };
    // The folder the installer recorded: only an administrator can write that
    wchar_t installed[1024] = {};
    DWORD bytes = sizeof(installed);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Lightswitch", L"InstallLocation",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, installed, &bytes)
            == ERROR_SUCCESS
        && same_folder(installed, here.folder)) {
        here.copy = Copy::Installed;
        return here;
    }
    bool record = GetFileAttributesW((here.folder + L"\\install.json").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (std::wstring app = update::ScoopApp(here.exe, record); !app.empty()) {
        here.copy = Copy::Scoop;
        // (installed for all users, it lies below ProgramData)
        wchar_t everyone[MAX_PATH] = {};
        DWORD n = GetEnvironmentVariableW(L"ProgramData", everyone, MAX_PATH);
        bool global = n && n < MAX_PATH && _wcsnicmp(here.exe.c_str(), everyone, n) == 0 && here.exe[n] == L'\\';
        here.scoop_command = update::ScoopCommand(app, global);
        return here;
    }
    here.can_replace = !update::CanReplaceIn(here.folder);
    return here;
}

//---------------------------------------------------------------------------------------------
// The pages

Page LookingPage()
{
    Page page;
    page.heading = T(L"Looking for a new version");
    page.text = T(L"Asking GitHub for the latest release.");
    page.percent = -1;
    page.buttons = { { BTN_CANCEL, T(L"Cancel") } };
    page.closes = BTN_CANCEL;
    return page;
}

Page LookFailedPage(const Problem& problem)
{
    Page page;
    page.heading = T(L"Couldn't look for a new version");
    page.text = Say(problem);
    page.buttons = { { BTN_AGAIN, T(L"Try &again") }, { BTN_PAGE, T(L"&Release page") }, { BTN_CLOSE, T(L"Close") } };
    page.closes = BTN_CLOSE;
    return page;
}

Page UpToDatePage(const Version& own, const Release& latest, bool tell)
{
    Page page;
    page.heading = T(L"Lightswitch is up to date");
    page.text = own.SameRelease(latest.version) ? Fill(T(L"You have version %1, the latest one."), { Name(own) })
                                                : Fill(T(L"You have version %1. The latest release is %2."), { Name(own), Name(latest.version) });
    page.choices = { TellChoice(tell) };
    page.buttons = { { BTN_PAGE, T(L"&Release page") }, { BTN_CLOSE, T(L"Close") } };
    page.enter = BTN_CLOSE;
    page.closes = BTN_CLOSE;
    return page;
}

Page FoundPage(const Version& own, const Release& release, const ThisCopy& here, bool tell)
{
    Page page;
    page.heading = Fill(T(L"Lightswitch %1 is out"), { Name(release.version) });
    page.text = Fill(T(L"You have version %1."), { Name(own) });
    page.long_label = T(L"What's new:");
    page.long_text = release.notes;
    std::optional<update::Files> files = here.copy == Copy::Scoop ? std::nullopt : update::PickFiles(release, here.copy, update::TheSource().rules.allowed);
    if (here.copy == Copy::Scoop) {
        page.text += L"\n\n";
        page.text += T(L"This copy was installed with Scoop, which updates it. Quit Lightswitch, then run this command:");
        page.command = here.scoop_command;
        page.buttons.push_back({ BTN_COPY, T(L"&Copy command") });
    } else if (here.copy == Copy::Portable && !here.can_replace) {
        page.text += L"\n\n";
        page.text += T(L"Lightswitch can't update itself here, because the folder it runs from can't be changed. Get the new version from the "
                       L"release page.");
    } else if (!files) {
        page.text += L"\n\n";
        page.text += Say({ Error::NoFiles });
    } else {
        std::wstring size = Megabytes(files->package.size);
        page.small_print = here.copy == Copy::Installed
            ? Fill(T(L"Update now downloads the installer from GitHub (%1 MB) and checks that it is the file published there, by its size and "
                     L"its SHA-256 checksum. Windows then asks for administrator rights. Lightswitch closes for a moment and starts again. "
                     L"Your settings stay."),
                   { size })
            : Fill(T(L"Update now downloads the zip from GitHub (%1 MB) and checks that it is the file published there, by its size and its "
                     L"SHA-256 checksum. It then replaces the program's files in this folder and starts Lightswitch again. Your settings stay."),
                   { size });
        page.small_print += L"\n\n";
        page.small_print += update::signature_required
            ? T(L"The publisher's signature is checked too.")
            : here.copy == Copy::Installed
            ? T(L"The files are not code signed yet: Windows says the publisher is unknown, and the check can't tell whether the release "
                L"itself was tampered with on GitHub.")
            : T(L"The files are not code signed yet: the check can't tell whether the release itself was tampered with on GitHub.");
        page.buttons.push_back({ BTN_UPDATE, T(L"&Update now") });
    }
    page.choices = { TellChoice(tell) };
    page.buttons.push_back({ BTN_PAGE, T(L"&Release page") });
    page.buttons.push_back({ BTN_SKIP, T(L"&Skip this version") });
    page.buttons.push_back({ BTN_CLOSE, T(L"Not now") });
    page.closes = BTN_CLOSE;
    return page;
}

Page DownloadingPage(const Release& release, uint64_t size)
{
    Page page;
    page.heading = Fill(T(L"Downloading Lightswitch %1"), { Name(release.version) });
    page.text = Fill(T(L"%1 of %2 MB"), { Megabytes(0), Megabytes(size) });
    page.percent = 0;
    page.buttons = { { BTN_CANCEL, T(L"Cancel") } };
    page.closes = BTN_CANCEL;
    return page;
}

Page InstallingPage(const Release& release, const ThisCopy& here)
{
    Page page;
    page.heading = Fill(T(L"Updating to Lightswitch %1"), { Name(release.version) });
    page.text = here.copy == Copy::Installed
        ? T(L"The download was checked. Say yes when Windows asks for administrator rights. Lightswitch then closes, and starts again by "
            L"itself within a minute.")
        : T(L"The download was checked. The program's files are being replaced.");
    page.percent = -1;
    return page;
}

Page FailedPage(const Version& own, const Problem& problem)
{
    Page page;
    page.heading = T(L"Lightswitch was not updated");
    page.text = Say(problem) + L"\n\n" + Fill(T(L"You still have version %1, and your settings are as they were."), { Name(own) });
    page.buttons = { { BTN_AGAIN, T(L"Try &again") }, { BTN_PAGE, T(L"&Release page") }, { BTN_CLOSE, T(L"Close") } };
    page.closes = BTN_CLOSE;
    return page;
}

//---------------------------------------------------------------------------------------------
// The steps

namespace {

/// What a worker and the window share. The window may be gone before the worker is done: the
/// worker then finds `cancel` set, cleans up and ends.
struct Job
{
    std::atomic<bool> cancel { false };
    std::atomic<bool> one_done { false }; ///< the worker or the window is done; the other clears up
    HWND window = nullptr;
    int number = 0;
    update::Progress progress;
    // Written by the worker, read by the window after kMsgStepDone
    Problem problem;
    Release release;
    update::Held held;
};

const char* LogName(Error e)
{
    static const char* const names[] = { "done", "cancelled", "offline", "timed out", "certificate refused", "proxy sign-in", "rate limited",
                                         "server error", "address not allowed", "malformed answer", "too big", "cut short", "files missing",
                                         "wrong checksum", "another version", "no valid signature", "disk error", "folder can't be changed",
                                         "file in use", "bad zip", "not started", "administrator rights refused", "installer failed" };
    return size_t(e) < std::size(names) ? names[size_t(e)] : "?";
}

class Flow
{
public:
    explicit Flow(const std::function<void()>& tell_changed_)
        : tell_changed(tell_changed_)
        , here(LookAtThisCopy())
    {
    }

    bool Run()
    {
        if (!window.Create(T(L"Lightswitch — New version"), kWidth)) {
            hdrlog::Write("Update: the window can't be made (error %lu); opening the release page", GetLastError());
            shell_run::OpenAsUser(app_ids::web_releases);
            return false;
        }
        window.on_press = [this](int id) { return Press(id); };
        window.on_message = [this](UINT message, WPARAM wparam, LPARAM) { return Message(message, wparam); };
        Look();
        shown = window.Handle();
        window.Run();
        shown = nullptr;
        job->cancel = true;
        // The program quits while its files are being replaced: that comes to an end first (a second or so)
        if (step == Step::Install && here.copy == Copy::Portable)
            for (int i = 0; i < 500 && !job->one_done; i++)
                Sleep(20);
        // Closed just as the download was done, before it was put to use
        if (step == Step::Download && job->one_done.exchange(true))
            ClearAway(*job);
        return restarted;
    }

    static inline HWND shown = nullptr;

private:
    const std::function<void()>& tell_changed;
    ThisCopy here;
    info_window::Window window;
    std::shared_ptr<Job> job;
    int steps = 0;
    Release release;
    enum class Step
    {
        Look,
        Download,
        Install,
    } step = Step::Look;
    bool restarted = false;

    /// Runs `work` on a thread of its own; Message hears of its end
    template<typename Work>
    void Start(Step next, Work work)
    {
        step = next;
        auto started = std::make_shared<Job>();
        if (job)
            started->held = std::move(job->held); // (a checked download goes on to its installation)
        job = started;
        job->window = window.Handle();
        job->number = ++steps;
        std::thread([started, next, work = std::move(work)] {
            SetThreadDescription(GetCurrentThread(), L"Lightswitch update");
            started->problem = work(*started);
            if (started->one_done.exchange(true) && next == Step::Download)
                ClearAway(*started);
            PostMessageW(started->window, kMsgStepDone, WPARAM(started->number), 0);
        }).detach();
    }

    void Look()
    {
        hdrlog::Write("Update: asking GitHub for the latest release");
        window.Set(LookingPage());
        Start(Step::Look, [](Job& j) { return update::LookUp(update::TheSource(), j.cancel, j.release); });
    }

    void Download()
    {
        std::optional<update::Files> files = update::PickFiles(release, here.copy, update::TheSource().rules.allowed);
        uint64_t size = files ? files->package.size : 0;
        hdrlog::Write("Update: downloading %s (%llu bytes)", update::PackageName(release, here.copy).c_str(), size);
        window.Set(DownloadingPage(release, size));
        SetTimer(window.Handle(), kTimerProgress, 100, nullptr);
        Start(Step::Download, [release = release, copy = here.copy](Job& j) {
            settings::SetVersionNote(settings::VersionNote::Running, L"download " + Name(release.version));
            Problem p = update::Download(update::TheSource(), release, OwnVersion(), copy, DownloadBase(), j.cancel, j.progress, j.held);
            // (nothing left of it, nor of another begun since: nothing to clear away at the next start)
            if (p && GetFileAttributesW((DownloadBase() + L"\\Update").c_str()) == INVALID_FILE_ATTRIBUTES)
                settings::SetVersionNote(settings::VersionNote::Running, L"");
            return p;
        });
    }

    void Install()
    {
        window.Set(InstallingPage(release, here));
        settings::SetVersionNote(settings::VersionNote::Running, L"install " + Name(release.version));
        if (here.copy == Copy::Installed)
            Start(Step::Install, RunInstaller);
        else
            Start(Step::Install, [release = release, here = here](Job& j) { return Replace(j, release, here); });
    }

    /// The download is of no more use. What can't be deleted yet is noted for the next start, as a mere
    /// download: how the update went has been said.
    static void ClearAway(Job& j, bool installing = false)
    {
        size_t bar = j.held.path.find_last_of(L'\\');
        std::wstring folder = bar == std::wstring::npos ? std::wstring() : j.held.path.substr(0, bar);
        j.held = {};
        bool gone = update::RemoveDownload(folder);
        if (gone || installing)
            settings::SetVersionNote(settings::VersionNote::Running, gone ? L"" : L"download");
    }

    /* The installer, by the path of the very file that was checked and is still held (nobody can
     * change or swap it). It asks this copy to quit, replaces the files and starts the new version
     * as this user; so this waits only for a refusal or a failure, and ends with the program. */
    static Problem RunInstaller(Job& j)
    {
        std::wstring arguments = L"/S";
        // A silent run would put a Start menu shortcut back that someone chose not to have
        wchar_t everyone[MAX_PATH] = {};
        DWORD n = GetEnvironmentVariableW(L"ProgramData", everyone, MAX_PATH);
        if (n && n < MAX_PATH
            && GetFileAttributesW((std::wstring(everyone) + L"\\Microsoft\\Windows\\Start Menu\\Programs\\Lightswitch.lnk").c_str())
                == INVALID_FILE_ATTRIBUTES)
            arguments += L" /NOSTARTMENU";
        wchar_t system32[MAX_PATH] = {};
        GetSystemDirectoryW(system32, MAX_PATH);
        hdrlog::Write("Update: checked; asking for administrator rights to run the installer");
        unsigned long exit_code = ~0ul, error = 0;
        bool ended = shell_run::RunElevated(j.held.path, arguments, system32, true, false, kInstallerWaitMs, &exit_code, &error);
        Problem p;
        if (error == ERROR_CANCELLED)
            p = { Error::Refused };
        else if (error)
            p = { Error::NotStarted, error };
        else if (!ended || (exit_code != 0 && exit_code != 6))
            p = { Error::Installer, ended ? exit_code : ERROR_TIMEOUT };
        ClearAway(j, true);
        return p;
    }

    /// The portable copy: its files replaced, and the new program started, which waits for this one
    static Problem Replace(Job& j, const Release& release, const ThisCopy& here)
    {
        if (j.cancel)
            return { Error::Cancelled };
        update::Swap swap(here.folder);
        Problem p = update::ReplaceFiles(j.held, release, here.exe, swap);
        if (!p) {
            hdrlog::Write("Update: the program's files are replaced; starting the new version");
            // (quit meanwhile: the new version is there at the next start)
            if (j.cancel)
                return { Error::Cancelled };
            p = update::StartNewCopy(here.exe, L"--updated " + std::to_wstring(GetCurrentProcessId()));
            if (p && !swap.Undo())
                hdrlog::Write("Update: not all of the earlier files could be put back; the next start tries again");
        }
        if (p)
            ClearAway(j, true);
        return p;
    }

    bool Message(UINT message, WPARAM wparam)
    {
        if (message == WM_TIMER) {
            uint64_t done = job->progress.done, total = job->progress.total;
            if (step == Step::Download && total)
                window.SetProgress(int(done * 100 / total), Fill(T(L"%1 of %2 MB"), { Megabytes(done), Megabytes(total) }));
            return false;
        }
        if (message != kMsgStepDone || !job || int(wparam) != job->number)
            return false;
        KillTimer(window.Handle(), kTimerProgress);
        Problem p = job->problem;
        if (p.error == Error::Cancelled)
            return true;
        if (p)
            hdrlog::Write("Update: %s failed: %s (%llu)", step == Step::Look ? "the look" : step == Step::Download ? "the download" : "the installation",
                          LogName(p.error), static_cast<unsigned long long>(p.detail));
        switch (step) {
        case Step::Look:
            if (p) {
                window.Set(LookFailedPage(p));
                return false;
            }
            release = std::move(job->release);
            Seen();
            return false;
        case Step::Download:
            if (p)
                window.Set(FailedPage(OwnVersion(), p));
            else
                Install();
            return false;
        case Step::Install:
            if (p) {
                window.Set(FailedPage(OwnVersion(), p));
                return false;
            }
            // Portable: the new copy waits for this one to end. (Installed: the installer has
            // replaced nothing this copy runs from, or it would have closed it; a new start shows
            // what is there.)
            restarted = here.copy == Copy::Portable;
            return true;
        }
        return false;
    }

    /// GitHub has answered
    void Seen()
    {
        bool newer = release.version.Compare(OwnVersion()) > 0;
        std::wstring name = Name(release.version);
        hdrlog::Write("Update: the latest release is %s; this is " VERSION_STR " (%s)", release.version.Text().c_str(),
                      here.copy == Copy::Installed ? "installed" : here.copy == Copy::Scoop ? "Scoop" : "portable");
        settings::SetVersionNote(settings::VersionNote::Looked, std::to_wstring(time(nullptr)));
        settings::SetVersionNote(settings::VersionNote::Found, newer ? name : L"");
        if (newer) // (seen here: a notice about it would say nothing new)
            settings::SetVersionNote(settings::VersionNote::Told, name);
        bool tell = settings::GetTellVersions();
        window.Set(newer ? FoundPage(OwnVersion(), release, here, tell) : UpToDatePage(OwnVersion(), release, tell));
    }

    bool Press(int id)
    {
        switch (id) {
        case BTN_UPDATE:
            Download();
            return false;
        case BTN_AGAIN:
            Look();
            return false;
        case BTN_PAGE:
            if (!shell_run::OpenAsUser(app_ids::web_releases))
                hdrlog::Write("Update: the browser couldn't be opened");
            return false;
        case BTN_COPY:
            CopyCommand();
            return false;
        case BTN_SKIP:
            settings::SetSkippedVersion(Name(release.version));
            return true;
        case CHK_TELL:
            settings::SetTellVersions(window.Ticked(CHK_TELL));
            tell_changed();
            return false;
        case BTN_CANCEL:
        case BTN_CLOSE:
            return true;
        default:
            return false;
        }
    }

    void CopyCommand()
    {
        size_t bytes = (here.scoop_command.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        void* text = memory ? GlobalLock(memory) : nullptr;
        if (text) {
            memcpy(text, here.scoop_command.c_str(), bytes);
            GlobalUnlock(memory);
        }
        bool taken = false;
        if (text && OpenClipboard(window.Handle())) {
            EmptyClipboard();
            taken = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
            CloseClipboard();
        }
        if (memory && !taken)
            GlobalFree(memory);
        if (taken)
            window.SetButtonText(BTN_COPY, T(L"Copied"));
    }
};

} // namespace

bool IsOpen() { return Flow::shown != nullptr; }

bool Show(const std::function<void()>& tell_changed)
{
    if (Flow::shown) {
        SetForegroundWindow(Flow::shown);
        return false;
    }
    Flow flow(tell_changed);
    return flow.Run();
}

} // namespace update_window
