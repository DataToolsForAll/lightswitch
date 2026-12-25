// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Where the Universal Screen's USB hub was last seen, and what is on that port now. Shared by the
 * sensor helper (lsw-sensors/screen-port.cpp) and the tray; both only read here. The memory is
 * written by the running helper alone (as SYSTEM, in screen-port.cpp), into a key under HKLM that
 * only administrators can write and every user can read.
 *
 * Why it is kept: the helper tells the screen's port by Windows' own entries for the screen's
 * parts, kept even while they are gone. "Uninstall the device" in Device Manager, or pnputil
 * /remove-device, deletes those entries; if the screen fails just then, Windows shows only an
 * "Unknown USB Device" on its port, and nothing would tie that port to the screen any more. The
 * memory is that tie: the hub above the screen's hub, the port number on it, and the screen's hub's
 * own id, as Windows' entries last gave them. It is used only while Windows' entries identify no
 * hub of the screen at all.
 *
 * In the registry (64-bit view): HKLM\SOFTWARE\Lightswitch\ScreenPort
 *   Hub        REG_SZ     the parent hub's instance id (often a root hub), e.g. USB\ROOT_HUB30\4&1A2B3C4D&0&0
 *   Port       REG_DWORD  the port number on it, 1..255
 *   ScreenHub  REG_SZ     the screen's hub's instance id there, e.g. USB\VID_1A86&PID_8091\5&2B3C4D5E&0&3
 *   Seen       REG_QWORD  FILETIME (UTC) of the last time Windows' own entries placed it there
 *                         (shown as a local date)
 *   Screens    REG_MULTI_SZ  with two screens: both hubs' instance ids, as they were when both were on
 *                         USB at the same time (read and written by the helper alone)
 * The uninstaller deletes the key. */
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <devpropdef.h>

#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

namespace screenmemory {

inline constexpr wchar_t key[] = L"SOFTWARE\\Lightswitch\\ScreenPort";
inline constexpr wchar_t value_hub[] = L"Hub";
inline constexpr wchar_t value_port[] = L"Port";
inline constexpr wchar_t value_screen_hub[] = L"ScreenHub";
inline constexpr wchar_t value_seen[] = L"Seen";
inline constexpr wchar_t value_screens[] = L"Screens";

// The Universal Screen's parts, as instance id prefixes (the hardware part of the id and its backslash)
inline constexpr wchar_t screen_hub_prefix[] = L"USB\\VID_1A86&PID_8091\\";
inline constexpr wchar_t screen_lcd_prefix[] = L"USB\\VID_1CBE&PID_A088\\";
inline constexpr wchar_t screen_ring_prefix[] = L"USB\\VID_0416&PID_8050\\";
// What Windows lists on a port whose device did not answer: USB\VID_0000&PID_xxxx\<suffix>
inline constexpr wchar_t unknown_prefix[] = L"USB\\VID_0000&PID_";

/// An event the tray holds while the signed-in person says that there is no Universal Screen any more
/// ("Not available on this PC"): the helper then leaves its port alone. Anyone may make it; all it can
/// do is keep a reset from being made.
inline constexpr wchar_t gone_event[] = L"Global\\Lightswitch.ScreenGone.{7C0B7B0E-52D5-4C0B-9A53-3E0F4C2B8D61}";

inline constexpr size_t max_id = 200; // MAX_DEVICE_ID_LEN

/// DEVPKEY_Device_Address: a USB device's port on its parent hub
inline constexpr DEVPROPKEY key_address = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 30 };

/// Equal, ignoring case, as Windows compares device instance ids
inline bool Same(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && a.size() == b.size() && a.size() < 0x7FFFFFFF
        && CompareStringOrdinal(a.c_str(), int(a.size()), b.c_str(), int(b.size()), TRUE) == CSTR_EQUAL;
}

inline bool StartsWith(const std::wstring& s, const wchar_t* prefix)
{
    size_t n = wcslen(prefix);
    return s.size() > n && CompareStringOrdinal(s.c_str(), int(n), prefix, int(n), TRUE) == CSTR_EQUAL;
}

/// USB\VID_0000&PID_xxxx\<suffix>: four hex digits, then the suffix
inline bool IsUnknownDevice(const std::wstring& id)
{
    size_t n = wcslen(unknown_prefix);
    if (!StartsWith(id, unknown_prefix) || id.size() < n + 6 || id[n + 4] != L'\\')
        return false;
    for (size_t i = n; i < n + 4; i++)
        if (!iswxdigit(id[i]))
            return false;
    return true;
}

inline bool IsScreenPart(const std::wstring& id)
{
    return StartsWith(id, screen_lcd_prefix) || StartsWith(id, screen_ring_prefix);
}

inline bool IsRootHub(const std::wstring& id)
{
    return StartsWith(id, L"USB\\ROOT_HUB");
}

inline bool Property(DEVINST inst, const DEVPROPKEY& key, DEVPROPTYPE want, void* buf, ULONG size)
{
    DEVPROPTYPE type = 0;
    ULONG n = size;
    return CM_Get_DevNode_PropertyW(inst, &key, &type, static_cast<PBYTE>(buf), &n, 0) == CR_SUCCESS && type == want && n <= size;
}

/// A device present on one of a hub's ports (a direct child of it in the device tree)
struct Child
{
    std::wstring id;
    DEVINST inst = 0;
    uint32_t address = 0;
    bool running = false, failed = false;
    ULONG problem = 0;
};

/// What is on a present hub's ports now. False when that cannot be read in full (then nothing is
/// done for that hub); at most 64 children, each id under MAX_DEVICE_ID_LEN.
inline bool Children(DEVINST hub, std::vector<Child>& out)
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
        ch.inst = c;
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

/// A device node as Windows lists it, present or gone: what the helper's case A1 looks at on the
/// port where the screen's hub was
struct PortNode
{
    std::wstring id;
    std::wstring parent;     ///< its parent hub's instance id
    uint32_t address = 0;    ///< its port on that hub, 0 when not known
    uint64_t arrival = 0;    ///< FILETIME of its last arrival, 0 when not known
    bool screen = false;     ///< the screen's LCD or ring, or a hub the helper takes for the screen's
};

/** Case A1's last test (lsw-sensors/screen-port.cpp): whether something else has been on the port
 * where the screen's hub `hub` was since that hub last arrived there (Windows keeps listing a hub
 * that is gone until someone removes it). Returns the first of `nodes` on that port (same parent
 * hub, same port number) that is not that hub, not the screen's, not a device Windows could not
 * set up (USB\VID_0000) and arrived after the hub; nullptr when there is none. When an arrival
 * time is not known (0), the device's or the hub's, that device does not count. */
inline const PortNode* LaterOnPort(const PortNode& hub, const std::vector<PortNode>& nodes)
{
    if (!hub.arrival || hub.address < 1)
        return nullptr;
    for (const PortNode& n : nodes)
        if (Same(n.parent, hub.parent) && n.address == hub.address && !Same(n.id, hub.id) && !n.screen && !IsUnknownDevice(n.id)
            && n.arrival > hub.arrival)
            return &n;
    return nullptr;
}

/// What the helper remembers
struct Memory
{
    bool valid = false;
    std::wstring hub;        ///< the hub the screen's hub was on
    uint8_t port = 0;        ///< its port on that hub
    std::wstring screen_hub; ///< the screen's hub's instance id there
    uint64_t seen = 0;       ///< FILETIME, 0 when not known
};

/// An instance id as Windows makes them for a USB device: nothing else is believed from the registry
inline bool PlainUsbId(const std::wstring& id)
{
    if (id.size() < 5 || id.size() >= max_id || !StartsWith(id, L"USB\\"))
        return false;
    for (wchar_t c : id)
        if (!(iswalnum(c) || c == L'\\' || c == L'&' || c == L'_' || c == L'.' || c == L'-' || c == L'#'))
            return false;
    return true;
}

/// Reads the memory; false (and nothing in `m`) when there is none or it is not well-formed
inline bool Read(Memory& m)
{
    m = {};
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS)
        return false;
    auto text = [&](const wchar_t* name, std::wstring& out) {
        wchar_t buf[max_id + 1] = {};
        DWORD size = DWORD(sizeof(buf) - sizeof(wchar_t));
        if (RegGetValueW(k, nullptr, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
            return false;
        out.assign(buf, wcsnlen(buf, max_id));
        return true;
    };
    Memory r;
    DWORD port = 0, size = sizeof(port);
    ULONGLONG seen = 0;
    DWORD seen_size = sizeof(seen);
    bool ok = text(value_hub, r.hub) && text(value_screen_hub, r.screen_hub)
        && RegGetValueW(k, nullptr, value_port, RRF_RT_REG_DWORD, nullptr, &port, &size) == ERROR_SUCCESS;
    if (RegGetValueW(k, nullptr, value_seen, RRF_RT_REG_QWORD, nullptr, &seen, &seen_size) == ERROR_SUCCESS)
        r.seen = seen;
    RegCloseKey(k);
    if (!ok || port < 1 || port > 255 || !PlainUsbId(r.hub) || !PlainUsbId(r.screen_hub) || !StartsWith(r.screen_hub, screen_hub_prefix)
        || Same(r.hub, r.screen_hub))
        return false;
    r.port = uint8_t(port);
    r.valid = true;
    m = std::move(r);
    return true;
}

/// What is on the remembered port now
struct OnPort
{
    enum class What
    {
        HubNotRunning, ///< the remembered hub is not there, or not running: nothing is done
        Unreadable,    ///< what is on its ports could not be read
        Nothing,       ///< nothing on that port
        Unknown,       ///< a device Windows could not set up (USB\VID_0000&PID_xxxx)
        ScreenKindHub, ///< a hub with the screen's hub's ids (USB\VID_1A86&PID_8091)
        Other,         ///< anything else
    };
    What what = What::HubNotRunning;
    std::wstring id;       ///< what is on the port
    bool running = false, failed = false;
    ULONG problem = 0;
    std::wstring other;    ///< ScreenKindHub: a device on it that is no part of the screen (then it is not the screen's)
    bool unreadable = false; ///< ScreenKindHub: what is on its own ports could not be read
};

/// Looks at the remembered hub and port in Windows' device tree; changes nothing
inline OnPort LookAt(const Memory& m)
{
    OnPort r;
    if (!m.valid)
        return r;
    DEVINST parent = 0;
    if (CM_Locate_DevNodeW(&parent, const_cast<DEVINSTID_W>(m.hub.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return r;
    ULONG status = 0, problem = 0;
    if (CM_Get_DevNode_Status(&status, &problem, parent, 0) != CR_SUCCESS || !(status & DN_STARTED) || (status & DN_HAS_PROBLEM))
        return r;
    std::vector<Child> on;
    if (!Children(parent, on)) {
        r.what = OnPort::What::Unreadable;
        return r;
    }
    const Child* c = nullptr;
    for (const Child& ch : on)
        if (ch.address == m.port)
            c = &ch;
    if (!c) {
        r.what = OnPort::What::Nothing;
        return r;
    }
    r.id = c->id;
    r.running = c->running;
    r.failed = c->failed;
    r.problem = c->problem;
    if (IsUnknownDevice(c->id)) {
        r.what = OnPort::What::Unknown;
    } else if (StartsWith(c->id, screen_hub_prefix)) {
        r.what = OnPort::What::ScreenKindHub;
        std::vector<Child> below;
        if (!Children(c->inst, below))
            r.unreadable = true;
        for (const Child& b : below)
            if (!IsScreenPart(b.id) && !IsUnknownDevice(b.id))
                r.other = b.id;
    } else {
        r.what = OnPort::What::Other;
    }
    return r;
}

} // namespace screenmemory
