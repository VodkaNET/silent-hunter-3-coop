#pragma once

#include <windows.h>
#include <chrono>

namespace sh3 {

// Observe the stock LAN controller in the installed 1.4b build.
int observeNativeLan(DWORD pid, std::chrono::seconds duration);

} // namespace sh3
