#include "clock_app.hpp"

#include <winreg.h>

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <string>

#include "app_messages.hpp"
#include "resource_ids.hpp"
#include "window_proc.hpp"

namespace segah {
namespace {

constexpr wchar_t kMessageWindowClass[] = L"SegahMessageWindow";

// Enables native Windows 10/11 Light/Dark styling for standard Win32 popup
// menus (used by the system tray context menu). Uses uxtheme ordinals 135
// (SetPreferredAppMode) and 136 (FlushMenuThemes) when available.
void SyncNativeMenuTheme(bool allowDarkMode) {
    HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
    bool loadedHere = false;
    if (uxtheme == nullptr) {
        uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        loadedHere = uxtheme != nullptr;
    }
    if (uxtheme == nullptr) {
        return;
    }
    if (allowDarkMode) {
        enum class PreferredAppMode : int {
            Default = 0,
            AllowDark = 1,
            ForceDark = 2,
            ForceLight = 3,
            Max = 4,
        };
        using SetPreferredAppModeFn = PreferredAppMode(WINAPI*)(PreferredAppMode);
        const auto setPreferredAppMode = reinterpret_cast<SetPreferredAppModeFn>(
            GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
        if (setPreferredAppMode != nullptr) {
            setPreferredAppMode(PreferredAppMode::AllowDark);
        }
    }
    using FlushMenuThemesFn = void(WINAPI*)();
    const auto flushMenuThemes =
        reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
    if (flushMenuThemes != nullptr) {
        flushMenuThemes();
    }
    if (loadedHere) {
        FreeLibrary(uxtheme);
    }
}

// Run-at-logon entry that the tray menu toggles. It lives in the current user's
// own Run key, so it never needs elevation and is easy to remove again.
constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"Segah";

std::wstring QuotedExecutablePath() {
    wchar_t buffer[MAX_PATH * 2]{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer)) {
        return {};
    }
    return L"\"" + std::wstring(buffer, length) + L"\"";
}

bool StartupEntryEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t value[1024]{};
    DWORD bytes = sizeof(value);
    DWORD type = 0;
    const LONG status = RegQueryValueExW(key, kRunValueName, nullptr, &type,
                                         reinterpret_cast<BYTE*>(value), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_SZ) {
        return false;
    }
    const std::wstring command = QuotedExecutablePath();
    return !command.empty() && command == value;
}

bool SetStartupEntry(bool enabled) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG status = ERROR_SUCCESS;
    const std::wstring command = QuotedExecutablePath();
    if (!enabled) {
        status = RegDeleteValueW(key, kRunValueName);
        if (status == ERROR_FILE_NOT_FOUND) {
            status = ERROR_SUCCESS;
        }
    } else if (command.empty()) {
        status = ERROR_INVALID_PARAMETER;
    } else {
        status = RegSetValueExW(key, kRunValueName, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(command.c_str()),
                                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

// Running at logon is on unless the user turns it off, so a fresh copy starts
// itself with Windows. The choice is remembered separately from the Run entry,
// otherwise an unchecked menu item would silently come back on the next launch.
constexpr wchar_t kSettingsKeyPath[] = L"Software\\AyubSoftware\\Segah";
constexpr wchar_t kStartAtLogonValue[] = L"StartAtLogon";

bool StartAtLogonPreferred() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKeyPath, 0, KEY_QUERY_VALUE, &key) !=
        ERROR_SUCCESS) {
        return true;
    }
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    DWORD type = 0;
    const LONG status = RegQueryValueExW(key, kStartAtLogonValue, nullptr, &type,
                                         reinterpret_cast<BYTE*>(&value), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_DWORD || bytes != sizeof(value)) {
        return true;
    }
    return value != 0;
}

void RememberStartAtLogon(bool enabled) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKeyPath, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) {
        return;
    }
    const DWORD value = enabled ? 1 : 0;
    RegSetValueExW(key, kStartAtLogonValue, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                   sizeof(value));
    RegCloseKey(key);
}

bool SameOccasions(const std::vector<Occasion>& a, const std::vector<Occasion>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t index = 0; index < a.size(); ++index) {
        if (a[index].text != b[index].text || a[index].url != b[index].url ||
            a[index].holiday != b[index].holiday) {
            return false;
        }
    }
    return true;
}

bool SameContent(const PopoverContent& a, const PopoverContent& b) {
    return a.hasHijri == b.hasHijri && a.holiday == b.holiday && a.holidayKnown == b.holidayKnown &&
           a.fromApi == b.fromApi && SameOccasions(a.occasions, b.occasions) &&
           a.jalali.year == b.jalali.year && a.jalali.month == b.jalali.month &&
           a.jalali.day == b.jalali.day && a.gregorian.year == b.gregorian.year &&
           a.gregorian.month == b.gregorian.month && a.gregorian.day == b.gregorian.day &&
           a.hijri.year == b.hijri.year && a.hijri.month == b.hijri.month &&
           a.hijri.day == b.hijri.day && a.jalaliMonthName == b.jalaliMonthName &&
           a.gregorianMonthName == b.gregorianMonthName && a.hijriMonthName == b.hijriMonthName &&
           a.weekday == b.weekday;
}

bool SameDate(const Date& a, const Date& b) {
    return a.year == b.year && a.month == b.month && a.day == b.day;
}

bool SameSnapshot(const CalendarSnapshot& a, const CalendarSnapshot& b) {
    return a.valid == b.valid && SameDate(a.jalali, b.jalali) &&
           SameDate(a.gregorian, b.gregorian) && SameDate(a.hijri, b.hijri) &&
           a.jalaliMonthName == b.jalaliMonthName && a.hijriMonthName == b.hijriMonthName &&
           a.holiday == b.holiday && SameOccasions(a.occasions, b.occasions);
}

bool IsNativeTooltipClass(const wchar_t* className) {
    static const wchar_t* const kTooltipClasses[] = {
        L"tooltips_class32",
        L"XamlExplorerHostIslandWindow",
        L"Xaml_WindowedPopupClass",
        L"Windows.UI.Core.CoreWindow",
        L"Microsoft.UI.Content.DesktopChildSiteBridge",
        L"DirectUIHWND",
    };
    return std::any_of(std::begin(kTooltipClasses), std::end(kTooltipClasses),
                       [&](const wchar_t* candidate) { return wcscmp(className, candidate) == 0; });
}

struct TooltipEnumContext {
    RECT zone{};
    RECT clock{};
};

BOOL CALLBACK HideNativeTooltipProc(HWND window, LPARAM lParam) {
    auto const* context = reinterpret_cast<TooltipEnumContext*>(lParam);
    if (context == nullptr || (IsWindowVisible(window) == 0)) {
        return TRUE;
    }
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId == GetCurrentProcessId()) {
        return TRUE;
    }
    wchar_t className[64]{};
    if (GetClassNameW(window, className, static_cast<int>(std::size(className))) == 0) {
        return TRUE;
    }
    if (!IsNativeTooltipClass(className)) {
        return TRUE;
    }
    RECT rect{};
    if (GetWindowRect(window, &rect) == 0) {
        return TRUE;
    }
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0 || width > 480 || height > 200) {
        return TRUE;
    }
    // Never hide a window that substantially covers the clock button itself;
    // that window is the clock host, not its transient tooltip.
    RECT overlap{};
    if (IntersectRect(&overlap, &rect, &context->clock) != 0) {
        const long long overlapArea =
            static_cast<long long>(overlap.right - overlap.left) * (overlap.bottom - overlap.top);
        const long long clockArea =
            static_cast<long long>(context->clock.right - context->clock.left) *
            (context->clock.bottom - context->clock.top);
        if (clockArea > 0 && overlapArea * 4 >= clockArea) {
            return TRUE;
        }
    }
    RECT intersection{};
    if (IntersectRect(&intersection, &rect, &context->zone) != 0) {
        ShowWindow(window, SW_HIDE);
    }
    return TRUE;
}

}  // namespace

ClockApp* ClockApp::mouseHookOwner_ = nullptr;

ClockApp::ClockApp(HINSTANCE instance) : instance_(instance) {}

ClockApp::~ClockApp() {
    Shutdown();
}

bool ClockApp::Initialize() {
    if (instance_ == nullptr) {
        return false;
    }

    icon_ = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON));
    if (icon_ == nullptr) {
        icon_ = LoadIconW(nullptr, IDI_APPLICATION);
    }
    if (icon_ == nullptr) {
        return false;
    }

    SyncNativeMenuTheme(true);
    taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");

    if (!CreateMessageWindow()) {
        return false;
    }
    if (!graphics_.Initialize(instance_)) {
        return false;
    }
    if (!tooltip_.Create(graphics_, instance_)) {
        return false;
    }

    // The tray toggle starts out checked, so a fresh copy registers itself for
    // logon; an earlier "off" choice is respected and never re-enabled here.
    if (StartAtLogonPreferred()) {
        SetStartupEntry(true);
    }

    locator_.Start();
    calendar_.Start();
    calendar_.RequestToday();
    AddTrayIcon();

    // Every click is checked at once against the cards, so a click on any other
    // window closes them immediately instead of waiting for the pointer to
    // wander away on its own. A failure here only loses that shortcut.
    mouseHookOwner_ = this;
    mouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc, instance_, 0);

    pollTimerId_ = SetTimer(window_, kPollTimerId, kPollIntervalMs, nullptr);
    return pollTimerId_ != 0;
}

bool ClockApp::CreateMessageWindow() {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance_;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kMessageWindowClass;

    if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    // A 1x1 window gives the tray menu a real foreground owner. It is moved
    // completely off screen and is never shown to the user.
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, kMessageWindowClass, L"Segah",
                              WS_POPUP, -32000, -32000, 1, 1, nullptr, nullptr, instance_, this);
    if (window_ == nullptr) {
        return false;
    }
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    return true;
}

int ClockApp::Run() {
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    Shutdown();
    return static_cast<int>(message.wParam);
}

void ClockApp::Shutdown() {
    if (shuttingDown_) {
        return;
    }
    shuttingDown_ = true;

    if (mouseHook_ != nullptr) {
        UnhookWindowsHookEx(mouseHook_);
        mouseHook_ = nullptr;
    }
    if (mouseHookOwner_ == this) {
        mouseHookOwner_ = nullptr;
    }

    if (pollTimerId_ != 0 && window_ != nullptr) {
        KillTimer(window_, kPollTimerId);
        pollTimerId_ = 0;
    }

    tooltip_.Destroy();
    graphics_.Shutdown();
    calendar_.Stop();
    locator_.Stop();
    tray_.Remove();

    if (window_ != nullptr) {
        DestroyWindow(window_);
        window_ = nullptr;
    }
    UnregisterClassW(kMessageWindowClass, instance_);
}

LRESULT CALLBACK ClockApp::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    return WindowProcDispatch<ClockApp>(window, message, wParam, lParam, &ClockApp::HandleMessage);
}

LRESULT ClockApp::HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_TIMER:
            if (wParam == kPollTimerId) {
                OnPoll();
                return 0;
            }
            break;
        case kTrayCallbackMessage:
            OnTrayEvent(lParam);
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case kTrayExitCommand:
                    Shutdown();
                    break;
                default:
                    break;
            }
            return 0;
        case WM_CLOSE:
            Shutdown();
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wParam != 0) {
                Shutdown();
            }
            return 0;
        case WM_TIMECHANGE:
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            ResetHover();
            return 0;
        case WM_SETTINGCHANGE:
            SyncNativeMenuTheme(false);
            tooltip_.RefreshTheme();
            return 0;
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            tooltip_.RefreshTheme();
            return 0;
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMSUSPEND) {
                ResetHover();
            }
            return TRUE;
        default:
            break;
    }

    if (taskbarCreatedMessage_ != 0 && message == taskbarCreatedMessage_) {
        AddTrayIcon();
        ResetHover();
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void ClockApp::OnPoll() {
    if (shuttingDown_) {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (!tray_.IsAdded() && now - lastTrayRetryTick_ >= kTrayRetryIntervalMs) {
        AddTrayIcon();
    }
    calendar_.RequestToday();

    // Keep the cards above every other window, including other topmost ones
    // that appear later (taskbar flyouts, notifications, full-screen apps).
    if (now - lastTopMostTick_ >= kTopMostReassertIntervalMs) {
        lastTopMostTick_ = now;
        tooltip_.EnsureTopMost();
    }

    placements_ = locator_.Placements();

    POINT cursor{};
    const bool haveCursor = GetCursorPos(&cursor) != FALSE;

    // The active placement is the taskbar whose clock sits under the cursor.
    // While the pointer is elsewhere (on the popover, say) the previous one is
    // kept as long as its taskbar still exists, so the card does not jump.
    bool foundUnderCursor = false;
    if (haveCursor) {
        for (const ClockPlacement& candidate : placements_) {
            if (!candidate.valid) {
                continue;
            }
            RECT hit = candidate.clock;
            InflateRect(&hit, 1, 1);
            if (PtInRect(&hit, cursor) != FALSE) {
                placement_ = candidate;
                foundUnderCursor = true;
                break;
            }
        }
    }
    if (!foundUnderCursor) {
        bool stillThere = false;
        for (const ClockPlacement& candidate : placements_) {
            if (candidate.taskbarWindow == placement_.taskbarWindow && candidate.valid) {
                placement_ = candidate;
                stillThere = true;
                break;
            }
        }
        if (!stillThere) {
            placement_ = {};
            for (const ClockPlacement& candidate : placements_) {
                if (candidate.valid) {
                    placement_ = candidate;
                    break;
                }
            }
        }
    }

    RefreshPopoverContent(calendar_.Snapshot());

    // First run after install: keep the popover on screen until the user
    // clicks outside or moves onto the clock, where normal hover takes over.
    if (revealOnStart_ && haveCursor && placement_.valid && CursorOverClock(placement_, cursor)) {
        revealOnStart_ = false;
    }
    if (revealOnStart_) {
        if (placement_.valid && placement_.taskbarVisible) {
            if (!tooltip_.IsVisible()) {
                if (tooltip_.Show(popoverContent_, placement_.clock, placement_.monitor,
                                  placement_.dpi)) {
                    shownContent_ = popoverContent_;
                    hasShownContent_ = true;
                    hovering_ = true;
                }
            } else if (hasShownContent_ && !SameContent(shownContent_, popoverContent_) &&
                       tooltip_.Update(popoverContent_, placement_.clock, placement_.monitor,
                                       placement_.dpi)) {
                shownContent_ = popoverContent_;
            }
            return;
        }
    }

    if (!haveCursor || !placement_.valid || !placement_.taskbarVisible) {
        ResetHover();
        return;
    }

    const PopoverContent& content = popoverContent_;
    const bool overClock = CursorOverClock(placement_, cursor);
    // The card stays open while the pointer travels from the clock to one of
    // the events, so its links can be clicked without the popover vanishing.
    // It also forgives a near miss: within a short distance of the card the
    // popover waits, and only a clear move away closes it.
    const int dpi = placement_.dpi != 0 ? static_cast<int>(placement_.dpi) : 96;
    const int proximity = std::max(10, ((34 * dpi) + 48) / 96);
    const bool overPopover = tooltip_.IsVisible() && tooltip_.ContainsPoint(cursor, proximity);
    if (!overClock && !overPopover) {
        clickSuppressed_ = false;
        ResetHover();
        return;
    }

    // A click on the clock belongs to Windows: it opens the calendar flyout.
    // Do not immediately cover that flyout with our own popover. Wait until
    // the pointer actually leaves the clock before offering the popover again.
    if (overClock) {
        if (GetAsyncKeyState(VK_LBUTTON) < 0 || GetAsyncKeyState(VK_RBUTTON) < 0 ||
            GetAsyncKeyState(VK_MBUTTON) < 0) {
            clickSuppressed_ = true;
            ResetHover();
            return;
        }
        if (clickSuppressed_) {
            ResetHover();
            return;
        }
    }

    SuppressNativeClockTooltip(placement_);
    if (!TaskbarIsUnderClock(placement_)) {
        ResetHover();
        return;
    }

    if (hoverSinceTick_ == 0) {
        hoverSinceTick_ = now;
    }

    // A click on the date belongs to Windows, so a pointer that is only passing
    // over it should not open the card. Require a short steady hover first.
    if (!tooltip_.IsVisible() && now - hoverSinceTick_ < kPopoverHoverDelayMs) {
        return;
    }

    // Do not open the popover with the local fallback while the first API
    // answer of the day is still on its way: when it lands a moment later the
    // card would visibly grow by a row (the Hijri date). A short wait keeps
    // the card stable; if the request takes longer, show the fallback anyway.
    if (!tooltip_.IsVisible() && !content.fromApi && calendar_.IsPending() &&
        now - hoverSinceTick_ < kPopoverDataWaitMs) {
        return;
    }

    if (!hovering_) {
        hovering_ = true;
        if (!tooltip_.IsVisible() &&
            tooltip_.Show(content, placement_.clock, placement_.monitor, placement_.dpi)) {
            shownContent_ = content;
            hasShownContent_ = true;
        }
        return;
    }

    if (!tooltip_.IsVisible()) {
        if (tooltip_.Show(content, placement_.clock, placement_.monitor, placement_.dpi)) {
            shownContent_ = content;
            hasShownContent_ = true;
        }
        return;
    }

    if (hasShownContent_ && !SameContent(shownContent_, content) &&
        tooltip_.Update(content, placement_.clock, placement_.monitor, placement_.dpi)) {
        shownContent_ = content;
    }
}

void ClockApp::RefreshPopoverContent(const CalendarSnapshot& snapshot) {
    SYSTEMTIME localTime{};
    GetLocalTime(&localTime);
    const Date today{
        static_cast<int>(localTime.wYear),
        static_cast<int>(localTime.wMonth),
        static_cast<int>(localTime.wDay),
    };
    if (contentDayValid_ && SameDate(contentDay_, today) &&
        SameSnapshot(contentSnapshot_, snapshot)) {
        return;
    }
    popoverContent_ = MakePopoverContent(snapshot);
    contentSnapshot_ = snapshot;
    contentDay_ = today;
    contentDayValid_ = true;
}

void ClockApp::SuppressNativeClockTooltip(const ClockPlacement& placement) {
    TooltipEnumContext context;
    context.zone = placement.clock;
    context.clock = placement.clock;
    context.zone.left -= 24;
    context.zone.right += 24;
    context.zone.top -= 120;
    context.zone.bottom += 6;
    EnumWindows(HideNativeTooltipProc, reinterpret_cast<LPARAM>(&context));
}

void ClockApp::ResetHover() {
    hoverSinceTick_ = 0;
    hovering_ = false;
    hasShownContent_ = false;
    tooltip_.Hide();
}

LRESULT CALLBACK ClockApp::MouseHookProc(int code, WPARAM wParam, LPARAM lParam) {
    ClockApp* const self = mouseHookOwner_;
    if (code == HC_ACTION && self != nullptr &&
        (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN ||
         wParam == WM_XBUTTONDOWN)) {
        const auto* const info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (info != nullptr) {
            self->DismissForOutsideClick(info->pt);
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

// A click outside the popover closes it at once without its closing animation,
// so the window that was just clicked is never left with a lingering topmost
// card in front of it. A click inside the card belongs to the card, so its
// links keep working.
void ClockApp::DismissForOutsideClick(POINT screenPoint) {
    if (shuttingDown_) {
        return;
    }
    if (!tooltip_.IsVisible()) {
        return;
    }
    if (tooltip_.ContainsPoint(screenPoint)) {
        return;
    }
    tooltip_.HideNow();
    revealOnStart_ = false;
    ResetHover();
}

bool ClockApp::CursorOverClock(const ClockPlacement& placement, POINT cursor) {
    RECT hit = placement.clock;
    InflateRect(&hit, 1, 1);
    return PtInRect(&hit, cursor) != FALSE;
}

bool ClockApp::TaskbarIsUnderClock(const ClockPlacement& placement) {
    if (placement.taskbarWindow == nullptr) {
        return false;
    }
    const POINT center{
        (placement.clock.left + placement.clock.right) / 2,
        (placement.clock.top + placement.clock.bottom) / 2,
    };
    HWND hit = WindowFromPoint(center);
    if (hit == nullptr) {
        return false;
    }
    wchar_t className[64]{};
    if ((GetClassNameW(hit, className, static_cast<int>(std::size(className))) > 0) &&
        (IsNativeTooltipClass(className) || wcscmp(className, L"SegahTooltipWindow") == 0)) {
        return true;
    }

    return GetAncestor(hit, GA_ROOT) == placement.taskbarWindow;
}

void ClockApp::OnTrayEvent(LPARAM lParam) {
    if (shuttingDown_) {
        return;
    }
    const UINT event = LOWORD(lParam);
    if (event == WM_CONTEXTMENU || event == NIN_SELECT || event == NIN_KEYSELECT) {
        ShowTrayMenu();
    }
}

void ClockApp::AddTrayIcon() {
    lastTrayRetryTick_ = GetTickCount64();
    if (tray_.IsAdded() || window_ == nullptr || icon_ == nullptr) {
        return;
    }
    tray_.Add(window_, icon_, L"سه‌گاه");
}

void ClockApp::ShowTrayMenu() {
    if (menuOpen_ || shuttingDown_ || window_ == nullptr) {
        return;
    }
    menuOpen_ = true;
    ResetHover();

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        menuOpen_ = false;
        return;
    }
    // "Exit" is English, so a leading left-to-right mark keeps it readable in
    // the right-to-left menu instead of letting the label flip.
    AppendMenuW(menu, MF_STRING | (StartupEntryEnabled() ? MF_CHECKED : MF_UNCHECKED),
                kTrayStartupCommand, L"\u200EStart with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayExitCommand, L"\u200EExit");

    POINT cursor{};
    GetCursorPos(&cursor);
    HWND previous = GetForegroundWindow();
    SetForegroundWindow(window_);
    const UINT command =
        static_cast<UINT>(TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                         cursor.x, cursor.y, 0, window_, nullptr));
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (previous != nullptr && previous != window_ && (IsWindow(previous) != 0)) {
        SetForegroundWindow(previous);
    }

    menuOpen_ = false;
    if (command == kTrayStartupCommand) {
        const bool enabled = !StartupEntryEnabled();
        SetStartupEntry(enabled);
        RememberStartAtLogon(enabled);
    } else if (command == kTrayExitCommand) {
        Shutdown();
    }
}

}  // namespace segah
