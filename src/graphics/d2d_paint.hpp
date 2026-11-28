#pragma once

#include <windows.h>

#include <d2d1_1.h>
#include <wrl/client.h>

namespace segah {

inline D2D1_COLOR_F Color(int r, int g, int b, float alpha = 1.0F) {
    return D2D1::ColorF(static_cast<float>(r) / 255.0F, static_cast<float>(g) / 255.0F,
                        static_cast<float>(b) / 255.0F, alpha);
}

// Windows 11 Fluent Design palette resolved from the live system theme
// (Light/Dark taskbar theme, transparency setting, and Windows accent color).
struct WindowsTheme {
    bool dark = false;
    bool transparency = true;

    // Flyout surfaces matching the Windows 11 taskbar calendar flyout:
    // header/footer bands sit on a subtly tinted surface while the main body
    // uses the primary flyout surface.
    D2D1_COLOR_F surfaceBody{};
    D2D1_COLOR_F surfaceBand{};
    D2D1_COLOR_F surfaceBorder{};
    D2D1_COLOR_F divider{};
    D2D1_COLOR_F shadowColor{};

    // Nested cards and interactive WinUI 3 controls.
    D2D1_COLOR_F cardFill{};
    D2D1_COLOR_F cardBorder{};
    D2D1_COLOR_F controlFill{};
    D2D1_COLOR_F controlFillHover{};
    D2D1_COLOR_F controlBorder{};
    D2D1_COLOR_F subtleHover{};

    // Text hierarchy.
    D2D1_COLOR_F textPrimary{};
    D2D1_COLOR_F textSecondary{};
    D2D1_COLOR_F textTertiary{};

    // Windows accent colors for the active day circle and hyperlinks.
    D2D1_COLOR_F accentFill{};
    D2D1_COLOR_F accentText{};
    D2D1_COLOR_F accentTextHover{};
    D2D1_COLOR_F textOnAccent{};

    // Semantic WinUI 3 status tokens.
    D2D1_COLOR_F holidayText{};
    D2D1_COLOR_F holidayBadgeFill{};
    D2D1_COLOR_F holidayFill{};
    D2D1_COLOR_F textOnHoliday{};
    D2D1_COLOR_F cautionFill{};
    D2D1_COLOR_F cautionBorder{};
    D2D1_COLOR_F cautionText{};
    D2D1_COLOR_F successText{};
};

// Queries the current Windows Light/Dark taskbar theme, transparency setting,
// and system accent palette.
WindowsTheme QueryWindowsTheme();

// Draws a soft multi-layered Windows 11 flyout drop shadow behind bodyRect.
void DrawFlyoutShadow(ID2D1DeviceContext* context, const D2D1_RECT_F& bodyRect, float radius,
                      float scale, const WindowsTheme& theme);

// Draws the rounded Windows 11 flyout surface with optional top header and
// bottom footer bands clipped to the card's rounded corners, separated by
// full-width 1px Fluent dividers and framed with the outer flyout stroke.
bool DrawBandedFlyoutSurface(ID2D1DeviceContext* context, ID2D1Factory1* factory,
                             const D2D1_RECT_F& bodyRect, float radius, float headerBottomY,
                             float footerTopY, const WindowsTheme& theme);

}  // namespace segah
