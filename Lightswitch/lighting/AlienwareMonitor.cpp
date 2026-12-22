// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Alienware monitor lighting.
 *
 * The AW3423DWF login (key table and key derivation, GenerateKey) and the 193-byte packet
 * layout are adapted from OpenRGB's AlienwareAW3423DWFController by Ferréol DUBOIS COLI
 * (Fefe_du_973); the AW3225QF 65-byte packets follow OpenRGB's AlienwareMonitorController
 * by Adam Honse. OpenRGB, https://gitlab.com/CalcProgrammer1/OpenRGB, GPL-2.0-or-later,
 * used here under GPL-3.0-or-later.
 *
 * The AW2725QF speaks a variant of the AW3423DWF's protocol (two set-up reports, its own login
 * opcode and LED masks). Its login key is not part of this program: it is read at run time
 * from the user's Alienware Command Center installation or a copy the user provides
 * (AlienwareKey.hpp). Without one the monitor is listed and never opened.
 */

#include "AlienwareMonitor.hpp"
#include "AlienwareKey.hpp"

#include "WinSdk.h"
#include "Environment.hpp"
#include "IdlePace.hpp"
#include "Log.hpp"
#include "NvidiaDdc.hpp"

#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <mutex>
#include <thread>

namespace alienware {

static constexpr uint16_t vendor_id = 0x187C;
static constexpr uint16_t pid_aw3225qf = 0x1013;  // 65-byte "hub controller" protocol
static constexpr uint16_t pid_aw3423dwf = 0x100E; // 193-byte protocol with a login (OpenRGB's detector)
static constexpr uint16_t pid_aw2725qf = 0x1015;  // 193-byte protocol, AWCC's variant; needs the key file
/* The key table the AW3423DWF's login response is derived from, from OpenRGB's
 * AlienwareAW3423DWFController (see the file header). */
static constexpr unsigned char odm_key_aw3423dwf[] = { 0xf5, 0x3f, 0xc1, 0x39, 0x44, 0x3a, 0x31, 0x79, 0x0d, 0xb1, 0x82, 0x76 };
/* Sending the lighting command over the video cable (DDC/CI through the NVIDIA driver) when USB
 * refuses it: off; the monitors tried ignore it there, while it costs an I2C transaction per LED */
static constexpr bool ddc_fallback = false;

/// Only monitors whose protocol is known get anything written to them: Alienware laptops,
/// desktops and AlienFX peripherals use vendor pages and 65-byte reports too
static bool KnownMonitor(uint16_t pid, USHORT report_len, bool have_aw2725qf_key)
{
    return (pid == pid_aw3225qf && report_len == 65) || (pid == pid_aw3423dwf && report_len == 193)
        || (pid == pid_aw2725qf && report_len == 193 && have_aw2725qf_key);
}

namespace {
struct Device
{
    MonitorInfo info;
    HANDLE handle = INVALID_HANDLE_VALUE;
    USHORT report_len = 65;
    /* Two protocols: 65-byte reports (AW3225QF, Microchip "hub controller" interface) and
     * 193-byte reports to a Realtek RTS5409S bridge with a login handshake (AW3423DWF) */
    bool login_protocol = false;
    /* The AW2725QF variant of the Realtek protocol, as Alienware Command Center speaks it: two
     * set-up reports first (the second undone with 40 06 00 when the device is let go),
     * challenge 40 E1 01 01, login opcode E1 03 with its own key, byte 10 of the command
     * envelope zero, and other LED masks */
    bool realtek_v2 = false;
    bool release_wanted = false; // switched off: undo the set-up on the worker thread
    std::array<unsigned char, LedCount> led_ids { 0x01, 0x02, 0x08 }; // Logo, Number, PowerButton
    unsigned char all_leds = 0x0B;
    int refusals = 0; // reports the USB bridge stalled (rate-limits the log)
    int failed_flushes = 0; // in a row: after a few the device is looked for afresh
    bool colour_refused_logged = false;
    bool login_logged = false;
    USHORT feature_len = 0;
    USHORT input_len = 0;
    UCHAR report_id = 0; // first byte of every report
    bool initialized = false;
    /* When the USB side refuses every write (a bridge that stalls on everything: error 31), the same
     * lighting command is sent as a DDC/CI message over the video cable through the NVIDIA
     * driver instead - it's what the USB bridge forwards to the monitor's scaler anyway */
    bool via_ddc = false;
    bool ddc_tried = false;
    nvddc::Display ddc;
    int ddc_failures = 0;
    int ddc_logged = 0; // first few DDC/CI exchanges are logged byte by byte
    std::chrono::steady_clock::time_point retry_after {};
    std::array<uint32_t, LedCount> wanted {};
    std::array<int64_t, LedCount> sent { -1, -1, -1 };
    bool has_wanted = false;
};
} // namespace

struct Monitors::Impl
{
    mutable std::mutex mutex;
    std::condition_variable cond;
    std::map<std::string, Device> devices; // guarded by mutex (handles used by the worker only)
    bool quit = false;
    bool rescan = true;
    bool dirty = false;
    std::set<std::string> logged; // HID paths already logged (worker thread)
    /* Per HID path: how often the monitor left USB in this run, and whether it is away now. It
     * outlives the device's entry, so a monitor that keeps going and coming back is logged the
     * first three times, then every hundredth (worker thread) */
    struct Presence
    {
        int departures = 0;
        bool away = false;
    };
    std::map<std::string, Presence> presence;
    // The AW2725QF's key, read at run time (never logged); worker thread
    std::vector<unsigned char> aw2725qf_key;
    std::wstring aw2725qf_key_problem;
    std::chrono::steady_clock::time_point next_key_lookup {};
    std::thread thread;

    Impl() : thread([this] { Run(); }) { }

    ~Impl()
    {
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        cond.notify_all();
        thread.join();
        for (auto& [id, d] : devices) {
            Release(d);
            if (d.handle != INVALID_HANDLE_VALUE)
                CloseHandle(d.handle);
        }
        if (!aw2725qf_key.empty())
            SecureZeroMemory(aw2725qf_key.data(), aw2725qf_key.size());
    }

    /// Let go of a device the way Alienware Command Center does: the AW2725QF's bridge set-up
    /// (40 06 01) is undone with 40 06 00. The others need nothing.
    void Release(Device& d)
    {
        if (d.realtek_v2 && d.initialized && d.handle != INVALID_HANDLE_VALUE) {
            unsigned char fin[192] = { 0x40, 0x06, 0x00 };
            SendControl(d, "release 40 06", fin, sizeof(fin));
        }
        d.initialized = false;
    }

    bool Write(Device& d, const unsigned char* data, size_t len, const char* what = "report")
    {
        std::vector<unsigned char> buf(std::max<size_t>(d.report_len, len), 0);
        memcpy(buf.data(), data, len);
        if (d.login_protocol) {
            /* The Realtek USB bridge has no interrupt OUT endpoint: every report is a SET_REPORT
             * control transfer, and the bridge answers a report it doesn't accept with a STALL
             * (error 31). Which step stalls is what matters, so it's named in the log. */
            BOOL ok = HidD_SetOutputReport(d.handle, buf.data(), d.report_len);
            DWORD err = ok ? 0 : GetLastError();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (!ok) {
                if (d.refusals < 3 || d.refusals % 100 == 0)
                    hdrlog::Write("Alienware: %ls %s refused by the USB bridge (error %lu%s)", d.info.name.c_str(), what, err,
                                  err == ERROR_GEN_FAILURE ? ", STALL" : "");
                d.refusals++;
            }
            return ok;
        }
        bool ok = WriteRaw(d, buf);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return ok;
    }

    BOOL WriteRaw(Device& d, std::vector<unsigned char>& buf)
    {
        OVERLAPPED ov = {};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD written = 0;
        BOOL ok = WriteFile(d.handle, buf.data(), d.report_len, &written, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ov.hEvent, 1000) == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(d.handle, &ov, &written, FALSE);
            } else {
                // The cancel completes later: wait for it, or the driver writes to `ov` after this returns
                CancelIo(d.handle);
                GetOverlappedResult(d.handle, &ov, &written, TRUE);
                ok = FALSE;
                SetLastError(ERROR_TIMEOUT);
            }
        }
        DWORD err = ok ? 0 : GetLastError();
        CloseHandle(ov.hEvent);
        if (!ok && !d.login_protocol) {
            // (rate-limited as Write does: a retry is four writes, each of which can fail)
            if (d.refusals < 3 || d.refusals % 100 == 0)
                hdrlog::Write("Alienware: write to %ls failed (error %lu)", d.info.name.c_str(), err);
            d.refusals++;
        }
        SetLastError(err);
        return ok;
    }

    bool Write(Device& d, const unsigned char* data65) { return Write(d, data65, 65); }

    // ---- 193-byte protocol (from OpenRGB's AW3423DWF driver)

    bool SendControl(Device& d, const char* what, const unsigned char* data, size_t len)
    {
        unsigned char buf[256] = {};
        buf[0] = d.report_id;
        memcpy(buf + 1, data, std::min<size_t>(len, sizeof(buf) - 1));
        return Write(d, buf, d.report_len, what);
    }

    std::vector<unsigned char> GetReportResponse(Device& d)
    {
        std::vector<unsigned char> buf(std::max<USHORT>(d.input_len, 18), 0);
        buf[0] = d.report_id;
        if (!HidD_GetInputReport(d.handle, buf.data(), static_cast<ULONG>(buf.size()))) {
            // Some firmware answers on the interrupt pipe instead
            OVERLAPPED ov = {};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            DWORD read = 0;
            BOOL ok = ReadFile(d.handle, buf.data(), static_cast<DWORD>(buf.size()), &read, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(ov.hEvent, 500) == WAIT_OBJECT_0) {
                    ok = GetOverlappedResult(d.handle, &ov, &read, FALSE);
                } else {
                    // Wait for the cancel to land: the driver would write into `ov` and `buf` later
                    CancelIo(d.handle);
                    GetOverlappedResult(d.handle, &ov, &read, TRUE);
                    ok = FALSE;
                }
            }
            CloseHandle(ov.hEvent);
            if (!ok || read < 18)
                return {};
        }
        return std::vector<unsigned char>(buf.begin() + 1, buf.begin() + 18);
    }

    static std::vector<unsigned char> GenerateKey(const std::vector<unsigned char>& response, const unsigned char* oem_key,
                                                  size_t oem_len)
    {
        std::vector<unsigned char> syn_key(8, 0);
        size_t sk_idx = 0, ok_idx = 0;
        while (ok_idx < oem_len && sk_idx < 8) {
            unsigned char sub_len = (oem_key[ok_idx] & 1) + ((oem_key[ok_idx] & 0x10) >> 4);
            for (unsigned i = 0; i < sub_len && sk_idx < 8 && ok_idx + 1 < oem_len; i++) {
                syn_key[sk_idx] = oem_key[ok_idx + 1] ^ oem_key[ok_idx];
                ok_idx++;
                sk_idx++;
            }
            ok_idx++;
        }
        if (response.size() < 17)
            return syn_key;
        uint16_t v15 = static_cast<uint16_t>(response[15]) | (static_cast<uint16_t>(response[0]) << 8);
        int bits = 0;
        for (uint16_t v = v15; v; v >>= 1)
            bits += v & 1;
        std::vector<unsigned char> out;
        if (bits % 2) {
            out.assign(response.begin(), response.begin() + 8);
            unsigned char idx = response[14] & 0x07;
            if (idx + 8 < response.size())
                out[idx] ^= response[idx + 8];
        } else {
            out.assign(response.begin() + 8, response.begin() + 16);
            unsigned char idx = response[6] & 0x07;
            out[idx] ^= response[idx];
        }
        for (size_t i = 0; i < 8; i++)
            syn_key[i] ^= out[i];
        return syn_key;
    }

    /// Handshake with the bridge; afterwards color commands are accepted until the device is
    /// reopened (or the bridge forgets - then a command stalls and we log in again)
    bool Login(Device& d)
    {
        if (d.realtek_v2) {
            if (aw2725qf_key.size() != aw2725qf_key_length)
                return false;
            // What AWCC sends before the handshake (bridge/I2C set-up; the second is undone in Release)
            unsigned char init1[192] = { 0x40, 0x02, 0x01, 0x00, 0xDA, 0x0B };
            unsigned char init2[192] = { 0x40, 0x06, 0x01 };
            if (!SendControl(d, "init 40 02", init1, sizeof(init1)) || !SendControl(d, "init 40 06", init2, sizeof(init2)))
                return false;
        }
        unsigned char challenge[192] = { 0x40, 0xE1, 0x01, static_cast<unsigned char>(d.realtek_v2 ? 0x01 : 0x00) };
        if (!SendControl(d, "login challenge", challenge, sizeof(challenge)))
            return false;
        auto response = GetReportResponse(d);
        if (response.empty()) {
            if (d.refusals++ < 3)
                hdrlog::Write("Alienware: %ls login: no challenge token (error %lu)", d.info.name.c_str(), GetLastError());
            return false;
        }
        auto key = d.realtek_v2 ? GenerateKey(response, aw2725qf_key.data(), aw2725qf_key.size())
                                : GenerateKey(response, odm_key_aw3423dwf, std::size(odm_key_aw3423dwf));
        unsigned char login[192] = { 0x40, 0xE1, static_cast<unsigned char>(d.realtek_v2 ? 0x03 : 0x02) };
        memcpy(login + 64, key.data(), key.size());
        bool ok = SendControl(d, "login", login, sizeof(login));
        SecureZeroMemory(login, sizeof(login));
        if (ok && !d.login_logged) {
            d.login_logged = true;
            hdrlog::Write("Alienware: %ls logged in to the USB bridge (%s protocol)", d.info.name.c_str(),
                          d.realtek_v2 ? "AW2725QF" : "AW3423DWF");
        }
        return ok;
    }

    bool SendColorLogin(Device& d, unsigned char led, uint32_t rgb)
    {
        // 40 C6 envelope around the DDC/CI message the bridge forwards to the scaler:
        // 6E 51 87 D0 04 mask R G B brightness checksum
        unsigned char p[192] = {};
        p[0] = 0x40, p[1] = 0xC6, p[6] = 0x0A, p[8] = 0x6E, p[10] = d.realtek_v2 ? 0x00 : 0x82;
        p[64] = 0x51, p[65] = 0x87, p[66] = 0xD0, p[67] = 0x04;
        p[68] = led;
        p[69] = uint8_t(rgb >> 16), p[70] = uint8_t(rgb >> 8), p[71] = uint8_t(rgb);
        p[72] = 0x64;
        unsigned char chk = 0x6E;
        for (int i = 64; i <= 72; i++)
            chk ^= p[i];
        p[73] = chk;
        bool ok = SendControl(d, "color command", p, sizeof(p));
        if (!ok && !d.colour_refused_logged) {
            d.colour_refused_logged = true;
            hdrlog::Write("Alienware: %ls takes the login but refuses the color command; logging in again in 5 s",
                          d.info.name.c_str());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(d.realtek_v2 ? 60 : 150));
        return ok;
    }

    void Initialize(Device& d)
    {
        if (d.login_protocol) {
            d.initialized = Login(d);
            return;
        }
        unsigned char p[65];
        memset(p, 0xFF, sizeof(p));
        p[0] = 0x00, p[1] = 0x95, p[2] = 0x00, p[3] = 0x00, p[4] = 0x00;
        Write(d, p);
        memset(p, 0xFF, sizeof(p));
        const unsigned char init2[] = { 0x00, 0x92, 0x37, 0x08, 0x00, 0x51, 0x85, 0x01, 0xFE, 0x03, 0x00, 0x06, 0x40 };
        memcpy(p, init2, sizeof(init2));
        Write(d, p);
        memset(p, 0x00, sizeof(p));
        p[1] = 0x93, p[2] = 0x37, p[3] = 0x12;
        Write(d, p);
        d.initialized = true;
    }

    // ---- DDC/CI over the video cable (NVIDIA only)

    static bool SameName(const std::wstring& a, const std::wstring& b)
    {
        return !a.empty() && !b.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
    }

    /// Find the monitor on the GPU side; true when colors can go over DDC/CI from now on
    bool SwitchToDdc(Device& d)
    {
        if (d.ddc_tried)
            return d.via_ddc;
        d.ddc_tried = true;
        if (!nvddc::Available()) {
            hdrlog::Write("Alienware: %ls: USB writes refused and no NVIDIA driver for the DDC/CI route", d.info.name.c_str());
            return false;
        }
        auto displays = nvddc::List();
        for (const auto& disp : displays)
            hdrlog::Write("NVIDIA DDC: display '%ls' (%s) output 0x%x%s", disp.name.c_str(), disp.edid_id.c_str(), disp.output,
                          disp.active ? "" : " (not on the desktop)");
        for (const auto& disp : displays) {
            if (SameName(disp.name, d.info.name)) {
                d.ddc = disp;
                d.via_ddc = true;
                hdrlog::Write("Alienware: %ls: USB writes refused; sending the lighting command over the video cable (DDC/CI) instead",
                              d.info.name.c_str());
                // What AWCC's USB path sends first ("direct mode" on the Microchip models, a
                // status read on the Realtek ones); harmless if this monitor ignores them
                DdcExchange(d, { 0x82, 0xD0, 0xF4 }, "direct mode");
                DdcExchange(d, { 0x82, 0x01, 0xC8 }, "status");
                return true;
            }
        }
        hdrlog::Write("Alienware: %ls: no NVIDIA display with that name (is it on a different GPU?)", d.info.name.c_str());
        return false;
    }

    static std::string Hex(const unsigned char* p, size_t n)
    {
        std::string out;
        for (size_t i = 0; i < n; i++) {
            char tmp[4];
            snprintf(tmp, sizeof(tmp), "%02x ", p[i]);
            out += tmp;
        }
        return out;
    }

    /// One DDC/CI message (bytes after the 0x51 source address, without checksum) and the
    /// monitor's reply, both logged - for finding out what this monitor understands
    void DdcExchange(Device& d, std::vector<unsigned char> msg, const char* what)
    {
        unsigned char chk = 0x6E ^ 0x51;
        for (unsigned char b : msg)
            chk ^= b;
        msg.push_back(chk);
        int st = nvddc::Write(d.ddc, msg.data(), msg.size());
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        unsigned char reply[16] = {};
        int rd = nvddc::Read(d.ddc, reply, sizeof(reply));
        hdrlog::Write("Alienware: %ls DDC/CI %s: sent 6e 51 %s(status %d) reply%s %s", d.info.name.c_str(), what,
                      Hex(msg.data(), msg.size()).c_str(), st, rd == 0 ? "" : " (read failed)", Hex(reply, sizeof(reply)).c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
    }

    bool SendColorDdc(Device& d, unsigned char led, uint32_t rgb)
    {
        // DDC/CI message, as the monitor's own USB bridge forwards it: 6E 51 87 D0 04 mask R G B brightness chk
        unsigned char msg[] = { 0x87, 0xD0, 0x04, led, uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), 0x64, 0 };
        unsigned char chk = 0x6E ^ 0x51;
        for (size_t i = 0; i + 1 < sizeof(msg); i++)
            chk ^= msg[i];
        msg[sizeof(msg) - 1] = chk;
        int st = nvddc::Write(d.ddc, msg, sizeof(msg));
        // DDC/CI wants a pause between messages
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        if (d.ddc_logged < 4) {
            d.ddc_logged++;
            unsigned char reply[16] = {};
            int rd = nvddc::Read(d.ddc, reply, sizeof(reply));
            hdrlog::Write("Alienware: %ls DDC/CI color: sent 6e 51 %s(status %d) reply%s %s", d.info.name.c_str(),
                          Hex(msg, sizeof(msg)).c_str(), st, rd == 0 ? "" : " (read failed)", Hex(reply, sizeof(reply)).c_str());
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        if (st != 0) {
            if (++d.ddc_failures <= 3 || d.ddc_failures % 50 == 0)
                hdrlog::Write("Alienware: %ls DDC/CI write failed (NvAPI status %d)", d.info.name.c_str(), st);
            if (d.ddc_failures == 3) {
                // Handles go stale when cables or power states change: look the display up again
                d.ddc_tried = false;
                d.via_ddc = false;
            }
            return false;
        }
        if (d.ddc_failures) {
            hdrlog::Write("Alienware: %ls DDC/CI writes working again", d.info.name.c_str());
            d.ddc_failures = 0;
        }
        return true;
    }

    bool SendColor(Device& d, unsigned char led, uint32_t rgb)
    {
        if (d.via_ddc)
            return SendColorDdc(d, led, rgb);
        if (d.login_protocol) {
            if (SendColorLogin(d, led, rgb))
                return true;
            // USB refused: the video cable route, if it's enabled
            return ddc_fallback && SwitchToDdc(d) && SendColorDdc(d, led, rgb);
        }
        unsigned char p[65];
        memset(p, 0xFF, sizeof(p));
        const unsigned char head[] = { 0x00, 0x92, 0x37, 0x0a, 0x00, 0x51, 0x87, 0xd0, 0x04 };
        memcpy(p, head, sizeof(head));
        p[9] = led;
        p[10] = uint8_t(rgb >> 16);
        p[11] = uint8_t(rgb >> 8);
        p[12] = uint8_t(rgb);
        p[13] = 0x64;
        unsigned char checksum = 110;
        for (int i = 5; i <= 13; i++)
            checksum ^= p[i];
        p[14] = checksum;
        return Write(d, p);
    }

    void Scan()
    {
        // The AW2725QF's key: looked for when one is plugged in, again at most every 5 minutes
        // (the user's own copy at every scan)
        bool have_key = aw2725qf_key.size() == aw2725qf_key_length;
        GUID hid_guid;
        HidD_GetHidGuid(&hid_guid);
        HDEVINFO set = SetupDiGetClassDevsW(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE)
            return;
        std::map<std::string, Device> found;
        /* The monitors open now stay as they are: opened again, each would be let go and logged
         * in afresh, and a scan comes with every USB change anywhere on the PC (one link that
         * drops every few seconds made that a login every 3 s). One that failed three times
         * in a row (a stale handle) is opened again, and so is one whose handle no longer
         * answers: it went off USB and came back under the same path between two scans, and
         * a handle of the device that left reaches nothing (only this thread closes them). */
        std::map<std::string, HANDLE> open_now;
        std::set<std::string> kept;
        std::set<std::string> listed; // every monitor Windows lists now, opened or not
        std::set<std::string> left;   // listed, but its kept handle no longer answers
        {
            std::lock_guard lock(mutex);
            for (const auto& [id, d] : devices)
                if (d.handle != INVALID_HANDLE_VALUE && d.failed_flushes < 3)
                    open_now.emplace(id, d.handle);
        }
        SP_DEVICE_INTERFACE_DATA iface = { sizeof(iface) };
        for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid_guid, i, &iface); i++) {
            DWORD size = 0;
            SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &size, nullptr);
            if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
                continue;
            std::vector<BYTE> buf(size);
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, size, nullptr, nullptr))
                continue;
            std::wstring path = detail->DevicePath;
            std::wstring lower = path;
            for (auto& c : lower)
                c = towlower(c);
            if (lower.find(L"vid_187c") == std::wstring::npos)
                continue;
            // The AW2725QF's login needs Alienware Command Center's key file: without it the
            // monitor is listed (so the user sees why it isn't lit), never opened
            if (lower.find(L"pid_1015") != std::wstring::npos) {
                if (!have_key && std::chrono::steady_clock::now() >= next_key_lookup) {
                    next_key_lookup = std::chrono::steady_clock::now() + std::chrono::minutes(5);
                    auto lookup = FindAw2725qfKey();
                    aw2725qf_key = std::move(lookup.key);
                    aw2725qf_key_problem = lookup.problem;
                    have_key = aw2725qf_key.size() == aw2725qf_key_length;
                } else if (!have_key) {
                    // The user's own copy at every scan: one put there just now is used at the Rescan
                    KeyLookup lookup;
                    ReadUserKey(lookup, false);
                    aw2725qf_key = std::move(lookup.key);
                    if (!lookup.problem.empty())
                        aw2725qf_key_problem = lookup.problem;
                    have_key = aw2725qf_key.size() == aw2725qf_key_length;
                }
                if (!have_key) {
                    std::string key = "aw2725qf"; // one line however many interfaces it has
                    if (logged.insert(key).second)
                        hdrlog::Write("Alienware: AW2725QF found; no key file (Alienware Command Center isn't installed and the settings folder has none), so its lighting is left alone");
                    if (!found.count(key)) {
                        Device d;
                        d.info.id = key;
                        d.info.name = L"AW2725QF";
                        d.info.pid = pid_aw2725qf;
                        d.info.supported = false;
                        d.info.needs_key = true;
                        d.info.key_problem = aw2725qf_key_problem;
                        found.emplace(key, std::move(d));
                    }
                    continue;
                }
            }
            listed.insert(std::string(path.begin(), path.end()));
            if (auto open = open_now.find(std::string(path.begin(), path.end())); open != open_now.end()) {
                HIDD_ATTRIBUTES attr = { sizeof(attr) };
                if (HidD_GetAttributes(open->second, &attr)) {
                    kept.insert(open->first);
                    continue;
                }
                left.insert(open->first);
            }
            HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                // (Not the device path: it carries the monitor's USB instance)
                hdrlog::Write("Alienware: can't open a monitor's HID interface (error %lu)", GetLastError());
                continue;
            }
            HIDD_ATTRIBUTES attr = { sizeof(attr) };
            HidD_GetAttributes(h, &attr);
            wchar_t product[128] = {};
            HidD_GetProductString(h, product, sizeof(product) - sizeof(wchar_t));
            std::wstring product_name = environment::CleanName(product);
            PHIDP_PREPARSED_DATA pp = nullptr;
            HIDP_CAPS caps = {};
            UCHAR out_report_id = 0;
            std::string report_info;
            if (HidD_GetPreparsedData(h, &pp)) {
                HidP_GetCaps(pp, &caps);
                // Report IDs and layout of the output/input reports, for diagnostics
                for (HIDP_REPORT_TYPE type : { HidP_Output, HidP_Input, HidP_Feature }) {
                    USHORT n = type == HidP_Output ? caps.NumberOutputValueCaps
                        : type == HidP_Input       ? caps.NumberInputValueCaps
                                                   : caps.NumberFeatureValueCaps;
                    if (!n)
                        continue;
                    std::vector<HIDP_VALUE_CAPS> vc(n);
                    if (HidP_GetValueCaps(type, vc.data(), &n, pp) == HIDP_STATUS_SUCCESS) {
                        for (USHORT i = 0; i < n; i++) {
                            char tmp[96];
                            snprintf(tmp, sizeof(tmp), " %c[id %u page %04x usage %04x count %u bits %u]",
                                     type == HidP_Output ? 'O' : type == HidP_Input ? 'I' : 'F', vc[i].ReportID,
                                     vc[i].UsagePage, vc[i].IsRange ? vc[i].Range.UsageMin : vc[i].NotRange.Usage,
                                     vc[i].ReportCount, vc[i].BitSize);
                            report_info += tmp;
                            if (type == HidP_Output && i == 0)
                                out_report_id = vc[i].ReportID;
                        }
                    }
                }
                HidD_FreePreparsedData(pp);
            }
            bool usable = attr.VendorID == vendor_id && caps.UsagePage >= 0xFF00
                && KnownMonitor(attr.ProductID, caps.OutputReportByteLength, have_key);
            {
                std::string key(path.begin(), path.end());
                if (logged.insert(key).second)
                    hdrlog::Write("Alienware: HID %04x:%04x '%ls' usage %04x:%04x out %u in %u feature %u%s%s", attr.VendorID,
                                  attr.ProductID, product_name.c_str(), caps.UsagePage, caps.Usage, caps.OutputReportByteLength,
                                  caps.InputReportByteLength, caps.FeatureReportByteLength, report_info.c_str(),
                                  usable ? "" : " (not used)");
            }
            if (!usable) {
                CloseHandle(h);
                continue;
            }
            std::string id(path.begin(), path.end());
            Device d;
            d.info.id = id;
            d.info.name = !product_name.empty() ? product_name : L"Alienware monitor";
            d.info.pid = attr.ProductID;
            d.handle = h;
            d.report_len = caps.OutputReportByteLength;
            d.login_protocol = caps.OutputReportByteLength == 193;
            d.feature_len = caps.FeatureReportByteLength;
            d.report_id = out_report_id;
            d.input_len = caps.InputReportByteLength;
            if (attr.ProductID == pid_aw2725qf) {
                d.realtek_v2 = true;
                d.led_ids = { 0x02, 0x01, 0x04 }; // Logo, Number, PowerButton (as AWCC maps them)
                d.all_leds = 0x07;
            }
            // Name by model where Windows only says "HID Device"
            if (d.info.name == L"HID Device" || d.info.name == L"Hub Controller" || product_name.empty())
                d.info.name = attr.ProductID == pid_aw3225qf ? L"AW3225QF"
                    : attr.ProductID == pid_aw3423dwf        ? L"AW3423DWF"
                    : attr.ProductID == pid_aw2725qf         ? L"AW2725QF"
                                                             : L"Alienware monitor";
            found.emplace(id, std::move(d));
        }
        SetupDiDestroyDeviceInfoList(set);

        std::lock_guard lock(mutex);
        for (const auto& id : kept)
            if (auto it = devices.find(id); it != devices.end()) {
                found.emplace(id, std::move(it->second));
                devices.erase(it);
            }
        // Keep what's wanted for devices that are still there
        for (auto& [id, d] : found) {
            auto old = devices.find(id);
            if (old != devices.end()) {
                d.wanted = old->second.wanted;
                d.has_wanted = old->second.has_wanted;
                // A reopened handle doesn't start the count over; a monitor that left USB and is
                // back does, or its lights would stay as they are for the rest of the pause
                if (!left.count(id)) {
                    d.failed_flushes = old->second.failed_flushes;
                    d.retry_after = old->second.retry_after;
                } else {
                    // (a moment for a link that drops every few seconds, not the whole minute)
                    d.retry_after = std::min(old->second.retry_after, std::chrono::steady_clock::now() + std::chrono::seconds(5));
                }
            } else if (d.handle != INVALID_HANDLE_VALUE) {
                // Opened again after it left USB in this run (not a stale handle reopened)
                if (auto p = presence.find(id); p != presence.end() && p->second.away) {
                    p->second.away = false;
                    int n = p->second.departures - 1;
                    if (n < 3 || n % 100 == 0)
                        hdrlog::Write("Alienware: %ls is back on USB", d.info.name.c_str());
                }
            }
        }
        for (auto& [id, d] : devices) {
            if (d.handle == INVALID_HANDLE_VALUE)
                continue;
            if (left.count(id)) {
                /* It left USB and came back under the same path between two scans: the old handle
                 * reaches nothing, so no release report, and the monitor sets up afresh. One that
                 * could not be opened again counts as away, so its return is logged */
                auto& p = presence[id];
                int n = p.departures++;
                bool back = found.count(id) != 0;
                if (!back)
                    p.away = true;
                if (n < 3 || n % 100 == 0) {
                    char times[80] = "";
                    if (n >= 3)
                        snprintf(times, sizeof(times), " (left USB %d times in this run; logged every hundredth)", n + 1);
                    hdrlog::Write(back ? "Alienware: %ls left USB and is back%s"
                                       : "Alienware: %ls left USB and could not be opened again%s",
                                  d.info.name.c_str(), times);
                }
                d.initialized = false;
            } else if (listed.count(id)) {
                // Still listed (a stale handle opened again, or one that could not be): let go properly
                Release(d);
            } else {
                /* No longer listed: switched off at its own button or unplugged. A monitor switched
                 * off at its button leaves USB usually within seconds, sometimes minutes later (seen
                 * on an AW3225QF); once it has, nothing (not even the release report) can reach it,
                 * and what its lights show meanwhile is the monitor's own doing */
                auto& p = presence[id];
                int n = p.departures++;
                p.away = true;
                if (n < 3 || n % 100 == 0) {
                    char times[80] = "";
                    if (n >= 3)
                        snprintf(times, sizeof(times), " (left USB %d times in this run; logged every hundredth)", n + 1);
                    hdrlog::Write("Alienware: %ls is no longer on USB (switched off or unplugged): nothing can be sent to it "
                                  "until it is back, and its lights are the monitor's own meanwhile%s",
                                  d.info.name.c_str(), times);
                }
                d.initialized = false;
            }
            CloseHandle(d.handle);
        }
        devices = std::move(found);
        dirty = true;
    }

    static bool NeedsSend(const Device& d)
    {
        if (!d.has_wanted || d.handle == INVALID_HANDLE_VALUE)
            return false;
        for (int l = 0; l < LedCount; l++)
            if (d.sent[l] != int64_t(d.wanted[l]))
                return true;
        return false;
    }

    /// Send pending colors to one device (called without the lock held)
    bool Flush(Device& d, std::array<uint32_t, LedCount> wanted, std::array<int64_t, LedCount>& sent)
    {
        if (!d.initialized)
            Initialize(d);
        // A failed login: the bridge refuses color reports until one succeeds, so none is sent
        // (the video cable route, when it is enabled, needs no login and is still tried)
        if (d.login_protocol && !d.via_ddc && !d.initialized && !ddc_fallback)
            return false;
        bool same = wanted[0] == wanted[1] && wanted[1] == wanted[2];
        if (same)
            return SendColor(d, d.all_leds, wanted[0]) && (sent.fill(wanted[0]), true);
        for (int l = 0; l < LedCount; l++) {
            if (sent[l] == int64_t(wanted[l]))
                continue;
            if (!SendColor(d, d.led_ids[l], wanted[l]))
                return false;
            sent[l] = wanted[l];
        }
        return true;
    }

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch Alienware monitors");
        auto last_scan = std::chrono::steady_clock::time_point();
        std::unique_lock lock(mutex);
        while (!quit) {
            auto now = std::chrono::steady_clock::now();
            // Rescan on request (Windows tells of new devices), and now and then while nothing was found
            constexpr auto scan_every = std::chrono::milliseconds(idle_pace::kUsbListMs);
            if (rescan || (devices.empty() && now - last_scan >= scan_every)) {
                rescan = false;
                last_scan = now;
                lock.unlock();
                Scan();
                lock.lock();
            }
            dirty = false;
            // Switched off: let go of the bridge as Alienware Command Center does
            for (auto& [id, d] : devices) {
                if (!d.release_wanted)
                    continue;
                d.release_wanted = false;
                if (d.has_wanted || !d.initialized)
                    continue;
                lock.unlock();
                Release(d);
                lock.lock();
            }
            // (a color, a switch or a device that comes wakes the thread)
            auto next_retry = devices.empty() ? last_scan + scan_every : now + std::chrono::milliseconds(idle_pace::kDriverIdleMs);
            for (auto& [id, d] : devices) {
                if (!NeedsSend(d))
                    continue;
                if (now < d.retry_after) {
                    next_retry = std::min(next_retry, d.retry_after);
                    continue;
                }
                auto wanted = d.wanted;
                auto sent = d.sent;
                lock.unlock();
                bool ok = Flush(d, wanted, sent);
                lock.lock();
                d.sent = sent;
                if (!ok) {
                    // Try again in a while (don't hammer a monitor that refuses); after three
                    // failures in a row the handle is likely stale: look for the monitor afresh,
                    // and from then on once a minute
                    bool stale = ++d.failed_flushes >= 3;
                    if (d.failed_flushes == 3) {
                        hdrlog::Write("Alienware: %ls failed three times in a row; looking for it again", d.info.name.c_str());
                        rescan = true;
                    }
                    d.retry_after = std::chrono::steady_clock::now()
                        + std::chrono::seconds(stale ? 60 : d.via_ddc || d.login_protocol ? 5 : 60);
                    d.initialized = false;
                    next_retry = std::min(next_retry, d.retry_after);
                } else {
                    d.failed_flushes = 0;
                }
                if (ok && d.via_ddc) {
                    // The video cable route costs an NvAPI I2C call per LED plus waits: at most
                    // two frames a second (three LEDs don't show an animation anyway)
                    d.retry_after = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                    next_retry = std::min(next_retry, d.retry_after);
                }
                if (quit)
                    break;
            }
            if (quit)
                break;
            // Colors may have changed while sending
            bool more = false;
            for (auto& [id, d] : devices)
                if (NeedsSend(d) && std::chrono::steady_clock::now() >= d.retry_after)
                    more = true;
            if (more)
                continue;
            cond.wait_until(lock, next_retry, [this] { return quit || dirty || rescan; });
        }
    }
};

Monitors::Monitors() : impl(std::make_unique<Impl>()) { }

Monitors::~Monitors() = default;

std::vector<MonitorInfo> Monitors::Get() const
{
    std::lock_guard lock(impl->mutex);
    std::vector<MonitorInfo> result;
    for (const auto& [id, d] : impl->devices)
        result.push_back(d.info);
    return result;
}

void Monitors::SetColors(const std::string& id, const std::array<uint32_t, LedCount>& colors)
{
    {
        std::lock_guard lock(impl->mutex);
        auto it = impl->devices.find(id);
        if (it == impl->devices.end())
            return;
        if (it->second.has_wanted && it->second.wanted == colors)
            return;
        it->second.wanted = colors;
        it->second.has_wanted = true;
        impl->dirty = true;
    }
    impl->cond.notify_all();
}

void Monitors::Clear(const std::string& id)
{
    {
        std::lock_guard lock(impl->mutex);
        auto it = impl->devices.find(id);
        if (it == impl->devices.end() || !it->second.has_wanted)
            return;
        it->second.has_wanted = false;
        it->second.release_wanted = it->second.realtek_v2;
        impl->dirty = true;
    }
    impl->cond.notify_all();
}

void Monitors::Rescan()
{
    {
        std::lock_guard lock(impl->mutex);
        impl->rescan = true;
    }
    impl->cond.notify_all();
}

} // namespace alienware
