#pragma once
#include <atomic>
#include <string>

namespace l10n {

enum class Language { russian, english };
inline std::atomic<Language> current{Language::russian};

inline Language language() noexcept { return current.load(std::memory_order_relaxed); }
inline void select(Language value) noexcept { current.store(value, std::memory_order_relaxed); }
void load(const wchar_t* ini);
bool save(const wchar_t* ini);

// Both strings have static storage. No allocations for per-frame labels or file filters.
template<class Char>
struct Translation {
    const Char* ru;
    const Char* en;
    const Char* operator()() const noexcept {
        return language() == Language::english ? en : ru;
    }
};
using Text = Translation<char>;
using WideText = Translation<wchar_t>;

#define UI_LABEL(id, ru, en) inline constexpr Text id{ru, en};
#define UI_WLABEL(id, ru, en) inline constexpr WideText id{ru, en};
#define UI_STATUS UI_LABEL
#define UI_WSTATUS UI_WLABEL
#include "ui_strings.inc"
#undef UI_LABEL
#undef UI_WLABEL
#undef UI_STATUS
#undef UI_WSTATUS

// Re-render previously stored notices when switching languages mid-session.
std::string display(const std::string& message);
std::wstring display(const std::wstring& message);
} // namespace l10n
