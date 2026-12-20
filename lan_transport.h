#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sh3 {

inline constexpr std::size_t maxCareerFrameSize = 800;

inline constexpr std::uint16_t lanPort = 36312;
inline constexpr std::string_view lanFrameType = "sh3-live-6";
inline constexpr std::string_view profileFrameType = "sh3-player-1";
inline constexpr std::string_view careerFrameType = "sh3-career-2";

struct LanSettings {
    std::wstring address;
    std::string roomCode;
    std::uint16_t port = lanPort;
    bool host() const { return address.empty(); }
};

std::string newRoomCode();
std::string parseRoomCode(std::wstring_view text);
bool validIpv4Address(std::wstring_view address);
std::vector<std::wstring> localIpv4Addresses();

class LanTransport {
public:
    explicit LanTransport(const LanSettings& settings);
    ~LanTransport();
    LanTransport(const LanTransport&) = delete;
    LanTransport& operator=(const LanTransport&) = delete;

    std::vector<std::string> receive();
    std::uint32_t peerAddress() const;
    bool canSend() const;
    bool send(std::string_view frame);

private:
    struct Impl;
    std::unique_ptr<Impl> socket_;
};

} // namespace sh3
