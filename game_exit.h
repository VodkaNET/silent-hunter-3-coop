#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace sh3 {

// Match the crashing application's PID and creation time, not the reporting service's PID.
std::string gameFault(std::wstring_view xml, unsigned long pid, unsigned long long creation);
void collectGameFault(std::filesystem::path csv, unsigned long pid, unsigned long long creation,
                      std::string snapshot);

} // namespace sh3
