// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// lsw: HDR and the lighting from a command prompt, a script or a shortcut.
//
//   lsw hdr on | off | toggle
//   lsw hdr status [-m short | long | exitcode]
//   lsw scene list | <name>
//   lsw lights on | off | toggle | status
//   lsw brightness <0-100>
//   lsw monitors on | off | toggle | status
//
// The last four ask the running Lightswitch (Lights.cpp).
// "hdr" may be left out (lsw on, lsw status -m long). The exit codes are part of the contract
// scripts rely on; they are listed in the help text below.

#include "DisplayHdr.h"
#include "Lights.h"
#include "WinBuild.h"
#include "WinSdk.h"

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

// Exit codes
constexpr int kOk = 0;
constexpr int kNotAll = 1;        // on/off: a display stayed the other way; toggle: nothing changed, or not known
constexpr int kNothingSwitched = -1;
constexpr int kTooOld = -2;
constexpr int kBadCommandLine = 3;
// status -m exitcode
constexpr int kStatusOn = 0;
constexpr int kStatusOff = 1;
constexpr int kStatusUnavailable = 2;

constexpr char kHelp[] =
    "lsw " VERSION_STR " - switch HDR and the lighting from the command line (part of Lightswitch)\n"
    "\n"
    "  lsw hdr on               turn HDR on, on every display that can show it\n"
    "  lsw hdr off              turn HDR off everywhere\n"
    "  lsw hdr toggle           off if any display is in HDR, otherwise on\n"
    "  lsw hdr status           print whether HDR is on, off or unsupported\n"
    "      -m short             one word for the whole PC (the default)\n"
    "      -m long              that, then a line for each display\n"
    "      -m exitcode          no output; exit 0 when on, 1 when off, 2 when unsupported\n"
    "\n"
    "  lsw scene list           print the lighting scenes, saved and ready-made\n"
    "  lsw scene NAME           apply one, for example: lsw scene \"Warm white\"\n"
    "  lsw lights on            turn the lighting on (or off, or toggle)\n"
    "  lsw lights status        print whether it is on, and its brightness\n"
    "  lsw brightness 0-100     set the lighting's brightness\n"
    "\n"
    "  lsw monitors off         turn the PC's monitors off while a virtual display is used (a\n"
    "                           remote desktop program's); a question there confirms it.\n"
    "                           Experimental: switch it on in the settings menu first\n"
    "  lsw monitors on          turn them on again (or toggle, or status)\n"
    "\n"
    "Scenes, lights, brightness and monitors need Lightswitch to be running, signed in as the same user.\n"
    "\n"
    "The word \"hdr\" is optional (lsw on, lsw status -m long). Case does not matter, a mode\n"
    "may be shortened (-m l), and the option may be written --mode, -m=VALUE, /m or /mode:VALUE.\n"
    "\n"
    "Exit codes\n"
    "  on, off   0 every HDR display ended in the requested state, 1 one did not,\n"
    "            -1 no display could be switched\n"
    "  toggle    0 the state changed, 1 it did not or could not be read afterwards,\n"
    "            -1 no display has HDR or none switched\n"
    "  scene, lights, brightness\n"
    "            0 done, 1 done but no lighting device is switched on, 4 Lightswitch isn't\n"
    "            running or doesn't answer, 5 there is no scene of that name\n"
    "  monitors  0 done or under way, 4 as above, 6 no virtual display is used,\n"
    "            7 the monitors are off at their own buttons, or not connected,\n"
    "            8 the experimental option isn't switched on\n"
    "  any       3 the command line was not understood, -2 Windows is older than 10 version 1803\n";

/// Console output in UTF-8 (display names can be in any script), with the user's code page
/// put back on the way out
class Utf8Console
{
public:
    Utf8Console()
        : saved(GetConsoleOutputCP())
    {
        SetConsoleOutputCP(CP_UTF8);
    }
    ~Utf8Console()
    {
        std::fflush(stdout);
        if (saved != 0)
            SetConsoleOutputCP(saved);
    }

private:
    UINT saved;
};

std::string ToUtf8(std::wstring_view text)
{
    if (text.empty())
        return {};
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0)
        return {};
    std::string utf8(size_t(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), utf8.data(), bytes, nullptr, nullptr);
    return utf8;
}

std::wstring Folded(std::wstring_view text)
{
    std::wstring folded(text);
    std::transform(folded.begin(), folded.end(), folded.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    return folded;
}

/// "lo", "lon" and "long" all mean long; an empty word means nothing
bool IsShortFor(std::wstring_view typed, std::wstring_view word)
{
    return !typed.empty() && word.starts_with(typed);
}

const char* Word(hdrctl::State state)
{
    switch (state) {
    case hdrctl::State::On: return "on";
    case hdrctl::State::Off: return "off";
    case hdrctl::State::Unavailable: return "unsupported";
    }
    return "unknown";
}

int Refuse(const std::string& why)
{
    std::fprintf(stderr, "lsw: %s\n\n%s", why.c_str(), kHelp);
    return kBadCommandLine;
}

/// Why the displays that are not in the wanted state are not, as one line on stderr, for a
/// result other than kOk (stdout stays as documented: empty for on, off and toggle)
int Explain(int result, const char* what, const std::vector<hdrctl::SwitchStep>& steps, hdrctl::State wanted)
{
    std::string why;
    bool access_denied = false;
    for (const hdrctl::SwitchStep& step : steps) {
        if (step.after == wanted)
            continue;
        access_denied |= step.sent && !step.taken
            && (step.error == long(ERROR_ACCESS_DENIED) || step.colour_error == long(ERROR_ACCESS_DENIED));
        std::string part = ToUtf8(step.name) + ": ";
        if (step.before == hdrctl::State::Unavailable)
            part += "no HDR";
        else if (step.after == hdrctl::State::Unavailable)
            part += "no HDR reported afterwards";
        else if (!step.sent || step.taken || (!step.error && !step.colour_error))
            part += std::string("still ") + Word(step.after);
        else if (step.colour_error)
            part += "refused by Windows (error " + std::to_string(step.error) + ", then " + std::to_string(step.colour_error) + ")";
        else
            part += "refused by Windows (error " + std::to_string(step.error) + ")";
        why += (why.empty() ? "" : "; ") + part;
    }
    // Every display with HDR showed the wanted state when it was switched, yet the PC's state
    // read afterwards is still the old one
    bool has_hdr = std::any_of(steps.begin(), steps.end(),
                               [](const hdrctl::SwitchStep& s) { return s.before != hdrctl::State::Unavailable; });
    if (why.empty() && has_hdr)
        why = "Windows reports it unchanged";
    else if (why.empty())
        why = steps.empty() && hdrctl::ListScreens().empty() ? "Windows reports no display" : "No display has HDR";
    // (the usual cause of this refusal, seen with the screen locked; not the only possible one)
    if (access_denied)
        why += ". Windows refused the switch (error 5, access denied), usually because the lock screen or a screen saver is "
               "showing";
    std::fprintf(stderr, "lsw: %s. %s\n", what, why.c_str());
    return result;
}

int TurnAll(bool on)
{
    std::vector<hdrctl::SwitchStep> steps;
    hdrctl::State wanted = on ? hdrctl::State::On : hdrctl::State::Off;
    const char* what = on ? "HDR was not switched on" : "HDR was not switched off";
    if (!hdrctl::SwitchAll(on, &steps))
        return Explain(kNothingSwitched, what, steps, wanted);
    // Every display that has HDR counts, not only the first one that moved: what the displays
    // report now, which can be later than the switch's own reading. A display listed now is
    // judged by that, and one that reports no HDR now (one in Auto Color Management once HDR is
    // off, say) does not fail the command. A display Windows does not list now keeps the
    // switch's reading, so a refusal there still counts.
    bool not_all = false;
    std::vector<bool> listed(steps.size());
    for (const hdrctl::Screen& screen : hdrctl::ListScreens()) {
        for (size_t i = 0; i < steps.size(); ++i)
            if (steps[i].id == screen.id) {
                steps[i].after = screen.state;
                listed[i] = true;
            }
        // (a display that came in after the switch counts too)
        not_all |= screen.state != hdrctl::State::Unavailable && screen.state != wanted;
    }
    for (size_t i = 0; i < steps.size(); ++i)
        not_all |= !listed[i] && steps[i].before != hdrctl::State::Unavailable && steps[i].after != wanted;
    if (not_all)
        return Explain(kNotAll, on ? "HDR is not on everywhere" : "HDR is not off everywhere", steps, wanted);
    return kOk;
}

int FlipAll()
{
    std::vector<hdrctl::SwitchStep> steps;
    hdrctl::State before = hdrctl::SystemState();
    if (before == hdrctl::State::Unavailable)
        return Explain(kNothingSwitched, "HDR was not switched", steps, hdrctl::State::On);
    hdrctl::State wanted = before == hdrctl::State::Off ? hdrctl::State::On : hdrctl::State::Off;
    const char* what = wanted == hdrctl::State::On ? "HDR was not switched on" : "HDR was not switched off";
    if (!hdrctl::SwitchAll(wanted == hdrctl::State::On, &steps))
        return Explain(kNothingSwitched, what, steps, wanted);
    // Read the PC's state again: a display that refused the switch is not in SwitchAll's answer
    hdrctl::State after = hdrctl::SystemState();
    if (after == before)
        return Explain(kNotAll, what, steps, wanted);
    // No display with HDR now: a change too (a display in Auto Color Management reports none
    // once HDR is off), unless Windows could not be asked about the displays at all
    if (after == hdrctl::State::Unavailable) {
        bool complete = false;
        if (hdrctl::ListScreens(&complete).empty() || !complete) {
            std::fprintf(stderr, "lsw: HDR may not have switched. Windows could not report every display after the switch\n");
            return kNotAll;
        }
    }
    return kOk;
}

void PrintScreens()
{
    std::vector<hdrctl::Screen> screens = hdrctl::ListScreens();
    std::printf("\n%-4s %-12s %s\n", "#", "HDR", "Display");
    for (size_t n = 0; n < screens.size(); ++n)
        std::printf("%-4zu %-12s %s\n", n, Word(screens[n].state), ToUtf8(screens[n].name).c_str());
}

int Report(std::wstring_view mode)
{
    bool brief = mode.empty() || IsShortFor(mode, L"short");
    bool detailed = !brief && IsShortFor(mode, L"long");
    bool as_exit_code = !brief && !detailed && (mode == L"x" || IsShortFor(mode, L"exitcode"));
    if (!brief && !detailed && !as_exit_code)
        return Refuse("\"" + ToUtf8(mode) + "\" is not a status mode (short, long or exitcode)");

    hdrctl::State state = hdrctl::SystemState();
    if (state == hdrctl::State::Unavailable) {
        // (from a service, a task that runs without a sign-in, or SSH, Windows doesn't say)
        // (not in the way of a script that only wants the exit code)
        if (!as_exit_code && hdrctl::ListScreens().empty())
            std::fprintf(stderr, "lsw: Windows reports no display to this session, so this says nothing about HDR\n");
    }
    if (as_exit_code) {
        if (state == hdrctl::State::On)
            return kStatusOn;
        return state == hdrctl::State::Off ? kStatusOff : kStatusUnavailable;
    }
    std::printf("HDR: %s\n", Word(state));
    if (detailed)
        PrintScreens();
    return kOk;
}

/// The value of a mode option, from "-m long", "--mode=long", "/mode:long" and the like.
/// Advances `next` past a separate value. Nothing when `arg` is not a mode option.
std::optional<std::wstring> ModeOption(int argc, wchar_t** argv, int& next, bool& missing_value)
{
    std::wstring arg = Folded(argv[next]);
    size_t joiner = arg.find_first_of(L"=:");
    std::wstring name = arg.substr(0, joiner);
    if (name != L"-m" && name != L"--mode" && name != L"/m" && name != L"/mode")
        return std::nullopt;
    if (joiner != std::wstring::npos && joiner + 1 < arg.size())
        return arg.substr(joiner + 1);
    if (next + 1 >= argc) {
        missing_value = true;
        return std::wstring();
    }
    return Folded(argv[++next]);
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    Utf8Console console;
    if (!winbuild::AtLeast(winbuild::Minimum)) {
        std::fprintf(stderr, "lsw: this needs Windows 10 version 1803 or later\n");
        return kTooOld;
    }

    // The lighting's commands
    if (lights::Parsed parsed = lights::Parse(std::vector<std::wstring>(argv + std::min(argc, 1), argv + argc)); parsed.ours)
        return parsed.request ? lights::Run(*parsed.request) : Refuse(parsed.why);

    // Skip the optional "hdr" in front of the command
    int at = 1;
    if (at < argc && Folded(argv[at]) == L"hdr")
        ++at;
    if (at >= argc)
        return Refuse(at == 1 ? "no command given" : "\"hdr\" needs a command: on, off, toggle or status");

    std::wstring command = Folded(argv[at]);
    if (command == L"help" || command == L"-h" || command == L"--help" || command == L"/?") {
        std::fputs(kHelp, stdout);
        return kOk;
    }

    std::wstring mode;
    for (int next = at + 1; next < argc; ++next) {
        bool missing_value = false;
        std::optional<std::wstring> value = command == L"status" ? ModeOption(argc, argv, next, missing_value) : std::nullopt;
        if (!value)
            return Refuse("did not expect \"" + ToUtf8(argv[next]) + "\" here");
        if (missing_value)
            return Refuse("the mode option needs a value: short, long or exitcode");
        mode = *value;
    }

    if (command == L"on")
        return TurnAll(true);
    if (command == L"off")
        return TurnAll(false);
    if (command == L"toggle")
        return FlipAll();
    if (command == L"status")
        return Report(mode);
    return Refuse("\"" + ToUtf8(argv[at]) + "\" is not a command (on, off, toggle, status, scene, lights or brightness)");
}
