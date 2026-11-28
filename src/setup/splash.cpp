#include "splash.hpp"

#include <gdiplus.h>
#include <objbase.h>
#include <winreg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <vector>

#include "setup_resources.hpp"

namespace {

constexpr wchar_t kSplashClassName[] = L"SegahSetupSplashWindow";
constexpr UINT kAnimationTimerId = 1;
constexpr UINT WM_SPLASH_PROGRESS = WM_APP + 1;
constexpr UINT WM_SPLASH_FINISH = WM_APP + 2;

constexpr UINT kTimerIntervalMs = 15;
constexpr float kFadeInSeconds = 0.24F;
constexpr float kFadeOutSeconds = 0.20F;

// Card metrics in DIPs, multiplied by the monitor scale.
constexpr float kCardWidthDip = 370.0F;
constexpr float kCardHeightDip = 176.0F;
constexpr float kCardRadiusDip = 8.0F;
constexpr float kPaddingDip = 24.0F;
constexpr float kIconSizeDip = 68.0F;
constexpr float kIconTextGapDip = 16.0F;
constexpr float kTitleFontDip = 28.0F;
constexpr float kSubtitleFontDip = 12.5F;
// Line spacing uses tight GDI text extents, so this is close to a real
// visual gap; internal font leading still adds a pixel or two.
constexpr float kTitleSubtitleGapDip = 3.0F;
constexpr float kBarHeightDip = 5.0F;
constexpr float kBarBottomMarginDip = 22.0F;
constexpr float kBarTopGapDip = 14.0F;

constexpr wchar_t kTitleText[] = L"سه‌گاه";
constexpr wchar_t kSubtitleText[] =
    L"تاریخ خورشیدی، قمری، میلادی به همراه مناسبت‌ها و "
    L"تعطیلات";
constexpr wchar_t kVersionText[] = L"نسخه ۱.۰.۰";

struct ColorRGB {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

struct SplashTheme {
    ColorRGB surface;
    ColorRGB border;
    ColorRGB textPrimary;
    ColorRGB textSecondary;
    ColorRGB track;
    ColorRGB accent;
};

bool ReadSplashRegistryDword(const wchar_t* subKey, const wchar_t* valueName, DWORD& outValue) {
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

SplashTheme QuerySplashTheme() {
    constexpr wchar_t kPersonalizeKey[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    constexpr wchar_t kAccentKey[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
    constexpr wchar_t kDwmKey[] = L"Software\\Microsoft\\Windows\\DWM";

    DWORD lightTheme = 1;
    if (!ReadSplashRegistryDword(kPersonalizeKey, L"SystemUsesLightTheme", lightTheme)) {
        ReadSplashRegistryDword(kPersonalizeKey, L"AppsUseLightTheme", lightTheme);
    }
    const bool dark = (lightTheme == 0);

    ColorRGB accent = dark ? ColorRGB{96, 205, 255} : ColorRGB{0, 95, 184};
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAccentKey, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        std::array<BYTE, 32> raw{};
        DWORD bytes = static_cast<DWORD>(raw.size());
        DWORD type = 0;
        const LONG status =
            RegQueryValueExW(key, L"AccentPalette", nullptr, &type, raw.data(), &bytes);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && type == REG_BINARY && bytes >= 28) {
            const size_t offset = dark ? 4 : 16;  // Light2 in Dark Mode, Dark1 in Light Mode.
            accent = {raw[offset], raw[offset + 1], raw[offset + 2]};
        }
    } else {
        DWORD accentAbgr = 0;
        if (ReadSplashRegistryDword(kDwmKey, L"AccentColor", accentAbgr)) {
            accent = {static_cast<uint8_t>(accentAbgr & 0xFFU),
                      static_cast<uint8_t>((accentAbgr >> 8U) & 0xFFU),
                      static_cast<uint8_t>((accentAbgr >> 16U) & 0xFFU)};
        }
    }

    if (dark) {
        return {{39, 39, 39}, {66, 66, 66}, {255, 255, 255}, {207, 207, 207}, {58, 58, 58}, accent};
    }
    return {{249, 249, 249}, {214, 214, 214}, {26, 26, 26}, {96, 96, 96}, {229, 229, 229}, accent};
}

Gdiplus::Color WithAlpha(ColorRGB color, float alpha) {
    const float a = std::clamp(alpha, 0.0F, 1.0F);
    return Gdiplus::Color(static_cast<BYTE>(a * 255.0F), static_cast<BYTE>(color.r * a),
                          static_cast<BYTE>(color.g * a), static_cast<BYTE>(color.b * a));
}

void MakeRoundRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float radius) {
    const float d = radius * 2.0F;
    path.AddArc(x, y, d, d, 180.0F, 90.0F);
    path.AddArc(x + w - d, y, d, d, 270.0F, 90.0F);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0F, 90.0F);
    path.AddArc(x, y + h - d, d, d, 90.0F, 90.0F);
    path.CloseFigure();
}

SplashWindow* g_instance = nullptr;

}  // namespace

SplashWindow::~SplashWindow() {
    Destroy();
}

bool SplashWindow::Create(HINSTANCE instance) {
    if (hwnd_ != nullptr) {
        return true;
    }
    instance_ = instance;
    g_instance = this;

    Gdiplus::GdiplusStartupInput gdiplusInput{};
    gdiplusInput.GdiplusVersion = 1;
    if (Gdiplus::GdiplusStartup(&gdiplusToken_, &gdiplusInput, nullptr) != Gdiplus::Ok) {
        return false;
    }

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = WndProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kSplashClassName;
    if (RegisterClassExW(&windowClass) == 0) {
        Destroy();
        return false;
    }

    // Create at 1x1 first so the real DPI is known before sizing the card.
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            kSplashClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance,
                            nullptr);
    if (hwnd_ == nullptr) {
        Destroy();
        return false;
    }

    const UINT dpi = GetDpiForWindow(hwnd_);
    scale_ = dpi > 0 ? static_cast<float>(dpi) / 96.0F : 1.0F;
    pixelWidth_ = static_cast<int>(std::lround(kCardWidthDip * scale_));
    pixelHeight_ = static_cast<int>(std::lround(kCardHeightDip * scale_));

    // Center on the monitor that holds the cursor.
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    GetMonitorInfoW(monitor, &monitorInfo);
    const int x = monitorInfo.rcWork.left +
                  (monitorInfo.rcWork.right - monitorInfo.rcWork.left - pixelWidth_) / 2;
    const int y = monitorInfo.rcWork.top +
                  (monitorInfo.rcWork.bottom - monitorInfo.rcWork.top - pixelHeight_) / 2;
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, pixelWidth_, pixelHeight_, SWP_NOACTIVATE);

    InitializeResources();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindowImage();
    lastTick_ = GetTickCount64();
    SetTimer(hwnd_, kAnimationTimerId, kTimerIntervalMs, nullptr);
    return true;
}

void SplashWindow::Destroy() {
    if (hwnd_ != nullptr && IsWindow(hwnd_) != 0) {
        KillTimer(hwnd_, kAnimationTimerId);
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    g_instance = nullptr;
    ShutdownResources();
    if (instance_ != nullptr) {
        UnregisterClassW(kSplashClassName, instance_);
    }
    instance_ = nullptr;
    if (gdiplusToken_ != 0) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
    }
}

void SplashWindow::SetTargetProgress(float progress) {
    if (hwnd_ == nullptr) {
        return;
    }
    const int value = static_cast<int>(std::clamp(progress, 0.0F, 1.0F) * 10000.0F);
    PostMessageW(hwnd_, WM_SPLASH_PROGRESS, static_cast<WPARAM>(value), 0);
}

void SplashWindow::Finish() {
    if (hwnd_ == nullptr) {
        return;
    }
    PostMessageW(hwnd_, WM_SPLASH_FINISH, 0, 0);
}

void SplashWindow::InitializeResources() {
    // 32bpp top-down DIB section; GDI+ treats it as premultiplied ARGB, which
    // is exactly what UpdateLayeredWindow expects.
    memdc_ = CreateCompatibleDC(nullptr);
    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = pixelWidth_;
    bitmapInfo.bmiHeader.biHeight = -pixelHeight_;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;
    dib_ = CreateDIBSection(memdc_, &bitmapInfo, DIB_RGB_COLORS, &dibBits_, nullptr, 0);
    if (dib_ != nullptr) {
        oldBitmap_ = static_cast<HBITMAP>(SelectObject(memdc_, dib_));
    }

    // The splash icon is a high-quality PNG embedded as RCDATA; GDI+ decodes
    // it from an in-memory stream so its alpha channel survives.
    const HRSRC iconResource =
        FindResourceW(instance_, MAKEINTRESOURCEW(segah::setup::kSplashIconResourceId), RT_RCDATA);
    if (iconResource != nullptr) {
        const HGLOBAL iconHandle = LoadResource(instance_, iconResource);
        const DWORD iconSize = SizeofResource(instance_, iconResource);
        const void* iconData = LockResource(iconHandle);
        if (iconData != nullptr && iconSize > 0) {
            HGLOBAL streamMemory = GlobalAlloc(GMEM_MOVEABLE, iconSize);
            if (streamMemory != nullptr) {
                void* const destination = GlobalLock(streamMemory);
                memcpy(destination, iconData, iconSize);
                GlobalUnlock(streamMemory);
                IStream* stream = nullptr;
                if (SUCCEEDED(CreateStreamOnHGlobal(streamMemory, TRUE, &stream)) &&
                    stream != nullptr) {
                    splashIcon_ = Gdiplus::Bitmap::FromStream(stream);
                    stream->Release();
                } else {
                    GlobalFree(streamMemory);
                }
            }
        }
    }

    HRSRC fontResource =
        FindResourceW(instance_, MAKEINTRESOURCEW(segah::setup::kFontResourceId), RT_RCDATA);
    if (fontResource != nullptr) {
        HGLOBAL fontHandle = LoadResource(instance_, fontResource);
        const DWORD fontSize = SizeofResource(instance_, fontResource);
        fontData_ = LockResource(fontHandle);
        if (fontData_ != nullptr && fontSize > 0) {
            fontCollection_ = new Gdiplus::PrivateFontCollection();
            if (fontCollection_->AddMemoryFont(fontData_, fontSize) != Gdiplus::Ok ||
                fontCollection_->GetFamilyCount() == 0) {
                delete fontCollection_;
                fontCollection_ = nullptr;
            }
        }
    }
    WCHAR familyName[LF_FACESIZE] = L"";
    if (fontCollection_ != nullptr && fontCollection_->GetFamilyCount() > 0) {
        Gdiplus::FontFamily family;
        INT found = 0;
        if (fontCollection_->GetFamilies(1, &family, &found) == Gdiplus::Ok && found > 0) {
            family.GetFamilyName(familyName, LF_FACESIZE);
        }
    }
    const bool hasCustomFont = familyName[0] != L'\0';
    if (!hasCustomFont) {
        // Fall back to a system family if the embedded font is unavailable.
        wcscpy_s(familyName, L"Tahoma");
    }
    titleFont_ = new Gdiplus::Font(familyName, kTitleFontDip * scale_, Gdiplus::FontStyleRegular,
                                   Gdiplus::UnitPixel, hasCustomFont ? fontCollection_ : nullptr);
    subtitleFont_ =
        new Gdiplus::Font(familyName, kSubtitleFontDip * scale_, Gdiplus::FontStyleRegular,
                          Gdiplus::UnitPixel, hasCustomFont ? fontCollection_ : nullptr);

    // GDI fonts used only for tight text-extent measurement; GDI+'s
    // MeasureString includes line leading that a negative gap cannot fully
    // cancel, which is why the subtitle used to hover above the title.
    const auto makeHfont = [&](float dipSize) -> HFONT {
        return CreateFontW(-static_cast<int>(std::lround(dipSize * scale_)), 0, 0, 0, FW_NORMAL,
                           FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                           familyName);
    };
    titleHfont_ = makeHfont(kTitleFontDip);
    subtitleHfont_ = makeHfont(kSubtitleFontDip);
}

void SplashWindow::ShutdownResources() {
    delete titleFont_;
    delete subtitleFont_;
    delete fontCollection_;
    titleFont_ = nullptr;
    subtitleFont_ = nullptr;
    fontCollection_ = nullptr;
    fontData_ = nullptr;  // Owned by the module resource; never freed.
    if (titleHfont_ != nullptr) {
        DeleteObject(titleHfont_);
        titleHfont_ = nullptr;
    }
    if (subtitleHfont_ != nullptr) {
        DeleteObject(subtitleHfont_);
        subtitleHfont_ = nullptr;
    }
    delete splashIcon_;
    splashIcon_ = nullptr;
    if (memdc_ != nullptr && dib_ != nullptr) {
        SelectObject(memdc_, oldBitmap_);
        DeleteObject(dib_);
        DeleteDC(memdc_);
        memdc_ = nullptr;
        dib_ = nullptr;
        oldBitmap_ = nullptr;
        dibBits_ = nullptr;
    }
}

void SplashWindow::Paint() {
    if (dibBits_ == nullptr || titleFont_ == nullptr || subtitleFont_ == nullptr) {
        return;
    }
    const float a = alpha_ / 255.0F;
    const float s = scale_;

    // Start from a fully transparent frame, then composite normally so
    // antialiased edges keep correct per-pixel alpha for the layered window.
    std::memset(dibBits_, 0,
                static_cast<size_t>(pixelWidth_) * static_cast<size_t>(pixelHeight_) * 4);

    Gdiplus::Graphics graphics(memdc_);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    graphics.SetCompositingMode(Gdiplus::CompositingModeSourceOver);

    const float pad = kPaddingDip * s;
    const float cardW = static_cast<float>(pixelWidth_);
    const float cardH = static_cast<float>(pixelHeight_);
    const float radius = kCardRadiusDip * s;
    Gdiplus::GraphicsPath cardPath;
    MakeRoundRect(cardPath, 0.0F, 0.0F, cardW, cardH, radius);

    const SplashTheme theme = QuerySplashTheme();

    // Card background: clean Windows 11 Fluent Light/Dark surface.
    Gdiplus::SolidBrush cardBrush(WithAlpha(theme.surface, a));
    graphics.FillPath(&cardBrush, &cardPath);

    Gdiplus::Pen borderPen(WithAlpha(theme.border, a), 1.0F * s);
    graphics.DrawPath(&borderPen, &cardPath);

    // Progress bar geometry.
    const float barH = kBarHeightDip * s;
    const float barLeft = pad;
    const float barRight = cardW - pad;
    const float barTop = cardH - (kBarBottomMarginDip * s) - barH;
    const float barW = barRight - barLeft;

    // Measure the text block so it can be centered above the bar.
    const float iconSize = kIconSizeDip * s;
    const float iconGap = kIconTextGapDip * s;
    const float textRight = cardW - pad - iconSize - iconGap;
    const float textLeft = pad;
    const float textWidth = textRight - textLeft;

    Gdiplus::StringFormat textFormat;
    textFormat.SetFormatFlags(Gdiplus::StringFormatFlagsDirectionRightToLeft);
    textFormat.SetAlignment(Gdiplus::StringAlignmentNear);
    textFormat.SetLineAlignment(Gdiplus::StringAlignmentNear);

    Gdiplus::RectF measureRect(textLeft, 0.0F, textWidth, 8192.0F);
    Gdiplus::RectF titleBounds{};
    Gdiplus::RectF subtitleBounds{};
    Gdiplus::RectF versionBounds{};
    graphics.MeasureString(kTitleText, -1, titleFont_, measureRect, &textFormat, &titleBounds);
    graphics.MeasureString(kSubtitleText, -1, subtitleFont_, measureRect, &textFormat,
                           &subtitleBounds);
    graphics.MeasureString(kVersionText, -1, subtitleFont_, measureRect, &textFormat,
                           &versionBounds);

    const float titleH = titleBounds.Height;
    const float subtitleH = subtitleBounds.Height;
    const float versionH = versionBounds.Height;

    // Tight GDI extents drive the line spacing; the roomier GDI+ heights are
    // still used for the draw rectangles so nothing gets clipped. DT_CALCRECT
    // is required because the subtitle wraps to multiple lines at this width.
    const auto tightHeight = [&](const wchar_t* text, HFONT font) -> float {
        if (font == nullptr || memdc_ == nullptr) {
            return 0.0F;
        }
        const HGDIOBJ previous = SelectObject(memdc_, font);
        RECT extent{0, 0, static_cast<LONG>(textWidth), 0};
        DrawTextW(memdc_, text, -1, &extent, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_LEFT);
        SelectObject(memdc_, previous);
        return static_cast<float>(extent.bottom - extent.top);
    };
    const auto stepOrFallback = [](float tight, float measured) {
        return tight > 0.0F ? tight : measured;
    };
    const float titleStep = stepOrFallback(tightHeight(kTitleText, titleHfont_), titleH);
    const float subtitleStep =
        stepOrFallback(tightHeight(kSubtitleText, subtitleHfont_), subtitleH);
    const float versionStep = stepOrFallback(tightHeight(kVersionText, subtitleHfont_), versionH);

    const float gap = kTitleSubtitleGapDip * s;
    const float blockH = titleStep + gap + subtitleStep + gap + versionStep;

    const float contentTop = pad;
    const float contentBottom = barTop - (kBarTopGapDip * s);
    const float blockTop =
        contentTop + std::max(0.0F, (contentBottom - contentTop - blockH) / 2.0F);
    const float subtitleTop = blockTop + titleStep + gap;
    const float versionTop = subtitleTop + subtitleStep + gap;

    // Icon on the right, centered against the whole content area.
    if (splashIcon_ != nullptr && splashIcon_->GetLastStatus() == Gdiplus::Ok) {
        const float iconTop =
            contentTop + std::max(0.0F, (contentBottom - contentTop - iconSize) / 2.0F);
        graphics.DrawImage(splashIcon_,
                           Gdiplus::RectF(cardW - pad - iconSize, iconTop, iconSize, iconSize));
    }

    Gdiplus::SolidBrush textBrush(WithAlpha(theme.textPrimary, a));
    Gdiplus::SolidBrush mutedBrush(WithAlpha(theme.textSecondary, a));

    graphics.DrawString(kTitleText, -1, titleFont_,
                        Gdiplus::RectF(textLeft, blockTop, textWidth, titleH + (4.0F * s)),
                        &textFormat, &textBrush);
    graphics.DrawString(kSubtitleText, -1, subtitleFont_,
                        Gdiplus::RectF(textLeft, subtitleTop, textWidth, subtitleH + (4.0F * s)),
                        &textFormat, &mutedBrush);
    graphics.DrawString(kVersionText, -1, subtitleFont_,
                        Gdiplus::RectF(textLeft, versionTop, textWidth, versionH + (4.0F * s)),
                        &textFormat, &mutedBrush);

    // Progress bar: rounded Fluent track plus a Windows accent fill that
    // follows the smoothed display value.
    Gdiplus::GraphicsPath trackPath;
    MakeRoundRect(trackPath, barLeft, barTop, barW, barH, barH / 2.0F);
    Gdiplus::SolidBrush trackBrush(WithAlpha(theme.track, a));
    graphics.FillPath(&trackBrush, &trackPath);

    const float fillW = barW * std::clamp(displayProgress_, 0.0F, 1.0F);
    if (fillW > 0.5F * s) {
        // RTL fill: the bar grows from the right edge toward the left.
        const float fillWidth = std::max(barH, fillW);
        const float fillLeft = barRight - fillWidth;
        Gdiplus::GraphicsPath fillPath;
        MakeRoundRect(fillPath, fillLeft, barTop, fillWidth, barH, barH / 2.0F);
        Gdiplus::SolidBrush fillBrush(WithAlpha(theme.accent, a));
        graphics.FillPath(&fillBrush, &fillPath);
    }
}

void SplashWindow::UpdateWindowImage() {
    if (hwnd_ == nullptr || dibBits_ == nullptr) {
        return;
    }
    Paint();
    HDC screenDc = GetDC(nullptr);
    SIZE size{pixelWidth_, pixelHeight_};
    POINT source{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    // pptDst = nullptr keeps the position set by SetWindowPos.
    UpdateLayeredWindow(hwnd_, screenDc, nullptr, &size, memdc_, &source, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screenDc);
}

LRESULT CALLBACK SplashWindow::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    SplashWindow* const self = g_instance;
    if (self != nullptr && self->hwnd_ == hwnd) {
        return self->HandleMessage(hwnd, message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT SplashWindow::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_SPLASH_PROGRESS:
            targetProgress_ = static_cast<float>(static_cast<int>(wParam)) / 10000.0F;
            return 0;
        case WM_SPLASH_FINISH:
            if (state_ == State::Running) {
                state_ = State::FadeOut;
            }
            return 0;
        case WM_TIMER:
            if (wParam == kAnimationTimerId) {
                const ULONGLONG now = GetTickCount64();
                const float dt =
                    lastTick_ == 0 ? 0.0F : static_cast<float>(now - lastTick_) / 1000.0F;
                lastTick_ = now;

                const float fadeSpeed =
                    1.0F / (state_ == State::FadeOut ? kFadeOutSeconds : kFadeInSeconds);
                if (state_ == State::FadeIn) {
                    alpha_ = std::min(255.0F, alpha_ + dt * 255.0F * fadeSpeed);
                    if (alpha_ >= 255.0F) {
                        alpha_ = 255.0F;
                        state_ = State::Running;
                    }
                } else if (state_ == State::FadeOut) {
                    alpha_ = std::max(0.0F, alpha_ - dt * 255.0F * fadeSpeed);
                    if (alpha_ <= 0.0F) {
                        DestroyWindow(hwnd);
                        return 0;
                    }
                }

                // Ease the visible bar toward the real target so quick steps
                // still read as a smooth animation.
                const float lerp = std::min(1.0F, dt * 9.0F);
                displayProgress_ += (targetProgress_ - displayProgress_) * lerp;
                UpdateWindowImage();
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            KillTimer(hwnd_, kAnimationTimerId);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}
