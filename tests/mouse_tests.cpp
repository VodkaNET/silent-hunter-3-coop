#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "game_input.h"

#include <iostream>
#include <stdexcept>

using sh3::MouseSensitivity;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Pointer {
    MouseSensitivity sensitivity;
    POINT current{};
    int writes = 0;
    bool writable = true;

    bool packet(LONG dx, LONG dy) {
        const POINT to{current.x + dx, current.y + dy};
        const auto inside = [](POINT p) {
            const RECT client{-1000, -1000, 1000, 1000};
            return PtInRect(&client, p) != FALSE;
        };
        bool handled = sensitivity.filter(current, to, inside, [&](POINT p) {
            ++writes;
            if (writable) current = p;
            return writable;
        });
        if (!handled) current = to;
        return handled;
    }
};

void motion() {
    Pointer p;
    require(!p.packet(5, -5) && !p.writes, "Default consumed movement");
    p.sensitivity.set(10);
    for (int i = 0; i < 10; ++i) p.packet(-1, 1);
    require(p.current.x == 4 && p.current.y == -4, "Slow movement lost");
    p.sensitivity.set(55);
    for (int i = 0; i < 100; ++i) p.packet(1, -2);
    require(p.current.x == 59 && p.current.y == -114, "Fraction drift");
    p.sensitivity.set(50);
    p.current = {300, 240}; // SH3 re-centred between packets.
    require(p.packet(20, -8) && p.current.x == 310 && p.current.y == 236, "Camera jumped");
    p.packet(1, 0);
    p.sensitivity.reset(); // Alt+Tab or a new sh3.exe.
    p.packet(1, 0);
    require(p.current.x == 310, "Stale fraction after focus change");
    p.sensitivity.set(200);
    p.packet(5, -9);
    require(p.current.x == 320 && p.current.y == 218, "Fast movement");
    p.current = {994, 0};
    const int writes = p.writes;
    require(!p.packet(4, 0) && !p.packet(9, 0) && !p.packet(-10, 0) && p.writes == writes,
            "Redirected a move across the game boundary");
    p.writable = false;
    require(!p.packet(-7, 0) && p.current.x == 990, "Swallowed a failed move");
    p.sensitivity.set(500);
    require(p.sensitivity.percent() == 100, "Invalid sensitivity accepted");
}

void profiles() {
    wchar_t file[MAX_PATH]{};
    require(GetTempFileNameW(std::filesystem::temp_directory_path().c_str(), L"sh3", 0, file) != 0,
            "Temp file");
    struct Cleanup {
        const wchar_t* file;
        ~Cleanup() { DeleteFileW(file); }
    } cleanup{file};
    using M = MouseSensitivity;
    require(M::load(file, true) == 100 && M::load(file, false) == 100, "Default setting");
    require(M::save(file, true, 55) && M::save(file, false, 80), "Saving profiles");
    require(M::load(file, true) == 55 && M::load(file, false) == 80, "Profiles mixed");
    require(!M::save(file, true, 0) && M::save(file, false, 100) &&
            M::load(file, true) == 55 && M::load(file, false) == 100, "Reset changed host");
    WritePrivateProfileStringW(L"Host", L"MouseSensitivity", L"-1", file);
    require(M::load(file, true) == 100, "Invalid config");
}
} // namespace

int main() {
    try {
        motion();
        profiles();
        std::cout << "Mouse movement, boundaries and independent settings passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
