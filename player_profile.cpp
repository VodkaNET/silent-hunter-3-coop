#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include <windows.h>
#include "player_profile.h"
#include "lan_transport.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <optional>
#include <stdexcept>

namespace sh3 {
namespace {
constexpr size_t chunk = 768;
constexpr size_t maximum = 2 + nicknameLimit * 4 + avatarBytes;
static_assert((maximum + chunk - 1) / chunk == 14);

std::string encode(const PlayerProfile& player) {
    if (!validNickname(player.name) || player.avatar > Avatar::custom ||
        player.rgba.size() != (player.avatar == Avatar::custom ? avatarBytes : 0)) {
        throw std::runtime_error(l10n::textCheckNicknameAvatar());
    }
    return std::string{static_cast<char>(player.avatar), static_cast<char>(player.name.size())} +
           player.name + player.rgba;
}

std::optional<PlayerProfile> decode(std::string_view data) {
    if (data.size() < 3 || data.size() > maximum) return {};
    const auto avatar = static_cast<Avatar>(static_cast<unsigned char>(data[0]));
    const auto size = static_cast<unsigned char>(data[1]);
    if (avatar > Avatar::custom || data.size() != 2u + size + (avatar == Avatar::custom ? avatarBytes : 0) ||
        !validNickname(data.substr(2, size))) return {};
    return PlayerProfile{std::string(data.substr(2, size)), avatar, std::string(data.substr(2 + size))};
}

template<class T>
bool number(std::string_view& text, T& out) {
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, out);
    if (parsed.ec != std::errc{} || parsed.ptr == end || *parsed.ptr != ' ') return false;
    text.remove_prefix(parsed.ptr - text.data() + 1);
    return true;
}
} // namespace

bool validNickname(std::string_view text) {
    if (text.empty() || text.size() > nicknameLimit * 4 || text.front() == ' ' || text.back() == ' ') return false;
    wchar_t buffer[nicknameLimit]{};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), buffer, nicknameLimit);
    // Keep names within the Latin and Cyrillic glyphs installed by the panel.
    return count > 0 && std::all_of(buffer, buffer + count, [](wchar_t c) {
        return (c >= 32 && c <= 126) || (c >= 0xc0 && c <= 0xff) || (c >= 0x400 && c <= 0x52f);
    });
}

PlayerProfile loadPlayer(const std::filesystem::path& path, bool guest) {
    std::ifstream input(path, std::ios::binary);
    std::array<char, maximum + 1> bytes{};
    input.read(bytes.data(), bytes.size());
    if (input.eof() && !input.bad()) {
        if (auto result = decode({bytes.data(), static_cast<size_t>(input.gcount())})) return *result;
    }
    return guest ? PlayerProfile{"Штурман", Avatar::boat, {}} : PlayerProfile{"Капитан", Avatar::captain, {}};
}

void savePlayer(const std::filesystem::path& path, const PlayerProfile& player) {
    const auto content = encode(player);
    const auto tmp = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    const auto file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error(l10n::textCannotAccessProfileFolderBesideExecutable());
    DWORD size = 0;
    const auto ok = WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &size, nullptr);
    if (!CloseHandle(file) || !ok || size != content.size() ||
        !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        throw std::runtime_error(l10n::textNotSaveProfileBesideExecutable());
    }
}

void ProfileExchange::setLocal(const PlayerProfile& player) {
    auto bytes = encode(player);
    if (local_ == bytes) return;
    local_ = std::move(bytes);
    ++revision_;
    offset_ = 0;
    acknowledged_ = false;
    sent_ = {};
}

void ProfileExchange::connect(std::uint64_t peer) {
    if (peer_ == peer) return;
    peer_ = peer;
    incoming_ = complete_ = offset_ = total_ = 0;
    parts_ = {};
    acknowledged_ = reply_ = false;
    remote_.reset();
    sent_ = {};
}

std::string ProfileExchange::next(std::uint64_t sender, Clock::time_point now) {
    using namespace std::chrono_literals;
    if (!peer_ || !sender || local_.empty() || (acknowledged_ && !reply_)) return {};
    if (!reply_ && now - sent_ < (offset_ ? 35ms : 600ms)) return {};
    // Send at most one fragment per link tick. A zero-length frame is an acknowledgement only.
    const auto size = acknowledged_ ? 0u : local_.size();
    auto packet = std::string(profileFrameType) + " " + std::to_string(sender) + " " + std::to_string(peer_) +
        " " + std::to_string(revision_) + " " + std::to_string(complete_) + " " + std::to_string(size) +
        " " + std::to_string(offset_) + " ";
    packet.append(local_, offset_, std::min(size - offset_, chunk));
    offset_ = offset_ + chunk >= size ? 0 : offset_ + chunk;
    sent_ = now;
    reply_ = false;
    return packet;
}

void ProfileExchange::receive(std::string_view frame, std::uint64_t self) {
    if (!peer_ || frame.substr(0, profileFrameType.size()) != profileFrameType ||
        frame.size() <= profileFrameType.size() || frame[profileFrameType.size()] != ' ') return;
    frame.remove_prefix(profileFrameType.size() + 1);
    std::uint64_t sender, receiver, version, ack;
    size_t size, offset;
    if (!number(frame, sender) || sender != peer_ || !number(frame, receiver) || receiver != self ||
        !number(frame, version) || !version || !number(frame, ack) || !number(frame, size) ||
        !number(frame, offset) || size > maximum || offset % chunk || (size ? offset >= size : offset != 0) ||
        frame.size() != std::min(size - offset, chunk)) return;
    if (ack == revision_) {
        acknowledged_ = true;
        offset_ = 0;
    }
    if (!size || version < incoming_) return;
    if (version == complete_) {
        reply_ = true;
        return;
    }
    if (version > incoming_) {
        incoming_ = version;
        total_ = size;
        parts_ = {};
    }
    if (size != total_) return;
    parts_[offset / chunk] = frame;
    const size_t count = (size + chunk - 1) / chunk;
    for (size_t i = 0; i < count; ++i) if (parts_[i].empty()) return;
    std::string bytes;
    bytes.reserve(size);
    for (size_t i = 0; i < count; ++i) bytes += parts_[i];
    if (auto profile = decode(bytes)) {
        remote_ = std::make_shared<const PlayerProfile>(std::move(*profile));
        complete_ = version;
        reply_ = true;
        parts_ = {};
    } else {
        parts_ = {};
        incoming_ = complete_;
    }
}

} // namespace sh3
