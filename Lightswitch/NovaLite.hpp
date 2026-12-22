// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#pragma once

#include "NovaLiteProtocol.hpp"

#include <functional>
#include <memory>
#include <string>

namespace nova
{

/**
 * A connection to Nova Lite's volume pipe (\\.\pipe\NovaLite.Volume), kept on a thread of its
 * own. Some headsets (the Arctis Nova Pro Wireless base station) tell Windows their volume range
 * is 0 dB to 0 dB, so Windows' volume of that endpoint always reads 100% and setting it does
 * nothing; Nova Lite sets the real volume and reports it here. While the pipe is missing (Nova
 * Lite not running) the thread sleeps until Windows says that it was made (PipeWatch), and
 * Current says nothing is known.
 *
 * `changed(headset)` is called on the client's thread whenever what Current or CurrentHeadset
 * returns may have changed (`headset` is true when the connection, active endpoint or headset
 * info/controls changed, false for a volume update alone).
 */
class Client
{
public:
    /// `pipe`: another name for the tests
    explicit Client(std::function<void(bool headset)> changed, const wchar_t* pipe = L"NovaLite.Volume");
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    /// Nova Lite's latest report while connected; nullopt while not connected or not yet told.
    /// For a moment after Set, the percent is the one set (reports of the steps on the way to it
    /// would move a slider back and forth).
    std::optional<Report> Current() const;

    /// Sends the volume (while connected); while it changes fast (a dragged slider), the latest
    /// at most every 40 ms. Mute is left to Windows, where it works for these headsets too.
    void Set(int percent);

    /// What Nova Lite last said about the headset itself (battery, noise control, sidetone);
    /// nullopt while not connected, or from a Nova Lite that doesn't say
    std::optional<Headset> CurrentHeadset() const;
    /// The headset's noise control ("off", "transparency", "anc") and sidetone (0-3), through
    /// Nova Lite (while connected; one that doesn't know these commands ignores them)
    void SetAnc(const std::string& mode);
    void SetSidetone(int level);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace nova
