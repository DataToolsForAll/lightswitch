// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What is shown for things this PC has, had or never had (Lightswitch/Availability.hpp). The menus
 * made from it: menus-tests.cpp. */

#include "Availability.hpp"
#include "Hotkeys.hpp"

#include <cstdio>

namespace {

int failed = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        failed++;
        std::printf("FAIL: availability: %s\n", what);
    }
}

} // namespace

int AvailabilityTests()
{
    using namespace availability;
    Check(Of(Hdr, 0, 0) == State::Never && Of(Hdr, Lights, Lights | Screen) == State::Never, "never there: left out");
    Check(Of(Hdr, 0, Hdr) == State::Away, "a monitor switched off for a moment: kept, greyed");
    Check(Of(Hdr, Hdr, 0) == State::Here && Of(Hdr, Hdr, Hdr) == State::Here, "there now, noted already or not");

    // Sold, says its owner
    Check(Without(Hdr, 0, Hdr | Lights) == Lights && Of(Hdr, 0, Without(Hdr, 0, Hdr | Lights)) == State::Never, "forgotten: as on a PC that never had it");
    Check(Without(Lights, 0, kEverything) == (Hdr | SeveralDisplays), "the last lighting device: no Razer one and no Universal Screen either");
    Check(Without(Screen, 0, Lights | Screen | Razer) == (Lights | Razer), "the screen alone: the other lights stay");
    Check(Without(Lights | Hdr, Lights | Razer, kEverything) == (Lights | Razer | SeveralDisplays), "what is there now isn't forgotten");

    // The first start after an update from a version that didn't remember
    Check(Inferred({}) == 0, "nothing set up says nothing");
    Check(Inferred({ .hdr_programs = true }) == Hdr && Inferred({ .backlight_in_hdr = true }) == Hdr, "set up for HDR: there was an HDR display");
    Check(Inferred({ .hdr_hotkey = true }) == Hdr && Inferred({ .razer_answers = true }) == Razer, "a shortcut for HDR, a Razer device's answers");
    Check(Inferred({ .device_switches = true }) == Lights, "a device's switch is stored once it was found");
    Check(Inferred({ .device_switches = true, .screen_switch = true }) == (Lights | Screen), "the Universal Screen's too");
    Check(Inferred({ .linked_displays = true }) == SeveralDisplays, "displays were linked: there were several");

    using hotkeys::Action;
    int ordinary = 0, all = 0;
    for (int i = 0; i < int(Action::Count); i++) {
        ordinary += hotkeys::RowApplies(Action(i), 0, false);
        all += hotkeys::RowApplies(Action(i), kEverything, true);
    }
    Check(ordinary == 1 && hotkeys::RowApplies(Action::MicMute, 0, false) && !hotkeys::RowApplies(Action::MonitorsOnOff, kEverything, false), "the Hotkeys window of an ordinary PC: the microphone's row");
    Check(all == int(Action::Count), "every row where there is everything");
    Check(hotkeys::RowApplies(Action::HdrOnOff, Hdr, false) && !hotkeys::RowApplies(Action::NextScene, Hdr, false) && hotkeys::RowApplies(Action::NextScene, Lights, false),
          "each with its own kind of device");
    return failed;
}
