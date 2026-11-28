#include "d2d_paint.hpp"

#include <dwmapi.h>
#include <winreg.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace segah {
namespace {

constexpr wchar_t kPersonalizeKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kAccentKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
constexpr wchar_t kDwmKey[] = L"Software\\Microsoft\\Windows\\DWM";

bool ReadRegistryDword(const wchar_t* subKey, const wchar_t* valueName, DWORD& outValue) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD data = 0;
    DWORD bytes = sizeof(data);
    DWORD type = 0;
    const LONG status = RegQueryValueExW(key, valueName, nullptr, &type,
                                         reinterpret_cast<BYTE*>(&data), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_DWORD || bytes != sizeof(data)) {
        return false;
    }
    outValue = data;
    return true;
}

struct Rgb {
    int r = 0;
    int g = 0;
    int b = 0;
};

D2D1_COLOR_F ToD2D(Rgb rgb, float alpha = 1.0F) {
    return Color(rgb.r, rgb.g, rgb.b, alpha);
}

Rgb MixRgb(Rgb a, Rgb b, float t) {
    const float clamped = std::clamp(t, 0.0F, 1.0F);
    const auto lerpChannel = [clamped](int from, int to) -> int {
        const float value =
            static_cast<float>(from) + ((static_cast<float>(to) - static_cast<float>(from)) * clamped);
        return std::clamp(static_cast<int>(value + 0.5F), 0, 255);
    };
    return {lerpChannel(a.r, b.r), lerpChannel(a.g, b.g), lerpChannel(a.b, b.b)};
}

float RelativeLuminance(const D2D1_COLOR_F& c) {
    return (0.2126F * c.r) + (0.7152F * c.g) + (0.0722F * c.b);
}

struct AccentPalette {
    Rgb light3{153, 235, 255};
    Rgb light2{96, 205, 255};
    Rgb light1{0, 159, 227};
    Rgb base{0, 120, 212};
    Rgb dark1{0, 95, 184};
    Rgb dark2{0, 62, 146};
    Rgb dark3{0, 42, 108};
};

AccentPalette QueryAccentPalette() {
    AccentPalette palette;

    // Windows 10/11 stores the 8-shade Fluent accent ramp as 32 RGBA bytes:
    // [0] Light3, [1] Light2, [2] Light1, [3] Base, [4] Dark1, [5] Dark2, [6] Dark3.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAccentKey, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        std::array<BYTE, 32> raw{};
        DWORD bytes = static_cast<DWORD>(raw.size());
        DWORD type = 0;
        const LONG status =
            RegQueryValueExW(key, L"AccentPalette", nullptr, &type, raw.data(), &bytes);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && type == REG_BINARY && bytes >= 28) {
            const auto entry = [&](size_t index) -> Rgb {
                const size_t offset = index * 4;
                return {static_cast<int>(raw[offset]), static_cast<int>(raw[offset + 1]),
                        static_cast<int>(raw[offset + 2])};
            };
            palette.light3 = entry(0);
            palette.light2 = entry(1);
            palette.light1 = entry(2);
            palette.base = entry(3);
            palette.dark1 = entry(4);
            palette.dark2 = entry(5);
            palette.dark3 = entry(6);
            return palette;
        }
    }

    // Fallback: derive shades from DWM AccentColor (ABGR) or DwmGetColorizationColor (ARGB).
    Rgb base{0, 120, 212};
    bool haveBase = false;
    DWORD accentAbgr = 0;
    if (ReadRegistryDword(kDwmKey, L"AccentColor", accentAbgr)) {
        base = {static_cast<int>(accentAbgr & 0xFFU), static_cast<int>((accentAbgr >> 8U) & 0xFFU),
                static_cast<int>((accentAbgr >> 16U) & 0xFFU)};
        haveBase = true;
    } else {
        DWORD colorization = 0;
        BOOL opaque = FALSE;
        if (SUCCEEDED(DwmGetColorizationColor(&colorization, &opaque))) {
            base = {static_cast<int>((colorization >> 16U) & 0xFFU),
                    static_cast<int>((colorization >> 8U) & 0xFFU),
                    static_cast<int>(colorization & 0xFFU)};
            haveBase = true;
        }
    }
    if (haveBase) {
        const Rgb white{255, 255, 255};
        const Rgb black{0, 0, 0};
        palette.base = base;
        palette.light1 = MixRgb(base, white, 0.22F);
        palette.light2 = MixRgb(base, white, 0.38F);
        palette.light3 = MixRgb(base, white, 0.56F);
        palette.dark1 = MixRgb(base, black, 0.14F);
        palette.dark2 = MixRgb(base, black, 0.28F);
        palette.dark3 = MixRgb(base, black, 0.42F);
    }
    return palette;
}

}  // namespace

WindowsTheme QueryWindowsTheme() {
    WindowsTheme theme;

    DWORD lightTheme = 1;
    if (!ReadRegistryDword(kPersonalizeKey, L"SystemUsesLightTheme", lightTheme)) {
        ReadRegistryDword(kPersonalizeKey, L"AppsUseLightTheme", lightTheme);
    }
    theme.dark = (lightTheme == 0);

    DWORD transparency = 1;
    if (ReadRegistryDword(kPersonalizeKey, L"EnableTransparency", transparency)) {
        theme.transparency = (transparency != 0);
    }

    const AccentPalette accent = QueryAccentPalette();
    const float bodyAlpha = theme.transparency ? 0.965F : 1.0F;
    const float bandAlpha = theme.transparency ? 0.945F : 1.0F;

    if (theme.dark) {
        // Windows 11 Dark Mode taskbar flyout palette.
        theme.surfaceBody = Color(39, 39, 39, bodyAlpha);
        theme.surfaceBand = Color(32, 32, 32, bandAlpha);
        theme.surfaceBorder = Color(255, 255, 255, 0.10F);
        theme.divider = Color(255, 255, 255, 0.085F);
        theme.shadowColor = Color(0, 0, 0, 0.42F);

        theme.cardFill = Color(255, 255, 255, 0.05F);
        theme.cardBorder = Color(255, 255, 255, 0.075F);
        theme.controlFill = Color(255, 255, 255, 0.06F);
        theme.controlFillHover = Color(255, 255, 255, 0.10F);
        theme.controlBorder = Color(255, 255, 255, 0.09F);
        theme.subtleHover = Color(255, 255, 255, 0.065F);

        theme.textPrimary = Color(255, 255, 255);
        theme.textSecondary = Color(207, 207, 207);
        theme.textTertiary = Color(154, 154, 154);

        theme.accentFill = ToD2D(accent.light2);
        theme.accentText = ToD2D(accent.light3);
        theme.accentTextHover = ToD2D(accent.light2);

        theme.holidayText = Color(255, 153, 164);
        theme.holidayBadgeFill = Color(255, 153, 164, 0.14F);
        theme.holidayFill = Color(255, 153, 164);
        theme.textOnHoliday = Color(26, 26, 26);

        theme.cautionFill = Color(67, 53, 25, 0.92F);
        theme.cautionBorder = Color(252, 225, 0, 0.22F);
        theme.cautionText = Color(252, 225, 0);
        theme.successText = Color(108, 203, 95);
    } else {
        // Windows 11 Light Mode taskbar flyout palette.
        theme.surfaceBody = Color(249, 249, 249, bodyAlpha);
        theme.surfaceBand = Color(243, 243, 243, bandAlpha);
        theme.surfaceBorder = Color(0, 0, 0, 0.13F);
        theme.divider = Color(0, 0, 0, 0.08F);
        theme.shadowColor = Color(0, 0, 0, 0.16F);

        theme.cardFill = Color(255, 255, 255, 0.78F);
        theme.cardBorder = Color(0, 0, 0, 0.075F);
        theme.controlFill = Color(255, 255, 255, 0.85F);
        theme.controlFillHover = Color(249, 249, 249, 0.95F);
        theme.controlBorder = Color(0, 0, 0, 0.11F);
        theme.subtleHover = Color(0, 0, 0, 0.045F);

        theme.textPrimary = Color(26, 26, 26);
        theme.textSecondary = Color(96, 96, 96);
        theme.textTertiary = Color(138, 138, 138);

        theme.accentFill = ToD2D(accent.dark1);
        theme.accentText = ToD2D(accent.dark2);
        theme.accentTextHover = ToD2D(accent.dark1);

        theme.holidayText = Color(196, 43, 28);
        theme.holidayBadgeFill = Color(196, 43, 28, 0.10F);
        theme.holidayFill = Color(196, 43, 28);
        theme.textOnHoliday = Color(255, 255, 255);

        theme.cautionFill = Color(255, 244, 206, 0.90F);
        theme.cautionBorder = Color(157, 93, 0, 0.22F);
        theme.cautionText = Color(157, 93, 0);
        theme.successText = Color(15, 123, 15);
    }

    theme.textOnAccent =
        RelativeLuminance(theme.accentFill) > 0.48F ? Color(20, 20, 20) : Color(255, 255, 255);
    return theme;
}

void DrawFlyoutShadow(ID2D1DeviceContext* context, const D2D1_RECT_F& bodyRect, float radius,
                      float scale, const WindowsTheme& theme) {
    if (context == nullptr) {
        return;
    }
    struct ShadowPass {
        float spread;
        float offsetY;
        float weight;
    };
    const ShadowPass passes[] = {
        {10.0F, 6.0F, 0.10F},
        {7.0F, 4.5F, 0.15F},
        {4.5F, 3.0F, 0.20F},
        {2.5F, 1.8F, 0.24F},
        {1.0F, 0.8F, 0.28F},
    };
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> shadowBrush;
    for (const ShadowPass& pass : passes) {
        const float spread = pass.spread * scale;
        const float offsetY = pass.offsetY * scale;
        const D2D1_COLOR_F color = D2D1::ColorF(theme.shadowColor.r, theme.shadowColor.g,
                                                theme.shadowColor.b,
                                                theme.shadowColor.a * pass.weight);
        if (FAILED(context->CreateSolidColorBrush(color, shadowBrush.ReleaseAndGetAddressOf()))) {
            continue;
        }
        const D2D1_RECT_F rect = D2D1::RectF(
            bodyRect.left - spread, bodyRect.top - (spread * 0.45F) + offsetY,
            bodyRect.right + spread, bodyRect.bottom + spread + offsetY);
        const float passRadius = radius + (spread * 0.55F);
        context->FillRoundedRectangle(D2D1::RoundedRect(rect, passRadius, passRadius),
                                      shadowBrush.Get());
    }
}

bool DrawBandedFlyoutSurface(ID2D1DeviceContext* context, ID2D1Factory1* factory,
                             const D2D1_RECT_F& bodyRect, float radius, float headerBottomY,
                             float footerTopY, const WindowsTheme& theme) {
    if (context == nullptr || factory == nullptr) {
        return false;
    }
    const D2D1_ROUNDED_RECT bodyShape = D2D1::RoundedRect(bodyRect, radius, radius);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> bodyBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> bandBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> dividerBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> borderBrush;
    if (FAILED(context->CreateSolidColorBrush(theme.surfaceBody,
                                              bodyBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.surfaceBand,
                                              bandBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.divider,
                                              dividerBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.surfaceBorder,
                                              borderBrush.ReleaseAndGetAddressOf()))) {
        return false;
    }

    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeometry;
    if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(
            bodyShape, clipGeometry.ReleaseAndGetAddressOf())) &&
        clipGeometry != nullptr) {
        D2D1_LAYER_PARAMETERS1 layerParams{};
        layerParams.contentBounds = bodyRect;
        layerParams.geometricMask = clipGeometry.Get();
        layerParams.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
        layerParams.maskTransform = D2D1::Matrix3x2F::Identity();
        layerParams.opacity = 1.0F;
        layerParams.opacityBrush = nullptr;
        layerParams.layerOptions = D2D1_LAYER_OPTIONS1_NONE;

        context->PushLayer(layerParams, nullptr);
        context->FillRectangle(bodyRect, bodyBrush.Get());
        if (headerBottomY > bodyRect.top && headerBottomY < bodyRect.bottom) {
            const D2D1_RECT_F headerRect =
                D2D1::RectF(bodyRect.left, bodyRect.top, bodyRect.right, headerBottomY);
            context->FillRectangle(headerRect, bandBrush.Get());
            const float dividerY = headerBottomY + 0.5F;
            context->DrawLine(D2D1::Point2F(bodyRect.left, dividerY),
                              D2D1::Point2F(bodyRect.right, dividerY), dividerBrush.Get(), 1.0F);
        }
        if (footerTopY > bodyRect.top && footerTopY < bodyRect.bottom) {
            const D2D1_RECT_F footerRect =
                D2D1::RectF(bodyRect.left, footerTopY, bodyRect.right, bodyRect.bottom);
            context->FillRectangle(footerRect, bandBrush.Get());
            const float dividerY = footerTopY + 0.5F;
            context->DrawLine(D2D1::Point2F(bodyRect.left, dividerY),
                              D2D1::Point2F(bodyRect.right, dividerY), dividerBrush.Get(), 1.0F);
        }
        context->PopLayer();
    } else {
        context->FillRoundedRectangle(bodyShape, bodyBrush.Get());
    }

    const D2D1_RECT_F strokeRect = D2D1::RectF(bodyRect.left + 0.5F, bodyRect.top + 0.5F,
                                               bodyRect.right - 0.5F, bodyRect.bottom - 0.5F);
    context->DrawRoundedRectangle(D2D1::RoundedRect(strokeRect, radius, radius), borderBrush.Get(),
                                  1.0F);
    return true;
}

}  // namespace segah
