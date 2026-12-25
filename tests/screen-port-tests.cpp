// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The sensor helper's reset of a dropped Universal Screen's USB port (lsw-sensors/screen-port.cpp),
 * for one screen and for two, against made-up hubs. The file is compiled into this one with Windows'
 * device tree, registry, hubs and clock replaced by the ones below: nothing here reaches the PC's. */

#include <winsock2.h>
#include <windows.h>
#include <cfgmgr32.h>
#include <devpropdef.h>
#include <winioctl.h>
#include <usbioctl.h>

#include "MemorySensors.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

struct Device
{
    std::wstring id, parent;
    ULONG port = 0;
    bool present = true;
    ULONG problem = 0; ///< 0: it runs
    uint64_t arrival = 1000;
};
std::vector<Device> tree;                                  ///< a DEVINST is its place in it, from 1
std::map<std::wstring, std::pair<DWORD, std::vector<BYTE>>> registry; ///< the one key's values
int registry_writes = 0;
uint64_t clock_ms = 0;
std::wstring open_hub;
struct Reset
{
    uint64_t at;
    std::wstring hub;
    ULONG port;
};
std::vector<Reset> resets;
std::function<void(const Reset&)> on_reset;

Device* At(DEVINST inst) { return inst >= 1 && inst <= tree.size() ? &tree[inst - 1] : nullptr; }
bool SameId(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

CONFIGRET SimLocate(DEVINST* inst, DEVINSTID_W id, ULONG flags)
{
    for (size_t i = 0; i < tree.size(); i++)
        if (SameId(tree[i].id, id) && (tree[i].present || flags == CM_LOCATE_DEVNODE_PHANTOM)) {
            *inst = DEVINST(i + 1);
            return CR_SUCCESS;
        }
    return CR_NO_SUCH_DEVNODE;
}
CONFIGRET SimStatus(ULONG* status, ULONG* problem, DEVINST inst, ULONG)
{
    Device* d = At(inst);
    if (!d || !d->present)
        return CR_NO_SUCH_DEVINST;
    *status = d->problem ? DN_HAS_PROBLEM : DN_STARTED;
    *problem = d->problem;
    return CR_SUCCESS;
}
CONFIGRET SimProperty(DEVINST inst, const DEVPROPKEY* key, DEVPROPTYPE* type, PBYTE buf, ULONG* size, ULONG)
{
    Device* d = At(inst);
    if (!d)
        return CR_NO_SUCH_DEVINST;
    auto give = [&](DEVPROPTYPE t, const void* data, size_t n) {
        if (n > *size)
            return CR_BUFFER_SMALL;
        *type = t;
        *size = ULONG(n);
        memcpy(buf, data, n);
        return CR_SUCCESS;
    };
    switch (key->pid) {
    case 30: return give(DEVPROP_TYPE_UINT32, &d->port, sizeof(ULONG));
    case 8: return give(DEVPROP_TYPE_STRING, d->parent.c_str(), (d->parent.size() + 1) * sizeof(wchar_t));
    case 102: {
        FILETIME t = { DWORD(d->arrival), DWORD(d->arrival >> 32) };
        return give(DEVPROP_TYPE_FILETIME, &t, sizeof(t));
    }
    }
    return CR_NO_SUCH_VALUE;
}
std::wstring AllIds()
{
    std::wstring all;
    for (const Device& d : tree)
        if (d.id.rfind(L"USB\\", 0) == 0)
            all += d.id + L'\0';
    return all + L'\0';
}
CONFIGRET SimListSize(ULONG* size, PCWSTR, ULONG)
{
    *size = ULONG(AllIds().size());
    return CR_SUCCESS;
}
CONFIGRET SimList(PCWSTR, PWCHAR buf, ULONG size, ULONG)
{
    const std::wstring all = AllIds();
    if (all.size() > size)
        return CR_BUFFER_SMALL;
    memcpy(buf, all.data(), all.size() * sizeof(wchar_t));
    return CR_SUCCESS;
}
bool IsRunningHub(const std::wstring& id)
{
    return std::any_of(tree.begin(), tree.end(), [&](const Device& d) {
        return SameId(d.id, id) && d.present && !d.problem && (id.find(L"HUB") != id.npos || id.find(L"PID_8091") != id.npos);
    });
}
CONFIGRET SimInterfaceSize(ULONG* size, LPGUID, DEVINSTID_W id, ULONG)
{
    *size = IsRunningHub(id) ? ULONG(wcslen(id) + 6) : 1;
    return CR_SUCCESS;
}
CONFIGRET SimInterface(LPGUID, DEVINSTID_W id, PWCHAR buf, ULONG size, ULONG)
{
    swprintf(buf, size, L"\\\\?\\%ls", id);
    return CR_SUCCESS;
}
CONFIGRET SimNextChild(DEVINST* out, const std::wstring& parent, size_t from)
{
    for (size_t i = from; i < tree.size(); i++)
        if (tree[i].present && SameId(tree[i].parent, parent)) {
            *out = DEVINST(i + 1);
            return CR_SUCCESS;
        }
    return CR_NO_SUCH_DEVNODE;
}
CONFIGRET SimChild(DEVINST* out, DEVINST inst, ULONG) { return SimNextChild(out, At(inst)->id, 0); }
CONFIGRET SimSibling(DEVINST* out, DEVINST inst, ULONG) { return SimNextChild(out, At(inst)->parent, inst); }
CONFIGRET SimId(DEVINST inst, PWCHAR buf, ULONG size, ULONG)
{
    swprintf(buf, size, L"%ls", At(inst)->id.c_str());
    return CR_SUCCESS;
}

LSTATUS SimOpenKey(HKEY, PCWSTR, DWORD, REGSAM, HKEY* key)
{
    *key = reinterpret_cast<HKEY>(INT_PTR(1));
    return registry.empty() ? ERROR_FILE_NOT_FOUND : ERROR_SUCCESS;
}
LSTATUS SimCreateKey(HKEY, PCWSTR, DWORD, PWSTR, DWORD, REGSAM, const SECURITY_ATTRIBUTES*, HKEY* key, DWORD*)
{
    *key = reinterpret_cast<HKEY>(INT_PTR(1));
    return ERROR_SUCCESS;
}
LSTATUS SimSetValue(HKEY, PCWSTR name, DWORD, DWORD type, const BYTE* data, DWORD size)
{
    registry[name] = { type, { data, data + size } };
    registry_writes++;
    return ERROR_SUCCESS;
}
LSTATUS SimGetValue(HKEY, PCWSTR, PCWSTR name, DWORD, DWORD*, void* buf, DWORD* size)
{
    auto it = registry.find(name);
    if (it == registry.end())
        return ERROR_FILE_NOT_FOUND;
    if (it->second.second.size() > *size)
        return ERROR_MORE_DATA;
    *size = DWORD(it->second.second.size());
    memcpy(buf, it->second.second.data(), *size);
    return ERROR_SUCCESS;
}
LSTATUS SimDeleteKey(HKEY, PCWSTR, REGSAM, DWORD)
{
    registry.clear();
    return ERROR_SUCCESS;
}
LSTATUS SimCloseKey(HKEY) { return ERROR_SUCCESS; }

HANDLE SimCreateFile(PCWSTR path, DWORD, DWORD, SECURITY_ATTRIBUTES*, DWORD, DWORD, HANDLE)
{
    open_hub = path + 4;
    return reinterpret_cast<HANDLE>(INT_PTR(1));
}
WINBOOL SimIoControl(HANDLE, DWORD code, void* in, DWORD, void*, DWORD, DWORD*, OVERLAPPED*)
{
    if (code != IOCTL_USB_HUB_CYCLE_PORT)
        return FALSE;
    resets.push_back({ clock_ms, open_hub, static_cast<USB_CYCLE_PORT_PARAMS*>(in)->ConnectionIndex });
    if (on_reset)
        on_reset(resets.back());
    return TRUE;
}
WINBOOL SimCloseHandle(HANDLE) { return TRUE; }
bool said_gone = false;
HANDLE SimOpenEvent(DWORD, WINBOOL, const wchar_t*) { return said_gone ? HANDLE(1) : nullptr; }
void SimTime(FILETIME* t)
{
    const uint64_t now = 0x01DC000000000000ull + clock_ms * 10000;
    *t = { DWORD(now), DWORD(now >> 32) };
}

} // namespace

// The helper's file, with these in place of Windows' (and names of its own beside the program's copy)
#define screenmemory screenmemory_simulated
#define screenport screenport_simulated
#define CM_Locate_DevNodeW SimLocate
#define CM_Get_DevNode_Status SimStatus
#define CM_Get_DevNode_PropertyW SimProperty
#define CM_Get_Device_ID_List_SizeW SimListSize
#define CM_Get_Device_ID_ListW SimList
#define CM_Get_Device_Interface_List_SizeW SimInterfaceSize
#define CM_Get_Device_Interface_ListW SimInterface
#define CM_Get_Child SimChild
#define CM_Get_Sibling SimSibling
#define CM_Get_Device_IDW SimId
#define RegOpenKeyExW SimOpenKey
#define RegCreateKeyExW SimCreateKey
#define RegSetValueExW SimSetValue
#define RegGetValueW SimGetValue
#define RegDeleteKeyExW SimDeleteKey
#define RegCloseKey SimCloseKey
#define CreateFileW SimCreateFile
#define DeviceIoControl SimIoControl
#define CloseHandle SimCloseHandle
#define OpenEventW SimOpenEvent
#define GetSystemTimeAsFileTime SimTime
#include "../lsw-sensors/screen-port.cpp"

namespace {

int failed = 0;

void Check(bool ok, const char* what, const std::string& detail = {})
{
    if (!ok) {
        failed++;
        std::printf("FAIL: screen port: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

using memsensors::PortState;
constexpr uint64_t kMinute = 60000, kHour = 60 * kMinute;
const std::wstring root = L"USB\\ROOT_HUB30\\4&1A2B3C4D&0&0";

/// The device tree's name for what is on a port of the root hub (by its place, as without a serial number)
std::wstring HubOn(ULONG port) { return L"USB\\VID_1A86&PID_8091\\5&2B3C4D5E&0&" + std::to_wstring(port); }
std::wstring LcdOn(ULONG port) { return L"USB\\VID_1CBE&PID_A088\\MADEUP" + std::to_wstring(port); }
std::wstring FailedOn(ULONG port) { return L"USB\\VID_0000&PID_0002\\5&2B3C4D5E&0&" + std::to_wstring(port); }

Device& Get(const std::wstring& id)
{
    return *std::find_if(tree.begin(), tree.end(), [&](const Device& d) { return d.id == id; });
}
void Plug(ULONG port)
{
    tree.push_back({ HubOn(port), root, port });
    tree.push_back({ LcdOn(port), HubOn(port), 1 });
    tree.push_back({ L"USB\\VID_0416&PID_8050\\7&R&0&" + std::to_wstring(port), HubOn(port), 2 });
}
/// All of a screen's parts there, or gone
void Present(ULONG port, bool present)
{
    for (Device& d : tree)
        if (d.id == HubOn(port) || d.parent == HubOn(port))
            d.present = present;
}
/// Its hub doesn't come up: Windows lists a failed device where it was
void FailHub(ULONG port)
{
    Present(port, false);
    tree.push_back({ FailedOn(port), root, port, true, 43, 2000 });
}
void Clear()
{
    tree = { { root, L"PCI\\VEN_8086&DEV_0000\\0", 0 } };
    registry.clear();
    registry_writes = 0;
    resets.clear();
    on_reset = nullptr;
    clock_ms += 100 * kHour;
}
void Run(screenport::Screens& s, uint64_t ms)
{
    for (const uint64_t end = clock_ms + ms; clock_ms < end; clock_ms += 5000)
        s.Tick(clock_ms);
}
int ResetsOf(const std::wstring& hub, ULONG port)
{
    return int(std::count_if(resets.begin(), resets.end(), [&](const Reset& r) { return r.hub == hub && r.port == port; }));
}
/// The most resets of one port in any 24 hours
int WorstDay()
{
    int worst = 0;
    for (const Reset& a : resets)
        worst = std::max(worst, int(std::count_if(resets.begin(), resets.end(), [&](const Reset& b) {
                             return b.hub == a.hub && b.port == a.port && b.at >= a.at && b.at - a.at < 24 * kHour;
                         })));
    return worst;
}

} // namespace

int ScreenPortWatchTests()
{
    using screenport::Screens;
    // One screen, as before: its LCD gone, then its hub
    {
        Clear();
        Plug(3);
        Screens s;
        Run(s, kHour);
        Check(resets.empty() && s.Block().state == 0, "a screen on USB: nothing to do");
        Get(LcdOn(3)).present = false;
        const uint64_t gone = clock_ms;
        Run(s, 20 * kMinute);
        Check(resets.size() == 4 && ResetsOf(HubOn(3), 1) == 4, "its LCD gone: the LCD's port, now and after 1, 5 and 15 minutes",
              std::to_string(resets.size()));
        Check(resets[0].at - gone >= kMinute && resets[0].at - gone <= 2 * kMinute, "not before a minute");
        Get(LcdOn(3)).present = true;
        Run(s, kMinute);
        Check(s.Block().state == 0 && s.Block().back_at > resets[3].at, "back: the outage is over");
        FailHub(3);
        on_reset = [](const Reset&) { Get(FailedOn(3)).present = false; Present(3, true); };
        Run(s, 5 * kMinute);
        Check(resets.size() == 5 && ResetsOf(root, 3) == 1 && s.Block().state == 0, "its hub failed: the port it is on, once, and it is back");
        Check(!registry.count(L"Screens"), "one screen is no pair");
    }
    // Its owner says that it is gone, in the middle of an outage; later one is there after all
    {
        Clear();
        Plug(3);
        Screens s;
        Run(s, kHour);
        FailHub(3);
        Run(s, 5 * kMinute);
        const size_t made = resets.size();
        Check(made > 0 && s.Block().state != 0, "a failed screen is reset at first");
        said_gone = true;
        Run(s, 24 * kHour);
        Check(resets.size() == made && s.Block().state == 0, "said to be gone: no more resets, and the tray hears of no outage",
              std::to_string(resets.size() - made));
        said_gone = false;
        Run(s, 5 * kMinute);
        Check(resets.size() > made, "taken back: looked after again");
    }
    // One screen that was moved to another port, and something broken where it used to be
    {
        Clear();
        Plug(3);
        Screens s;
        Run(s, kHour);
        Present(3, false);
        Plug(5);
        Run(s, kHour);
        tree.push_back({ FailedOn(3), root, 3, true, 43, 2000 });
        Run(s, 24 * kHour);
        Check(resets.empty(), "a screen that was moved: its old port is left alone");
        Screens again;
        Run(again, 24 * kHour);
        Check(resets.empty(), "... after a new start of the helper too");
    }
    // Two: either one's drop, while the other runs
    {
        Clear();
        Plug(3);
        Plug(4);
        Screens s;
        Run(s, kHour);
        Check(resets.empty() && registry.count(L"Screens"), "two on USB: known for a pair, nothing to do");
        const int written = registry_writes;
        Run(s, 12 * kHour);
        Check(registry_writes == written, "the registry isn't written again and again", std::to_string(registry_writes - written));
        Get(LcdOn(4)).present = false;
        Run(s, 20 * kMinute);
        Check(resets.size() == 4 && ResetsOf(HubOn(4), 1) == 4 && s.Block().state == uint8_t(PortState::Cycling) && s.Block().cycles == 4,
              "the second's LCD gone: its port and no other, and the tray is told", std::to_string(resets.size()));
        Get(LcdOn(4)).present = true;
        Run(s, kMinute);
        Check(s.Block().state == 0 && s.Block().back_at > resets.back().at, "and that it is back");
        resets.clear();
        FailHub(3);
        Run(s, 20 * kMinute);
        Check(resets.size() == 4 && ResetsOf(root, 3) == 4 && s.Block().port == 3 && s.Block().cycles == 4, "the first's hub failed: the port it is on");
        // The helper starts with one of them failed, as after a power cut
        resets.clear();
        Screens after_start;
        Run(after_start, 2 * kMinute);
        Check(!resets.empty() && ResetsOf(root, 3) == int(resets.size()), "failed at the start already: known from the time before");
    }
    // Both at once, for days, with the same limits for each
    {
        Clear();
        Plug(3);
        Plug(4);
        Screens s;
        Run(s, kHour);
        FailHub(3);
        Get(LcdOn(4)).present = false;
        Run(s, 24 * kHour);
        const int first = ResetsOf(root, 3), second = ResetsOf(HubOn(4), 1);
        Check(first > 20 && first <= 27 && second > 20 && second <= 27 && first + second == int(resets.size()), "both gone: each is reset on its schedule",
              std::to_string(first) + " and " + std::to_string(second));
        // They come and go again and again: never more than 27 of one port in a day
        for (int i = 0; i < 200; i++) {
            Get(FailedOn(3)).present = i % 2 != 0;
            Present(3, i % 2 == 0);
            Get(LcdOn(4)).present = i % 3 == 0;
            Run(s, 10 * kMinute);
        }
        Check(WorstDay() <= 27, "at most 27 resets of a port in any 24 hours", std::to_string(WorstDay()));
    }
    // One of two moved to another port, with something broken left behind: that isn't a screen's drop
    {
        Clear();
        Plug(3);
        Plug(4);
        Screens s;
        Run(s, kHour);
        Present(3, false);
        Present(4, false);
        Plug(5);
        tree.push_back({ FailedOn(3), root, 3, true, 43, 2000 });
        Run(s, kHour);
        Check(resets.empty(), "a screen in a third place: which one moved isn't known, so nothing is done");
        Present(4, true);
        Run(s, kHour);
        Check(resets.empty(), "both on USB again: a pair in their new places");
        Get(LcdOn(5)).present = false;
        Run(s, 5 * kMinute);
        Check(!resets.empty() && ResetsOf(HubOn(5), 1) == int(resets.size()), "and looked after there");
    }
    // Something in the registry that isn't two screens' hubs
    {
        Clear();
        Plug(3);
        Plug(4);
        auto store = [](std::wstring text) {
            text += L'\0';
            const BYTE* b = reinterpret_cast<const BYTE*>(text.c_str());
            registry[L"Screens"] = { REG_MULTI_SZ, { b, b + (text.size() + 1) * sizeof(wchar_t) } };
            return screenport::ReadPair().empty();
        };
        Check(store(HubOn(3)) && store(HubOn(3) + L'\0' + HubOn(3)) && store(root + L'\0' + HubOn(3)) && store(L"") && store(std::wstring(390, L'x'))
                  && !store(HubOn(3) + L'\0' + HubOn(4)),
              "only two hubs of a screen's kind are a pair");
    }
    return failed;
}
