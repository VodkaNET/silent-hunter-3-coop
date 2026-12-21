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

StationEvent Watch::sample(const career::Station& area, std::int64_t now, std::optional<Position> point) {
    constexpr std::int64_t maxGap = 8; // game seconds between confirmed positions
    if (now && now < lastTime_) *this = {};
    if (now) lastTime_ = now;
    if (!now || !point || !std::isfinite(point->x) || !std::isfinite(point->y)) {
        // A missing fix is not an exit. Hold the display briefly without
        // advancing the counter. A missing clock breaks continuity entirely.
        gap_ = true;
        if (!now || !lastFix_ || now - lastFix_ > maxGap) {
            progress.located = progress.inside = false;
            lastFix_ = 0;
        }
        return StationEvent::none;
    }

    const bool inside = area.contains(point->x, point->y);
    const auto dt = now - lastFix_;
    const double clearance = std::min(area.halfWidth - std::abs(point->x - area.x),
                                      area.halfHeight - std::abs(point->y - area.y));
    // Only bridge brief dropouts well inside the square. Use the same
    // conservative speed and position tolerance as the host tracker.
    const bool continuous = !gap_ ||
        (dt <= maxGap && std::min(clearance_, clearance) > 15.0 * double(dt) + 8);
    StationEvent event = StationEvent::none;
    if (inside != lastInside_) event = inside ? StationEvent::entered : StationEvent::exited;
    if (inside && progress.seconds < area.seconds) {
        if (progress.seconds < 0) progress.seconds = 0;
        if (lastInside_ && lastFix_ && continuous && dt > 0 && dt <= 900)
            progress.seconds = std::min(area.seconds, progress.seconds + int(dt));
        if (progress.seconds == area.seconds) event = StationEvent::completed;
    }
    lastFix_ = now;
    clearance_ = clearance;
    gap_ = false;
    progress.located = true;
    progress.inside = lastInside_ = inside;
    return event;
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
                                copies_.push_back({block + offset, step, wide, reversed});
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
    plausible_ = 0;
    if (last_ && now < last_) {
        // Never follow addresses across a reload.
        copies_.clear();
        status_ = "clock_rewind";
        return {};
    }
    const auto dt = last_ ? now - last_ : 0;
    last_ = now;
    if (copies_.size() < 2) { status_ = "insufficient_sources"; return {}; }
    // A bad frame must not permanently erase a moving source. Bound each new
    // fix against the last consensus, never against a suspect observation.
    const Position origin = lastConfirmed_ ? anchor_ : departure_;
    const double limit = lastConfirmed_ ? 15.0 * double(now - lastConfirmed_) + 8 : 100;
    struct Reading { Copy* copy; Position point; };
    std::vector<Reading> candidates;
    bool moving = acquired_;
    for (auto& copy : copies_) {
        char data[24]{};
        SIZE_T read{};
        const auto length = copy.stride + (copy.wide ? 8u : 4u);
        if (!ReadProcessMemory(game_.get(), reinterpret_cast<void*>(copy.address), data, length, &read)
            || read != length) continue;
        const auto pos = coordinates(data, copy.stride, copy.wide, copy.reversed);
        if (!(distance(pos, origin) <= limit)) continue;
        if (distance(pos, departure_) > 6) moving = true;
        candidates.push_back({&copy, pos});
    }
    // Static mission records remain at the pier. A delayed live copy may
    // rejoin a previously confirmed moving copy, but two untrusted readings
    // cannot take over a track.
    if (moving) candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
        [&](const Reading& r) { return !r.copy->confirmed && distance(r.point, departure_) <= 6; }),
        candidates.end());
    plausible_ = candidates.size();
    std::optional<Position> fix;
    for (size_t i = 0; i < candidates.size(); ++i) {
        const auto& a = candidates[i];
        for (size_t j = i + 1; j < candidates.size(); ++j) {
            const auto& b = candidates[j];
            if (b.copy->address - a.copy->address < 24) continue;
            if (acquired_ && !a.copy->confirmed && !b.copy->confirmed) continue;
            // Under compression the two coordinates can be read on opposite
            // sides of a simulation tick. Only relax for an established pair.
            const double tolerance = a.copy->confirmed && b.copy->confirmed ?
                std::clamp(double(dt) * 2, 6.0, 30.0) : 3.0;
            if (distance(a.point, b.point) > tolerance) continue;
            const Position mid{(a.point.x+b.point.x)/2, (a.point.y+b.point.y)/2};
            if (fix && distance(*fix, mid) > tolerance + 3) {
                status_ = "conflicting_pairs";
                return {};
            }
            if (!fix) fix = mid;
        }
    }
    if (!fix) {
        status_ = plausible_ < 2 ? "insufficient_fixes" : "no_agreement";
        return {};
    }
    if (moving) {
        for (auto& r : candidates)
            if (distance(r.point, *fix) <= 3) r.copy->confirmed = true;
        acquired_ = true;
    }
    anchor_ = *fix;
    lastConfirmed_ = now;
    status_ = acquired_ ? "tracking" : "at_spawn";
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
        track.copies_.push_back({reinterpret_cast<std::uintptr_t>(&row),16,true,false});
    }
    const auto test = [](bool ok) { if (!ok) throw std::runtime_error("Patrol position verification"); };
    auto anchored = track.sample(1);
    test(anchored && anchored->x == start.x && anchored->y == start.y);
    test(track.sample(2).has_value() && track.count() == 5);
    data[0].y += 20;
    test(!track.sample(3)); // One moving vector could be a camera.
    data[1].y += 20;
    data[3].x -= 20;
    data[4].x -= 20;
    test(!track.sample(5)); // Two conflicting clusters.
    data[4].x += 10;
    auto fix = track.sample(6);
    test(fix && fix->x == start.x && fix->y == start.y + 20);
    test(track.plausible() == 4);
    auto stopped = track.sample(126);
    test(stopped && stopped->y == start.y + 20);
    data[0].x += 2000;
    test(!track.sample(127)); // Impossible displacement, only one usable copy left.
    data[0].x = start.x;
    data[0].y += 18;
    data[1].y += 18;
    test(track.sample(128).has_value()); // Both sources recovered after one torn sample.
    data[1].y += 250;
    data[0].y += 270;
    test(track.sample(160).has_value()); // Two trusted vectors during compression.
    data[0].x += 2000;
    data[1].x += 2000;
    test(!track.sample(161)); // Even a matching teleport cannot move the anchor.
    data[0].x = start.x;
    data[2].y = data[0].y;
    test(track.sample(162).has_value()); // Late third stream replaces the lost peer.
    test(!track.sample(1) && track.count() == 0);
}
#endif

} // namespace sh3::patrol
