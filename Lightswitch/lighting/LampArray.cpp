// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "LampArray.hpp"

#include "WinSdk.h"
#include "Environment.hpp"
#include "IdlePace.hpp"
#include "Log.hpp"
#include "RazerDock.hpp"

#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace lamparray {

namespace {

using clock = std::chrono::steady_clock;

// HID Usage Tables, "Lighting And Illumination" page
constexpr USAGE PAGE = 0x59;
enum : USAGE
{
    U_LampArray = 0x01,
    U_LampCount = 0x03,
    U_Kind = 0x07,
    U_MinInterval = 0x08,
    U_LampId = 0x21,
    U_PosX = 0x23,
    U_PosY = 0x24,
    U_RedLevels = 0x28,
    U_GreenLevels = 0x29,
    U_BlueLevels = 0x2A,
    U_IntensityLevels = 0x2B,
    U_InputBinding = 0x2D,
    U_Red = 0x51,
    U_Green = 0x52,
    U_Blue = 0x53,
    U_Intensity = 0x54,
    U_UpdateFlags = 0x55,
    U_IdStart = 0x61,
    U_IdEnd = 0x62,
    U_Autonomous = 0x71,
};
constexpr ULONG FLAG_UPDATE_COMPLETE = 1;

/// One value in a feature report, as the device describes it
struct Field
{
    UCHAR report_id;
    USAGE usage;
    USHORT link;        ///< link collection
    USHORT data_index;  ///< order within the report (HidP_SetData addresses it by this)
    USHORT bits;
    USHORT count;       ///< > 1: a usage value array
};

struct Dev
{
    DeviceInfo info;
    HANDLE handle = INVALID_HANDLE_VALUE;
    PHIDP_PREPARSED_DATA pp = nullptr;
    HIDP_CAPS caps {};
    std::vector<Field> fields; // feature values, sorted by report id then data index
    UCHAR rid_attrs = 0, rid_request = 0, rid_response = 0, rid_multi = 0, rid_range = 0, rid_control = 0;
    std::vector<uint16_t> order; // lamp ids, left to right
    unsigned slots = 0;          // lamps per multi-update report
    unsigned levels[4] = { 255, 255, 255, 255 }; // red, green, blue, intensity level counts
    unsigned min_interval_ms = 33;
    std::vector<uint32_t> wanted, sent;
    clock::time_point retry_after {}, last_send {};
    int failures = 0;
    bool prepared = false; // autonomous mode off, the host drives it
    bool control_due = false; // autonomous mode to be turned off again (see Run's resend)
    bool positions = false; // lamp positions asked for (only once the user switched it on)
    bool logged_send_error = false;

    ~Dev() { Close(); }
    Dev() = default;
    Dev(Dev&& o) noexcept { *this = std::move(o); }
    Dev& operator=(Dev&& o) noexcept
    {
        if (this == &o)
            return *this;
        Close();
        info = std::move(o.info);
        handle = std::exchange(o.handle, INVALID_HANDLE_VALUE);
        pp = std::exchange(o.pp, nullptr);
        caps = o.caps;
        fields = std::move(o.fields);
        rid_attrs = o.rid_attrs, rid_request = o.rid_request, rid_response = o.rid_response;
        rid_multi = o.rid_multi, rid_range = o.rid_range, rid_control = o.rid_control;
        order = std::move(o.order);
        slots = o.slots;
        std::copy(std::begin(o.levels), std::end(o.levels), levels);
        min_interval_ms = o.min_interval_ms;
        wanted = std::move(o.wanted);
        sent = std::move(o.sent);
        retry_after = o.retry_after, last_send = o.last_send;
        failures = o.failures;
        prepared = o.prepared;
        control_due = o.control_due;
        positions = o.positions;
        logged_send_error = o.logged_send_error;
        return *this;
    }
    Dev(const Dev&) = delete;
    Dev& operator=(const Dev&) = delete;

    void Close()
    {
        if (pp)
            HidD_FreePreparsedData(pp);
        pp = nullptr;
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }

    std::vector<const Field*> Fields(UCHAR rid, USAGE usage) const
    {
        std::vector<const Field*> r;
        for (const auto& f : fields)
            if (f.report_id == rid && f.usage == usage)
                r.push_back(&f);
        return r;
    }
    bool Has(UCHAR rid, USAGE usage) const { return !Fields(rid, usage).empty(); }

    /// Set one scalar (the first field with that usage in the report)
    bool Set(std::vector<uint8_t>& buf, USAGE usage, ULONG value) const
    {
        auto f = Fields(buf[0], usage);
        if (f.empty())
            return false;
        return HidP_SetUsageValue(HidP_Feature, PAGE, f[0]->link, usage, value, pp, reinterpret_cast<PCHAR>(buf.data()),
                                  ULONG(buf.size()))
            == HIDP_STATUS_SUCCESS;
    }

    /// Set every field with that usage in the report, in device order (a repeated scalar or
    /// one usage value array), from `values` (missing values stay 0)
    bool SetAll(std::vector<uint8_t>& buf, USAGE usage, const std::vector<ULONG>& values) const
    {
        auto f = Fields(buf[0], usage);
        if (f.empty())
            return false;
        if (f.size() == 1 && f[0]->count > 1) {
            unsigned bytes_each = (f[0]->bits + 7) / 8;
            std::vector<uint8_t> raw(size_t(bytes_each) * f[0]->count, 0);
            for (size_t i = 0; i < values.size() && i < f[0]->count; i++)
                for (unsigned b = 0; b < bytes_each; b++)
                    raw[i * bytes_each + b] = uint8_t(values[i] >> (8 * b));
            return HidP_SetUsageValueArray(HidP_Feature, PAGE, f[0]->link, usage, reinterpret_cast<PCHAR>(raw.data()),
                                           USHORT(raw.size()), pp, reinterpret_cast<PCHAR>(buf.data()), ULONG(buf.size()))
                == HIDP_STATUS_SUCCESS;
        }
        std::vector<HIDP_DATA> data;
        for (size_t i = 0; i < values.size() && i < f.size(); i++) {
            HIDP_DATA d {};
            d.DataIndex = f[i]->data_index;
            d.RawValue = values[i];
            data.push_back(d);
        }
        ULONG n = ULONG(data.size());
        if (n == 0)
            return true;
        return HidP_SetData(HidP_Feature, data.data(), &n, pp, reinterpret_cast<PCHAR>(buf.data()), ULONG(buf.size()))
            == HIDP_STATUS_SUCCESS;
    }

    bool Get(const std::vector<uint8_t>& buf, USAGE usage, ULONG& value) const
    {
        auto f = Fields(buf[0], usage);
        if (f.empty())
            return false;
        return HidP_GetUsageValue(HidP_Feature, PAGE, f[0]->link, usage, &value, pp,
                                  reinterpret_cast<PCHAR>(const_cast<uint8_t*>(buf.data())), ULONG(buf.size()))
            == HIDP_STATUS_SUCCESS;
    }

    std::vector<uint8_t> Report(UCHAR rid) const
    {
        std::vector<uint8_t> buf(caps.FeatureReportByteLength, 0);
        buf[0] = rid;
        return buf;
    }
    bool SetFeature(std::vector<uint8_t>& buf) const
    {
        return HidD_SetFeature(handle, buf.data(), ULONG(buf.size())) != FALSE;
    }
    bool GetFeature(std::vector<uint8_t>& buf) const
    {
        return HidD_GetFeature(handle, buf.data(), ULONG(buf.size())) != FALSE;
    }
};

} // namespace

const wchar_t* KindName(Kind k)
{
    switch (k) {
    case Kind::Keyboard: return L"keyboard";
    case Kind::Mouse: return L"mouse";
    case Kind::GameController: return L"game controller";
    case Kind::Peripheral: return L"peripheral";
    case Kind::Scene: return L"scene";
    case Kind::Notification: return L"notification light";
    case Kind::Chassis: return L"chassis";
    case Kind::Wearable: return L"wearable";
    case Kind::Furniture: return L"furniture";
    case Kind::Art: return L"art";
    default: return L"device";
    }
}

struct Devices::Impl
{
    mutable std::mutex mutex;
    std::condition_variable cond;
    std::map<std::string, Dev> devices; // replaced only by the worker
    bool enabled = false, razer = false, quit = false, dirty = false, rescan = true, poke = false;
    bool logged_none = false;
    std::set<std::string> skipped_logged; // non-peripheral devices already mentioned in the log
    std::set<std::string> allowed;        // switched on by the user; guarded by mutex
    std::set<uint32_t> claimed;           // controllers another driver has; guarded by mutex
    std::set<std::string> claimed_logged;
    /* LampArray collections whose description couldn't be read, and when to try each again: a
     * feature-report read every ten seconds for a device that never answers it is only traffic,
     * and a log line each time filled the log. Tried again after ten minutes, or at once when a
     * device arrives; said once until it can be read. */
    std::map<std::string, clock::time_point> unreadable;
    bool retry_unreadable = false; // guarded by mutex
    /// HID collections whose caps say they are something else (a keyboard, a mouse...): not
    /// opened again by the timed scans, only after a device came or went (worker)
    std::set<std::string> not_lamps;
    std::atomic<unsigned> hand_backs { 0 };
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
    }

    bool Claimed(const Dev& d) const { return claimed.count(uint32_t(d.info.vid) << 16 | d.info.pid) != 0; }

    bool Driven(const Dev& d) const
    {
        return enabled && allowed.count(d.info.id) && (d.info.vid != 0x1532 || razer) && !Claimed(d);
    }

    /// Read the device's report layout, lamp count and kind (reads only); false when it isn't
    /// a usable LampArray
    static bool Describe(Dev& d)
    {
        if (!HidD_GetPreparsedData(d.handle, &d.pp) || HidP_GetCaps(d.pp, &d.caps) != HIDP_STATUS_SUCCESS)
            return false;
        if (d.caps.UsagePage != PAGE || d.caps.Usage != U_LampArray || d.caps.FeatureReportByteLength < 2)
            return false;
        USHORT n = d.caps.NumberFeatureValueCaps;
        if (n == 0)
            return false;
        std::vector<HIDP_VALUE_CAPS> vc(n);
        if (HidP_GetValueCaps(HidP_Feature, vc.data(), &n, d.pp) != HIDP_STATUS_SUCCESS)
            return false;
        for (USHORT i = 0; i < n; i++) {
            const auto& v = vc[i];
            if (v.UsagePage != PAGE)
                continue;
            if (v.IsRange) {
                if (v.Range.UsageMin > v.Range.UsageMax || v.Range.DataIndexMin > v.Range.DataIndexMax)
                    continue;
                unsigned span = std::min<unsigned>(v.Range.UsageMax - v.Range.UsageMin,
                                                   v.Range.DataIndexMax - v.Range.DataIndexMin);
                for (unsigned k = 0; k <= span; k++)
                    d.fields.push_back({ v.ReportID, USAGE(v.Range.UsageMin + k), v.LinkCollection,
                                         USHORT(v.Range.DataIndexMin + k), v.BitSize, 1 });
            } else {
                d.fields.push_back({ v.ReportID, v.NotRange.Usage, v.LinkCollection, v.NotRange.DataIndex, v.BitSize, v.ReportCount });
            }
        }
        std::sort(d.fields.begin(), d.fields.end(), [](const Field& a, const Field& b) {
            return a.report_id != b.report_id ? a.report_id < b.report_id : a.data_index < b.data_index;
        });
        // Which report is which, by what it carries (report ids are the device's choice)
        std::set<UCHAR> rids;
        for (const auto& f : d.fields)
            rids.insert(f.report_id);
        for (UCHAR rid : rids) {
            if (d.Has(rid, U_LampCount) && d.Has(rid, U_Kind))
                d.rid_attrs = rid;
            else if (d.Has(rid, U_Autonomous))
                d.rid_control = rid;
            else if (d.Has(rid, U_IdStart) && d.Has(rid, U_IdEnd))
                d.rid_range = rid;
            else if (d.Has(rid, U_PosX))
                d.rid_response = rid;
            else if (d.Has(rid, U_LampId) && d.Has(rid, U_Red))
                d.rid_multi = rid;
            else if (d.Has(rid, U_LampId))
                d.rid_request = rid;
        }
        if (!d.rid_attrs || !d.rid_control || (!d.rid_multi && !d.rid_range))
            return false;
        if (d.rid_multi) {
            auto reds = d.Fields(d.rid_multi, U_Red);
            d.slots = reds.size() == 1 && reds[0]->count > 1 ? reds[0]->count : unsigned(reds.size());
            auto ids = d.Fields(d.rid_multi, U_LampId);
            unsigned id_slots = ids.size() == 1 && ids[0]->count > 1 ? ids[0]->count : unsigned(ids.size());
            d.slots = std::min(d.slots, id_slots);
            if (d.slots == 0)
                d.rid_multi = 0;
        }
        // Lamp count, kind, update rate
        auto attrs = d.Report(d.rid_attrs);
        if (!d.GetFeature(attrs))
            return false;
        ULONG count = 0, kind = 0, interval = 0;
        d.Get(attrs, U_LampCount, count);
        d.Get(attrs, U_Kind, kind);
        d.Get(attrs, U_MinInterval, interval);
        if (count == 0 || count > 1024)
            return false;
        d.info.kind = kind <= unsigned(Kind::Art) ? Kind(kind) : Kind::Unknown;
        d.info.lamps = count;
        d.min_interval_ms = std::clamp<unsigned>(unsigned((interval + 999) / 1000), 10, 1000);
        // Plain order until the positions are asked for (that takes a write per lamp, so only
        // once the device is switched on)
        d.order.clear();
        for (ULONG i = 0; i < count; i++)
            d.order.push_back(uint16_t(i));
        return true;
    }

    /// Lamp positions, to order the lamps left to right (a request report per lamp: the
    /// LampArray standard's way of asking, sent only to a device the user switched on)
    static std::shared_ptr<const Layout> ReadPositions(Dev& d)
    {
        d.positions = true;
        ULONG count = d.info.lamps;
        struct Pos
        {
            uint16_t id;
            ULONG x, y, binding;
        };
        std::vector<Pos> lamps;
        if (d.rid_request && d.rid_response) {
            for (ULONG i = 0; i < count; i++) {
                auto req = d.Report(d.rid_request);
                if (!d.Set(req, U_LampId, i) || !d.SetFeature(req))
                    break;
                auto resp = d.Report(d.rid_response);
                if (!d.GetFeature(resp))
                    break;
                ULONG id = i, x = 0, y = 0;
                d.Get(resp, U_LampId, id);
                d.Get(resp, U_PosX, x);
                d.Get(resp, U_PosY, y);
                if (id != i)
                    break; // the device didn't follow; fall back to the plain order
                if (i == 0) {
                    const USAGE lv[4] = { U_RedLevels, U_GreenLevels, U_BlueLevels, U_IntensityLevels };
                    for (int k = 0; k < 4; k++) {
                        ULONG levels = 0;
                        if (d.Get(resp, lv[k], levels) && levels > 0)
                            d.levels[k] = std::min<ULONG>(levels, 255);
                    }
                }
                ULONG binding = 0; // (only some keyboards say it)
                d.Get(resp, U_InputBinding, binding);
                lamps.push_back({ uint16_t(i), x, y, binding });
            }
        }
        if (lamps.size() != count) {
            lamps.clear();
            for (ULONG i = 0; i < count; i++)
                lamps.push_back({ uint16_t(i), i, 0, 0 });
        }
        auto layout = std::make_shared<Layout>();
        for (const auto& l : lamps) {
            layout->x.push_back(l.x);
            layout->y.push_back(l.y);
            layout->binding.push_back(l.binding);
        }
        std::stable_sort(lamps.begin(), lamps.end(), [](const Pos& a, const Pos& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
        d.order.clear();
        for (const auto& l : lamps)
            d.order.push_back(l.id);
        layout->order = d.order;
        return layout;
    }

    struct ScanResult
    {
        std::map<std::string, Dev> fresh;
        std::set<std::string> kept;
    };

    ScanResult Scan(const std::map<std::string, Dev>& current)
    {
        ScanResult result;
        const auto now = clock::now();
        bool retry_all = false;
        {
            std::lock_guard lock(mutex);
            retry_all = std::exchange(retry_unreadable, false);
        }
        if (retry_all)
            not_lamps.clear();
        GUID hid_guid;
        HidD_GetHidGuid(&hid_guid);
        HDEVINFO set = SetupDiGetClassDevsW(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE)
            return result;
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
            // Cheap filter before opening anything: LampArray collections carry the usage page in
            // their hardware ids, but not in the interface path, so open and look at the caps
            std::string id(lower.begin(), lower.end());
            if (auto it = current.find(id); it != current.end()) {
                if (it->second.failures < 3) {
                    result.kept.insert(id);
                    continue;
                }
                hdrlog::Write("LampArray: %ls stopped answering; opening it again", it->second.info.name.c_str());
            }
            if (auto it = unreadable.find(id); it != unreadable.end() && !retry_all && now < it->second)
                continue;
            if (not_lamps.count(id))
                continue;
            // Feature reports need no read/write access (Windows owns keyboard/mouse collections)
            HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE)
                continue;
            HIDD_ATTRIBUTES attr = { sizeof(attr) };
            PHIDP_PREPARSED_DATA pp = nullptr;
            HIDP_CAPS caps {};
            bool lamp = HidD_GetAttributes(h, &attr) && HidD_GetPreparsedData(h, &pp);
            if (pp) {
                lamp = lamp && HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS && caps.UsagePage == PAGE && caps.Usage == U_LampArray;
                HidD_FreePreparsedData(pp);
            }
            if (!lamp) {
                if (caps.UsagePage && caps.UsagePage != PAGE)
                    not_lamps.insert(id); // (its caps were read: another kind of collection)
                CloseHandle(h);
                continue;
            }
            // Razer devices Lightswitch drives with Razer's own protocol stay on that path
            if (attr.VendorID == 0x1532 && razer_direct::Handles(attr.ProductID)) {
                CloseHandle(h);
                continue;
            }
            Dev d;
            d.handle = h;
            d.info.id = id;
            d.info.vid = attr.VendorID;
            d.info.pid = attr.ProductID;
            wchar_t product[128] = L"";
            if (HidD_GetProductString(h, product, sizeof(product) - sizeof(wchar_t)) && product[0])
                d.info.name = environment::CleanName(product);
            else {
                wchar_t fallback[64];
                swprintf(fallback, 64, L"Lighting device %04x:%04x", attr.VendorID, attr.ProductID);
                d.info.name = fallback;
            }
            if (!Describe(d)) {
                if (!unreadable.count(id))
                    hdrlog::Write("LampArray: %ls (%04x:%04x) has a LampArray collection Lightswitch couldn't read; tried "
                                  "again every ten minutes and when a device arrives", d.info.name.c_str(), attr.VendorID,
                                  attr.ProductID);
                unreadable[id] = now + std::chrono::minutes(10);
                continue; // ~Dev closes the handle
            }
            unreadable.erase(id);
            /* Every kind is found here (a motherboard's ITE controller reports itself as a one-lamp
             * "chassis"); one that another driver reaches as well is then left to that driver
             * (SetClaimed), since driving one controller two ways leaves its headers dark. */
            if (!skipped_logged.count(id)) {
                skipped_logged.insert(id);
                hdrlog::Write("LampArray: found %ls (%04x:%04x): %ls with %u lamps, %s updates, %u ms between frames",
                              d.info.name.c_str(), attr.VendorID, attr.ProductID, KindName(d.info.kind), d.info.lamps,
                              d.rid_multi ? "multi-lamp" : "range", d.min_interval_ms);
            }
            result.fresh.emplace(id, std::move(d));
        }
        SetupDiDestroyDeviceInfoList(set);
        if (result.fresh.empty() && result.kept.empty()) {
            if (!logged_none)
                hdrlog::Write("LampArray: no HID LampArray device on USB");
            logged_none = true;
        } else {
            logged_none = false;
        }
        return result;
    }

    /// Host control of the lamps (the device's own effects stop)
    bool Prepare(Dev& d)
    {
        if (d.prepared && !d.control_due)
            return true;
        auto ctl = d.Report(d.rid_control);
        d.Set(ctl, U_Autonomous, 0);
        if (!d.SetFeature(ctl))
            return false;
        d.prepared = true;
        d.control_due = false;
        return true;
    }

    /// Back to the device's own effects
    void Release(Dev& d)
    {
        if (!d.prepared)
            return;
        d.prepared = false;
        auto ctl = d.Report(d.rid_control);
        d.Set(ctl, U_Autonomous, 1);
        d.SetFeature(ctl);
    }

    static ULONG Level(uint32_t rgb, int shift, unsigned levels)
    {
        unsigned v = (rgb >> shift) & 0xFF;
        return levels >= 255 ? v : (v * levels + 127) / 255;
    }

    /// One frame: the colors in lamp order, in multi-lamp reports (or one range report per run
    /// of equal colors when the device has no multi-lamp report)
    bool Send(Dev& d, const std::vector<uint32_t>& colors)
    {
        auto color_of = [&](size_t pos) { return pos < colors.size() ? colors[pos] : 0u; };
        if (d.rid_multi) {
            size_t n = d.order.size();
            for (size_t first = 0; first < n; first += d.slots) {
                size_t count = std::min<size_t>(d.slots, n - first);
                auto rep = d.Report(d.rid_multi);
                std::vector<ULONG> ids, r, g, b, in;
                for (size_t k = 0; k < count; k++) {
                    uint32_t rgb = color_of(first + k);
                    ids.push_back(d.order[first + k]);
                    r.push_back(Level(rgb, 16, d.levels[0]));
                    g.push_back(Level(rgb, 8, d.levels[1]));
                    b.push_back(Level(rgb, 0, d.levels[2]));
                    in.push_back(d.levels[3]);
                }
                d.Set(rep, U_LampCount, ULONG(count));
                d.Set(rep, U_UpdateFlags, first + count >= n ? FLAG_UPDATE_COMPLETE : 0);
                d.SetAll(rep, U_LampId, ids);
                d.SetAll(rep, U_Red, r);
                d.SetAll(rep, U_Green, g);
                d.SetAll(rep, U_Blue, b);
                d.SetAll(rep, U_Intensity, in);
                if (!d.SetFeature(rep))
                    return false;
            }
            return true;
        }
        // Range reports: lamp ids in device order, runs of one color
        std::vector<std::pair<uint16_t, uint32_t>> by_id;
        for (size_t pos = 0; pos < d.order.size(); pos++)
            by_id.push_back({ d.order[pos], color_of(pos) });
        std::sort(by_id.begin(), by_id.end());
        for (size_t i = 0; i < by_id.size();) {
            size_t j = i;
            while (j + 1 < by_id.size() && by_id[j + 1].second == by_id[i].second && by_id[j + 1].first == by_id[j].first + 1)
                j++;
            auto rep = d.Report(d.rid_range);
            uint32_t rgb = by_id[i].second;
            d.Set(rep, U_IdStart, by_id[i].first);
            d.Set(rep, U_IdEnd, by_id[j].first);
            d.Set(rep, U_Red, Level(rgb, 16, d.levels[0]));
            d.Set(rep, U_Green, Level(rgb, 8, d.levels[1]));
            d.Set(rep, U_Blue, Level(rgb, 0, d.levels[2]));
            d.Set(rep, U_Intensity, d.levels[3]);
            d.Set(rep, U_UpdateFlags, j + 1 >= by_id.size() ? FLAG_UPDATE_COMPLETE : 0);
            if (!d.SetFeature(rep))
                return false;
            i = j + 1;
        }
        return true;
    }

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch LampArray");
        auto last_scan = clock::time_point();
        auto last_refresh = clock::now();
        std::unique_lock lock(mutex);
        while (!quit) {
            poke = false;
            auto now = clock::now();
            // Devices no longer driven go back to their own effects
            for (auto& [id, d] : devices) {
                if (d.prepared && !Driven(d)) {
                    lock.unlock();
                    Release(d);
                    lock.lock();
                    hdrlog::Write("LampArray: %ls handed back (its own effects)", d.info.name.c_str());
                    hand_backs++;
                }
                if (Claimed(d) && claimed_logged.insert(id).second)
                    hdrlog::Write("LampArray: %ls (%04x:%04x) is a controller OpenRGB reaches too; left to OpenRGB",
                                  d.info.name.c_str(), d.info.vid, d.info.pid);
            }
            // Listed whether or not anything is driven (the scan only reads)
            constexpr auto scan_every = std::chrono::milliseconds(idle_pace::kUsbListMs);
            if (rescan || now - last_scan >= scan_every) {
                rescan = false;
                last_scan = now;
                lock.unlock();
                auto scanned = Scan(devices);
                lock.lock();
                std::map<std::string, Dev> next;
                for (auto& [id, d] : devices) {
                    if (scanned.kept.count(id)) {
                        next.emplace(id, std::move(d));
                        continue;
                    }
                    auto f = scanned.fresh.find(id);
                    if (f != scanned.fresh.end())
                        f->second.wanted = d.wanted; // opened again: keep its colors
                    else
                        hdrlog::Write("LampArray: %ls gone", d.info.name.c_str());
                }
                for (auto& [id, d] : scanned.fresh)
                    next.emplace(id, std::move(d));
                devices = std::move(next);
                dirty = true;
            }
            // Every few seconds send the current frame again, in case something reset a device; and
            // its autonomous mode off again with it: a device reset on the same handle (USB power
            // cut in sleep, a KVM or hub) comes back with its own effects on, and ignores frames then
            constexpr auto refresh_every = std::chrono::seconds(3);
            if (enabled && now - last_refresh >= refresh_every) {
                last_refresh = now;
                for (auto& [id, d] : devices) {
                    d.sent.clear();
                    d.control_due = d.prepared;
                }
                dirty = true;
            }
            // (new colors, a switch, a device that comes or goes: each wakes the thread)
            auto next_wake = last_scan + scan_every;
            if (enabled)
                next_wake = std::min(next_wake, last_refresh + refresh_every);
            if (enabled && dirty) {
                dirty = false;
                for (auto& [id, d] : devices) {
                    if (!Driven(d) || d.wanted.empty() || d.wanted == d.sent)
                        continue;
                    auto not_before = std::max(d.retry_after, d.last_send + std::chrono::milliseconds(d.min_interval_ms));
                    if (now < not_before) {
                        dirty = true;
                        next_wake = std::min(next_wake, not_before);
                        continue;
                    }
                    auto colors = d.wanted;
                    lock.unlock();
                    std::shared_ptr<const Layout> layout;
                    if (!d.positions)
                        layout = ReadPositions(d); // (the map only changes on this thread)
                    bool ok = Prepare(d) && Send(d, colors);
                    DWORD err = ok ? 0 : GetLastError();
                    lock.lock();
                    if (layout)
                        d.info.layout = std::move(layout);
                    d.last_send = clock::now();
                    if (ok) {
                        d.sent = colors;
                        if (d.failures >= 3)
                            hdrlog::Write("LampArray: %ls answering again", d.info.name.c_str());
                        d.failures = 0;
                    } else {
                        dirty = true;
                        d.prepared = false;
                        if (++d.failures == 3) {
                            hdrlog::Write("LampArray: %ls not answering (error %lu)", d.info.name.c_str(), err);
                            rescan = true; // unplugged? the next scan drops or reopens it
                        }
                        d.retry_after = clock::now() + std::chrono::milliseconds(500);
                    }
                    if (quit)
                        break;
                }
                if (dirty)
                    next_wake = std::min(next_wake, clock::now() + std::chrono::milliseconds(100));
            }
            cond.wait_until(lock, std::max(next_wake, clock::now() + std::chrono::milliseconds(20)),
                            [this] { return quit || rescan || poke; });
            if (!quit && !dirty) {
                for (auto& [id, d] : devices)
                    dirty |= Driven(d) && !d.wanted.empty() && d.wanted != d.sent;
            }
        }
        lock.unlock();
        for (auto& [id, d] : devices)
            Release(d);
    }
};

Devices::Devices() : impl(std::make_unique<Impl>()) { }
Devices::~Devices() = default;

std::vector<DeviceInfo> Devices::Get() const
{
    std::lock_guard lock(impl->mutex);
    std::vector<DeviceInfo> result;
    for (const auto& [id, d] : impl->devices) {
        result.push_back(d.info);
        result.back().allowed = impl->Driven(d);
        result.back().claimed = impl->Claimed(d);
    }
    return result;
}

void Devices::SetAllowed(const std::set<std::string>& ids)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->allowed == ids)
            return;
        impl->allowed = ids;
        impl->poke = true;
        for (auto& [id, d] : impl->devices)
            if (!ids.count(id))
                d.wanted.clear(); // switched off: nothing more for it (the loop hands it back)
            else
                d.sent.clear();
    }
    impl->cond.notify_all();
}

void Devices::SetClaimed(const std::set<uint32_t>& usb_ids)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->claimed == usb_ids)
            return;
        impl->claimed = usb_ids;
        impl->claimed_logged.clear();
        impl->poke = true;
        for (auto& [id, d] : impl->devices) {
            if (impl->Claimed(d))
                d.wanted.clear(); // (the loop hands it back)
            else
                d.sent.clear();
        }
    }
    impl->cond.notify_all();
}

unsigned Devices::HandBacks() const
{
    return impl->hand_backs;
}

void Devices::SetColors(const std::string& id, const std::vector<uint32_t>& colors)
{
    {
        std::lock_guard lock(impl->mutex);
        auto it = impl->devices.find(id);
        if (it == impl->devices.end() || it->second.wanted == colors)
            return;
        it->second.wanted = colors;
        impl->dirty = true;
        impl->poke = true;
    }
    impl->cond.notify_all();
}

void Devices::SetEnabled(bool enabled, bool razer)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->enabled == enabled && impl->razer == razer)
            return;
        if (impl->enabled != enabled)
            hdrlog::Write("LampArray: %s", enabled ? "on (driving HID LampArray devices)" : "off");
        impl->enabled = enabled;
        impl->razer = razer;
        impl->rescan = enabled;
        impl->poke = true;
        for (auto& [id, d] : impl->devices)
            d.sent.clear();
    }
    impl->cond.notify_all();
}

void Devices::Rescan()
{
    {
        std::lock_guard lock(impl->mutex);
        impl->rescan = true;
        impl->retry_unreadable = true;
    }
    impl->cond.notify_all();
}

} // namespace lamparray
