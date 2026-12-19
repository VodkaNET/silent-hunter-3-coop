#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "career_renown.h"
#include "time_control.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace sh3::renown {
namespace {

using Path = std::filesystem::path;
using View = std::string_view;

View trim(View text) {
    const auto first = text.find_first_not_of(" \t\r");
    return first == text.npos ? View{} : text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

template<class Value>
std::optional<Value> number(View text) {
    if (text.empty()) return {};
    Value value{};
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return {};
    return value;
}

struct Field {
    size_t offset = 0;
    View text;
};

template<class Visit>
void readFields(View document, Visit visit) {
    View section;
    for (size_t start = 0; start < document.size();) {
        const auto eol = document.find('\n', start);
        auto line = document.substr(start, eol == View::npos ? View::npos : eol - start);
        if (start == 0 && line.substr(0, 3) == "\xef\xbb\xbf") line.remove_prefix(3);
        start = eol == View::npos ? document.size() : eol + 1;
        line = trim(line.substr(0, line.find_first_of(";#")));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            visit(section, View{}, Field{});
            continue;
        }
        const auto equals = line.find('=');
        if (equals == View::npos) continue;
        const auto field = trim(line.substr(equals + 1));
        if (!field.empty()) {
            visit(section, trim(line.substr(0, equals)), Field{static_cast<size_t>(field.data() - document.data()), field});
        }
    }
}

std::string read(const Path& file) {
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error || !size || size > 4 * 1024 * 1024) throw std::runtime_error("Не удалось прочитать конфиг SH3.");
    std::ifstream input(file, std::ios::binary);
    std::string text(static_cast<size_t>(size), '\0');
    if (!input.read(text.data(), static_cast<std::streamsize>(text.size())) ||
        input.peek() != std::char_traits<char>::eof() || text.find('\0') != std::string::npos) {
        throw std::runtime_error("Файл SH3 занят или имеет неподдерживаемый формат.");
    }
    return text;
}

Path adjacent(const Path& source, const wchar_t* suffix) {
    auto path = source;
    path += suffix;
    return path;
}

Path flotilla(const Path& game) {
    if (game.empty() || !std::filesystem::is_regular_file(game / L"sh3.exe")) {
        throw std::runtime_error("Сначала выбери sh3.exe.");
    }
    return game / L"data/Cfg/Flotilla.cfg";
}

// A second panel must wait until the first has finished editing the same file.
Handle lockFile(const Path& file) {
    const auto lock = CreateFileW(adjacent(file, L".coop-renown.lock").c_str(), GENERIC_WRITE | DELETE,
                                  0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("Файл занят или у панели нет доступа на запись.");
    }
    return Handle(lock);
}

void replace(const Path& file, const std::string& original, const std::string& updated, const Path* backup = nullptr) {
    const auto temporary = adjacent(file, L".coop-renown.tmp");
    try {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out.write(updated.data(), static_cast<std::streamsize>(updated.size()))) {
            throw std::runtime_error("Не удалось записать временный конфиг SH3.");
        }
        out.close();
        if (!out) throw std::runtime_error("Не удалось сохранить временный конфиг SH3.");
        if (!gameProcesses().empty()) throw std::runtime_error("Закрой Silent Hunter III перед изменением заслуг.");
        if (read(file) != original) throw std::runtime_error("Игра или другая программа изменила конфиг. Повтори действие.");
        if (!ReplaceFileW(file.c_str(), temporary.c_str(), backup ? backup->c_str() : nullptr, 0, nullptr, nullptr)) {
            throw std::runtime_error("Не удалось записать конфиг SH3. Проверь доступ к папке игры или сейва.");
        }
    } catch (...) {
        DeleteFileW(temporary.c_str());
        throw;
    }
}

void checkAmount(int amount) {
    if (amount < 1 || amount > maxAdd) throw std::runtime_error("Введи прибавку от 1 до 1 000 000.");
}

std::vector<Field> startingFields(View text) {
    std::vector<Field> fields;
    readFields(text, [&](View section, View key, Field field) {
        constexpr View prefix = "PlayerStartRenown";
        if (section == "Flotilla" && key.substr(0, prefix.size()) == prefix &&
            number<int>(key.substr(prefix.size()))) {
            const auto value = number<int>(field.text);
            if (!value || *value < 0) throw std::runtime_error("Не удалось прочитать стартовые заслуги в Flotilla.cfg.");
            fields.push_back(field);
        }
    });
    if (fields.empty()) throw std::runtime_error("В Flotilla.cfg нет параметров PlayerStartRenown.");
    return fields;
}

std::string boostedStarting(std::string text, const std::vector<Field>& fields, int amount) {
    for (auto it = fields.rbegin(); it != fields.rend(); ++it) {
        const auto total = static_cast<long long>(*number<int>(it->text)) + amount;
        if (total > 10000000) throw std::runtime_error("Слишком большое значение стартовых заслуг.");
        text.replace(it->offset, it->text.size(), std::to_string(total));
    }
    return text;
}

} // namespace

Path startingBackup(const Path& game) {
    if (game.empty()) return {};
    return adjacent(game / L"data/Cfg/Flotilla.cfg", L".coop-renown.bak");
}

int addStarting(const Path& game, int amount) {
    checkAmount(amount);
    const auto file = flotilla(game);
    const auto lock = lockFile(file);
    const auto backup = startingBackup(game);
    if (std::filesystem::exists(backup)) throw std::runtime_error("Сначала восстанови предыдущие стартовые значения.");
    const auto original = read(file);
    const auto fields = startingFields(original);
    replace(file, original, boostedStarting(original, fields, amount), &backup);
    return static_cast<int>(fields.size());
}

void restoreStarting(const Path& game) {
    const auto file = flotilla(game);
    const auto lock = lockFile(file);
    const auto backup = startingBackup(game);
    const auto original = read(backup);
    const auto current = read(file);
    if (current != original) {
        const auto savedFields = startingFields(original);
        const auto currentFields = startingFields(current);
        const auto delta = static_cast<long long>(*number<int>(currentFields.front().text)) -
                           *number<int>(savedFields.front().text);
        if (delta < 1 || delta > maxAdd || boostedStarting(original, savedFields, static_cast<int>(delta)) != current) {
            throw std::runtime_error("Flotilla.cfg изменился после прибавки. Исходный файл сохранён рядом в .coop-renown.bak.");
        }
        replace(file, current, original);
    }
    if (!DeleteFileW(backup.c_str())) throw std::runtime_error("Исходные значения на месте. Не удалось убрать копию .bak.");
}

PatrolGrant addPatrol(const Path& patrolFile, int amount) {
    checkAmount(amount);
    if (_wcsicmp(patrolFile.filename().c_str(), L"Patrols_0.cfg") != 0) {
        throw std::runtime_error("Выбери Patrols_0.cfg в папке нужной карьеры.");
    }
    const auto lock = lockFile(patrolFile);
    const auto original = read(patrolFile);
    struct Patrol {
        int number = -1;
        int year = 0, month = 0, day = 0;
        std::optional<Field> delta;
    } last;
    readFields(original, [&](View section, View key, Field field) {
        constexpr View prefix = "PATROL ";
        if (section.substr(0, prefix.size()) != prefix) return;
        const auto ordinal = number<int>(section.substr(prefix.size()));
        if (!ordinal || *ordinal < 0 || *ordinal < last.number) return;
        if (key.empty() || last.number != *ordinal) last = Patrol{*ordinal};
        if (key == "EndYear") last.year = number<int>(field.text).value_or(0);
        else if (key == "EndMonth") last.month = number<int>(field.text).value_or(0);
        else if (key == "EndDay") last.day = number<int>(field.text).value_or(0);
        else if (key == "DeltaRenown") {
            if (last.delta) throw std::runtime_error("В последнем патруле повторяется DeltaRenown.");
            last.delta = field;
        }
    });
    if (last.number < 0 || last.year < 1939 || last.month < 1 || last.month > 12 || last.day < 1 || last.day > 31) {
        throw std::runtime_error("Заверши текущий патруль и вернись в штаб. Для новой карьеры используй стартовую прибавку.");
    }
    const auto before = last.delta ? number<double>(last.delta->text) : std::nullopt;
    if (!before || !std::isfinite(*before)) throw std::runtime_error("В последнем патруле нет корректного DeltaRenown.");
    const auto after = *before + amount;
    if (after > 10000000) throw std::runtime_error("Слишком большое значение заслуг за патруль.");
    std::ostringstream value;
    value.imbue(std::locale::classic());
    value << std::fixed << std::setprecision(6) << after;
    auto updated = original;
    updated.replace(last.delta->offset, last.delta->text.size(), value.str());
    const auto backup = adjacent(patrolFile, L".coop-renown.bak");
    replace(patrolFile, original, updated, std::filesystem::exists(backup) ? nullptr : &backup);
    return {last.number, *before, after, backup};
}

} // namespace sh3::renown
