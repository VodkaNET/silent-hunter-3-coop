#pragma once

#include "ui_text.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sh3 {

inline constexpr unsigned avatarSize = 50;
inline constexpr unsigned avatarBytes = avatarSize * avatarSize * 4;
inline constexpr unsigned nicknameLimit = 14;
enum class Avatar : unsigned char { boat, captain, torpedo, wolf, boar, shark, custom };

struct PlayerProfile {
    std::string name;
    Avatar avatar = Avatar::boat;
    std::string rgba;
};

struct Captain {
    std::uint64_t id = 0;
    bool self = false;
    std::uint32_t address = 0;
    std::shared_ptr<const PlayerProfile> profile;
    std::string career;
};
using Roster = std::vector<Captain>;

struct PlayerNames {
    std::string host, guest;
};

// Score rows are always ordered by role, including on the guest's panel.
inline PlayerNames playerNames(bool guest, const PlayerProfile& local, const PlayerProfile* peer) {
    if (guest) return {peer ? peer->name : l10n::textHost(), local.name};
    return {local.name, peer ? peer->name : l10n::textGuest()};
}

bool validNickname(std::string_view text);
PlayerProfile loadPlayer(const std::filesystem::path& path, bool guest);
void savePlayer(const std::filesystem::path& path, const PlayerProfile& player);

class ProfileExchange {
public:
    using Clock = std::chrono::steady_clock;
    void setLocal(const PlayerProfile& player);
    void connect(std::uint64_t peer);
    std::string next(std::uint64_t sender, Clock::time_point now);
    void receive(std::string_view frame, std::uint64_t self);
    std::shared_ptr<const PlayerProfile> remote() const { return remote_; }

private:
    std::uint64_t peer_ = 0, revision_ = 0, incoming_ = 0, complete_ = 0;
    std::string local_;
    size_t offset_ = 0;
    bool acknowledged_ = false, reply_ = false;
    Clock::time_point sent_{};
    std::array<std::string, 14> parts_;
    size_t total_ = 0;
    std::shared_ptr<const PlayerProfile> remote_;
};

} // namespace sh3
