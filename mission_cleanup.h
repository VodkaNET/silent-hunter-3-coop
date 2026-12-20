#pragma once

#include <filesystem>
#include <string_view>

namespace sh3::missions {

// Called only for a newly published .mis, never when reusing an existing file.
void installed(const std::filesystem::path& game, const std::filesystem::path& directory,
               std::string_view contents) noexcept;

} // namespace sh3::missions
