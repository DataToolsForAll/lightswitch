// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Discovery.hpp"

#include "Http.hpp"
#include "Udp.hpp"

#include <windns.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace net {

namespace {

/// The Windows 10 functions, found at run time
struct Dns
{
    decltype(&DnsServiceBrowse) browse = nullptr;
    decltype(&DnsServiceBrowseCancel) browse_cancel = nullptr;
    decltype(&DnsServiceResolve) resolve = nullptr;
    decltype(&DnsServiceFreeInstance) free_instance = nullptr;
    decltype(&DnsFree) free_records = nullptr;
    bool ready = false;
};

const Dns& TheDns()
{
    static const Dns dns = [] {
        Dns d;
        HMODULE dll = LoadLibraryExW(L"dnsapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll)
            return d;
        auto get = [dll](auto& function, const char* name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
            return function != nullptr;
        };
        d.ready = get(d.browse, "DnsServiceBrowse") & get(d.browse_cancel, "DnsServiceBrowseCancel")
            & get(d.resolve, "DnsServiceResolve")
            & get(d.free_instance, "DnsServiceFreeInstance") & get(d.free_records, "DnsFree");
        return d;
    }();
    return dns;
}

struct Service
{
    Kind kind;
    const wchar_t* type;
    const wchar_t* id; ///< which of its TXT entries holds the id
};
constexpr Service services[] = {
    { Kind::Wled, L"_wled._tcp.local", L"mac" },
    { Kind::Hue, L"_hue._tcp.local", L"bridgeid" },
    { Kind::Nanoleaf, L"_nanoleafapi._tcp.local", L"id" },
};

/* One search. Windows calls back on threads of its own, now and then even after a request was
 * called off, so a callback gets a number, not a pointer, and looks the search up by it: one
 * that is over is not there any more. */
struct Search
{
    HANDLE news = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::mutex mutex;
    std::vector<std::pair<Kind, std::wstring>> names; ///< announced, not looked at yet
    std::vector<Found> found;
    std::deque<std::pair<std::wstring, DNS_SERVICE_CANCEL>> asked; ///< looked at: what Windows was given for each
    std::set<uintptr_t> answered; ///< mutex; the numbers of those that called back
    bool over = false;            ///< mutex
    Search() = default;
    Search(const Search&) = delete;
    Search& operator=(const Search&) = delete;
    ~Search()
    {
        if (news)
            CloseHandle(news);
    }
};

std::mutex table_mutex;
std::map<uintptr_t, std::pair<std::shared_ptr<Search>, Kind>> table;
uintptr_t next_number = 0;

uintptr_t Enter(const std::shared_ptr<Search>& search, Kind kind)
{
    std::lock_guard lock(table_mutex);
    table[++next_number] = { search, kind };
    return next_number;
}

std::pair<std::shared_ptr<Search>, Kind> LookUp(void* context)
{
    std::lock_guard lock(table_mutex);
    auto it = table.find(reinterpret_cast<uintptr_t>(context));
    return it == table.end() ? std::pair<std::shared_ptr<Search>, Kind> {} : it->second;
}

std::string Utf8(const wchar_t* text)
{
    int n = text ? WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr) : 0;
    if (n <= 1 || n > 2048)
        return {};
    std::string out(size_t(n), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), n, nullptr, nullptr);
    out.pop_back();
    return out;
}

void Leave(uintptr_t number)
{
    std::shared_ptr<Search> last; // (goes outside the lock)
    std::lock_guard lock(table_mutex);
    if (auto it = table.find(number); it != table.end()) {
        last = std::move(it->second.first);
        table.erase(it);
    }
}

void WINAPI Announced(DWORD status, void* context, PDNS_RECORD records)
{
    auto [search, kind] = LookUp(context);
    if (search && status == ERROR_SUCCESS) {
        std::lock_guard lock(search->mutex);
        for (auto* r = records; r; r = r->pNext)
            if (r->wType == DNS_TYPE_PTR && r->Data.PTR.pNameHost && search->names.size() < 256 && wcslen(r->Data.PTR.pNameHost) < 256)
                search->names.emplace_back(kind, r->Data.PTR.pNameHost);
        SetEvent(search->news);
    }
    if (records)
        TheDns().free_records(records, DnsFreeRecordList);
}

void WINAPI Resolved(DWORD status, void* context, PDNS_SERVICE_INSTANCE instance)
{
    auto [search, kind] = LookUp(context);
    if (search && status == ERROR_SUCCESS && instance && instance->ip4Address) {
        Found f;
        f.kind = kind;
        // (the address is in network order)
        const auto* b = reinterpret_cast<const uint8_t*>(instance->ip4Address);
        f.ip = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
        for (const auto& s : services)
            if (s.kind == kind)
                for (DWORD i = 0; i < instance->dwPropertyCount && i < 32; i++)
                    if (instance->keys && instance->values && instance->keys[i] && _wcsicmp(instance->keys[i], s.id) == 0)
                        f.id = CleanId(Utf8(instance->values[i]));
        // "Name._wled._tcp.local"
        std::string name = Utf8(instance->pszInstanceName);
        f.name = CleanName(name.substr(0, name.find("._")));
        std::lock_guard lock(search->mutex);
        if (search->found.size() < 256)
            search->found.push_back(std::move(f));
        SetEvent(search->news);
    }
    if (search) {
        auto number = reinterpret_cast<uintptr_t>(context);
        bool over;
        {
            std::lock_guard lock(search->mutex);
            search->answered.insert(number);
            over = search->over;
        }
        if (over)
            Leave(number);
    }
    if (instance)
        TheDns().free_instance(instance);
}

class DnsFinder final : public Finder
{
public:
    void Find(unsigned kinds, unsigned ms, HANDLE stop, const std::function<bool(const Found&)>& found) override
    {
        const Dns& dns = TheDns();
        auto search = std::make_shared<Search>();
        if (!dns.ready || !search->news)
            return;
        std::vector<uintptr_t> numbers, looking;
        std::deque<DNS_SERVICE_CANCEL> browsing; // (their places are kept until called off)
        for (const auto& s : services) {
            if (!(kinds & 1u << int(s.kind)))
                continue;
            numbers.push_back(Enter(search, s.kind));
            DNS_SERVICE_BROWSE_REQUEST request {};
            request.Version = DNS_QUERY_REQUEST_VERSION1;
            request.QueryName = s.type;
            request.pBrowseCallback = Announced;
            request.pQueryContext = reinterpret_cast<void*>(numbers.back());
            browsing.push_back({});
            if (dns.browse(&request, &browsing.back()) != DNS_REQUEST_PENDING)
                browsing.pop_back();
        }
        std::set<std::pair<Kind, std::wstring>> asked;
        std::set<std::pair<Kind, uint32_t>> told;
        uint64_t end = GetTickCount64() + ms;
        bool more = true;
        while (more && !browsing.empty()) {
            uint64_t now = GetTickCount64();
            HANDLE both[] = { search->news, stop };
            if (now >= end || WaitForMultipleObjects(stop ? 2 : 1, both, FALSE, DWORD(end - now)) != WAIT_OBJECT_0)
                break;
            std::vector<std::pair<Kind, std::wstring>> names;
            std::vector<Found> lights;
            {
                std::lock_guard lock(search->mutex);
                names.swap(search->names);
                lights.swap(search->found);
            }
            for (auto& name : names) {
                // (so many of each kind: one device that announces names without end hides no other kind's lights)
                if (std::count_if(asked.begin(), asked.end(), [&](const auto& a) { return a.first == name.first; }) >= 128 || !asked.insert(name).second)
                    continue;
                uintptr_t number = Enter(search, name.first);
                auto& [text, cancel] = search->asked.emplace_back(name.second, DNS_SERVICE_CANCEL {});
                DNS_SERVICE_RESOLVE_REQUEST request {};
                request.Version = DNS_QUERY_REQUEST_VERSION1;
                request.QueryName = text.data();
                request.pResolveCompletionCallback = Resolved;
                request.pQueryContext = reinterpret_cast<void*>(number);
                if (dns.resolve(&request, &cancel) == DNS_REQUEST_PENDING)
                    looking.push_back(number);
                else
                    Leave(number);
            }
            for (const Found& f : lights)
                if (more && PrivateAddress(f.ip) && told.insert({ f.kind, f.ip }).second)
                    more = found(f);
        }
        for (uintptr_t n : numbers)
            Leave(n);
        for (auto& c : browsing)
            dns.browse_cancel(&c);
        /* The names still being looked at aren't called off: one that finishes at that moment has
         * freed what the call would use. Each ends by itself soon; the search (and with it what
         * Windows was given) stays until its last one has called back. */
        std::vector<uintptr_t> done;
        {
            std::lock_guard lock(search->mutex);
            search->over = true;
            for (uintptr_t n : looking)
                if (search->answered.count(n))
                    done.push_back(n);
        }
        for (uintptr_t n : done)
            Leave(n);
    }
};

constexpr uint32_t kGoveeGroup = 0xEFFFFFFA; // 239.255.255.250

std::atomic<bool> govee_taken { false };

/// The one port Govee's answers come to, for one thread at a time
struct GoveeTurn
{
    bool mine = false;
    explicit GoveeTurn(HANDLE stop)
    {
        while (!(mine = !govee_taken.exchange(true)))
            if (stop ? WaitForSingleObject(stop, 30) != WAIT_TIMEOUT : (Sleep(30), false))
                return;
    }
    ~GoveeTurn()
    {
        if (mine)
            govee_taken = false;
    }
    GoveeTurn(const GoveeTurn&) = delete;
    GoveeTurn& operator=(const GoveeTurn&) = delete;
};

} // namespace

bool GoveeBusy() { return govee_taken; }

std::unique_ptr<Finder> WindowsFinder() { return std::make_unique<DnsFinder>(); }

bool ScanGovee(uint32_t ip, const GoveePorts& ports, unsigned ms, HANDLE stop, const std::function<bool(const Found&)>& found)
{
    GoveeTurn turn(stop);
    if (!turn.mine)
        return true; // (stopped)
    Udp udp;
    if (!udp.Open(ports.answer, ports.loopback))
        return false;
    uint64_t start = GetTickCount64();
    std::string question = govee::ScanRequest(), answer;
    // (asked three times: datagrams get lost on Wi-Fi, more so those to a group)
    int asked = 0;
    for (;;) {
        uint64_t now = GetTickCount64(), past = now - start;
        if (past >= ms)
            return true;
        if (asked < 3 && past >= uint64_t(asked) * std::max(1u, ms / 4)) {
            if (ip)
                udp.Send(ip, ports.scan, question);
            else if (!ports.loopback)
                udp.SendToGroup(kGoveeGroup, ports.scan, question);
            asked++;
        }
        unsigned until = asked < 3 ? asked * std::max(1u, ms / 4) : ms;
        uint32_t from = 0;
        if (!udp.Receive(answer, from, until > past ? unsigned(until - past) : 1, stop)) {
            // (a socket that fails, its network card gone, answers at once: no busy loop)
            if (stop ? WaitForSingleObject(stop, 5) == WAIT_OBJECT_0 : (Sleep(5), false))
                return true;
            continue;
        }
        auto light = govee::ReadFound(answer);
        // (the address is the one it really has, not the one it says)
        if (!light || !PrivateAddress(from, ports.loopback) || (ip && from != ip))
            continue;
        Found f;
        f.kind = Kind::Govee;
        f.id = light->id;
        f.model = light->sku;
        f.name = CleanName("Govee " + light->sku);
        f.ip = from;
        if (!found(f))
            return true;
    }
}

bool AskGovee(uint32_t ip, const GoveePorts& ports, unsigned ms, HANDLE stop, Before& state)
{
    GoveeTurn turn(stop);
    Udp udp;
    if (!turn.mine || !udp.Open(ports.answer, ports.loopback))
        return false;
    uint64_t end = GetTickCount64() + ms;
    std::string answer;
    for (int tries = 0; tries < 2; tries++) {
        udp.Send(ip, ports.control, govee::StatusRequest());
        uint64_t until = tries ? end : GetTickCount64() + ms / 2;
        for (uint64_t now; (now = GetTickCount64()) < until;) {
            uint32_t from = 0;
            if (!udp.Receive(answer, from, unsigned(until - now), stop))
                break;
            if (auto s = govee::ReadStatus(answer); s && from == ip) {
                state = *s;
                return true;
            }
        }
        if (stop && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0)
            return false;
    }
    return false;
}

} // namespace net
