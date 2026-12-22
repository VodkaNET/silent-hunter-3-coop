#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "ui_text.h"
#include <string_view>

namespace l10n {

void load(const wchar_t* ini) {
    wchar_t value[16]{};
    GetPrivateProfileStringW(L"Interface", L"Language", L"ru", value, 16, ini);
    select(_wcsicmp(value, L"en") == 0 ? Language::english : Language::russian);
}

bool save(const wchar_t* ini) {
    return WritePrivateProfileStringW(L"Interface", L"Language",
        language() == Language::english ? L"en" : L"ru", ini) != FALSE;
}

namespace {
#define UI_LABEL(...)
#define UI_WLABEL(...)
#define UI_STATUS(id, ru, en) id,
#define UI_WSTATUS(...)
constexpr Text statuses[]{
#include "ui_strings.inc"
};
#undef UI_STATUS
#undef UI_WSTATUS
#define UI_STATUS(...)
#define UI_WSTATUS(id, ru, en) id,
constexpr WideText wideStatuses[]{
#include "ui_strings.inc"
};
#undef UI_LABEL
#undef UI_WLABEL
#undef UI_STATUS
#undef UI_WSTATUS

// Only match complete notices or known fixed parts of formatted notices.
// Never run translation over player names, game files, or network payloads.
template<class Char, size_t N>
std::basic_string<Char> translate(const std::basic_string<Char>& message,
                                  const Translation<Char> (&entries)[N]) {
    const bool en = language() == Language::english;
    using View = std::basic_string_view<Char>;
    const View value(message);
    View prefix, suffix, newPrefix, newSuffix;
    for (const auto& entry : entries) {
        const View from(en ? entry.ru : entry.en);
        const View to(en ? entry.en : entry.ru);
        if (value == from) return std::basic_string<Char>(to);
        if (from.size() >= value.size()) continue;
        if (from.size() > prefix.size() && value.substr(0, from.size()) == from) {
            prefix = from;
            newPrefix = to;
        }
        if (from.size() > suffix.size() && value.substr(value.size()-from.size()) == from) {
            suffix = from;
            newSuffix = to;
        }
    }
    if (prefix.empty() || prefix.size() + suffix.size() > value.size()) return message;
    std::basic_string<Char> result(newPrefix);
    result.append(value.substr(prefix.size(), value.size() - prefix.size() - suffix.size()));
    result.append(newSuffix);
    return result;
}
} // namespace

std::string display(const std::string& message) { return translate(message, statuses); }
std::wstring display(const std::wstring& message) { return translate(message, wideStatuses); }

} // namespace l10n
