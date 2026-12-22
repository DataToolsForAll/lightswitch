// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* What each kind of smart light needs done to be taken over, lit, switched off and given back.
 * A driver belongs to one thread (its light's, see Link in SmartLights.cpp) and only answers
 * "did it work"; when and how often is decided there. */
#ifndef LIGHTING_NET_DRIVERS_HPP_
#define LIGHTING_NET_DRIVERS_HPP_

#include "Http.hpp"
#include "SmartLights.hpp"

#include <memory>

namespace net {

enum class Outcome
{
    Done,
    Again,   ///< it is there and asks for patience
    Missing, ///< the bridge is there, and doesn't have this lamp (or can't do what was asked)
    Failed,  ///< no answer
};

class Driver
{
public:
    virtual ~Driver() = default;
    /// Is it there, and the light (or bridge) that was added? Lit when it is, else what is wrong.
    virtual Condition Connect() = 0;
    /// Its state now, read before anything is changed
    virtual Outcome Look(const Stored& light, Before& now) = 0;
    /// Makes it ready for colors (after Look, and again after it was away)
    virtual Outcome Take(const Stored& light) = 0;
    /// `lit`: how many lights share this connection right now
    virtual Outcome Show(const Stored& light, const std::vector<uint32_t>& colors, bool again, size_t lit) = 0;
    virtual bool Dark(const Stored& light) = 0;
    virtual bool GiveBack(const Stored& light, const Before& before) = 0;
    /// While it is lit: still there, still listening?
    virtual Condition Check() = 0;
    /// Forgotten by the user: the light forgets its key too, where it can be asked to
    virtual void Forget() {}

    virtual unsigned Gap() const = 0;       ///< the least time between two Shows, in ms
    virtual unsigned Refresh() const = 0;   ///< the last colors are sent again after so many seconds (0: never)
    virtual bool Confirmed() const { return false; } ///< it says that it got what it was sent
    /// The light's data as Connect found it (name, LEDs), to be stored when it has changed
    virtual void Update(Stored& light) const = 0;

    void MoveTo(uint32_t new_ip) { ip = new_ip; }
    uint32_t Address() const { return ip; }
    /// The program ends: what is under way was cut off, what comes now gets a second at most
    void Hurry()
    {
        http.IgnoreStop();
        stop = nullptr;
        answer_ms = answer_ms < 1000 ? answer_ms : 1000;
    }

    static std::unique_ptr<Driver> Make(const Stored& light, std::optional<Secret> secret, const Options& options, HANDLE stop);

protected:
    Driver(uint32_t ip, const Options& options, HANDLE stop)
        : ip(ip), options(options), stop(stop), http(stop), answer_ms(options.answer_ms)
    {
    }
    Response Ask(const Request& request);

    uint32_t ip;
    const Options options;
    HANDLE stop;
    Http http;
    unsigned answer_ms;
};

// The questions a search asks too
Request WledQuestion(uint32_t ip, const Options& options);
Request HueQuestion(uint32_t ip, const Options& options);
Request HueLampsQuestion(uint32_t ip, const Options& options, const Secret& secret);
Request NanoleafQuestion(uint32_t ip, const Options& options, const std::string& token);

} // namespace net

#endif // LIGHTING_NET_DRIVERS_HPP_
