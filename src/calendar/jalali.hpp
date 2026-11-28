#pragma once

#include <string>
#include <string_view>

namespace segah {

struct Date {
    int year = 0;
    int month = 0;
    int day = 0;
};

// Converts a Gregorian date to the arithmetic Jalali (Solar Hijri) calendar.
// Valid for the range used by Windows taskbar dates. Returns {0, 0, 0} for
// invalid input.
Date GregorianToJalali(int year, int month, int day);

// Converts a Gregorian date to the tabular (arithmetic) Hijri calendar. This is
// only an approximation of the observed Umm al-Qura calendar that the API
// returns: it can be one day off, which is the best a local calculation can do
// without the moon-sighting tables. Returns {0, 0, 0} for invalid input.
Date GregorianToHijri(int year, int month, int day);

// Formats a date as yyyy٫MM٫dd with ASCII digits.
std::wstring FormatDate(const Date& date);

// Replaces ASCII digits with Persian digits. Other characters are unchanged.
std::wstring ToPersianDigits(std::wstring_view text);

}  // namespace segah
