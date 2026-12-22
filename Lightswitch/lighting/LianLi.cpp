// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Lightswitch - Lian Li devices.
 *
 * The SL V3 wireless dongle code (device list, RF framing and pacing, RGB upload, clock sync)
 * is adapted from openrgb-wireless-strimer-plugin by dejaeghered,
 * https://github.com/dejaeghered/openrgb-wireless-strimer-plugin, GPL-2.0-or-later,
 * used here under GPL-3.0-or-later. That project credits sgtaziz/lian-li-linux,
 * SlackEight/lian-li-wireless and the SignalRGB HydroShift II plugin for the protocol.
 * Universal Screen LCD and ring protocol: lian-li-linux by sgtaziz,
 * https://github.com/sgtaziz/lian-li-linux, MIT. From the same project: a receiver's own address,
 * the wireless fans' types and LED counts (LianLiRadio.hpp), and that the Vision 9.2" LCD takes the
 * Universal Screen's commands.
 */

#include "LianLi.hpp"
#include "LianLiRadio.hpp"
#include "ScreenPicture.hpp"

#include "WinSdk.h"
#include "Environment.hpp"
#include "Log.hpp"
#include "Timing.hpp"
#include "ScreenPortMemory.h"

#include <bcrypt.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <winioctl.h>
#include <libusb.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <ctime>
#include <cwctype>
#include <functional>
#include <map>
#include <mutex>
#include <set>

extern "C" size_t tuz_compress_mem(const unsigned char* input, size_t input_len, unsigned char* output,
                                   size_t output_capacity, size_t dict_size);
extern "C" size_t tuz_max_compressed_size(size_t input_len);

namespace lianli {

static uint64_t NowMs()
{
    return GetTickCount64();
}

static void SleepMs(unsigned ms)
{
    timing::Pause(ms); // the radio's packet gaps are 1-2 ms: Sleep() would make each a whole timer tick
}

static std::string MacToString(const Mac& mac)
{
    char buf[18];
    snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return buf;
}

/// A device's MAC as the log shows it: a short code, as for serial numbers, because users
/// attach the log to public issues. Still tells two devices apart.
static std::string MacForLog(const Mac& mac)
{
    return "#" + environment::ShortHash(MacToString(mac)).substr(0, 6);
}

//---------------------------------------------------------------------------
// When a device isn't on the USB bus (libusb doesn't list it): is it unplugged, or does
// Windows see it in a failed state? Logged so the user knows whether to replug it.

static void LogWindowsUsbStatus(const wchar_t* hardware_id, const char* what)
{
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return;
    std::wstring want = hardware_id;
    for (auto& c : want)
        c = towupper(c);
    SP_DEVINFO_DATA info = { sizeof(info) };
    bool any = false;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); i++) {
        wchar_t id[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(set, &info, id, 512, nullptr))
            continue;
        std::wstring upper = id;
        for (auto& c : upper)
            c = towupper(c);
        if (upper.find(want) == std::wstring::npos)
            continue;
        any = true;
        ULONG status = 0, problem = 0;
        CONFIGRET cr = CM_Get_DevNode_Status(&status, &problem, info.DevInst, 0);
        if (cr == CR_NO_SUCH_DEVNODE || (cr == CR_SUCCESS && !(status & DN_DRIVER_LOADED) && !(status & DN_STARTED)
                                         && !(status & DN_HAS_PROBLEM)))
            hdrlog::Write("Lian Li: %s (%ls) is known to Windows but not connected right now", what, hardware_id);
        else if (cr == CR_SUCCESS && (status & DN_HAS_PROBLEM))
            hdrlog::Write("Lian Li: %s (%ls) is connected but Windows reports problem code %lu (status 0x%lx) - "
                          "unplug and replug its USB cable",
                          what, hardware_id, problem, status);
        else
            hdrlog::Write("Lian Li: %s (%ls): Windows status 0x%lx (cr %u) but libusb doesn't list it", what, hardware_id, status,
                          unsigned(cr));
    }
    if (!any)
        hdrlog::Write("Lian Li: %s (%ls) has never been seen on this PC's USB", what, hardware_id);
    SetupDiDestroyDeviceInfoList(set);
}

//---------------------------------------------------------------------------
// The Universal Screen's USB hub sometimes comes up broken after a power cut or a crash: Windows
// then lists an "Unknown USB Device (Device Descriptor Request Failed)" on the port where the
// screen's hub used to be, and the screen is "not connected". Cycling that port brings it back;
// that takes administrator rights, which this program never has, so the sensor helper does it
// on its own while it runs (lsw-sensors/screen-port.cpp). Here the outage is only recognised and
// logged.

static std::wstring UpperW(std::wstring s)
{
    for (auto& c : s)
        c = towupper(c);
    return s;
}

/// "USB\VID_xxxx&PID_xxxx\<parent prefix>&<port>" -> "<parent prefix>&<port>", or ""
static std::wstring UsbPortSuffix(const std::wstring& instance_id)
{
    auto slash = instance_id.find_last_of(L'\\');
    if (slash == std::wstring::npos)
        return L"";
    std::wstring tail = instance_id.substr(slash + 1);
    return tail.find(L'&') != std::wstring::npos ? tail : L"";
}

/// Instance id of a device's parent (kept for devices that are gone too)
static std::wstring UsbParentId(HDEVINFO set, SP_DEVINFO_DATA& dev)
{
    static const DEVPROPKEY key_parent = { { 0x4340a6c5, 0x93fa, 0x4706, { 0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7 } }, 8 };
    wchar_t buf[512] = {};
    DEVPROPTYPE type = 0;
    if (SetupDiGetDevicePropertyW(set, &dev, &key_parent, &type, reinterpret_cast<BYTE*>(buf), sizeof(buf) - sizeof(wchar_t),
                                  nullptr, 0)
        && type == DEVPROP_TYPE_STRING)
        return UpperW(buf);
    DEVINST parent = 0;
    if (CM_Get_Parent(&parent, dev.DevInst, 0) == CR_SUCCESS && CM_Get_Device_IDW(parent, buf, 512, 0) == CR_SUCCESS)
        return UpperW(buf);
    return L"";
}

/// Known Universal Screen parts: its hub, its LCD, its LED ring
static const wchar_t* const screen_hardware_ids[] = { L"VID_1A86&PID_8091", L"VID_1CBE&PID_A088", L"VID_0416&PID_8050" };
static const wchar_t* const screen_lcd_hardware_id = L"VID_1CBE&PID_A088";
static const wchar_t* const vision_hardware_id = L"VID_1CBE&PID_A092";

/// The pictures drawn for the screens are this wide (the Universal Screen's own width)
static constexpr unsigned picture_width = 480;

/// What the USB recovery found to act on
struct UsbRecoveryTarget
{
    std::wstring id;    ///< Device instance id (empty: nothing to do)
    bool failed = false; ///< Windows lists it as failed (said at once); else it is missing
                         ///< from the bus while its hub is up (given a minute to come back first)
    explicit operator bool() const { return !id.empty(); }
};

/// Look for a failed device on a port where a part of the Universal Screen used to be (or a
/// failed part itself). Failing that, look for the LCD missing from the bus (or listed but not
/// openable) while its hub is fine - what is left after the hub drops it mid-transfer and it
/// never re-attaches. Only looks: the fix is a replug.
static UsbRecoveryTarget FindScreenUsbProblem()
{
    UsbRecoveryTarget target;
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return target;
    struct Entry
    {
        std::wstring id;
        SP_DEVINFO_DATA info;
        ULONG status, problem;
        bool ours, phantom, failed;
    };
    std::vector<Entry> entries;
    SP_DEVINFO_DATA info = { sizeof(info) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); i++) {
        wchar_t id[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(set, &info, id, 512, nullptr))
            continue;
        Entry e { UpperW(id), info, 0, 0, false, false, false };
        for (const wchar_t* hw : screen_hardware_ids)
            e.ours |= e.id.find(hw) != std::wstring::npos;
        CONFIGRET cr = CM_Get_DevNode_Status(&e.status, &e.problem, info.DevInst, 0);
        e.phantom = cr == CR_NO_SUCH_DEVNODE
            || (cr == CR_SUCCESS && !(e.status & DN_DRIVER_LOADED) && !(e.status & DN_STARTED) && !(e.status & DN_HAS_PROBLEM));
        e.failed = cr == CR_SUCCESS && (e.status & DN_HAS_PROBLEM) && !e.phantom;
        entries.push_back(std::move(e));
    }
    // Ports where a part of the screen used to be
    std::set<std::wstring> our_ports;
    for (const auto& e : entries)
        if (e.ours && e.phantom)
            if (auto suffix = UsbPortSuffix(e.id); !suffix.empty())
                our_ports.insert(suffix);
    for (auto& e : entries) {
        if (!e.failed)
            continue;
        bool on_our_port = our_ports.count(UsbPortSuffix(e.id)) > 0;
        if (!e.ours && !on_our_port)
            continue;
        target.id = e.id;
        target.failed = true;
        hdrlog::Write("Lian Li: a USB device has problem code %lu%s", e.problem, e.ours ? "" : " on the Universal Screen's port");
        break;
    }
    // The LCD gone from the bus (or there but not openable) with nothing failed: its hub is up,
    // its port is empty. Windows still knows which hub and port it was on.
    for (auto& e : entries) {
        if (target || !e.ours || e.id.find(screen_lcd_hardware_id) == std::wstring::npos)
            continue;
        std::wstring hub_id = UsbParentId(set, e.info);
        auto hub = std::find_if(entries.begin(), entries.end(), [&](const Entry& h) { return h.id == hub_id; });
        if (hub == entries.end() || hub->phantom || hub->failed || !(hub->status & DN_STARTED))
            continue; // the hub itself is gone or failed: the loop above or a replug deals with that
        target.id = e.id;
        hdrlog::Write("Lian Li: the Universal Screen LCD is %s while its hub is up",
                      e.phantom ? "missing from the USB bus" : "listed by Windows but can't be opened");
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    return target;
}

//---------------------------------------------------------------------------
// USB device with one vendor interface, OUT endpoint 0x01, IN endpoint 0x81

// The dongle, ring and LCD threads share one libusb context, and libusb's Windows backend can't
// list devices on two threads at once: a new device goes on the context's list before its
// instance ID is filled in, and one whose last reference goes is freed before it leaves the
// list. A second thread listing in between gets that half-built or freed device and crashes
// (strcmp on a null instance ID in winusb_get_device_list: the crashes seen in testing).
// So everything that makes or drops device references (list, open, close) goes through one lock.
static std::mutex& DeviceListLock()
{
    static std::mutex* lock = new std::mutex;       // never freed: devices may close during exit
    return *lock;
}

/// Where a device is: its bus and the ports down to it ("1-6.2"). The same after it was unplugged
/// and plugged in again there.
static std::string PathOf(libusb_device* d)
{
    uint8_t ports[8];
    int n = libusb_get_port_numbers(d, ports, 8);
    std::string s = std::to_string(libusb_get_bus_number(d));
    for (int i = 0; i < n; i++)
        s += (i ? "." : "-") + std::to_string(ports[i]);
    return s;
}

/// The hub a device at `path` is on: two parts of one thing share it
static std::string HubOf(const std::string& path)
{
    size_t cut = path.find_last_of(".-");
    return cut == std::string::npos ? path : path.substr(0, cut);
}

struct OnBus
{
    uint16_t vid = 0, pid = 0;
    std::string path;
};

/// The devices with one of these ids, in the order of their places (nothing is opened)
static std::vector<OnBus> ListOnBus(libusb_context* ctx, const std::vector<std::pair<uint16_t, uint16_t>>& ids)
{
    std::vector<OnBus> found;
    std::lock_guard<std::mutex> lock(DeviceListLock());
    libusb_device** list = nullptr;
    ssize_t count = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < count; i++) {
        libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) != 0)
            continue;
        for (const auto& [vid, pid] : ids)
            if (desc.idVendor == vid && desc.idProduct == pid)
                found.push_back({ vid, pid, PathOf(list[i]) });
    }
    if (list)
        libusb_free_device_list(list, 1);
    std::sort(found.begin(), found.end(), [](const OnBus& a, const OnBus& b) { return a.path < b.path; });
    return found;
}

class UsbDevice
{
public:
    ~UsbDevice() { Close(); }

    /// Last error, for diagnostics
    std::string error;
    /// Bytes the last Write got onto the bus (less than asked when it timed out part way)
    int last_transferred = 0;

    /// The first device with these ids, or with `path` the one there
    bool Open(libusb_context* ctx, uint16_t vid, uint16_t pid, const char* path = nullptr)
    {
        Close();
        std::lock_guard<std::mutex> lock(DeviceListLock());
        // Find the device ourselves (instead of libusb_open_device_with_vid_pid) to get an error code
        libusb_device** list = nullptr;
        ssize_t count = libusb_get_device_list(ctx, &list);
        int open_result = LIBUSB_ERROR_NOT_FOUND;
        for (ssize_t i = 0; i < count && !handle; i++) {
            libusb_device_descriptor desc;
            if (libusb_get_device_descriptor(list[i], &desc) == 0 && desc.idVendor == vid && desc.idProduct == pid
                && (!path || PathOf(list[i]) == path))
                open_result = libusb_open(list[i], &handle);
        }
        if (list)
            libusb_free_device_list(list, 1);
        if (!handle) {
            error = std::string("open: ") + libusb_error_name(open_result);
            return false;
        }
        libusb_set_auto_detach_kernel_driver(handle, 1);
        int claim = libusb_claim_interface(handle, 0);
        if (claim != LIBUSB_SUCCESS) {
            error = std::string("claim: ") + libusb_error_name(claim);
            libusb_close(handle);
            handle = nullptr;
            return false;
        }
        error.clear();
        // Detect endpoint transfer type. Never send SET_INTERFACE: some dongles drop the next packet.
        bulk = true;
        libusb_config_descriptor* config = nullptr;
        if (libusb_get_active_config_descriptor(libusb_get_device(handle), &config) == LIBUSB_SUCCESS) {
            if (config->bNumInterfaces > 0 && config->interface[0].num_altsetting > 0) {
                const auto* intf = &config->interface[0].altsetting[0];
                for (int i = 0; i < intf->bNumEndpoints; i++) {
                    if (intf->endpoint[i].bEndpointAddress == 0x01)
                        bulk = (intf->endpoint[i].bmAttributes & 0x03) == LIBUSB_TRANSFER_TYPE_BULK;
                }
            }
            libusb_free_config_descriptor(config);
        }
        return true;
    }

    void Close()
    {
        if (handle) {
            std::lock_guard<std::mutex> lock(DeviceListLock());
            libusb_release_interface(handle, 0);
            libusb_close(handle);
            handle = nullptr;
        }
    }

    bool IsOpen() const { return handle != nullptr; }

    /// Which connection the open device is: bus, hub port path, and its USB address (a new one
    /// every time it enumerates, so the same string means the same, unbroken connection)
    std::string Where() const
    {
        if (!handle)
            return {};
        libusb_device* d = libusb_get_device(handle);
        return PathOf(d) + "@" + std::to_string(libusb_get_device_address(d));
    }

    /// Where it is plugged in
    std::string Path() const { return handle ? PathOf(libusb_get_device(handle)) : std::string(); }

    bool Write(const uint8_t* data, int length, unsigned timeout = 2000)
    {
        if (!handle)
            return false;
        int transferred = 0;
        int ret = bulk ? libusb_bulk_transfer(handle, 0x01, const_cast<uint8_t*>(data), length, &transferred, timeout)
                       : libusb_interrupt_transfer(handle, 0x01, const_cast<uint8_t*>(data), length, &transferred, timeout);
        last_transferred = transferred;
        if (ret != LIBUSB_SUCCESS)
            error = std::string("write: ") + libusb_error_name(ret);
        else if (transferred != length)
            error = "write: short (" + std::to_string(transferred) + " of " + std::to_string(length) + " bytes)";
        return ret == LIBUSB_SUCCESS && transferred == length;
    }

    /// Clear a stalled OUT endpoint
    void ClearHalt()
    {
        if (handle)
            libusb_clear_halt(handle, 0x01);
    }

    /// Try to bring a device that stopped answering back without unplugging it
    bool Reset()
    {
        if (!handle)
            return false;
        int ret = libusb_reset_device(handle);
        error = std::string("reset: ") + libusb_error_name(ret);
        return ret == LIBUSB_SUCCESS;
    }

    /// Returns bytes read, 0 on timeout, -1 on error
    int Read(uint8_t* data, int length, unsigned timeout)
    {
        if (!handle)
            return -1;
        int transferred = 0;
        int ret = bulk ? libusb_bulk_transfer(handle, 0x81, data, length, &transferred, timeout)
                       : libusb_interrupt_transfer(handle, 0x81, data, length, &transferred, timeout);
        if (ret == LIBUSB_ERROR_TIMEOUT)
            return 0;
        if (ret != LIBUSB_SUCCESS)
            return -1;
        return transferred;
    }

    void Flush()
    {
        uint8_t buf[512];
        for (int i = 0; i < 16; i++) {
            if (Read(buf, sizeof(buf), 5) <= 0)
                break;
        }
    }

private:
    libusb_device_handle* handle = nullptr;
    bool bulk = true;
};

//---------------------------------------------------------------------------
// Wireless dongle pair

static constexpr uint8_t USB_CMD_SEND_RF = 0x10;
static constexpr uint8_t USB_CMD_GET_MAC = 0x11;
static constexpr uint8_t RF_SELECT = 0x12;
static constexpr uint8_t RF_CLOCK_SYNC = 0x14;
static constexpr uint8_t RF_SET_RGB = 0x20;
static constexpr unsigned RF_DATA_SIZE = 240;
static constexpr unsigned RF_CHUNK_SIZE = 60;
static constexpr uint8_t RF_BROADCAST = 0xFF;
static constexpr unsigned RECORDS_PER_PAGE = 10;
static constexpr unsigned MAX_PAGES = 26;
static constexpr unsigned RGB_CHUNK_BYTES = 220;
static constexpr size_t RGB_MAX_COMPRESSED_BYTES = 12288;

/// The two parts of a receiver, as they are on the bus
struct ReceiverParts
{
    OnBus tx, rx;
    const std::string& Place() const { return tx.path; }
};

/// The receivers there are. A receiver's two parts are on one hub; parts that share none are
/// paired in their order.
static std::vector<ReceiverParts> ListReceivers(libusb_context* ctx)
{
    std::vector<ReceiverParts> all;
    std::vector<OnBus> rx = ListOnBus(ctx, { { 0x0416, 0x8041 }, { 0x1A86, 0xE305 } });
    for (auto& tx : ListOnBus(ctx, { { 0x0416, 0x8040 }, { 0x1A86, 0xE304 } }))
        all.push_back({ tx, {} });
    auto give = [&](bool same_hub) {
        for (auto& r : all)
            for (auto it = rx.begin(); r.rx.path.empty() && it != rx.end(); ++it)
                if (!same_hub || HubOf(it->path) == HubOf(r.tx.path)) {
                    r.rx = *it;
                    rx.erase(it);
                    break;
                }
    };
    give(true);
    give(false);
    return all;
}

class Dongle
{
public:
    std::string error;

    bool Open(libusb_context* ctx)
    {
        if (!tx.Open(ctx, 0x0416, 0x8040) && !tx.Open(ctx, 0x1A86, 0xE304)) {
            error = "TX " + tx.error;
            return false;
        }
        if (!rx.Open(ctx, 0x0416, 0x8041) && !rx.Open(ctx, 0x1A86, 0xE305)) {
            error = "RX " + rx.error;
            tx.Close();
            return false;
        }
        error.clear();
        return true;
    }
    /// The receiver made of these parts (one without a place: there is none)
    bool Open(libusb_context* ctx, const ReceiverParts& parts)
    {
        if (!tx.Open(ctx, parts.tx.vid, parts.tx.pid, parts.tx.path.c_str())) {
            error = "TX " + tx.error;
            return false;
        }
        if (!rx.Open(ctx, parts.rx.vid, parts.rx.pid, parts.rx.path.c_str())) {
            error = "RX " + rx.error;
            tx.Close();
            return false;
        }
        error.clear();
        return true;
    }
    void Close()
    {
        tx.Close();
        rx.Close();
    }
    std::string Path() const { return tx.Path(); }

    /// Asks the receiver for its own address, on one radio channel (from lian-li-linux, which asks
    /// so when it connects; nothing goes on the air). `address` is set when it answers. False on a
    /// USB error.
    bool AskAddress(uint8_t channel, std::optional<Mac>& address, unsigned timeout)
    {
        uint8_t cmd[64] = {}, reply[64] = {};
        cmd[0] = USB_CMD_GET_MAC;
        cmd[1] = channel;
        tx.Flush();
        if (!tx.Write(cmd, sizeof(cmd)))
            return false;
        int n = tx.Read(reply, sizeof(reply), timeout);
        if (n < 0)
            return false;
        // The address, then a clock that runs and the firmware's version
        uint32_t clock = (uint32_t(reply[7]) << 24) | (uint32_t(reply[8]) << 16) | (uint32_t(reply[9]) << 8) | reply[10];
        Mac mac;
        memcpy(mac.data(), &reply[1], 6);
        if (n >= 13 && reply[0] == USB_CMD_GET_MAC && clock > 1 && mac != Mac {})
            address = mac;
        return true;
    }
    bool IsOpen() const { return tx.IsOpen() && rx.IsOpen(); }

    /// Query paired devices. Returns false on a USB error.
    bool GetDevices(std::vector<Record>& records)
    {
        records.clear();
        unsigned pages = 1;
        for (int attempt = 0; attempt < 2; attempt++) {
            uint8_t cmd[64] = {};
            cmd[0] = USB_CMD_SEND_RF;
            cmd[1] = static_cast<uint8_t>(pages);
            rx.Flush();
            if (!rx.Write(cmd, sizeof(cmd)))
                return false;

            std::vector<uint8_t> response;
            unsigned timeout = 200;
            while (response.size() < pages * 512) {
                uint8_t chunk[64];
                int len = rx.Read(chunk, sizeof(chunk), timeout);
                if (len < 0)
                    return false;
                if (len == 0)
                    break;
                response.insert(response.end(), chunk, chunk + len);
                timeout = 20;
            }
            if (response.size() < 4 || response[0] != USB_CMD_SEND_RF)
                return true; // No answer this time; not a USB failure

            unsigned count = response[1];
            if (count > pages * RECORDS_PER_PAGE && pages < MAX_PAGES) {
                pages = std::min(MAX_PAGES, (count + RECORDS_PER_PAGE - 1) / RECORDS_PER_PAGE);
                continue;
            }
            for (unsigned i = 0; i < count; i++) {
                size_t offset = 4 + i * RECORD_SIZE;
                if (offset + RECORD_SIZE > response.size())
                    break;
                if (auto rec = ReadRecord(&response[offset]))
                    records.push_back(*rec);
            }
            return true;
        }
        return true;
    }

    /// Upload a looping animation. Returns the effect index the device reports once applied, 0 on error
    /// (`write_failed` then says whether that was a write to the dongle, not the content).
    uint32_t Upload(const Record& device, const Mac& master, const Content& content, bool* write_failed = nullptr)
    {
        if (content.frames.empty())
            return 0;
        size_t frame_size = content.frames[0].size();
        if (frame_size == 0 || frame_size % 3 != 0 || frame_size / 3 > 255)
            return 0;

        std::vector<uint8_t> raw;
        raw.reserve(frame_size * content.frames.size());
        for (const auto& f : content.frames) {
            if (f.size() != frame_size)
                return 0;
            raw.insert(raw.end(), f.begin(), f.end());
        }
        std::vector<uint8_t> compressed(tuz_max_compressed_size(raw.size()));
        size_t n = tuz_compress_mem(raw.data(), raw.size(), compressed.data(), compressed.size(), 4096);
        if (n == 0 || n > RGB_MAX_COMPRESSED_BYTES)
            return 0;
        compressed.resize(n);

        uint8_t led_count = static_cast<uint8_t>(frame_size / 3);
        uint16_t frame_count = static_cast<uint16_t>(content.frames.size());
        // Interval is in 0.625 ms ticks plus hundredths of a tick
        uint32_t interval_hundredths = std::max(1u, content.frame_ms) * 160;
        uint16_t interval_ticks = static_cast<uint16_t>(std::min<uint32_t>(interval_hundredths / 100, 0xFFFF));
        uint8_t interval_fraction = static_cast<uint8_t>(interval_hundredths % 100);

        // Effect index: FNV-1a over payload and timing; must change whenever content changes
        uint32_t hash = 0x811C9DC5;
        auto fnv = [&hash](uint8_t b) { hash = (hash ^ b) * 0x01000193; };
        for (uint8_t b : compressed)
            fnv(b);
        fnv(uint8_t(interval_ticks >> 8));
        fnv(uint8_t(interval_ticks));
        fnv(interval_fraction);
        fnv(uint8_t(frame_count >> 8));
        fnv(uint8_t(frame_count));
        fnv(led_count);
        for (int i = 0; i < 5; i++)
            fnv(0);
        uint32_t effect_index = hash | 0x80000000;

        unsigned data_packets = static_cast<unsigned>((compressed.size() + RGB_CHUNK_BYTES - 1) / RGB_CHUNK_BYTES);
        unsigned total_packets = data_packets + 1;
        uint8_t channel = (device.channel >= 1 && device.channel <= 39) ? device.channel : 8;

        for (unsigned index = 0; index < total_packets; index++) {
            uint8_t packet[RF_DATA_SIZE] = {};
            packet[0] = RF_SELECT;
            packet[1] = RF_SET_RGB;
            memcpy(&packet[2], device.mac.data(), 6);
            memcpy(&packet[8], master.data(), 6);
            packet[14] = uint8_t(effect_index >> 24);
            packet[15] = uint8_t(effect_index >> 16);
            packet[16] = uint8_t(effect_index >> 8);
            packet[17] = uint8_t(effect_index);
            packet[18] = uint8_t(index);
            packet[19] = uint8_t(total_packets);
            if (index == 0) {
                uint32_t size = static_cast<uint32_t>(compressed.size());
                packet[20] = uint8_t(size >> 24);
                packet[21] = uint8_t(size >> 16);
                packet[22] = uint8_t(size >> 8);
                packet[23] = uint8_t(size);
                packet[25] = uint8_t(frame_count >> 8);
                packet[26] = uint8_t(frame_count);
                packet[27] = led_count;
                packet[32] = uint8_t(interval_ticks >> 8);
                packet[33] = uint8_t(interval_ticks);
                packet[34] = interval_fraction;
                // Header is sent twice for reliability
                for (int repeat = 0; repeat < 2; repeat++) {
                    if (!SendRF(packet, channel, device.rx_type)) {
                        if (write_failed)
                            *write_failed = true;
                        return 0;
                    }
                    if (repeat == 0)
                        SleepMs(2);
                }
            } else {
                size_t offset = (index - 1) * RGB_CHUNK_BYTES;
                size_t length = std::min<size_t>(RGB_CHUNK_BYTES, compressed.size() - offset);
                memcpy(&packet[20], &compressed[offset], length);
                if (!SendRF(packet, channel, device.rx_type)) {
                    if (write_failed)
                        *write_failed = true;
                    return 0;
                }
            }
        }
        return effect_index;
    }

    bool SendClockSync(const Mac& master, uint8_t channel)
    {
        uint8_t packet[RF_DATA_SIZE] = {};
        packet[0] = RF_SELECT;
        packet[1] = RF_CLOCK_SYNC;
        memcpy(&packet[8], master.data(), 6);
        // 0x14 fill marks the sensor fields as unset
        memset(&packet[14], RF_CLOCK_SYNC, 64 - 14);
        return SendRF(packet, channel, RF_BROADCAST);
    }

private:
    UsbDevice tx, rx;
    Mac last_target {};
    uint8_t last_opcode = 0;
    uint64_t last_frame_time = 0;

    bool SendRF(const uint8_t* rf, uint8_t channel, uint8_t rx_target)
    {
        // A device hearing a frame too soon after another device's frame can latch the
        // wrong address: leave an air gap when the target or opcode changes.
        bool same = memcmp(last_target.data(), &rf[2], 6) == 0 && last_opcode == rf[1];
        if (!same && last_frame_time != 0) {
            uint64_t gap = last_opcode == RF_SET_RGB ? 10 : 5;
            uint64_t elapsed = NowMs() - last_frame_time;
            if (elapsed < gap)
                SleepMs(static_cast<unsigned>(gap - elapsed));
        }
        memcpy(last_target.data(), &rf[2], 6);
        last_opcode = rf[1];

        // The TX discards a frame unless all four chunks arrive
        for (uint8_t chunk = 0; chunk < RF_DATA_SIZE / RF_CHUNK_SIZE; chunk++) {
            uint8_t packet[64];
            packet[0] = USB_CMD_SEND_RF;
            packet[1] = chunk;
            packet[2] = channel;
            packet[3] = rx_target;
            memcpy(&packet[4], &rf[chunk * RF_CHUNK_SIZE], RF_CHUNK_SIZE);
            if (!tx.Write(packet, sizeof(packet), 5000))
                return false;
            SleepMs(1);
        }
        last_frame_time = NowMs();
        return true;
    }
};

//---------------------------------------------------------------------------
// Universal Screen LCD commands: 500-byte plaintext, DES-CBC (key = IV = "slv3tuzx"),
// PKCS7 padded to 504 bytes, in a 512-byte frame ending with A1 1A.

static std::vector<uint8_t> BuildScreenCommand(uint8_t command, const uint8_t* params, size_t num_params, uint32_t timestamp)
{
    uint8_t plain[500] = {};
    plain[0] = command;
    plain[2] = 0x1A;
    plain[3] = 0x6D;
    memcpy(&plain[4], &timestamp, 4);
    memcpy(&plain[8], params, std::min<size_t>(num_params, 492));

    std::vector<uint8_t> out(512, 0);
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    bool ok = false;
    static const uint8_t des_key[8] = { 's', 'l', 'v', '3', 't', 'u', 'z', 'x' };
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_DES_ALGORITHM, nullptr, 0) == 0
        && BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                             sizeof(BCRYPT_CHAIN_MODE_CBC), 0)
            == 0
        && BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, (PUCHAR)des_key, sizeof(des_key), 0) == 0) {
        uint8_t iv[8];
        memcpy(iv, des_key, 8);
        ULONG written = 0;
        uint8_t cipher[504];
        if (BCryptEncrypt(key, plain, sizeof(plain), nullptr, iv, sizeof(iv), cipher, sizeof(cipher), &written,
                          BCRYPT_BLOCK_PADDING)
                == 0
            && written == 504) {
            memcpy(out.data(), cipher, 504);
            ok = true;
        }
    }
    if (key)
        BCryptDestroyKey(key);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok)
        return {};
    out[510] = 0xA1;
    out[511] = 0x1A;
    return out;
}

//---------------------------------------------------------------------------

struct Manager::Impl
{
    mutable std::mutex mutex;
    std::condition_variable cond;
    bool quit = false;
    std::atomic<bool> quitting { false }; // set before the joins: the long loops give up early

    /// What is asked of a thread: set under the mutex, so a request that arrives while the
    /// thread is busy with its device is still there when it comes back (a bare notify is lost)
    struct Signals
    {
        bool wake = false;      ///< something it serves has changed
        bool reconnect = false; ///< close the device and open it again
        bool check = false;     ///< make sure the device still answers, now
    };

    /* One thread per USB device. They used to share one, and then an upload to the Strimers
     * (a second or more each) held up the ring and the picture on the LCD, and a picture held
     * up the Strimers: changes arrived late, by an amount that depended on what else was going
     * on. Now each device is served the moment something is wanted of it. A thread starts when its
     * device is first switched on (a second receiver's or screen's once Windows lists one), and
     * sleeps without waking while the device is switched off. */
    struct Unit
    {
        Unit(Impl& impl, unsigned number) : im(impl), index(number) { }
        Impl& im;
        const unsigned index;   ///< 0 for the first of its kind
        std::thread thread;
        Signals sig;            // mutex
        std::atomic<bool> in_use { false }; ///< its device is open
        /// Which one, in the log ("" for the first, whose lines read as they always have)
        std::string tag;

        /// A line of the log, said of this one of its kind
        void Say(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
            __attribute__((format(printf, 2, 3)))
#endif
        {
            char line[1024];
            va_list args;
            va_start(args, format);
            hdrlog::VFormat(line, sizeof(line), format, args);
            va_end(args);
            static constexpr char lead[] = "Lian Li";
            if (!tag.empty() && strncmp(line, lead, sizeof(lead) - 1) == 0)
                hdrlog::Write("%s (%s)%s", lead, tag.c_str(), line + sizeof(lead) - 1);
            else
                hdrlog::Write("%s", line);
        }
    };
    struct Receiver;
    struct Ring;
    struct Lcd;

    // Shared state (protected by mutex)
    /// Each USB device has its own switch: nothing is opened or written while its switch is off
    Parts enabled;
    unsigned receivers_there = 1, screens_there = 1; ///< as Windows lists them (Expect)
    std::map<std::string, Content> wanted;          // id -> content
    std::set<std::string> dark_once;                // ids whose content is the one black frame of a switch-off
    std::array<std::optional<int>, lcd_count> wanted_screen_brightness;
    std::shared_ptr<const std::vector<uint8_t>> wanted_picture;
    uint64_t picture_wanted_at = 0;                 // tick at which wanted_picture was set
    std::array<std::unique_ptr<Receiver>, max_receivers> receivers;
    std::array<std::unique_ptr<Ring>, screen_count> rings;
    std::array<std::unique_ptr<Lcd>, lcd_count> lcds;
    bool usb_tried = false, usb_failed = false;

    std::atomic<bool> pictures_held { false };      // HoldScreenPictures: no picture goes out any more
    libusb_context* ctx = nullptr;                  // shared; libusb's own locking covers it

    /* Which receiver and which screen is the first, the second...: by where it is plugged in.
     * Held while a device is looked for and opened, so two threads can't take the same one. */
    std::mutex open_mutex;
    Places receiver_places, screen_places;          // open_mutex

    /* One outage of the screen on USB: looked at once a minute, and said once (in the log and
     * the screen's status) that it needs its cable replugged. Asked for by the ring and the LCD
     * threads, hence the lock. */
    std::mutex recovery_mutex;
    uint64_t next_usb_recovery = 0;
    bool usb_recovery_waited = false; ///< gave a just-dropped LCD its minute to re-attach
    bool usb_recovery_told = false;   ///< said that it needs a replug

    /// A part of the screen is wanted but not on the bus: see whether Windows shows it (or its
    /// port) as failed, or the LCD dropped off its hub; then the user has to replug it
    /// (Of the first screen: the sentences and the sensor helper know one.)
    void MaybeRecoverScreenUsb(uint64_t now, unsigned screen)
    {
        if (screen != 0)
            return;
        std::lock_guard lock(recovery_mutex);
        if (now < next_usb_recovery || usb_recovery_told)
            return;
        next_usb_recovery = now + 60 * 1000;
        UsbRecoveryTarget target = FindScreenUsbProblem();
        if (!target)
            return; // nothing to act on right now; the outage isn't over until a device opens
        if (!target.failed && !std::exchange(usb_recovery_waited, true))
            return; // just dropped off: give it a minute to re-attach by itself
        usb_recovery_told = true;
        hdrlog::Write("Lian Li: the Universal Screen is stuck on USB; it needs its USB cable (or its power) unplugged and "
                      "plugged in again");
    }

    /// The LCD or the ring opened: the outage is over, a later one gets its own cycles
    void ScreenUsbBack(unsigned screen)
    {
        if (screen != 0)
            return;
        std::lock_guard lock(recovery_mutex);
        if (usb_recovery_told)
            hdrlog::Write("Lian Li: the Universal Screen is back on USB");
        usb_recovery_waited = usb_recovery_told = false;
    }

    /// Ask something of a thread (mutex held)
    static void Ask(Unit& unit, bool reconnect = false, bool check = false)
    {
        unit.sig.wake = true;
        unit.sig.reconnect |= reconnect;
        unit.sig.check |= check;
    }

    /// Until something is asked of this thread, `ms` at most (INFINITE: however long that takes;
    /// mutex held on entry and return). Returns what was asked and clears it.
    Signals Wait(std::unique_lock<std::mutex>& lock, Signals& sig, unsigned ms)
    {
        auto asked = [&] { return quit || sig.wake; };
        if (ms == INFINITE)
            cond.wait(lock, asked);
        else
            cond.wait_for(lock, std::chrono::milliseconds(ms), asked);
        return std::exchange(sig, Signals {});
    }

    /// Something changed for the device with that id: a wired ring's thread, or every receiver's (any
    /// of them may have it; mutex held)
    void AskFor(const std::string& id);

    /// A receiver's thread that has none, while the others have all there are: it has nothing to say
    /// or to list (mutex held)
    bool Spare(const Receiver& receiver) const;

    /// Every thread there is (mutex held)
    void ForEach(const std::function<void(Unit&)>& f);

    /// Opens a screen's ring or LCD for `unit`: with one Universal Screen on the PC the first its
    /// ids match, with two the one on the hub of that number. (The 9.2 inch Vision: the first.)
    bool OpenScreenPart(UsbDevice& device, Unit& unit, uint16_t vid, uint16_t pid);

    /// One SL V3 receiver (its TX and RX parts) and the devices paired to it
    struct Receiver : Unit
    {
        using Unit::Unit;

        Dongle dongle;
        uint64_t next_open = 0, next_poll = 0, next_clock = 0;
        int absent_opens = 0; // NOT_FOUND opens in a row: after 10, look once a minute
        Mac master {};
        uint8_t master_channel = 8;
        bool have_master = false;
        struct WirelessEntry
        {
            Record record;
            DeviceInfo info;
            Content uploaded;
            bool has_uploaded = false;
            uint32_t last_effect = 0;
            uint64_t last_upload = 0;
            int retries = 0;
            bool confirmed = false;
            bool seen = true;
            bool upload_logged = false; // the first upload's duration is in the log
            bool confirm_logged = false; // and that the device showed it
            bool took_one = false;       // it has shown an upload: its LED count is right
            bool refusal_logged = false; // the log says that it takes none
        };
        std::map<std::string, WirelessEntry> wireless;
        bool upload_done = false; // an upload went out in this pass
        bool records_logged = false; // what it lists is in the log
        std::string last_error = "-";
        std::vector<DeviceInfo> published; // the devices listed (im.mutex)
        std::string status = "Starting";   // im.mutex

        /* The receiver's own address (see PickMaster), asked for only when there are several receivers
         * or its devices leave it open (OwnAddressNeeded). The others wait for it: published under im.mutex. */
        enum class Own
        {
            NotAsked, ///< not needed, or not yet
            Known,
            Silent,   ///< it didn't say, on any channel
        } own_state = Own::NotAsked; // im.mutex
        Mac own {};                  // im.mutex
        std::vector<uint8_t> asked_on; // the channels it was asked on so far
        bool once_asked = false;    // there were others: it is asked again each time it is opened
        bool asking = false;        // more channels to ask it on
        bool in_doubt = false;      // whose devices the ones listed are isn't known (yet)
        bool doubt_logged = false;
        std::string opened_at;      // where the receiver it had last is
        bool had_one = false;       // it had one open since it was last switched off

        void Run()
        {
            SetThreadDescription(GetCurrentThread(), L"Lightswitch Lian Li wireless");
            std::unique_lock lock(im.mutex);
            Signals ask = std::exchange(sig, Signals {});
            while (!im.quit) {
                // (one beyond the receivers there are goes on while the one it has open answers)
                bool there = index < im.receivers_there || index == 0 || dongle.IsOpen();
                bool is_enabled = im.enabled.dongle && there;
                lock.unlock();
                bool busy = false;
                std::string dongle_status;
                if (!is_enabled) {
                    DarkenWireless();
                    ReleaseDongle();
                    // One beyond the receivers there are, let go: another of the threads drives what
                    // is left, and may have been looking once a minute only
                    if (std::exchange(had_one, false) && !there) {
                        {
                            std::lock_guard others(im.mutex);
                            for (auto& r : im.receivers)
                                if (r && r.get() != this)
                                    Ask(*r, false, true);
                        }
                        im.cond.notify_all();
                    }
                } else {
                    if (ask.reconnect) {
                        Close();
                        next_open = next_poll = 0;
                    }
                    if (ask.check && !dongle.IsOpen())
                        next_open = 0; // something on USB came or went: maybe the dongle
                    busy = ServiceDongle(dongle_status);
                }
                lock.lock();
                std::vector<DeviceInfo> list;
                for (auto& [id, e] : wireless) {
                    if (!e.seen)
                        continue;
                    DeviceInfo info = e.info;
                    info.id = id;
                    info.verified |= e.took_one;
                    // (an upload acknowledged earlier says nothing about a newer one still to go out;
                    // nothing goes to one that follows the mainboard)
                    auto it = im.wanted.find(id);
                    info.confirmed = info.follows_board
                        || (e.confirmed && e.has_uploaded && (it == im.wanted.end() || it->second == e.uploaded));
                    list.push_back(info);
                }
                published = std::move(list);
                if (!is_enabled)
                    status = "Released";
                else if (!dongle_status.empty())
                    status = dongle_status;
                else if (dongle.IsOpen())
                    status = "Connected";
                // Straight on to the next cable while uploads are in flight; otherwise a slow tick
                // for the 1 s polls (new colors wake the thread at once)
                ask = im.Wait(lock, sig, !is_enabled ? INFINITE : busy ? 10 : 250);
            }
            lock.unlock();
            ReleaseDongle();
        }

        void Close()
        {
            dongle.Close();
            in_use = false;
            asked_on.clear();
            std::lock_guard lock(im.mutex);
            own_state = Own::NotAsked;
        }

        void ReleaseDongle()
        {
            Close();
            have_master = false;
            wireless.clear();
        }

        static bool IsDark(const Content& c)
        {
            for (const auto& f : c.frames)
                if (std::any_of(f.begin(), f.end(), [](uint8_t b) { return b != 0; }))
                    return false;
            return true;
        }

        /* The dongle is switched off (the receiver's switch, a group's or the master; not: the
         * program quits). The cables go on playing what they were sent last and have no software
         * of their own to go back to, so each one that was lit gets one black frame first: a switch
         * that goes off is seen to go off. Sent, looked at twice, and sent again to a cable that
         * didn't take it. */
        void DarkenWireless()
        {
            if (!dongle.IsOpen() || !have_master || im.quitting)
                return;
            std::map<std::string, uint32_t> sent; // id -> the effect index of its black frame
            auto upload = [&](const std::string& id, WirelessEntry& e) {
                Content black;
                black.frames.emplace_back(size_t(e.info.LedCount()) * 3, uint8_t(0));
                if (uint32_t effect = dongle.Upload(e.record, master, black))
                    sent[id] = effect;
            };
            for (auto& [id, e] : wireless)
                if (e.seen && e.has_uploaded && !e.info.follows_board && !IsDark(e.uploaded))
                    upload(id, e);
            if (sent.empty())
                return;
            for (int round = 0; round < 2 && !im.quitting; round++) {
                {
                    std::unique_lock lock(im.mutex);
                    if (im.cond.wait_for(lock, std::chrono::milliseconds(1200), [&] { return im.quit; }))
                        return;
                }
                std::vector<Record> records;
                if (!dongle.GetDevices(records))
                    break;
                bool again = false;
                for (const auto& r : records) {
                    std::string id = MacToString(r.mac);
                    auto s = sent.find(id);
                    auto w = wireless.find(id);
                    if (s == sent.end() || w == wireless.end() || r.effect_index == s->second)
                        continue;
                    w->second.record = r;
                    upload(id, w->second);
                    again = true;
                }
                if (!again)
                    break;
            }
            Say("Lian Li: %zu wireless device%s made dark (switched off)", sent.size(), sent.size() == 1 ? "" : "s");
            std::lock_guard lock(im.mutex);
            for (const auto& [id, e] : wireless)
                if (im.dark_once.erase(id))
                    im.wanted.erase(id);
        }

        /// One pass over the wireless devices; true when an upload went out (more may be pending)
        bool ServiceDongle(std::string& dongle_status)
        {
            uint64_t now = NowMs();
            upload_done = false;
            if (!dongle.IsOpen() && now >= next_open) {
                if (!Open()) {
                    dongle_status = "Wireless dongle busy or missing (close L-Connect)";
                    // Not there at all: each look is a full USB enumeration, so once a minute after
                    // a while (a USB change or a resume looks again at once)
                    bool absent = dongle.error.find("NOT_FOUND") != std::string::npos;
                    absent_opens = absent ? absent_opens + 1 : 0;
                    next_open = now + (absent_opens >= 10 ? 60000 : 3000);
                    if (dongle.error != last_error)
                        Say("Lian Li: wireless dongle not opened: %s", dongle.error.c_str());
                    last_error = dongle.error;
                } else {
                    Say("Lian Li: wireless dongle opened");
                    absent_opens = 0;
                    last_error.clear();
                    next_poll = 0;
                }
            }
            if (dongle.IsOpen()) {
                bool ok = true;
                if (now >= next_poll) {
                    ok = Poll();
                    next_poll = now + (asking ? 200 : 1000);
                }
                if (ok && have_master && now >= next_clock && ClockWanted()) {
                    ok = dongle.SendClockSync(master, master_channel);
                    next_clock = now + 1000;
                }
                if (ok)
                    ok = ServiceUploads();
                if (!ok) {
                    Close();
                    next_open = now + 2000;
                    dongle_status = "Wireless dongle error, reconnecting";
                }
            }
            return upload_done;
        }

        /// Opens this receiver: with one on the PC the first its parts' ids match, with several the one
        /// at this thread's place
        bool Open()
        {
            std::lock_guard one_at_a_time(im.open_mutex);
            std::vector<bool> used;
            bool alone = index == 0;
            {
                std::lock_guard lock(im.mutex);
                alone &= im.receivers_there <= 1;
                for (const auto& r : im.receivers) {
                    used.push_back(r && r->in_use);
                    alone &= r.get() == this || !used.back();
                }
            }
            bool open;
            if (alone) {
                open = dongle.Open(im.ctx);
                if (open) {
                    opened_at = dongle.Path();
                    im.receiver_places.Set(0, opened_at);
                }
            } else {
                std::vector<ReceiverParts> all = ListReceivers(im.ctx);
                std::vector<std::string> places;
                for (const auto& r : all)
                    places.push_back(r.Place());
                im.receiver_places.Assign(places, used);
                std::string mine = im.receiver_places.At(index);
                auto it = std::find_if(all.begin(), all.end(), [&](const ReceiverParts& r) { return r.Place() == mine; });
                open = dongle.Open(im.ctx, it != all.end() ? *it : ReceiverParts {});
                if (open) {
                    // Whose devices it drives is found out anew: it may be another receiver than the
                    // last one here
                    have_master = false;
                    if (std::exchange(opened_at, mine) != mine)
                        wireless.clear();
                }
            }
            in_use = open;
            had_one |= open;
            return open;
        }

        /// Which of the devices listed are this receiver's (none are listed: only its address is
        /// asked for, which the other receivers may wait for). False on a USB error.
        bool FindMaster(const std::vector<Record>& records)
        {
            bool several = false, others_asking = false;
            std::vector<Mac> others;
            std::optional<Mac> mine;
            Own state;
            {
                std::lock_guard lock(im.mutex);
                state = own_state;
                if (state == Own::Known)
                    mine = own;
                several = im.receivers_there > 1;
                for (const auto& r : im.receivers) {
                    if (!r || r.get() == this)
                        continue;
                    several |= r->in_use;
                    if (r->own_state == Own::Known)
                        others.push_back(r->own);
                    others_asking |= r->in_use && r->own_state == Own::NotAsked;
                }
            }
            asking = false;
            if (state == Own::NotAsked && (several || once_asked || OwnAddressNeeded(records))) {
                once_asked = true;
                bool all_asked = false;
                if (!AskOwn(records, mine, all_asked))
                    return false;
                if (!mine && !all_asked) {
                    // (Not known yet: with several receivers nothing is sent. One alone carries on
                    // with the devices it has.)
                    asking = true;
                    in_doubt = several || !have_master;
                    have_master &= !several;
                    return true;
                }
                if (mine)
                    Say("Lian Li: this receiver is %s", MacForLog(*mine).c_str());
                else
                    Say("Lian Li: a receiver doesn't say which it is");
                std::lock_guard lock(im.mutex);
                own_state = mine ? Own::Known : Own::Silent;
                if (mine)
                    own = *mine;
            }
            if (records.empty())
                return true;
            std::optional<Pairing> pairing;
            if (mine || !several || !others_asking)
                pairing = PickMaster(records, mine, several, others, index == 0);
            if (pairing) {
                master = pairing->master;
                master_channel = pairing->channel;
                have_master = true;
            } else if (mine || several) {
                have_master = false;
            }
            in_doubt = !have_master && (mine || several);
            if (in_doubt && !mine && !others_asking && !std::exchange(doubt_logged, true))
                Say("Lian Li: which devices are this receiver's can't be told, so none is lit from here");
            return true;
        }

        /// Asks for the receiver's own address on the channels it may be on: 8, where they are unless
        /// told otherwise, then those its devices are on (both are given the half second that
        /// lian-li-linux gives), then all others. A few at a time, so the rest is not held up.
        /// `all_asked`: there is none left to ask on. False on a USB error.
        bool AskOwn(const std::vector<Record>& records, std::optional<Mac>& mine, bool& all_asked)
        {
            std::vector<uint8_t> channels { 8, 8, 8 };
            auto add = [&](unsigned c) {
                if (c >= 1 && c <= 39 && std::find(channels.begin(), channels.end(), uint8_t(c)) == channels.end())
                    channels.push_back(uint8_t(c));
            };
            for (const auto& r : records)
                add(r.channel);
            const size_t likely = channels.size();
            for (unsigned c = 2; c <= 39; c += 2)
                add(c);
            for (unsigned c = 1; c <= 39; c += 2)
                add(c);
            uint64_t until = NowMs() + 600;
            for (size_t i = 0; i < channels.size(); i++) {
                // (the devices heard may be others than at the last look: by channel, not by place)
                if (std::count(asked_on.begin(), asked_on.end(), channels[i]) >= (channels[i] == 8 ? 3 : 1))
                    continue;
                if (mine || im.quitting || NowMs() >= until)
                    return true;
                asked_on.push_back(channels[i]);
                if (!dongle.AskAddress(channels[i], mine, i < likely ? 500 : 100))
                    return false;
            }
            all_asked = true;
            return true;
        }

        /// The clock keeps the cables' animations in step; to fans alone it goes once one is lit from
        /// here
        bool ClockWanted()
        {
            std::lock_guard lock(im.mutex);
            bool fans = false;
            for (const auto& [id, e] : wireless) {
                if (!e.seen)
                    continue;
                if (!e.info.untested || im.wanted.count(id))
                    return true;
                fans = true;
            }
            return !fans;
        }

        bool Poll()
        {
            std::vector<Record> records;
            if (!dongle.GetDevices(records))
                return false;
            if (!FindMaster(records))
                return false;
            if (records.empty())
                return true; // RX occasionally returns nothing; keep the previous view

            for (auto& [id, e] : wireless)
                e.seen = false;
            uint64_t now = NowMs();
            if (!std::exchange(records_logged, true)) {
                for (const auto& r : records)
                    Say("Lian Li: paired record %s type %u channel %u", MacForLog(r.mac).c_str(), r.device_type,
                        r.channel);
            }
            for (const auto& r : records) {
                std::optional<DeviceInfo> what = DescribeWireless(r);
                if (!what)
                    continue;
                if (Unpaired(r) || (have_master ? r.master_mac != master : in_doubt))
                    continue;
                std::string id = MacToString(r.mac);
                auto [it, inserted] = wireless.try_emplace(id);
                auto& e = it->second;
                e.record = r;
                e.seen = true;
                if (inserted || (what->untested && what->LedCount() != e.info.LedCount())) {
                    // (fans were added to a group, or taken off: what it showed was for another number)
                    e.has_uploaded = e.confirmed = e.took_one = e.refusal_logged = false;
                    e.last_effect = 0;
                    e.retries = 0;
                    e.info = *what;
                    e.info.follows_board = false;
                    Say("Lian Li: found %s %s (type %u, %u LEDs, channel %u, rx %u)", e.info.model.c_str(), MacForLog(r.mac).c_str(),
                        r.device_type, e.info.LedCount(), r.channel, r.rx_type);
                }
                e.info.fans_reversed = what->fans_reversed;
                // (Set to follow the mainboard's lighting it takes no uploads, and has forgotten the
                // last one when it stops: sent again then)
                if (std::exchange(e.info.follows_board, what->follows_board) != what->follows_board)
                    Say("Lian Li: %s: %s the mainboard's lighting", e.info.model.c_str(),
                        what->follows_board ? "not lit from here, set to follow" : "no longer set to follow");
                if (e.info.follows_board) {
                    e.has_uploaded = false;
                    e.last_effect = 0;
                    e.retries = 0;
                    // (switched off meanwhile: no black frame waits for the day it stops following)
                    std::lock_guard lock(im.mutex);
                    if (im.dark_once.erase(id))
                        im.wanted.erase(id);
                    continue;
                }
                // Delivery check: the device reports the effect index of the last upload it applied
                if (e.last_effect != 0) {
                    if (r.effect_index == e.last_effect) {
                        // (In the log for the first upload, and whenever it took more than one go)
                        if (!e.confirmed && (e.retries > 0 || !std::exchange(e.confirm_logged, true)))
                            Say("Lian Li: %s shows the upload%s", e.info.model.c_str(), e.retries > 0 ? " now" : "");
                        e.confirmed = e.took_one = true;
                        e.retries = 0;
                        // The black frame of a switch-off has arrived: nothing more for this device
                        if (e.has_uploaded && IsDark(e.uploaded)) {
                            std::lock_guard lock(im.mutex);
                            if (im.dark_once.erase(id)) {
                                im.wanted.erase(id);
                                Say("Lian Li: %s made dark (switched off)", e.info.model.c_str());
                            }
                        }
                    } else if (now - e.last_upload > 1500) {
                        e.confirmed = false;
                        if (e.retries < 5) {
                            e.retries++;
                            e.has_uploaded = false; // force resend
                            Say("Lian Li: %s hasn't taken the upload after %llu ms; sending it again (%d of 5)", e.info.model.c_str(),
                                static_cast<unsigned long long>(now - e.last_upload), e.retries);
                        } else if (!e.took_one && !std::exchange(e.refusal_logged, true)) {
                            Say("Lian Li: %s (type %u) takes no upload of %u LEDs: it may have another number. Please report it",
                                e.info.model.c_str(), e.info.device_type, e.info.LedCount());
                        }
                    }
                }
            }
            return true;
        }

        bool ServiceUploads()
        {
            if (!have_master)
                return true;
            for (auto& [id, e] : wireless) {
                if (!e.seen || e.info.follows_board)
                    continue;
                Content want;
                {
                    // (Compared under the lock, copied only when there is something to send: an
                    // animation is 150 frames, and this runs on every pass)
                    std::lock_guard lock(im.mutex);
                    auto it = im.wanted.find(id);
                    if (it == im.wanted.end() || (e.has_uploaded && it->second == e.uploaded))
                        continue;
                    want = it->second;
                }
                if (want.frames.empty() || want.frames[0].size() != e.info.LedCount() * 3)
                    continue;

                // Too much data for the device: drop frames until it fits (not after a failed write:
                // that is no sign of size, and the halved upload would be taken for the whole one)
                Content fitted = want;
                if (e.info.fans_reversed)
                    for (auto& f : fitted.frames)
                        f = FansReversed(f, e.info.fans);
                uint32_t effect = 0;
                bool write_failed = false;
                uint64_t started = NowMs();
                for (int attempt = 0; attempt < 6 && !fitted.frames.empty() && !im.quitting; attempt++) {
                    effect = dongle.Upload(e.record, master, fitted, &write_failed);
                    if (effect != 0 || write_failed || fitted.frames.size() <= 1)
                        break;
                    Content halved;
                    halved.frame_ms = fitted.frame_ms * 2;
                    for (size_t i = 0; i < fitted.frames.size(); i += 2)
                        halved.frames.push_back(fitted.frames[i]);
                    fitted = std::move(halved);
                }
                if (effect == 0) {
                    Say("Lian Li: upload to %s failed", MacForLog(e.record.mac).c_str());
                    // (a failed write: the dongle is opened again, and the whole upload sent then)
                    return !write_failed && dongle.IsOpen();
                }
                // Slow uploads are worth knowing about: they are what makes a color change lag
                if (uint64_t took = NowMs() - started; took >= 1000 || !std::exchange(e.upload_logged, true))
                    Say("Lian Li: upload to %s took %llu ms (%zu frames)", e.info.model.c_str(),
                        static_cast<unsigned long long>(took), fitted.frames.size());
                e.uploaded = std::move(want);
                e.has_uploaded = true;
                e.last_effect = effect;
                e.last_upload = NowMs();
                e.confirmed = false;
                upload_done = true;
                // One upload per pass keeps the radio responsive for other cables
                break;
            }
            return true;
        }
    };

    /// A Universal Screen's wired LED ring
    struct Ring : Unit
    {
        using Unit::Unit;

        UsbDevice ring;
        uint64_t next_open = 0;
        int absent_opens = 0;   // as a receiver's
        std::vector<uint8_t> sent;
        uint64_t last_send = 0;
        std::string last_error = "-";
        bool logged_first = false; // the first frame is in the log

        void Run()
        {
            SetThreadDescription(GetCurrentThread(), L"Lightswitch Lian Li ring");
            std::unique_lock lock(im.mutex);
            Signals ask = std::exchange(sig, Signals {});
            while (!im.quit) {
                bool is_enabled = im.enabled.ring[index];
                lock.unlock();
                if (!is_enabled || ask.reconnect) {
                    // Switched off (not: opened again, or the program quits): dark first, since the
                    // ring keeps what it was sent last
                    if (!is_enabled && ring.IsOpen() && std::any_of(sent.begin(), sent.end(), [](uint8_t b) { return b != 0; })
                        && WriteFrame(std::vector<uint8_t>(60 * 3, 0)))
                        Say("Lian Li: ring made dark (switched off)");
                    Close();
                    sent.clear();
                    next_open = 0;
                }
                if (is_enabled) {
                    if (ask.check) {
                        last_send = 0; // send the frame again now: a ring that went away fails the write
                        if (!ring.IsOpen())
                            next_open = 0; // and look for one that wasn't there
                    }
                    Service();
                }
                lock.lock();
                ask = im.Wait(lock, sig, is_enabled ? 250 : INFINITE);
            }
            lock.unlock();
            Close();
        }

        void Close()
        {
            ring.Close();
            in_use = false;
        }

        void Service()
        {
            uint64_t now = NowMs();
            if (!ring.IsOpen() && now >= next_open) {
                if (!im.OpenScreenPart(ring, *this, 0x0416, 0x8050)) {
                    bool absent = ring.error.find("NOT_FOUND") != std::string::npos;
                    absent_opens = absent ? absent_opens + 1 : 0;
                    next_open = now + (absent_opens >= 10 ? 60000 : 3000);
                    if (ring.error != last_error) {
                        Say("Lian Li: Universal Screen ring not opened: %s", ring.error.c_str());
                        if (ring.error.find("NOT_FOUND") != std::string::npos)
                            LogWindowsUsbStatus(L"VID_0416&PID_8050", "Universal Screen ring");
                    }
                    last_error = ring.error;
                    if (ring.error.find("NOT_FOUND") != std::string::npos)
                        im.MaybeRecoverScreenUsb(now, index);
                } else {
                    Say("Lian Li: Universal Screen ring opened");
                    absent_opens = 0;
                    last_error.clear();
                    sent.clear();
                    im.ScreenUsbBack(index);
                }
            }
            if (!ring.IsOpen())
                return;

            std::vector<uint8_t> frame;
            {
                std::lock_guard lock(im.mutex);
                auto it = im.wanted.find(index ? "ring2" : "ring");
                if (it == im.wanted.end() || it->second.frames.empty())
                    return;
                frame = it->second.frames[0];
            }
            // Resend occasionally even if unchanged, in case the ring was power cycled
            if (frame == sent && now - last_send < 5000)
                return;
            if (!WriteFrame(frame))
                return;
            if (!std::exchange(logged_first, true))
                Say("Lian Li: first ring frame sent");
            sent = std::move(frame);
            last_send = now;
        }

        /// One frame (R,G,B for each of the 60 LEDs) to the ring; false when the ring had to be closed
        bool WriteFrame(const std::vector<uint8_t>& frame)
        {
            constexpr unsigned leds = 60, per_chunk = 20;
            for (unsigned start = 0; start < leds; start += per_chunk) {
                uint8_t packet[64] = {};
                packet[0] = 0x11;
                packet[1] = static_cast<uint8_t>(start);
                for (unsigned i = 0; i < per_chunk && start + i < leds; i++) {
                    size_t src = (start + i) * 3;
                    if (src + 2 < frame.size()) {
                        packet[4 + i * 3] = frame[src];
                        packet[5 + i * 3] = frame[src + 1];
                        packet[6 + i * 3] = frame[src + 2];
                    }
                }
                if (!ring.Write(packet, sizeof(packet), 1000)) {
                    std::string why = ring.error;
                    bool reset = ring.Reset();
                    Say("Lian Li: ring %s; USB %s", why.c_str(), reset ? "reset ok" : ring.error.c_str());
                    Close();
                    next_open = NowMs() + 3000;
                    return false;
                }
            }
            return true;
        }
    };

    /// A screen's LCD
    struct Lcd : Unit
    {
        Lcd(Impl& impl, unsigned number)
            : Unit(impl, number), product(number < screen_count ? 0xA088 : 0xA092), width(number < screen_count ? picture_width : 464)
        {
        }

        UsbDevice screen;
        uint64_t next_screen_open = 0;
        /// The panel's USB product id and its width: the Universal Screen's, or the 9.2 inch Vision's
        const uint16_t product;
        const unsigned width;
        std::atomic<bool> picture_at_once { false }; ///< the wanted picture is the user's change: no strained pace for it
        unsigned pictures_sent = 0;                  // im.mutex
        PictureFitter fitter;                        // for a panel of another width than the picture's
        bool unfit_logged = false;                   // that a picture couldn't be made to fit
        std::optional<int> screen_sent;
        std::atomic<int> screen_shown { -1 }; // screen_sent for other threads (-1: none, or in doubt)
        std::atomic<bool> picture_in_flight { false }; // a picture write is under way
        uint32_t screen_timestamp = 0;
        uint64_t screen_session_start = NowMs();
        std::shared_ptr<const std::vector<uint8_t>> picture_sent;
        bool screen_initialized = false; // init commands sent since (re)open
        /* The connection (UsbDevice::Where) the init commands last went to. Reopening the same
         * connection (after a failed command, or when Lightswitch restarts) doesn't send them again: the
         * panel is still set up. One lockup set in minutes after a restart had re-sent them to a
         * panel that had run fine for 23 minutes; L-Connect sends them once per panel connection. */
        std::string screen_init_where;
        std::vector<uint8_t> last_picture_reply; // the panel's whole answer to the latest picture
        std::string last_reply_rest;             // what the diag line last said about bytes 12 on
        bool announce_picture = true;    // log the next picture that goes out (the first, and the first after a reopen)
        int picture_failures = 0;
        int lcd_failures = 0;            // consecutive failed LCD commands of any kind
        uint64_t lcd_last_ok = 0;        // tick of the last LCD command that went through
        int screen_buffered = 0;         // frames the panel reported queued (byte 8 of its replies)
        uint64_t screen_hold_until = 0;  // no pictures while the panel catches up
        /* A wedged panel: how far the recovery has gone (0: nothing tried, 1: filler fed, 2: USB
         * reset done, 3: nothing more to try, it needs a replug). Back to 0 only once the panel has
         * answered a run of pictures again, so a panel that answers now and then can't make the
         * recovery start over and over (and a USB reset at most once an hour regardless). */
        int recovery_step = 0;
        unsigned pictures_answered_in_row = 0;
        uint64_t next_screen_reset = 0;
        unsigned pictures_unanswered = 0; // pictures in a row with no reply at all from the panel
        bool screen_out_of_step = false;  // the panel holds a cut-off picture or stopped answering
        uint64_t last_late_log = 0;      // tick of the last "picture went out late" line
        // Diagnostics for the stalls: a once-a-minute summary of how the panel takes its pictures
        unsigned diag_pictures = 0, diag_no_reply = 0, diag_replies = 0, diag_replies_logged = 0;
        uint64_t diag_write_ms_total = 0, diag_write_ms_max = 0, diag_reply_ms_max = 0, diag_last_summary = 0;
        std::string diag_last_reply = "none";
        std::string last_screen_error = "-";
        /* A panel under strain: one that has just failed. In early testing a panel that crashed
         * was reopened and fed a picture every second again within 3 s, and each time it crashed
         * sooner, until it stayed dead. For 10 minutes after a failure it gets one picture every 3 s.
         * (Slowing down on write times alone did not help: in two days of logs the stalls came
         * out of normal write times, and the panel failed while slowed down just the same.) */
        uint64_t strain_until = 0;
        uint64_t last_picture_at = 0;    // tick of the last picture that went out
        std::vector<uint64_t> recent_lcd_failures; // ticks of failures in the last two minutes
        static constexpr uint64_t strained_picture_ms = 3000, strain_ms = 10 * 60 * 1000;

        /// One LCD command; the reply (one behind: the panel answers the previous command) is read
        /// with a short timeout and ignored unless asked for
        bool ScreenCommand(uint8_t command, const uint8_t* params, size_t n, const std::vector<uint8_t>* payload = nullptr,
                           unsigned reply_timeout = 200)
        {
            // Timestamp: milliseconds since this session started, strictly increasing (what L-Connect
            // and the open-source drivers send)
            uint32_t ts = static_cast<uint32_t>(NowMs() - screen_session_start);
            if (ts <= screen_timestamp)
                ts = screen_timestamp + 1;
            screen_timestamp = ts;
            auto cmd = BuildScreenCommand(command, params, n, ts);
            if (cmd.empty())
                return false;
            if (payload)
                cmd.insert(cmd.end(), payload->begin(), payload->end());
            // Leftover replies first (the panel answers one command behind); each carries how many
            // frames it has queued, which is the flow control the reference drivers use
            uint8_t resp[512];
            for (int i = 0; i < 8; i++) {
                int n = screen.Read(resp, sizeof(resp), 20);
                if (n <= 0)
                    break;
                NoteReply(resp, n);
            }
            uint64_t write_start = NowMs();
            bool written = screen.Write(cmd.data(), static_cast<int>(cmd.size()), 2000 + static_cast<unsigned>(cmd.size() / 500));
            uint64_t write_ms = NowMs() - write_start;
            // Diagnostics: how far a failed write got and how long it took
            if (!written)
                Say("Lian Li: LCD diag: command %02X write failed after %llu ms, %d of %zu bytes went out (%s)", command,
                    static_cast<unsigned long long>(write_ms), screen.last_transferred, cmd.size(), screen.error.c_str());
            /* A picture cut off part way: the panel has the header, which promises the full length,
             * and takes whatever comes next as the rest of that picture - the next picture's start
             * lands in this one's bottom half (the tinted, shifted half-screen) and from then on the
             * panel reads every command out of step. Send it the rest now, so it stays in step. */
            if (!written && command == 0x65 && screen.last_transferred > 0
                && screen.last_transferred < static_cast<int>(cmd.size())) {
                int done = screen.last_transferred;
                int rest = static_cast<int>(cmd.size()) - done;
                uint64_t rest_start = NowMs();
                bool finished = screen.Write(cmd.data() + done, rest, 4000);
                Say("Lian Li: LCD diag: finishing the cut-off picture: %s after %llu ms (%d of %d bytes)",
                    finished ? "done" : screen.error.c_str(), static_cast<unsigned long long>(NowMs() - rest_start),
                    finished ? rest : screen.last_transferred, rest);
                if (finished)
                    written = true; // late, but whole
                else
                    screen_out_of_step = true;
                write_ms = NowMs() - write_start;
            }
            if (written && write_ms >= 150)
                Say("Lian Li: LCD diag: command %02X write took %llu ms (%zu bytes)", command,
                    static_cast<unsigned long long>(write_ms), cmd.size());
            if (command == 0x65) {
                diag_pictures++;
                diag_write_ms_total += write_ms;
                diag_write_ms_max = std::max(diag_write_ms_max, write_ms);
            }
            if (!written)
                return false;
            uint64_t read_start = NowMs();
            int got = screen.Read(resp, sizeof(resp), reply_timeout);
            if (got > 0)
                NoteReply(resp, got);
            else if (command == 0x65) {
                diag_no_reply++;
                pictures_answered_in_row = 0;
                /* The panel answers every picture, one behind, within a few ms. One that takes
                 * picture after picture and answers none is out of step or hung (the screen froze
                 * on a torn frame): unblock it rather than keep feeding it. */
                if (++pictures_unanswered >= 8) {
                    pictures_unanswered = 0;
                    // Once everything has been tried, just keep the pictures going (no reopening
                    // every few seconds) until it answers again or is replugged
                    if (recovery_step < 3) {
                        Say("Lian Li: the LCD took the last 8 pictures without answering any; it is out of step or hung");
                        screen_out_of_step = true;
                        return false;
                    }
                }
            }
            if (command == 0x65 && got > 0)
                diag_reply_ms_max = std::max(diag_reply_ms_max, NowMs() - read_start);
            uint64_t now = NowMs();
            if (now - diag_last_summary >= 60000 && diag_pictures) {
                uint64_t avg = diag_write_ms_total / diag_pictures;
                Say("Lian Li: LCD diag: last minute %u pictures, write avg %llu ms max %llu ms, %u without a reply "
                    "within %u ms, slowest reply %llu ms, %u replies seen, last reply %s",
                    diag_pictures, static_cast<unsigned long long>(avg),
                    static_cast<unsigned long long>(diag_write_ms_max), diag_no_reply, reply_timeout,
                    static_cast<unsigned long long>(diag_reply_ms_max), diag_replies, diag_last_reply.c_str());
                // The rest of the panel's 512-byte answer (only the first 12 bytes were ever looked
                // at): logged when it changes, in case it says something about the panel's state
                {
                    std::string rest;
                    int shown = 0;
                    for (size_t i = 12; i < last_picture_reply.size(); i++) {
                        if (!last_picture_reply[i])
                            continue;
                        if (++shown > 32) {
                            rest += " ...";
                            break;
                        }
                        char b[16];
                        snprintf(b, sizeof(b), " [%zu]=%02X", i, last_picture_reply[i]);
                        rest += b;
                    }
                    if (rest.empty())
                        rest = " all zero";
                    if (!last_picture_reply.empty() && rest != last_reply_rest) {
                        Say("Lian Li: LCD diag: picture reply bytes 12-%zu:%s", last_picture_reply.size() - 1, rest.c_str());
                        last_reply_rest = rest;
                    }
                }
                diag_last_summary = now;
                diag_pictures = diag_no_reply = diag_replies = 0;
                diag_write_ms_total = diag_write_ms_max = diag_reply_ms_max = 0;
            }
            // A breather between commands, as L-Connect leaves (the panel answers one behind, so a
            // quick reply doesn't mean it has digested this command yet)
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            return true;
        }

        void NoteReply(const uint8_t* resp, int n)
        {
            {
                char hex[64] = {};
                int len = 0;
                for (int i = 0; i < std::min(n, 12) && len < 60; i++)
                    len += snprintf(hex + len, sizeof(hex) - len, "%02X ", resp[i]);
                diag_last_reply = std::string(hex) + "(" + std::to_string(n) + " bytes)";
                diag_replies++;
                if (diag_replies_logged < 12) {
                    diag_replies_logged++;
                    Say("Lian Li: LCD diag: reply %s", diag_last_reply.c_str());
                }
            }
            pictures_unanswered = 0;
            if (n >= 2 && resp[0] == 0x65)
                last_picture_reply.assign(resp, resp + n);
            // A run of answered pictures: the panel is well again, so a later wedge starts the
            // recovery from the beginning
            if (n >= 2 && resp[0] == 0x65 && resp[1] == 0xC8 && ++pictures_answered_in_row >= 30 && recovery_step) {
                Say("Lian Li: the LCD has answered %u pictures in a row again", pictures_answered_in_row);
                recovery_step = 0;
            }
            // cmd, C8 on success, ..., [8] queued frames (for picture and QueryBlock replies)
            if (n >= 9 && (resp[0] == 0x65 || resp[0] == 0x7A) && resp[1] == 0xC8) {
                int queued = resp[8];
                if (queued != screen_buffered && (queued >= 3 || screen_buffered >= 3))
                    Say("Lian Li: LCD has %d frames queued", queued);
                screen_buffered = queued;
            }
        }

        /// A panel that stalls, stops answering or reads out of step, one step further each time
        /// (the steps start over once it has answered a run of pictures again):
        /// 1. clear the halt and feed it filler: a picture it is still waiting on (its header
        ///    promises a length) completes, and the zeros after it are no command (commands end in
        ///    A1 1A), so the next real command is read in step again;
        /// 2. a USB reset of the panel (at most once an hour);
        /// 3. nothing more: it needs its cable or power replugged. Said once.
        void RecoverScreen(uint64_t now)
        {
            screen_initialized = false;
            // Its state is in doubt now: set it up afresh once it takes commands again
            screen_init_where.clear();
            SaveLcdSession();
            pictures_answered_in_row = 0;
            if (recovery_step == 0) {
                recovery_step = 1;
                Say("Lian Li: LCD stopped answering or is out of step; feeding it filler to bring it back in step");
                screen.ClearHalt();
                std::vector<uint8_t> zeros(16384, 0);
                size_t fed = 0;
                for (int i = 0; i < 40 && !im.quitting; i++) { // up to 640 KB, more than any picture we send
                    if (!screen.Write(zeros.data(), static_cast<int>(zeros.size()), 300))
                        break;
                    fed += zeros.size();
                }
                uint8_t resp[512];
                while (screen.Read(resp, sizeof(resp), 100) > 0) {
                }
                Say("Lian Li: LCD took %zu KB of filler", fed / 1024);
                if (fed > 0)
                    return;
                // It takes nothing at all: straight on to the reset
            }
            if (recovery_step == 1) {
                recovery_step = 2;
                if (now < next_screen_reset) {
                    Say("Lian Li: LCD still stuck; it was reset less than an hour ago, so not again");
                } else {
                    next_screen_reset = now + 60 * 60 * 1000;
                    bool ok = screen.Reset();
                    Say("Lian Li: LCD still stuck; USB reset of the panel: %s", ok ? "done" : screen.error.c_str());
                }
                return;
            }
            if (recovery_step == 2) {
                recovery_step = 3;
                Say("Lian Li: the LCD is still stuck after filler and a USB reset; it needs its USB cable (or its "
                    "power) unplugged and plugged in again. Lightswitch keeps sending it pictures but tries nothing more "
                    "until it answers again.");
            }
        }

        /// Ease off a panel that has just failed: one picture every few seconds for a while
        void Strained(uint64_t now)
        {
            if (now >= strain_until)
                Say("Lian Li: the LCD failed; one picture every %llu s for the next %llu minutes",
                    static_cast<unsigned long long>(strained_picture_ms / 1000),
                    static_cast<unsigned long long>(strain_ms / 60000));
            strain_until = now + strain_ms;
        }

        /// An LCD command failed: close the panel and open it again in a moment (after the second
        /// failure in a row, or at once when it is out of step, try to unblock it first; from the
        /// fifth, once a minute)
        void LcdFailed(uint64_t now)
        {
            lcd_failures++;
            if (std::exchange(screen_out_of_step, false) || lcd_failures == 2 || picture_failures == 2)
                RecoverScreen(now);
            if (lcd_failures == 5)
                Say("Lian Li: the LCD keeps failing; trying once a minute now (a replug of its USB cable is the "
                    "sure fix)");
            screen.Close();
            in_use = false;
            Strained(now);
            std::erase_if(recent_lcd_failures, [&](uint64_t t) { return now - t > 120000; });
            recent_lcd_failures.push_back(now);
            // Once the recovery has run out of steps (it needs a replug), once a minute: reopening
            // every few seconds only fed a stalled panel more data
            next_screen_open = now + (lcd_failures >= 5 || recovery_step >= 3 ? 60000 : 3000);
            // Failing again soon after coming back: a panel that crashed and rebooted, reopened at
            // once and fed again, crashed sooner each time until it stayed dead. Give it a rest.
            if (recent_lcd_failures.size() >= 2 && next_screen_open < now + 30000) {
                next_screen_open = now + 30000;
                Say("Lian Li: the LCD failed %zu times in two minutes; leaving it alone for 30 s",
                    recent_lcd_failures.size());
            }
            // Whatever it showed is in doubt: send the picture and the brightness again once it
            // is open (and keep trying to open it even when nothing new is wanted)
            picture_sent.reset();
            screen_sent.reset();
            screen_shown = -1;
        }

        /// What L-Connect sends after opening the panel: leave video playback, 30 frames a second,
        /// no clock overlay
        bool InitScreen()
        {
            if (!ScreenCommand(0x7B, nullptr, 0))
                return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            uint8_t fps = 30;
            if (!ScreenCommand(0x0F, &fps, 1) || !ScreenCommand(0x34, nullptr, 0))
                return false;
            screen_initialized = true;
            screen_init_where = screen.Where();
            SaveLcdSession();
            Say("Lian Li: LCD set up (connection %s)", screen_init_where.c_str());
            return true;
        }

        /* What a restarted Lightswitch needs to carry on with the panel as the last one left it: which
         * connection was set up, and the timestamp base (the panel's command timestamps then keep
         * counting up instead of starting from 0 again). Kept for this Windows session only. */
        static std::wstring LocalAppData()
        {
            wchar_t buf[MAX_PATH];
            DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
            if (!n || n >= MAX_PATH)
                return {};
            return buf;
        }
        std::wstring LcdSessionName() const // under LocalAppData()
        {
            return index == 0 ? L"Lightswitch\\lcd-session.txt" : L"Lightswitch\\lcd-session-" + std::to_wstring(index + 1) + L".txt";
        }
        std::wstring LcdSessionFile() const
        {
            std::wstring base = LocalAppData();
            return base.empty() ? base : base + L"\\" + LcdSessionName();
        }
        static long long BootTime() { return static_cast<long long>(time(nullptr)) - static_cast<long long>(GetTickCount64() / 1000); }

        void SaveLcdSession()
        {
            // (Opened so that a link planted in the folder can't redirect the write)
            if (FILE* f = hdrlog::OpenUserFile(LocalAppData(), LcdSessionName(), true)) {
                fprintf(f, "%lld %llu %s\n", BootTime(), static_cast<unsigned long long>(screen_session_start),
                        screen_init_where.empty() ? "-" : screen_init_where.c_str());
                fclose(f);
            }
        }

        void LoadLcdSession()
        {
            std::wstring path = LcdSessionFile();
            FILE* f = path.empty() ? nullptr : _wfopen(path.c_str(), L"r");
            if (!f)
                return;
            long long boot = 0;
            unsigned long long start = 0;
            char where[128] = {};
            int got = fscanf(f, "%lld %llu %127s", &boot, &start, where);
            fclose(f);
            if (got != 3 || std::llabs(boot - BootTime()) > 10 || start > NowMs())
                return; // another Windows session (or nothing useful)
            screen_session_start = std::min<uint64_t>(screen_session_start, start);
            if (strcmp(where, "-") != 0)
                screen_init_where = where;
            Say("Lian Li: carrying on the LCD session of an earlier Lightswitch (timestamps from %llu ms, set-up connection %s)",
                static_cast<unsigned long long>(NowMs() - screen_session_start), where);
        }

        /* The panel's brightness command takes 0 to 100, but what the eye sees is not even over
         * that range: most of the change is in the low numbers, and above about 50 it hardly gets
         * brighter (with the plain numbers the slider's upper half did nothing). The slider's
         * percentage goes through the same kind of table the open-source lian-li-linux driver
         * uses for this family's firmware, with the last few percent reaching the panel's full
         * 100 in case a panel has more to give there. */
        static uint8_t PanelBrightness(int percent)
        {
            static constexpr int anchors[][2] = { { 0, 0 }, { 25, 10 }, { 50, 30 }, { 75, 40 }, { 95, 50 }, { 100, 100 } };
            percent = std::clamp(percent, 0, 100);
            for (size_t i = 1; i < std::size(anchors); i++) {
                if (percent <= anchors[i][0]) {
                    int x0 = anchors[i - 1][0], y0 = anchors[i - 1][1], x1 = anchors[i][0], y1 = anchors[i][1];
                    return static_cast<uint8_t>(y0 + (y1 - y0) * (percent - x0) / (x1 - x0));
                }
            }
            return 100;
        }

        void Run()
        {
            SetThreadDescription(GetCurrentThread(), L"Lightswitch Lian Li LCD");
            LoadLcdSession(); // this thread's own state, before anything goes to the panel
            std::unique_lock lock(im.mutex);
            Signals ask = std::exchange(sig, Signals {});
            while (!im.quit) {
                bool is_enabled = im.enabled.lcd[index];
                auto brightness = im.wanted_screen_brightness[index];
                auto picture = im.wanted_picture;
                uint64_t wanted_at = im.picture_wanted_at;
                lock.unlock();
                unsigned wait_ms = 1000;
                if (!is_enabled || ask.reconnect) {
                    // Switched off: the backlight too (the panel would go on showing its last picture)
                    if (!is_enabled && screen.IsOpen() && screen_sent && *screen_sent > 0) {
                        uint8_t zero = 0;
                        if (ScreenCommand(0x0E, &zero, 1, nullptr, 500))
                            Say("Lian Li: LCD backlight off (switched off)");
                    }
                    Close();
                    next_screen_open = 0;
                }
                if (is_enabled) {
                    if (ask.check)
                        lcd_last_ok = 0; // a heartbeat now: a panel that went away fails it and is reopened
                    // Waiting for a replug and a USB device came or went: maybe that was it, open it now
                    if (ask.check && recovery_step >= 3) {
                        Close();
                        next_screen_open = 0;
                    }
                    wait_ms = Service(brightness, picture, wanted_at);
                }
                lock.lock();
                ask = im.Wait(lock, sig, is_enabled ? wait_ms : INFINITE);
            }
            lock.unlock();
            screen.Close();
            in_use = false;
            fitter.Release(); // (on the thread that used it)
        }

        void Close()
        {
            screen.Close();
            in_use = false;
            screen_sent.reset();
            screen_shown = -1;
            picture_sent.reset();
            screen_initialized = false;
        }

        /// One pass over the LCD (opened only when there is something for it). Returns how long
        /// the thread may sleep when nothing new is asked of it.
        unsigned Service(const std::optional<int>& brightness, const std::shared_ptr<const std::vector<uint8_t>>& picture,
                         uint64_t wanted_at)
        {
            uint64_t now = NowMs();
            unsigned wait_ms = 250;
            bool brightness_due = brightness && brightness != screen_sent;
            bool held = im.pictures_held;
            bool picture_due = picture && picture != picture_sent && now >= screen_hold_until && !held;
            // A strained panel gets one picture every few seconds (the newest; the ones between are skipped)
            uint64_t paced_until = 0;
            // (the user's own change goes out at once, half a second after the last picture at the earliest)
            bool at_once = picture_at_once && (!last_picture_at || now - last_picture_at >= 500);
            if (picture_due && !at_once && now < strain_until && last_picture_at && now - last_picture_at < strained_picture_ms) {
                picture_due = false;
                paced_until = last_picture_at + strained_picture_ms;
            }
            if (picture && picture != picture_sent && screen_buffered >= 3 && now >= screen_hold_until) {
                // Let the panel catch up before queueing more
                screen_hold_until = now + 250;
                picture_due = false;
                screen_buffered = 0; // learn the real count from the next reply
            }
            if (picture && picture != picture_sent && !picture_due && !held) {
                uint64_t until = std::max(screen_hold_until, paced_until);
                wait_ms = static_cast<unsigned>(std::clamp<uint64_t>(until > now ? until - now : 1, 1, 1000));
            }
            if (brightness_due || picture_due) {
                if (!screen.IsOpen() && now >= next_screen_open) {
                    if (!im.OpenScreenPart(screen, *this, 0x1CBE, product)) {
                        next_screen_open = now + 3000;
                        bool not_found = screen.error.find("NOT_FOUND") != std::string::npos;
                        if (screen.error != last_screen_error) {
                            Say("Lian Li: Universal Screen LCD not opened: %s", screen.error.c_str());
                            if (not_found)
                                LogWindowsUsbStatus(index < screen_count ? screen_lcd_hardware_id : vision_hardware_id, "Universal Screen LCD");
                        }
                        last_screen_error = screen.error;
                        if (not_found)
                            im.MaybeRecoverScreenUsb(now, index);
                    } else {
                        std::string where = screen.Where();
                        // The same connection it was set up on: still set up, no init commands again
                        screen_initialized = !where.empty() && where == screen_init_where;
                        Say("Lian Li: Universal Screen LCD opened (connection %s%s)", where.c_str(),
                            screen_initialized ? ", set up already" : "");
                        im.ScreenUsbBack(index);
                        diag_replies_logged = std::min(diag_replies_logged, 9u); // a few replies of the reopened panel
                        last_screen_error.clear();
                        announce_picture = true;
                        picture_sent.reset(); // a reopened panel may have lost it
                        picture_due = picture != nullptr && !held;
                        lcd_last_ok = now;
                    }
                }
                if (screen.IsOpen()) {
                    bool ok = true;
                    if (brightness_due) {
                        uint8_t value = PanelBrightness(*brightness);
                        ok = ScreenCommand(0x0E, &value, 1, nullptr, 500);
                        if (ok) {
                            Say("Lian Li: LCD brightness %d sent (panel value %d)", *brightness, value);
                            screen_sent = brightness;
                            screen_shown = *brightness;
                            lcd_failures = 0;
                            lcd_last_ok = now;
                        } else {
                            Say("Lian Li: LCD brightness command failed: %s", screen.error.c_str());
                        }
                    }
                    if (ok && picture_due) {
                        /* Marked under way before the hold is read again: either this sees the hold, or
                         * the thread that set it sees the write under way and waits for its end */
                        picture_in_flight = true;
                        bool sending = !im.pictures_held;
                        auto fitted = width == picture_width ? picture : fitter.Fit(picture, width);
                        if (!fitted) {
                            // (left out: the panel keeps what it shows)
                            sending = false;
                            picture_sent = picture;
                            if (!std::exchange(unfit_logged, true))
                                Say("Lian Li: a picture could not be made %u wide for the LCD", width);
                        }
                        if (sending && !screen_initialized)
                            ok = InitScreen();
                        if (sending && ok) {
                            uint32_t size = static_cast<uint32_t>(fitted->size());
                            uint8_t size_be[4] = { uint8_t(size >> 24), uint8_t(size >> 16), uint8_t(size >> 8), uint8_t(size) };
                            ok = ScreenCommand(0x65, size_be, 4, fitted.get());
                        }
                        picture_in_flight = false;
                        if (sending && ok) {
                            picture_sent = picture;
                            last_picture_at = now;
                            picture_at_once = false;
                            picture_failures = 0;
                            lcd_failures = 0;
                            lcd_last_ok = now;
                            unsigned count;
                            {
                                std::lock_guard lock(im.mutex);
                                count = pictures_sent++;
                            }
                            uint64_t done = NowMs();
                            uint64_t took = done - wanted_at;
                            if (std::exchange(announce_picture, false)) {
                                if (count == 0)
                                    Say("Lian Li: first picture sent to the LCD (%zu bytes, %llu ms after it was asked for)",
                                        picture->size(), static_cast<unsigned long long>(took));
                                else
                                    Say("Lian Li: picture sent to the reopened LCD (%zu bytes)", picture->size());
                            } else if (took >= 500 && done - last_late_log >= 60000) {
                                // Late pictures are what "it didn't change" looks like: say so, once a minute at most
                                last_late_log = done;
                                Say("Lian Li: a picture reached the LCD %llu ms after it was asked for (%zu bytes)",
                                    static_cast<unsigned long long>(took), picture->size());
                            }
                        } else if (sending) {
                            picture_failures++;
                            if (picture_failures <= 3 || picture_failures % 100 == 0)
                                Say("Lian Li: LCD picture failed (%zu bytes): %s", picture->size(), screen.error.c_str());
                            if (picture_failures == 5)
                                Say("Lian Li: the LCD stopped taking pictures; trying once a minute now (if its USB writes "
                                    "time out it needs its USB cable replugged)");
                        }
                    }
                    if (!ok)
                        LcdFailed(now);
                }
            } else if (screen.IsOpen() && screen_sent && now - lcd_last_ok >= 30000) {
                // Nothing to show for a while (a still picture): a heartbeat, so a panel that
                // dropped off the bus is noticed and reopened instead of staying stale until the
                // next change. Re-sending the brightness changes nothing visible.
                uint8_t value = PanelBrightness(*screen_sent);
                if (ScreenCommand(0x0E, &value, 1, nullptr, 500)) {
                    lcd_failures = 0;
                    lcd_last_ok = now;
                } else {
                    Say("Lian Li: LCD heartbeat failed: %s", screen.error.c_str());
                    LcdFailed(now);
                }
            }
            return wait_ms;
        }
    };

    /// Starts the threads of what is switched on and there, those that don't run yet (mutex held)
    void StartWanted();
};

void Manager::Impl::AskFor(const std::string& id)
{
    if (id == "ring" || id == "ring2") {
        if (auto& r = rings[id == "ring2"])
            Ask(*r);
        return;
    }
    for (auto& r : receivers)
        if (r)
            Ask(*r);
}

bool Manager::Impl::Spare(const Receiver& receiver) const
{
    unsigned open = 0;
    for (const auto& r : receivers)
        open += r && r->in_use;
    return !receiver.in_use && (receiver.index >= receivers_there ? receiver.index > 0 : open >= receivers_there);
}

void Manager::Impl::ForEach(const std::function<void(Unit&)>& f)
{
    for (auto& u : receivers)
        if (u)
            f(*u);
    for (auto& u : rings)
        if (u)
            f(*u);
    for (auto& u : lcds)
        if (u)
            f(*u);
}

bool Manager::Impl::OpenScreenPart(UsbDevice& device, Unit& unit, uint16_t vid, uint16_t pid)
{
    std::lock_guard one_at_a_time(open_mutex);
    if (unit.index >= screen_count) {
        unit.in_use = device.Open(ctx, vid, pid);
        return unit.in_use;
    }
    std::vector<bool> used;
    bool alone = unit.index == 0;
    {
        std::lock_guard lock(mutex);
        alone &= screens_there <= 1;
        for (unsigned i = 0; i < screen_count; i++) {
            used.push_back((rings[i] && rings[i]->in_use) || (lcds[i] && lcds[i]->in_use));
            alone &= i == unit.index || !used.back();
        }
    }
    if (alone) {
        unit.in_use = device.Open(ctx, vid, pid);
        if (unit.in_use)
            screen_places.Set(0, HubOf(device.Path()));
        return unit.in_use;
    }
    std::vector<OnBus> parts = ListOnBus(ctx, { { 0x0416, 0x8050 }, { 0x1CBE, 0xA088 } });
    std::vector<std::string> hubs;
    std::string path;
    for (const auto& p : parts)
        if (std::find(hubs.begin(), hubs.end(), HubOf(p.path)) == hubs.end())
            hubs.push_back(HubOf(p.path));
    screen_places.Assign(hubs, used);
    for (const auto& p : parts)
        if (p.vid == vid && p.pid == pid && HubOf(p.path) == screen_places.At(unit.index))
            path = p.path;
    unit.in_use = device.Open(ctx, vid, pid, path.empty() ? "none" : path.c_str());
    return unit.in_use;
}

/* libusb-1.0.dll is delay-loaded: it is loaded here, by its full path in the program's own
 * folder (never through Windows' search for it), before any libusb call. Without it the program
 * runs on, and the Lian Li devices are "USB unavailable": every libusb call comes after
 * libusb_init, on the threads that start only once it worked. */
static bool LoadLibusb()
{
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return false;
    std::wstring dll(exe, n);
    dll = dll.substr(0, dll.find_last_of(L'\\') + 1) + L"libusb-1.0.dll";
    if (LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32))
        return true;
    hdrlog::Write("Lian Li: libusb-1.0.dll can't be loaded from the program's folder (error %lu); no Lian Li devices",
                  GetLastError());
    return false;
}

void Manager::Impl::StartWanted()
{
    auto start = [this](auto& slot, unsigned index, const char* tag) {
        using Unit = std::remove_reference_t<decltype(*slot)>;
        if (slot || quit || usb_failed)
            return;
        // libusb is loaded when the first device is switched on
        if (!std::exchange(usb_tried, true) && (!LoadLibusb() || libusb_init(&ctx) != LIBUSB_SUCCESS)) {
            ctx = nullptr;
            usb_failed = true;
            return;
        }
        slot = std::make_unique<Unit>(*this, index);
        slot->tag = tag;
        slot->thread = std::thread([unit = slot.get()] { unit->Run(); });
    };
    for (unsigned i = 0; i < max_receivers; i++)
        if (enabled.dongle && (i == 0 || i < receivers_there)) {
            static constexpr const char* tags[max_receivers] = { "", "receiver 2", "receiver 3", "receiver 4" };
            start(receivers[i], i, tags[i]);
        }
    for (unsigned i = 0; i < screen_count; i++)
        if (enabled.ring[i])
            start(rings[i], i, i ? "screen 2" : "");
    for (unsigned i = 0; i < lcd_count; i++)
        if (enabled.lcd[i])
            start(lcds[i], i, i == 0 ? "" : i < screen_count ? "screen 2" : "Vision 9.2");
}

Manager::Manager(bool enabled) : impl(std::make_unique<Impl>())
{
    if (enabled)
        SetEnabled(true);
}

Manager::~Manager()
{
    impl->quitting = true;
    {
        std::lock_guard lock(impl->mutex);
        impl->quit = true;
    }
    impl->cond.notify_all();
    impl->ForEach([](Impl::Unit& u) { u.thread.join(); });
    if (impl->ctx)
        libusb_exit(impl->ctx);
}

std::vector<DeviceInfo> Manager::GetDevices() const
{
    std::lock_guard lock(impl->mutex);
    std::vector<DeviceInfo> list;
    for (const auto& r : impl->receivers)
        if (r && !impl->Spare(*r))
            list.insert(list.end(), r->published.begin(), r->published.end());
    for (const auto& r : impl->rings) {
        if (!r || !r->in_use)
            continue;
        DeviceInfo info;
        info.id = r->index ? "ring2" : "ring";
        info.kind = DeviceKind::ScreenRing;
        info.model = "Universal Screen ring";
        info.lanes = 1;
        info.leds_per_lane = 60;
        info.wireless = false;
        info.confirmed = true;
        list.push_back(info);
    }
    return list;
}

std::string Manager::GetStatus() const
{
    std::lock_guard lock(impl->mutex);
    if (impl->usb_failed)
        return "USB unavailable";
    if (!impl->enabled.dongle)
        return "Released";
    // With several receivers: the word of the first that is not connected
    std::string status;
    for (const auto& r : impl->receivers)
        if (r && !impl->Spare(*r) && (status.empty() || status == "Connected"))
            status = r->status;
    return status.empty() ? "Starting" : status;
}

bool Manager::HasScreen() const
{
    std::lock_guard lock(impl->mutex);
    bool any = false;
    for (const auto& r : impl->rings)
        any |= r && r->in_use;
    for (const auto& l : impl->lcds)
        any |= l && l->in_use;
    return any;
}

void Manager::SetContent(const std::string& id, Content content)
{
    {
        std::lock_guard lock(impl->mutex);
        auto& slot = impl->wanted[id];
        if (slot == content && !impl->dark_once.count(id))
            return;
        impl->dark_once.erase(id);
        slot = std::move(content);
        impl->AskFor(id);
    }
    impl->cond.notify_all();
}

void Manager::ClearContent(const std::string& id)
{
    std::lock_guard lock(impl->mutex);
    impl->wanted.erase(id);
}

void Manager::Darken(const std::string& id)
{
    {
        std::lock_guard lock(impl->mutex);
        auto it = impl->wanted.find(id);
        if (it == impl->wanted.end() || impl->dark_once.count(id))
            return; // never sent anything, or its black frame is on the way already
        unsigned leds = 0;
        for (const auto& r : impl->receivers)
            if (r)
                for (const auto& d : r->published)
                    if (d.id == id)
                        leds = d.LedCount();
        if (leds == 0) {
            impl->wanted.erase(it);
            return;
        }
        Content black;
        black.frames.emplace_back(size_t(leds) * 3, uint8_t(0));
        it->second = std::move(black);
        impl->dark_once.insert(id);
        impl->AskFor(id);
    }
    impl->cond.notify_all();
}

void Manager::SetScreenBrightness(int percent, unsigned lcd)
{
    {
        std::lock_guard lock(impl->mutex);
        if (lcd >= lcd_count)
            return;
        impl->wanted_screen_brightness[lcd] = std::clamp(percent, 0, 100);
        if (impl->lcds[lcd])
            Impl::Ask(*impl->lcds[lcd]);
    }
    impl->cond.notify_all();
}

void Manager::SetScreenPicture(std::shared_ptr<const std::vector<uint8_t>> jpeg, bool at_once)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->wanted_picture == jpeg)
            return;
        impl->wanted_picture = std::move(jpeg);
        impl->picture_wanted_at = NowMs();
        for (auto& l : impl->lcds)
            if (l) {
                if (at_once)
                    l->picture_at_once = true;
                Impl::Ask(*l);
            }
    }
    impl->cond.notify_all();
}

unsigned Manager::ScreenPicturesSent() const
{
    std::lock_guard lock(impl->mutex);
    unsigned sent = 0;
    for (const auto& l : impl->lcds)
        if (l)
            sent += l->pictures_sent;
    return sent;
}

int Manager::ShownScreenBrightness() const
{
    std::lock_guard lock(impl->mutex);
    int shown = -1;
    for (const auto& l : impl->lcds) {
        // (one that is switched on and not open has nothing to answer for next to one that is)
        if (!l || !impl->enabled.lcd[l->index] || (!l->in_use && shown >= 0))
            continue;
        int level = l->screen_shown;
        if (shown < 0 || level != 0)
            shown = level;
        if (l->in_use && level != 0)
            return level;
    }
    return shown;
}

void Manager::HoldScreenPictures()
{
    impl->pictures_held = true;
}

bool Manager::ScreenPictureInFlight() const
{
    std::lock_guard lock(impl->mutex);
    return std::any_of(impl->lcds.begin(), impl->lcds.end(), [](const auto& l) { return l && l->picture_in_flight; });
}

void Manager::SetEnabled(bool enabled)
{
    SetEnabled(enabled, enabled, enabled);
}

void Manager::SetEnabled(bool dongle, bool ring, bool lcd)
{
    Parts parts;
    parts.dongle = dongle;
    parts.ring[0] = ring;
    parts.lcd[0] = lcd;
    SetEnabled(parts);
}

void Manager::SetEnabled(const Parts& parts)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->enabled == parts)
            return;
        impl->enabled = parts;
        impl->StartWanted();
        impl->ForEach([](Impl::Unit& u) { Impl::Ask(u); });
    }
    impl->cond.notify_all();
}

void Manager::Expect(const Presence& presence)
{
    unsigned receivers = std::clamp(presence.receivers, 1u, max_receivers), screens = std::clamp(presence.screens, 1u, screen_count);
    {
        std::lock_guard lock(impl->mutex);
        if (impl->receivers_there == receivers && impl->screens_there == screens)
            return;
        if (impl->receivers_there != receivers)
            hdrlog::Write("Lian Li: %u wireless receiver%s on this PC", receivers, receivers == 1 ? "" : "s");
        impl->receivers_there = receivers;
        impl->screens_there = screens;
        impl->StartWanted();
        // (one that waited for a device that wasn't there looks now)
        impl->ForEach([](Impl::Unit& u) { Impl::Ask(u, false, true); });
    }
    impl->cond.notify_all();
}

Presence Detect()
{
    /* Windows' own list of present USB devices, by hardware id: nothing is opened. The dongle
     * pair has two ids per chip maker (Nuvoton 0416, WCH 1A86). */
    Presence p;
    UsbCount count;
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
        return p;
    SP_DEVINFO_DATA dev = { sizeof(dev) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); i++) {
        wchar_t id[MAX_DEVICE_ID_LEN] = {};
        if (CM_Get_Device_IDW(dev.DevInst, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS)
            continue;
        for (auto& c : id)
            c = towupper(c);
        count.Add(id);
    }
    p = count.Seen();
    SetupDiDestroyDeviceInfoList(set);
    // A ring without the LCD of the same screen: has Windows seen that LCD before?
    if (count.rings > count.lcds) {
        set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES);
        if (set != INVALID_HANDLE_VALUE) {
            for (DWORD i = 0; !p.lcd_dropped && SetupDiEnumDeviceInfo(set, i, &dev); i++) {
                wchar_t id[MAX_DEVICE_ID_LEN] = {};
                ULONG status = 0, problem = 0;
                if (SetupDiGetDeviceInstanceIdW(set, &dev, id, MAX_DEVICE_ID_LEN, nullptr)
                    && UpperW(id).find(screen_lcd_hardware_id) != std::wstring::npos)
                    // (with two screens the other one's LCD is there)
                    p.lcd_dropped = count.lcds == 0 || CM_Get_DevNode_Status(&status, &problem, dev.DevInst, 0) != CR_SUCCESS;
            }
            SetupDiDestroyDeviceInfoList(set);
        }
    }
    return p;
}

std::wstring ScreenHubInstanceId()
{
    /* Windows keeps the ring's and the LCD's entries when they are gone, and with them the hub
     * they were on. The hub has to be the screen's own kind and running: a screen that was
     * moved to another port has old entries under hubs that are no longer there. */
    std::wstring found;
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return found;
    std::map<std::wstring, DEVINST> running;
    std::set<std::wstring> parents;
    SP_DEVINFO_DATA info = { sizeof(info) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); i++) {
        wchar_t id[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(set, &info, id, 512, nullptr))
            continue;
        std::wstring upper = UpperW(id);
        ULONG status = 0, problem = 0;
        if (upper.find(screen_hardware_ids[0]) != std::wstring::npos) {
            if (CM_Get_DevNode_Status(&status, &problem, info.DevInst, 0) == CR_SUCCESS && (status & DN_STARTED))
                running[upper] = info.DevInst;
        } else if (upper.find(screen_hardware_ids[1]) != std::wstring::npos || upper.find(screen_hardware_ids[2]) != std::wstring::npos) {
            parents.insert(UsbParentId(set, info));
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    /* A hub without a serial number is named by its place, so a wireless receiver plugged in where
     * the screen once was takes the screen's old hub id: only a hub with nothing on it but parts of
     * the screen (or devices Windows could not set up) is taken, and one with the LCD or the ring
     * on it now before one that is empty. A hub whose ports cannot be read is not taken. */
    unsigned found_parts = 0; // parts of a screen on it now
    for (const auto& p : parents) {
        auto hub = running.find(p);
        if (hub == running.end())
            continue;
        std::vector<screenmemory::Child> kids;
        if (!screenmemory::Children(hub->second, kids))
            continue;
        bool other = false;
        unsigned parts = 0;
        for (const auto& k : kids) {
            if (screenmemory::IsScreenPart(k.id))
                parts++;
            else if (!screenmemory::IsUnknownDevice(k.id))
                other = true;
        }
        if (other)
            continue;
        // (of two screens the one with a part missing: it is the one a restart is for)
        if (parts && (!found_parts || parts < found_parts)) {
            found = p;
            found_parts = parts;
        } else if (found.empty()) {
            found = p;
        }
    }
    /* Windows lists neither part (their entries were deleted, as Device Manager's "uninstall"
     * does): the hub on the port where the sensor helper last saw the screen's hub, when it has the
     * screen's hub's ids, runs and has nothing else on it (the wireless receiver's hub has its own
     * devices on it) */
    screenmemory::Memory m;
    if (parents.empty() && screenmemory::Read(m)) {
        screenmemory::OnPort on = screenmemory::LookAt(m);
        if (on.what == screenmemory::OnPort::What::ScreenKindHub && on.running && on.other.empty() && !on.unreadable)
            found = UpperW(on.id);
    }
    return found;
}

/// What Windows' name for a device it could not set up says went wrong
static const char* UnknownDeviceWhat(const std::wstring& id)
{
    std::wstring upper = UpperW(id);
    return upper.find(L"VID_0000&PID_0001") != std::wstring::npos ? "port reset failed"
        : upper.find(L"VID_0000&PID_0002") != std::wstring::npos  ? "device descriptor request failed"
        : upper.find(L"VID_0000&PID_0003") != std::wstring::npos  ? "configuration descriptor request failed"
        : upper.find(L"VID_0000&PID_0004") != std::wstring::npos  ? "set address failed"
                                                                   : "it failed";
}

/// Windows lists no part of the screen (their entries were deleted, as Device Manager's
/// "uninstall" does): what is on the port where the sensor helper last saw its hub, in a sentence
/// for the log that says so. Empty when the helper remembers no such port.
static std::string DescribeRememberedPort(const char* replug)
{
    screenmemory::Memory m;
    if (!screenmemory::Read(m))
        return {};
    screenmemory::OnPort on = screenmemory::LookAt(m);
    std::string where = "port " + std::to_string(m.port) + (screenmemory::IsRootHub(m.hub) ? " of its USB controller" : " of a USB hub");
    const std::string last = ", where its USB hub was last seen (Windows no longer lists the screen itself)";
    using What = screenmemory::OnPort::What;
    switch (on.what) {
    case What::Nothing:
        return "nothing is on " + where + last + ": unplugged, or without power";
    case What::Unknown:
        if (on.failed)
            return "on " + where + last + ", Windows lists an unknown USB device with problem code " + std::to_string(on.problem) + " ("
                + UnknownDeviceWhat(on.id) + "): the screen's hub does not answer; " + replug;
        break;
    case What::ScreenKindHub:
        if (!on.other.empty())
            return "another device is on " + where + last + ": the screen was moved to another port, or unplugged";
        if (on.running)
            return "its USB hub is up on " + where + last
                + ", but neither its LCD nor its LED ring came up on it: the screen itself did not start; " + replug;
        if (on.failed)
            return "on " + where + last + ", Windows lists a USB hub of the screen's kind with problem code " + std::to_string(on.problem)
                + ": the screen's hub does not answer; " + replug;
        break;
    case What::Other:
        if (on.running)
            return "another device works on " + where + last + ": the screen was moved to another port, or unplugged";
        break;
    default:
        break;
    }
    return std::string("Windows no longer lists the screen, and nothing on the port where its USB hub was last seen can be told "
                       "apart; ") + replug;
}

std::string DescribeMissingScreen(bool helper_resetting)
{
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return {};
    struct Entry
    {
        std::wstring id, parent, location;
        bool present = false, started = false, failed = false;
        ULONG problem = 0;
    };
    std::vector<Entry> entries;
    SP_DEVINFO_DATA info = { sizeof(info) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); i++) {
        wchar_t id[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(set, &info, id, 512, nullptr))
            continue;
        Entry e;
        e.id = UpperW(id);
        ULONG status = 0;
        CONFIGRET cr = CM_Get_DevNode_Status(&status, &e.problem, info.DevInst, 0);
        e.present = cr == CR_SUCCESS && (status & (DN_DRIVER_LOADED | DN_STARTED | DN_HAS_PROBLEM));
        e.started = e.present && (status & DN_STARTED);
        e.failed = e.present && (status & DN_HAS_PROBLEM);
        bool screen_part = e.id.find(screen_hardware_ids[1]) != std::wstring::npos || e.id.find(screen_hardware_ids[2]) != std::wstring::npos;
        if (screen_part)
            e.parent = UsbParentId(set, info);
        wchar_t where[256] = {};
        if (SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_LOCATION_INFORMATION, nullptr, reinterpret_cast<BYTE*>(where),
                                              sizeof(where) - sizeof(wchar_t), nullptr))
            e.location = where;
        entries.push_back(std::move(e));
    }
    SetupDiDestroyDeviceInfoList(set);
    auto find = [&](const std::wstring& id) -> const Entry* {
        for (const auto& e : entries)
            if (e.id == id)
                return &e;
        return nullptr;
    };
    // "Port_#0008.Hub_#0002" -> "port 8 of USB hub 2"
    auto port_text = [](const std::wstring& location) {
        unsigned port = 0, hub = 0;
        if (swscanf(location.c_str(), L"Port_#%u.Hub_#%u", &port, &hub) != 2)
            return std::string("its USB port");
        return "port " + std::to_string(port) + " of USB hub " + std::to_string(hub);
    };
    // The hubs its LCD and ring were last on: one that is up first, else the first one
    const Entry* hub = nullptr;
    bool seen = false;
    for (const auto& e : entries) {
        if (e.parent.empty())
            continue;
        seen = true;
        const Entry* h = find(e.parent);
        if (h && (!hub || (h->started && !hub->started)))
            hub = h;
    }
    const char* const replug = helper_resetting
        ? "the sensor helper is resetting its USB port"
        : "it needs its USB cable, or its power, unplugged and plugged in again (a restart of Windows keeps the power on)";
    if (!seen)
        return DescribeRememberedPort(replug);
    if (!hub)
        return std::string("Windows no longer knows the hub it was on; ") + replug;
    if (hub->started)
        return "its USB hub is up on " + port_text(hub->location)
            + ", but neither its LCD nor its LED ring came up on it: the screen itself did not start; " + replug;
    // The hub is gone: is something failed on the port it was on?
    std::wstring port = UsbPortSuffix(hub->id);
    for (const auto& e : entries) {
        if (!e.failed || port.empty() || UsbPortSuffix(e.id) != port || e.id == hub->id)
            continue;
        return "on " + port_text(e.location.empty() ? hub->location : e.location)
            + ", where its USB hub was, Windows lists an unknown USB device with problem code " + std::to_string(e.problem) + " ("
            + UnknownDeviceWhat(e.id) + "): the screen's hub does not answer; " + replug;
    }
    return "nothing is on " + port_text(hub->location) + ", where its USB hub was: unplugged, or without power";
}

void Manager::Reconnect()
{
    hdrlog::Write("Lian Li: closing the USB devices to open them again");
    {
        std::lock_guard lock(impl->mutex);
        impl->ForEach([](Impl::Unit& u) { Impl::Ask(u, true); });
    }
    impl->cond.notify_all();
}

void Manager::Check()
{
    {
        std::lock_guard lock(impl->mutex);
        impl->ForEach([](Impl::Unit& u) { Impl::Ask(u, false, true); });
    }
    impl->cond.notify_all();
}

} // namespace lianli
