// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_NET_PCGONE_HPP_
#define LIGHTING_NET_PCGONE_HPP_

namespace net {

/* Whether the PC counts as gone for the lights of the room (Engine::SetPcGone). It is while it
 * sleeps or the session ends. It also stays so after waking until somebody is back at it: PCs
 * wake by themselves at night, for updates, and must not light the bedroom then. */
class PcGone
{
public:
    /// `leaving`: asleep, or the session ends. `somebody`: unlocked and the displays are on.
    bool Now(bool leaving, bool somebody)
    {
        gone = leaving || (gone && !somebody);
        return gone;
    }

private:
    bool gone = false;
};

} // namespace net

#endif // LIGHTING_NET_PCGONE_HPP_
