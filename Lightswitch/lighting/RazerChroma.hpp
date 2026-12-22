// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_RAZERCHROMA_HPP_
#define LIGHTING_RAZERCHROMA_HPP_

#include "../Lang.hpp"

#include <cstdint>
#include <functional>
#include <string>

/**
 * Razer devices via the official Chroma SDK (RzChromaSDK64.dll, installed with Synapse).
 * Synapse keeps owning the devices (macros, DPI, profiles); while Lightswitch holds a Chroma
 * session, Synapse shows Lightswitch's lighting.
 */
class RazerChroma
{
public:
    RazerChroma();
    ~RazerChroma();
    RazerChroma(const RazerChroma&) = delete;
    RazerChroma& operator=(const RazerChroma&) = delete;

    /// Load the SDK and start a session. Safe to call repeatedly.
    bool Init();
    void Shutdown();
    bool IsActive() const { return initialized; }
    /// How it went last: a text (English, "%1" is the error), put into the language in use when shown
    struct Said
    {
        const wchar_t* text = L"";
        long error = 0;
        std::wstring Text() const { return lang::Fill(T(text), { std::to_wstring(error) }); }
    };
    const Said& Status() const { return status; }

    /// Chroma SDK device categories
    enum Category
    {
        Keyboard,
        Mouse,
        Mousepad,
        Headset,
        Keypad,
        ChromaLink,
        CategoryCount
    };
    static const wchar_t* CategoryName(int category);
    static unsigned CategoryLeds(int category);

    /**
     * Set all Razer devices. `color_at` returns the color (0xRRGGBB) for position x in [0,1]
     * across a device, which is used to draw gradients/rainbows.
     */
    bool Apply(const std::function<uint32_t(float x)>& color_at);
    /// Every category, as a set of bits (1 << category)
    static constexpr unsigned AllCategories = (1u << CategoryCount) - 1;
    /**
     * Same, with a per-category color function, sent only to the `categories` given (bits,
     * 1 << category). An effect this session left on a category not given is deleted, so
     * Synapse shows its own lighting there again. When none of the categories given accepts the
     * effect, it goes to every category, as with AllCategories.
     */
    bool Apply(const std::function<uint32_t(int category, float x)>& color_at, unsigned categories = AllCategories);
    /**
     * Synapse and OpenRGB share a lock for talking to Razer devices. Returns true if someone
     * holds it right now (checked for up to 200 ms). If it stays held, Synapse can't update
     * the devices and Chroma effects don't show.
     */
    static bool DeviceLockBusy();
    /// Result of the last effect sent to a category (0 = OK, -1 = never sent)
    long LastResult(int category) const { return last_results[category]; }
    /// All devices one color
    bool ApplySolid(uint32_t rgb);

private:
    void* library = nullptr;
    bool initialized = false;
    bool shutdown_hung = false; ///< the SDK's UnInit never returned: hands off from now on
    Said status;
    unsigned long long last_init_attempt = 0;
    long last_results[CategoryCount] = { -1, -1, -1, -1, -1, -1 };

    struct Api;
    Api* api = nullptr;
};

#endif // LIGHTING_RAZERCHROMA_HPP_
