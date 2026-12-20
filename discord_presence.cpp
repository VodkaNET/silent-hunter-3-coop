#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "discord_presence.h"
#include "lan_transport.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Json.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <ctime>
#include <string_view>

namespace sh3::discord {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using winrt::Windows::Data::Json::JsonObject;

constexpr auto handshake = R"({"v":1,"client_id":"1583933516687876119"})";
enum Opcode : DWORD { hello, frame, close, ping, pong };
struct Header { DWORD op, length; };
static_assert(sizeof(Header) == 8); // Discord IPC uses two little-endian uint32s.

std::string formatGrid(std::string_view grid) {
    if (grid.size() != 4 || grid[0] < 'A' || grid[0] > 'Z' || grid[1] < 'A' || grid[1] > 'Z' ||
        grid[2] < '0' || grid[2] > '9' || grid[3] < '0' || grid[3] > '9') return {};
    return std::string(grid.substr(0, 2)) + "-" + std::string(grid.substr(2));
}

std::string describe(const Activity& activity, const std::string& party) {
    const std::string details = activity.underway ? "Hunts in the Atlantic Ocean" : "Waiting U-BOAT Ready...";
    const auto state = activity.grid.empty() ? "Players" : "Patrol: " + activity.grid;
    return R"({"type":0,"details":")" + details + R"(","state":")" + state +
        R"(","timestamps":{"start":)" + std::to_string(activity.start) +
        R"(},"assets":{"large_image":"sh3_coop","large_text":"Silent Hunter 3 CO-OP"},)" +
        R"("party":{"id":")" + party + R"(","size":[)" + std::to_string(activity.players) + "," +
        std::to_string(maxCaptains) + "]}}";
}

// Never wait on Discord on the panel, game or LAN threads. Bound stalled writes
// as well, so shutdown does not depend on a responsive Discord client.
bool transfer(HANDLE pipe, void* data, DWORD size, bool write) {
    winrt::handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!event) return false;
    OVERLAPPED operation{};
    operation.hEvent = event.get();
    DWORD done = 0;
    const auto ok = write ? WriteFile(pipe, data, size, &done, &operation)
                          : ReadFile(pipe, data, size, &done, &operation);
    if (!ok) {
        if (GetLastError() != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(event.get(), 300) != WAIT_OBJECT_0) {
            CancelIoEx(pipe, &operation);
            GetOverlappedResult(pipe, &operation, &done, TRUE);
            return false;
        }
        if (!GetOverlappedResult(pipe, &operation, &done, FALSE)) return false;
    }
    return done == size;
}

class Connection {
public:
    bool open(const std::wstring& prefix) {
        for (int i = 0; i < 10; ++i) {
            const auto path = L"\\\\.\\pipe\\" + prefix + std::to_wstring(i);
            const auto file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (file == INVALID_HANDLE_VALUE) continue;
            pipe_.attach(file);
            deadline_ = Clock::now() + 5s;
            return send(hello, handshake);
        }
        return false;
    }

    bool poll() {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe_.get(), nullptr, 0, nullptr, &available, nullptr)) return false;
        if (available) {
            std::array<char, 8192> chunk;
            const auto count = std::min<DWORD>(available, static_cast<DWORD>(chunk.size()));
            if (!transfer(pipe_.get(), chunk.data(), count, false)) return false;
            pending_.append(chunk.data(), count);
        }
        while (pending_.size() >= sizeof(Header)) {
            Header header{};
            std::memcpy(&header, pending_.data(), sizeof(header));
            if (header.length > 65536) return false;
            if (pending_.size() < sizeof(header) + header.length) break;
            const auto body = pending_.substr(sizeof(header), header.length);
            pending_.erase(0, sizeof(header) + header.length);
            if (header.op == ping) {
                if (!send(pong, body)) return false;
            } else if (header.op == frame) {
                const auto json = JsonObject::Parse(winrt::to_hstring(body));
                // SET_ACTIVITY acknowledgements have a JSON null event.
                const auto event = json.GetNamedValue(L"evt", nullptr);
                if (event && event.ValueType() == winrt::Windows::Data::Json::JsonValueType::String) {
                    const auto name = event.GetString();
                    if (name == L"ERROR") return false;
                    if (name == L"READY") ready_ = true;
                }
            } else if (header.op != pong) {
                return false;
            }
        }
        return ready_ || Clock::now() < deadline_;
    }

    bool publish(const std::string& activity) {
        return send(frame, R"({"cmd":"SET_ACTIVITY","args":{"pid":)" + std::to_string(GetCurrentProcessId()) +
            R"(,"activity":)" + activity + R"(},"nonce":")" + std::to_string(++nonce_) + R"("})");
    }

    bool ready() const { return ready_; }

private:
    bool send(Opcode op, const std::string& body) {
        Header header{op, static_cast<DWORD>(body.size())};
        std::string packet(reinterpret_cast<const char*>(&header), sizeof(header));
        packet += body;
        return transfer(pipe_.get(), packet.data(), static_cast<DWORD>(packet.size()), true);
    }

    winrt::handle pipe_;
    Clock::time_point deadline_{};
    std::string pending_;
    bool ready_ = false;
    unsigned nonce_ = 0;
};

} // namespace

Presence::Presence(std::wstring prefix) : worker_([this, prefix = std::move(prefix)] {
    try {
        winrt::init_apartment();
        run(prefix);
        winrt::uninit_apartment();
    } catch (...) {
        // Rich Presence is optional. A platform failure must not end a patrol.
    }
}) {}

Presence::~Presence() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    worker_.join();
}

void Presence::update(bool enabled, std::uint32_t gamePid, bool missionClock,
                      const std::string& grid, size_t players) {
    const auto now = Clock::now();
    std::lock_guard lock(mutex_);
    if (gamePid && missionClock) lastClock_ = now;
    // A single missed clock sample during time compression is not a return to port.
    const bool underway = gamePid && (missionClock ||
        (activity_.underway && pid_ == gamePid && now - lastClock_ < 3s));
    if (!activity_.start || underway != activity_.underway || (underway && pid_ != gamePid)) {
        activity_.start = std::time(nullptr);
    }
    pid_ = gamePid;
    activity_.underway = underway;
    activity_.players = std::clamp<size_t>(players, 1, maxCaptains);
    activity_.grid = underway ? formatGrid(grid) : std::string{};
    if (enabled_ != enabled) {
        enabled_ = enabled;
        wake_.notify_one();
    }
}

void Presence::run(const std::wstring& prefix) {
    // An opaque ID for display only. Never expose a room code or LAN endpoint.
    const auto party = "sh3-" + winrt::to_string(winrt::to_hstring(winrt::Windows::Foundation::GuidHelper::CreateNewGuid()));
    std::unique_lock lock(mutex_);
    while (!stop_) {
        wake_.wait(lock, [&] { return stop_ || enabled_; });
        if (stop_) break;
        lock.unlock();
        try {
            Connection connection;
            if (connection.open(prefix)) {
                std::string last;
                Clock::time_point nextSend{};
                while (connection.poll()) {
                    std::unique_lock state(mutex_);
                    if (stop_ || !enabled_) {
                        state.unlock();
                        if (!last.empty()) connection.publish("null");
                        break;
                    }
                    const auto activity = activity_;
                    state.unlock();
                    if (connection.ready() && Clock::now() >= nextSend) {
                        auto payload = describe(activity, party);
                        if (payload != last) {
                            if (!connection.publish(payload)) break;
                            last = std::move(payload);
                            nextSend = Clock::now() + 3s;
                        }
                    }
                    state.lock();
                    wake_.wait_for(state, 150ms, [&] { return stop_ || !enabled_; });
                }
            }
        } catch (const winrt::hresult_error&) {
            // Invalid or interrupted IPC response. Reconnect with the latest activity.
        }
        lock.lock();
        wake_.wait_for(lock, 5s, [&] { return stop_ || !enabled_; });
    }
}

} // namespace sh3::discord
