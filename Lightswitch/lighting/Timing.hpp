// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Short, accurate pauses for pacing USB traffic.
 *
 * Sleep() and sleep_for() round up to the Windows timer tick: 15.6 ms by default, and a
 * program without a visible window is not promised anything finer even when it asks. The
 * device protocols here pace their packets with 1-2 ms gaps; rounded up to a tick each, a
 * Strimer upload or a keyboard frame takes ten times as long as it should and everything
 * queued behind it waits. */

#ifndef LIGHTING_TIMING_HPP_
#define LIGHTING_TIMING_HPP_

namespace timing {

/// Measure what a short wait really costs, with a 1 ms timer asked of Windows where it is coarse
/// without one. Once, at start.
void Init();

/// Wait `ms` milliseconds, to well under a millisecond: a timer wait for the part the timer
/// can be trusted with, a spin for the rest
void Pause(unsigned ms);

/// What a 1 ms timer wait takes on this PC, in microseconds (0 before Init)
unsigned GranularityUs();

/// Whether a 1 ms wait is that short without Hold: then only the frames of a moving effect are
/// worth holding the timer for
bool FineWaits();

/// Take the 1 ms timer and the opt-out from power throttling (a moving effect; without FineWaits
/// any lit light), or give both back. Nothing before Init() or when already so; any thread.
void Hold(bool on);

} // namespace timing

#endif // LIGHTING_TIMING_HPP_
