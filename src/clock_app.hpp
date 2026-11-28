#pragma once

#include <windows.h>

#include <vector>

#include "calendar_service.hpp"
#include "graphics_device.hpp"
#include "native_calendar.hpp"
#include "taskbar_clock_locator.hpp"
#include "tooltip_window.hpp"
#include "tray_icon.hpp"

namespace segah {

// Keeps the native taskbar clock untouched. It watches the cursor and opens a
// Windows 11 Fluent popover above the clock with the weekday name, the
// Jalali, Gregorian and Hijri dates and the occasions of the day.
class ClockApp {
public:
    explicit ClockApp(HINSTANCE instance);
    ~ClockApp();

    ClockApp(const ClockApp&) = delete;
    ClockApp& operator=(const ClockApp&) = delete;

    bool Initialize();
    int Run();

    // Set by the installer-launched first run (--after-install): the popover
    // reveals itself once so the user sees the app started, then behaves
    // normally. Cleared by an outside click or by hovering the clock.
    void SetRevealOnStart() { revealOnStart_ = true; }

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK MouseHookProc(int code, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    bool CreateMessageWindow();
    void Shutdown();
    void OnPoll();
    void OnTrayEvent(LPARAM lParam);
    void ShowTrayMenu();
    void AddTrayIcon();
    void ResetHover();
    void DismissForOutsideClick(POINT screenPoint);
    static void SuppressNativeClockTooltip(const ClockPlacement& placement);
    void RefreshPopoverContent(const CalendarSnapshot& snapshot);

    static bool CursorOverClock(const ClockPlacement& placement, POINT cursor);
    static bool TaskbarIsUnderClock(const ClockPlacement& placement);

    // The low-level mouse hook sees the click before the window underneath it,
    // which is what lets an outside click close the cards at once. The hook
    // procedure has no context of its own, so the owner is kept here.
    static ClockApp* mouseHookOwner_;
    HHOOK mouseHook_ = nullptr;

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    HICON icon_ = nullptr;
    UINT taskbarCreatedMessage_ = 0;
    UINT_PTR pollTimerId_ = 0;

    GraphicsDevice graphics_;
    TrayIcon tray_;
    TaskbarClockLocator locator_;
    CalendarService calendar_;
    TooltipWindow tooltip_;

    // Every taskbar the locator currently sees; placement_ is the one the
    // cursor is on (or the last one it was on), which the popover anchors to.
    std::vector<ClockPlacement> placements_;
    ClockPlacement placement_;

    // The popover content only changes when the API snapshot or the local day
    // changes, so it is rebuilt on demand instead of on every poll tick.
    PopoverContent popoverContent_;
    PopoverContent shownContent_;
    CalendarSnapshot contentSnapshot_{};
    Date contentDay_{};
    bool contentDayValid_ = false;

    bool shuttingDown_ = false;
    bool hovering_ = false;
    bool clickSuppressed_ = false;
    bool hasShownContent_ = false;
    bool menuOpen_ = false;
    bool revealOnStart_ = false;
    ULONGLONG lastTrayRetryTick_ = 0;
    ULONGLONG lastTopMostTick_ = 0;
    ULONGLONG hoverSinceTick_ = 0;
};

}  // namespace segah
