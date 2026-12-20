#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "patrol_watch.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <cstring>

namespace sh3::patrol {
namespace {
double distance(Position a, Position b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
template<class T> double component(const char* data) {
    T value;
    std::memcpy(&value, data, sizeof(value));
    return value;
}
Position coordinates(const char* data, unsigned stride, bool wide, bool reversed) {
    const auto get = wide ? component<double> : component<float>;
    return reversed ? Position{get(data + stride), get(data)} : Position{get(data), get(data + stride)};
}
}

std::int64_t gmtSeconds(const std::string& gmt) {
    SYSTEMTIME t{};
    FILETIME ft{};
    if (gmt.size() != 20 || gmt.back() != 'Z' ||
        sscanf_s(gmt.c_str(), "%4hu-%2hu-%2huT%2hu:%2hu:%2huZ", &t.wYear, &t.wMonth, &t.wDay,
                    &t.wHour, &t.wMinute, &t.wSecond) != 6 || t.wYear < 1939 || t.wYear > 1945 ||
        !SystemTimeToFileTime(&t, &ft)) return 0;
    return ((std::int64_t(ft.dwHighDateTime) << 32) + ft.dwLowDateTime) / 10000000;
}

void Watch::sample(const career::Station& area, std::int64_t now, std::optional<Position> point) {
    if (now && last_ && now < last_) progress = {};
    const bool inside = now && point && area.contains(point->x, point->y);
    if (inside) {
        if (progress.seconds < 0) progress.seconds = 0;
        // Count only consecutive confirmed samples. No credit for gaps, clock
        // jumps during loading, time outside the grid or real-world seconds.
        if (progress.inside && now > last_ && now - last_ <= 900)
            progress.seconds = std::min(area.seconds, progress.seconds + int(now - last_));
    }
    progress.inside = inside;
    progress.located = now && point.has_value();
    if (now) last_ = now;
}

HostTrack::HostTrack(DWORD pid, Position departure)
    : game_(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid)), departure_(departure) {
    verifiedUtilsBase(game_.get());
    if (std::abs(departure.x) < 100 || std::abs(departure.y) < 100) return;
    // At spawn, find numeric position pairs in SH3's local simulation data.
    // Keep only their addresses, never serialize the process data.
    std::vector<char> data(1024 * 1024 + 24);
    MEMORY_BASIC_INFORMATION region{};
    for (std::uintptr_t cursor = 0; VirtualQueryEx(game_.get(), reinterpret_cast<void*>(cursor),
                                                   &region, sizeof(region));) {
        const auto start = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const auto end = start + region.RegionSize;
        if (end <= cursor) break;
        cursor = end;
        if (region.State != MEM_COMMIT || region.Type != MEM_PRIVATE || region.Protect != PAGE_READWRITE) continue;
        for (auto block = start; block < end;) {
            const auto length = std::min<size_t>(end - block, data.size() - 24);
            SIZE_T bytes{};
            if (ReadProcessMemory(game_.get(), reinterpret_cast<void*>(block), data.data(),
                                  std::min<size_t>(end - block, length + 24), &bytes)) {
                for (size_t offset = 0; offset < length; offset += 4) {
                    const auto* at = data.data() + offset;
                    for (bool wide : {false,true}) {
                        const unsigned size = wide ? 8 : 4;
                        if (offset + size > bytes) continue;
                        const double first = wide ? component<double>(at) : component<float>(at);
                        const bool reversed = std::abs(first - departure.y) <= 3;
                        if (!reversed && !(std::abs(first - departure.x) <= 3)) continue;
                        for (auto step : {size, 2 * size}) {
                            if (offset + step + size > bytes) continue;
                            const auto pos = coordinates(at, step, wide, reversed);
                            if (distance(pos, departure) <= 3) {
                                if (copies_.size() >= 512) { copies_.clear(); return; }
                                copies_.push_back({block + offset, step, wide, reversed, pos});
                            }
                        }
                    }
                }
            }
            block += length;
        }
    }
}

std::optional<Position> HostTrack::sample(std::int64_t now) {
    if (!now) return {};
    if (last_ && now < last_) copies_.clear();
    const double limit = last_ ? 15.0 * double(now - last_) + 8 : 100;
    last_ = now;
    std::vector<Copy> moving;
    copies_.erase(std::remove_if(copies_.begin(), copies_.end(), [&](Copy& copy) {
        char data[24]{};
        SIZE_T read{};
        const auto length = copy.stride + (copy.wide ? 8u : 4u);
        if (!ReadProcessMemory(game_.get(), reinterpret_cast<void*>(copy.address), data, length, &read)
            || read != length) return true;
        const auto pos = coordinates(data, copy.stride, copy.wide, copy.reversed);
        if (!(distance(pos, copy.last) <= limit)) return true;
        copy.last = pos;
        if (acquired_ || distance(pos, departure_) >= 15) moving.push_back(copy);
        return false;
    }), copies_.end());

    // A saved spawn, route marker or single camera vector is insufficient.
    // Require agreement from separate vectors and reject competing clusters.
    std::optional<Position> fix;
    for (size_t i = 0; i < moving.size(); ++i) {
        for (size_t j = i + 1; j < moving.size(); ++j) {
            if (moving[j].address - moving[i].address < 24 ||
                distance(moving[i].last, moving[j].last) > 3) continue;
            if (fix && distance(*fix, moving[i].last) > 6) return {};
            fix = moving[i].last;
            break;
        }
    }
    if (fix && !acquired_) {
        copies_.erase(std::remove_if(copies_.begin(), copies_.end(), [&](const Copy& copy) {
            return distance(*fix, copy.last) > 6;
        }), copies_.end());
        acquired_ = true;
    }
    return fix;
}

#ifdef SH3_ARMAMENT_TEST
HostTrack::HostTrack(Position start)
    : game_(OpenProcess(PROCESS_VM_READ, FALSE, GetCurrentProcessId())), departure_(start) {}

void HostTrack::testPositions() {
    const Position start{-286145,5673412};
    HostTrack track(start);
    struct Record { double x, z, y, unused; };
    volatile Record data[5]{};
    for (auto& row : data) {
        row.x = start.x;
        row.y = start.y;
        track.copies_.push_back({reinterpret_cast<std::uintptr_t>(&row),16,true,false,start});
    }
    const auto test = [](bool ok) { if (!ok) throw std::runtime_error("Patrol position verification"); };
    test(!track.sample(1));
    data[0].y += 20;
    test(!track.sample(3)); // One moving vector could be a camera.
    data[1].y += 20;
    data[3].x -= 20;
    data[4].x -= 20;
    test(!track.sample(5)); // Two conflicting clusters.
    data[4].x += 10;
    auto fix = track.sample(6);
    test(fix && fix->x == start.x && fix->y == start.y + 20);
    data[0].x += 2000;
    test(!track.sample(7)); // Impossible displacement, only one usable copy left.
}
#endif

} // namespace sh3::patrol
