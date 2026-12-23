// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* The calls are Windows' own Core Audio APIs as Microsoft documents them (Loopback Recording,
 * IAudioSessionManager2, IMMNotificationClient on learn.microsoft.com). */
#include "MusicSampler.hpp"

#include "WinSdk.h"

#include "Log.hpp"

#include <atomic>
#include <optional>
#include <string>

#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <objbase.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace music {

namespace {

// (as in ksmedia.h, which would bring in more than is needed)
constexpr GUID subtype_pcm = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
constexpr GUID subtype_float = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

Format FormatOf(const WAVEFORMATEX& w)
{
    Format f { w.nSamplesPerSec, w.nChannels, Sample::Unknown };
    bool is_float = w.wFormatTag == WAVE_FORMAT_IEEE_FLOAT, is_pcm = w.wFormatTag == WAVE_FORMAT_PCM;
    if (w.wFormatTag == WAVE_FORMAT_EXTENSIBLE && w.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        const auto& x = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(w);
        is_float = IsEqualGUID(x.SubFormat, subtype_float);
        is_pcm = IsEqualGUID(x.SubFormat, subtype_pcm);
    }
    if (is_float && w.wBitsPerSample == 32)
        f.sample = Sample::Float32;
    else if (is_pcm)
        f.sample = w.wBitsPerSample == 16 ? Sample::Int16
            : w.wBitsPerSample == 24      ? Sample::Int24
            : w.wBitsPerSample == 32      ? Sample::Int32
                                          : Sample::Unknown;
    if (w.nBlockAlign != f.Bytes() * w.nChannels)
        f.sample = Sample::Unknown;
    return f;
}

/// What Windows' callbacks set and the thread waits for
struct Events
{
    HANDLE quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE device = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE players = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE sound = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<bool> new_session { false };
    std::atomic<bool> cut_off { false }; ///< a session was ended by Windows: all of them may be dead
    ~Events()
    {
        for (HANDLE h : { quit, device, players, sound })
            if (h)
                CloseHandle(h);
    }
    bool Valid() const { return quit && device && players && sound; }
};

/// Everything Windows tells: another default output, an app's session that came, began to play,
/// stopped, or was cut off
class Listener final : public IMMNotificationClient, public IAudioSessionNotification, public IAudioSessionEvents
{
    std::atomic<ULONG> refs { 1 };
    std::shared_ptr<Events> events;
    ~Listener() = default;

public:
    explicit Listener(std::shared_ptr<Events> e) : events(std::move(e)) { }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
    {
        if (!object)
            return E_POINTER;
        if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IMMNotificationClient)))
            *object = static_cast<IMMNotificationClient*>(this);
        else if (IsEqualIID(iid, __uuidof(IAudioSessionNotification)))
            *object = static_cast<IAudioSessionNotification*>(this);
        else if (IsEqualIID(iid, __uuidof(IAudioSessionEvents)))
            *object = static_cast<IAudioSessionEvents*>(this);
        else {
            *object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eConsole)
            SetEvent(events->device);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl*) override
    {
        events->new_session = true;
        SetEvent(events->players);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState) override
    {
        SetEvent(events->players);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason) override
    {
        events->cut_off = true;
        SetEvent(events->device);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float, BOOL, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float*, DWORD, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
};

class WasapiSource final : public Source
{
public:
    ~WasapiSource() override
    {
        Close();
        ForgetEnumerator();
    }

    Opened Open(Format& format) override
    {
        Close();
        if (!events->Valid())
            return Refused(E_OUTOFMEMORY);
        // (a new one each time: one from before the audio service restarted tells nothing any more)
        ForgetEnumerator();
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
        if (FAILED(hr))
            return Refused(hr);
        listener.Attach(new Listener(events));
        if (FAILED(hr = enumerator->RegisterEndpointNotificationCallback(listener.Get()))) {
            listener.Reset();
            return Refused(hr);
        }
        events->cut_off = false;
        // An output, never a microphone
        device.Reset();
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) {
            Say("there is no output device", hr);
            return Opened::None;
        }
        if (FAILED(hr))
            return Refused(hr);
        id = IdOf(device.Get());
        if (FAILED(hr = Listen()))
            return Refused(hr);
        format = this->format;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                       reinterpret_cast<void**>(manager.GetAddressOf())))
            && FAILED(manager->RegisterSessionNotification(listener.Get())))
            manager.Reset();
        events->new_session = true;
        said = S_OK;
        return Opened::Yes;
    }

    void Close() override
    {
        ForgetSessions();
        if (manager)
            manager->UnregisterSessionNotification(listener.Get());
        manager.Reset();
        Hold();
        device.Reset();
    }

    bool Good() override
    {
        // (the audio service may be back already, with nothing left of what it was asked before)
        if (events->cut_off)
            return false;
        ComPtr<IAudioSessionEnumerator> list;
        if (!client && manager && FAILED(manager->GetSessionEnumerator(&list)))
            return false;
        // (while no app plays there is only the device to look at)
        UINT32 padding = 0;
        DWORD state = 0;
        if (client ? FAILED(client->GetCurrentPadding(&padding))
                   : !device || FAILED(device->GetState(&state)) || state != DEVICE_STATE_ACTIVE)
            return false;
        ComPtr<IMMDevice> now;
        return enumerator && SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &now)) && IdOf(now.Get()) == id;
    }

    Woke Wait(unsigned ms, bool sound) override
    {
        const HANDLE handles[] = { events->quit, events->device, events->players, events->sound };
        if (!events->Valid()) { // (no memory for them: nothing was opened either)
            Sleep(std::min(ms, 100u));
            return Woke::Time;
        }
        switch (WaitForMultipleObjects(sound ? 4 : 3, handles, FALSE, ms == forever_ms ? INFINITE : ms)) {
        case WAIT_OBJECT_0: return Woke::Quit;
        case WAIT_OBJECT_0 + 1: return Woke::Device;
        case WAIT_OBJECT_0 + 2: return Woke::Players;
        case WAIT_OBJECT_0 + 3: return Woke::Sound;
        default: return Woke::Time;
        }
    }

    bool Read(std::vector<float>& pairs) override
    {
        if (!capture)
            return false;
        UINT32 packet = 0;
        // (bounded: a whole buffer is some thirty packets)
        for (int i = 0; i < 200; i++) {
            if (FAILED(capture->GetNextPacketSize(&packet)))
                return false;
            if (packet == 0)
                return true;
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            HRESULT hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr))
                return false;
            if (hr == AUDCLNT_S_BUFFER_EMPTY)
                return true;
            if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data)
                pairs.resize(pairs.size() + size_t(frames) * 2, 0.f);
            else
                ToPairs(data, frames, format, pairs);
            capture->ReleaseBuffer(frames);
        }
        return true;
    }

    bool Playing() override
    {
        if (!manager)
            return true;
        if (events->new_session.exchange(false)) {
            ForgetSessions();
            ComPtr<IAudioSessionEnumerator> list;
            int count = 0;
            if (FAILED(manager->GetSessionEnumerator(&list)) || FAILED(list->GetCount(&count))) {
                events->new_session = true;
                return true;
            }
            for (int i = 0; i < count; i++) {
                ComPtr<IAudioSessionControl> control;
                ComPtr<IAudioSessionControl2> more;
                DWORD pid = 0;
                if (FAILED(list->GetSession(i, &control)))
                    continue;
                // (its own listening is a session as well)
                if (SUCCEEDED(control.As(&more)) && SUCCEEDED(more->GetProcessId(&pid)) && pid == GetCurrentProcessId())
                    continue;
                if (SUCCEEDED(control->RegisterAudioSessionNotification(listener.Get())))
                    sessions.push_back(control);
            }
        }
        for (const auto& s : sessions) {
            AudioSessionState state = AudioSessionStateInactive;
            if (SUCCEEDED(s->GetState(&state)) && state == AudioSessionStateActive)
                return true;
        }
        return false;
    }

    /// (the stream is let go altogether: nothing of it is left that could hold the device)
    void Hold() override
    {
        if (own)
            own->UnregisterAudioSessionNotification(listener.Get());
        own.Reset();
        if (client)
            client->Stop();
        capture.Reset();
        client.Reset();
        if (events->sound)
            ResetEvent(events->sound);
    }

    /// (false too when the device's format is another one by now: it is opened anew then)
    bool Go() override
    {
        const Format was = format;
        return device && SUCCEEDED(Listen()) && format == was;
    }

    void Quit() override { SetEvent(events->quit); }

    void Log(const std::string& line) override { hdrlog::Write("Lighting: %s", line.c_str()); }

private:
    /// The stream that hears what the device plays
    HRESULT Listen()
    {
        Hold();
        ComPtr<IAudioClient> c;
        HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(c.GetAddressOf()));
        WAVEFORMATEX* mix = nullptr;
        if (FAILED(hr) || FAILED(hr = c->GetMixFormat(&mix)))
            return hr;
        format = FormatOf(*mix);
        // Not to be shown in the volume mixer: there is nothing to turn down
        const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_NOPERSIST
            | AUDCLNT_SESSIONFLAGS_DISPLAY_HIDE;
        constexpr REFERENCE_TIME buffer = 3000000; // 300 ms
        hr = format.Valid() ? c->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, buffer, 0, mix, nullptr) : AUDCLNT_E_UNSUPPORTED_FORMAT;
        CoTaskMemFree(mix);
        ComPtr<IAudioCaptureClient> read;
        if (FAILED(hr) || FAILED(hr = c->SetEventHandle(events->sound)) || FAILED(hr = c->GetService(IID_PPV_ARGS(&read)))
            || FAILED(hr = c->Start()))
            return hr;
        client = c;
        capture = read;
        // (told when this stream is cut off: another format, a program that takes the device for itself)
        if (SUCCEEDED(client->GetService(IID_PPV_ARGS(&own))) && FAILED(own->RegisterAudioSessionNotification(listener.Get())))
            own.Reset();
        return S_OK;
    }

    static std::wstring IdOf(IMMDevice* device)
    {
        LPWSTR text = nullptr;
        if (!device || FAILED(device->GetId(&text)) || !text)
            return {};
        std::wstring s = text;
        CoTaskMemFree(text);
        return s;
    }

    void ForgetSessions()
    {
        for (const auto& s : sessions)
            s->UnregisterAudioSessionNotification(listener.Get());
        sessions.clear();
    }

    void ForgetEnumerator()
    {
        if (enumerator && listener)
            enumerator->UnregisterEndpointNotificationCallback(listener.Get());
        listener.Reset();
        enumerator.Reset();
    }

    /// One line in the log for each new reason, not one for every try
    void Say(const char* what, HRESULT hr)
    {
        if (hr != said)
            hdrlog::Write("Lighting: no sound for the lights to follow: %s (0x%08lX)", what, static_cast<unsigned long>(hr));
        said = hr;
    }

    Opened Refused(HRESULT hr)
    {
        Say(hr == AUDCLNT_E_DEVICE_IN_USE                                         ? "a program has the output for itself"
                : hr == AUDCLNT_E_SERVICE_NOT_RUNNING || hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)
                ? "Windows' audio service is not running"
                : "Windows doesn't let anybody listen to the output",
            hr);
        return Opened::Refused;
    }

    std::shared_ptr<Events> events = std::make_shared<Events>();
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<Listener> listener;
    ComPtr<IMMDevice> device;
    std::wstring id;
    Format format;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioSessionControl> own;
    ComPtr<IAudioSessionManager2> manager;
    std::vector<ComPtr<IAudioSessionControl>> sessions;
    HRESULT said = S_OK;
};

} // namespace

std::unique_ptr<Source> SystemSound()
{
    return std::make_unique<WasapiSource>();
}

//---------------------------------------------------------------------------

/// What the thread and the rest share. Held by both, so a thread that hangs in Windows' audio
/// service can be left behind.
struct Sampler::State
{
    std::unique_ptr<Source> source; ///< taken away by the thread as it ends (changed_mutex)
    unsigned give_up_ms = 0;
    std::atomic<bool> quit { false }, failed { false };
    std::mutex levels_mutex;
    std::shared_ptr<const Levels> levels = std::make_shared<const Levels>(); // (the glow, until there is more)
    /* `changed` is called under this lock, so that it isn't called any more once it is taken away.
     * A lock of its own: the caller may hold its own lock while it asks for the levels */
    std::mutex changed_mutex;
    std::function<void()> changed;

    void Changed()
    {
        std::lock_guard lock(changed_mutex);
        if (changed)
            changed();
    }
};

Sampler::Sampler(std::function<void()> changed, Maker maker, unsigned give_up_ms)
    : changed(std::move(changed)), maker(std::move(maker)), give_up_ms(give_up_ms)
{
}

Sampler::~Sampler()
{
    Run(false);
}

bool Sampler::Running() const
{
    std::lock_guard lock(mutex);
    return state != nullptr;
}

std::shared_ptr<const Levels> Sampler::Latest() const
{
    std::shared_ptr<State> s;
    {
        std::lock_guard lock(mutex);
        s = state;
    }
    if (!s)
        return nullptr;
    std::lock_guard lock(s->levels_mutex);
    return s->levels;
}

bool Sampler::Failed() const
{
    std::lock_guard lock(mutex);
    return state && state->failed;
}

void Sampler::Run(bool on)
{
    if (on == Running())
        return;
    if (on) {
        auto s = std::make_shared<State>();
        s->source = maker();
        s->changed = changed;
        s->give_up_ms = give_up_ms;
        thread = std::thread([s] { Loop(*s); });
        std::lock_guard lock(mutex);
        state = s;
        return;
    }
    std::shared_ptr<State> s;
    {
        std::lock_guard lock(mutex);
        s = std::exchange(state, nullptr);
    }
    Tell(*s);
    // (the lights don't wait for an audio service that hangs)
    if (WaitForSingleObject(static_cast<HANDLE>(thread.native_handle()), 1000) == WAIT_OBJECT_0) {
        thread.join();
    } else {
        std::lock_guard lock(s->changed_mutex);
        if (s->source)
            s->source->Log("Windows' audio service doesn't answer; the thread that listened is left behind");
        thread.detach();
    }
}

/// Tells the thread to end
void Sampler::Tell(State& state)
{
    state.quit = true;
    std::lock_guard lock(state.changed_mutex);
    state.changed = nullptr;
    if (state.source)
        state.source->Quit();
}

void Sampler::Quit()
{
    std::shared_ptr<State> s;
    {
        std::lock_guard lock(mutex);
        s = state;
    }
    if (s)
        Tell(*s);
}

void Sampler::Loop(State& state)
{
    using Woke = Source::Woke;
    SetThreadDescription(GetCurrentThread(), L"Lightswitch music");
    // (at the usual priority: it does little, and on a busy PC the lights would freeze otherwise)
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    Source& source = *state.source;

    Format format;
    std::optional<Analyzer> analyzer;
    std::vector<float> pairs;
    bool open = false;
    bool held = false;            // listening has stopped: no app plays
    bool was_moving = false;
    uint64_t next_try = 0, failing_since = 0, last_sound = 0, last_step = GetTickCount64();
    uint64_t next_look = 0;       // when to see whether any app plays, while the lights rest
    unsigned tries = 0;
    /* A device can open well and then only fail. The first time it is opened again at once; from
     * the second time in a row on it is given a pause, and counts as working only after a second */
    uint64_t opened_at = 0;
    unsigned soon_lost = 0;

    auto moving = [&] { return analyzer && analyzer->Now().moving; };
    auto lose = [&](uint64_t now) {
        source.Close();
        open = held = false;
        soon_lost = now - opened_at < 1000 ? soon_lost + 1 : 0;
        next_try = soon_lost < 2 ? now : now + 500;
        if (soon_lost >= 2 && !failing_since)
            failing_since = now;
    };
    auto works = [&] {
        failing_since = 0;
        if (state.failed.exchange(false))
            state.Changed();
    };
    while (!state.quit) {
        uint64_t now = GetTickCount64();
        if (!open && now >= next_try) {
            auto opened = source.Open(format);
            if (opened == Source::Opened::Yes && !format.Valid())
                opened = Source::Opened::Refused;
            now = GetTickCount64();
            if (opened == Source::Opened::Yes) {
                if (soon_lost < 2 && (!failing_since || state.failed))
                    source.Log("following the sound that is played (" + std::to_string(format.rate) + " Hz, " + std::to_string(format.channels)
                               + " channels)");
                open = true;
                held = false;
                tries = 0;
                opened_at = now;
                last_sound = now;
                next_look = now + 500;
                // (another rate: its own analyzer. The lights go on from where they are either way.)
                if (!analyzer) {
                    analyzer.emplace(format.rate);
                } else if (analyzer->Rate() != format.rate) {
                    Analyzer next(format.rate);
                    next.GoOnFrom(*analyzer);
                    analyzer = std::move(next);
                }
                if (soon_lost < 2)
                    works();
            } else {
                source.Close();
                soon_lost = 0;
                if (!failing_since)
                    failing_since = now;
                tries++;
                // A device that is being set up is there in a moment. Windows says when one comes
                // where there was none, but not when a program lets go of one.
                next_try = now + (tries <= 6 ? 500 : opened == Source::Opened::None ? 60000 : tries <= 40 ? 2000 : 5000);
            }
        }
        if (failing_since && !state.failed && now - failing_since >= state.give_up_ms) {
            state.failed = true;
            state.Changed();
        }

        // ---- Sleep until there is something to do
        Woke woke;
        if (!open) {
            uint64_t until = next_try;
            if (!state.failed)
                until = std::min(until, failing_since + state.give_up_ms);
            unsigned ms = unsigned(until > now ? until - now : 0);
            woke = source.Wait(moving() ? std::min(ms, 40u) : ms, false);
        } else if (held) {
            woke = source.Wait(60000, false); // (once a minute: is that still the device?)
        } else {
            /* Windows has a little sound every 10 ms: taken in helpings of 20, and of 100 while an
             * app plays nothing but silence */
            woke = source.Wait(moving() ? 18 : 90, false);
            if (woke == Woke::Time)
                woke = source.Wait(moving() ? 40 : unsigned(std::clamp<int64_t>(int64_t(next_look - GetTickCount64()), 0, soon_lost ? 1000 : 60000)),
                                   true);
        }
        if (woke == Woke::Quit || state.quit)
            break;
        now = GetTickCount64();
        if (woke == Woke::Device) {
            if (!open) {
                // (it may need a moment more to be ready: tried in quick steps again)
                tries = 0;
                if (soon_lost < 2)
                    next_try = now;
            } else if (!source.Good())
                lose(now);
        } else if (open && woke == Woke::Time && (held || !moving()) && !source.Good()) {
            lose(now);
        } else if (woke == Woke::Players) {
            if (!held) {
                next_look = now;
            } else if (source.Playing()) {
                held = false;
                next_look = now + 5000;
                if (!source.Go())
                    lose(now);
            }
        }

        // ---- What has come, or how long nothing has
        if (open && !held) {
            pairs.clear();
            if (!source.Read(pairs)) {
                lose(now);
            } else if (!pairs.empty()) {
                analyzer->Hear(pairs.data(), pairs.size() / 2);
                last_sound = last_step = now;
            }
        }
        if (now - last_sound >= 80 && moving()) {
            analyzer->Rest(float(now - last_step) / 1000.f);
            last_step = now;
        }
        if (!moving())
            last_step = now;
        if (moving() || was_moving) {
            auto next = std::make_shared<const Levels>(analyzer->Now());
            std::lock_guard lock(state.levels_mutex);
            state.levels = std::move(next);
        }
        if (moving() != was_moving) {
            was_moving = moving();
            next_look = now + 500;
            state.Changed();
        }
        // Nothing to hear, and no app has a stream open: the listening stops until one does
        if (open && !held && !moving() && now >= next_look) {
            next_look = now + 60000; // (Windows says when that changes)
            if (!source.Playing()) {
                source.Hold();
                held = true;
                if (source.Playing()) { // (one began just then)
                    held = false;
                    if (!source.Go())
                        lose(now);
                }
            }
        }
        if (open && soon_lost && (held || now - opened_at >= 1000)) {
            soon_lost = 0;
            works();
        }
    }
    source.Close();
    {
        std::unique_ptr<Source> gone;
        {
            std::lock_guard lock(state.changed_mutex);
            gone = std::move(state.source);
        }
    } // (let go on this thread, before COM goes)
    if (com)
        CoUninitialize();
}

} // namespace music
