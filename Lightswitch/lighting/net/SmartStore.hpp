// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The user's smart lights in the settings (HKCU\Software\Lightswitch\Lighting):
 *   SmartLights   one text per light: its name, its address, "Dark with the PC"
 *   SmartKeys     the keys got by pairing, encrypted (Secret.hpp); never exported
 *   SmartBefore   how a light was before it was taken over, until it is given back; not exported
 * Earlier versions don't know them and leave them alone. */
#ifndef LIGHTING_NET_SMARTSTORE_HPP_
#define LIGHTING_NET_SMARTSTORE_HPP_

#include "SmartLights.hpp"

namespace net {

/// `write`: false for a copy that only looks (the self-test, a render)
std::shared_ptr<Store> RegistryStore(bool write);

} // namespace net

#endif // LIGHTING_NET_SMARTSTORE_HPP_
