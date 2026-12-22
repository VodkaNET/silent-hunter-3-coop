#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include "live_session.h"
#include "game_exit.h"
#include <cstdio>

#include <stdexcept>
#include <thread>
#include <utility>

namespace sh3 {
namespace {

std::string toUtf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const auto length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
                                         nullptr, 0, nullptr, nullptr);
    if (!size) {
        throw std::runtime_error(l10n::textNotEncodeJournalNote());
    }
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
                        result.data(), size, nullptr, nullptr);
    return result;
}

void csvText(std::ostream& out, const std::string& text) {
    out << '"';
    for (const char character : text) {
        if (character == '"') {
            out << '"';
        }
        out << character;
    }
    out << '"';
}

std::filesystem::path journalPath(const std::filesystem::path& directory, DWORD pid, const char* role) {
    using namespace std::chrono;
    const auto millisecondsUtc = duration_cast<milliseconds>(system_clock::now().time_since_epoch());
    const auto file = std::string(role) + "-" + std::to_string(millisecondsUtc.count()) + "-" +
                      std::to_string(pid) + "-" + std::to_string(GetCurrentProcessId()) + ".csv";
    return directory / file;
}

} // namespace

LiveSession::LiveSession(std::filesystem::path journalDirectory, bool guest)
    : directory_(std::move(journalDirectory)), role_(guest ? "guest" : "host") {}

void LiveSession::connect(DWORD pid) {
    if (client_ && client_->pid == pid && state_.recording) {
        return;
    }
    disconnect();
    requireGame(pid, gameProcesses());
    client_.emplace(pid, writeAccess, true);
    std::filesystem::create_directories(directory_);
    state_.journal = journalPath(directory_, pid, role_);
    journal_.clear();
    journal_.open(state_.journal, std::ios::out | std::ios::binary);
    if (!journal_) {
        throw std::runtime_error(l10n::textNotOpenCsvJournal());
    }
    journal_ << "\xEF\xBB\xBF"
             << "wall_utc_ms,elapsed_ms,role,pid,selected_scale,applied_scale,scale_limit,"
                "game_time_gmt,event,detail,completed_limit\r\n";
    started_ = std::chrono::steady_clock::now();
    lastClock_.clear();
    lastAdvance_ = started_;
    lastApplied_ = lastSelected_ = 0;
    state_.pid = pid;
    state_.recording = true;
    sample();
    state_.message = l10n::overlaySh3ConnectedLoggingActive();
    record("connected");
}

void LiveSession::disconnect() {
    const bool closingAtTwo = override_.has_value() || awaitingNormal_;
    stopAcceleration();
    if (journal_.is_open()) {
        if (state_.recording) {
            if (closingAtTwo) {
                // Let the game commit the requested normal speed before logging it.
                std::this_thread::sleep_for(std::chrono::milliseconds(125));
                sample(false);
                record("disabled_on_close");
            }
            record("disconnected");
        }
        journal_.close();
    }
    client_.reset();
    state_.pid = 0;
    state_.recording = false;
    state_.canEnable = false;
    state_.scale.reset();
    state_.missionTime.clear();
    state_.message = l10n::overlayHostDisconnected();
    awaitingNormal_ = false;
}

void LiveSession::sample(bool allowClockSearch) {
    ScaleFields fields{};
    if (client_ && client_->readScale(fields)) {
        state_.scale = fields;
        if (fields.appliedScale == normalScale) {
            awaitingNormal_ = false;
        }
        state_.missionTime = client_->readMissionTime(allowClockSearch && !override_);
        if (!state_.missionTime.empty() && state_.missionTime != lastClock_) {
            lastClock_ = state_.missionTime;
            lastApplied_ = fields.appliedScale;
            lastSelected_ = fields.selectedScale;
            lastAdvance_ = std::chrono::steady_clock::now();
        }
    } else {
        state_.scale.reset();
        state_.missionTime.clear();
    }
    updateAvailability();
}

bool LiveSession::scaleAllowed(int scale) const {
    ScaleFields fields{};
    return client_ && client_->readScale(fields) && allowsScale(fields, static_cast<float>(scale));
}

bool LiveSession::atScale(int scale) const {
    ScaleFields fields{};
    return client_ && client_->readScale(fields) && fields.selectedScale == scale && fields.appliedScale == scale;
}

void LiveSession::updateAvailability() {
    state_.canEnable = state_.recording && !state_.missionTime.empty() && state_.scale &&
                       state_.scale->selectedScale == normalScale &&
                       state_.scale->appliedScale == normalScale &&
                       state_.scale->scaleLimit >= trialScale;
}

void LiveSession::tick() {
    if (!client_ || !state_.recording) {
        return;
    }
    if (client_->exited()) {
        char code[32] = "exit_code=unknown";
        if (const auto value = client_->exitCode()) std::snprintf(code, sizeof(code), "exit_code=0x%08lX", *value);
        stopAcceleration();
        awaitingNormal_ = false;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - lastAdvance_).count();
        char snapshot[192]{};
        std::snprintf(snapshot, sizeof(snapshot), "%s last_gmt=%s applied=%.0f selected=%.0f since_clock_ms=%lld",
            code, lastClock_.empty() ? "unknown" : lastClock_.c_str(), lastApplied_, lastSelected_,
            static_cast<long long>(elapsed));
        record("process_exited", snapshot);
        try {
            if (!faultQuery_.valid() || faultQuery_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                faultQuery_ = std::async(std::launch::async, collectGameFault,
                                         state_.journal, state_.pid, client_->creationTime(), std::string(snapshot));
            } else record("event_query_busy");
        } catch (const std::exception&) {
            record("event_query_unavailable");
        }
        disconnect();
        state_.message = l10n::overlaySh3ClosedLogSaved();
        return;
    }

    // Read the time manager first so a game-imposed limit can stop the override
    // even while a new scene is still getting its calendar controller.
    ScaleFields current{};
    const bool readable = client_->readScale(current);
    const auto target = static_cast<float>(state_.target);
    if (override_ && (!readable || current.selectedScale != target || !allowsScale(current, target))) {
        stopAcceleration();
        sample();
        state_.message = l10n::overlaySh3ChangedOrLimitedTimeCompression();
        record("game_changed_scale");
    } else {
        sample();
        if (override_ && !appliedLogged_ && state_.scale && state_.scale->appliedScale == target) {
            appliedLogged_ = true;
            state_.message = l10n::overlaySh3Applied() + std::to_wstring(state_.target) + l10n::overlayLoggingContinues();
            record(("applied_" + std::to_string(state_.target) + "x").c_str());
        }
    }
    record("sample");
}

void LiveSession::setAcceleration(int scale) {
    if (scale == state_.target) {
        return;
    }
    if (scale == normalScale) {
        const auto previous = state_.target;
        stopAcceleration();
        awaitingNormal_ = true;
        sample(false);
        state_.message = l10n::overlayReturn1RequestedLoggingContinues();
        record(("disabled_" + std::to_string(previous) + "x").c_str());
        return;
    }
    if (!supportedScale(scale) || !state_.recording || !client_ ||
        (!override_ && !state_.canEnable)) {
        throw std::runtime_error(l10n::textTimeAccelerationUnavailableThisState());
    }
    ScaleFields verified{};
    requireStableScale(*client_, verified, static_cast<float>(state_.target), static_cast<float>(scale));
    state_.scale = verified;
    record("enable_requested", "target=" + std::to_string(scale) + " base=" + std::to_string(state_.target));
    if (override_) {
        override_->retarget(static_cast<float>(scale));
    } else {
        writeSlot_.emplace(client_->pid);
        override_.emplace(*client_, static_cast<float>(scale));
        override_->apply();
    }
    state_.accelerated = true;
    state_.target = scale;
    appliedLogged_ = false;
    state_.message = l10n::overlayRequested() + std::to_wstring(scale) + l10n::overlayWaitingForGame();
    sample(false);
    record(("enabled_" + std::to_string(scale) + "x").c_str());
}

void LiveSession::recordEvent(const char* event, const std::string& detail) {
    if (state_.recording) {
        record(event, detail);
    }
}

void LiveSession::stopAcceleration() {
    if (override_ && !override_->restore()) {
        throw std::runtime_error(l10n::textNotRestore1XRetryButtonOr());
    }
    override_.reset();
    writeSlot_.reset();
    state_.accelerated = false;
    state_.target = 1;
    appliedLogged_ = false;
}

void LiveSession::mark(const std::wstring& text) {
    if (state_.recording && !text.empty()) {
        record("note", toUtf8(text));
    }
}

void LiveSession::reportFailure(const std::string& message) {
    try {
        stopAcceleration();
    } catch (const std::exception&) {
        state_.message = l10n::overlayReturn1UnconfirmedClickRestore1();
        state_.accelerated = override_.has_value();
        return;
    }

    state_.message = l10n::overlayDiagnosticError();
    const auto reason = l10n::display(message);
    const int size = MultiByteToWideChar(CP_UTF8, 0, reason.c_str(), -1, nullptr, 0);
    if (size > 0) {
        std::wstring detail(size, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, reason.c_str(), -1, detail.data(), size);
        state_.message += detail.c_str();
    }
    if (!journal_) {
        state_.recording = false;
    }
    if (state_.recording) {
        try {
            sample(false);
            record("error", message);
        } catch (const std::exception&) {
            state_.recording = false;
        }
    }
    if (!state_.recording) {
        client_.reset();
        state_.pid = 0;
        state_.scale.reset();
        state_.missionTime.clear();
    }
    updateAvailability();
}

void LiveSession::record(const char* event, const std::string& detail) {
    using namespace std::chrono;
    const auto wall = duration_cast<milliseconds>(system_clock::now().time_since_epoch());
    const auto elapsed = duration_cast<milliseconds>(steady_clock::now() - started_);
    journal_ << wall.count() << ',' << elapsed.count() << ',' << role_ << ',' << state_.pid << ',';
    if (state_.scale) {
        journal_ << state_.scale->selectedScale << ',' << state_.scale->appliedScale << ','
                 << state_.scale->scaleLimit;
    } else {
        journal_ << ",,";
    }
    journal_ << ',' << state_.missionTime << ',' << event << ',';
    csvText(journal_, detail);
    journal_ << ',';
    if (state_.scale) {
        journal_ << state_.scale->previousLimit;
    }
    journal_ << "\r\n" << std::flush;
    if (!journal_) {
        state_.recording = false;
        state_.canEnable = false;
        throw std::runtime_error(l10n::textCsvJournalNoLongerWritable());
    }
}

} // namespace sh3

