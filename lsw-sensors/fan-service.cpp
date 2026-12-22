// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "fan-service.h"
#include "FanSettings.h"
#include "MemorySensors.h"
#include "pawnio.h"

#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <vector>

namespace fans {

namespace {

// ---- The registry ----

struct Key
{
    HKEY h = nullptr;
    Key(const wchar_t* path, REGSAM access, bool create = false, bool until_restart = false)
    {
        if (create)
            RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, nullptr, until_restart ? REG_OPTION_VOLATILE : 0, access | KEY_WOW64_64KEY, nullptr, &h, nullptr);
        else
            RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, access | KEY_WOW64_64KEY, &h);
    }
    ~Key()
    {
        if (h)
            RegCloseKey(h);
    }
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;

    uint64_t Number(const wchar_t* name) const
    {
        uint64_t v = 0;
        DWORD size = sizeof(v);
        return h && RegGetValueW(h, nullptr, name, RRF_RT_DWORD | RRF_RT_QWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : 0;
    }
    bool Set(const wchar_t* name, DWORD type, const void* data, size_t size) const
    {
        return h && RegSetValueExW(h, name, 0, type, static_cast<const BYTE*>(data), DWORD(size)) == ERROR_SUCCESS;
    }
    bool SetNumber(const wchar_t* name, DWORD v) const { return Set(name, REG_DWORD, &v, sizeof(v)); }
    bool SetLong(const wchar_t* name, uint64_t v) const { return Set(name, REG_QWORD, &v, sizeof(v)); }
    std::wstring Text(const wchar_t* name, DWORD type) const
    {
        DWORD size = 0;
        if (!h || RegGetValueW(h, nullptr, name, type == REG_SZ ? RRF_RT_REG_SZ : RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size > 1 << 16)
            return {};
        std::wstring text(size / sizeof(wchar_t) + 1, L'\0');
        size = DWORD(text.size() * sizeof(wchar_t));
        if (RegGetValueW(h, nullptr, name, type == REG_SZ ? RRF_RT_REG_SZ : RRF_RT_REG_MULTI_SZ, nullptr, text.data(), &size) != ERROR_SUCCESS)
            return {};
        text.resize(size / sizeof(wchar_t));
        while (!text.empty() && !text.back())
            text.pop_back();
        return text;
    }
};

constexpr REGSAM read_write = KEY_QUERY_VALUE | KEY_SET_VALUE;

/// What is true only until Windows starts again
Key NowKey() { return Key(fansettings::now_key, read_write, true, true); }

bool SensorsOn() { return Key(L"SOFTWARE\\Lightswitch", KEY_QUERY_VALUE).Number(memsensors::machine_value) == 1; }
bool IsUnlocked() { return Key(fansettings::key, KEY_QUERY_VALUE).Number(fansettings::unlocked) == 1; }

class RegistryHost : public Host, public NoteStore
{
public:
    explicit RegistryHost(const std::wstring& p) : program(p) { }

    std::unique_ptr<sensors::Lpc> OpenBus() override
    {
        sensors::Opened result;
        return sensors::OpenLpc(result);
    }
    std::wstring Maker() override { return sensors::BoardName(L"BaseBoardManufacturer"); }
    std::wstring Product() override { return sensors::BoardName(L"BaseBoardProduct"); }
    NoteStore& Notes() override { return *this; }

    Profile Wanted() override
    {
        const Key k(fansettings::key, KEY_QUERY_VALUE);
        const uint64_t p = k.Number(fansettings::profile);
        if (program.empty() || k.Number(fansettings::unlocked) != 1 || k.Number(fansettings::other_program) || (p != 1 && p != 2))
            return Profile::Board;
        return Profile(p);
    }

    /* Anyone may make an object of this name first, and hold it. One that isn't SYSTEM's or the
     * administrators' own isn't used: then no fan is taken (giving back never depends on it). */
    HANDLE OpenHand() override
    {
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr))
            return nullptr;
        SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };
        HANDLE h = CreateMutexW(&sa, FALSE, L"Global\\Lightswitch.Fans.Hand");
        LocalFree(sd);
        if (!h)
            return nullptr;
        PSID owner = nullptr;
        PSECURITY_DESCRIPTOR has = nullptr;
        const bool ours = GetSecurityInfo(h, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &has) == ERROR_SUCCESS && owner
            && (IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
        if (has)
            LocalFree(has);
        if (ours)
            return h;
        CloseHandle(h);
        return nullptr;
    }

    std::wstring WorkerProgram() override { return program; }
    std::wstring WorkerArguments() override { return L"fans-worker"; }

    void RememberWorker(DWORD pid, uint64_t created) override
    {
        const Key k = NowKey();
        k.SetNumber(L"Worker", 0); // never the new number beside the old time
        k.SetLong(L"WorkerCreated", created);
        k.SetNumber(L"Worker", pid);
    }
    bool LastWorker(DWORD& pid, uint64_t& created) override
    {
        const Key k = NowKey();
        pid = DWORD(k.Number(L"Worker"));
        created = k.Number(L"WorkerCreated");
        return pid && created;
    }
    void SignOfLife(uint64_t tick) override { NowKey().SetLong(L"Alive", tick); }
    uint64_t LastSignOfLife() override { return Key(fansettings::now_key, KEY_QUERY_VALUE).Number(L"Alive"); }

    uint32_t CountStart(uint64_t tick, uint32_t window) override
    {
        const Key k = NowKey();
        uint64_t first = k.Number(L"FirstStart");
        uint32_t n = uint32_t(k.Number(L"Starts"));
        if (!n || first > tick || tick - first > window) {
            first = tick;
            n = 0;
        }
        k.SetLong(L"FirstStart", first);
        k.SetNumber(L"Starts", ++n);
        return n;
    }

    void Tell(const Shared* now, Reason reason) override
    {
        std::wstring text;
        const bool driving = now && now->state == LONG(Driver::State::Driving);
        if (driving) {
            text = L"Lightswitch sets " + std::to_wstring(now->count) + L" fan(s); CPU " + std::to_wstring(now->degrees) + L" C;";
            for (LONG i = 0; i < now->count && i < LONG(max_controlled); i++)
                text += L" fan " + std::to_wstring(now->fan[i].index + 1) + L": " + std::to_wstring(now->fan[i].percent) + L" %, "
                    + std::to_wstring(now->fan[i].rpm) + L" RPM;";
        } else {
            text = L"the board runs its fans";
            if (const char* why = ReasonText(reason); *why)
                text += L" (" + std::wstring(why, why + strlen(why)) + L")";
        }
        // (the speeds change all the time: every few seconds is enough for whoever looks)
        const uint64_t tick = GetTickCount64();
        if (text == told || (driving && told_driving && tick - told_at < 5000))
            return;
        told = text;
        told_driving = driving;
        told_at = tick;
        const Key k = NowKey();
        k.Set(fansettings::state, REG_SZ, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        k.SetNumber(fansettings::driving, driving);
    }

    void Event(const std::wstring& text) override
    {
        const Key k = NowKey();
        const std::wstring old = k.Text(fansettings::history, REG_MULTI_SZ);
        std::vector<std::wstring> lines;
        for (size_t at = 0; at < old.size();) {
            const size_t end = std::min(old.find(L'\0', at), old.size());
            lines.push_back(old.substr(at, end - at));
            at = end + 1;
        }
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t stamp[40];
        swprintf(stamp, 40, L"%04u-%02u-%02u %02u:%02u:%02u.%03u  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        lines.push_back(stamp + text);
        std::wstring all;
        for (size_t i = lines.size() > 40 ? lines.size() - 40 : 0; i < lines.size(); i++)
            all += lines[i] + L'\0';
        all += L'\0';
        k.Set(fansettings::history, REG_MULTI_SZ, all.data(), all.size() * sizeof(wchar_t));
    }

    void OtherProgramHasThem() override { Key(fansettings::key, KEY_SET_VALUE).SetNumber(fansettings::other_program, 1); }

    // The note. One value, written in one call: Windows has either the old one or the new one.
    bool Save(const Note& n) override
    {
        const Key k(fansettings::key, read_write, true);
        const std::vector<uint8_t> bytes = n.Store();
        // (and on the disk, so that it also outlives a crash of Windows)
        return k.Set(fansettings::note, REG_BINARY, bytes.data(), bytes.size()) && RegFlushKey(k.h) == ERROR_SUCCESS;
    }
    bool Load(Note& n) override
    {
        const Key k(fansettings::key, KEY_QUERY_VALUE);
        uint8_t bytes[Note::stored_size];
        DWORD size = sizeof(bytes);
        return k.h && RegGetValueW(k.h, nullptr, fansettings::note, RRF_RT_REG_BINARY, nullptr, bytes, &size) == ERROR_SUCCESS && Note::Load(bytes, size, n);
    }
    void Clear() override
    {
        const Key k(fansettings::key, KEY_SET_VALUE);
        if (k.h)
            RegDeleteValueW(k.h, fansettings::note);
    }
    /// A number that is new with every start of Windows: kept in the key that goes with it
    uint64_t Boot() override
    {
        uint64_t boot = Key(fansettings::now_key, KEY_QUERY_VALUE).Number(L"Boot");
        if (!boot) {
            const Key k = NowKey();
            FILETIME t;
            GetSystemTimePreciseAsFileTime(&t);
            boot = uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime;
            k.SetLong(L"Boot", boot);
            boot = k.Number(L"Boot"); // (whichever process was the last to look first)
        }
        return boot;
    }

private:
    const std::wstring program;
    std::wstring told;
    bool told_driving = false;
    uint64_t told_at = 0;
};

// ---- The service ----

struct ServiceHandle
{
    SC_HANDLE h = nullptr;
    ServiceHandle(SC_HANDLE s) : h(s) { }
    ~ServiceHandle()
    {
        if (h)
            CloseServiceHandle(h);
    }
    ServiceHandle(const ServiceHandle&) = delete;
    ServiceHandle& operator=(const ServiceHandle&) = delete;
    operator SC_HANDLE() const { return h; }
};

/// Stopped, however it takes: asked first, and ended for good when it hangs. Windows doesn't start
/// it again meanwhile, because it is disabled first.
bool StopService(SC_HANDLE service)
{
    ChangeServiceConfigW(service, SERVICE_NO_CHANGE, SERVICE_DISABLED, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    SERVICE_STATUS status {};
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    SERVICE_STATUS_PROCESS now {};
    DWORD size = 0;
    for (int i = 0; i < 300; i++) {
        if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&now), sizeof(now), &size))
            return false;
        if (now.dwCurrentState == SERVICE_STOPPED)
            return true;
        if (i == 200 && now.dwProcessId) {
            // Its worker gives the fans back as soon as it is gone
            if (HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, now.dwProcessId)) {
                TerminateProcess(p, 1);
                CloseHandle(p);
            }
        }
        Sleep(100);
    }
    return false;
}

/// Stopped, where there is one
void StopNow()
{
    const ServiceHandle manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    const ServiceHandle service = manager ? OpenServiceW(manager, fansettings::service, SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG) : nullptr;
    if (service)
        StopService(service);
}

Outcome RemoveService()
{
    const ServiceHandle manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        return Outcome::ServiceFailed;
    const ServiceHandle service = OpenServiceW(manager, fansettings::service, SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG | DELETE);
    if (!service)
        return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? Outcome::Done : Outcome::ServiceFailed;
    const bool stopped = StopService(service);
    const bool deleted = DeleteService(service) || GetLastError() == ERROR_SERVICE_MARKED_FOR_DELETE;
    return stopped && deleted ? Outcome::Done : Outcome::ServiceFailed;
}

/// Whatever the service left, from here
Outcome Leftovers()
{
    const auto host = RealHost({});
    return GiveBackLeftovers(*host, 10) ? Outcome::Done : Outcome::NotGivenBack;
}

Outcome StartNow(const std::wstring& program)
{
    const ServiceHandle manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!manager)
        return Outcome::ServiceFailed;
    const std::wstring command = L"\"" + program + L"\" fans-service";
    const DWORD access = SERVICE_ALL_ACCESS;
    SC_HANDLE s = nullptr;
    // (one just removed may take a moment to be gone)
    for (int i = 0; i < 50 && !s; i++) {
        s = OpenServiceW(manager, fansettings::service, access);
        if (s) {
            StopService(s);
            if (!ChangeServiceConfigW(s, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(), nullptr, nullptr, nullptr, L"LocalSystem",
                                      nullptr, L"Lightswitch fans")) {
                CloseServiceHandle(s);
                s = nullptr;
                Sleep(100);
            }
            continue;
        }
        s = CreateServiceW(manager, fansettings::service, L"Lightswitch fans", access, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(),
                           nullptr, nullptr, nullptr, nullptr, nullptr);
        if (!s)
            Sleep(100);
    }
    const ServiceHandle service = s;
    if (!service)
        return Outcome::ServiceFailed;
    std::wstring text = L"Runs the fans you gave Lightswitch by the CPU's temperature, and gives them back to the mainboard when it stops. "
                        L"Made by Lightswitch's Case and CPU fans setting; choosing \"Board decides\" there removes it.";
    SERVICE_DESCRIPTIONW description = { text.data() };
    ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &description);
    // Started again at once whenever it ends without having said so
    SC_ACTION again[] = { { SC_ACTION_RESTART, 0 }, { SC_ACTION_RESTART, 0 }, { SC_ACTION_RESTART, 500 } };
    SERVICE_FAILURE_ACTIONSW actions = { 60, nullptr, nullptr, DWORD(std::size(again)), again };
    SERVICE_PRESHUTDOWN_INFO shutdown = { 10000 };
    ChangeServiceConfig2W(service, SERVICE_CONFIG_PRESHUTDOWN_INFO, &shutdown);
    // Without that promise it isn't started at all
    if (!ChangeServiceConfig2W(service, SERVICE_CONFIG_FAILURE_ACTIONS, &actions) || !StartServiceW(service, 0, nullptr)) {
        DeleteService(service);
        return Outcome::ServiceFailed;
    }
    return Outcome::Done;
}

/// What of this PC can be taken now
struct Look
{
    bool found = false; ///< a chip whose fans can be set answered
    bool read = false;  ///< and this time too
    uint16_t chip = 0;
    int degrees = -1;
    std::vector<Offer> offers;
};
Look LookNow()
{
    Look l;
    const auto host = RealHost({});
    const auto bus = host->OpenBus();
    sensors::SuperIo chip;
    if (!bus || !FindChip(*host, *bus, chip))
        return l;
    l.found = true;
    l.chip = chip.id;
    sensors::Hold held(*bus, 1000);
    sensors::Readings now;
    if (held && chip.Read(*bus, now)) {
        l.read = true;
        l.offers = Offers(*bus, chip, now);
        if (now.cpu_temp < now.temps)
            l.degrees = now.temp[now.cpu_temp];
    }
    return l;
}

const wchar_t* WhyText(Offer::Why why)
{
    using Why = Offer::Why;
    switch (why) {
    case Why::Yes: return L"can be taken";
    case Why::BoardUnknown: return L"not taken: which header is what isn't known for this mainboard";
    case Why::Pump: return L"not taken: a pump may be on it";
    case Why::FullSpeed: return L"not taken: the board runs it at full speed";
    case Why::OtherProgram: return L"not taken: another program sets it, or the BIOS has it at a fixed speed";
    case Why::Stands: return L"not taken: nothing turns on it";
    case Why::MaybePump: return L"not taken: it turns as fast as a pump";
    case Why::NoAnswer: return L"not taken: the chip didn't answer";
    }
    return L"";
}

// What the service manager talks to
SERVICE_STATUS_HANDLE status_handle = nullptr;
GuardEvents service_events {};
std::wstring service_program;

void Say(DWORD state, DWORD hint = 0)
{
    SERVICE_STATUS s {};
    s.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s.dwCurrentState = state;
    s.dwWaitHint = hint;
    if (state == SERVICE_RUNNING)
        s.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_POWEREVENT;
    SetServiceStatus(status_handle, &s);
}

DWORD WINAPI Control(DWORD control, DWORD event, void*, void*)
{
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
    case SERVICE_CONTROL_PRESHUTDOWN:
        Say(SERVICE_STOP_PENDING, 15000);
        SetEvent(service_events.stop);
        return NO_ERROR;
    case SERVICE_CONTROL_POWEREVENT:
        if (event == PBT_APMSUSPEND) {
            // Windows gives a service about two seconds before it sleeps: the fans are back by then
            SetEvent(service_events.sleep);
            WaitForSingleObject(service_events.at_rest, 1800);
        } else if (event == PBT_APMRESUMEAUTOMATIC || event == PBT_APMRESUMESUSPEND) {
            ResetEvent(service_events.sleep);
        }
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE: return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

void WINAPI ServiceMain(DWORD, wchar_t**)
{
    service_events = { CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr) };
    status_handle = RegisterServiceCtrlHandlerExW(fansettings::service, Control, nullptr);
    if (!status_handle)
        return;
    Say(SERVICE_RUNNING);
    if (service_events.stop && service_events.sleep && service_events.at_rest) {
        const auto host = RealHost(service_program);
        RunGuard(*host, service_events);
    }
    Say(SERVICE_STOPPED);
}

} // namespace

std::unique_ptr<Host> RealHost(const std::wstring& program) { return std::make_unique<RegistryHost>(program); }

Outcome Unlock(const Printer& print)
{
    const Look look = LookNow();
    if (!look.found) {
        print(L"No chip whose fans can be set answered here (an ITE chip, through PawnIO and OpenRGB's LpcIO.bin). Fan control stays locked.");
        return Outcome::NothingToTake;
    }
    if (!look.read) {
        print(L"The chip didn't answer this time, or another program holds the bus. Run this again. Fan control stays locked.");
        return Outcome::NothingToTake;
    }
    wchar_t line[160];
    swprintf(line, 160, L"Chip ITE IT%04X, CPU %d C. The fans it knows on this mainboard:", unsigned(look.chip), look.degrees);
    print(line);
    int yes = 0;
    bool board_known = false;
    for (const Offer& o : look.offers) {
        yes += o.why == Offer::Why::Yes;
        board_known |= o.why != Offer::Why::BoardUnknown;
        swprintf(line, 160, L"  fan %u (%ls), %d RPM: %ls", o.index + 1u, o.cpu ? L"CPU" : o.why == Offer::Why::Pump ? L"pump" : L"case",
                 o.rpm == memsensors::no_rpm ? 0 : int(o.rpm), WhyText(o.why));
        print(line);
    }
    if (!board_known) {
        print(L"Which fan is on which header isn't known for this mainboard. Fan control stays locked.");
        return Outcome::NothingToTake;
    }
    if (!Key(fansettings::key, read_write, true).SetNumber(fansettings::unlocked, 1))
        return Outcome::NotSaved;
    print(L"Fan control is unlocked. No fan was changed.");
    if (!yes) {
        print(L"None can be taken now. Close other fan programs (FanControl and the like), wait a few seconds and run this again.");
        return Outcome::NothingToTake;
    }
    if (!SensorsOn())
        print(L"Switch on \"Memory temperatures and CPU fan\" in Lightswitch's menu before you go on.");
    print(L"Next: lsw-sensors fans-quieter or fans-cooler (also in Lightswitch's menu, under Case and CPU fans).");
    print(L"Back to the board: fans-board. See what it does: fans-status. Off for good: fans-lock.");
    return Outcome::Done;
}

Outcome Lock()
{
    const Outcome removed = RemoveService();
    const Outcome back = Leftovers();
    if (back != Outcome::Done)
        return back; // the note stays, and with it the way back
    if (removed != Outcome::Done) {
        // (what is left of it does nothing from now on)
        Key(fansettings::key, KEY_SET_VALUE).SetNumber(fansettings::unlocked, 0);
        return removed;
    }
    {
        /* While another fan program may still put our values back, the note stays for the helper's reader. It
         * goes at the next start of Windows, and with the key when Lightswitch is removed. */
        Note note;
        const Key k(fansettings::key, read_write);
        if (RealHost({})->Notes().Load(note)) {
            RegDeleteValueW(k.h, fansettings::profile);
            RegDeleteValueW(k.h, fansettings::other_program);
            const LSTATUS locked = RegDeleteValueW(k.h, fansettings::unlocked);
            return locked == ERROR_SUCCESS || locked == ERROR_FILE_NOT_FOUND ? Outcome::Done : Outcome::NotSaved;
        }
    }
    const LSTATUS gone = RegDeleteTreeW(HKEY_LOCAL_MACHINE, fansettings::key);
    if (gone == ERROR_SUCCESS || gone == ERROR_FILE_NOT_FOUND)
        return Outcome::Done;
    return Outcome::NotSaved;
}

Outcome Choose(Profile profile, const std::wstring& program)
{
    if (profile != Profile::Board) {
        if (!IsUnlocked())
            return Outcome::Locked;
        if (!SensorsOn())
            return Outcome::SensorsOff;
        // Ours back first. When none can be taken then (another fan program has them all), that is said now
        // rather than promised and quietly not done, and the board stays chosen. (When they couldn't be given
        // back, the service is started all the same: its guard goes on trying)
        StopNow();
        const bool back = Leftovers() == Outcome::Done;
        if (const Look look = back ? LookNow() : Look(); look.read && !AnyFor(look.offers)) {
            const Outcome board = Choose(Profile::Board, program);
            return board == Outcome::Done ? Outcome::NothingToTake : board;
        }
    }
    {
        const Key k(fansettings::key, read_write, profile != Profile::Board);
        if (!k.h && profile == Profile::Board)
            return RemoveService(); // never used here
        if (!k.SetNumber(fansettings::profile, DWORD(profile)))
            return Outcome::NotSaved;
        RegDeleteValueW(k.h, fansettings::other_program);
    }
    if (profile != Profile::Board) {
        // (a choice made by hand isn't one of the starts in a row that are counted)
        const Key now = NowKey();
        if (now.h)
            RegDeleteValueW(now.h, L"Starts");
        return StartNow(program);
    }
    const Outcome removed = RemoveService();
    const Outcome back = Leftovers();
    return back != Outcome::Done ? back : removed;
}

Outcome Suspend()
{
    const Outcome removed = RemoveService();
    const Outcome back = Leftovers();
    return back != Outcome::Done ? back : removed;
}

Outcome Resume(const std::wstring& program)
{
    const Key k(fansettings::key, KEY_QUERY_VALUE);
    const uint64_t p = k.Number(fansettings::profile);
    if (k.Number(fansettings::unlocked) != 1 || (p != 1 && p != 2))
        return Outcome::Done;
    return StartNow(program);
}

void Status(const Printer& print)
{
    const Key k(fansettings::key, KEY_QUERY_VALUE);
    if (k.Number(fansettings::unlocked) != 1) {
        print(L"Fan control is locked: the board runs its fans.");
        return;
    }
    const uint64_t p = k.Number(fansettings::profile);
    print(std::wstring(L"Chosen: ") + (p == 1 ? L"Quieter" : p == 2 ? L"Cooler" : L"Board decides")
          + (k.Number(fansettings::other_program) ? L" (left alone: another program sets the fans)" : L""));
    const Key now(fansettings::now_key, KEY_QUERY_VALUE);
    const std::wstring state = now.Text(fansettings::state, REG_SZ), history = now.Text(fansettings::history, REG_MULTI_SZ);
    print(L"Now: " + (state.empty() ? std::wstring(L"the board runs its fans") : state));
    if (Note note; RealHost({})->Notes().Load(note) && note.AnyOurs())
        print(L"The board's own settings are stored, to give the fans back from.");
    if (!history.empty())
        print(L"Since Windows started:");
    for (size_t at = 0; at < history.size();) {
        const size_t end = std::min(history.find(L'\0', at), history.size());
        print(L"  " + history.substr(at, end - at));
        at = end + 1;
    }
}

int RunService(const std::wstring& program)
{
    service_program = program;
    wchar_t name[] = L"LightswitchFans";
    const SERVICE_TABLE_ENTRYW table[] = { { name, ServiceMain }, { nullptr, nullptr } };
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}

} // namespace fans
