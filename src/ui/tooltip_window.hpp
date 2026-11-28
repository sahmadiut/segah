#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "card_motion.hpp"
#include "composition_surface.hpp"
#include "graphics_device.hpp"
#include "native_calendar.hpp"

namespace segah {

// A Windows 11 Fluent flyout popover that opens with the weekday name in the
// top band (with a holiday badge on official holidays), followed by the
// Jalali, Gregorian and Hijri dates beside an accent-colored circular day
// marker and the day's events. Every event opens in the default browser: one with its own page goes to that
// page on time.ir, and one without a page is searched on Google. Rendering is
// done entirely with Direct2D on a DirectComposition surface owned by the
// shared GraphicsDevice, automatically adapting to Windows Light/Dark mode and
// system accent color while leaving the native taskbar untouched.
class TooltipWindow {
public:
    TooltipWindow() = default;
    ~TooltipWindow();

    TooltipWindow(const TooltipWindow&) = delete;
    TooltipWindow& operator=(const TooltipWindow&) = delete;

    bool Create(GraphicsDevice& device, HINSTANCE instance);
    void Destroy();

    bool Show(const PopoverContent& content, const RECT& clock, const RECT& monitor, UINT dpi);
    bool Update(const PopoverContent& content, const RECT& clock, const RECT& monitor, UINT dpi);
    void Hide();
    // Takes the card off the screen at once, with no closing animation, for the
    // moments when another window has to take over immediately.
    void HideNow();
    bool IsVisible() const { return motion_.IsVisible(); }
    // Puts the open card back at the top of the topmost band if another window
    // has slipped above it.
    void EnsureTopMost();
    // Re-renders the open card when the Windows theme or accent color changes.
    void RefreshTheme();

    // True while the popover itself is under the point, so the caller can keep
    // it open while the pointer travels from the clock to one of the links. A
    // positive tolerance also accepts points up to that many pixels outside the
    // card, so a near miss does not close it.
    bool ContainsPoint(POINT point, int tolerance = 0) const;

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    bool Render(const PopoverContent& content, const RECT& clock, const RECT& monitor, UINT dpi);
    void Refresh();
    int HitTestLink(POINT screenPoint) const;
    void HandleMouseMove(POINT screenPoint);
    void HandleClick(POINT screenPoint);
    void Animate();
    void StartAnimationTimer();
    void StopAnimationTimer();

    HWND window_ = nullptr;
    GraphicsDevice* device_ = nullptr;
    HINSTANCE instance_ = nullptr;
    bool classRegistered_ = false;
    CompositionSurface surface_;
    CardMotion motion_;

    int targetX_ = 0;
    int targetY_ = 0;
    int slideDistance_ = 6;
    bool above_ = true;

    int bodyLeft_ = 0;
    int bodyTop_ = 0;
    int bodyWidth_ = 0;
    int bodyHeight_ = 0;
    float radius_ = 8.0F;
    float scale_ = 1.0F;

    // One clickable event row of the rendered card, in client coordinates.
    // url is empty when the occasion has no page of its own, in which case a
    // click searches its text on Google.
    struct LinkHit {
        RECT rect{};
        std::wstring url;
        std::wstring text;
    };
    std::vector<LinkHit> links_;
    int hoveredLink_ = -1;

    PopoverContent lastContent_;
    RECT lastClock_{};
    RECT lastMonitor_{};
    UINT lastDpi_ = 96;
};

}  // namespace segah
