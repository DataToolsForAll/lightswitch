// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Finding smart lights in the home network, only while the user searches (or a light the user
 * added has got another address from the router).
 *
 * WLED, Hue bridges and Nanoleaf controllers announce themselves by multicast DNS. Windows'
 * own DNS service asks and listens (DnsServiceBrowse, dnsapi, since Windows 10), so this
 * program opens no port for it and Windows' firewall has nothing to ask about. Hue's cloud
 * look-up (discovery.meethue.com) is never used.
 *
 * Govee's lights answer a question sent to the group 239.255.255.250, port 4001, and always to
 * port 4002 of whoever asked ("WLAN Guide", app-h5.govee.com/user-manual/wlan-guide). That port
 * is open only while an answer is awaited. */
#ifndef LIGHTING_NET_DISCOVERY_HPP_
#define LIGHTING_NET_DISCOVERY_HPP_

#include "Protocols.hpp"

#include "WinSdk.h"

#include <functional>
#include <memory>
#include <string>

namespace net {

struct Found
{
    Kind kind = Kind::Wled;
    std::string id;     ///< as it announces it (WLED: MAC, Hue: bridge id, Nanoleaf: device id)
    std::wstring name;  ///< as it announces it
    uint32_t ip = 0;
    std::string model;  ///< Govee
};

class Finder
{
public:
    virtual ~Finder() = default;
    /// Looks for `ms`, or until `stop`; `kinds` has a bit for each Kind (Govee isn't looked for
    /// here). `found` is called on this thread, for each light once; it says whether to go on.
    virtual void Find(unsigned kinds, unsigned ms, HANDLE stop, const std::function<bool(const Found&)>& found) = 0;
};
/// Windows' multicast DNS
std::unique_ptr<Finder> WindowsFinder();

struct GoveePorts
{
    uint16_t scan = 4001, answer = 4002, control = 4003;
    bool loopback = false; ///< the tests: 127.x only, and no multicast
};
/// Asks every Govee light in the network, or the one at `ip`. False when the port the answers
/// come to couldn't be opened (another program has it).
bool ScanGovee(uint32_t ip, const GoveePorts& ports, unsigned ms, HANDLE stop, const std::function<bool(const Found&)>& found);
/// Whether another thread of this program waits for Govee's answers right now (one can at a
/// time; the others take turns)
bool GoveeBusy();
/// One Govee light's state; false when it didn't answer
bool AskGovee(uint32_t ip, const GoveePorts& ports, unsigned ms, HANDLE stop, Before& state);

} // namespace net

#endif // LIGHTING_NET_DISCOVERY_HPP_
