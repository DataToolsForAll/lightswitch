// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "NightLight.hpp"

#include "lighting/Log.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

#ifndef REG_NOTIFY_THREAD_AGNOSTIC
#define REG_NOTIFY_THREAD_AGNOSTIC 0x10000000L
#endif

/* The state value, as Windows 11 writes it (Bond CompactBinary v1 in a CloudStore envelope):
 *
 *   43 42 01 00              CompactBinary v1 header
 *   0A 02 01 00              envelope field 0 (bool true)
 *   2A 06 <varint>           envelope field 1: written at, Unix seconds
 *   2A 2B 0E <varint>        the record: a list of int8 (type 14) of this many bytes
 *     43 42 01 00            the record's own header
 *     10 00                  field 0, int32 0: present only while Night light is on
 *     D0 0A 02               field 10, int32 1: the last change was manual (absent: by schedule)
 *     C6 14 <varint>         field 20, uint64: FILETIME of the last change
 *     C2 1E 00               field 30, bool false: Night light can't be used (absent: it can)
 *     00                     end of the record
 *   00 00 00                 end of the list, the envelope field and the envelope
 *
 * Field headers are (id << 5 | type) for ids up to 5, else 0xC0 | type and the id byte. */

namespace nightlight {

namespace {

constexpr wchar_t kKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\"
                           L"default$windows.data.bluelightreduction.bluelightreductionstate\\"
                           L"windows.data.bluelightreduction.bluelightreductionstate";
constexpr wchar_t kValue[] = L"Data";
/// Real values are about 40 bytes; anything far bigger is not the layout this code knows
constexpr DWORD kMaxSize = 512;

// Bond CompactBinary type codes this record can hold
constexpr uint8_t kStop = 0, kBool = 2, kUInt8 = 3, kUInt16 = 4, kUInt32 = 5, kUInt64 = 6, kInt8 = 14, kInt16 = 15,
                  kInt32 = 16, kInt64 = 17;

constexpr uint16_t kFieldOn = 0, kFieldCause = 10, kFieldChanged = 20, kFieldUsable = 30;

struct Field
{
    uint16_t id = 0;
    uint8_t type = 0;
    std::vector<uint8_t> value; // as stored (varint bytes, or the single byte)
};

struct Record
{
    uint64_t written_secs = 0; // the envelope's timestamp
    std::vector<Field> fields; // in id order
    bool on = false;
    bool usable = true;
};

class Reader
{
public:
    Reader(const uint8_t* data, size_t size)
        : p(data), end(data + size)
    {
    }

    bool Expect(std::initializer_list<uint8_t> bytes)
    {
        if (size_t(end - p) < bytes.size() || !std::equal(bytes.begin(), bytes.end(), p))
            return false;
        p += bytes.size();
        return true;
    }

    bool Byte(uint8_t& out)
    {
        if (p == end)
            return false;
        out = *p++;
        return true;
    }

    /// Unsigned LEB128, at most 64 bits
    bool Varint(uint64_t& out, std::vector<uint8_t>* raw = nullptr)
    {
        out = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            uint8_t b;
            if (!Byte(b))
                return false;
            if (raw)
                raw->push_back(b);
            if (shift == 63 && (b & 0x7e))
                return false;
            out |= uint64_t(b & 0x7f) << shift;
            if (!(b & 0x80))
                return true;
        }
        return false;
    }

    size_t Left() const { return size_t(end - p); }
    const uint8_t* Here() const { return p; }

private:
    const uint8_t* p;
    const uint8_t* end;
};

void PutVarint(std::vector<uint8_t>& out, uint64_t v)
{
    do {
        uint8_t b = v & 0x7f;
        v >>= 7;
        out.push_back(v ? uint8_t(b | 0x80) : b);
    } while (v);
}

std::vector<uint8_t> Varint(uint64_t v)
{
    std::vector<uint8_t> out;
    PutVarint(out, v);
    return out;
}

bool ParseRecord(const uint8_t* data, size_t size, Record& rec)
{
    Reader r(data, size);
    if (!r.Expect({ 0x43, 0x42, 0x01, 0x00 }))
        return false;
    int last_id = -1;
    for (;;) {
        uint8_t head;
        if (!r.Byte(head))
            return false;
        Field f;
        f.type = head & 0x1f;
        uint8_t id_bits = head >> 5;
        if (f.type == kStop) {
            // The record ends here, and so must the bytes the envelope gave it
            if (id_bits != 0 || r.Left() != 0)
                return false;
            break;
        }
        if (id_bits <= 5) {
            f.id = id_bits;
        } else if (id_bits == 6) {
            uint8_t id;
            if (!r.Byte(id))
                return false;
            f.id = id;
        } else {
            uint8_t lo, hi;
            if (!r.Byte(lo) || !r.Byte(hi))
                return false;
            f.id = uint16_t(lo | (hi << 8));
        }
        if (int(f.id) <= last_id)
            return false;
        last_id = f.id;
        switch (f.type) {
        case kBool:
        case kUInt8:
        case kInt8:
            {
                uint8_t b;
                if (!r.Byte(b))
                    return false;
                f.value.push_back(b);
            }
            break;
        case kUInt16:
        case kUInt32:
        case kUInt64:
        case kInt16:
        case kInt32:
        case kInt64:
            {
                uint64_t v;
                if (!r.Varint(v, &f.value))
                    return false;
            }
            break;
        default:
            return false; // strings, lists, nested records: not in the layout this code knows
        }
        rec.fields.push_back(std::move(f));
    }

    bool has_changed = false;
    for (const auto& f : rec.fields) {
        switch (f.id) {
        case kFieldOn:
            if (f.type != kInt32 || f.value != std::vector<uint8_t> { 0 })
                return false;
            rec.on = true;
            break;
        case kFieldCause:
            if (f.type != kInt32)
                return false;
            break;
        case kFieldChanged:
            if (f.type != kUInt64)
                return false;
            has_changed = true;
            break;
        case kFieldUsable:
            if (f.type != kBool || f.value[0] > 1)
                return false;
            rec.usable = f.value[0] != 0;
            break;
        }
    }
    return has_changed;
}

bool Parse(const std::vector<uint8_t>& blob, Record& rec)
{
    Reader r(blob.data(), blob.size());
    uint64_t length = 0;
    if (!r.Expect({ 0x43, 0x42, 0x01, 0x00, 0x0a, 0x02, 0x01, 0x00, 0x2a, 0x06 }) || !r.Varint(rec.written_secs)
        || !r.Expect({ 0x2a, 0x2b, 0x0e }) || !r.Varint(length))
        return false;
    if (r.Left() < 3 || length != r.Left() - 3)
        return false;
    const uint8_t* record = r.Here();
    Reader tail(record + length, 3);
    if (!tail.Expect({ 0x00, 0x00, 0x00 }))
        return false;
    return ParseRecord(record, size_t(length), rec);
}

std::vector<uint8_t> Serialize(const Record& rec)
{
    std::vector<uint8_t> record = { 0x43, 0x42, 0x01, 0x00 };
    for (const auto& f : rec.fields) {
        if (f.id <= 5) {
            record.push_back(uint8_t(f.id << 5 | f.type));
        } else if (f.id <= 0xff) {
            record.push_back(uint8_t(0xc0 | f.type));
            record.push_back(uint8_t(f.id));
        } else {
            record.push_back(uint8_t(0xe0 | f.type));
            record.push_back(uint8_t(f.id & 0xff));
            record.push_back(uint8_t(f.id >> 8));
        }
        record.insert(record.end(), f.value.begin(), f.value.end());
    }
    record.push_back(kStop);

    std::vector<uint8_t> out = { 0x43, 0x42, 0x01, 0x00, 0x0a, 0x02, 0x01, 0x00, 0x2a, 0x06 };
    PutVarint(out, rec.written_secs);
    out.insert(out.end(), { 0x2a, 0x2b, 0x0e });
    PutVarint(out, record.size());
    out.insert(out.end(), record.begin(), record.end());
    out.insert(out.end(), { 0x00, 0x00, 0x00 });
    return out;
}

/// The value's bytes; empty when there is none
std::vector<uint8_t> ReadBlob(LSTATUS* status_out = nullptr)
{
    std::vector<uint8_t> blob(kMaxSize);
    DWORD size = kMaxSize;
    LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kKey, kValue, RRF_RT_REG_BINARY, nullptr, blob.data(), &size);
    if (status_out)
        *status_out = status;
    if (status != ERROR_SUCCESS)
        return {};
    blob.resize(size);
    return blob;
}

/// Reads and parses the value; logs an unknown layout once
bool Load(Record& rec)
{
    auto blob = ReadBlob();
    if (blob.empty())
        return false;
    if (Parse(blob, rec))
        return true;
    static std::atomic<bool> logged = false;
    if (!logged.exchange(true)) {
        std::string hex;
        for (size_t i = 0; i < blob.size() && i < 64; i++) {
            char buf[4];
            snprintf(buf, sizeof(buf), "%02X", blob[i]);
            hex += buf;
        }
        hdrlog::Write("Night light: the state value has a layout this version doesn't know (%zu bytes: %s); "
                      "not offering the switch",
                      blob.size(), hex.c_str());
    }
    return false;
}

void Put(Record& rec, uint16_t id, uint8_t type, std::vector<uint8_t> value)
{
    auto it = std::find_if(rec.fields.begin(), rec.fields.end(), [id](const Field& f) { return f.id >= id; });
    if (it != rec.fields.end() && it->id == id) {
        it->type = type;
        it->value = std::move(value);
    } else {
        rec.fields.insert(it, Field { id, type, std::move(value) });
    }
}

void Remove(Record& rec, uint16_t id)
{
    std::erase_if(rec.fields, [id](const Field& f) { return f.id == id; });
}

} // namespace

std::optional<bool> Read()
{
    Record rec;
    if (!Load(rec) || !rec.usable)
        return std::nullopt;
    return rec.on;
}

bool IsSupported()
{
    return Read().has_value();
}

bool IsOn()
{
    return Read().value_or(false);
}

bool Set(bool on)
{
    Record rec;
    if (!Load(rec)) {
        hdrlog::Write("Night light: not switching %s; the state value is missing or not understood", on ? "on" : "off");
        return false;
    }
    if (!rec.usable) {
        hdrlog::Write("Night light: not switching %s; Windows says it can't be used on this PC", on ? "on" : "off");
        return false;
    }
    if (rec.on == on)
        return true;

    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t now_filetime = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    uint64_t now_secs = now_filetime / 10'000'000 - 11'644'473'600ull;

    if (on)
        Put(rec, kFieldOn, kInt32, { 0 });
    else
        Remove(rec, kFieldOn);
    Put(rec, kFieldCause, kInt32, { 2 }); // zigzag 1: manual
    Put(rec, kFieldChanged, kUInt64, Varint(now_filetime));
    // Like Settings and Quick Settings: later than the last write, even when that is ahead of the clock
    rec.written_secs = std::max(now_secs, rec.written_secs + 2);

    auto blob = Serialize(rec);
    Record check;
    if (!Parse(blob, check) || check.on != on) {
        hdrlog::Write("Night light: the new state value didn't come out as expected; not writing it");
        return false;
    }

    HKEY key = nullptr;
    LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_SET_VALUE, &key);
    if (status != ERROR_SUCCESS) {
        hdrlog::Write("Night light: can't open the state key for writing (error %ld)", long(status));
        return false;
    }
    status = RegSetValueExW(key, kValue, 0, REG_BINARY, blob.data(), DWORD(blob.size()));
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        hdrlog::Write("Night light: writing the state value failed (error %ld)", long(status));
        return false;
    }
    return true;
}

//---------------------------------------------------------------------------

Watch::Watch(HWND window_, UINT message_)
    : window(window_), message(message_)
{
    LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_NOTIFY, &key);
    if (status != ERROR_SUCCESS) {
        key = nullptr;
        return; // no Night light state on this PC: nothing to watch
    }
    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) {
        hdrlog::Write("Night light: can't watch for changes (CreateEvent error %lu)", GetLastError());
        return;
    }
    Arm();
    if (!RegisterWaitForSingleObject(&wait, event, Signalled, this, INFINITE, WT_EXECUTEDEFAULT)) {
        wait = nullptr;
        hdrlog::Write("Night light: can't watch for changes (RegisterWaitForSingleObject error %lu)", GetLastError());
    }
}

Watch::~Watch()
{
    // Waits for a callback that is running, so none can use this object afterwards
    if (wait)
        UnregisterWaitEx(wait, INVALID_HANDLE_VALUE);
    if (key)
        RegCloseKey(key);
    if (event)
        CloseHandle(event);
}

bool Watch::Arm()
{
    LSTATUS status = ERROR_SUCCESS;
    // Twice: the key may have been deleted and made again, and is then opened afresh
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!key) {
            status = RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_NOTIFY, &key);
            if (status != ERROR_SUCCESS) {
                key = nullptr;
                break;
            }
        }
        status = RegNotifyChangeKeyValue(key, FALSE, REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC, event, TRUE);
        if (status == ERROR_SUCCESS)
            return true;
        RegCloseKey(key);
        key = nullptr;
    }
    hdrlog::Write("Night light: can't watch the state key for changes (error %ld)", long(status));
    return false;
}

void Watch::Rearm()
{
    if (event)
        Arm();
}

void CALLBACK Watch::Signalled(void* context, BOOLEAN)
{
    auto* self = static_cast<Watch*>(context);
    PostMessageW(self->window, self->message, 0, 0);
}

} // namespace nightlight
