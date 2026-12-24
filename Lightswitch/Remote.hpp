// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef REMOTE_HPP_
#define REMOTE_HPP_

#include "lighting/Lighting.hpp"

#include "RemoteControl.h"

#include <functional>

/**
 * Requests from lsw (common/RemoteControl.h): a scene, the lights on or off, their brightness, the
 * monitors off or on.
 */
namespace remote {

/// The main window's WM_COPYDATA. `changed`: the lighting is different now, and what shows it is
/// to follow. `monitors`: carries out what is about them. The result is the message's (an Answer; 0
/// for anything that isn't a request).
LRESULT Carry(HWND from, const COPYDATASTRUCT* data, lighting::Engine* engine, const std::function<void()>& changed,
              const std::function<Answer(Verb)>& monitors);

} // namespace remote

#endif // REMOTE_HPP_
