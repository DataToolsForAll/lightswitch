// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef AUDIO_CHOICES_HPP_
#define AUDIO_CHOICES_HPP_

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <vector>

/**
 * The default devices someone chose, newest first, one list per direction and role, so a
 * device that comes back (plugged in again, enabled again, back in Bluetooth range) gets its
 * role back. Windows does keep its own order, but only a choice made in its Sound settings
 * moves a device up in it: a device it fell back to when another left never does, so it can
 * hand the role to a device chosen long ago instead of the one in use before.
 *
 * Pure: no Windows calls, for the unit tests.
 */
namespace audio::choices {

/// How many devices each list keeps
inline constexpr size_t kKept = 16;

/// `id`'s place in `list` (0 is highest priority), or `list.size()` when absent
inline size_t RankOf(const std::vector<std::wstring>& list, const std::wstring& id)
{
    auto at = std::find(list.begin(), list.end(), id);
    return size_t(at - list.begin());
}

/// Whether `a` is listed and ranks ahead of `b` (an unlisted `b` ranks after every listed device)
inline bool Outranks(const std::vector<std::wstring>& list, const std::wstring& a, const std::wstring& b)
{
    size_t ra = RankOf(list, a);
    return ra < list.size() && ra < RankOf(list, b);
}

/// `id` was chosen: inserted first only when not already ranked, so an existing priority order is
/// preserved when temporarily switching to a lower-ranked device. Returns true when `list` changed.
inline bool Choose(std::vector<std::wstring>& list, const std::wstring& id)
{
    if (id.empty() || std::find(list.begin(), list.end(), id) != list.end())
        return false;
    list.insert(list.begin(), id);
    if (list.size() > kKept)
        list.resize(kKept);
    return true;
}

/**
 * Whether the default moving from one device to another was someone's choice: the device that
 * had it is still there to use, and the one that has it now was already there. Otherwise
 * Windows moved it: the first left (unplugged, disabled), or the second just arrived and Windows
 * gave it the role on its own.
 */
inline bool WasChosen(bool before_still_active, bool now_was_active)
{
    return before_still_active && now_was_active;
}

/// `id` one place sooner (`by` -1) or later (+1) in the list; false when it can't move
inline bool Move(std::vector<std::wstring>& list, const std::wstring& id, int by)
{
    auto at = std::find(list.begin(), list.end(), id);
    if (at == list.end())
        return false;
    ptrdiff_t from = at - list.begin(), to = from + (by < 0 ? -1 : 1);
    if (to < 0 || to >= ptrdiff_t(list.size()))
        return false;
    std::swap(list[size_t(from)], list[size_t(to)]);
    return true;
}

/**
 * The list after `moved` was dragged to another place on the page, whose rows are now `shown`. The
 * rows down to the last one that was listed, or that was dragged, are the list from now on: what is
 * above a listed device goes before it. Listed devices that aren't on the page (unplugged) stay
 * behind the one they were behind.
 */
inline std::vector<std::wstring> Arranged(const std::vector<std::wstring>& list, const std::vector<std::wstring>& shown,
                                          const std::wstring& moved)
{
    size_t rows = 0;
    for (size_t i = 0; i < shown.size(); i++)
        if (shown[i] == moved || RankOf(list, shown[i]) < list.size())
            rows = i + 1;
    std::vector<std::wstring> result(shown.begin(), shown.begin() + ptrdiff_t(rows));
    for (size_t i = 0; i < list.size(); i++) {
        if (RankOf(result, list[i]) < result.size())
            continue;
        size_t at = 0;
        for (size_t before = i; before-- > 0;)
            if (list[before] != moved) {
                at = RankOf(result, list[before]) + 1;
                break;
            }
        result.insert(result.begin() + ptrdiff_t(std::min(at, result.size())), list[i]);
    }
    if (result.size() > kKept)
        result.resize(kKept);
    return result;
}

/// Whether the devices that are in both lists come in the same order in them
inline bool SameOrder(const std::vector<std::wstring>& a, const std::vector<std::wstring>& b)
{
    size_t last = 0;
    for (const auto& id : a) {
        size_t rank = RankOf(b, id);
        if (rank == b.size())
            continue;
        if (rank < last)
            return false;
        last = rank;
    }
    return true;
}

/// Each device once, at its first place (a settings file made by hand may name one twice)
inline std::vector<std::wstring> Once(std::vector<std::wstring> list)
{
    std::vector<std::wstring> once;
    for (auto& id : list)
        if (std::find(once.begin(), once.end(), id) == once.end())
            once.push_back(std::move(id));
    return once;
}

/// `list` with the devices that are also in `order` in the order they have there; the others keep their places
inline std::vector<std::wstring> InOrderOf(std::vector<std::wstring> list, std::vector<std::wstring> order)
{
    list = Once(std::move(list));
    order = Once(std::move(order));
    std::vector<std::wstring> both;
    for (const auto& id : order)
        if (RankOf(list, id) < list.size())
            both.push_back(id);
    size_t next = 0;
    for (auto& id : list)
        if (RankOf(order, id) < order.size())
            id = both[next++];
    return list;
}

/**
 * The other list after `moved` was dragged in `rows`: its other half (a headset's microphone, or the
 * headphones of the microphone dragged) goes along. First stays first and last last; in between it
 * comes right behind the other half of the device above, or before that of the one below.
 * `half`: a device's other half, empty for none.
 */
inline std::vector<std::wstring> HalfMoved(const std::vector<std::wstring>& rows, const std::wstring& moved, std::vector<std::wstring> other,
                                           const std::function<std::wstring(const std::wstring&)>& half)
{
    const std::wstring mine = half(moved);
    auto was = std::find(other.begin(), other.end(), mine);
    size_t at = RankOf(rows, moved);
    if (mine.empty() || was == other.end() || at == rows.size())
        return other;
    const auto before = other;
    other.erase(was);
    if (at == 0) {
        other.insert(other.begin(), mine);
        return other;
    }
    if (at + 1 == rows.size()) {
        other.push_back(mine);
        return other;
    }
    for (size_t i = at; i-- > 0;)
        if (size_t rank = RankOf(other, half(rows[i])); rank < other.size()) {
            other.insert(other.begin() + ptrdiff_t(rank) + 1, mine);
            return other;
        }
    for (size_t i = at + 1; i < rows.size(); i++)
        if (size_t rank = RankOf(other, half(rows[i])); rank < other.size()) {
            other.insert(other.begin() + ptrdiff_t(rank), mine);
            return other;
        }
    return before;
}

/// `id` out of the list; false when it wasn't in it
inline bool Forget(std::vector<std::wstring>& list, const std::wstring& id)
{
    auto at = std::remove(list.begin(), list.end(), id);
    if (at == list.end())
        return false;
    list.erase(at, list.end());
    return true;
}

/// The device the role belongs to: the highest-priority choice that can take it now; empty when none can
inline std::wstring Wanted(const std::vector<std::wstring>& list, const std::function<bool(const std::wstring&)>& active)
{
    for (const auto& id : list)
        if (active(id))
            return id;
    return {};
}

struct RestoreInput
{
    const std::vector<std::wstring>& list;
    std::wstring current;
    std::wstring manual_override;
    bool windows_moved = false;
    bool force = false;
    std::function<bool(const std::wstring&)> usable;
    std::function<bool(const std::wstring&)> arrived;
};

/// Decides which device (if any) a role should be switched to, preserving a manual selection
/// until it leaves/powers off, a higher-priority device arrives, Windows moves the role on its own,
/// or the caller forces the order (startup, reorder, forget).
inline std::wstring DecideRestore(const RestoreInput& in)
{
    std::wstring best = Wanted(in.list, in.usable);
    if (best.empty())
        return {};
    if (in.force)
        return best == in.current ? std::wstring() : best;
    std::wstring best_arrived = Wanted(in.list, [&](const std::wstring& id) { return in.usable(id) && in.arrived(id); });
    // (one that came and that Windows gave the role to at once: a pick behind it in the order doesn't take it back)
    if (!best_arrived.empty() && best_arrived == in.current
        && (in.manual_override.empty() || Outranks(in.list, best_arrived, in.manual_override)))
        return {};
    if (!best_arrived.empty() && best_arrived != in.current
        && (!in.usable(in.current) || Outranks(in.list, best_arrived, in.current)))
        return best_arrived;
    if (!in.usable(in.current) && (in.manual_override.empty() || in.manual_override != in.current))
        return best == in.current ? std::wstring() : best;
    if (in.windows_moved) {
        if (!in.manual_override.empty() && in.usable(in.manual_override))
            return in.manual_override == in.current ? std::wstring() : in.manual_override;
        return best == in.current ? std::wstring() : best;
    }
    return {};
}

/**
 * At the start of the program: the device the role is to be on though one ahead of it in the order
 * is there too, or empty when the order decides. It is the one last picked by hand (`picked`),
 * wherever Windows has moved the role meanwhile: starting again is no reason to undo a pick.
 * An earlier version stored none (`picked` null): then the one in use stays. A device ahead of the
 * pick that has come since the program last looked (`came`) gets the role, as it would have had the
 * program been running.
 */
inline std::wstring PickAtStart(const std::vector<std::wstring>& list, const std::wstring& current, const std::wstring* picked,
                                const std::function<bool(const std::wstring&)>& usable,
                                const std::function<bool(const std::wstring&)>& came = [](const std::wstring&) { return false; })
{
    const std::wstring& pick = picked ? *picked : current;
    if (std::any_of(list.begin(), list.end(), [&](const std::wstring& id) { return Outranks(list, id, pick) && usable(id) && came(id); }))
        return {};
    return RankOf(list, pick) < list.size() && usable(pick) ? pick : std::wstring();
}

/// What Nova Lite says of its headset's power switch
enum class Power
{
    Unknown, ///< Nova Lite isn't running, has lost the base station, or hasn't read it yet
    Off,
    On,
};

/**
 * Which devices are there but of no use because their headset is switched off. The base station
 * keeps them active in Windows, so only Nova Lite's word tells. A headset counts as arrived
 * only once it is reported on: Nova Lite closing, or not knowing for a moment, says nothing
 * about the headset, and sound must not move to one that is still off.
 */
struct HeadsetPower
{
    std::set<std::wstring> off;     ///< off as far as is known now
    std::set<std::wstring> was_off; ///< seen off and not seen on since

    /// A report: `running` whether Nova Lite is there to say, `ids` the headset's devices (Off
    /// only). Returns the devices that have just been switched on.
    std::set<std::wstring> Report(bool running, Power power, std::set<std::wstring> ids = {})
    {
        std::set<std::wstring> arrived;
        switch (power) {
        case Power::Off:
            off = std::move(ids);
            was_off = off;
            break;
        case Power::On:
            arrived.swap(was_off);
            off.clear();
            break;
        case Power::Unknown:
            // With nobody left to say when it is switched on, it can't be left out for good
            if (!running)
                off.clear();
            break;
        }
        return arrived;
    }
};

/**
 * Which devices have just connected, for the scenes that wait for one: those usable now that
 * weren't at the last look. A headset switched off doesn't count as usable though Windows lists
 * it; when Nova Lite, which says so, is closed, the headset is back in the list without having
 * connected.
 */
struct Arrivals
{
    std::set<std::wstring> there; ///< usable at the last look
    std::set<std::wstring> quiet; ///< left out because it was switched off
    bool known = false;           ///< the first look only learns what is there

    /// `active`: Windows says usable. `off`: switched off; `unsure`: was, and nobody can say now.
    template <typename Off, typename Unsure>
    std::vector<std::wstring> Look(const std::set<std::wstring>& active, Off off, Unsure unsure)
    {
        std::vector<std::wstring> arrived;
        std::set<std::wstring> now;
        std::erase_if(quiet, [&](const std::wstring& id) { return !active.count(id); });
        for (const auto& id : active) {
            if (off(id)) {
                quiet.insert(id);
                continue;
            }
            now.insert(id);
            bool silent = quiet.erase(id) != 0 && unsure(id);
            if (known && !silent && !there.count(id))
                arrived.push_back(id);
        }
        there = std::move(now);
        known = true;
        return arrived;
    }
};

/**
 * The other half of a device with both an output and a microphone: the first of `others` (the devices
 * of the other direction) in the same housing, as Windows says (`container`). Devices inside the PC
 * have none; there the hardware's name tells, where it has one device each way.
 */
template <typename Device>
std::wstring OtherHalf(const Device& d, const std::vector<Device>& same_flow, const std::vector<Device>& others)
{
    if (!d.container.empty()) {
        for (const auto& other : others)
            if (other.container == d.container)
                return other.id;
        return {};
    }
    std::wstring found;
    if (d.adapter.empty() || std::any_of(same_flow.begin(), same_flow.end(), [&](const Device& o) { return o.id != d.id && o.adapter == d.adapter; }))
        return {};
    for (const auto& other : others)
        if (other.container.empty() && other.adapter == d.adapter) {
            if (!found.empty())
                return {};
            found = other.id;
        }
    return found;
}

/// Whether no other device of that direction is on the same hardware: only then does the hardware's
/// name alone tell it apart (a sound chip's speakers and headphones are both "Realtek(R) Audio")
template <typename Device>
bool AloneOnHardware(const Device& d, const std::vector<Device>& same_flow)
{
    return std::none_of(same_flow.begin(), same_flow.end(),
                        [&](const Device& other) { return other.id != d.id && other.adapter == d.adapter; });
}

} // namespace audio::choices

#endif
