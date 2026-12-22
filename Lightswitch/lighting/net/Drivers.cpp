// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Drivers.hpp"

#include "Udp.hpp"

#include <algorithm>
#include <map>
#include <utility>

namespace net {

Request WledQuestion(uint32_t ip, const Options& options)
{
    Request r;
    r.ip = ip;
    r.port = options.wled_port;
    r.path = "/json/si"; // (state and info)
    r.timeout_ms = options.answer_ms;
    return r;
}

Request HueQuestion(uint32_t ip, const Options& options)
{
    Request r;
    r.ip = ip;
    r.port = options.hue_port;
    r.tls = options.hue_tls;
    r.path = "/api/0/config";
    r.timeout_ms = options.answer_ms;
    return r;
}

Request HueLampsQuestion(uint32_t ip, const Options& options, const Secret& secret)
{
    Request r = HueQuestion(ip, options);
    r.path = "/clip/v2/resource/light";
    r.app_key = secret.key;
    r.pin = secret.pin;
    r.most = 1024 * 1024;
    return r;
}

Request NanoleafQuestion(uint32_t ip, const Options& options, const std::string& token)
{
    Request r;
    r.ip = ip;
    r.port = options.nanoleaf_port;
    r.path = "/api/v1/" + token + "/";
    r.most = 256 * 1024;
    r.timeout_ms = options.answer_ms;
    return r;
}

Response Driver::Ask(const Request& request)
{
    Request r = request;
    r.ip = ip;
    r.timeout_ms = answer_ms;
    return http.Send(r);
}

namespace {

Condition NoAnswer(const Response& r)
{
    return r.problem == Response::Problem::WrongKey ? Condition::WrongKey : Condition::NotReachable;
}

//---------------------------------------------------------------------------------------------

/* WLED takes colors by UDP on top of whatever it does and goes back to that by itself a few
 * seconds after the last ones: its own settings and state are never touched, except to switch
 * it off when it goes dark with the PC. */
class WledDriver final : public Driver
{
public:
    WledDriver(const Stored& light, const Options& options, HANDLE stop) : Driver(light.ip, options, stop), id(light.id) {}

    Condition Connect() override
    {
        Response r = Ask(WledQuestion(ip, options));
        if (!r.Ok())
            return NoAnswer(r);
        auto read = wled::ReadInfo(r.body);
        if (!read || read->id != id)
            return Condition::NotReachable; // (another device has the address now)
        info = *read;
        return udp.Open() ? Condition::Lit : Condition::NotReachable;
    }
    Outcome Look(const Stored&, Before& now) override
    {
        now = {};
        now.on = info.on;
        return Outcome::Done;
    }
    Outcome Take(const Stored&) override { return Outcome::Done; }
    Outcome Show(const Stored&, const std::vector<uint32_t>& colors, bool, size_t) override
    {
        for (const auto& packet : wled::Frame(wled::Spread(colors, info), kSeconds))
            if (!udp.Send(ip, info.udp_port, packet))
                return Outcome::Failed;
        return Outcome::Done;
    }
    bool Dark(const Stored&) override { return Switch(false); }
    bool GiveBack(const Stored&, const Before& before) override
    {
        bool done = before.on == info.on || Switch(before.on);
        udp.Send(ip, info.udp_port, wled::Release());
        udp.Send(ip, info.udp_port, wled::Release()); // (one may get lost; its own time limit is the last resort)
        return done;
    }
    Condition Check() override
    {
        Response r = Ask(WledQuestion(ip, options));
        auto read = r.Ok() ? wled::ReadInfo(r.body) : std::nullopt;
        if (!read || read->id != id)
            return NoAnswer(r);
        return read->live ? Condition::Lit : Condition::NotListening;
    }
    unsigned Gap() const override { return 33; }
    unsigned Refresh() const override { return 2; }
    void Update(Stored& light) const override
    {
        light.leds = info.width ? info.width : info.leds;
        light.rows = info.width ? info.height : 1;
        if (!info.name.empty())
            light.name = info.name;
    }

private:
    static constexpr uint8_t kSeconds = 5;
    bool Switch(bool on)
    {
        Request r = WledQuestion(ip, options);
        r.method = L"POST";
        r.path = "/json/state";
        r.body = on ? "{\"on\":true}" : "{\"on\":false}";
        if (!Ask(r).Ok())
            return false;
        info.on = on;
        if (!on)
            udp.Send(ip, info.udp_port, wled::Release());
        return true;
    }
    const std::string id;
    wled::Info info;
    Udp udp;
};

//---------------------------------------------------------------------------------------------

/* A Hue bridge and those of its lamps that were added. The bridge passes on about ten commands
 * a second to all lamps together, so each command carries a fade as long as the wait until the
 * lamp's next one: motion stays smooth, only slower to follow. (The fast "entertainment"
 * stream needs DTLS with a pre-shared key, which Windows' Schannel doesn't offer to
 * programs, an area set up for it in the Hue app, and the bridge to itself.) */
class HueDriver final : public Driver
{
public:
    HueDriver(const Stored& light, const Secret& secret, const Options& options, HANDLE stop)
        : Driver(light.ip, options, stop), secret(secret)
    {
    }

    Condition Connect() override
    {
        Response r = Ask(HueLampsQuestion(ip, options, secret));
        if (r.problem == Response::Problem::None && hue::KeyRefused(r.status))
            return Condition::NotPaired;
        auto read = r.Ok() ? hue::ReadLights(r.body) : std::nullopt;
        if (!read)
            return NoAnswer(r);
        lamps.clear();
        for (auto& l : *read)
            lamps[l.id] = { l, std::nullopt };
        return Condition::Lit;
    }
    Outcome Look(const Stored& light, Before& now) override
    {
        Request r = HueLampsQuestion(ip, options, secret);
        r.path += "/" + light.id;
        Response answer = Ask(r);
        auto read = answer.Ok() ? hue::ReadLights(answer.body) : std::nullopt;
        if (!read)
            return Judge(answer);
        if (read->size() != 1 || read->front().id != light.id)
            return Outcome::Missing;
        lamps[light.id] = { read->front(), std::nullopt };
        now = read->front().now;
        return Outcome::Done;
    }
    Outcome Take(const Stored& light) override { return lamps.count(light.id) ? Outcome::Done : Outcome::Missing; }
    Outcome Show(const Stored& light, const std::vector<uint32_t>& colors, bool again, size_t lit) override
    {
        auto it = lamps.find(light.id);
        if (it == lamps.end())
            return Outcome::Missing;
        auto& [lamp, was] = it->second;
        if (again)
            was.reset();
        hue::Shown to = hue::ToShow(colors, lamp);
        std::string change = hue::Change(was, to, lamp, int(std::clamp<size_t>(100 * lit + 100, 200, 1500)));
        if (change.empty())
            return Outcome::Done;
        Response r = Put(light, change);
        if (r.Ok()) {
            was = to;
            return Outcome::Done;
        }
        was.reset(); // (what the lamp took of it isn't known)
        return Judge(r);
    }
    bool Dark(const Stored& light) override
    {
        auto it = lamps.find(light.id);
        if (it == lamps.end() || !PutPatiently(light, hue::Change(std::nullopt, {}, it->second.first, 400)))
            return false;
        it->second.second = hue::Shown {};
        return true;
    }
    bool GiveBack(const Stored& light, const Before& before) override
    {
        auto it = lamps.find(light.id);
        if (it == lamps.end())
            return false;
        bool first = true;
        for (const auto& put : hue::GiveBack(before, it->second.first)) {
            if (!std::exchange(first, false))
                Nap(50);
            if (!PutPatiently(light, put))
                return false;
        }
        return true;
    }
    Condition Check() override
    {
        // (with the key: the certificate is checked, and the key still being known)
        Request r = HueLampsQuestion(ip, options, secret);
        if (!lamps.empty())
            r.path += "/" + lamps.begin()->first;
        Response answer = Ask(r);
        if (answer.problem == Response::Problem::None && hue::KeyRefused(answer.status))
            return Condition::NotPaired;
        return answer.problem == Response::Problem::None && answer.status < 500 ? Condition::Lit : NoAnswer(answer);
    }
    unsigned Gap() const override { return 100; }
    unsigned Refresh() const override { return 0; }
    bool Confirmed() const override { return true; }
    void Update(Stored& light) const override
    {
        auto it = lamps.find(light.id);
        if (it == lamps.end())
            return;
        light.leds = std::max(1u, it->second.first.points);
        if (!it->second.first.name.empty())
            light.name = it->second.first.name;
    }

private:
    static Outcome Judge(const Response& r)
    {
        if (r.problem != Response::Problem::None || hue::KeyRefused(r.status))
            return Outcome::Failed;
        return r.status == 429 || r.status >= 500 ? Outcome::Again : Outcome::Missing;
    }
    Response Put(const Stored& light, const std::string& body)
    {
        Request r = HueLampsQuestion(ip, options, secret);
        r.method = L"PUT";
        r.path += "/" + light.id;
        r.body = body;
        return Ask(r);
    }
    void Nap(unsigned ms) const
    {
        if (stop)
            WaitForSingleObject(stop, ms);
        else
            Sleep(ms);
    }
    /// For what isn't sent again later: a bridge that says "too fast" is asked again
    bool PutPatiently(const Stored& light, const std::string& body)
    {
        for (int tries = 0;; tries++) {
            Response r = Put(light, body);
            if (r.Ok() || Judge(r) != Outcome::Again || tries == 3)
                return r.Ok();
            Nap(100);
        }
    }
    const Secret secret;
    std::map<std::string, std::pair<hue::Light, std::optional<hue::Shown>>> lamps;
};

//---------------------------------------------------------------------------------------------

class NanoleafDriver final : public Driver
{
public:
    NanoleafDriver(const Stored& light, const Secret& secret, const Options& options, HANDLE stop)
        : Driver(light.ip, options, stop), id(light.id), token(secret.key)
    {
    }

    Condition Connect() override
    {
        Response r = Ask(NanoleafQuestion(ip, options, token));
        if (r.problem == Response::Problem::None && (r.status == 401 || r.status == 403))
            return Condition::NotPaired;
        auto read = r.Ok() ? nanoleaf::ReadInfo(r.body) : std::nullopt;
        if (!read || read->id != id)
            return NoAnswer(r);
        info = *read;
        return udp.Open() ? Condition::Lit : Condition::NotReachable;
    }
    Outcome Look(const Stored&, Before& now) override
    {
        if (Connect() != Condition::Lit)
            return Outcome::Failed;
        now = info.now;
        return Outcome::Done;
    }
    Outcome Take(const Stored&) override
    {
        off = false;
        bool done = Put("/effects", nanoleaf::ControlRequest())
            && Put("/state", "{\"on\":{\"value\":true},\"brightness\":{\"value\":100}}");
        return done ? Outcome::Done : Outcome::Failed;
    }
    Outcome Show(const Stored& light, const std::vector<uint32_t>& colors, bool, size_t) override
    {
        if (off && Take(light) != Outcome::Done)
            return Outcome::Failed;
        return udp.Send(ip, options.nanoleaf_udp, nanoleaf::Frame(info.panels, colors, 1)) ? Outcome::Done : Outcome::Failed;
    }
    bool Dark(const Stored&) override
    {
        off = Put("/state", "{\"on\":{\"value\":false}}");
        return off;
    }
    bool GiveBack(const Stored&, const Before& before) override
    {
        bool done = true;
        for (const auto& put : nanoleaf::GiveBack(before))
            done &= Put(put.path, put.body);
        return done;
    }
    Condition Check() override
    {
        Request r = NanoleafQuestion(ip, options, token);
        r.path += "effects/select";
        Response answer = Ask(r);
        if (answer.problem == Response::Problem::None && (answer.status == 401 || answer.status == 403))
            return Condition::NotPaired;
        if (!answer.Ok())
            return NoAnswer(answer);
        // (after a power cut it shows its own effect again)
        if (!off && answer.body.find("*ExtControl*") == std::string::npos
            && !Put("/effects", nanoleaf::ControlRequest()))
            return Condition::NotReachable;
        return Condition::Lit;
    }
    void Forget() override
    {
        Request r = NanoleafQuestion(ip, options, token);
        r.method = L"DELETE";
        r.path.pop_back();
        Ask(r);
    }
    unsigned Gap() const override { return 100; }
    unsigned Refresh() const override { return 10; }
    void Update(Stored& light) const override
    {
        light.leds = unsigned(std::max<size_t>(1, info.panels.size()));
        if (!info.name.empty())
            light.name = info.name;
        if (!info.model.empty())
            light.model = info.model;
    }

private:
    bool Put(const std::string& path, const std::string& body)
    {
        Request r = NanoleafQuestion(ip, options, token);
        r.method = L"PUT";
        r.path += path.substr(1);
        r.body = body;
        return Ask(r).Ok();
    }
    const std::string id, token;
    nanoleaf::Info info;
    bool off = false;
    Udp udp;
};

//---------------------------------------------------------------------------------------------

/* Govee's local control: one color for the whole light, sent without an answer. The light's
 * scenes can't be read or chosen this way, so one that showed a scene gets back its on/off,
 * brightness and color. */
class GoveeDriver final : public Driver
{
public:
    GoveeDriver(const Stored& light, const Options& options, HANDLE stop) : Driver(light.ip, options, stop), id(light.id) {}

    Condition Connect() override
    {
        // At its last address first; then the whole network is asked for its id
        for (uint32_t where : { ip, 0u }) {
            if (!where && options.govee.loopback)
                break;
            bool there = false;
            bool asked = ScanGovee(where, options.govee, std::min(answer_ms, 1500u), stop, [&](const Found& f) {
                if (f.id != id)
                    return true;
                ip = f.ip;
                there = true;
                return false;
            });
            if (!asked)
                return Condition::PortTaken;
            if (there)
                return udp.Open() ? Condition::Lit : Condition::NotReachable;
        }
        return Condition::NotReachable;
    }
    Outcome Look(const Stored&, Before& now) override
    {
        told.reset();
        return AskGovee(ip, options.govee, answer_ms, stop, now) ? Outcome::Done : Outcome::Failed;
    }
    Outcome Take(const Stored&) override { return Outcome::Done; }
    Outcome Show(const Stored&, const std::vector<uint32_t>& colors, bool again, size_t) override
    {
        if (again)
            told.reset();
        Lamp to = SplitColor(Pick(colors, 0, 1));
        std::vector<std::string> messages;
        if (to.level == 0) {
            if (!told || told->level)
                messages.push_back(govee::Turn(false));
        } else {
            if (!told || !told->level)
                messages.push_back(govee::Turn(true));
            if (!told || told->color != to.color)
                messages.push_back(govee::Color(to.color));
            if (!told || told->level != to.level)
                messages.push_back(govee::Brightness(to.level));
        }
        if (to.level == 0 && told)
            to.color = told->color;
        told = to;
        return Say(messages) ? Outcome::Done : Outcome::Failed;
    }
    bool Dark(const Stored&) override
    {
        told.reset();
        return Say({ govee::Turn(false), govee::Turn(false) });
    }
    bool GiveBack(const Stored&, const Before& before) override
    {
        auto messages = govee::GiveBack(before);
        messages.push_back(messages.back()); // (on or off is what matters most)
        return Say(messages);
    }
    Condition Check() override
    {
        Before now;
        if (GoveeBusy()) // (a search has the port the answer would come to: the next time, then)
            return Condition::Lit;
        return AskGovee(ip, options.govee, answer_ms, stop, now) ? Condition::Lit : Condition::NotReachable;
    }
    unsigned Gap() const override { return 250; }
    unsigned Refresh() const override { return 0; }
    void Update(Stored&) const override {}

private:
    bool Say(const std::vector<std::string>& messages)
    {
        for (size_t i = 0; i < messages.size(); i++) {
            if (i)
                Sleep(20); // (two at once and the second is lost on some models)
            if (!udp.Send(ip, options.govee.control, messages[i]))
                return false;
        }
        return true;
    }
    const std::string id;
    std::optional<Lamp> told;
    Udp udp;
};

} // namespace

std::unique_ptr<Driver> Driver::Make(const Stored& light, std::optional<Secret> secret, const Options& options, HANDLE stop)
{
    switch (light.kind) {
    case Kind::Wled: return std::make_unique<WledDriver>(light, options, stop);
    case Kind::Hue: return secret ? std::make_unique<HueDriver>(light, *secret, options, stop) : nullptr;
    case Kind::Nanoleaf: return secret ? std::make_unique<NanoleafDriver>(light, *secret, options, stop) : nullptr;
    case Kind::Govee: return std::make_unique<GoveeDriver>(light, options, stop);
    }
    return nullptr;
}

} // namespace net
