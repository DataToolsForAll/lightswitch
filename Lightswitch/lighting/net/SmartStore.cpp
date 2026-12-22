// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "SmartStore.hpp"

#include "Settings.hpp"

namespace net {

namespace {

constexpr wchar_t lights_path[] = L"Software\\Lightswitch\\Lighting\\SmartLights";
constexpr wchar_t keys_path[] = L"Software\\Lightswitch\\Lighting\\SmartKeys";
constexpr wchar_t before_path[] = L"Software\\Lightswitch\\Lighting\\SmartBefore";

// (what is stored here is ASCII: keys made of ids, and JSON whose names go through UTF-8)
std::wstring Wide(const std::string& s)
{
    int n = s.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), 0);
    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string Utf8(const std::wstring& s)
{
    int n = s.empty() ? 0 : WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(n > 0 ? n : 0), 0);
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void Set(const wchar_t* path, const std::string& name, DWORD type, const void* data, size_t size)
{
    RegSetKeyValueW(settings::UserHive(), path, Wide(name).c_str(), type, data, DWORD(size));
}

void SetText(const wchar_t* path, const std::string& name, const std::string& text)
{
    std::wstring w = Wide(text);
    Set(path, name, REG_SZ, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
}

/// A value's bytes, or nothing: missing, of another type, or larger than anything stored here
std::vector<uint8_t> Get(const wchar_t* path, const std::string& name, DWORD type)
{
    std::vector<uint8_t> data(16384);
    DWORD size = DWORD(data.size());
    if (RegGetValueW(settings::UserHive(), path, Wide(name).c_str(), type == REG_SZ ? RRF_RT_REG_SZ : RRF_RT_REG_BINARY, nullptr,
                     data.data(), &size)
        != ERROR_SUCCESS)
        size = 0;
    data.resize(size);
    return data;
}

std::string Text(const std::vector<uint8_t>& data)
{
    std::wstring w(reinterpret_cast<const wchar_t*>(data.data()), data.size() / sizeof(wchar_t));
    return Utf8(w.substr(0, w.find(L'\0')));
}

void Delete(const wchar_t* path, const std::string& name)
{
    RegDeleteKeyValueW(settings::UserHive(), path, Wide(name).c_str());
}

class Registry final : public Store
{
public:
    explicit Registry(bool write) : write(write) {}

    std::vector<Stored> Load() override
    {
        std::vector<Stored> out;
        HKEY key = nullptr;
        if (RegOpenKeyExW(settings::UserHive(), lights_path, 0, KEY_READ, &key) != ERROR_SUCCESS)
            return out;
        // (more than are ever stored: an imported file could hold anything)
        for (DWORD i = 0; i < 4 * kMostLights && out.size() < kMostLights; i++) {
            wchar_t name[256];
            DWORD n = DWORD(std::size(name));
            LSTATUS s = RegEnumValueW(key, i, name, &n, nullptr, nullptr, nullptr, nullptr);
            if (s == ERROR_NO_MORE_ITEMS)
                break;
            if (s != ERROR_SUCCESS)
                continue;
            std::string id = Utf8(std::wstring(name, n));
            auto light = ReadStored(id, Text(Get(lights_path, id, REG_SZ)));
            if (light && light->Key() == id)
                out.push_back(std::move(*light));
        }
        RegCloseKey(key);
        return out;
    }
    void Save(const Stored& light) override
    {
        if (write)
            SetText(lights_path, light.Key(), WriteStored(light));
    }
    void Remove(const std::string& key) override
    {
        if (write)
            Delete(lights_path, key);
    }

    std::optional<Secret> LoadSecret(const std::string& owner) override { return Unprotect(Get(keys_path, owner, REG_BINARY)); }
    bool SaveSecret(const std::string& owner, const Secret& secret) override
    {
        auto stored = Protect(secret);
        return write && !stored.empty()
            && RegSetKeyValueW(settings::UserHive(), keys_path, Wide(owner).c_str(), REG_BINARY, stored.data(), DWORD(stored.size()))
            == ERROR_SUCCESS;
    }
    void RemoveSecret(const std::string& owner) override
    {
        if (write)
            Delete(keys_path, owner);
    }

    std::optional<Kept> LoadKept(const std::string& key) override { return ReadKept(Text(Get(before_path, key, REG_SZ))); }
    void SaveKept(const std::string& key, const Kept& kept) override
    {
        if (write)
            SetText(before_path, key, WriteKept(kept));
    }
    void RemoveKept(const std::string& key) override
    {
        if (write)
            Delete(before_path, key);
    }

private:
    const bool write;
};

} // namespace

std::shared_ptr<Store> RegistryStore(bool write) { return std::make_shared<Registry>(write); }

} // namespace net
