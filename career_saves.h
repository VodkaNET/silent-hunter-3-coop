#pragma once

#include "port_save.h"
#include <vector>

namespace sh3::saves {

enum class Stage { before, sea, after };

struct Record {
    std::filesystem::path root, source;
    std::filesystem::file_time_type stamp{};
    int index = 0;
    Stage stage = Stage::before;
    std::string name, rank, date, saved, start, end, boat, type, flotilla, base, grid;
    std::string renown, ships, tonnage;
    std::optional<patrol::PortSave> port;
    std::string error;
    bool departure() const;
};

std::filesystem::path resolveFolder(const std::filesystem::path& folder);
std::vector<Record> list(const std::filesystem::path& folder, const std::filesystem::path& game);
} // namespace sh3::saves
