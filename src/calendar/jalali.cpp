#include "jalali.hpp"

#include <array>
#include <cstdio>

namespace segah {
namespace {

constexpr std::array<int, 12> kGregorianMonthDays = {
    31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31,
};
constexpr std::array<int, 12> kJalaliMonthDays = {31, 31, 31, 31, 31, 31, 30, 30, 30, 30, 30, 29};
constexpr wchar_t kPersianDigits[] = L"۰۱۲۳۴۵۶۷۸۹";

bool IsGregorianLeap(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

bool IsValidGregorianDate(int year, int month, int day) {
    if (year < 1600 || year > 9999 || month < 1 || month > 12 || day < 1) {
        return false;
    }
    int maxDay = kGregorianMonthDays[static_cast<size_t>(month - 1)];
    if (month == 2 && IsGregorianLeap(year)) {
        maxDay = 29;
    }
    return day <= maxDay;
}

}  // namespace

Date GregorianToJalali(int year, int month, int day) {
    if (!IsValidGregorianDate(year, month, day)) {
        return {};
    }

    const int gy = year - 1600;
    const int gm = month - 1;
    const int gd = day - 1;

    int gregorianDayNumber = (365 * gy) + ((gy + 3) / 4) - ((gy + 99) / 100) + ((gy + 399) / 400);
    for (int i = 0; i < gm; ++i) {
        gregorianDayNumber += kGregorianMonthDays[static_cast<size_t>(i)];
    }
    if (gm > 1 && IsGregorianLeap(year)) {
        ++gregorianDayNumber;
    }
    gregorianDayNumber += gd;

    int jalaliDayNumber = gregorianDayNumber - 79;
    const int cycle = jalaliDayNumber / 12053;
    jalaliDayNumber %= 12053;

    int jalaliYear = 979 + (33 * cycle) + (4 * (jalaliDayNumber / 1461));
    jalaliDayNumber %= 1461;
    if (jalaliDayNumber >= 366) {
        jalaliYear += (jalaliDayNumber - 1) / 365;
        jalaliDayNumber = (jalaliDayNumber - 1) % 365;
    }

    int jalaliMonth = 0;
    while (jalaliMonth < 11 &&
           jalaliDayNumber >= kJalaliMonthDays[static_cast<size_t>(jalaliMonth)]) {
        jalaliDayNumber -= kJalaliMonthDays[static_cast<size_t>(jalaliMonth)];
        ++jalaliMonth;
    }

    return {jalaliYear, jalaliMonth + 1, jalaliDayNumber + 1};
}

Date GregorianToHijri(int year, int month, int day) {
    if (!IsValidGregorianDate(year, month, day)) {
        return {};
    }

    const long long a = (14 - month) / 12;
    const long long y = year + 4800 - a;
    const long long m = month + (12 * a) - 3;
    const long long julianDay =
        day + (((153 * m) + 2) / 5) + (365 * y) + (y / 4) - (y / 100) + (y / 400) - 32045;

    long long l = julianDay - 1948440 + 10632;
    const long long n = (l - 1) / 10631;
    l = l - (10631 * n) + 354;
    const long long j =
        (((10985 - l) / 5316) * ((50 * l) / 17719)) + ((l / 5670) * ((43 * l) / 15238));
    l = l - (((30 - j) / 15) * ((17719 * j) / 50)) - ((j / 16) * ((15238 * j) / 43)) + 29;

    const long long hijriMonth = (24 * l) / 709;
    const long long hijriDay = l - ((709 * hijriMonth) / 24);
    const long long hijriYear = (30 * n) + j - 30;
    if (hijriYear <= 0 || hijriMonth < 1 || hijriMonth > 12 || hijriDay < 1 || hijriDay > 30) {
        return {};
    }
    return {static_cast<int>(hijriYear), static_cast<int>(hijriMonth), static_cast<int>(hijriDay)};
}

std::wstring FormatDate(const Date& date) {
    wchar_t buffer[32] = {};
    swprintf_s(buffer, L"%04d\u066B%02d\u066B%02d", date.year, date.month, date.day);
    return buffer;
}

std::wstring ToPersianDigits(std::wstring_view text) {
    std::wstring result;
    result.reserve(text.size());
    for (wchar_t const ch : text) {
        if (ch >= L'0' && ch <= L'9') {
            result.push_back(kPersianDigits[ch - L'0']);
        } else {
            result.push_back(ch);
        }
    }
    return result;
}

}  // namespace segah
