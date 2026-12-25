// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Resetting the Universal Screen's USB port: the sensor helper's one write that is not a sensor.
 *
 * What it does: when this PC's Lian Li Universal Screen has dropped off USB, it resets the one USB
 * port the screen sits on (IOCTL_USB_HUB_CYCLE_PORT on that port's hub: the port goes down and
 * comes back, and the screen is set up afresh, as after a replug), on a capped schedule.
 *
 * What it can never be made to do: reset any other port, or restart or re-enumerate a hub, a root
 * hub or a controller. It takes no input: nothing from the tray, the command line, a file, a
 * user's registry or the environment names a device. The port is found here, from Windows' device
 * tree (written only by Windows' Plug and Play manager), and only where it is tied by position to
 * the screen's own hub (USB\VID_1A86&PID_8091), a hub that has or had the screen's LCD
 * (USB\VID_1CBE&PID_A088) or LED ring (USB\VID_0416&PID_8050) on it and has nothing else on it now
 * (so the Lian Li wireless receiver's hub, same ids, never counts, even where it took the screen's
 * old place and id). Once Windows' entries for the screen are deleted (Device Manager's
 * "uninstall"), the helper's own memory of that position stands in for them (ScreenPortMemory.h:
 * written only here, from those entries, under HKLM): then only a device Windows could not set up,
 * or a failed hub with the screen's hub's ids, on that very port is reset. A PC on which no such
 * hub was ever seen has nothing to reset. The worst it can do: reset the port where the screen's
 * hub or LCD was while nothing working is on it, at most 27 times in any 24 hours (with two
 * screens: each one's port).
 *
 * The three cases (Find):
 *   A1  a device Windows could not set up (USB\VID_0000&PID_xxxx, code 10 or 43) on the very
 *       port where the screen's hub was: same parent hub, same port number, same instance suffix,
 *       and no device but the screen's parts and hubs and USB\VID_0000 ones arrived on that port
 *       after the screen's hub last did (screenmemory::LaterOnPort; when Windows has no
 *       arrival time for a device or for the screen's hub, that device does not count);
 *   A2  the screen's hub itself listed with problem code 10 or 43: its port on its parent hub;
 *   B   the screen's hub runs, but its LCD is gone from it or listed with code 10 or 43, and nothing
 *       else is on the LCD's port: that port on the screen's hub (never the hub's own upstream
 *       port: resetting that can leave the hub failed, and the resets then go on in a loop).
 * In A1 and A2 the parent hub must be running; every id is compared whole, ignoring case, as
 * Windows compares instance ids. A device disabled, without a driver or with any other problem
 * code is left alone. With a Universal Screen on USB nothing is done for another, unless two were
 * on USB at the same time once (Screens): then each is looked after by itself, by its own hub.
 * Only the LCD's drop counts in case B (a ring that fails while the LCD runs is not reset).
 *
 * When (Watch::Tick): a look every 30 s. A case A device must have been failed for 15 s
 * (Windows' own retries come first); case B's LCD gone for 60 s while its hub ran (the tray's
 * Reconnect takes it away for some seconds on purpose), counting from a wake from sleep afresh.
 * Then a reset, and the next ones 1, 5 and 15 minutes and 1, 2 ... 23 hours after the first, at most 24 hours from the outage's start;
 * then none until the screen's hub runs again or the helper starts again. Never more than 27 in
 * any 24 hours, over all outages of a screen, while the helper runs. None while Windows re-enumerated the hub
 * or its controller less than two minutes ago. The screen back on USB (its hub running with its
 * LCD) ends the outage; a port with nothing on it for 15 minutes after a reset only quiets it, and
 * if it fails again within the outage's 24 hours the schedule goes on. What it does goes into the block the tray reads
 * (MemorySensors.h); it writes no file and no log, and in the registry only the memory of the port
 * (Watch::Remember: when the place changes, else its Seen once a day). */

#include "screen-port.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <devpropdef.h>
#include <winioctl.h>
#include <usbioctl.h>

#include "ScreenPortMemory.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>

namespace screenport {
namespace {

using memsensors::PortCase;
using memsensors::PortHub;
using memsensors::PortState;

static_assert(IOCTL_USB_HUB_CYCLE_PORT == 0x220444, "IOCTL_USB_HUB_CYCLE_PORT as Microsoft documents it");

// The device properties read (devpkey.h; the address is in ScreenPortMemory.h), and the USB hub interface (usbiodef.h)
constexpr DEVPROPKEY key_parent = { { 0x4340a6c5, 0x93fa, 0x4706, { 0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7 } }, 8 };
constexpr DEVPROPKEY key_arrival = { { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 102 };
constexpr GUID usb_hub_interface = { 0xf18a0e88, 0xc30c, 0x11d0, { 0x88, 0x15, 0x00, 0xa0, 0xc9, 0x06, 0xbe, 0xd8 } };

// The screen's ids, the id tests and the walk over a hub's ports, shared with the tray
using screenmemory::Child;
using screenmemory::Children;
using screenmemory::IsScreenPart;
using screenmemory::IsUnknownDevice;
using screenmemory::key_address;
using screenmemory::max_id;
using screenmemory::Property;
using screenmemory::Same;
using screenmemory::screen_hub_prefix;
using screenmemory::screen_lcd_prefix;
using screenmemory::screen_ring_prefix;
using screenmemory::StartsWith;

constexpr ULONG max_list_chars = 1u << 20;  // the USB devices' id list, at most 2 MB
constexpr ULONG max_interface_chars = 4096;

/// The part after the last backslash: for a device without a serial number, its parent's prefix
/// and its port ("7&2C4D6E8F&0&4")
std::wstring Suffix(const std::wstring& id)
{
    size_t slash = id.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : id.substr(slash + 1);
}

struct Node
{
    std::wstring id;
    std::wstring parent;
    DEVINST inst = 0;
    bool present = false, running = false, failed = false;
    ULONG problem = 0;
    uint32_t address = 0;     ///< its port on its parent hub, 0 when not known
    uint64_t arrival = 0;     ///< FILETIME of its last arrival, 0 when not known
};

/// One device node, present or gone, by its instance id as Windows lists it
bool ReadNode(const std::wstring& id, Node& n)
{
    n = {};
    n.id = id;
    if (id.size() >= max_id)
        return false;
    if (CM_Locate_DevNodeW(&n.inst, const_cast<DEVINSTID_W>(id.c_str()), CM_LOCATE_DEVNODE_PHANTOM) != CR_SUCCESS)
        return false;
    ULONG status = 0, problem = 0;
    n.present = CM_Get_DevNode_Status(&status, &problem, n.inst, 0) == CR_SUCCESS;
    n.failed = n.present && (status & DN_HAS_PROBLEM);
    n.running = n.present && (status & DN_STARTED) && !(status & DN_HAS_PROBLEM);
    n.problem = n.failed ? problem : 0;
    wchar_t parent[max_id + 1] = {};
    if (Property(n.inst, key_parent, DEVPROP_TYPE_STRING, parent, sizeof(parent) - sizeof(wchar_t)))
        n.parent.assign(parent, wcsnlen(parent, max_id));
    UINT32 address = 0;
    if (Property(n.inst, key_address, DEVPROP_TYPE_UINT32, &address, sizeof(address)))
        n.address = address;
    FILETIME arrival = {};
    if (Property(n.inst, key_arrival, DEVPROP_TYPE_FILETIME, &arrival, sizeof(arrival)))
        n.arrival = uint64_t(arrival.dwHighDateTime) << 32 | arrival.dwLowDateTime;
    return true;
}

/** A problem code that means the device did not work on the bus, which a port reset can mend:
 * Windows could not start it (10), or it stopped answering (43; also what Windows gives a device
 * it could not set up, USB\VID_0000). Disabled (22, 29), without a driver (28), waiting for a
 * restart (14) and the rest are someone's choice or another fault: those are left alone. */
bool Resettable(ULONG problem)
{
    return problem == CM_PROB_FAILED_START || problem == CM_PROB_FAILED_POST_START;
}

std::wstring ProblemWord(ULONG problem)
{
    return L"problem code " + std::to_wstring(problem) + (problem == CM_PROB_DISABLED ? L", disabled" : L"");
}

/// Every USB device instance id Windows knows, present or gone
std::vector<std::wstring> UsbIds()
{
    std::vector<std::wstring> ids;
    for (int attempt = 0; attempt < 3; attempt++) {
        ULONG chars = 0;
        if (CM_Get_Device_ID_List_SizeW(&chars, L"USB", CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || !chars || chars > max_list_chars)
            return ids;
        std::vector<wchar_t> buf(size_t(chars) + 2, L'\0');
        CONFIGRET cr = CM_Get_Device_ID_ListW(L"USB", buf.data(), chars, CM_GETIDLIST_FILTER_ENUMERATOR);
        if (cr == CR_BUFFER_SMALL)
            continue; // a device arrived in between
        if (cr != CR_SUCCESS)
            return ids;
        for (const wchar_t* p = buf.data(); p < buf.data() + chars && *p;) {
            size_t len = wcsnlen(p, size_t(buf.data() + chars - p));
            ids.emplace_back(p, len);
            p += len + 1;
        }
        return ids;
    }
    return ids;
}

/// The hub's interface path from the PnP manager, empty when it has none (not a hub, or not running)
std::wstring HubInterface(const std::wstring& hub_id)
{
    if (hub_id.empty() || hub_id.size() >= max_id)
        return {};
    for (int attempt = 0; attempt < 3; attempt++) {
        ULONG chars = 0;
        GUID guid = usb_hub_interface;
        if (CM_Get_Device_Interface_List_SizeW(&chars, &guid, const_cast<DEVINSTID_W>(hub_id.c_str()), CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
                != CR_SUCCESS
            || chars < 2 || chars > max_interface_chars)
            return {};
        std::vector<wchar_t> buf(size_t(chars) + 2, L'\0');
        CONFIGRET cr = CM_Get_Device_Interface_ListW(&guid, const_cast<DEVINSTID_W>(hub_id.c_str()), buf.data(), chars,
                                                     CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (cr == CR_BUFFER_SMALL)
            continue;
        if (cr != CR_SUCCESS)
            return {};
        std::wstring path(buf.data(), wcsnlen(buf.data(), chars));
        // A device path, as the PnP manager makes them
        if (path.size() < 5 || path.compare(0, 4, L"\\\\?\\") != 0)
            return {};
        return path;
    }
    return {};
}

PortHub KindOf(const Node& hub, const std::wstring& screen_hub)
{
    if (StartsWith(hub.id, L"USB\\ROOT_HUB"))
        return PortHub::RootHub;
    if (Same(hub.id, screen_hub))
        return PortHub::ScreenHub;
    return PortHub::OtherHub;
}

const wchar_t* HubWord(PortHub kind)
{
    switch (kind) {
    case PortHub::RootHub: return L"root hub";
    case PortHub::ScreenHub: return L"the screen's hub";
    case PortHub::OtherHub: return L"hub";
    default: return L"hub";
    }
}

/// The local date of a FILETIME (which is UTC), as 2026-11-28
std::wstring Day(uint64_t filetime)
{
    FILETIME ft = { DWORD(filetime), DWORD(filetime >> 32) };
    SYSTEMTIME utc = {}, st = {};
    if (!filetime || !FileTimeToSystemTime(&ft, &utc))
        return L"a day not known";
    // (late in the evening the UTC date is already the next day here; the time zone's rules for
    // that date, so a date across a change of summer time is right too)
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &st))
        st = utc;
    wchar_t buf[16] = {};
    swprintf(buf, 16, L"%04u-%02u-%02u", unsigned(st.wYear), unsigned(st.wMonth), unsigned(st.wDay));
    return buf;
}

/** Windows' entries identify no hub of the screen (Device Manager's "uninstall", or pnputil
 * /remove-device, deletes them): the port where the helper last saw the screen's hub, judged by
 * what is on it now as cases A1 and A2 are. Never case B: with no LCD known on that hub, the LCD's
 * port on it is not known, and the hub's own port is never reset for a dropped LCD. Something
 * else working on the port means the screen was moved or removed: the running helper then
 * forgets the port (Watch::Remember). */
void FindFromMemory(Look& look, bool explain, bool had_parts)
{
    auto note = [&](const std::wstring& s) {
        if (explain)
            look.notes.push_back(s);
    };
    const std::wstring none = had_parts ? L"no hub of the Universal Screen can be told apart now"
                                        : L"Windows lists no hub of a Universal Screen (none was ever on this PC, or its entries were removed)";
    screenmemory::Memory m;
    if (!screenmemory::Read(m)) {
        note(none + L", and the helper remembers no port where one was: nothing to reset");
        return;
    }
    look.from_memory = true;
    const std::wstring where = L"port " + std::to_wstring(m.port) + L" of " + m.hub;
    const std::wstring last = L", where the screen's hub was last seen (Windows no longer lists the screen itself)";
    note(none + L"; the helper remembers the screen's hub " + m.screen_hub + L" on " + where + L", last seen there on " + Day(m.seen));
    screenmemory::OnPort on = screenmemory::LookAt(m);
    using What = screenmemory::OnPort::What;
    Node parent;
    auto parent_ok = [&] { return ReadNode(m.hub, parent) && parent.running && !HubInterface(parent.id).empty(); };
    auto aim = [&](PortCase kind) {
        look.target.kind = kind;
        look.target.hub_kind = KindOf(parent, m.screen_hub);
        look.target.port = m.port;
        look.target.hub = parent.id;
        look.target.device = on.id;
        look.target.screen_hub = m.screen_hub;
        look.screen_seen = true;
    };
    switch (on.what) {
    case What::HubNotRunning:
        note(L"the hub of the port where the screen's hub was last seen, " + m.hub
             + L", is not there or not running now (Windows no longer lists the screen itself): nothing to reset");
        return;
    case What::Unreadable:
        note(L"what is on the ports of " + m.hub + L" could not be read (the hub of the port where the screen's hub was last seen; "
             L"Windows no longer lists the screen itself): nothing to reset");
        return;
    case What::Nothing:
        note(L"nothing is on " + where + last + L": nothing to reset (unplugged, or without power)");
        return;
    case What::Unknown:
        if (!on.failed) {
            note(on.id + L" is on " + where + last + L", and is not failed: left alone");
        } else if (!Resettable(on.problem)) {
            note(L"case A: " + on.id + L" is on " + where + last + L", with " + ProblemWord(on.problem)
                 + L", which a port reset does not mend: left alone");
        } else if (!Same(Suffix(on.id), Suffix(m.screen_hub))) {
            note(L"case A: " + on.id + L" is failed on " + where + last + L", but its id is not the one Windows gives a device on "
                 L"that port: left alone");
        } else if (!parent_ok()) {
            note(L"case A: " + on.id + L" is failed on " + where + last + L", but " + m.hub + L" is not a running hub");
        } else {
            aim(PortCase::FailedOnPort);
            note(L"case A: " + on.id + L" has problem code " + std::to_wstring(on.problem) + L" on " + where + last);
        }
        return;
    case What::ScreenKindHub:
        if (!on.other.empty()) {
            look.forget = true;
            note(on.id + L" is on " + where + last + L", with " + on.other
                 + L" on it, which is not a part of the Universal Screen: the screen was moved or removed; nothing to reset (the "
                   L"running helper forgets that port)");
        } else if (on.unreadable) {
            note(on.id + L" is on " + where + last + L", but what is on its ports could not be read: nothing to reset");
        } else if (on.failed && !Resettable(on.problem)) {
            note(L"case A: " + on.id + L" is on " + where + last + L", with " + ProblemWord(on.problem)
                 + L", which a port reset does not mend: left alone");
        } else if (on.failed && !parent_ok()) {
            note(L"case A: " + on.id + L" is failed on " + where + last + L", but " + m.hub + L" is not a running hub");
        } else if (on.failed) {
            aim(PortCase::FailedHub);
            note(L"case A: " + on.id + L", a hub with the screen's hub's ids, has problem code " + std::to_wstring(on.problem) + L" on "
                 + where + last);
        } else if (on.running) {
            look.hub_running = true;
            look.screen_seen = true;
            note(on.id + L", a hub with the screen's hub's ids and nothing else on it, runs on " + where + last
                 + L", with neither its LCD nor its ring on it: nothing to reset (the LCD's port on it is not known, and the hub's own "
                   L"port is not reset for that)");
        } else {
            note(on.id + L" is on " + where + last + L", present but not started: left alone");
        }
        return;
    case What::Other:
        if (on.running) {
            look.forget = true;
            note(on.id + L" works on " + where + last + L": the screen was moved or removed; nothing to reset (the running helper "
                 L"forgets that port)");
        } else {
            note(on.id + L" is on " + where + last + L", and is not the screen's: left alone");
        }
        return;
    }
}

} // namespace

Look Find(bool explain, const std::wstring& own)
{
    Look look;
    auto note = [&](const std::wstring& s) {
        if (explain)
            look.notes.push_back(s);
    };
    // The screen's parts and the failed unknown devices; everything else is never looked at
    std::vector<Node> hubs, parts, unknown;
    for (const std::wstring& id : UsbIds()) {
        bool hub = StartsWith(id, screen_hub_prefix);
        bool part = StartsWith(id, screen_lcd_prefix) || StartsWith(id, screen_ring_prefix);
        bool odd = IsUnknownDevice(id);
        if (!hub && !part && !odd)
            continue;
        Node n;
        if (!ReadNode(id, n))
            continue;
        if (hub)
            hubs.push_back(std::move(n));
        else if (part)
            parts.push_back(std::move(n));
        else if (n.failed)
            unknown.push_back(std::move(n));
    }
    auto running_parent = [&](const Node& child, Node& parent) {
        return !child.parent.empty() && ReadNode(child.parent, parent) && parent.running && !HubInterface(parent.id).empty();
    };
    auto state_word = [](const Node& n) {
        return std::wstring(n.running ? L"running" : n.failed ? L"failed (problem " + std::to_wstring(n.problem) + L")" : n.present ? L"present, not started" : L"gone");
    };

    // The screen's hubs: an 1A86:8091 hub that has or had the LCD or the ring on it, and on which
    // nothing else is now. The Lian Li wireless receiver uses a hub with the same ids; it never had
    // either, and its own devices are on it. A hub without a serial number is named by its place,
    // so a receiver plugged in where the screen once was takes the screen's old hub id: what is on
    // it now tells the two apart.
    std::vector<const Node*> screen_hubs;
    std::vector<std::vector<Child>> on_hub(hubs.size());
    std::vector<const std::vector<Child>*> hub_children; // what is on each of screen_hubs now
    bool had_parts = false;
    for (size_t i = 0; i < hubs.size(); i++) {
        const Node& h = hubs[i];
        bool lcd = false, ring = false;
        for (const Node& p : parts)
            if (Same(p.parent, h.id))
                (StartsWith(p.id, screen_lcd_prefix) ? lcd : ring) = true;
        if (!lcd && !ring) {
            note(L"not the screen's hub: " + h.id + L" (" + state_word(h) + L"): no LCD or ring of the Universal Screen was ever on it");
            continue;
        }
        had_parts = true;
        if (h.present) {
            if (!Children(h.inst, on_hub[i])) {
                note(L"not the screen's hub now: " + h.id + L" (" + state_word(h) + L"): what is on its ports could not be read");
                continue;
            }
            const Child* other = nullptr;
            for (const Child& c : on_hub[i])
                if (!IsScreenPart(c.id) && !IsUnknownDevice(c.id))
                    other = &c;
            if (other) {
                note(L"not the screen's hub now: " + h.id + L" (" + state_word(h) + L"): " + other->id + L" is on its port "
                     + std::to_wstring(other->address) + L", which is not a part of the Universal Screen");
                continue;
            }
        }
        note(L"the screen's hub: " + h.id + L" (" + state_word(h) + L", port " + std::to_wstring(h.address) + L" of " + h.parent
             + L"; " + (lcd && ring ? L"its LCD and ring" : lcd ? L"its LCD" : L"its ring") + L" were on it)");
        screen_hubs.push_back(&h);
        hub_children.push_back(&on_hub[i]);
        look.screen_seen = true;
    }
    if (screen_hubs.empty()) {
        if (own.empty())
            FindFromMemory(look, explain, had_parts);
        return look;
    }
    const std::vector<const Node*> all_hubs = screen_hubs;
    for (const Node* h : all_hubs) {
        look.hubs.push_back(h->id);
        if (h->running
            && std::any_of(parts.begin(), parts.end(),
                           [&](const Node& p) { return Same(p.parent, h->id) && StartsWith(p.id, screen_lcd_prefix) && p.running; }))
            look.on_usb.push_back(h->id);
    }
    // One of two screens: the other one's hub is none of its business
    for (size_t i = screen_hubs.size(); i-- > 0 && !own.empty();)
        if (!Same(screen_hubs[i]->id, own)) {
            screen_hubs.erase(screen_hubs.begin() + ptrdiff_t(i));
            hub_children.erase(hub_children.begin() + ptrdiff_t(i));
        }

    /* Where Windows' entries place the screen's hub, for the helper's memory (used once they no
     * longer do): a running one first, then one present, then the one that arrived last */
    const Node* placed = nullptr;
    auto rank = [](const Node* h) { return h->running ? 2 : h->present ? 1 : 0; };
    for (const Node* h : screen_hubs)
        if (screenmemory::PlainUsbId(h->parent) && screenmemory::PlainUsbId(h->id) && h->address >= 1 && h->address <= 255
            && (!placed || rank(h) > rank(placed) || (rank(h) == rank(placed) && h->arrival > placed->arrival)))
            placed = h;
    if (placed) {
        look.seen_parent = placed->parent;
        look.seen_port = uint8_t(placed->address);
        look.seen_hub = placed->id;
        screenmemory::Memory m;
        bool remembered = explain && screenmemory::Read(m);
        if (!remembered)
            note(L"the helper remembers no port of the screen's hub yet (the running helper keeps port " + std::to_wstring(placed->address)
                 + L" of " + placed->parent + L", for when Windows no longer lists the screen)");
        else if (Same(m.hub, placed->parent) && m.port == placed->address && Same(m.screen_hub, placed->id))
            note(L"the helper remembers this port of the screen's hub, port " + std::to_wstring(m.port) + L" of " + m.hub
                 + L" (last seen there on " + Day(m.seen) + L"), for when Windows no longer lists the screen");
        else
            note(L"the helper remembers port " + std::to_wstring(m.port) + L" of " + m.hub + L" for the screen's hub; the running helper "
                 L"keeps port " + std::to_wstring(placed->address) + L" of " + placed->parent + L" instead");
    }

    // Back: a screen's hub runs with its LCD running on it
    for (const Node* h : screen_hubs) {
        if (!h->running)
            continue;
        look.hub_running = true;
        for (const Node& p : parts)
            if (Same(p.parent, h->id) && StartsWith(p.id, screen_lcd_prefix) && p.running)
                look.back = true;
    }
    if (look.back) {
        note(L"the Universal Screen is on USB (its hub and its LCD run): nothing to reset");
        return look;
    }

    // A1: a failed unknown device on the port where a screen's hub was
    for (const Node& u : unknown) {
        for (const Node* h : screen_hubs) {
            if (h->present)
                continue;
            if (!Same(Suffix(u.id), Suffix(h->id)) || !Same(u.parent, h->parent) || u.address != h->address || u.address < 1
                || u.address > 255)
                continue;
            if (!Resettable(u.problem)) {
                note(L"case A: " + u.id + L" is where the screen's hub was, with " + ProblemWord(u.problem)
                     + L", which a port reset does not mend: left alone");
                continue;
            }
            Node parent;
            if (!running_parent(u, parent)) {
                note(L"case A: " + u.id + L" is failed where the screen's hub was, but its parent " + u.parent + L" is not a running hub");
                continue;
            }
            // Another device on that port since the screen's hub was last there: the port is no
            // longer the screen's (a second walk over the USB devices, only for a match)
            std::vector<screenmemory::PortNode> on_port;
            for (const std::wstring& id : UsbIds()) {
                Node n;
                if (!ReadNode(id, n) || !Same(n.parent, h->parent) || n.address != h->address)
                    continue;
                bool screen = IsScreenPart(n.id)
                    || std::any_of(all_hubs.begin(), all_hubs.end(), [&](const Node* s) { return Same(s->id, n.id); });
                on_port.push_back({ n.id, n.parent, n.address, n.arrival, screen });
            }
            if (const screenmemory::PortNode* later
                = screenmemory::LaterOnPort({ h->id, h->parent, h->address, h->arrival, true }, on_port)) {
                note(L"case A: " + u.id + L" is failed where the screen's hub " + h->id + L" was, but " + later->id
                     + L" has been on that port since the screen's hub was last there: left alone");
                continue;
            }
            look.target.kind = PortCase::FailedOnPort;
            look.target.hub_kind = KindOf(parent, h->id);
            look.target.port = uint8_t(u.address);
            look.target.hub = parent.id;
            look.target.device = u.id;
            look.target.screen_hub = h->id;
            note(L"case A: " + u.id + L" has problem code " + std::to_wstring(u.problem) + L" on port " + std::to_wstring(u.address)
                 + L" of " + parent.id + L", the port where the screen's hub " + h->id + L" was");
            return look;
        }
        note(L"not on a screen's port: " + u.id + L" (failed, problem " + std::to_wstring(u.problem) + L")");
    }

    // A2: the screen's hub itself failed
    for (const Node* h : screen_hubs) {
        if (!h->failed || h->address < 1 || h->address > 255)
            continue;
        if (!Resettable(h->problem)) {
            note(L"case A: the screen's hub " + h->id + L" is listed with " + ProblemWord(h->problem)
                 + L", which a port reset does not mend: left alone");
            continue;
        }
        Node parent;
        if (!running_parent(*h, parent)) {
            note(L"case A: the screen's hub " + h->id + L" is failed, but its parent " + h->parent + L" is not a running hub");
            continue;
        }
        look.target.kind = PortCase::FailedHub;
        look.target.hub_kind = KindOf(parent, h->id);
        look.target.port = uint8_t(h->address);
        look.target.hub = parent.id;
        look.target.device = h->id;
        look.target.screen_hub = h->id;
        note(L"case A: the screen's hub " + h->id + L" has problem code " + std::to_wstring(h->problem) + L" on port "
             + std::to_wstring(h->address) + L" of " + parent.id);
        return look;
    }

    // B: the screen's hub runs, its LCD is gone from it (or failed): the LCD's port on that hub
    for (size_t i = 0; i < screen_hubs.size(); i++) {
        const Node* h = screen_hubs[i];
        if (!h->running)
            continue;
        const Node* lcd = nullptr;
        for (const Node& p : parts)
            if (Same(p.parent, h->id) && StartsWith(p.id, screen_lcd_prefix) && p.address >= 1 && p.address <= 255
                && (!lcd || p.arrival > lcd->arrival))
                lcd = &p; // the one that was there last
        if (!lcd) {
            note(L"the screen's hub " + h->id + L" runs; no LCD is known on it");
            continue;
        }
        /* What is on the LCD's port now: nothing, or a device Windows could not set up, is a
         * dropped LCD. Anything else (the LCD being set up, or in a firmware updater under other
         * ids) is left alone. */
        const Child* on_port = nullptr;
        for (const Child& c : *hub_children[i])
            if (c.address == lcd->address)
                on_port = &c;
        if (on_port && !on_port->failed) {
            note(L"case B: the screen's LCD is not running, but " + on_port->id + L" is on its port " + std::to_wstring(lcd->address)
                 + L" of " + h->id + L": left alone");
            continue;
        }
        if (on_port && !Resettable(on_port->problem)) {
            note(L"case B: " + on_port->id + L" is on the LCD's port " + std::to_wstring(lcd->address) + L" of " + h->id + L" with "
                 + ProblemWord(on_port->problem) + L", which a port reset does not mend: left alone");
            continue;
        }
        if (HubInterface(h->id).empty()) {
            note(L"case B: the screen's hub " + h->id + L" runs but offers no hub interface");
            continue;
        }
        look.target.kind = PortCase::LcdGone;
        look.target.hub_kind = PortHub::ScreenHub;
        look.target.port = uint8_t(lcd->address);
        look.target.hub = h->id;
        look.target.device = on_port ? on_port->id : lcd->id;
        look.target.screen_hub = h->id;
        note(L"case B: the screen's LCD " + lcd->id + L" is " + state_word(*lcd) + L"; its port is port " + std::to_wstring(lcd->address)
             + L" of the screen's hub " + h->id);
        return look;
    }
    note(L"the screen is not on USB, but nothing Windows lists is on its port: nothing to reset (unplugged, or without power)");
    return look;
}

bool RecentlyReset(const Target& target, uint64_t window_ms)
{
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    uint64_t now = uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime;
    uint64_t window = window_ms * 10000; // FILETIME counts 100 ns
    Node hub, controller;
    if (!ReadNode(target.hub, hub))
        return false;
    // The hub, and the controller above it (a root hub's parent) or the hub above a hub
    bool recent = hub.arrival && hub.arrival <= now + window && now < hub.arrival + window;
    if (!recent && ReadNode(hub.parent, controller))
        recent = controller.arrival && controller.arrival <= now + window && now < controller.arrival + window;
    return recent;
}

CycleResult Cycle(const Target& target)
{
    CycleResult r;
    if (!target || target.port < 1) {
        r.error = ERROR_INVALID_PARAMETER;
        return r;
    }
    std::wstring path = HubInterface(target.hub);
    if (path.empty()) {
        r.error = ERROR_NOT_FOUND;
        return r;
    }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        r.error = GetLastError();
        return r;
    }
    USB_CYCLE_PORT_PARAMS params = {};
    params.ConnectionIndex = target.port;
    DWORD returned = 0;
    r.ok = DeviceIoControl(h, IOCTL_USB_HUB_CYCLE_PORT, &params, sizeof(params), &params, sizeof(params), &returned, nullptr) != FALSE;
    r.error = r.ok ? 0 : GetLastError();
    r.status = params.StatusReturned;
    CloseHandle(h);
    return r;
}

// ---------------------------------------------------------------------------
// The schedule

namespace {

constexpr uint64_t second = 1000, minute = 60 * second, hour = 60 * minute;
constexpr uint64_t look_every = 30 * second;
constexpr uint64_t look_after_reset = 5 * second, watch_after_reset = 2 * minute;
constexpr uint64_t failed_wait = 15 * second; // case A: Windows' own retries first
constexpr uint64_t lcd_wait = 60 * second;    // case B: the LCD gets a minute to come back by itself
constexpr uint64_t outage_limit = 24 * hour;
constexpr uint64_t controller_quiet = 2 * minute;
constexpr uint64_t nothing_limit = 15 * minute;
constexpr uint64_t wake_gap = minute; // the loop calls every 5 s: a longer gap is the PC asleep
/// When each reset is due, after the first: 1, 5 and 15 minutes, then every hour to 23 hours
constexpr uint16_t max_cycles = Watch::max_resets;
uint64_t DueAfterFirst(uint16_t index)
{
    static const uint64_t first[4] = { 0, minute, 5 * minute, 15 * minute };
    return index < 4 ? first[index] : uint64_t(index - 3) * hour;
}

} // namespace

namespace {

/// The helper's memory of the screen's port (ScreenPortMemory.h): written here only, by the
/// running helper as SYSTEM, under HKLM (64-bit view), which only administrators can write
bool WriteMemory(const std::wstring& hub, uint8_t port, const std::wstring& screen_hub, uint64_t seen)
{
    if (!screenmemory::PlainUsbId(hub) || !screenmemory::PlainUsbId(screen_hub) || port < 1)
        return false;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, screenmemory::key, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return false;
    DWORD number = port;
    ULONGLONG when = seen;
    auto text = [&](const wchar_t* name, const std::wstring& value) {
        return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t)))
            == ERROR_SUCCESS;
    };
    bool ok = text(screenmemory::value_hub, hub)
        && RegSetValueExW(key, screenmemory::value_port, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&number), sizeof(number)) == ERROR_SUCCESS
        && text(screenmemory::value_screen_hub, screen_hub)
        && RegSetValueExW(key, screenmemory::value_seen, 0, REG_QWORD, reinterpret_cast<const BYTE*>(&when), sizeof(when)) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ok;
}

} // namespace

void Watch::Remember(const Look& look)
{
    if (!memory_read) {
        memory_read = true;
        screenmemory::Memory m;
        if (screenmemory::Read(m)) {
            memory_hub = m.hub;
            memory_port = m.port;
            memory_screen_hub = m.screen_hub;
            memory_seen = m.seen;
        }
    }
    // Something else works where the screen's hub was last seen: it was moved or removed
    if (look.forget) {
        RegDeleteKeyExW(HKEY_LOCAL_MACHINE, screenmemory::key, KEY_WOW64_64KEY, 0);
        memory_hub.clear();
        memory_screen_hub.clear();
        memory_port = 0;
        memory_seen = 0;
        return;
    }
    if (look.seen_hub.empty())
        return; // Windows' entries do not place it (the memory itself is never written back)
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    uint64_t now = uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime;
    constexpr uint64_t day = 24ull * 3600 * 10000000; // FILETIME counts 100 ns
    /* Written when the place changes; with the same place only its Seen, at most once a day (not
     * at every look), so the registry is written a few times a year on a PC whose screen stays put */
    if (Same(memory_hub, look.seen_parent) && memory_port == look.seen_port && Same(memory_screen_hub, look.seen_hub) && memory_seen <= now
        && now - memory_seen < day)
        return;
    WriteMemory(look.seen_parent, look.seen_port, look.seen_hub, now);
    // (kept as written even when the write failed: it is tried again on a change or a day later, not every 30 s)
    memory_hub = look.seen_parent;
    memory_port = look.seen_port;
    memory_screen_hub = look.seen_hub;
    memory_seen = now;
}

std::vector<std::wstring> ReadPair()
{
    std::vector<std::wstring> pair;
    wchar_t buf[2 * max_id + 4] = {};
    DWORD size = DWORD(sizeof(buf) - 2 * sizeof(wchar_t));
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, screenmemory::key, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return pair;
    const LSTATUS read = RegGetValueW(key, nullptr, screenmemory::value_screens, RRF_RT_REG_MULTI_SZ, nullptr, buf, &size);
    RegCloseKey(key);
    if (read != ERROR_SUCCESS)
        return pair;
    for (const wchar_t* p = buf; *p; p += wcslen(p) + 1)
        pair.push_back(p);
    auto fine = [](const std::wstring& id) { return screenmemory::PlainUsbId(id) && StartsWith(id, screen_hub_prefix); };
    if (pair.size() != 2 || !fine(pair[0]) || !fine(pair[1]) || Same(pair[0], pair[1]))
        pair.clear();
    return pair;
}

static void WritePair(const std::vector<std::wstring>& pair)
{
    std::wstring text;
    for (const std::wstring& id : pair)
        text += id + L'\0';
    text += L'\0';
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, screenmemory::key, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, screenmemory::value_screens, 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(text.c_str()),
                   DWORD(text.size() * sizeof(wchar_t)));
    RegCloseKey(key);
}

static bool Among(const std::vector<std::wstring>& ids, const std::wstring& id)
{
    return std::any_of(ids.begin(), ids.end(), [&](const std::wstring& x) { return Same(x, id); });
}

bool BothKnown(const std::vector<std::wstring>& pair, const Look& look)
{
    return pair.size() == 2 && Among(look.hubs, pair[0]) && Among(look.hubs, pair[1])
        && std::all_of(look.on_usb.begin(), look.on_usb.end(), [&](const std::wstring& id) { return Among(pair, id); });
}

void Screens::Tick(uint64_t now)
{
    if (!pair_read) {
        pair_read = true;
        pair = ReadPair();
        both = !pair.empty() && BothKnown(pair, Find(false));
    }
    first.own = both ? pair[0] : std::wstring();
    second.own = both ? pair[1] : std::wstring();
    const bool looked = first.Tick(now);
    if (both)
        second.Tick(now);
    // (the one shown stays shown until the other has an outage and it has none)
    const memsensors::PortBlock &shown = Block(), &other = (shows_second ? first : second).Block();
    if (shown.state == uint8_t(PortState::None) && other.state != uint8_t(PortState::None))
        shows_second = !shows_second;
    if (!looked)
        return;
    const Look& look = first.Last();
    if (look.forget)
        pair.clear();
    if (look.on_usb.size() == 2 && !(Among(pair, look.on_usb[0]) && Among(pair, look.on_usb[1]))) {
        // (a screen that stayed in its place keeps its watch)
        const bool swap = pair.size() == 2 && (Same(look.on_usb[0], pair[1]) || Same(look.on_usb[1], pair[0]));
        pair = { look.on_usb[swap], look.on_usb[!swap] };
        WritePair(pair);
    }
    both = BothKnown(pair, look);
}

static bool OwnerSaysGone()
{
    HANDLE said = OpenEventW(SYNCHRONIZE, FALSE, screenmemory::gone_event);
    if (said)
        CloseHandle(said);
    return said != nullptr;
}

void Watch::EndOutage()
{
    block.state = uint8_t(PortState::None);
    block.since = 0;
    block.next_at = 0;
    seen_kind = PortCase::None;
    seen_since = first_cycle_at = nothing_since = 0;
    gave_up = false;
}

bool Watch::Tick(uint64_t now)
{
    const uint64_t due = next_look;
    if (now >= due)
        last = Find(false, own);
    Follow(now, now >= due);
    return now >= due;
}

void Watch::Follow(uint64_t now, bool looked)
{
    block.magic = memsensors::port_magic;
    block.max = max_cycles;
    block.tick = now;
    /* GetTickCount64 counts on while the PC sleeps. After it wakes, USB is still being resumed:
     * the 15 s or 60 s hold applies again, and the next reset moves on by the time asleep. */
    if (last_tick && now - last_tick > wake_gap) {
        uint64_t asleep = now - last_tick;
        if (seen_since)
            seen_since = now;
        if (first_cycle_at)
            first_cycle_at += asleep;
        if (nothing_since)
            nothing_since += asleep;
        // The 24 hours are of time awake, as the schedule within them. Not for an outage that went
        // quiet: that one ends in real time, so that a failure days later is a new one.
        if (block.since && block.state != uint8_t(PortState::None))
            block.since += asleep;
    }
    last_tick = now;
    if (!looked)
        return;
    next_look = now + (block.last_at && now - block.last_at < watch_after_reset ? look_after_reset : look_every);
    const Look& look = last;
    if (remembers)
        Remember(look);

    // The screen is on USB: an outage is over, and the next one starts afresh
    if (look.back) {
        if (block.since || gave_up)
            block.back_at = now;
        EndOutage();
        hub_was_running = true;
        return;
    }
    // The screen's hub running again after it was not: the resets start afresh
    if (look.hub_running && !hub_was_running && gave_up) {
        EndOutage();
        block.cycles = 0;
    }
    hub_was_running = look.hub_running;
    // Its owner says that there is no screen any more: nothing to bring back (looked at each time,
    // so the resets go on once a screen turns up or that is taken back)
    if (OwnerSaysGone()) {
        if (block.state != uint8_t(PortState::None))
            EndOutage();
        return;
    }
    if (gave_up)
        return;

    if (!look.target) {
        seen_kind = PortCase::None;
        seen_since = 0;
        if (block.state == uint8_t(PortState::None))
            return; // no outage, or one that went quiet (below)
        // An outage without resets ends here
        if (!block.cycles) {
            EndOutage();
            return;
        }
        /* Nothing on the screen's port after a reset: at first that is the port being set up
         * again. After a quarter of an hour the tray hears no more of it, but the outage is kept
         * with its count and schedule: if the port fails again within 24 hours of the outage's
         * start, it goes on from there (only the screen back on USB starts the count afresh). */
        if (!nothing_since)
            nothing_since = now;
        if (now - nothing_since >= nothing_limit) {
            block.state = uint8_t(PortState::None);
            block.next_at = 0;
            nothing_since = 0;
        }
        return;
    }
    nothing_since = 0;
    if (block.since && now - block.since >= outage_limit && block.state == uint8_t(PortState::None))
        EndOutage(); // one that went quiet more than a day ago: this is a new one
    if (!block.since) {
        block.since = now;
        block.cycles = 0;
        block.last = 0;
        block.error = block.status = 0;
        block.last_at = 0;
        block.state = uint8_t(PortState::Waiting);
    } else if (block.state == uint8_t(PortState::None)) {
        block.state = uint8_t(block.cycles ? PortState::Cycling : PortState::Waiting); // it went quiet; it goes on
    }
    if (look.target.kind != seen_kind) {
        seen_kind = look.target.kind;
        seen_since = now;
    }
    block.kind = uint8_t(look.target.kind);
    block.hub = uint8_t(look.target.hub_kind);
    block.port = look.target.port;

    // No reset after the 27th, nor 24 hours or more after the outage began; the last one is given
    // a minute before the helper says it gave up
    bool none_left = block.cycles >= max_cycles
        || (block.cycles && first_cycle_at + DueAfterFirst(block.cycles) >= block.since + outage_limit);
    if (none_left || now - block.since >= outage_limit) {
        block.next_at = 0;
        if (!block.last_at || now - block.last_at >= minute) {
            block.state = uint8_t(PortState::GaveUp);
            gave_up = true;
        }
        return;
    }
    uint64_t wait = look.target.kind == PortCase::LcdGone ? lcd_wait : failed_wait;
    uint64_t due = seen_since + wait;
    if (block.cycles)
        due = std::max(due, first_cycle_at + DueAfterFirst(block.cycles));
    block.next_at = due;
    if (now < due) {
        next_look = std::min(next_look, due);
        return;
    }
    // At most 27 resets in any 24 hours, whatever outage they belong to
    if (made[made_next] && now - made[made_next] < outage_limit) {
        block.next_at = made[made_next] + outage_limit;
        return;
    }
    if (RecentlyReset(look.target, controller_quiet)) {
        next_look = now + look_every; // Windows is setting that hub up again: not now
        return;
    }
    CycleResult r = Cycle(look.target);
    made[made_next] = now;
    made_next = (made_next + 1) % max_cycles;
    if (!block.cycles)
        first_cycle_at = now;
    block.cycles++;
    block.last_at = now;
    block.last = r.ok ? 1 : 2;
    block.error = r.error;
    block.status = r.status;
    block.state = uint8_t(PortState::Cycling);
    block.next_at = block.cycles < max_cycles ? first_cycle_at + DueAfterFirst(block.cycles) : 0;
    next_look = now + look_after_reset;
}

} // namespace screenport
