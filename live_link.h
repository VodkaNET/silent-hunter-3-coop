#pragma once

#include "live_session.h"
#include "lan_transport.h"
#include "player_profile.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace sh3 {

enum class LinkRole { host, guest };

// Observe actual samples only while the panel owns an applied high multiplier.
class ClockWatch {
public:
    using Clock = std::chrono::steady_clock;
    bool stalled(const LiveState& live, Clock::time_point now) {
        if (!live.accelerated || !highScale(live.target) || !live.scale ||
            live.scale->appliedScale != live.target || live.scale->selectedScale != live.target) {
            target_ = 0;
            return false;
        }
        if (target_ != live.target || now - previous_ > std::chrono::milliseconds(500) ||
            time_ != live.missionTime) {
            target_ = live.target;
            time_ = live.missionTime;
            since_ = now;
        }
        previous_ = now;
        return now - since_ >= std::chrono::seconds(1);
    }

private:
    int target_ = 0;
    std::string time_;
    Clock::time_point since_{}, previous_{};
};

struct HostOptions {
    bool allowFastMap = false;
    int stepDelayMs = 2000;
};

struct LinkView {
    Roster roster;
    bool connected = false;
    std::shared_ptr<const PlayerProfile> player;
    bool canStart = false;
    bool inProgress = false;
    std::wstring message;
    std::wstring lastTrial;
    int target = 0;
    int preview = 0;
    bool mapBlocked = false;
    bool mapStopPending = false;
    bool mapReadyToEdit = false;
};

bool isGameForeground(DWORD pid);
bool requestNavigationMap(DWORD pid);

class LiveLink {
public:
    using MapCommand = bool (*)(DWORD);
    using ForegroundCheck = bool (*)(DWORD);
    LiveLink(const std::filesystem::path& directory, LinkRole role, MapCommand mapCommand = requestNavigationMap,
             ForegroundCheck foregroundCheck = isGameForeground);
    explicit LiveLink(const LanSettings& settings, MapCommand mapCommand = requestNavigationMap,
                      ForegroundCheck foregroundCheck = isGameForeground);
    const LinkView& view() const { return view_; }
    void tick(LiveSession& session);
    void toggle(LiveSession& session, int scale = static_cast<int>(trialScale));
    void step(LiveSession& session, int direction, bool fromHud);
    void stopForMap(LiveSession& session);
    void setHostOptions(HostOptions options);
    void setPlayer(const PlayerProfile& player);
    void setCareerFrame(std::string frame, bool preparing = false);
    std::string careerFrame() const;
    void disconnect(LiveSession& session);

private:
    enum Phase { waiting, ready, preparingMap, mapReady, offered, armed, committed, confirmed, running };
    using Clock = std::chrono::steady_clock;
    bool preparingProfiles_ = false;
    Clock::time_point loadingUntil_{};
    std::chrono::milliseconds rosterLifetime() const {
        // Keep slot identities across the loading pause. Speed synchronization
        // still checks the freshness of each game frame separately.
        return std::chrono::milliseconds(preparingProfiles_ || Clock::now() < loadingUntil_ ? 12000 : 2200);
    }
    struct Frame {
        std::uint64_t sender = 0;
        std::uint64_t recipient = 0;
        std::uint64_t sequence = 0;
        std::int64_t start = 0;
        Phase phase = waiting;
        std::int64_t sent = 0;
        std::int64_t offerEcho = 0;
        std::int64_t lead = 0;
        int target = 0;
        int base = 0;
        int normal = 0;
        int fastMap = 0;
        std::vector<std::uint64_t> order;
    };

    struct Peer {
        Endpoint endpoint{};
        Frame frame{};
        Clock::time_point updated{}, joined{};
        std::chrono::milliseconds delay{};
        std::int64_t delayStart = 0;
        ProfileExchange profiles;
        std::uint64_t careerSequence = 0;
        Clock::time_point received{};
        std::string career;
    };
    Peer* findPeer(std::uint64_t id);
    void receiveLan();
    void updateRoster();
    std::optional<Frame> groupFrame(Clock::time_point now);
    void broadcast(const std::string& data, std::uint64_t except = 0);
    static std::int64_t utcMilliseconds();
    static std::int64_t tickMilliseconds(Clock::time_point now);
    static std::optional<Frame> parseFrame(const std::string& data);
    std::optional<std::string> readPeerFile() const;
    bool writePeerFile(const std::string& bytes) const;
    void observeFrame(const std::string& data);
    std::optional<Frame> readPeer();
    void publish();
    void publishCareerFrame();
    void setPhase(Phase phase);
    void advance(LiveSession& session, const std::optional<Frame>& peer, Clock::time_point now);
    void begin(LiveSession& session, int scale);
    bool readyForChange(LiveSession& session, const Frame& peer) const;
    bool atPreviousRun(const Frame& peer) const;
    bool adoptOffer(LiveSession& session, const Frame& peer, Clock::time_point now);
    void withdraw(LiveSession& session);
    void arm(LiveSession& session, const Frame& peer);
    bool prepareMap(LiveSession& session, Clock::time_point now);
    void reset(LiveSession& session, const char* event);
    void event(LiveSession& session, const char* name) const;
    void updateView(const LiveState& local, const std::optional<Frame>& peer);
    void updateStepDeadline();

    ClockWatch watch_;
    LinkRole role_;
    MapCommand mapCommand_;
    ForegroundCheck foregroundCheck_;
    std::filesystem::path ownFile_;
    std::filesystem::path peerFile_;
    std::filesystem::path temporaryFile_;
    std::optional<Handle> slot_;
    std::optional<LanTransport> lan_;
    Frame own_;
    std::vector<Peer> peers_;
    std::vector<std::uint64_t> order_;
    std::shared_ptr<const PlayerProfile> localProfile_;
    Clock::time_point fullUntil_{};
    bool membershipChanged_ = false;
    std::uint64_t lastMapSender_ = 0;
    std::int64_t lastMapStart_ = 0;
    LinkView view_;
    std::optional<Frame> lastPeerFrame_;
    std::optional<Frame> previousRun_;
    Clock::time_point lastPeerUpdate_{};
    Clock::time_point lastSent_{};
    Clock::time_point deadline_{};
    Clock::time_point mapDeadline_{};
    Clock::time_point mapKeySent_{};
    Clock::time_point allowedSince_{};
    Clock::time_point stepAt_{};
    Clock::time_point lastStepAt_{};
    Clock::time_point stepExpires_{};
    Clock::time_point mapNoticeUntil_{};
    std::chrono::milliseconds estimatedPathDelay_{};
    bool appliedDuringTrial_ = false;
    bool dirty_ = true;
    bool writeFailed_ = false;
    bool mapStopPending_ = false;
    int queuedScale_ = 0;
    HostOptions hostOptions_{};
    std::string careerOutput_;
    std::uint64_t careerSendSequence_ = 0;
    Clock::time_point lastCareerSent_{};
};

} // namespace sh3
