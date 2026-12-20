#pragma once

#include "native_patrol.h"

namespace sh3::patrol {

struct ScoreRow {
    std::wstring captain;
    Score score;
};

struct ScoreImage {
    std::array<ScoreRow, 2> rows;
};

ScoreImage readScoreImage(const std::filesystem::path& file);
ScoreImage readScoreWindow(DWORD pid);
int findHostRow(const ScoreImage& image, std::wstring_view lanName);
std::string scoreCaptainLabel(std::wstring_view captain);

} // namespace sh3::patrol
