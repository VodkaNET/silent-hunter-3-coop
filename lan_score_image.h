#pragma once

#include "native_patrol.h"

namespace sh3::patrol {

struct ScoreRow {
    std::wstring captain;
    Score score;
};

struct ScoreImage {
    std::vector<ScoreRow> rows;
};

ScoreImage readScoreImage(const std::filesystem::path& file, size_t count);
ScoreImage readScoreWindow(DWORD pid, size_t count);
int findScoreRow(const ScoreImage& image, std::wstring_view lanName);
std::string scoreCaptainLabel(std::wstring_view captain);

} // namespace sh3::patrol
