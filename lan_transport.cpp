#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <bcrypt.h>

#include "lan_transport.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <system_error>

namespace sh3 {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr auto endpointLifetime = 2300ms;
constexpr int roomCodeLength = 12;

[[noreturn]] void socketError(const char* operation) {
    throw std::system_error(WSAGetLastError(), std::system_category(), operation);
}

class Winsock {
public:
    Winsock() {
        WSADATA data{};
        if (const int error = WSAStartup(MAKEWORD(2, 2), &data)) {
            throw std::system_error(error, std::system_category(), "Starting Winsock");
        }
    }
    ~Winsock() { WSACleanup(); }
};

class Socket {
public:
    Socket() : value(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) {
        if (value == INVALID_SOCKET) {
            socketError("Creating the SH3 LAN socket");
        }
    }
    ~Socket() { closesocket(value); }
    const SOCKET value;
};

bool sameEndpoint(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_family == b.sin_family && a.sin_port == b.sin_port && a.sin_addr.s_addr == b.sin_addr.s_addr;
}

} // namespace

struct LanTransport::Impl {
    explicit Impl(const LanSettings& settings)
        : host(settings.host()), prefix("SH3LAN1 " + settings.roomCode + " ") {
        ULONG mode = 1;
        if (ioctlsocket(socket.value, FIONBIO, &mode) == SOCKET_ERROR) {
            socketError("Configuring the SH3 LAN socket");
        }
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(host ? settings.port : 0);
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        if (host) {
            const BOOL exclusive = TRUE;
            if (setsockopt(socket.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                           reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == SOCKET_ERROR) {
                socketError("Reserving the SH3 LAN port");
            }
        } else {
            sockaddr_in remote{};
            remote.sin_family = AF_INET;
            remote.sin_port = htons(settings.port);
            if (InetPtonW(AF_INET, settings.address.c_str(), &remote.sin_addr) != 1) {
                throw std::runtime_error("Enter the host's IPv4 address.");
            }
            peer = remote;
        }
        if (bind(socket.value, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR) {
            socketError("Opening the SH3 LAN port");
        }
    }

    Winsock winsock;
    Socket socket;
    const bool host;
    const std::string prefix;
    std::optional<sockaddr_in> peer;
    Clock::time_point lastPacket{};
};

std::string newRoomCode() {
    std::array<unsigned char, roomCodeLength / 2> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        throw std::runtime_error("Could not generate the LAN room code.");
    }
    const char* hex = "0123456789ABCDEF";
    std::string result;
    result.reserve(roomCodeLength);
    for (const auto byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 0x0F];
    }
    return result;
}

std::string parseRoomCode(std::wstring_view text) {
    std::string result;
    for (wchar_t character : text) {
        if (character >= L'a' && character <= L'f') {
            character -= L'a' - L'A';
        }
        if ((character >= L'0' && character <= L'9') || (character >= L'A' && character <= L'F')) {
            result += static_cast<char>(character);
        } else if (character != L' ' && character != L'-') {
            return {};
        }
    }
    return result.size() == roomCodeLength ? result : std::string{};
}

bool validIpv4Address(std::wstring_view address) {
    IN_ADDR parsed{};
    return InetPtonW(AF_INET, std::wstring(address).c_str(), &parsed) == 1 &&
           parsed.s_addr != htonl(INADDR_ANY) && parsed.s_addr != htonl(INADDR_BROADCAST) &&
           (ntohl(parsed.s_addr) & 0xF0000000) != 0xE0000000;
}

std::vector<std::wstring> localIpv4Addresses() {
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                            GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;
    ULONG size = 16384;
    std::vector<std::wstring> addresses;
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::vector<unsigned char> buffer(size);
        auto* entry = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        const auto result = GetAdaptersAddresses(AF_INET, flags, nullptr, entry, &size);
        if (result == ERROR_BUFFER_OVERFLOW) {
            continue;
        }
        if (result != NO_ERROR) {
            break;
        }
        for (; entry; entry = entry->Next) {
            if (entry->OperStatus != IfOperStatusUp || entry->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
                continue;
            }
            for (auto* address = entry->FirstUnicastAddress; address; address = address->Next) {
                if (!address->Address.lpSockaddr || address->Address.lpSockaddr->sa_family != AF_INET) {
                    continue;
                }
                const auto* ipv4 = reinterpret_cast<const sockaddr_in*>(address->Address.lpSockaddr);
                wchar_t text[INET_ADDRSTRLEN]{};
                if (InetNtopW(AF_INET, &ipv4->sin_addr, text, INET_ADDRSTRLEN) &&
                    std::find(addresses.begin(), addresses.end(), text) == addresses.end()) {
                    addresses.emplace_back(text);
                }
            }
        }
        break;
    }
    return addresses;
}

LanTransport::LanTransport(const LanSettings& settings) : socket_(std::make_unique<Impl>(settings)) {}
LanTransport::~LanTransport() = default;

std::vector<std::string> LanTransport::receive() {
    auto& socket = *socket_;
    const auto now = Clock::now();
    if (socket.host && now - socket.lastPacket > endpointLifetime) {
        socket.peer.reset();
    }
    std::vector<std::string> frames;
    for (int received = 0; received < 12; ++received) {
        char buffer[1024]{};
        sockaddr_in source{};
        int sourceSize = sizeof(source);
        const int size = recvfrom(socket.socket.value, buffer, sizeof(buffer), 0,
                                  reinterpret_cast<sockaddr*>(&source), &sourceSize);
        if (size == SOCKET_ERROR) {
            const auto error = WSAGetLastError();
            if (error == WSAECONNRESET || error == WSAEMSGSIZE) {
                continue;
            }
            break;
        }
        const std::string_view packet(buffer, size);
        const auto bodyOffset = socket.prefix.size();
        const auto hasType = [&](std::string_view type) {
            return packet.size() > bodyOffset + type.size() && packet.substr(bodyOffset, type.size()) == type &&
                   packet[bodyOffset + type.size()] == ' ';
        };
        if (packet.substr(0, bodyOffset) != socket.prefix ||
            (!hasType(lanFrameType) && !hasType(careerFrameType) && !hasType(profileFrameType)) ||
            (socket.peer && !sameEndpoint(source, *socket.peer))) {
            continue;
        }
        socket.peer = source;
        socket.lastPacket = now;
        frames.emplace_back(packet.substr(bodyOffset));
    }
    return frames;
}

std::uint32_t LanTransport::peerAddress() const {
    return socket_->peer ? socket_->peer->sin_addr.s_addr : 0;
}

bool LanTransport::canSend() const { return socket_->peer.has_value(); }

bool LanTransport::send(std::string_view frame) {
    if (!socket_->peer) {
        return false;
    }
    const auto packet = socket_->prefix + std::string(frame);
    return sendto(socket_->socket.value, packet.data(), static_cast<int>(packet.size()), 0,
                  reinterpret_cast<const sockaddr*>(&*socket_->peer), sizeof(sockaddr_in)) ==
           static_cast<int>(packet.size());
}

} // namespace sh3
