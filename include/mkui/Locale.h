#pragma once

#include "mkui/Access.h"
#include "mkui/Types.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// How a language writes numbers, dates and plurals. System::setLocale(localeOf("ko")); a text then writes
//   {gold:n} {gold:short} {rate:pct1} {at:date} {at:clock} {at:date YYYY/MM/DD} {count:plural one=# item;other=# items}
namespace mkui {

enum class PluralRule : u8 {
    None,       // no plural forms: Korean, Japanese, Chinese, Vietnamese, Thai, Indonesian
    One,        // 1 is "one": English, German, Spanish, Italian, Turkish ...
    ZeroOne,    // 0 and 1 are "one": French, Brazilian Portuguese, Hindi
    Slavic,     // one / few / many: Russian, Ukrainian
    Polish,     // one / few / many
    Czech,      // one / few / other: Czech, Slovak
    Arabic,     // zero / one / two / few / many / other
    Hebrew,     // one / two / other
};

struct Locale {
    std::string language = "en";
    std::string group = ",", decimal = ".";
    u32 groupSize = 3, groupNext = 3; // digits of the last group and of the ones before it (Hindi: 3, 2)
    std::string percent = "#%";       // # is the number
    PluralRule plural = PluralRule::One;
    // Words for large numbers ("short"), the smallest first
    struct Unit {
        f64 size = 0;
        std::string name;
    };
    std::vector<Unit> units = {{1e3, "K"}, {1e6, "M"}, {1e9, "B"}, {1e12, "T"}};
    // Patterns: YYYY YY, MMMM (January) MMM (Jan) MM M, DD D, dddd (Monday) ddd (Mon), HH H, hh h (12 hours), mm, ss, A (am/pm).
    // Other letters stand between single quotes
    std::string date = "MMM D, YYYY", clock = "h:mm A", dateTime = "MMM D, YYYY h:mm A";
    std::array<std::string, 12> months = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    std::array<std::string, 12> monthsShort = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    std::array<std::string, 7> days = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    std::array<std::string, 7> daysShort = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    std::string am = "AM", pm = "PM";
    i32 offsetMinutes = 0; // of the player's clock from UTC: times are seconds since 1970 in UTC
    bool rightToLeft = false; // System::setMirrored(locale.rightToLeft) turns the layout around
    // What a screen reader says besides the screen's own words: one for each AccessRole, empty ones are left out
    std::array<std::string, static_cast<size_t>(AccessRole::Count)> roles = {"", "", "", "heading", "image", "button", "switch", "slider", "choice", "option", "text field", "list", "", "stepper", "pad", "key", "link", "dialog", "progress"};
    std::string on = "on", off = "off", chosen = "selected", dimmed = "unavailable", empty = "empty", rowOf = "{row} of {rows}";
};

// "ko", "ko-KR", "pt_BR" ...; English for a language that isn't known. Month and day names are there for English, Korean, Japanese and Chinese;
// the others write dates in numbers. A screen reader's words are there for English and Korean, empty for the others
Locale localeOf(std::string_view language);

// "zero", "one", "two", "few", "many" or "other"
const char* pluralForm(PluralRule rule, f64 number);

void appendGrouped(std::string& out, const Locale& locale, f64 number, int decimals);
void appendShort(std::string& out, const Locale& locale, f64 number, int decimals); // 1.2K; at most this many decimals
void appendDate(std::string& out, const Locale& locale, i64 seconds, std::string_view pattern);
// "one=# item;other=# items;0=nothing": the choice for the number (its own value first, then its form, then "other"), # is the number
void appendPlural(std::string& out, const Locale& locale, f64 number, std::string_view choices);
// "male=He;female=She;other=They"
void appendChoice(std::string& out, std::string_view word, std::string_view choices);

} // namespace mkui
