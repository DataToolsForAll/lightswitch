#ifndef BRIGHTNESS_HPP_
#define BRIGHTNESS_HPP_

#include "WinSdk.h"
#include "DisplayHdr.h"
#include "Settings.hpp"

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace brightness {

/// How brightness is controlled for a display
enum class Method
{
    /// No way to control brightness
    None,
    /// Built-in display, via WMI (same as the Windows brightness slider)
    WMI,
    /// External monitor, via DDC/CI (monitor backlight)
    DDC,
    /// "SDR content brightness" (HDR mode only)
    SdrWhite,
};

/// State of a single display
struct DisplayState
{
    /// Stable key identifying the display
    std::wstring key;
    /// Display name
    std::wstring name;
    bool internal = false;
    hdrctl::State hdr_state = hdrctl::State::Unavailable;
    Method method = Method::None;
    /// Brightness in percent, if known
    std::optional<int> percent;
    /// SDR white level, if method is SdrWhite
    float nits = 0;
};

/**
 * Brightness control service.
 * All (potentially slow) hardware access happens on a worker thread.
 * When the state changes a message is posted to the notification window.
 * Brightness changes are coalesced, ie only the latest requested value is applied,
 * so dragging a slider stays smooth even with slow DDC/CI monitors.
 */
class Service
{
public:
    Service(HWND notify_wnd, UINT notify_msg);
    ~Service();

    /// Request re-detection of displays and re-reading brightness values.
    void Refresh(bool redetect);
    /// Set brightness of a display
    void SetBrightness(const std::wstring& key, int percent);
    /// Set brightness of all displays
    void SetBrightnessAll(int percent);
    /// Change what the slider controls in HDR mode
    void SetHDRMode(HDRBrightnessMode mode);

    /// Get current state of all displays
    std::vector<DisplayState> GetState() const;
    /// Whether display detection finished at least once
    bool IsReady() const;

private:
    HWND notify_wnd;
    UINT notify_msg;

    struct Worker;
    std::unique_ptr<Worker> worker;

    mutable std::mutex mutex;
    std::condition_variable cond;
    bool quit = false;
    bool want_redetect = true;
    bool want_refresh = true;
    HDRBrightnessMode hdr_mode;
    std::map<std::wstring, int> pending; // key -> percent
    std::optional<int> pending_all;
    std::vector<DisplayState> state;
    bool ready = false;

    std::thread thread;

    void ThreadFunc();
    void PublishState(std::vector<DisplayState> new_state);
};

} // namespace brightness

#endif // BRIGHTNESS_HPP_
