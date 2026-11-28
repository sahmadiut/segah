#include "tooltip_window.hpp"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

#include "d2d_paint.hpp"
#include "jalali.hpp"
#include "window_proc.hpp"

namespace segah {
namespace {

constexpr wchar_t kTooltipClass[] = L"SegahTooltipWindow";
constexpr UINT_PTR kAnimationTimerId = 1;

struct DateRow {
    std::wstring date;
    std::wstring month;
    bool primary = false;
};

struct EventLayout {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    int height = 0;
    float firstLineCenter = 0.0F;
    bool holiday = false;
    std::wstring url;
    std::wstring text;
};

constexpr wchar_t kHolidayBadgeText[] = L"امروز تعطیل است";

// Shown when today's page was never downloaded or parsed, so the dates and the
// events come from the local conversion rather than from time.ir.
// clang-format off: Persian literals make clang-format's byte-based
// column count non-idempotent, so this block keeps its manual wrapping.
constexpr wchar_t kOfflineNote[] =
    L"داده‌های time.ir دریافت نشده است؛ تاریخ‌ها تقریبی و با دقت کمتر محاسبه "
    L"شده‌اند.";
// clang-format on

// An occasion that has no page of its own is searched on Google when it is
// clicked. The text is Persian, so it is percent-encoded from UTF-8; only the
// characters RFC 3986 leaves unreserved are kept as they are, and a space is
// written as the + that a search query expects.
std::wstring GoogleSearchUrl(const std::wstring& text) {
    static constexpr wchar_t kHexDigits[] = L"0123456789ABCDEF";
    std::wstring url = L"https://www.google.com/search?q=";
    const int length = static_cast<int>(text.size());
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return url;
    }
    std::string utf8(static_cast<size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length, utf8.data(), size, nullptr,
                            nullptr) <= 0) {
        return url;
    }
    for (const char raw : utf8) {
        const unsigned char byte = static_cast<unsigned char>(raw);
        if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
            (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' || byte == '.' ||
            byte == '~') {
            url.push_back(static_cast<wchar_t>(byte));
        } else if (byte == ' ') {
            url.push_back(L'+');
        } else {
            url.push_back(L'%');
            url.push_back(kHexDigits[byte / 16]);
            url.push_back(kHexDigits[byte % 16]);
        }
    }
    return url;
}

}  // namespace

TooltipWindow::~TooltipWindow() {
    Destroy();
}

bool TooltipWindow::Create(GraphicsDevice& device, HINSTANCE instance) {
    if (window_ != nullptr) {
        return true;
    }
    device_ = &device;
    instance_ = instance;

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = nullptr;
    windowClass.lpszClassName = kTooltipClass;

    if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Destroy();
        return false;
    }
    classRegistered_ = true;

    window_ = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kTooltipClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
    if (window_ == nullptr || !surface_.Initialize(device) || !surface_.BindWindow(window_)) {
        Destroy();
        return false;
    }
    motion_.Attach(device.CompositionDevice(), surface_.Visual(), surface_.Effects());
    return true;
}

void TooltipWindow::Destroy() {
    StopAnimationTimer();
    if (window_ != nullptr && (IsWindow(window_) != 0)) {
        DestroyWindow(window_);
    }
    window_ = nullptr;
    surface_.Shutdown();
    motion_.Attach(nullptr, nullptr, nullptr);
    if (classRegistered_ && instance_ != nullptr) {
        UnregisterClassW(kTooltipClass, instance_);
        classRegistered_ = false;
    }
    device_ = nullptr;
    links_.clear();
    hoveredLink_ = -1;
}

bool TooltipWindow::Render(const PopoverContent& content, const RECT& clock, const RECT& monitor,
                           UINT dpi) {
    ID2D1DeviceContext* const context = surface_.Context();
    ID2D1Factory1* const d2dFactory = device_->D2DFactory();
    IDWriteFactory5* const dwriteFactory = device_->TextFactory();
    if (context == nullptr || d2dFactory == nullptr || dwriteFactory == nullptr) {
        return false;
    }

    const WindowsTheme theme = QueryWindowsTheme();

    scale_ = static_cast<float>(dpi) / 96.0F;
    const float s = scale_;
    const int margin = std::max(12, static_cast<int>(std::lround(16.0F * s)));
    const int edgeInset = std::max(8, static_cast<int>(std::lround(12.0F * s)));
    const int padding = std::max(12, static_cast<int>(std::lround(16.0F * s)));
    const int bodyPadY = std::max(10, static_cast<int>(std::lround(14.0F * s)));
    const int minimumBodyWidth = std::max(240, static_cast<int>(std::lround(268.0F * s)));
    const int rowHeight = std::max(22, static_cast<int>(std::lround(28.0F * s)));
    const int radius = std::max(6, static_cast<int>(std::lround(8.0F * s)));
    const int gap = std::max(8, static_cast<int>(std::lround(12.0F * s)));
    const int headerBandHeight = std::max(38, static_cast<int>(std::lround(48.0F * s)));
    const float buttonRadius = std::max(3.0F, 4.0F * s);

    std::vector<DateRow> rows;
    rows.push_back({ToPersianDigits(FormatDate(content.jalali)), content.jalaliMonthName, true});
    rows.push_back(
        {ToPersianDigits(FormatDate(content.gregorian)), content.gregorianMonthName, false});
    if (content.hasHijri) {
        rows.push_back({ToPersianDigits(FormatDate(content.hijri)), content.hijriMonthName, false});
    }

    const auto primaryDateFormat = device_->CreateTextFormat(
        14.5F * s, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_READING_DIRECTION_LEFT_TO_RIGHT,
        DWRITE_WORD_WRAPPING_NO_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const auto primaryMonthFormat = device_->CreateTextFormat(
        14.5F * s, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_READING_DIRECTION_RIGHT_TO_LEFT,
        DWRITE_WORD_WRAPPING_NO_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const auto dateFormat = device_->CreateTextFormat(
        14.0F * s, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_READING_DIRECTION_LEFT_TO_RIGHT,
        DWRITE_WORD_WRAPPING_NO_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        DWRITE_FONT_WEIGHT_NORMAL);
    const auto monthFormat = device_->CreateTextFormat(
        14.0F * s, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_READING_DIRECTION_RIGHT_TO_LEFT,
        DWRITE_WORD_WRAPPING_NO_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        DWRITE_FONT_WEIGHT_NORMAL);
    const auto weekdayFormat = device_->CreateTextFormat(
        15.0F * s, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_READING_DIRECTION_RIGHT_TO_LEFT,
        DWRITE_WORD_WRAPPING_NO_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const auto occasionFormat = device_->CreateTextFormat(
        12.0F * s, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_READING_DIRECTION_RIGHT_TO_LEFT,
        DWRITE_WORD_WRAPPING_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    const auto holidayFormat = device_->CreateTextFormat(
        11.5F * s, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_READING_DIRECTION_RIGHT_TO_LEFT,
        DWRITE_WORD_WRAPPING_NO_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const auto dayNumberFormat = device_->CreateTextFormat(
        24.0F * s, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_READING_DIRECTION_LEFT_TO_RIGHT,
        DWRITE_WORD_WRAPPING_NO_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const auto noteFormat = device_->CreateTextFormat(
        11.5F * s, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_READING_DIRECTION_RIGHT_TO_LEFT,
        DWRITE_WORD_WRAPPING_WRAP, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    if (primaryDateFormat == nullptr || primaryMonthFormat == nullptr || dateFormat == nullptr ||
        monthFormat == nullptr || weekdayFormat == nullptr || occasionFormat == nullptr ||
        holidayFormat == nullptr || dayNumberFormat == nullptr || noteFormat == nullptr) {
        return false;
    }
    occasionFormat->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_PROPORTIONAL, 1.12F, 1.0F);
    occasionFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    const auto measureWidth = [&](const std::wstring& text, IDWriteTextFormat* format) -> float {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> probe;
        if (SUCCEEDED(dwriteFactory->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), format, 4096.0F, 4096.0F,
                probe.ReleaseAndGetAddressOf())) &&
            probe != nullptr) {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(probe->GetMetrics(&metrics))) {
                return std::ceil(std::max(metrics.widthIncludingTrailingWhitespace, metrics.width));
            }
        }
        return 0.0F;
    };

    const int bulletSpace = std::max(10, static_cast<int>(std::lround(14.0F * s)));
    const int eventPadX = std::max(6, static_cast<int>(std::lround(8.0F * s)));
    const int eventPadY = std::max(3, static_cast<int>(std::lround(4.0F * s)));
    std::vector<Occasion> events;
    events.reserve(content.occasions.size());
    for (const Occasion& occasion : content.occasions) {
        if (!occasion.text.empty()) {
            events.push_back(occasion);
        }
    }
    const int maximumBodyWidth = std::min(
        std::max(minimumBodyWidth, static_cast<int>(std::lround(344.0F * s))),
        std::max(minimumBodyWidth,
                 static_cast<int>(monitor.right - monitor.left) - (edgeInset * 2)));
    const int bodyWidth = maximumBodyWidth;

    const int noteGap = std::max(8, static_cast<int>(std::lround(10.0F * s)));
    const int notePadX = std::max(8, static_cast<int>(std::lround(10.0F * s)));
    const int notePadY = std::max(6, static_cast<int>(std::lround(8.0F * s)));
    int noteHeight = 0;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> noteLayout;
    if (!content.fromApi) {
        const float noteWidth =
            std::max(1.0F, static_cast<float>(bodyWidth - (padding * 2) - (notePadX * 2)));
        if (SUCCEEDED(dwriteFactory->CreateTextLayout(
                kOfflineNote, static_cast<UINT32>(std::size(kOfflineNote) - 1), noteFormat.Get(),
                noteWidth, 4096.0F, noteLayout.ReleaseAndGetAddressOf())) &&
            noteLayout != nullptr) {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(noteLayout->GetMetrics(&metrics))) {
                noteHeight = std::max(1, static_cast<int>(std::ceil(metrics.height + 1.0F)));
            }
        }
        if (noteHeight <= 0) {
            noteLayout.Reset();
        }
    }

    const int eventGap = std::max(2, static_cast<int>(std::lround(3.0F * s)));
    std::vector<EventLayout> eventLayouts;
    int eventsHeight = 0;
    for (const Occasion& occasion : events) {
        EventLayout event;
        event.url = occasion.url;
        event.text = occasion.text;
        event.holiday = occasion.holiday;
        const float layoutWidth =
            std::max(1.0F, static_cast<float>(bodyWidth - (padding * 2) - bulletSpace));
        if (SUCCEEDED(dwriteFactory->CreateTextLayout(occasion.text.c_str(),
                                                      static_cast<UINT32>(occasion.text.size()),
                                                      occasionFormat.Get(), layoutWidth, 4096.0F,
                                                      event.layout.ReleaseAndGetAddressOf())) &&
            event.layout != nullptr) {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(event.layout->GetMetrics(&metrics))) {
                if (metrics.lineCount > 0) {
                    std::vector<DWRITE_LINE_METRICS> lines(metrics.lineCount);
                    UINT32 lineCount = 0;
                    if (SUCCEEDED(event.layout->GetLineMetrics(lines.data(), metrics.lineCount,
                                                               &lineCount)) &&
                        lineCount > 0) {
                        event.firstLineCenter = std::max(4.0F, lines[0].baseline - (4.2F * s));
                    }
                }
                event.height = std::max(1, static_cast<int>(std::ceil(metrics.height + 1.0F)));
            }
        }
        if (event.firstLineCenter <= 0.0F) {
            event.firstLineCenter = 8.0F * s;
        }
        if (event.height <= 0) {
            event.height = std::max(20, static_cast<int>(std::lround(24.0F * s)));
        }
        eventsHeight += event.height + (eventPadY * 2);
        eventLayouts.push_back(std::move(event));
    }
    if (eventLayouts.size() > 1) {
        eventsHeight += eventGap * static_cast<int>(eventLayouts.size() - 1);
    }

    const int datesBlockHeight = static_cast<int>(rows.size()) * rowHeight;
    int middleHeight = bodyPadY + datesBlockHeight + bodyPadY;
    if (noteLayout != nullptr) {
        middleHeight += noteGap + noteHeight + (notePadY * 2);
    }
    if (!eventLayouts.empty()) {
        // Full-width Fluent divider + padded occasions section.
        const int eventsPadY = std::max(8, static_cast<int>(std::lround(10.0F * s)));
        middleHeight += 1 + eventsPadY + eventsHeight + eventsPadY;
    }

    const int bodyHeight = headerBandHeight + 1 + middleHeight;

    bodyLeft_ = margin;
    bodyTop_ = margin;
    bodyWidth_ = bodyWidth;
    bodyHeight_ = bodyHeight;
    radius_ = static_cast<float>(radius);

    const int width = bodyWidth + (margin * 2);
    const int windowHeight = bodyHeight + (margin * 2);
    const int aboveTargetY = clock.top - gap - (margin + bodyHeight);
    above_ = true;
    if (aboveTargetY < monitor.top + edgeInset - margin) {
        above_ = false;
    }
    if (!above_) {
        const int belowTargetY = clock.bottom + gap - margin;
        if (belowTargetY + margin + bodyHeight > monitor.bottom - edgeInset) {
            above_ = true;
        }
    }

    const int clockCenter = (clock.left + clock.right) / 2;
    const int minimumX = static_cast<int>(monitor.left) + edgeInset - margin;
    const int maximumX =
        std::max(minimumX, static_cast<int>(monitor.right) - edgeInset - bodyWidth - margin);
    targetX_ = std::clamp(clockCenter - (width / 2), minimumX, maximumX);
    if (above_) {
        targetY_ = std::max(static_cast<int>(monitor.top) + edgeInset - margin, aboveTargetY);
    } else {
        targetY_ = static_cast<int>(clock.bottom) + gap - margin;
    }
    slideDistance_ = std::max(6, static_cast<int>(std::lround(8.0F * s)));

    if (window_ != nullptr) {
        SetWindowPos(window_, HWND_TOPMOST, targetX_, targetY_, width, windowHeight,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    if (!surface_.EnsureSurface(width, windowHeight)) {
        return false;
    }

    context->BeginDraw();
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->Clear(D2D1::ColorF(0.0F, 0.0F, 0.0F, 0.0F));

    const D2D1_RECT_F bodyRect = D2D1::RectF(
        static_cast<float>(bodyLeft_), static_cast<float>(bodyTop_),
        static_cast<float>(bodyLeft_ + bodyWidth), static_cast<float>(bodyTop_ + bodyHeight));
    const float headerBottomY = static_cast<float>(bodyTop_ + headerBandHeight);

    DrawFlyoutShadow(context, bodyRect, radius_, s, theme);
    if (!DrawBandedFlyoutSurface(context, d2dFactory, bodyRect, radius_, headerBottomY,
                                 bodyRect.bottom, theme)) {
        context->EndDraw();
        return false;
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textPrimaryBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textSecondaryBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accentFillBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textOnAccentBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> holidayTextBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> holidayBadgeBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> holidayFillBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textOnHolidayBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> dividerBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> subtleHoverBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> cautionFillBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> cautionBorderBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> cautionTextBrush;
    if (FAILED(context->CreateSolidColorBrush(theme.textPrimary,
                                              textPrimaryBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.textSecondary,
                                              textSecondaryBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.accentFill,
                                              accentFillBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.textOnAccent,
                                              textOnAccentBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.holidayText,
                                              holidayTextBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.holidayBadgeFill,
                                              holidayBadgeBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.holidayFill,
                                              holidayFillBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.textOnHoliday,
                                              textOnHolidayBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.divider,
                                              dividerBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.subtleHover,
                                              subtleHoverBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.cautionFill,
                                              cautionFillBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.cautionBorder,
                                              cautionBorderBrush.ReleaseAndGetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(theme.cautionText,
                                              cautionTextBrush.ReleaseAndGetAddressOf()))) {
        context->EndDraw();
        return false;
    }

    const float left = static_cast<float>(bodyLeft_ + padding);
    const float right = static_cast<float>(bodyLeft_ + bodyWidth - padding);

    // Top header band: weekday title on the right (RTL) and, on holidays, a
    // compact Fluent status badge on the left.
    float weekdayLeftLimit = left;
    if (content.holiday) {
        const float badgeTextWidth = measureWidth(kHolidayBadgeText, holidayFormat.Get());
        const float badgePadX = std::max(7.0F, 9.0F * s);
        const float badgeHeight = std::max(20.0F, 24.0F * s);
        const float badgeWidth = badgeTextWidth + (badgePadX * 2.0F);
        const float badgeTop =
            static_cast<float>(bodyTop_) + ((static_cast<float>(headerBandHeight) - badgeHeight) * 0.5F);
        const D2D1_RECT_F badgeRect =
            D2D1::RectF(left, badgeTop, left + badgeWidth, badgeTop + badgeHeight);
        context->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, buttonRadius, buttonRadius),
                                      holidayBadgeBrush.Get());
        context->DrawText(kHolidayBadgeText, static_cast<UINT32>(std::size(kHolidayBadgeText) - 1),
                          holidayFormat.Get(), badgeRect, holidayTextBrush.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        weekdayLeftLimit = badgeRect.right + (8.0F * s);
    }
    if (!content.weekday.empty()) {
        const D2D1_RECT_F weekdayRect =
            D2D1::RectF(weekdayLeftLimit, static_cast<float>(bodyTop_), right, headerBottomY);
        context->DrawText(content.weekday.c_str(), static_cast<UINT32>(content.weekday.size()),
                          weekdayFormat.Get(), weekdayRect,
                          content.holiday ? holidayTextBrush.Get() : textPrimaryBrush.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
    }

    // Middle body: dates column on the right beside a Windows 11 circular
    // accent day marker on the left (matching the active day circle in the
    // Windows 11 taskbar calendar flyout).
    const float datesTop = headerBottomY + 1.0F + static_cast<float>(bodyPadY);
    const float dayCircleDiameter = std::max(44.0F, 56.0F * s);
    const float dayColumnGap = std::max(10.0F, 14.0F * s);
    const float dateColumnWidth = 92.0F * s;
    const float columnGap = 10.0F * s;
    const float contentLeft = left + dayCircleDiameter + dayColumnGap;
    const float dateLeft = right - dateColumnWidth;
    const float monthRight = dateLeft - columnGap;
    const float monthLeft = std::min(monthRight - 1.0F, contentLeft);

    float rowTop = datesTop;
    float textLeftEdge = right;
    for (const DateRow& row : rows) {
        IDWriteTextFormat* const activeDateFormat =
            row.primary ? primaryDateFormat.Get() : dateFormat.Get();
        IDWriteTextFormat* const activeMonthFormat =
            row.primary ? primaryMonthFormat.Get() : monthFormat.Get();
        ID2D1SolidColorBrush* const rowBrush =
            row.primary ? textPrimaryBrush.Get() : textSecondaryBrush.Get();

        const D2D1_RECT_F dateRect =
            D2D1::RectF(dateLeft, rowTop, right, rowTop + static_cast<float>(rowHeight));
        const D2D1_RECT_F monthRect =
            D2D1::RectF(monthLeft, rowTop, monthRight, rowTop + static_cast<float>(rowHeight));
        context->DrawText(row.date.c_str(), static_cast<UINT32>(row.date.size()), activeDateFormat,
                          dateRect, rowBrush, D2D1_DRAW_TEXT_OPTIONS_NONE,
                          DWRITE_MEASURING_MODE_NATURAL);
        context->DrawText(row.month.c_str(), static_cast<UINT32>(row.month.size()),
                          activeMonthFormat, monthRect, rowBrush, D2D1_DRAW_TEXT_OPTIONS_NONE,
                          DWRITE_MEASURING_MODE_NATURAL);

        const float dateWidth = measureWidth(row.date, activeDateFormat);
        if (dateWidth > 0.0F) {
            textLeftEdge = std::min(textLeftEdge, right - dateWidth);
        }
        const float monthWidth = measureWidth(row.month, activeMonthFormat);
        if (monthWidth > 0.0F) {
            textLeftEdge = std::min(textLeftEdge, monthRight - monthWidth);
        }
        rowTop += static_cast<float>(rowHeight);
    }

    // Center the circular day badge in the free band on the left of the date rows.
    textLeftEdge = std::max(textLeftEdge, contentLeft);
    const float freeLeftBand = std::max(dayCircleDiameter, textLeftEdge - dayColumnGap - left);
    const float circleRadius = dayCircleDiameter * 0.5F;
    const float circleCenterX = left + (freeLeftBand * 0.5F);
    const float circleCenterY = datesTop + (static_cast<float>(datesBlockHeight) * 0.5F);
    context->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(circleCenterX, circleCenterY), circleRadius, circleRadius),
        content.holiday ? holidayFillBrush.Get() : accentFillBrush.Get());

    wchar_t dayBuffer[8]{};
    swprintf_s(dayBuffer, L"%d", content.jalali.day);
    const std::wstring dayText = ToPersianDigits(dayBuffer);
    const D2D1_RECT_F dayCircleRect =
        D2D1::RectF(circleCenterX - circleRadius, circleCenterY - circleRadius,
                    circleCenterX + circleRadius, circleCenterY + circleRadius);
    context->DrawText(dayText.c_str(), static_cast<UINT32>(dayText.size()), dayNumberFormat.Get(),
                      dayCircleRect,
                      content.holiday ? textOnHolidayBrush.Get() : textOnAccentBrush.Get(),
                      D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);

    // Offline warning banner styled as a subtle Windows 11 caution InfoBar.
    if (noteLayout != nullptr) {
        rowTop += static_cast<float>(noteGap);
        const float boxHeight = static_cast<float>(noteHeight + (notePadY * 2));
        const D2D1_RECT_F noteRect = D2D1::RectF(left, rowTop, right, rowTop + boxHeight);
        context->FillRoundedRectangle(D2D1::RoundedRect(noteRect, buttonRadius, buttonRadius),
                                      cautionFillBrush.Get());
        const D2D1_RECT_F noteStroke = D2D1::RectF(noteRect.left + 0.5F, noteRect.top + 0.5F,
                                                   noteRect.right - 0.5F, noteRect.bottom - 0.5F);
        context->DrawRoundedRectangle(D2D1::RoundedRect(noteStroke, buttonRadius, buttonRadius),
                                      cautionBorderBrush.Get(), 1.0F);
        context->DrawTextLayout(
            D2D1::Point2F(left + static_cast<float>(notePadX), rowTop + static_cast<float>(notePadY)),
            noteLayout.Get(), cautionTextBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        rowTop += boxHeight;
    }

    rowTop += static_cast<float>(bodyPadY);

    // Events list separated by a full-width 1px divider, with subtle Fluent
    // hover pills matching Windows 11 list-item selection.
    links_.clear();
    if (!eventLayouts.empty()) {
        const float dividerY = rowTop + 0.5F;
        context->DrawLine(D2D1::Point2F(bodyRect.left + 1.0F, dividerY),
                          D2D1::Point2F(bodyRect.right - 1.0F, dividerY), dividerBrush.Get(), 1.0F);
        const int eventsPadY = std::max(8, static_cast<int>(std::lround(10.0F * s)));
        rowTop += 1.0F + static_cast<float>(eventsPadY);

        int linkIndex = 0;
        for (const EventLayout& event : eventLayouts) {
            const bool hovered = linkIndex == hoveredLink_;
            const float itemHeight = static_cast<float>(event.height + (eventPadY * 2));
            const float hoverLeft = std::max(bodyRect.left + (6.0F * s), left - static_cast<float>(eventPadX));
            const float hoverRight =
                std::min(bodyRect.right - (6.0F * s), right + static_cast<float>(eventPadX));
            const D2D1_RECT_F itemRect = D2D1::RectF(hoverLeft, rowTop, hoverRight, rowTop + itemHeight);
            if (hovered) {
                context->FillRoundedRectangle(D2D1::RoundedRect(itemRect, buttonRadius, buttonRadius),
                                              subtleHoverBrush.Get());
            }

            ID2D1Brush* const eventBrush =
                event.holiday
                    ? holidayTextBrush.Get()
                    : (hovered ? textPrimaryBrush.Get() : textSecondaryBrush.Get());
            ID2D1Brush* const bulletBrush =
                event.holiday ? holidayTextBrush.Get() : accentFillBrush.Get();

            const float textY = rowTop + static_cast<float>(eventPadY);
            context->DrawTextLayout(D2D1::Point2F(left, textY), event.layout.Get(), eventBrush,
                                    D2D1_DRAW_TEXT_OPTIONS_NONE);

            const float bulletRadius = std::max(1.8F, 2.1F * s);
            const float bulletX = right - bulletRadius - (2.0F * s);
            context->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(bulletX, textY + event.firstLineCenter), bulletRadius,
                              bulletRadius),
                bulletBrush);

            LinkHit hit;
            hit.rect.left = static_cast<LONG>(itemRect.left);
            hit.rect.right = static_cast<LONG>(itemRect.right);
            hit.rect.top = static_cast<LONG>(itemRect.top);
            hit.rect.bottom = static_cast<LONG>(itemRect.bottom);
            hit.url = event.url;
            hit.text = event.text;
            links_.push_back(std::move(hit));

            ++linkIndex;
            rowTop += itemHeight + static_cast<float>(eventGap);
        }
    }

    if (hoveredLink_ >= static_cast<int>(links_.size())) {
        hoveredLink_ = -1;
    }

    const HRESULT drawResult = context->EndDraw();
    if (FAILED(drawResult)) {
        return false;
    }
    return surface_.Present();
}

void TooltipWindow::Refresh() {
    if (window_ == nullptr || !motion_.IsVisible()) {
        return;
    }
    if (!Render(lastContent_, lastClock_, lastMonitor_, lastDpi_)) {
        return;
    }
    SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    motion_.ApplyFrame(motion_.alpha(), 0);
}

void TooltipWindow::RefreshTheme() {
    Refresh();
}

int TooltipWindow::HitTestLink(POINT screenPoint) const {
    if (window_ == nullptr || links_.empty()) {
        return -1;
    }
    POINT point = screenPoint;
    if (ScreenToClient(window_, &point) == 0) {
        return -1;
    }
    for (size_t index = 0; index < links_.size(); ++index) {
        if (PtInRect(&links_[index].rect, point) != 0) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

void TooltipWindow::HandleMouseMove(POINT screenPoint) {
    const int hit = HitTestLink(screenPoint);
    if (hit != hoveredLink_) {
        hoveredLink_ = hit;
        Refresh();
    }

    SetCursor(LoadCursorW(nullptr, hit >= 0 ? IDC_HAND : IDC_ARROW));
}

void TooltipWindow::HandleClick(POINT screenPoint) {
    const int hit = HitTestLink(screenPoint);
    if (hit < 0 || static_cast<size_t>(hit) >= links_.size()) {
        return;
    }
    const LinkHit& link = links_[static_cast<size_t>(hit)];
    const std::wstring url = link.url.empty() ? GoogleSearchUrl(link.text) : link.url;
    if (!url.empty()) {
        ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

bool TooltipWindow::ContainsPoint(POINT point, int tolerance) const {
    if (window_ == nullptr || !motion_.IsVisible()) {
        return false;
    }
    RECT rect{};
    if (GetWindowRect(window_, &rect) == 0) {
        return false;
    }
    RECT body{
        rect.left + bodyLeft_,
        rect.top + bodyTop_,
        rect.left + bodyLeft_ + bodyWidth_,
        rect.top + bodyTop_ + bodyHeight_,
    };
    // A small tolerance keeps the card open while the pointer just grazes its
    // edge, so a slip of the mouse no longer makes the whole popover vanish.
    if (tolerance > 0) {
        InflateRect(&body, tolerance, tolerance);
    }
    return PtInRect(&body, point) != FALSE;
}

LRESULT CALLBACK TooltipWindow::WindowProc(HWND window, UINT message, WPARAM wParam,
                                           LPARAM lParam) {
    return WindowProcDispatch<TooltipWindow>(window, message, wParam, lParam,
                                             &TooltipWindow::HandleMessage);
}

LRESULT TooltipWindow::HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_NCHITTEST: {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT rect{};
            if (GetWindowRect(window_, &rect) == 0) {
                return HTTRANSPARENT;
            }
            const RECT body{
                rect.left + bodyLeft_,
                rect.top + bodyTop_,
                rect.left + bodyLeft_ + bodyWidth_,
                rect.top + bodyTop_ + bodyHeight_,
            };
            return (PtInRect(&body, point) != 0) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window;
            TrackMouseEvent(&track);
            POINT point{};
            GetCursorPos(&point);
            HandleMouseMove(point);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT point{};
            GetCursorPos(&point);
            HandleClick(point);
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
            return 0;
        case WM_MOUSELEAVE:
            if (hoveredLink_ >= 0) {
                hoveredLink_ = -1;
                Refresh();
            }
            return 0;
        case WM_SETTINGCHANGE:
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            RefreshTheme();
            return 0;
        case WM_SETCURSOR:
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
            ValidateRect(window, nullptr);
            return 0;
        case WM_TIMER:
            if (wParam == kAnimationTimerId) {
                Animate();
                return 0;
            }
            break;
        case WM_DESTROY:
            KillTimer(window, kAnimationTimerId);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool TooltipWindow::Show(const PopoverContent& content, const RECT& clock, const RECT& monitor,
                         UINT dpi) {
    if (window_ == nullptr || content.jalali.year == 0) {
        return false;
    }
    lastContent_ = content;
    lastClock_ = clock;
    lastMonitor_ = monitor;
    lastDpi_ = dpi;
    hoveredLink_ = -1;
    if (!Render(content, clock, monitor, dpi)) {
        return false;
    }

    motion_.BeginShow(slideDistance_, above_ ? 1 : -1);
    StartAnimationTimer();

    SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    if (IsWindowVisible(window_) == 0) {
        ShowWindow(window_, SW_SHOWNOACTIVATE);
    }
    return true;
}

bool TooltipWindow::Update(const PopoverContent& content, const RECT& clock, const RECT& monitor,
                           UINT dpi) {
    if (window_ == nullptr || content.jalali.year == 0 || !motion_.IsVisible()) {
        return false;
    }
    lastContent_ = content;
    lastClock_ = clock;
    lastMonitor_ = monitor;
    lastDpi_ = dpi;
    if (!Render(content, clock, monitor, dpi)) {
        return false;
    }
    SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    motion_.ApplyFrame(motion_.alpha(), 0);
    if (IsWindowVisible(window_) == 0) {
        ShowWindow(window_, SW_SHOWNOACTIVATE);
    }
    return true;
}

void TooltipWindow::Hide() {
    if (!motion_.IsVisible() || motion_.phase() == CardMotion::Phase::Hiding) {
        return;
    }
    hoveredLink_ = -1;
    motion_.BeginHide(motion_.alpha(), slideDistance_, above_ ? 1 : -1);
    StartAnimationTimer();
}

void TooltipWindow::HideNow() {
    StopAnimationTimer();
    hoveredLink_ = -1;
    motion_.HideNow();
    if (window_ != nullptr) {
        ShowWindow(window_, SW_HIDE);
    }
}

void TooltipWindow::EnsureTopMost() {
    if (window_ == nullptr || !motion_.IsVisible() || (IsWindowVisible(window_) == 0)) {
        return;
    }
    SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void TooltipWindow::Animate() {
    if (!motion_.IsAnimating()) {
        StopAnimationTimer();
        return;
    }
    if (motion_.Tick()) {
        if (motion_.phase() == CardMotion::Phase::Hidden) {
            ShowWindow(window_, SW_HIDE);
        }
        StopAnimationTimer();
    }
}

void TooltipWindow::StartAnimationTimer() {
    if (window_ == nullptr) {
        return;
    }
    KillTimer(window_, kAnimationTimerId);
    SetTimer(window_, kAnimationTimerId, 15, nullptr);
}

void TooltipWindow::StopAnimationTimer() {
    if (window_ != nullptr) {
        KillTimer(window_, kAnimationTimerId);
    }
}

}  // namespace segah
