#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "live_link.h"

#include <sstream>
#include <stdexcept>

namespace sh3 {
namespace {

using namespace std::chrono_literals;
constexpr auto startLead = 1400ms;
constexpr auto handshakeMargin = 400ms;
constexpr auto applyGrace = 800ms;
constexpr auto heartbeatLifetime = 1100ms;
constexpr auto startHeartbeatLifetime = 450ms;
constexpr auto maxRoundTrip = 500ms;

std::uint64_t instanceId() {
    FILETIME time{};
    GetSystemTimePreciseAsFileTime(&time);
    return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

HANDLE lockRole(const std::filesystem::path& path) {
    const HANDLE lock = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("Could not lock this role in the shared folder. Check access and close duplicate panels.");
    }
    return lock;
}

} // namespace

LiveLink::LiveLink(const std::filesystem::path& directory, LinkRole role)
    : role_(role),
      ownFile_(directory / (role == LinkRole::host ? L"host-v2.state" : L"guest-v2.state")),
      peerFile_(directory / (role == LinkRole::host ? L"guest-v2.state" : L"host-v2.state")),
      temporaryFile_(ownFile_.wstring() + L".new"),
      slot_(lockRole(directory / (role == LinkRole::host ? L"host.state.lock" : L"guest.state.lock"))) {
    own_.sender = instanceId();
}

std::int64_t LiveLink::utcMilliseconds() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::int64_t LiveLink::tickMilliseconds(Clock::time_point now) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

std::optional<LiveLink::Frame> LiveLink::readPeerFile() const {
    const HANDLE input = CreateFileW(peerFile_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (input == INVALID_HANDLE_VALUE) {
        return {};
    }
    const Handle file(input);
    char buffer[256]{};
    DWORD size = 0;
    if (!ReadFile(file.get(), buffer, sizeof(buffer), &size, nullptr) || size == sizeof(buffer)) {
        return {};
    }
    std::istringstream inputFrame(std::string(buffer, size));
    std::string version;
    Frame frame;
    int phase = 0;
    if (!(inputFrame >> version >> frame.sender >> frame.recipient >> frame.sequence >> frame.start >>
          phase >> frame.sent >> frame.offerEcho >> frame.lead) ||
        version != "sh3-live-2" || !frame.sender || !frame.sequence || phase < waiting || phase > running ||
        frame.sent < 0 || frame.offerEcho < 0 || frame.lead > startLead.count() ||
        (phase >= offered && (!frame.recipient || frame.start <= 0)) ||
        (phase < offered && (frame.recipient || frame.start))) {
        return {};
    }
    frame.phase = static_cast<Phase>(phase);
    return frame;
}

std::optional<LiveLink::Frame> LiveLink::readPeer() {
    if (const auto frame = readPeerFile()) {
        if (!lastPeerFrame_ || lastPeerFrame_->sender != frame->sender) {
            lastPeerFrame_ = frame;
            lastPeerUpdate_ = {};
        } else if (frame->sequence > lastPeerFrame_->sequence) {
            lastPeerFrame_ = frame;
            lastPeerUpdate_ = Clock::now();
        }
    }
    // A snapshot must advance locally before it can establish or renew liveness.
    if (lastPeerUpdate_ != Clock::time_point{} && Clock::now() - lastPeerUpdate_ <= heartbeatLifetime) {
        return lastPeerFrame_;
    }
    return {};
}

void LiveLink::publish() {
    const auto steady = Clock::now();
    if (!dirty_ && steady - lastSent_ < 180ms) {
        return;
    }
    const auto lead = own_.phase == offered || own_.phase == committed
                    ? std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - steady) -
                      estimatedPathDelay_
                    : 0ms;
    std::ostringstream data;
    data << "sh3-live-2 " << own_.sender << ' ' << own_.recipient << ' ' << ++own_.sequence << ' '
         << own_.start << ' ' << static_cast<int>(own_.phase) << ' ' << tickMilliseconds(steady) << ' '
         << own_.offerEcho << ' ' << lead.count() << '\n';
    const auto bytes = data.str();
    const HANDLE output = CreateFileW(temporaryFile_.c_str(), GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    writeFailed_ = true;
    if (output == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    {
        const Handle file(output);
        if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != bytes.size()) {
            return;
        }
    }
    if (!MoveFileExW(temporaryFile_.c_str(), ownFile_.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return;
    }
    writeFailed_ = false;
    dirty_ = false;
    lastSent_ = steady;
}

void LiveLink::setPhase(Phase phase) {
    if (own_.phase != phase) {
        own_.phase = phase;
        dirty_ = true;
    }
}

void LiveLink::event(LiveSession& session, const char* name) const {
    session.recordEvent(name, "start_utc_ms=" + std::to_string(own_.start));
}

void LiveLink::reset(LiveSession& session, const char* eventName) {
    const auto start = own_.start;
    const bool requested = own_.phase == running;
    own_.recipient = 0;
    own_.start = 0;
    own_.offerEcho = 0;
    estimatedPathDelay_ = 0ms;
    setPhase(waiting);
    session.setAcceleration(false);
    if (start) {
        const auto& scale = session.state().scale;
        const bool reachedTwo = appliedDuringTrial_ || (requested && scale && scale->appliedScale == trialScale);
        view_.lastTrial = reachedTwo ? L"Последний замер: эта игра применила ×2." :
                          L"Последний замер: ×2 в этой игре не подтверждено.";
        session.recordEvent(eventName, "start_utc_ms=" + std::to_string(start));
    }
    appliedDuringTrial_ = false;
}

void LiveLink::begin(LiveSession& session) {
    const auto peer = readPeer();
    if (session.state().canEnable && peer && peer->phase == ready && !writeFailed_) {
        own_.recipient = peer->sender;
        own_.start = utcMilliseconds() + startLead.count();
        deadline_ = Clock::now() + startLead;
        setPhase(offered);
        event(session, "sync_start_requested");
        publish();
    }
}

void LiveLink::toggle(LiveSession& session) {
    if (role_ != LinkRole::host) {
        return;
    }
    if (own_.phase >= offered || session.state().accelerated) {
        reset(session, "sync_stopped_by_host");
        publish();
    } else {
        begin(session);
    }
}

void LiveLink::disconnect(LiveSession& session) {
    reset(session, "sync_panel_closed");
    publish();
}

void LiveLink::advance(LiveSession& session, const std::optional<Frame>& peer, Clock::time_point now) {
    const auto& local = session.state();
    if (own_.phase < offered) {
        if (local.accelerated) {
            session.setAcceleration(false);
        }
        setPhase(local.canEnable ? ready : waiting);
        if (role_ == LinkRole::guest && own_.phase == ready && peer && peer->phase == offered &&
            peer->recipient == own_.sender && peer->lead > handshakeMargin.count()) {
            own_.recipient = peer->sender;
            own_.start = peer->start;
            own_.offerEcho = peer->sent;
            deadline_ = lastPeerUpdate_ + std::chrono::milliseconds(peer->lead);
            setPhase(armed);
            event(session, "sync_armed");
        }
        return;
    }

    if (!peer || peer->sender != own_.recipient) {
        reset(session, "sync_peer_lost");
        return;
    }
    const bool paired = peer->recipient == own_.sender && peer->start == own_.start;
    const bool atTwo = local.scale && local.scale->appliedScale == trialScale;
    if (own_.phase == running) {
        appliedDuringTrial_ = appliedDuringTrial_ || atTwo;
        if (!local.accelerated || (now >= deadline_ + applyGrace && !atTwo)) {
            reset(session, "sync_local_scale_changed");
        } else if (!paired || (peer->phase != running &&
                   (now >= deadline_ + applyGrace || (peer->phase != confirmed && peer->phase != committed)))) {
            reset(session, "sync_peer_stopped");
        }
        return;
    }
    if (!local.canEnable) {
        reset(session, "sync_local_unavailable");
        return;
    }

    switch (own_.phase) {
    case offered:
        if (now >= deadline_ - handshakeMargin) {
            reset(session, "sync_start_timeout");
        } else if (paired && peer->phase == armed) {
            const auto sent = tickMilliseconds(deadline_ - startLead);
            const auto received = tickMilliseconds(now);
            if (peer->offerEcho < sent || peer->offerEcho > received ||
                received - peer->offerEcho > maxRoundTrip.count()) {
                reset(session, "sync_start_timing_unavailable");
                return;
            }
            estimatedPathDelay_ = std::chrono::milliseconds((received - peer->offerEcho) / 2);
            setPhase(committed);
            event(session, "sync_host_committed");
        }
        return;
    case armed:
        if (!paired || now >= deadline_ - handshakeMargin) {
            reset(session, "sync_start_cancelled");
        } else if (peer->phase == committed && peer->lead > handshakeMargin.count()) {
            // The host transmits time remaining, adjusted using the offer/acknowledgment round trip.
            deadline_ = lastPeerUpdate_ + std::chrono::milliseconds(peer->lead);
            setPhase(confirmed);
            event(session, "sync_guest_confirmed");
        } else if (peer->phase != offered) {
            reset(session, "sync_start_cancelled");
        }
        return;
    case committed:
        if (!paired || (peer->phase != armed && peer->phase != confirmed && peer->phase != running)) {
            reset(session, "sync_start_cancelled");
            return;
        }
        break;
    case confirmed:
        if (!paired || (peer->phase != committed && peer->phase != running)) {
            reset(session, "sync_start_cancelled");
            return;
        }
        break;
    default: return;
    }

    if (now < deadline_) {
        return;
    }
    if (now > deadline_ + 250ms || now - lastPeerUpdate_ > startHeartbeatLifetime ||
        (role_ == LinkRole::host && peer->phase == armed)) {
        reset(session, "sync_start_timeout");
        return;
    }
    session.setAcceleration(true);
    setPhase(running);
    event(session, "sync_started");
}

void LiveLink::updateView(const LiveState& local, const std::optional<Frame>& peer) {
    view_.inProgress = own_.phase >= offered || local.accelerated;
    view_.canStart = role_ == LinkRole::host && !view_.inProgress && local.canEnable &&
                     peer && peer->phase == ready && !writeFailed_;
    const bool guest = role_ == LinkRole::guest;
    if (writeFailed_) {
        view_.message = L"Общая папка недоступна для записи.";
    } else if (own_.phase == running) {
        view_.message = peer && peer->phase == running ? L"Обе панели отправили ×2. Запись продолжается." :
                        L"Ожидание запуска второго клиента…";
    } else if (view_.inProgress) {
        view_.message = L"Согласование общего старта…";
    } else if (!peer) {
        view_.message = guest ? L"Ожидание панели хоста…" : L"Ожидание панели гостя…";
    } else if (!local.canEnable || peer->phase != ready) {
        view_.message = guest ? L"Обе игры должны быть в миссии на ×1." :
                        L"Гость подключён. Ожидание ×1 в обеих играх.";
    } else {
        view_.message = guest ? L"Готово. Управление с панели хоста." : L"Обе игры готовы к синхронному ×2.";
    }
}

void LiveLink::tick(LiveSession& session) {
    const auto peer = readPeer();
    const auto now = Clock::now();
    if (writeFailed_ && own_.phase >= offered && now - lastSent_ >= 650ms) {
        reset(session, "sync_shared_folder_unavailable");
    } else {
        advance(session, peer, now);
    }
    publish();
    updateView(session.state(), peer);
}

} // namespace sh3
