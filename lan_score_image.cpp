#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "lan_score_image.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace sh3::patrol {
namespace {

namespace imaging = winrt::Windows::Graphics::Imaging;
using winrt::Windows::Globalization::Language;
using winrt::Windows::Media::Ocr::OcrEngine;
using winrt::Windows::Storage::Streams::Buffer;

struct Word {
    std::wstring text;
    float x, y, width, height;

    float middle() const { return y + height / 2; }
};

std::vector<Word> words(const OcrEngine& engine, const imaging::SoftwareBitmap& image) {
    std::vector<Word> output;
    if (!engine) return output;
    const auto result = engine.RecognizeAsync(image).get();
    for (const auto& line : result.Lines()) {
        for (const auto& word : line.Words()) {
            const auto r = word.BoundingRect();
            output.push_back({std::wstring(word.Text()), r.X, r.Y, r.Width, r.Height});
        }
    }
    return output;
}

std::optional<int> digits(std::wstring_view text) {
    int value = 0;
    if (text.empty() || text.size() > 8) return {};
    for (const auto c : text) {
        if (c < L'0' || c > L'9') return {};
        value = value * 10 + c - L'0';
    }
    return value;
}

std::optional<int> renown(std::wstring_view text) {
    const bool negative = !text.empty() && (text.front() == L'-' || text.front() == L'\x2212');
    if (negative) text.remove_prefix(1);
    const auto mark = text.find_first_of(L".,");
    if (mark == text.npos || mark > 7 || text.size() - mark - 1 > 2) return {};
    const auto whole = digits(text.substr(0, mark));
    const auto fraction = digits(text.substr(mark + 1));
    if (!whole || !fraction || *whole > 1000000) return {};
    const auto cents = *whole * 100 + *fraction * (text.size() - mark == 2 ? 10 : 1);
    return negative ? -cents : cents;
}

std::optional<int> tonnage(std::wstring_view text) {
    if (text == L"Нет" || text == L"нет" || text == L"НЕТ" || text == L"None" ||
        text == L"none" || text == L"No" || text == L"no" || text == L"Nein" || text == L"nein") return 0;
    return digits(text);
}

bool sameRow(const Word& a, const Word& b) {
    return std::abs(a.middle() - b.middle()) <= std::min(a.height, b.height) * 0.62f;
}

struct Reading {
    imaging::SoftwareBitmap bitmap;
    OcrEngine primary, alternative;
    Buffer pixels{nullptr};

    std::optional<int> readCell(float x, const Word& row, float gap) {
        const auto width = bitmap.PixelWidth();
        const auto height = bitmap.PixelHeight();
        if (!pixels) {
            pixels = Buffer(static_cast<uint32_t>(width * height * 4));
            pixels.Length(pixels.Capacity());
            bitmap.CopyToBuffer(pixels);
        }
        const int left = std::clamp(static_cast<int>(x - row.height * 0.7f), 0, width - 1);
        const int right = std::clamp(static_cast<int>(x + std::min(gap * 0.75f, row.height * 6)), left + 1, width);
        const int top = std::clamp(static_cast<int>(row.middle() - row.height * 0.8f), 0, height - 1);
        const int bottom = std::clamp(static_cast<int>(row.middle() + row.height * 0.8f), top + 1, height);
        constexpr int scale = 4;
        const int cropWidth = (right - left) * scale, cropHeight = (bottom - top) * scale;
        if (cropWidth > static_cast<int>(OcrEngine::MaxImageDimension()) ||
            cropHeight > static_cast<int>(OcrEngine::MaxImageDimension())) return {};
        const auto* input = pixels.data();
        Buffer crop(static_cast<uint32_t>(cropWidth * cropHeight));
        crop.Length(crop.Capacity());
        auto* output = crop.data();
        for (const int cutoff : {140, 115}) {
            for (int y = 0; y < cropHeight; ++y) {
                for (int xPixel = 0; xPixel < cropWidth; ++xPixel) {
                    const auto* pixel = input + ((top + y / scale) * width + left + xPixel / scale) * 4;
                    output[y * cropWidth + xPixel] = (pixel[0] + pixel[1] + pixel[2]) / 3 >= cutoff ? 0 : 255;
                }
            }
            const auto image = imaging::SoftwareBitmap::CreateCopyFromBuffer(crop, imaging::BitmapPixelFormat::Gray8,
                                                                            cropWidth, cropHeight);
            for (const auto& engine : {alternative, primary}) {
                const auto found = words(engine, image);
                if (found.size() != 1) continue;
                if (auto amount = tonnage(found.front().text)) return amount;
            }
        }
        return {};
    }
};

std::wstring captainText(const Word& row, float column, const std::vector<Word>& tokens) {
    std::vector<const Word*> nearby;
    for (const auto& word : tokens) {
        if (sameRow(word, row) && word.x + word.width < column - row.height && !tonnage(word.text)) nearby.push_back(&word);
    }
    std::sort(nearby.begin(), nearby.end(), [](const Word* a, const Word* b) { return a->x < b->x; });
    std::wstring text;
    float end = 0.0f;
    for (const auto* word : nearby) {
        if (!text.empty()) {
            if (word->x - end > row.height * 1.5f) break;
            text += L' ';
        }
        text += word->text;
        end = word->x + word->width;
    }
    return text;
}

std::optional<ScoreImage> readRows(Reading& source, const std::vector<Word>& english,
                                   const std::vector<Word>& localized, const std::vector<Word>& pointsRows) {
    const auto& top = pointsRows[0];
    const auto& bottom = pointsRows[1];
    const float h = (top.height + bottom.height) / 2;
    const float spacing = bottom.middle() - top.middle();
    if (std::abs(top.x - bottom.x) > h || spacing < h * 1.15f || spacing > h * 4.5f) return {};
    const float right = (top.x + bottom.x) / 2;
    std::vector<Word> cells;
    for (const auto* items : {&english, &localized}) {
        for (const auto& word : *items) {
            if (std::any_of(pointsRows.begin(), pointsRows.end(), [&](const Word& point) {return sameRow(word, point);}) &&
                right - word.x > 4 * h &&
                right - word.x < 38 * h && tonnage(word.text) &&
                std::none_of(cells.begin(), cells.end(), [&](const Word& known) {
                    return std::abs(word.x - known.x) < h * 0.5f && sameRow(word, known);
                })) cells.push_back(word);
        }
    }
    std::vector<float> columns;
    for (const auto& cell : cells) {
        if (std::none_of(columns.begin(), columns.end(), [&](float x) { return std::abs(x - cell.x) < h; })) {
            columns.push_back(cell.x);
        }
    }
    const auto field = [&](const Word& row, float x, float gap) -> std::optional<int> {
        for (const auto& cell : cells) {
            if (sameRow(row, cell) && std::abs(cell.x - x) < h) return tonnage(cell.text);
        }
        return source.readCell(x, row, gap);
    };
    std::optional<ScoreImage> accepted;
    for (float merchant : columns) {
        for (float warship : columns) {
            const auto firstGap = warship - merchant, secondGap = right - warship;
            if (firstGap < 4 * h || firstGap < secondGap * 0.65f || firstGap > secondGap * 1.55f) continue;
            const auto row = [&](const Word& points) -> std::optional<ScoreRow> {
                const auto trade = field(points, merchant, firstGap);
                const auto war = field(points, warship, secondGap);
                auto value = *renown(points.text);
                for (const auto& word : english) {
                    const auto gap = points.x - word.x - word.width;
                    if ((word.text == L"-" || word.text == L"\x2212") && sameRow(word, points) &&
                        gap >= 0 && gap < h * 0.4f) value = -std::abs(value);
                }
                auto captain = captainText(points, merchant, english);
                if (!trade || !war || captain.empty()) return {};
                const Score score{*trade, *war, value};
                if (!validScore(score)) return {};
                return ScoreRow{std::move(captain), score};
            };
            ScoreImage image;
            for (const auto& points : pointsRows) {
                auto parsed = row(points);
                if (!parsed) break;
                image.rows.push_back(std::move(*parsed));
            }
            if (image.rows.size() != pointsRows.size()) continue;
            if (accepted) return {};
            accepted = std::move(image);
        }
    }
    return accepted;
}

std::wstring nameKey(std::wstring_view name) {
    std::wstring key(name);
    if (!key.empty()) CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    key.erase(std::remove_if(key.begin(), key.end(), [](wchar_t ch) {
        return !IsCharAlphaNumericW(ch);
    }), key.end());
    return key;
}

int distance(std::wstring_view a, std::wstring_view b) {
    std::vector<int> costs(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) costs[j] = static_cast<int>(j);
    for (size_t i = 0; i < a.size(); ++i) {
        int diagonal = costs[0]++;
        for (size_t j = 0; j < b.size(); ++j) {
            const int next = std::min({costs[j] + 1, costs[j + 1] + 1, diagonal + (a[i] == b[j] ? 0 : 1)});
            diagonal = costs[j + 1];
            costs[j + 1] = next;
        }
    }
    return costs.back();
}

imaging::SoftwareBitmap capture(DWORD pid) {
    const auto window = GetForegroundWindow();
    DWORD owner = 0;
    RECT rect{};
    if (!window || !pid || !GetWindowThreadProcessId(window, &owner) || owner != pid ||
        IsIconic(window) || !GetClientRect(window, &rect) || rect.right < 400 || rect.bottom < 100) {
        throw std::runtime_error("Открой персональные результаты в активном окне SH3.");
    }
    const auto limit = std::min<int>(4096, OcrEngine::MaxImageDimension());
    const int largest = std::max<int>({limit, rect.right, rect.bottom});
    const int width = MulDiv(rect.right, limit, largest), height = MulDiv(rect.bottom, limit, largest);
    Buffer pixels(static_cast<uint32_t>(width * height * 4));
    pixels.Length(pixels.Capacity());
    auto* target = pixels.data();
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    auto dc = GetDC(window);
    auto memory = dc ? CreateCompatibleDC(dc) : nullptr;
    void* bits = nullptr;
    auto image = memory ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    auto old = image ? SelectObject(memory, image) : nullptr;
    if (old) SetStretchBltMode(memory, HALFTONE);
    const bool captured = old && StretchBlt(memory, 0, 0, width, height, dc, 0, 0, rect.right, rect.bottom, SRCCOPY)
        && GdiFlush() && GetForegroundWindow() == window && GetWindowThreadProcessId(window, &owner) && owner == pid;
    if (captured) std::memcpy(target, bits, pixels.Length());
    if (old) SelectObject(memory, old);
    if (image) DeleteObject(image);
    if (memory) DeleteDC(memory);
    if (dc) ReleaseDC(window, dc);
    if (!captured) throw std::runtime_error("Не удалось прочитать окно SH3. Попробуй оконный режим.");
    return imaging::SoftwareBitmap::CreateCopyFromBuffer(pixels, imaging::BitmapPixelFormat::Bgra8,
                                                         width, height, imaging::BitmapAlphaMode::Ignore);
}

imaging::SoftwareBitmap fromFile(const std::filesystem::path& file) {
    const auto screenshot = winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(file.wstring()).get();
    using winrt::Windows::Storage::FileAccessMode;
    const auto decoder = imaging::BitmapDecoder::CreateAsync(screenshot.OpenAsync(FileAccessMode::Read).get()).get();
    const auto max = OcrEngine::MaxImageDimension();
    const auto width = decoder.PixelWidth(), height = decoder.PixelHeight();
    if (width < 400 || height < 100) throw std::runtime_error("Открой скриншот всей таблицы персональных результатов.");
    imaging::BitmapTransform transform;
    const auto largest = std::max(width, height);
    if (largest > max) {
        transform.ScaledWidth(static_cast<unsigned>(static_cast<std::uint64_t>(width) * max / largest));
        transform.ScaledHeight(static_cast<unsigned>(static_cast<std::uint64_t>(height) * max / largest));
    }
    return decoder.GetSoftwareBitmapAsync(imaging::BitmapPixelFormat::Bgra8,
            imaging::BitmapAlphaMode::Ignore, transform, imaging::ExifOrientationMode::IgnoreExifOrientation,
            imaging::ColorManagementMode::DoNotColorManage).get();
}

ScoreImage recognize(const std::filesystem::path& file, DWORD pid, size_t count) {
    if (count < 2 || count > 8) throw std::runtime_error("Неизвестен состав похода.");
    try {
        winrt::init_apartment();
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        auto primary = OcrEngine::TryCreateFromLanguage(Language(L"en-US"));
        auto alternative = OcrEngine::TryCreateFromLanguage(Language(L"ru-RU"));
        if (!primary) primary = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!primary) throw std::runtime_error("Распознавание Windows недоступно. Проверь языковые компоненты Windows.");
        Reading source{pid ? capture(pid) : fromFile(file), primary, alternative};
        const auto english = words(primary, source.bitmap);
        const auto localized = words(alternative, source.bitmap);
        std::optional<ScoreImage> score;
        for (const auto& top : english) {
            if (!renown(top.text)) continue;
            std::vector<Word> points;
            for (const auto& cell : english) {
                if (renown(cell.text) && std::abs(cell.x - top.x) <= top.height)
                    points.push_back(cell);
            }
            if (points.size() != count) continue;
            std::sort(points.begin(), points.end(), [](const Word& a, const Word& b){ return a.middle() < b.middle(); });
            if (points.front().middle() != top.middle()) continue;
            bool consistent = true;
            for (size_t i = 1; i < count; ++i) {
                const auto spacing = points[i].middle() - points[i-1].middle();
                if (spacing < top.height || spacing > top.height * 4.5f) consistent = false;
            }
            if (!consistent) continue;
            if (auto rows = readRows(source, english, localized, points)) {
                if (score) throw std::runtime_error("Найдено несколько таблиц. Обрежь снимок до итогов матча.");
                score = std::move(rows);
            }
        }
        if (score) return *score;
        throw std::runtime_error("Не удалось уверенно прочитать строки всех игроков. Нужна вся таблица персональных результатов.");
    } catch (const winrt::hresult_error& error) {
        throw std::runtime_error("Распознавание Windows не открыло снимок: " + winrt::to_string(error.message()));
    }
}

} // namespace

ScoreImage readScoreImage(const std::filesystem::path& file, size_t count) {
    return recognize(file, 0, count);
}

ScoreImage readScoreWindow(DWORD pid, size_t count) {
    if (!pid) throw std::runtime_error("SH3 не подключена.");
    return recognize({}, pid, count);
}

std::string scoreCaptainLabel(std::wstring_view captain) {
    return winrt::to_string(captain);
}

int findScoreRow(const ScoreImage& image, std::wstring_view lanName) {
    const auto expected = nameKey(lanName);
    if (expected.empty()) return -1;
    int best = static_cast<int>(expected.size() / 4) + 1;
    int index = -1;
    for (size_t i = 0; i < image.rows.size(); ++i) {
        const int difference = distance(expected, nameKey(image.rows[i].captain));
        if (difference < best) {
            best = difference;
            index = static_cast<int>(i);
        } else if (difference == best) index = -1;
    }
    return index;
}

} // namespace sh3::patrol
