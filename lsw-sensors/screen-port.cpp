// SPDX-License-Identifier: GPL-3.0-or-later
/* Resetting the Universal Screen's USB port: the sensor helper's one write that is not a sensor.
 *
 * What it does: when this PC's Lian Li Universal Screen has dropped off USB, it resets the one USB
 * port the screen sits on (IOCTL_USB_HUB_CYCLE_PORT on that port's hub: the port goes down and
 * comes back, and the screen is set up afresh, as after a replug), on a capped schedule.
 *
 * What it can never be made to do: reset any other port, or restart or re-enumerate a hub, a root
 * hub or a controller. It takes no input: nothing from the tray, the command line, a file, the
 * registry or the environment names a device. The port is found here, from Windows' device tree
 * (written only by Windows' Plug and Play manager), and only where it is tied by position to the
 * screen's own hub (USB\VID_1A86&PID_8091), a hub that has or had the screen's LCD
 * (USB\VID_1CBE&PID_A088) or LED ring (USB\VID_0416&PID_8050) on it and has nothing else on it now
 * (so the Lian Li wireless receiver's hub, same ids, never counts, even where it took the screen's
 * old place and id). A PC on which no such hub was ever seen has nothing to reset. The worst it
 * can do: reset the port where the screen's hub or LCD was while nothing working is on it, at most
 * 27 times in any 24 hours.
 *
 * The three cases (Find):
 *   A1  a device Windows could not set up (USB\VID_0000&PID_xxxx, code 10 or 43) on the very
 *       port where the screen's hub was: same parent hub, same port number, same instance suffix;
 *   A2  the screen's hub itself listed with problem code 10 or 43: its port on its parent hub;
 *   B   the screen's hub runs, but its LCD is gone from it or listed with code 10 or 43, and nothing
 *       else is on the LCD's port: that port on the screen's hub (never the hub's own upstream
 *       port: in November 2026 resetting that looped and left the hub failed).
 * In A1 and A2 the parent hub must be running; every id is compared whole, ignoring case, as
 * Windows compares instance ids. A device disabled, without a driver or with any other problem
 * code is left alone. With a Universal Screen on USB nothing is done (one screen is looked after),
 * and only the LCD's drop counts in case B (a ring that fails while the LCD runs is not reset).
 *
 * When (Watch::Tick): a look every 30 s. A case A device must have been failed for 15 s
 * (Windows' own retries come first); case B's LCD gone for 60 s while its hub ran (the tray's
 * Reconnect takes it away for some seconds on purpose), counting from a wake from sleep afresh.
 * Then a reset, and the next ones 1, 5 and 15 minutes and 1, 2 ... 23 hours after the first, at most 24 hours from the outage's start;
 * then none until the screen's hub runs again or the helper starts again. Never more than 27 in
 * any 24 hours, over all outages, while the helper runs. None while Windows re-enumerated the hub
 * or its controller less than two minutes ago. The screen back on USB (its hub running with its
 * LCD) ends the outage; a port with nothing on it for 15 minutes after a reset only quiets it, and
 * if it fails again within the outage's 24 hours the schedule goes on. What it does goes into the block the tray reads
 * (MemorySensors.h); it writes no file and no log. */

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

#include <algorithm>
#include <cwchar>
#include <cwctype>

namespace screenport {
namespace {

using memsensors::PortCase;
using memsensors::PortHub;
using memsensors::PortState;

static_assert(IOCTL_USB_HUB_CYCLE_PORT == 0x220444, "IOCTL_USB_HUB_CYCLE_PORT as Microsoft documents it");

// The device properties read (devpkey.h), and the USB hub interface (usbiodef.h)
constexpr DEVPROPKEY key_parent = { { 0x4340a6c5, 0x93fa, 0x4706, { 0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7 } }, 8 };
constexpr DEVPROPKEY key_address = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 30 };
constexpr DEVPROPKEY key_arrival = { { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 102 };
constexpr GUID usb_hub_interface = { 0xf18a0e88, 0xc30c, 0x11d0, { 0x88, 0x15, 0x00, 0xa0, 0xc9, 0x06, 0xbe, 0xd8 } };

// The Universal Screen's parts, as instance id prefixes (the hardware part of the id and its backslash)
constexpr wchar_t screen_hub_prefix[] = L"USB\\VID_1A86&PID_8091\\";
constexpr wchar_t screen_lcd_prefix[] = L"USB\\VID_1CBE&PID_A088\\";
constexpr wchar_t screen_ring_prefix[] = L"USB\\VID_0416&PID_8050\\";
// What Windows lists on a port whose device did not answer: USB\VID_0000&PID_xxxx\<suffix>
constexpr wchar_t unknown_prefix[] = L"USB\\VID_0000&PID_";

constexpr size_t max_id = 200;              // MAX_DEVICE_ID_LEN
constexpr ULONG max_list_chars = 1u << 20;  // the USB devices' id list, at most 2 MB
constexpr ULONG max_interface_chars = 4096;

/// Equal, ignoring case, as Windows compares device instance ids
bool Same(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && a.size() == b.size() && a.size() < 0x7FFFFFFF
        && CompareStringOrdinal(a.c_str(), int(a.size()), b.c_str(), int(b.size()), TRUE) == CSTR_EQUAL;
}

bool StartsWith(const std::wstring& s, const wchar_t* prefix)
{
    size_t n = wcslen(prefix);
    return s.size() > n && CompareStringOrdinal(s.c_str(), int(n), prefix, int(n), TRUE) == CSTR_EQUAL;
}

/// USB\VID_0000&PID_xxxx\<suffix>: four hex digits, then the suffix
bool IsUnknownDevice(const std::wstring& id)
{
    size_t n = wcslen(unknown_prefix);
    if (!StartsWith(id, unknown_prefix) || id.size() < n + 6 || id[n + 4] != L'\\')
        return false;
    for (size_t i = n; i < n + 4; i++)
        if (!iswxdigit(id[i]))
            return false;
    return true;
}

/// The part after the last backslash: for a device without a serial number, its parent's prefix
/// and its port ("8&1FB63BB6&0&8")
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

bool Property(DEVINST inst, const DEVPROPKEY& key, DEVPROPTYPE want, void* buf, ULONG size)
{
    DEVPROPTYPE type = 0;
    ULONG n = size;
    return CM_Get_DevNode_PropertyW(inst, &key, &type, static_cast<PBYTE>(buf), &n, 0) == CR_SUCCESS && type == want && n <= size;
}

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

/// A device present on one of a hub's ports (a direct child of it in the device tree)
struct Child
{
    std::wstring id;
    uint32_t address = 0;
    bool running = false, failed = false;
    ULONG problem = 0;
};

/// What is on a present hub's ports now. False when that cannot be read in full (then nothing is
/// done for that hub); at most 64 children, each id under MAX_DEVICE_ID_LEN.
bool Children(DEVINST hub, std::vector<Child>& out)
{
    out.clear();
    DEVINST c = 0;
    CONFIGRET cr = CM_Get_Child(&c, hub, 0);
    if (cr == CR_NO_SUCH_DEVNODE)
        return true; // nothing on it
    if (cr != CR_SUCCESS)
        return false;
    for (int i = 0; i < 64; i++) {
        Child ch;
        wchar_t id[max_id + 1] = {};
        if (CM_Get_Device_IDW(c, id, ULONG(max_id), 0) != CR_SUCCESS)
            return false;
        ch.id.assign(id, wcsnlen(id, max_id));
        ULONG status = 0, problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, c, 0) == CR_SUCCESS) {
            ch.failed = status & DN_HAS_PROBLEM;
            ch.running = (status & DN_STARTED) && !ch.failed;
            ch.problem = ch.failed ? problem : 0;
        }
        UINT32 address = 0;
        if (Property(c, key_address, DEVPROP_TYPE_UINT32, &address, sizeof(address)))
            ch.address = address;
        out.push_back(std::move(ch));
        cr = CM_Get_Sibling(&c, c, 0);
        if (cr == CR_NO_SUCH_DEVNODE)
            return true;
        if (cr != CR_SUCCESS)
            return false;
    }
    return false; // more than a hub has ports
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

bool IsScreenPart(const std::wstring& id)
{
    return StartsWith(id, screen_lcd_prefix) || StartsWith(id, screen_ring_prefix);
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

} // namespace

Look Find(bool explain)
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
        note(had_parts ? L"no hub of the Universal Screen can be told apart now: nothing to reset"
                       : L"no hub of a Universal Screen was ever on this PC: nothing to reset");
        return look;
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

void Watch::EndOutage()
{
    block.state = uint8_t(PortState::None);
    block.since = 0;
    block.next_at = 0;
    seen_kind = PortCase::None;
    seen_since = first_cycle_at = nothing_since = 0;
    gave_up = false;
}

void Watch::Tick(uint64_t now)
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
    }
    last_tick = now;
    if (now < next_look)
        return;
    next_look = now + (block.last_at && now - block.last_at < watch_after_reset ? look_after_reset : look_every);
    Look look = Find(false);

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
