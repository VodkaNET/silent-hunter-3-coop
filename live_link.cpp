#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "live_link.h"

#include <sstream>
#include <algorithm>
#include <bcrypt.h>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace sh3 {
namespace {

using namespace std::chrono_literals;
constexpr auto startLead = 1400ms;
constexpr auto handshakeMargin = 400ms;
constexpr auto applyGrace = 800ms;
constexpr auto heartbeatLifetime = 1100ms;
constexpr auto startHeartbeatLifetime = 450ms;
constexpr auto maxRoundTrip = 500ms;
constexpr auto mapPrepareTimeout = 8s;
constexpr auto mapStability = 400ms;
constexpr auto fastHeartbeatLifetime = 480ms;
constexpr auto stepLifetime = 3s;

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

bool isGameForeground(DWORD pid) {
    DWORD foregroundPid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
    return pid && pid == foregroundPid;
}

bool requestNavigationMap(DWORD pid) {
    if (!isGameForeground(pid)) {
        return false;
    }
    for (const int key : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN, VK_F5,
                          VK_LBUTTON, VK_RBUTTON, VK_MBUTTON}) {
        if (GetAsyncKeyState(key) & 0x8000) {
            return false;
        }
    }
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = VK_F5;
    if (!isGameForeground(pid) || SendInput(1, &input, sizeof(input)) != 1) {
        return false;
    }
    // Keep the key down across a game input poll.
    Sleep(60);
    input.ki.dwFlags = KEYEVENTF_KEYUP;
    return SendInput(1, &input, sizeof(input)) == 1;
}

LiveLink::LiveLink(const std::filesystem::path& directory, LinkRole role, MapCommand mapCommand,
                   ForegroundCheck foregroundCheck)
    : role_(role), mapCommand_(mapCommand), foregroundCheck_(foregroundCheck),
      ownFile_(directory / (role == LinkRole::host ? L"host-v6.state" : L"guest-v6.state")),
      peerFile_(directory / (role == LinkRole::host ? L"guest-v6.state" : L"host-v6.state")),
      temporaryFile_(ownFile_.wstring() + L".new"),
      slot_(std::in_place, lockRole(directory / (role == LinkRole::host ? L"host.state.lock" : L"guest.state.lock"))) {
    own_.sender = instanceId();
}

LiveLink::LiveLink(const LanSettings& settings, MapCommand mapCommand, ForegroundCheck foregroundCheck)
    : role_(settings.host() ? LinkRole::host : LinkRole::guest), mapCommand_(mapCommand),
      foregroundCheck_(foregroundCheck), lan_(std::in_place, settings) {
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&own_.sender), sizeof(own_.sender),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 || !own_.sender) throw std::runtime_error("LAN session ID");
    order_.push_back(own_.sender);
}

std::int64_t LiveLink::utcMilliseconds() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::int64_t LiveLink::tickMilliseconds(Clock::time_point now) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

std::optional<std::string> LiveLink::readPeerFile() const {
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
    return std::string(buffer, size);
}

std::optional<LiveLink::Frame> LiveLink::parseFrame(const std::string& data) {
    std::istringstream inputFrame(data);
    std::string version;
    Frame frame;
    int phase = 0;
    if (!(inputFrame >> version >> frame.sender >> frame.recipient >> frame.sequence >> frame.start >>
          phase >> frame.sent >> frame.offerEcho >> frame.lead >> frame.target >> frame.base >> frame.normal >> frame.fastMap) ||
        version != lanFrameType || !frame.sender || !frame.sequence || phase < waiting || phase > running ||
        frame.sent < 0 || frame.offerEcho < 0 || frame.lead > startLead.count() ||
        (frame.normal != 0 && frame.normal != 1) ||
        (frame.fastMap != 0 && frame.fastMap != 1) ||
        (phase >= preparingMap && (!frame.recipient || frame.start <= 0 || frame.target == frame.base ||
         (frame.target != 1 && !supportedScale(frame.target)) || (frame.base != 1 && !supportedScale(frame.base)))) ||
        (phase < preparingMap && (frame.recipient || frame.start || frame.target || frame.base)) ||
        ((phase == preparingMap || phase == mapReady) && !highScale(frame.target))) {
        return {};
    }
    frame.phase = static_cast<Phase>(phase);
    while (!(inputFrame >> std::ws).eof()) {
        std::uint64_t id;
        if (!(inputFrame >> id) || !id || frame.order.size() >= maxCaptains ||
            std::find(frame.order.begin(), frame.order.end(), id) != frame.order.end()) return {};
        frame.order.push_back(id);
    }
    return frame;
}

void LiveLink::observeFrame(const std::string& data) {
    if (const auto frame = parseFrame(data)) {
        if (!lastPeerFrame_ || lastPeerFrame_->sender != frame->sender) {
            lastPeerFrame_ = frame;
            lastPeerUpdate_ = {};
        } else if (frame->sequence > lastPeerFrame_->sequence) {
            lastPeerFrame_ = frame;
            lastPeerUpdate_ = Clock::now();
        }
    }
}

std::optional<LiveLink::Frame> LiveLink::readPeer() {
    if (lan_) {
        receiveLan();
        if (role_ == LinkRole::host) return groupFrame(Clock::now());
    } else if (const auto data = readPeerFile()) {
        observeFrame(*data);
    }
    // A snapshot must advance locally before it can establish or renew liveness.
    const auto lifetime = (own_.phase < running && highScale(own_.base)) ||
                          (highScale(own_.target) && own_.phase >= offered)
                        ? fastHeartbeatLifetime : heartbeatLifetime;
    if (lastPeerUpdate_ != Clock::time_point{} && Clock::now() - lastPeerUpdate_ <= lifetime) {
        return lastPeerFrame_;
    }
    return {};
}

void LiveLink::setPlayer(const PlayerProfile& player) {
    localProfile_ = std::make_shared<const PlayerProfile>(player);
    for (auto& peer : peers_) peer.profiles.setLocal(player);
}

LiveLink::Peer* LiveLink::findPeer(std::uint64_t id) {
    for (auto& peer : peers_) if (peer.frame.sender == id) return &peer;
    return nullptr;
}

void LiveLink::receiveLan() {
    const auto now = Clock::now();
    const bool host = role_ == LinkRole::host;
    const auto add = [&](std::uint64_t id, Endpoint endpoint) -> Peer& {
        auto& peer = peers_.emplace_back();
        peer.endpoint = endpoint;
        peer.frame.sender = id;
        peer.joined = now;
        peer.profiles.connect(id);
        if (localProfile_) peer.profiles.setLocal(*localProfile_);
        return peer;
    };
    if (host) {
        for (auto it = peers_.begin(); it != peers_.end();) {
            if (now - std::max(it->joined, it->updated) < rosterLifetime()) { ++it; continue; }
            order_.erase(std::find(order_.begin(), order_.end(), it->frame.sender));
            it = peers_.erase(it);
            dirty_ = membershipChanged_ = true;
        }
    }
    for (const auto& packet : lan_->receive()) {
        const auto& data = packet.body;
        if (data.rfind("full ", 0) == 0) {
            if (!host && data == "full " + std::to_string(own_.sender)) fullUntil_ = now + 1s;
            continue;
        }
        if (data.compare(0, lanFrameType.size(), lanFrameType) == 0) {
            const auto frame = parseFrame(data);
            if (!frame || frame->sender == own_.sender) continue;
            if (host) {
                if (!frame->order.empty() || (frame->recipient && frame->recipient != own_.sender)) continue;
                auto peer = findPeer(frame->sender);
                if (!peer) {
                    if (std::any_of(peers_.begin(), peers_.end(), [&](auto& p){return p.endpoint == packet.from;})) continue;
                    if (order_.size() == maxCaptains) {
                        lan_->send("full " + std::to_string(frame->sender), packet.from);
                        continue;
                    }
                    peer = &add(frame->sender, packet.from);
                    order_.push_back(frame->sender);
                    dirty_ = membershipChanged_ = true;
                }
                if (!(peer->endpoint == packet.from) || frame->sequence <= peer->frame.sequence) continue;
                if (peer->frame.sequence) peer->updated = now;
                peer->frame = *frame;
            } else {
                if (frame->order.empty() || frame->order.front() != frame->sender ||
                    std::find(frame->order.begin(), frame->order.end(), own_.sender) == frame->order.end() ||
                    (frame->recipient && frame->recipient != own_.sender) ||
                    (lastPeerFrame_ && lastPeerFrame_->sender == frame->sender &&
                     frame->sequence <= lastPeerFrame_->sequence)) continue;
                if (order_ != frame->order) {
                    order_ = frame->order;
                    auto old = std::move(peers_);
                    peers_.clear();
                    for (auto id : order_) {
                        if (id == own_.sender) continue;
                        const auto it = std::find_if(old.begin(), old.end(), [&](auto& p){return p.frame.sender == id;});
                        if (it != old.end()) peers_.push_back(std::move(*it));
                        else add(id, packet.from);
                    }
                    membershipChanged_ = true;
                }
                fullUntil_ = {};
                observeFrame(data);
            }
            continue;
        }
        std::istringstream input(data);
        std::string type;
        std::uint64_t sender, value;
        if (!(input >> type >> sender >> value)) continue;
        auto peer = findPeer(sender);
        if (!peer || !(peer->endpoint == packet.from)) continue;
        if (type == profileFrameType) {
            if (value == own_.sender) peer->profiles.receive(data, own_.sender);
            else if (host && value != sender) {
                if (auto receiver = findPeer(value)) lan_->send(data, receiver->endpoint);
            }
        } else if (type == careerFrameType && value > peer->careerSequence) {
            std::string body;
            std::getline(input >> std::ws, body);
            if (body.empty() || body.size() > maxCareerFrameSize) continue;
            peer->received = now;
            peer->careerSequence = value;
            peer->career = std::move(body);
            if (host) broadcast(data, sender);
        }
    }
}

// Reduce only at the host. A transition is as far along as the slowest guest.
// Never combine acknowledgements from different starts or different multipliers.
std::optional<LiveLink::Frame> LiveLink::groupFrame(Clock::time_point now) {
    if (peers_.empty()) return {};
    const auto timeout = (own_.phase < running && highScale(own_.base)) ||
                         (highScale(own_.target) && own_.phase >= offered)
                         ? fastHeartbeatLifetime : heartbeatLifetime;
    auto group = peers_.front().frame;
    lastPeerUpdate_ = now;
    bool allNormal = true;
    const auto matches = [&](const Frame& f) {
        return f.recipient == own_.sender && f.start == own_.start &&
               f.base == own_.base && f.target == own_.target;
    };
    for (auto& peer : peers_) {
        const auto& f = peer.frame;
        if (peer.updated == Clock::time_point{} || now - peer.updated > timeout) return {};
        lastPeerUpdate_ = std::min(lastPeerUpdate_, peer.updated);
        allNormal = allNormal && f.normal;
        if (own_.phase < preparingMap) continue;
        if (!matches(f)) {
            if (!atPreviousRun(f) && !(own_.base == 1 && f.phase == ready) &&
                !(own_.target == 1 && f.phase < preparingMap)) return {};
            group = f;
        } else if (matches(group) && f.phase < group.phase) group = f;
        if (own_.phase == offered && matches(f) && f.phase == armed && peer.delayStart != f.start) {
            const auto rtt = tickMilliseconds(peer.updated) - f.offerEcho;
            if (f.offerEcho < tickMilliseconds(deadline_ - startLead) || rtt < 0 || rtt > maxRoundTrip.count()) return {};
            peer.delay = std::chrono::milliseconds(rtt / 2);
            peer.delayStart = f.start;
        }
    }
    group.sender = peers_.front().frame.sender;
    group.normal = allNormal;
    if (own_.phase < preparingMap) group.phase = std::all_of(peers_.begin(), peers_.end(),
        [](const Peer& p) { return p.frame.phase == ready; }) ? ready : waiting;
    return group;
}

void LiveLink::updateRoster() {
    const auto now = Clock::now();
    const bool host = role_ == LinkRole::host;
    view_.connected = host ? !peers_.empty() : lastPeerUpdate_ != Clock::time_point{} && now - lastPeerUpdate_ < rosterLifetime();
    view_.roster.clear();
    if (!view_.connected) {
        view_.player.reset();
        view_.roster.push_back({own_.sender, true, 0, localProfile_, {}});
        if (!host && now < fullUntil_) view_.message = L"Комната заполнена · 8 / 8";
        return;
    }
    view_.player = peers_.front().profiles.remote();
    for (auto id : order_) {
        if (id == own_.sender) {
            view_.roster.push_back({id, true, 0, localProfile_, {}});
        } else if (auto peer = findPeer(id)) {
            view_.roster.push_back({id, false, host ? peer->endpoint.ip : 0, peer->profiles.remote(),
                                    now - peer->received <= rosterLifetime() ? peer->career : std::string{}});
            const auto frame = peer->profiles.next(own_.sender, now);
            if (!frame.empty()) lan_->send(frame, peer->endpoint);
        }
    }
}

void LiveLink::setCareerFrame(std::string frame, bool preparing) {
    if (preparingProfiles_ && !preparing) loadingUntil_ = Clock::now() + std::chrono::seconds(10);
    preparingProfiles_ = preparing;
    if (frame.size() > maxCareerFrameSize || frame == careerOutput_) return;
    careerOutput_ = std::move(frame);
    lastCareerSent_ = {};
}

std::string LiveLink::careerFrame() const {
    if (!view_.connected || peers_.empty() || Clock::now() - peers_.front().received > rosterLifetime()) return {};
    return peers_.front().career;
}

void LiveLink::broadcast(const std::string& data, std::uint64_t except) {
    if (role_ == LinkRole::guest) lan_->send(data);
    else for (const auto& peer : peers_) if (peer.frame.sender != except) lan_->send(data, peer.endpoint);
}

void LiveLink::publishCareerFrame() {
    const auto now = Clock::now();
    if (!lan_ || (role_ == LinkRole::host && peers_.empty()) || careerOutput_.empty() || now - lastCareerSent_ < 250ms) return;
    const auto packet = std::string(careerFrameType) + ' ' + std::to_string(own_.sender) + ' ' +
                        std::to_string(++careerSendSequence_) + ' ' + careerOutput_;
    broadcast(packet);
    lastCareerSent_ = now;
}

void LiveLink::publish() {
    const auto steady = Clock::now();
    const auto interval = highScale(own_.target) || (own_.phase < running && highScale(own_.base)) ? 90ms : 180ms;
    if ((!dirty_ && steady - lastSent_ < interval) || (lan_ && (role_ == LinkRole::host && peers_.empty()))) {
        return;
    }
    ++own_.sequence;
    const auto send = [&](const Peer* peer) {
        const auto lead = own_.phase == offered || own_.phase == committed
            ? std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - steady) -
              (peer && own_.phase == committed ? peer->delay : estimatedPathDelay_) : 0ms;
        std::ostringstream data;
        const auto recipient = peer && own_.recipient ? peer->frame.sender : own_.recipient;
        data << lanFrameType << ' ' << own_.sender << ' ' << recipient << ' ' << own_.sequence << ' '
             << own_.start << ' ' << static_cast<int>(own_.phase) << ' ' << tickMilliseconds(steady) << ' '
             << own_.offerEcho << ' ' << lead.count() << ' ' << own_.target << ' ' << own_.base << ' ' << own_.normal
             << ' ' << (role_ == LinkRole::host && hostOptions_.allowFastMap ? 1 : 0);
        if (peer) for (auto id : order_) data << ' ' << id;
        data << '\n';
        return lan_ ? lan_->send(data.str(), peer ? peer->endpoint : Endpoint{}) : writePeerFile(data.str());
    };
    writeFailed_ = false;
    if (lan_ && role_ == LinkRole::host) {
        for (const auto& peer : peers_) if (!send(&peer)) writeFailed_ = true;
    } else writeFailed_ = !send(nullptr);
    if (!writeFailed_) {
        dirty_ = false;
        lastSent_ = steady;
    }
}

bool LiveLink::writePeerFile(const std::string& bytes) const {
    const HANDLE output = CreateFileW(temporaryFile_.c_str(), GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    {
        const Handle file(output);
        if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != bytes.size()) {
            return false;
        }
    }
    return MoveFileExW(temporaryFile_.c_str(), ownFile_.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

void LiveLink::setPhase(Phase phase) {
    if (own_.phase != phase) {
        own_.phase = phase;
        dirty_ = true;
    }
}

void LiveLink::event(LiveSession& session, const char* name) const {
    session.recordEvent(name, "start_utc_ms=" + std::to_string(own_.start) + " target=" + std::to_string(own_.target));
}

void LiveLink::reset(LiveSession& session, const char* eventName) {
    watch_ = {};
    const auto start = own_.start;
    const auto target = own_.target;
    const bool requested = own_.phase == running;
    own_.recipient = 0;
    own_.start = 0;
    own_.offerEcho = 0;
    own_.target = 0;
    own_.base = 0;
    queuedScale_ = 0;
    previousRun_.reset();
    mapKeySent_ = {};
    allowedSince_ = {};
    estimatedPathDelay_ = 0ms;
    setPhase(waiting);
    session.setAcceleration(1);
    if (start) {
        const auto& scale = session.state().scale;
        const bool reached = appliedDuringTrial_ || (requested && scale && scale->appliedScale == target);
        const auto scaleLabel = L"×" + std::to_wstring(target);
        view_.lastTrial = reached ? L"Последний замер: эта игра применила " + scaleLabel + L"." :
                          L"Последний замер: игра не подтвердила " + scaleLabel + L".";
        const std::string_view reason(eventName);
        if (reason == "sync_clock_stalled" || reason == "sync_clock_missing") {
            view_.lastTrial = L"Запрошено ×1. Игровые часы не обновлялись секунду.";
        } else if (reason == "sync_map_input_timeout") {
            view_.lastTrial = L"F5 не отправлен. Верните фокус игре и повторите.";
        } else if (reason == "sync_map_limit_timeout") {
            view_.lastTrial = L"Штатный предел в этой игре не разрешил " + scaleLabel + L".";
        }
        session.recordEvent(eventName, "start_utc_ms=" + std::to_string(start) + " target=" + std::to_string(target));
    }
    appliedDuringTrial_ = false;
}

bool LiveLink::readyForChange(LiveSession& session, const Frame& peer) const {
    const int base = session.state().target;
    if (writeFailed_ || mapStopPending_ || !session.atScale(base)) {
        return false;
    }
    if (base == 1) {
        return own_.phase == ready && peer.phase == ready;
    }
    return own_.phase == running && own_.target == base && peer.phase == running &&
           peer.sender == own_.recipient && peer.recipient == own_.sender &&
           peer.target == base && peer.start == own_.start;
}

bool LiveLink::atPreviousRun(const Frame& peer) const {
    return previousRun_ && peer.phase == running && peer.recipient == own_.sender &&
           peer.start == previousRun_->start && peer.target == previousRun_->target;
}

void LiveLink::withdraw(LiveSession& session) {
    event(session, "sync_transition_superseded");
    if (!previousRun_) {
        reset(session, "sync_start_cancelled");
        return;
    }
    // Keep the current override and sequence when the next step has not been applied.
    own_.recipient = previousRun_->recipient;
    own_.start = previousRun_->start;
    own_.target = previousRun_->target;
    own_.base = previousRun_->base;
    own_.offerEcho = 0;
    previousRun_.reset();
    deadline_ = Clock::now();
    mapKeySent_ = highScale(own_.target) ? deadline_ : Clock::time_point{};
    allowedSince_ = {};
    estimatedPathDelay_ = 0ms;
    appliedDuringTrial_ = true;
    setPhase(running);
}

void LiveLink::begin(LiveSession& session, int scale) {
    const auto peer = readPeer();
    const int base = session.state().target;
    if (!peer || scale == base || (scale != 1 && !supportedScale(scale)) || !readyForChange(session, *peer)) {
        return;
    }
    const bool needMap = highScale(scale) && !highScale(base);
    if (!needMap && !session.scaleAllowed(scale)) {
        session.recordEvent("sync_step_limited", "target=" + std::to_string(scale));
        view_.lastTrial = L"Штатный предел в этой игре не разрешил ×" + std::to_wstring(scale) + L".";
        return;
    }
    previousRun_ = own_.phase == running ? std::optional<Frame>(own_) : std::nullopt;
    own_.recipient = peer->sender;
    own_.start = utcMilliseconds() + startLead.count();
    own_.base = base;
    own_.target = scale;
    appliedDuringTrial_ = false;
    estimatedPathDelay_ = 0ms;
    if (needMap) {
        mapKeySent_ = {};
        allowedSince_ = {};
        mapDeadline_ = Clock::now() + mapPrepareTimeout;
        setPhase(preparingMap);
        event(session, "sync_map_requested");
    } else {
        deadline_ = Clock::now() + startLead;
        setPhase(offered);
        event(session, "sync_start_requested");
    }
    publish();
}

void LiveLink::toggle(LiveSession& session, int scale) {
    if (role_ != LinkRole::host) {
        return;
    }
    const bool queued = queuedScale_ != 0;
    queuedScale_ = 0;
    if (queued || own_.phase >= preparingMap || session.state().accelerated) {
        reset(session, "sync_stopped_by_host");
        publish();
    } else {
        begin(session, scale);
    }
}

void LiveLink::step(LiveSession& session, int direction, bool fromHud) {
    if (role_ != LinkRole::host || !session.state().pid || (direction != 1 && direction != -1)) {
        return;
    }
    const int current = queuedScale_ ? queuedScale_ : own_.target ? own_.target : session.state().target;
    const int scale = direction > 0 ? (current < maxScale ? current * 2 : maxScale) :
                      (current > 1 ? current / 2 : 1);
    lastStepAt_ = Clock::now();
    updateStepDeadline();
    if (scale == current) {
        return;
    }
    session.recordEvent(fromHud ? "game_hud_step" : "game_key_step", "target=" + std::to_string(scale));
    if (scale > current && !highScale(scale) && !session.scaleAllowed(scale)) {
        session.recordEvent("sync_step_limited", "target=" + std::to_string(scale));
        view_.lastTrial = L"Штатный предел в этой игре не разрешил ×" + std::to_wstring(scale) + L".";
        return;
    }
    if (own_.phase >= preparingMap && own_.phase < running) {
        withdraw(session);
        publish();
    }
    queuedScale_ = scale == session.state().target ? 0 : scale;
}

void LiveLink::updateStepDeadline() {
    stepAt_ = lastStepAt_ + std::chrono::milliseconds(hostOptions_.stepDelayMs);
    stepExpires_ = stepAt_ + stepLifetime;
}

void LiveLink::setHostOptions(HostOptions options) {
    if (role_ != LinkRole::host) {
        return;
    }
    if (options.stepDelayMs != 500 && options.stepDelayMs != 1000 && options.stepDelayMs != 2000) {
        options.stepDelayMs = 2000;
    }
    dirty_ = dirty_ || hostOptions_.allowFastMap != options.allowFastMap;
    hostOptions_ = options;
    updateStepDeadline();
}

void LiveLink::stopForMap(LiveSession& session) {
    if (mapStopPending_) {
        return;
    }
    mapStopPending_ = true;
    session.recordEvent("map_edit_stop", "base=" + std::to_string(session.state().target));
    reset(session, "sync_map_edit_stop");
    publish();
}

void LiveLink::disconnect(LiveSession& session) {
    queuedScale_ = 0;
    mapStopPending_ = false;
    reset(session, "sync_panel_closed");
    publish();
}

bool LiveLink::adoptOffer(LiveSession& session, const Frame& peer, Clock::time_point now) {
    if (role_ != LinkRole::guest || mapStopPending_ || (own_.phase != ready && own_.phase != running) ||
        peer.recipient != own_.sender || peer.start == own_.start ||
        (own_.phase == running && peer.sender != own_.recipient) ||
        peer.base != session.state().target || !session.atScale(peer.base)) {
        return false;
    }
    const bool needsMap = peer.phase == preparingMap &&
                          (peer.start != lastMapStart_ || peer.sender != lastMapSender_);
    const bool direct = peer.phase == offered && (!highScale(peer.target) || highScale(peer.base)) &&
                        peer.lead > handshakeMargin.count() && session.scaleAllowed(peer.target);
    if (!needsMap && !direct) {
        return false;
    }
    previousRun_ = own_.phase == running ? std::optional<Frame>(own_) : std::nullopt;
    own_.recipient = peer.sender;
    own_.start = peer.start;
    own_.base = peer.base;
    own_.target = peer.target;
    appliedDuringTrial_ = false;
    if (needsMap) {
        lastMapSender_ = peer.sender;
        lastMapStart_ = peer.start;
        mapKeySent_ = {};
        allowedSince_ = {};
        mapDeadline_ = now + mapPrepareTimeout;
        setPhase(preparingMap);
        event(session, "sync_map_requested");
    } else {
        arm(session, peer);
    }
    return true;
}

void LiveLink::arm(LiveSession& session, const Frame& peer) {
    own_.offerEcho = peer.sent;
    deadline_ = lastPeerUpdate_ + std::chrono::milliseconds(peer.lead);
    setPhase(armed);
    event(session, "sync_armed");
}

bool LiveLink::prepareMap(LiveSession& session, Clock::time_point now) {
    if (mapKeySent_ == Clock::time_point{}) {
        if (mapCommand_(session.state().pid)) {
            mapKeySent_ = Clock::now();
            event(session, "sync_map_key_sent");
        }
        return false;
    }
    if (!session.scaleAllowed(own_.target)) {
        allowedSince_ = {};
        return false;
    }
    if (allowedSince_ == Clock::time_point{}) {
        allowedSince_ = now;
    }
    return now - allowedSince_ >= mapStability;
}

void LiveLink::advance(LiveSession& session, const std::optional<Frame>& peer, Clock::time_point now) {
    const auto& local = session.state();
    if (own_.phase < preparingMap) {
        if (local.accelerated) {
            session.setAcceleration(1);
        }
        setPhase(local.canEnable ? ready : waiting);
        if (peer) {
            adoptOffer(session, *peer, now);
        }
        return;
    }

    if (!peer || peer->sender != own_.recipient) {
        reset(session, "sync_peer_lost");
        return;
    }
    if (adoptOffer(session, *peer, now)) {
        return;
    }
    const bool peerStillAtBase = atPreviousRun(*peer) || (own_.base == 1 && peer->phase == ready);
    if (role_ == LinkRole::guest && own_.phase < running && atPreviousRun(*peer) &&
        local.target == own_.base) {
        withdraw(session);
        return;
    }
    const bool paired = peer->recipient == own_.sender && peer->start == own_.start &&
                        peer->base == own_.base && peer->target == own_.target;
    const bool fast = highScale(own_.target);
    if ((highScale(local.target) || (fast && mapKeySent_ != Clock::time_point{})) && !foregroundCheck_(local.pid)) {
        reset(session, "sync_game_focus_lost");
        return;
    }
    if (own_.phase == running && own_.target == 1) {
        if (session.atScale(1) && peer->normal && (peer->phase < preparingMap ||
                                  (paired && peer->phase == running && peer->normal))) {
            reset(session, "sync_normal_confirmed");
        } else if (now >= deadline_ + applyGrace) {
            reset(session, "sync_normal_timeout");
        }
        return;
    }
    if (own_.phase < running && (local.target != own_.base || !session.atScale(own_.base))) {
        reset(session, "sync_base_changed");
        return;
    }
    if (own_.phase == preparingMap || own_.phase == mapReady) {
        if (now >= mapDeadline_) {
            reset(session, mapKeySent_ == Clock::time_point{} ? "sync_map_input_timeout" : "sync_map_limit_timeout");
        } else if (!paired && !(role_ == LinkRole::host && peerStillAtBase)) {
            reset(session, "sync_map_cancelled");
        } else if (prepareMap(session, now)) {
            if (role_ == LinkRole::host && paired && peer->phase == mapReady) {
                deadline_ = now + startLead;
                setPhase(offered);
                event(session, "sync_start_requested");
            } else if (role_ == LinkRole::guest && own_.phase == preparingMap) {
                setPhase(mapReady);
                event(session, "sync_map_limit_ready");
            } else if (role_ == LinkRole::guest && peer->phase == offered && peer->lead > handshakeMargin.count()) {
                arm(session, *peer);
            }
        } else if (own_.phase == mapReady) {
            reset(session, "sync_map_limit_changed");
        }
        return;
    }
    if ((fast || own_.phase != running) && !session.scaleAllowed(own_.target)) {
        reset(session, fast ? "sync_map_limit_changed" : "sync_local_limit_changed");
        return;
    }
    const bool applied = local.scale && local.scale->appliedScale == own_.target;
    if (own_.phase == running) {
        appliedDuringTrial_ = appliedDuringTrial_ || applied;
        if (!local.accelerated || (now >= deadline_ + applyGrace && !applied)) {
            reset(session, "sync_local_scale_changed");
        } else if (!paired || (peer->phase != running &&
                   (now >= deadline_ + applyGrace || (peer->phase != confirmed && peer->phase != committed)))) {
            reset(session, "sync_peer_stopped");
        }
        return;
    }
    switch (own_.phase) {
    case offered:
        if (now >= deadline_ - handshakeMargin) {
            if (atPreviousRun(*peer)) {
                withdraw(session);
            } else {
                reset(session, "sync_start_timeout");
            }
        } else if (paired && peer->phase == armed) {
            const auto sent = tickMilliseconds(deadline_ - startLead);
            const auto received = tickMilliseconds(now);
            // LAN delays are measured separately in groupFrame at the first ack per guest.
            if (!lan_ && (peer->offerEcho < sent || peer->offerEcho > received ||
                received - peer->offerEcho > maxRoundTrip.count())) {
                reset(session, "sync_start_timing_unavailable");
                return;
            }
            if (!lan_) estimatedPathDelay_ = std::chrono::milliseconds((received - peer->offerEcho) / 2);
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
    session.setAcceleration(own_.target);
    previousRun_.reset();
    setPhase(running);
    event(session, "sync_started");
}

void LiveLink::updateView(const LiveState& local, const std::optional<Frame>& peer) {
    view_.inProgress = queuedScale_ || own_.phase >= preparingMap || local.accelerated;
    view_.target = queuedScale_ ? queuedScale_ : own_.target;
    view_.preview = role_ == LinkRole::host && (queuedScale_ || (own_.phase >= preparingMap && own_.phase < running))
                  ? view_.target : 0;
    view_.mapStopPending = mapStopPending_;
    view_.mapReadyToEdit = Clock::now() < mapNoticeUntil_;
    const bool allowMap = role_ == LinkRole::host ? hostOptions_.allowFastMap : peer && peer->fastMap;
    const bool fastMap = highScale(local.target) || highScale(own_.target) ||
                       (own_.phase < running && highScale(own_.base)) ||
                       (peer && peer->phase >= preparingMap && (highScale(peer->target) ||
                       (peer->phase < running && highScale(peer->base))));
    view_.mapBlocked = mapStopPending_ || (!allowMap && fastMap);
    view_.canStart = role_ == LinkRole::host && !view_.inProgress && !mapStopPending_ && local.canEnable &&
                     peer && peer->phase == ready && !writeFailed_;
    const bool guest = role_ == LinkRole::guest;
    if (writeFailed_) {
        view_.message = lan_ ? L"Не удаётся отправить состояние по LAN." : L"Общая папка недоступна для записи.";
    } else if (mapStopPending_) {
        view_.message = L"Карта: все игры переходят к ×1.";
    } else if (view_.mapReadyToEdit) {
        view_.message = L"Карта: ×1. Повторите действие.";
    } else if (queuedScale_) {
        view_.message = L"Выбрано ×" + std::to_wstring(queuedScale_) + L". Ожидание конца ввода.";
    } else if (own_.phase == running) {
        view_.message = peer && peer->phase == running ? L"Все панели отправили ×" + std::to_wstring(own_.target) + L"." :
                        L"Ожидание запуска остальных игроков…";
    } else if (own_.phase == preparingMap || own_.phase == mapReady) {
        view_.message = mapKeySent_ == Clock::time_point{} ? L"Для перехода на карту держите SH3 в фокусе." :
                        L"Ожидание штатного разрешения ×" + std::to_wstring(own_.target) + L" у всех игр.";
    } else if (view_.inProgress) {
        view_.message = L"Согласование общего старта…";
    } else if (!peer) {
        if (lan_) {
            view_.message = guest ? L"Ожидание ответа по LAN. Сверь IPv4 и код." : L"Ожидание гостя по LAN…";
        } else {
            view_.message = guest ? L"Ожидание панели хоста…" : L"Ожидание панели гостя…";
        }
    } else if (!local.canEnable || peer->phase != ready) {
        view_.message = guest ? L"Все игры должны быть в миссии на ×1." :
                        L"Ожидание ×1 во всех играх.";
    } else {
        view_.message = guest ? L"Готово. Управление у хоста." : L"Все игры готовы к синхронному запуску.";
    }
}

void LiveLink::tick(LiveSession& session) {
    const auto peer = readPeer();
    const auto now = Clock::now();
    if (std::exchange(membershipChanged_, false) && (own_.phase >= preparingMap || queuedScale_)) {
        reset(session, "sync_roster_changed");
    } else if (watch_.stalled(session.state(), now)) {
        const auto& time = session.state().missionTime;
        session.recordEvent("clock_watch", "threshold_ms=1000 target=" + std::to_string(session.state().target));
        reset(session, time.empty() ? "sync_clock_missing" : "sync_clock_stalled");
    } else if (writeFailed_ && own_.phase >= preparingMap && now - lastSent_ >= 650ms) {
        reset(session, lan_ ? "sync_network_unavailable" : "sync_shared_folder_unavailable");
    } else {
        advance(session, peer, now);
    }
    if (queuedScale_) {
        if (now >= stepExpires_ || !foregroundCheck_(session.state().pid)) {
            session.recordEvent("sync_step_cancelled", "target=" + std::to_string(queuedScale_));
            queuedScale_ = 0;
        } else if (now >= stepAt_ && peer && readyForChange(session, *peer)) {
            const int scale = std::exchange(queuedScale_, 0);
            begin(session, scale);
        }
    }
    const int normal = session.atScale(1) ? 1 : 0;
    if (own_.normal != normal) {
        own_.normal = normal;
        dirty_ = true;
    }
    if (mapStopPending_ && normal && (!peer || (peer->phase < preparingMap && peer->normal))) {
        session.recordEvent("map_edit_normal_confirmed", "");
        mapStopPending_ = false;
        mapNoticeUntil_ = now + 2500ms;
    }
    publish();
    updateView(session.state(), peer);
    publishCareerFrame();
    if (lan_) updateRoster();
}

} // namespace sh3
