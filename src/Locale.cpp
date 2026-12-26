#include "mkui/Locale.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mkui {
namespace {

// The part of "a=x;b=y" after "a="; false when it isn't there
bool choiceOf(std::string_view choices, std::string_view name, std::string_view& out) {
    for (size_t at = 0; at <= choices.size();) {
        const size_t end = std::min(choices.find(';', at), choices.size());
        const std::string_view one = choices.substr(at, end - at);
        const size_t equals = one.find('=');
        if (equals != std::string_view::npos && one.substr(0, equals) == name) return out = one.substr(equals + 1), true;
        at = end + 1;
    }
    return false;
}

void numericDates(Locale& l, const char* date) {
    l.date = date;
    l.clock = "HH:mm";
    l.dateTime = l.date + " HH:mm";
}

} // namespace

Locale localeOf(std::string_view name) {
    Locale l;
    std::string language(name.substr(0, name.find_first_of("-_")));
    for (char& c : language) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    const auto is = [&](std::initializer_list<const char*> names) {
        return std::any_of(names.begin(), names.end(), [&](const char* n) { return language == n; });
    };
    if (is({"en"})) {
        if (name.size() > 2 && name.substr(3) != "US") l.date = "D MMM YYYY", l.clock = "HH:mm", l.dateTime = "D MMM YYYY HH:mm";
        return l;
    }
    l.roles = {}, l.on = l.off = l.chosen = l.dimmed = l.empty = "", l.rowOf = "{row} / {rows}";
    if (is({"ko"})) {
        l.roles = {"", "", "", "제목", "그림", "버튼", "스위치", "슬라이더", "선택", "옵션", "입력란", "목록", "", "증감", "패드", "키", "링크", "대화 상자", "진행"};
        l.on = "켜짐", l.off = "꺼짐", l.chosen = "선택됨", l.dimmed = "사용할 수 없음", l.empty = "비어 있음", l.rowOf = "{rows}개 중 {row}번째";
        l.plural = PluralRule::None;
        l.units = {{1e4, "만"}, {1e8, "억"}, {1e12, "조"}};
        l.date = "YYYY년 M월 D일", l.clock = "A h:mm", l.dateTime = "YYYY년 M월 D일 A h:mm";
        l.days = {"일요일", "월요일", "화요일", "수요일", "목요일", "금요일", "토요일"};
        l.daysShort = {"일", "월", "화", "수", "목", "금", "토"};
        l.am = "오전", l.pm = "오후";
        for (size_t i = 0; i < 12; ++i) l.months[i] = l.monthsShort[i] = std::to_string(i + 1) + "월";
    } else if (is({"ja", "zh"})) {
        const bool japanese = language == "ja", traditional = name.find("TW") != std::string_view::npos || name.find("HK") != std::string_view::npos || name.find("Hant") != std::string_view::npos;
        l.plural = PluralRule::None;
        l.units = {{1e4, japanese || !traditional ? "万" : "萬"}, {1e8, japanese ? "億" : traditional ? "億" : "亿"}, {1e12, japanese || traditional ? "兆" : "万亿"}};
        numericDates(l, "YYYY年M月D日");
        for (size_t i = 0; i < 12; ++i) l.months[i] = l.monthsShort[i] = std::to_string(i + 1) + "月";
        if (japanese) {
            l.days = {"日曜日", "月曜日", "火曜日", "水曜日", "木曜日", "金曜日", "土曜日"};
            l.daysShort = {"日", "月", "火", "水", "木", "金", "土"};
            l.am = "午前", l.pm = "午後";
        } else {
            l.days = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
            l.daysShort = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
            l.am = "上午", l.pm = "下午";
        }
    } else if (is({"de", "nl", "da", "id", "tr", "it", "es", "el"})) {
        l.group = ".", l.decimal = ",";
        numericDates(l, is({"de", "da", "tr"}) ? "DD.MM.YYYY" : language == "nl" ? "DD-MM-YYYY" : "DD/MM/YYYY");
        if (is({"de", "da", "es"})) l.percent = "#\xC2\xA0%";
        if (language == "tr") l.percent = "%#";
        if (language == "id") l.plural = PluralRule::None;
        l.units = {{1e6, language == "de" ? " Mio." : " M"}, {1e9, language == "de" ? " Mrd." : " MM"}};
        if (language != "de" && language != "es") l.units = {{1e3, "K"}, {1e6, "M"}, {1e9, "B"}};
    } else if (is({"fr", "pt"})) {
        l.group = language == "fr" ? "\xE2\x80\xAF" : ".", l.decimal = ",";
        l.plural = PluralRule::ZeroOne;
        if (language == "fr") l.percent = "#\xC2\xA0%";
        else if (name.find("PT") != std::string_view::npos) l.plural = PluralRule::One;
        l.units = {{1e3, language == "fr" ? " k" : " mil"}, {1e6, language == "fr" ? " M" : " mi"}, {1e9, language == "fr" ? " Md" : " bi"}};
        numericDates(l, "DD/MM/YYYY");
    } else if (is({"ru", "uk", "pl", "cs", "sk", "sv", "fi", "nb", "no"})) {
        l.group = "\xC2\xA0", l.decimal = ",", l.percent = "#\xC2\xA0%";
        l.plural = is({"ru", "uk"}) ? PluralRule::Slavic : language == "pl" ? PluralRule::Polish : is({"cs", "sk"}) ? PluralRule::Czech : PluralRule::One;
        if (is({"ru"})) l.units = {{1e3, " тыс."}, {1e6, " млн"}, {1e9, " млрд"}};
        else if (is({"uk"})) l.units = {{1e3, " тис."}, {1e6, " млн"}, {1e9, " млрд"}};
        else if (is({"pl"})) l.units = {{1e3, " tys."}, {1e6, " mln"}, {1e9, " mld"}}, l.percent = "#%";
        numericDates(l, language == "sv" ? "YYYY-MM-DD" : "DD.MM.YYYY");
    } else if (is({"ar", "he", "fa", "ur"})) {
        l.rightToLeft = true;
        l.plural = language == "ar" ? PluralRule::Arabic : language == "he" ? PluralRule::Hebrew : PluralRule::One;
        numericDates(l, "DD/MM/YYYY");
    } else if (is({"th", "vi"})) {
        l.plural = PluralRule::None;
        if (language == "vi") l.group = ".", l.decimal = ",";
        numericDates(l, "DD/MM/YYYY");
    } else if (is({"hi"})) {
        l.groupNext = 2;
        l.plural = PluralRule::ZeroOne;
        numericDates(l, "DD/MM/YYYY");
    } else {
        return Locale{};
    }
    l.language = language;
    return l;
}

const char* pluralForm(PluralRule rule, f64 number) {
    const f64 n = std::fabs(number);
    const bool whole = n == std::floor(n) && n < 1e15;
    const u64 i = whole ? static_cast<u64>(n) : 0;
    const u64 ten = i % 10, hundred = i % 100;
    switch (rule) {
    case PluralRule::None: break;
    case PluralRule::One: return n == 1.0 ? "one" : "other";
    case PluralRule::ZeroOne: return n < 2.0 ? "one" : "other";
    case PluralRule::Slavic:
        if (!whole) return "other";
        if (ten == 1 && hundred != 11) return "one";
        return ten >= 2 && ten <= 4 && (hundred < 12 || hundred > 14) ? "few" : "many";
    case PluralRule::Polish:
        if (!whole) return "other";
        if (i == 1) return "one";
        return ten >= 2 && ten <= 4 && (hundred < 12 || hundred > 14) ? "few" : "many";
    case PluralRule::Czech:
        if (!whole) return "many";
        return i == 1 ? "one" : i >= 2 && i <= 4 ? "few" : "other";
    case PluralRule::Arabic:
        if (!whole) return "other";
        if (i < 3) return i == 0 ? "zero" : i == 1 ? "one" : "two";
        return hundred >= 3 && hundred <= 10 ? "few" : hundred >= 11 ? "many" : "other";
    case PluralRule::Hebrew: return n == 1.0 ? "one" : n == 2.0 ? "two" : "other";
    }
    return "other";
}

void appendGrouped(std::string& out, const Locale& locale, f64 number, int decimals) {
    if (!std::isfinite(number)) {
        out += '-';
        return;
    }
    char buf[352]; // the largest double has 309 digits
    const int length = std::snprintf(buf, sizeof(buf), "%.*f", std::clamp(decimals, 0, 20), std::fabs(number));
    const std::string_view all(buf, static_cast<size_t>(std::clamp(length, 0, static_cast<int>(sizeof(buf)) - 1)));
    const size_t dot = std::min(all.find('.'), all.size());
    if (number < 0.0 && all.find_first_not_of("0.") != std::string_view::npos) out += '-'; // not "-0"
    const size_t last = std::max(1u, locale.groupSize), next = std::max(1u, locale.groupNext);
    for (size_t i = 0; i < dot; ++i) {
        const size_t left = dot - i;
        if (i > 0 && left >= last && (left - last) % next == 0) out += locale.group;
        out += all[i];
    }
    if (dot < all.size()) {
        out += locale.decimal;
        out += all.substr(dot + 1);
    }
}

void appendShort(std::string& out, const Locale& locale, f64 number, int decimals) {
    const Locale::Unit* unit = nullptr;
    const f64 scale = std::pow(10.0, std::clamp(decimals, 0, 6));
    for (const Locale::Unit& u : locale.units)
        if (u.size > 0.0 && std::fabs(number) >= u.size) unit = &u;
    f64 shown = unit ? number / unit->size : number;
    shown = std::trunc(shown * scale + (shown < 0.0 ? -1e-9 : 1e-9)) / scale; // down: 999,999 isn't 1M yet
    int used = 0;
    for (f64 step = 1.0; used < std::clamp(decimals, 0, 6) && std::fabs(shown * step - std::round(shown * step)) > 1e-6; step *= 10.0) ++used;
    appendGrouped(out, locale, shown, used);
    if (unit) out += unit->name;
}

void appendDate(std::string& out, const Locale& locale, i64 seconds, std::string_view pattern) {
    seconds = std::clamp<i64>(seconds, -62135596800, 253402300799) + static_cast<i64>(locale.offsetMinutes) * 60; // years 1 to 9999
    const i64 day = (seconds >= 0 ? seconds : seconds - 86399) / 86400;
    const u32 inDay = static_cast<u32>(seconds - day * 86400);
    // Days since 1970 to a date: years begin in March, so a leap day is the last one of its year
    const i64 shifted = day + 719468;
    const i64 era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
    const u32 ofEra = static_cast<u32>(shifted - era * 146097);
    const u32 yearOfEra = (ofEra - ofEra / 1460 + ofEra / 36524 - ofEra / 146096) / 365;
    const u32 ofYear = ofEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const u32 m = (5 * ofYear + 2) / 153;
    const u32 dayOfMonth = ofYear - (153 * m + 2) / 5 + 1, month = m < 10 ? m + 3 : m - 9;
    const i64 year = static_cast<i64>(yearOfEra) + era * 400 + (month <= 2 ? 1 : 0);
    const u32 weekday = static_cast<u32>(((day + 4) % 7 + 7) % 7); // 1970-01-01 was a Thursday
    const u32 hour = inDay / 3600, half = hour % 12 ? hour % 12 : 12;

    const auto number = [&](i64 value, size_t width) {
        const std::string digits = std::to_string(value);
        if (digits.size() < width) out.append(width - digits.size(), '0');
        out += digits;
    };
    for (size_t i = 0; i < pattern.size();) {
        const char c = pattern[i];
        if (c == '\'') { // letters that stay
            const size_t end = std::min(pattern.find('\'', i + 1), pattern.size());
            out += pattern.substr(i + 1, end - i - 1);
            i = end + 1;
            continue;
        }
        size_t n = 1;
        while (i + n < pattern.size() && pattern[i + n] == c) ++n;
        switch (c) {
        case 'Y': n == 2 ? number(year % 100, 2) : number(year, 1); break;
        case 'M':
            if (n >= 3) out += n >= 4 ? locale.months[month - 1] : locale.monthsShort[month - 1];
            else number(month, n);
            break;
        case 'D': number(dayOfMonth, n); break;
        case 'd': out += n >= 4 ? locale.days[weekday] : locale.daysShort[weekday]; break;
        case 'H': number(hour, n); break;
        case 'h': number(half, n); break;
        case 'm': number(inDay / 60 % 60, n); break;
        case 's': number(inDay % 60, n); break;
        case 'A': out += hour < 12 ? locale.am : locale.pm; break;
        default: out.append(n, c);
        }
        i += n;
    }
}

void appendPlural(std::string& out, const Locale& locale, f64 number, std::string_view choices) {
    std::string_view text;
    char exact[32];
    std::snprintf(exact, sizeof(exact), "%g", number);
    if (!choiceOf(choices, exact, text) && !choiceOf(choices, pluralForm(locale.plural, number), text) && !choiceOf(choices, "other", text)) {
        appendGrouped(out, locale, number, number == std::floor(number) ? 0 : 1);
        return;
    }
    for (const char c : text) {
        if (c == '#') appendGrouped(out, locale, number, number == std::floor(number) ? 0 : 1);
        else out += c;
    }
}

void appendChoice(std::string& out, std::string_view word, std::string_view choices) {
    std::string_view text;
    if (choiceOf(choices, word, text) || choiceOf(choices, "other", text)) out += text;
}

} // namespace mkui
