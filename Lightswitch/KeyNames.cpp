// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "KeyNames.hpp"

#include "Lang.hpp"

#include <algorithm>
#include <cwctype>

namespace key_names {

using lighting::keylayout::Cell;
using lighting::keylayout::Kind;

namespace {

/// The character printed on a key; empty for one that prints none
std::wstring Printed(unsigned scan, HKL keyboard)
{
    // (above 0x100 are the keys sent with a prefix, none of which prints anything but / and Enter)
    if (!scan || scan > 0xFF)
        return {};
    UINT vk = MapVirtualKeyExW(scan, MAPVK_VSC_TO_VK, keyboard);
    if (!vk)
        return {};
    // (the top bit marks a dead key, whose accent is still what is printed on it)
    wchar_t c = wchar_t(MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, keyboard) & 0xFFFF);
    if (c <= L' ' || c == 0x7F)
        return {};
    return std::wstring(1, c == L'ß' ? c : wchar_t(std::towupper(c)));
}

struct Name
{
    const wchar_t* cap;
    const wchar_t* full;
};

/// Keys that go by a name, not by a character
Name Named(unsigned scan)
{
    switch (scan) {
    case 0x01: return { T(L"Esc"), T(L"Escape") };
    case 0x137: return { T(L"PrtSc"), T(L"Print Screen") };
    case 0x46: return { T(L"ScrLk"), T(L"Scroll Lock") };
    case 0x45: return { T(L"Pause"), T(L"Pause") };
    case 0x0E: return { T(L"Back"), T(L"Backspace") };
    case 0x152: return { T(L"Ins"), T(L"Insert") };
    case 0x147: return { T(L"Home"), T(L"Home") };
    case 0x149: return { T(L"PgUp"), T(L"Page Up") };
    case 0x0F: return { T(L"Tab"), T(L"Tab") };
    case 0x153: return { T(L"Del"), T(L"Delete") };
    case 0x14F: return { T(L"End"), T(L"End") };
    case 0x151: return { T(L"PgDn"), T(L"Page Down") };
    case 0x3A: return { T(L"Caps"), T(L"Caps Lock") };
    case 0x1C: return { T(L"Enter"), T(L"Enter") };
    case 0x2A: return { T(L"Shift"), T(L"Left Shift") };
    case 0x36: return { T(L"Shift"), T(L"Right Shift") };
    case 0x1D: return { T(L"Ctrl"), T(L"Left Ctrl") };
    case 0x11D: return { T(L"Ctrl"), T(L"Right Ctrl") };
    case 0x15B: return { T(L"Win"), T(L"Left Windows") };
    case 0x15C: return { T(L"Win"), T(L"Right Windows") };
    case 0x38: return { T(L"Alt"), T(L"Left Alt") };
    case 0x138: return { T(L"Alt"), T(L"Right Alt") };
    case 0x15D: return { T(L"Menu"), T(L"Menu") };
    case 0x39: return { L"", T(L"Space") };
    case 0x148: return { L"↑", T(L"Up arrow") };
    case 0x150: return { L"↓", T(L"Down arrow") };
    case 0x14B: return { L"←", T(L"Left arrow") };
    case 0x14D: return { L"→", T(L"Right arrow") };
    case 0x145: return { T(L"Num"), T(L"Num Lock") };
    case 0x122: return { L"⏯", T(L"Play or pause") };
    case 0x110: return { L"⏮", T(L"Previous track") };
    case 0x119: return { L"⏭", T(L"Next track") };
    case 0x124: return { L"⏹", T(L"Stop") };
    case 0x120: return { T(L"Mute"), T(L"Mute") };
    case 0x12E: return { T(L"Vol−"), T(L"Volume down") };
    case 0x130: return { T(L"Vol+"), T(L"Volume up") };
    default: return { nullptr, nullptr };
    }
}

/// A key of the number pad: what is printed on it
std::wstring Pad(unsigned scan, HKL keyboard)
{
    switch (scan) {
    case 0x135: return L"/";
    case 0x37: return L"*";
    case 0x4A: return L"-";
    case 0x4E: return L"+";
    case 0x59: return L"=";
    case 0x11C: return T(L"Enter");
    case 0x47: return L"7";
    case 0x48: return L"8";
    case 0x49: return L"9";
    case 0x4B: return L"4";
    case 0x4C: return L"5";
    case 0x4D: return L"6";
    case 0x4F: return L"1";
    case 0x50: return L"2";
    case 0x51: return L"3";
    case 0x52: return L"0";
    case 0x53: {
        // The decimal point, a comma in many countries
        wchar_t c = wchar_t(MapVirtualKeyExW(VK_DECIMAL, MAPVK_VK_TO_CHAR, keyboard) & 0xFFFF);
        return std::wstring(1, c > L' ' ? c : L'.');
    }
    default: return {};
    }
}

/// The device's own name for an LED, without OpenRGB's mark for a key
std::wstring OwnName(const Cell& cell)
{
    static const std::wstring mark = L"Key: ";
    return cell.name.compare(0, mark.size(), mark) == 0 ? cell.name.substr(mark.size()) : cell.name;
}

} // namespace

std::wstring Cap(const Cell& cell, HKL keyboard)
{
    if (cell.kind == Kind::None)
        return {};
    if (cell.scan) {
        if (cell.kind == Kind::Numpad)
            if (auto s = Pad(cell.scan, keyboard); !s.empty())
                return s;
        if (Name n = Named(cell.scan); n.cap)
            return n.cap;
        if (cell.kind != Kind::Function)
            if (auto s = Printed(cell.scan, keyboard); !s.empty())
                return s;
        // (the function keys, and one this layout prints nothing on)
        if (const auto* k = lighting::keylayout::FindScan(cell.scan))
            return k->name;
    }
    std::wstring own = OwnName(cell);
    if (own == L"Right Fn" || own == L"Left Fn")
        return L"Fn";
    return own.size() <= 6 ? own : std::wstring();
}

std::wstring Full(const Cell& cell, int number, HKL keyboard)
{
    if (cell.scan) {
        if (cell.kind == Kind::Numpad)
            if (auto s = Pad(cell.scan, keyboard); !s.empty())
                return lang::Fill(T(L"Number pad %1"), { s });
        if (Name n = Named(cell.scan); n.full)
            return n.full;
        return Cap(cell, keyboard);
    }
    std::wstring own = OwnName(cell);
    if (own == L"Right Fn" || own == L"Left Fn")
        return L"Fn";
    return own.empty() ? lang::Fill(T(L"LED %1"), { std::to_wstring(number) }) : own;
}

std::wstring Wasd(HKL keyboard)
{
    std::wstring s;
    for (unsigned scan : { 0x11u, 0x1Eu, 0x1Fu, 0x20u })
        s += Printed(scan, keyboard);
    return s.size() == 4 ? s : L"WASD";
}

unsigned ScanOfMessage(WPARAM key, LPARAM info)
{
    switch (key) {
    // Four that Windows reports in more than one way
    case VK_PAUSE:
    case VK_CANCEL: return 0x45;
    case VK_NUMLOCK: return 0x145;
    case VK_SNAPSHOT: return 0x137;
    default: break;
    }
    unsigned scan = unsigned(info >> 16) & 0xFF;
    if (key == VK_SHIFT) // (the right one comes with the prefix bit from some keyboards)
        return scan;
    if (scan)
        return scan | (info & (1 << 24) ? 0x100u : 0u);
    // A key a program sent, without its place
    UINT full = MapVirtualKeyW(UINT(key), MAPVK_VK_TO_VSC_EX);
    return (full & 0xFF) ? (full & 0xFF) | (full >> 8 ? 0x100u : 0u) : 0u;
}

} // namespace key_names
