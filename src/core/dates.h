// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Veusz date/time values (veusz/utils/dates.py): floating point seconds
// since 2009-01-01T00:00:00, without time zones.

#include <QRegularExpression>
#include <QString>

#include <array>
#include <optional>

namespace feusz {

// Veusz isDateTime(): does the text look like an ISO date and/or time?
bool isDateTime(const QString& text);

// Veusz dateStringToDate(): parse "YYYY-MM-DD[ T]hh:mm:ss[.frac]" (either
// part optional), falling back to the C-locale formats "%m/%d/%y" and
// "%H:%M:%S". Returns NaN if the text is not a date.
double dateStringToDate(const QString& text);

// Veusz dateFloatToString(): ISO 8601 text (Python datetime.isoformat),
// or "nan"/"inf"/"-inf" for non-finite values.
QString dateFloatToString(double value);

// A naive Python datetime, broken down.
struct DateParts {
    int year = 2009, month = 1, day = 1, hour = 0, minute = 0, second = 0, microsecond = 0;
    bool operator==(const DateParts&) const = default;
    bool operator<=(const DateParts& o) const;
};

// Veusz floatToDateTime(): the date of a value (8000-01-01 where Python
// overflows), or nullopt for a value that is not finite.
std::optional<DateParts> floatToDateParts(double value);

// Veusz datetimeToFloat()
double datePartsToFloat(const DateParts& date);

// Veusz addTimeTupleToDateTime(): `date` plus (or minus) the years,
// months, days, hours, minutes, seconds and microseconds of `tt`.
// nullopt where Python raises (a day missing from the month or year).
std::optional<DateParts> addTimeTuple(const DateParts& date, const std::array<int, 7>& tt);

// Veusz roundDownToTimeTuple(): `date` rounded down to a multiple of the
// least significant non-zero part of `tt`
DateParts roundDownToTimeTuple(const DateParts& date, const std::array<int, 7>& tt);

// Python datetime.strftime() for the C locale (as glibc's strftime does,
// with Python's %f); unknown directives are kept as they are.
QString strftime(const DateParts& date, const QString& format);

// A Veusz date from its parts, or nullopt where Python's datetime()
// would raise (out of range values).
std::optional<double> makeDate(int year, int month, int day, int hour = 0, int minute = 0,
                               int second = 0, int microsecond = 0);

// Veusz dateStrToRegularExpression(): a date format such as
// "YYYY-MM-DD|T|hh:mm:ss" (optional parts separated by '|') as a regular
// expression with named groups. Check isValid(): a format repeating a
// field is invalid, as in Python.
QRegularExpression dateFormatToRegex(const QString& format);

// Veusz dateREMatchToDate(): the date of a match of such an expression,
// or nullopt where Veusz raises ValueError.
std::optional<double> dateFromFormatMatch(const QRegularExpressionMatch& match);

} // namespace feusz
