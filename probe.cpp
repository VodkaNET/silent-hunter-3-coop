#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "time_control.h"
#include "native_lan_probe.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>

namespace {

using namespace sh3;

struct Client : TimeClient {
    Client(DWORD id, const char* role, DWORD extraAccess = 0, bool captureClock = false)
        : TimeClient(id, extraAccess, captureClock), label(role) {}


    void writeFields(const ScaleFields& fields, bool detailed) const {
        std::cout << fields.selectedScale << ',';
        if (detailed) {
            std::cout << fields.appliedScale << ',';
        }
        std::cout << fields.scaleLimit << ',';
        if (detailed) {
            using namespace std::chrono;
            const auto time = readMissionTime();
            const auto wallMs = duration_cast<milliseconds>(system_clock::now().time_since_epoch());
            std::cout << wallMs.count() << ',' << time << ',';
        }
    }

    void detail(std::chrono::milliseconds elapsed, const ScaleFields& fields,
                const char* status) const {
        std::cout << elapsed.count() << ',' << label << ',' << pid << ',';
        writeFields(fields, true);
        std::cout << status << '\n' << std::flush;
    }

    bool sample(std::chrono::milliseconds elapsed, bool detailed) const {
        std::cout << elapsed.count() << ',' << label << ',' << pid << ',';
        const char* emptyFields = detailed ? ",,,,," : ",,";
        if (exited()) {
            std::cout << emptyFields << "process_exited\n";
            return false;
        }

        ScaleFields fields{};
        if (!readScale(fields)) {
            std::cout << emptyFields << "sample_unavailable\n";
        } else {
            writeFields(fields, detailed);
            std::cout << "ok\n";
        }
        return true;
    }

    const char* label;
};

DWORD parseNumber(std::string_view text, const char* name) {
    DWORD value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value == 0) {
        throw std::runtime_error(std::string("Invalid ") + name + ".");
    }
    return value;
}

void usage() {
    std::cout << "Usage:\n"
              << "  sh3_probe list\n"
              << "  sh3_probe record SECONDS HOST_PID [CLIENT_PID]\n"
              << "  sh3_probe observe SECONDS HOST_PID [CLIENT_PID]\n"
              << "  sh3_probe native-lan SECONDS PID  (read-only LAN roster and boat profiles)\n"
              << "  sh3_probe pulse SECONDS PID  (1-30 seconds at 2x)\n"
              << "  sh3_probe pulse-sync SECONDS PID START_FILE\n"
              << "  sh3_probe reset PID [SCALE]\n";
}

void writeHeader(bool detailed) {
    std::cout << "elapsed_ms,role,pid,selected_scale,";
    if (detailed) {
        std::cout << "applied_scale,";
    }
    std::cout << "scale_limit,";
    if (detailed) {
        std::cout << "wall_utc_ms,game_time_gmt,";
    }
    std::cout << "status\n";
}

int record(const Client& host, const std::optional<Client>& client,
           std::chrono::seconds duration, bool detailed) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();

    writeHeader(detailed);
    for (auto sampleAt = start; sampleAt < start + duration; sampleAt += 250ms) {
        std::this_thread::sleep_until(sampleAt);
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
        const bool hostAlive = host.sample(elapsed, detailed);
        const bool clientAlive = !client || client->sample(elapsed, detailed);
        std::cout.flush();
        if (!hostAlive || !clientAlive || !std::cout) {
            return 1;
        }
    }
    return 0;
}

volatile LONG stopRequested = 0;

BOOL WINAPI onConsoleControl(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) {
        return FALSE;
    }
    InterlockedExchange(&stopRequested, 1);
    return TRUE;
}

class StopSignal {
public:
    StopSignal() {
        if (!SetConsoleCtrlHandler(onConsoleControl, TRUE)) {
            throw std::system_error(GetLastError(), std::system_category(), "Installing stop handler");
        }
    }

    ~StopSignal() { SetConsoleCtrlHandler(onConsoleControl, FALSE); }

    bool requested() const {
        return InterlockedCompareExchange(&stopRequested, 0, 0) != 0;
    }
};

class PulseSchedule {
public:
    explicit PulseSchedule(const std::filesystem::path& startFile)
        : startFile_(startFile), cancelFile_(startFile) {
        cancelFile_ += ".cancel";
    }

    bool cancelled() const {
        std::error_code error;
        return std::filesystem::exists(cancelFile_, error);
    }

    std::optional<std::chrono::steady_clock::time_point> wait(const StopSignal& stop) const {
        using namespace std::chrono;
        using Clock = steady_clock;
        const auto timeout = Clock::now() + seconds(60);
        while (Clock::now() < timeout && !stop.requested() && !cancelled()) {
            std::ifstream input(startFile_);
            if (input) {
                std::int64_t startUtcMs = 0;
                if (!(input >> startUtcMs) || startUtcMs <= 0) {
                    throw std::runtime_error("Invalid scheduled UTC start time.");
                }

                const auto wallNow = duration_cast<milliseconds>(system_clock::now().time_since_epoch());
                const auto remaining = milliseconds(startUtcMs) - wallNow;
                if (remaining < milliseconds(0) || remaining > seconds(30)) {
                    throw std::runtime_error("Scheduled start is in the past or too far ahead.");
                }
                const auto start = Clock::now() + remaining;
                while (Clock::now() < start && !stop.requested() && !cancelled()) {
                    std::this_thread::sleep_until(std::min(start, Clock::now() + milliseconds(10)));
                }
                if (stop.requested() || cancelled()) {
                    return std::nullopt;
                }
                if (Clock::now() - start > milliseconds(250)) {
                    throw std::runtime_error("Scheduled start was missed.");
                }
                return start;
            }
            std::this_thread::sleep_for(milliseconds(50));
        }
        if (stop.requested() || cancelled()) {
            return std::nullopt;
        }
        throw std::runtime_error("Timed out waiting for the shared start signal.");
    }

private:
    std::filesystem::path startFile_;
    std::filesystem::path cancelFile_;
};

int pulse(const Client& client, std::chrono::seconds duration, const PulseSchedule* schedule = nullptr) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;

    const WriteSlot slot(client.pid);
    const StopSignal stop;
    ScaleFields fields{};
    requireStableNormal(client, fields);
    writeHeader(true);

    std::optional<Clock::time_point> scheduledStart;
    if (schedule) {
        if (client.readMissionTime().empty()) {
            throw std::runtime_error("Open the mission with a readable game clock before arming.");
        }
        client.detail(0ms, fields, "armed");
        scheduledStart = schedule->wait(stop);
        if (!scheduledStart) {
            client.detail(0ms, fields, "cancelled");
            return stop.requested() ? 130 : 1;
        }
        requireStableNormal(client, fields);
    }

    client.detail(0ms, fields, "baseline");
    ScaleOverride override(client);
    const auto start = scheduledStart.value_or(Clock::now());
    const auto elapsed = [start]() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
    };
    if (stop.requested() || (schedule && schedule->cancelled())) {
        client.detail(elapsed(), fields, "cancelled");
        return stop.requested() ? 130 : 1;
    }
    override.apply();

    bool applied = false;
    bool stoppedByGame = false;
    while (Clock::now() - start < duration && !stop.requested() &&
           !(schedule && schedule->cancelled())) {
        if (client.exited() || !client.readScale(fields)) {
            throw std::runtime_error("SH3 exited or its time state became unreadable.");
        }
        stoppedByGame = fields.selectedScale != trialScale || fields.scaleLimit < trialScale;
        client.detail(elapsed(), fields, stoppedByGame ? "game_changed_scale" : "trial");
        if (stoppedByGame) {
            break;
        }
        applied |= fields.appliedScale == trialScale;
        std::this_thread::sleep_for(100ms);
    }

    if (!override.restore()) {
        throw std::runtime_error("Could not restore 1x.");
    }
    std::this_thread::sleep_for(250ms);
    if (!client.readScale(fields)) {
        throw std::runtime_error("Could not verify the final time state.");
    }
    client.detail(elapsed(), fields, "finished");

    if (stop.requested()) {
        return 130;
    }
    if (schedule && schedule->cancelled()) {
        std::cerr << "The paired test was cancelled. This process was restored if still at 2x.\n";
        return 1;
    }
    if (stoppedByGame) {
        std::cerr << "The game changed the requested scale or lowered its limit. Trial stopped.\n";
        return 1;
    }
    if (!applied) {
        std::cerr << "The manager did not report applying 2x during the trial.\n";
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        const std::string_view command = argc > 1 ? argv[1] : "";
        if (command == "--help" || command == "-h") {
            usage();
            return 0;
        }

        if (command == "list" && argc == 2) {
            const auto ids = gameProcesses();
            if (ids.empty()) {
                std::cerr << "No sh3.exe process is visible.\n";
            }
            for (const DWORD id : ids) {
                std::cout << id << '\n';
            }
            return ids.empty() ? 1 : 0;
        }

        if (command == "native-lan" && argc == 4) {
            const auto duration = parseNumber(argv[2], "recording duration");
            if (duration > 900) throw std::runtime_error("Choose a recording duration from 1 to 900 seconds.");
            return sh3::observeNativeLan(parseNumber(argv[3], "target PID"), std::chrono::seconds(duration));
        }
        const bool scheduledPulse = command == "pulse-sync" && argc == 5;
        if ((command == "pulse" && argc == 4) || scheduledPulse) {
            const DWORD seconds = parseNumber(argv[2], "trial duration");
            if (seconds > 30) {
                throw std::runtime_error("Choose a trial duration from 1 to 30 seconds.");
            }
            const DWORD pid = parseNumber(argv[3], "target PID");
            requireGame(pid, gameProcesses());
            const Client client(pid, "target", writeAccess, true);
            if (scheduledPulse) {
                const PulseSchedule schedule(argv[4]);
                return pulse(client, std::chrono::seconds(seconds), &schedule);
            }
            return pulse(client, std::chrono::seconds(seconds));
        }

        if (command == "reset" && (argc == 3 || argc == 4)) {
            const DWORD pid = parseNumber(argv[2], "target PID");
            const DWORD requested = argc == 4 ? parseNumber(argv[3], "target scale") : static_cast<DWORD>(trialScale);
            if (requested > maxScale || !supportedScale(static_cast<int>(requested))) {
                throw std::runtime_error("Recovery scale must be a power of two from 2 through 1024.");
            }
            const auto scale = static_cast<float>(requested);
            requireGame(pid, gameProcesses());
            const WriteSlot slot(pid);
            const Client client(pid, "target", writeAccess);
            ScaleFields fields{};
            if (!restoreNormalScale(client, scale) || !client.readScale(fields) ||
                fields.selectedScale == scale) {
                throw std::runtime_error("Could not verify recovery for this process.");
            }
            writeHeader(true);
            client.detail(std::chrono::milliseconds(0), fields, "finished");
            return 0;
        }

        const bool detailed = command == "observe";
        if ((!detailed && command != "record") || (argc != 4 && argc != 5)) {
            usage();
            return 2;
        }

        const DWORD seconds = parseNumber(argv[2], "recording duration");
        const DWORD hostId = parseNumber(argv[3], "host PID");
        const DWORD clientId = argc == 5 ? parseNumber(argv[4], "client PID") : 0;
        if (clientId == hostId) {
            throw std::runtime_error("Host and client PIDs must differ.");
        }

        const auto ids = gameProcesses();
        requireGame(hostId, ids);
        const Client host(hostId, "host", 0, detailed);
        std::optional<Client> client;
        if (clientId != 0) {
            requireGame(clientId, ids);
            client.emplace(clientId, "client", 0, detailed);
        }
        return record(host, client, std::chrono::seconds(seconds), detailed);
    } catch (const std::exception& error) {
        std::cerr << "sh3_probe: " << error.what() << '\n';
        return 2;
    }
}

