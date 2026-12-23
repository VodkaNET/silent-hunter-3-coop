#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include "career_panel.h"
#include "game_overlay.h"
#include "lan_transport.h"
#include "live_link.h"
#include "panel_graphics.h"
#include "realism.h"
#include "imgui.h"

#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace sh3::ui {

std::filesystem::path configDirectory() {
    PWSTR documents = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) return {};
    auto directory = std::filesystem::path(documents) / L"SH3/data/cfg";
    CoTaskMemFree(documents);
    return directory;
}

std::filesystem::path selectFile(HWND owner, FileMode mode, const std::filesystem::path& initial) {
    wchar_t file[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    switch (mode) {
    case FileMode::careerSave: dialog.lpstrFilter = l10n::overlayCareerSaveFilter(); break;
    case FileMode::game: dialog.lpstrFilter = L"Silent Hunter III (sh3.exe)\0sh3.exe\0"; break;
    case FileMode::patrol: dialog.lpstrFilter = l10n::overlayCareerLogFilter(); break;
    case FileMode::results: dialog.lpstrFilter = l10n::overlayResultsFilter(); break;
    case FileMode::scoreImage: dialog.lpstrFilter = l10n::overlayScreenshotFilter(); break;
    }
    dialog.lpstrFile = file;
    dialog.nMaxFile = static_cast<DWORD>(std::size(file));
    dialog.lpstrInitialDir = initial.empty() ? nullptr : initial.c_str();
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    dialog.Flags |= OFN_FILEMUSTEXIST;
    if (GetOpenFileNameW(&dialog)) return file;
    if (CommDlgExtendedError()) throw std::runtime_error(l10n::textNotOpenFilePicker());
    return {};
}

} // namespace sh3::ui

namespace {

using sh3::ui::configDirectory;
using sh3::ui::FileMode;
using sh3::ui::selectFile;

std::filesystem::path processDirectory(DWORD pid) {
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t name[32768]{};
    DWORD size = static_cast<DWORD>(std::size(name));
    const auto found = QueryFullProcessImageNameW(process, 0, name, &size);
    CloseHandle(process);
    return found ? std::filesystem::path(name).parent_path() : std::filesystem::path{};
}

std::string dateDigits(std::string_view input) {
    std::string digits;
    for (const char c : input) {
        if (c >= '0' && c <= '9') digits += c;
        else if (c != '-' && c != ':' && c != ' ' && c != 'T') return {};
    }
    return digits;
}

std::string dateText(std::string_view compact) {
    if (compact.size() != 12) return {};
    return std::string(compact.substr(0, 4)) + "-" + std::string(compact.substr(4, 2)) + "-" +
           std::string(compact.substr(6, 2)) + " " + std::string(compact.substr(8, 2)) + ":" +
           std::string(compact.substr(10, 2));
}

void realismOptions(int& mask, const std::filesystem::path& file, bool compact = false) {
    constexpr int normal = (1 << 0) | (1 << 2) | (1 << 5) | (1 << 9) | (1 << 10);
    bool shared = mask >= 0;
    if (ImGui::Checkbox(l10n::textShareRealismSettings(), &shared)) {
        mask = shared ? sh3::realism::read(file).value_or(-1) : -1;
        if (shared && mask < 0) ImGui::OpenPopup("realismReadError");
    }
    bool failed = false;
    if (mask >= 0 && compact) {
        if (ImGui::SmallButton(l10n::textConfigureRealism())) ImGui::OpenPopup("realismOptions");
        ImGui::SetNextWindowSize({std::min(ImGui::GetFontSize()*43.f, ImGui::GetIO().DisplaySize.x-16),0});
    }
    if (mask >= 0 && (compact ? ImGui::BeginPopup("realismOptions") : ImGui::TreeNode(l10n::textConfigureRealism()))) {
        if (ImGui::SmallButton(l10n::textLoadCurrentSh3Settings())) {
            if (const auto current = sh3::realism::read(file)) mask = *current;
            else failed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(l10n::textEnableAll())) mask = (1 << sh3::realism::options.size()) - 1;
        ImGui::SameLine();
        if (ImGui::SmallButton(l10n::textDefault())) mask = normal;
        if (ImGui::BeginTable("realism", 2, ImGuiTableFlags_SizingStretchSame)) {
            for (size_t i = 0; i < sh3::realism::options.size(); ++i) {
                ImGui::TableNextColumn();
                const auto bit = 1 << i;
                bool checked = (mask & bit) != 0;
                if (ImGui::Checkbox(sh3::realism::options[i].label(), &checked)) mask ^= bit;
            }
            ImGui::EndTable();
        }
        if (compact) ImGui::EndPopup();
        else ImGui::TreePop();
    }
    if (failed) ImGui::OpenPopup("realismReadError");
    if (ImGui::BeginPopup("realismReadError")) {
        ImGui::TextUnformatted(l10n::textNotReadAll17CurrentOptions());
        ImGui::TextUnformatted(l10n::textSaveRealismSettingsSh3TryAgain());
        ImGui::EndPopup();
    }
}

} // namespace

CareerPanel::CareerPanel(std::filesystem::path directory, const sh3::LanSettings& room)
    : directory_(std::move(directory)), cfgPath_(configDirectory()), guest_(!room.host()), room_(room) {}

void CareerPanel::logPatrol(const std::string& line) const {
    if (nativeJournal_.empty()) return;
    using namespace std::chrono;
    std::ofstream out(nativeJournal_.parent_path() / "patrol.log", std::ios::app);
    out << duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()
        << ' ' << line.substr(0, line.find_first_of("\r\n")) << '\n';
}

std::string CareerPanel::captainLabel(size_t i) const {
    const auto& roster = !combat_ && !nativeReturn_ && !scoreImage_ ? roomRoster_ : departureRoster_;
    const auto name = i < roster.size() && roster[i].profile ? roster[i].profile->name :
                      !i ? hostName_ : i == 1 ? guestName_ : l10n::textGuest();
    return std::to_string(i + 1) + " · " + name;
}

void CareerPanel::freezeFleet() {
    preparedFleet_ = fleet_;
    preparedIds_.clear();
    for (const auto& member : roomRoster_) preparedIds_.push_back(member.id);
}

// Keep the host offer available during download. Only report group readiness
// once every guest acknowledges the current mission and revision.
void CareerPanel::readFleet() {
    fleet_.clear();
    const auto host = guest_ ? nativePeer_ : nativeExchange();
    if (!host || !nativeBoat_ || roomRoster_.size() < 2) {
        if (!guest_ && nativeEnabled_) nativePeer_.reset();
        return;
    }
    sh3::patrol::Fleet boats{host->boat};
    bool installed = true, armed = true, returned = true, scores = true;
    localSlot_ = 0;
    for (size_t i = 1; i < roomRoster_.size(); ++i) {
        const auto& captain = roomRoster_[i];
        if (captain.self) {
            localSlot_ = i;
            boats.push_back(*nativeBoat_);
            continue;
        }
        const auto& data = captain.career;
        const bool sent = data.rfind("M10 ", 0) == 0;
        const bool failed = data.rfind("F10 ", 0) == 0;
        const bool shared = sent || failed || data.rfind("C10 ", 0) == 0;
        if (!guest_ && (failed || data == "E10 " + host->id)) peerError_ = true;
        const auto reply = sh3::patrol::decode(std::string_view(data).substr(shared ? 4 : 0));
        if (!reply || reply->installed || sharing_ != shared || !sh3::patrol::samePatrol(*host, *reply)) {
            if (!guest_) nativePeer_.reset();
            return;
        }
        boats.push_back(reply->boat);
        installed = installed && sent;
        armed = armed && reply->armed;
        returned = returned && reply->returnDate == host->returnDate &&
            reply->progress.seconds == host->progress.seconds;
        scores = scores && reply->scores == host->scores;
    }
    if (guest_ && !localSlot_) return;
    fleet_ = std::move(boats);
    if (!guest_ && nativePeer_) {
        peerInstalled_ = installed;
        nativePeer_->armed = armed;
        if (!returned) nativePeer_->returnDate.clear();
        if (!returned || !scores) nativePeer_->scores.reset();
    }
}

void CareerPanel::armHost(sh3::patrol::Exchange request, bool automatic) {
    autoAttempted_ = true;
    request.installed = true;
    nativeStartup_.arm(nativePid_, cfgPath_, directory_.parent_path() / "logs", request, nativePeer_->boat, false, fleet_, 0, departurePacket_);
    freezeFleet();
    installedGuest_ = nativePeer_->boat;
    nativeStartup_.observePeer(nativePeer_);
    autoWaiting_ = automatic;
    readyNotice_ = false;
    nativeMessage_.clear();
}

void CareerPanel::updateLobby() {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (now < nextMapRead_) return;
    nextMapRead_ = now + milliseconds(300);
    const auto local = guest_ ? nativePeer_ : nativeExchange();
    const auto state = nativeStartup_.status().state;
    if (!nativePid_ || nativeReturn_ || !local || local->date.empty() || !local->installed ||
        (guest_ && missionRevision_ != local->revision)) {
        if (!nativeInMission_ || !nativePid_ || nativeReturn_) lobbyGrid_.clear();
        return;
    }
    const bool match = sh3::share::lobbyMatches(cfgPath_, departurePacket_);
    lobbyGrid_ = match ? local->grid : std::string{};
    if (match) verifiedLobby_ = true;
    // SH3 can keep the previous solo clock alive throughout the LAN lobby.
    // Only the exact installed scenario for this revision may trigger auto-arming.
    if (guest_ || state == sh3::patrol::State::applied) return;
    if (!match && autoWaiting_ && state == sh3::patrol::State::waiting) {
        nativeStartup_.cancel();
        autoAttempted_ = autoWaiting_ = false;
        nativeMessage_ = l10n::textMissionChangedWaitingPreparedLanPatrol();
    }
    if (!match || autoAttempted_ || !sharing_ || !peerInstalled_ || peerError_ || fleet_.empty() ||
        !nativePeer_ || !sh3::patrol::samePatrol(*local, *nativePeer_) || !local->returnDate.empty() ||
        state == sh3::patrol::State::waiting) return;
    try {
        armHost(*local, true);
    } catch (const std::exception& error) {
        nativeMessage_ = error.what();
        notify(l10n::overlayCheckBoatSetupPanel());
    }
}

namespace {
using sh3::career::Orders;
std::wstring progressText(const sh3::patrol::Exchange& offer) {
    const auto& p = offer.progress;
    const std::wstring name(offer.grid.begin(), offer.grid.end());
    if (p.seconds == sh3::career::patrolSeconds) return name + l10n::overlayBothObjectivesComplete();
    const bool finished = !offer.returnDate.empty();
    if (p.seconds < 0) return name + (finished ? l10n::overlayGridNotReached() :
        p.located ? l10n::overlayReachGrid024H() : l10n::overlayWaitingHostPosition024H());
    wchar_t line[120]{};
    swprintf_s(line, l10n::overlayPatrolTimer(), name.c_str(),
        p.seconds/3600, p.seconds/60%60, p.seconds%60,
        finished ? l10n::overlayIncomplete() : !p.located ? l10n::overlayNoPosition() : p.inside ? l10n::overlayGrid() : l10n::overlayPaused());
    return line;
}
}

// Diagnostics only. A partial watch must never become a return receipt or
// silently carry credit into a restarted match.
void CareerPanel::checkpoint(const sh3::LiveState& live) {
    using namespace std::chrono;
    if (nativeReturn_ || nativeJournal_.empty() || !live.pid || live.pid != departurePid_ ||
        !nativeInMission_) return;
    const auto offer = guest_ ? nativePeer_ : nativeExchange();
    if (!offer || offer->orders != Orders::patrol || !offer->returnDate.empty() ||
        !nativeStartup_.appliedFor(*offer) || nativeDate_ < offer->date) return;
    const auto& p = offer->progress;
    const auto now = steady_clock::now();
    const bool milestone = (p.seconds < 0) != (checkpointProgress_.seconds < 0) ||
        (p.seconds == sh3::career::patrolSeconds) != (checkpointProgress_.seconds == sh3::career::patrolSeconds) ||
        (p.located && p.inside != checkpointProgress_.inside);
    if (!milestone && (now < nextCheckpoint_ || (checkpointClock_ == live.missionTime &&
        p.seconds == checkpointProgress_.seconds && p.located == checkpointProgress_.located))) return;
    nextCheckpoint_ = now + seconds(5);
    checkpointClock_ = live.missionTime;
    checkpointProgress_ = p;
    const auto file = nativeJournal_.parent_path() / "patrol.partial";
    const auto temp = nativeJournal_.parent_path() / "patrol.partial.tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << "[InProgress]\nSession=" << offer->id << "\nRevision=" << offer->revision
        << "\nPatrolArea=" << offer->grid << "\nLocalGMT=" << live.missionTime
        << "\nSeconds=" << std::max(0,p.seconds) << "\nReached=" << (p.seconds >= 0)
        << "\nComplete=" << (p.seconds == sh3::career::patrolSeconds)
        << "\nLocated=" << p.located << "\nInside=" << p.inside << '\n';
    if (live.scale) out << "AppliedScale=" << live.scale->appliedScale << '\n';
    out.close();
    if (!out || !MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        logPatrol("checkpoint_failed");
}

void CareerPanel::updateWatch(const sh3::LiveState& live, sh3::patrol::State state) {
    using namespace std::chrono;
    if (nativeReturn_ || state != sh3::patrol::State::applied) return;
    if (guest_) {
        if (!nativePeer_ || !nativeStartup_.appliedFor(*nativePeer_) || !nativePeer_->returnDate.empty() ||
            nativePeer_->orders != Orders::patrol) return;
        // Only the host measures position. Mirror milestones once per patrol.
        const auto seconds = nativePeer_->progress.seconds;
        if (seconds > watch_.progress.seconds) {
            if (seconds == sh3::career::patrolSeconds) notify(l10n::overlayPatrolComplete24Hours());
            else if (watch_.progress.seconds < 0) notify(l10n::overlayGridReachedPatrolStarted());
            watch_.progress = nativePeer_->progress;
        }
        return;
    }
    if (!nativeMission_) return;
    const auto& m = *nativeMission_;
    const auto area = sh3::career::station(m.grid);
    if (!area || watch_.progress.seconds == area->seconds) return;
    const auto now = sh3::patrol::gmtSeconds(live.missionTime);
    if (!now || !live.pid) {
        watch_.sample(*area, 0, {});
        return;
    }
    if (!searchStarted_) {
        // Ignore an old career clock that survived entry into the lobby.
        const auto& d = m.date;
        const auto start = sh3::patrol::gmtSeconds(d.substr(0,4) + "-" + d.substr(4,2) + "-" +
            d.substr(6,2) + "T" + d.substr(8,2) + ":" + d.substr(10,2) + ":00Z");
        if (!start || now < start || now - start > 300) return;
        searchStarted_ = true;
        logPatrol("orders grid=" + m.grid + " duration=" + std::to_string(area->seconds) +
                  " centre=" + std::to_string(area->x) + "," + std::to_string(area->y));
        locating_ = std::async(std::launch::async, [pid = live.pid, start = sh3::patrol::Position{m.longitude, m.latitude}] {
            return std::make_unique<sh3::patrol::HostTrack>(pid, start);
        });
    }
    if (locating_.valid() && locating_.wait_for(0ms) == std::future_status::ready) {
        try {
            track_ = locating_.get();
            logPatrol("position spawn_candidates=" + std::to_string(track_->count()));
        } catch (const std::exception& e) { logPatrol(std::string("position unavailable ") + e.what()); }
    }
    if (!track_ || now == lastSample_) return;
    lastSample_ = now;
    const auto before = watch_.progress;
    const auto point = track_->sample(now);
    const auto event = watch_.sample(*area, now, point);
    const auto& p = watch_.progress;
    // Sample the outbound track sparingly, so a failed approach can be
    // diagnosed without relying on the player to take timed screenshots.
    const bool transit = (!point || p.seconds < 0) && (!lastTransitLog_ || now - lastTransitLog_ >= 1800);
    if (transit) lastTransitLog_ = now;
    if (transit || p.inside != before.inside || p.located != before.located || p.seconds/600 != before.seconds/600 ||
        p.seconds == area->seconds || (p.seconds < 0 && before.seconds >= 0)) {
        logPatrol("station gmt=" + live.missionTime + " grid=" + m.grid +
                  (point ? " x=" + std::to_string(point->x) + " y=" + std::to_string(point->y) : " no_fix") +
                  " status=" + track_->status() + " plausible=" + std::to_string(track_->plausible()) +
                  " sources=" + std::to_string(track_->count()) +
                  " inside=" + std::to_string(p.inside) + " seconds=" + std::to_string(p.seconds));
    }
    if (event == sh3::patrol::StationEvent::completed) notify(l10n::overlayPatrolComplete24Hours());
    else if (event == sh3::patrol::StationEvent::entered) notify(l10n::overlayEnteredGridTimerRunning());
    else if (event == sh3::patrol::StationEvent::exited) notify(l10n::overlayLeftGridTimerPaused());
}

void CareerPanel::update(const sh3::LiveState& live, const std::string& received, const sh3::Roster& room) {
    roomRoster_ = room;
    nativePid_ = live.pid;
    nativeDate_ = live.missionTime.size() >= 16
        ? dateDigits(std::string_view(live.missionTime).substr(0, 16)) : std::string{};
    nativeInMission_ = sh3::career::validDate(nativeDate_);
    if (live.pid && live.pid != lastPid_) {
        lastPid_ = live.pid;
        if (gamePath_.empty()) gamePath_ = processDirectory(live.pid);
    }
    const bool offered = received.rfind("C10 ", 0) == 0;
    peerInstalled_ = received.rfind("M10 ", 0) == 0;
    nativePeer_ = sh3::patrol::decode(std::string_view(received).substr(offered || peerInstalled_ ? 4 : 0));
    peerError_ = false;
    if (publisher_) {
        std::vector<std::uint32_t> addresses;
        for (const auto& captain : room) if (!captain.self && captain.address) addresses.push_back(captain.address);
        publisher_->setPeers(std::move(addresses));
    }
    readFleet();
    if (guest_) updateShare(offered && nativePeer_ && !nativePeer_->date.empty());

    auto nativeState = nativeStartup_.status();
    const bool changed = preparedIds_.size() != room.size() ||
        !std::equal(preparedIds_.begin(), preparedIds_.end(), room.begin(),
                    [](auto id, const auto& member){ return id == member.id; }) ||
        (!fleet_.empty() && preparedFleet_ != fleet_);
    if (!guest_ && nativeReturn_ && changed && nativePeer_) {
        // A reduced room cannot acknowledge a receipt on behalf of departed captains.
        nativePeer_->scores.reset();
        nativePeer_->returnDate.clear();
    }
    if (!guest_ && installedGuest_ && changed && !nativeReturn_ &&
        nativeState.state != sh3::patrol::State::applied) {
        installedGuest_.reset();
        nativeNeedsNewRevision_ = nativeMission_.has_value();
        if (sharing_ && nativeNeedsNewRevision_) {
            nativeMessage_ = l10n::textRecreateMission();
            notify(l10n::overlayRecreateMission());
        }
    }
    if (nativeState.state == sh3::patrol::State::applied &&
        (changed || fleet_.empty() || nativeReturn_ || (nativePeer_ && !nativePeer_->returnDate.empty())))
        nativeStartup_.observePeer(std::nullopt);
    else nativeStartup_.observePeer(nativePeer_);
    if (nativeState.state == sh3::patrol::State::waiting &&
        (changed || fleet_.empty() || !nativePeer_ || (guest_ ? !nativePeer_->armed || !nativePeer_->installed || !nativeStartup_.armedFor(*nativePeer_)
                                 : !installedGuest_))) {
        logPatrol(changed ? "cancel roster_or_equipment_changed" : fleet_.empty() ? "cancel incomplete_fleet" :
                  !nativePeer_ ? "cancel missing_peer" : "cancel mission_not_armed");
        nativeStartup_.cancel();
        nativeState = nativeStartup_.status();
        nativeMessage_ = l10n::textProfileSetupStoppedHostCanRestart();
    }
    updateLobby();
    nativeState = nativeStartup_.status();
    if (guest_) {
        try {
            const bool waitingForFiles = sharing_ && (guestEditing() || !nativePeer_ || seedId_ != nativePeer_->id ||
                missionRevision_ != nativePeer_->revision);
            const auto pid = (nativeInMission_ && !sharing_) || waitingForFiles || fleet_.empty() ? 0 : nativePid_;
            if (nativeStartup_.followHost(pid, cfgPath_, directory_.parent_path() / "logs", nativePeer_, nativeBoat_, fleet_, localSlot_, departurePacket_)) {
                freezeFleet();
                nativeState = nativeStartup_.status();
                nativeMessage_.clear();
            }
        } catch (const std::exception& error) {
            nativeMessage_ = error.what();
        }
    }
    if (nativeState.state == sh3::patrol::State::waiting ||
        (!lobbyGrid_.empty() && nativeState.state != sh3::patrol::State::applied))
        nativeInMission_ = false;
    if (nativeState.state == sh3::patrol::State::waiting && nativeStartup_.peerReady() && !readyNotice_) {
        logPatrol("profiles_ready clock=" + nativeDate_);
        readyNotice_ = true;
    }
    if (nativeState.state != sh3::patrol::State::waiting) readyNotice_ = false;
    if (nativeState.journal != nativeJournal_) {
        camera_.reset();
        cameraStarted_=cameraPending_=false;
        cameraStart_={};
        combat_.reset();
        combatStarted_ = finishError_ = false;
        fleetLog_ = {};
        returnClock_.clear();
        nativeJournal_ = nativeState.journal;
        departurePid_ = nativePid_;
        lostBoats_ = 0;
        nextCheckpoint_ = {};
        checkpointClock_.clear();
        checkpointProgress_ = {};
        departureRoster_ = roomRoster_;
        if (!live.journal.empty()) logPatrol("session_csv=" + live.journal.filename().string());
        logPatrol(std::string("preparation=") + (guest_ ? "follow_host" : autoWaiting_ ? "auto" : "manual") +
                  " lobby_grid=" + lobbyGrid_);
        for (size_t i = 0; i < departureRoster_.size(); ++i) {
            auto& captain = departureRoster_[i];
            captain.career.clear();
            logPatrol("slot=" + std::to_string(i + 1) + (captain.self ? " local " : " remote ") +
                      (captain.profile ? captain.profile->name : "?") +
                      (i < preparedFleet_.size() ? " " + preparedFleet_[i].name + " " + preparedFleet_[i].type : ""));
        }
        watch_ = {};
        track_.reset();
        locating_ = {};
        searchStarted_ = false;
        lastSample_ = lastTransitLog_ = 0;
        lastNativeClock_.clear();
        lastPatrolDate_.clear();
        scoreDate_.clear();
        previewUntil_ = {};
        nativeReturn_.reset();
        scoreImage_.reset();
        scoreRows_.clear();
        nextReturnWrite_ = {};
        scoresAcknowledged_ = false;
        lastAutoError_.clear();
        if (!nativeJournal_.empty() && !departurePacket_.empty()) {
            const auto host = guest_ ? nativePeer_ : nativeExchange();
            const auto& guestBoat = guest_ ? nativeBoat_ : installedGuest_;
            if (host && guestBoat && !host->date.empty()) {
                try {
                    sh3::share::archiveDeparture(departurePacket_, nativeJournal_.parent_path(), *host, *guestBoat, preparedFleet_);
                    logPatrol("departure_archived");
                } catch (const std::exception& error) {
                    logPatrol(std::string("departure_archive_failed ") + error.what());
                }
            }
        }
    }
    const bool sailing = nativePid_ && nativePid_ == departurePid_ && !nativeJournal_.empty() &&
                         nativeState.state == sh3::patrol::State::applied && !nativeReturn_;
    updateCamera(sailing,nativeState,live);
    if (sailing && nativeInMission_ && !combatStarted_) {
        const auto local = guest_ ? nativePeer_ : nativeExchange();
        if (local && local->orders == Orders::patrol && nativeDate_ >= local->date &&
            nativeStartup_.appliedFor(*local)) {
            combatStarted_ = true;
            try {
                for (size_t i = 0; i < departureRoster_.size(); ++i) {
                    if (!departureRoster_[i].self) continue;
                    combatSlot_=i;
                    fleetLog_.start(departureRoster_.size());
                    combat_ = std::make_unique<sh3::combat::Watch>(gamePath_, cfgPath_, seedRoot_,
                        nativeJournal_.parent_path(), nativePid_, *local, int(i)+1);
                    break;
                }
            } catch (const std::exception&) { logPatrol("combat_watch_unavailable"); }
        }
    }
    if (combat_) {
        if (!sailing || nativeDate_.rfind("1900", 0) == 0) combat_->finish();
        else if (nativeInMission_) combat_->clock(nativeDate_);
    }
    if (nativePid_ == departurePid_) {
        updateWatch(live, nativeState.state);
        if (nativeState.state == sh3::patrol::State::applied) checkpoint(live);
    }
    if (!guest_ && !scoresAcknowledged_ && nativeReturn_ && nativeReturn_->scores && nativePeer_ &&
        sh3::patrol::samePatrol(*nativeReturn_, *nativePeer_) && nativePeer_->scores == nativeReturn_->scores &&
        nativePeer_->returnDate == nativeReturn_->returnDate) {
        logPatrol("scores_acknowledged");
        scoresAcknowledged_ = true;
    }
    if (guest_ && nativePeer_ && !nativePeer_->returnDate.empty() &&
        (!nativeReturn_ || (nativePeer_->scores && !nativeReturn_->scores)) &&
        (!nativePeer_->scores || nativePeer_->scores->size() == departureRoster_.size()) &&
        nativeStartup_.appliedFor(*nativePeer_) && std::chrono::steady_clock::now() >= nextReturnWrite_) {
        try {
            if (nativePeer_->scores) sh3::patrol::recordScores(nativeJournal_.parent_path(), *nativePeer_);
            else sh3::patrol::recordReturn(nativeJournal_.parent_path(), *nativePeer_);
            nativeReturn_ = *nativePeer_;
            logPatrol(nativePeer_->scores ? "scores_received" : "return_date_received");
            nativeMessage_.clear();
        } catch (const std::exception& error) {
            nativeMessage_ = error.what();
            nextReturnWrite_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
    }
    if (nativeState.state == sh3::patrol::State::applied && nativeInMission_ &&
        live.missionTime != lastNativeClock_) {
        if (!lastNativeClock_.empty()) nativeStartup_.missionRunning();
        SYSTEMTIME utc{};
        GetSystemTime(&utc);
        char time[24]{};
        std::snprintf(time, sizeof(time), "%02u:%02u:%02u.%03uZ",
                      utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds);
        std::ofstream out(nativeState.journal, std::ios::app);
        out << time << " mission_time=" << live.missionTime << '\n';
        lastNativeClock_ = live.missionTime;
    }
    // A previous solo clock can remain visible until the LAN loading screen.
    // Only treat an explicit menu clock after play, or a confirmed return, as the end.
    if (nativeState.state == sh3::patrol::State::applied) {
        if (nativeReturn_ || (guest_ && nativePeer_ && !nativePeer_->returnDate.empty() &&
                             nativeStartup_.appliedFor(*nativePeer_)))
            nativeStartup_.endRealism();
        else if (nativeDate_.rfind("1900", 0) == 0)
            nativeStartup_.menuDetected();
    }
    if (!guest_) updateScores();
    updateCombat();
}

std::string CareerPanel::outgoing() const {
    if (guest_ && sharing_ && nativePeer_ && !transferError_.empty() && seedId_ != nativePeer_->id)
        return "E10 " + nativePeer_->id;
    auto native = nativeExchange();
    if (!native) return {};
    if (combat_ && fleetLog_.scores().journal && native->returnDate.empty() && nativeStartup_.appliedFor(*native))
        native->combatFrame=guest_ ? combat_->report(fleetLog_.ack(combatSlot_)) : fleetLog_.board();
    auto frame = sh3::patrol::encode(*native);
    if (!sharing_ || frame.empty()) return frame;
    if (guest_ && seedId_ != native->id) return {};
    if (guest_ && !transferError_.empty()) return "F10 " + frame;
    if (guest_ && guestEditing()) return "B10 " + native->id;
    return (guest_ && missionRevision_ == native->revision ? "M10 " : "C10 ") + frame;
}

std::optional<sh3::patrol::Exchange> CareerPanel::nativeExchange() const {
    if (!nativeBoat_) return {};
    if (guest_) {
        if (!nativePeer_) return {};
        auto local = *nativePeer_;
        local.installed = false;
        local.armed = nativeStartup_.armedFor(local);
        local.boat = *nativeBoat_;
        local.returnDate.clear();
        local.combatFrame.clear();
        local.scores.reset();
        if (nativeReturn_ && sh3::patrol::samePatrol(local, *nativeReturn_)) {
            local.returnDate = nativeReturn_->returnDate;
            local.progress = nativeReturn_->progress;
            local.scores = nativeReturn_->scores;
        }
        return local;
    }
    if (!nativeEnabled_) return {};
    sh3::patrol::Exchange local;
    if (nativeMission_) {
        const auto& m = *nativeMission_;
        local = {m.id, m.revision, m.date, m.grid, installedGuest_.has_value(), false, *nativeBoat_};
    } else {
        local = {multiplayerId_, 1, {}, {}, installedGuest_.has_value(), false, *nativeBoat_};
    }
    if (nativeMission_) {
        local.orders = Orders::patrol;
        local.equipmentMode = equipmentMode_;
        local.progress = watch_.progress;
    }
    local.realism = lanRealism_;
    local.armed = nativeStartup_.armedFor(local) && preparedIds_.size() == roomRoster_.size() &&
        std::equal(preparedIds_.begin(), preparedIds_.end(), roomRoster_.begin(),
                   [](auto id, const auto& member){ return id == member.id; });
    if (nativeReturn_ && sh3::patrol::samePatrol(local, *nativeReturn_)) {
        local.returnDate = nativeReturn_->returnDate;
        local.progress = nativeReturn_->progress;
        local.scores = nativeReturn_->scores;
    }
    return local;
}

void CareerPanel::selectNativeMode(bool career) {
    resetShare();
    nativeEnabled_ = false;
    if (career) {
        const auto id = sh3::newRoomCode();
        if (port_) {
            if (port_->after) throw std::runtime_error(l10n::textSelectPreMissionSaveLoadOrders());
            nativeMission_ = port_->mission;
            nativeMission_->id = id;
        } else nativeMission_ = sh3::career::importSave(nativeSource_, id);
        if (!sh3::career::station(nativeMission_->grid))
            throw std::runtime_error(l10n::textUnknownPatrolGrid() + nativeMission_->grid +
                                     l10n::textCheckOrdersHostSave());
    } else {
        nativeMission_.reset();
        multiplayerId_ = sh3::newRoomCode();
    }
    nativeEnabled_ = true;
    watch_ = {};
    combat_.reset();
    fleetLog_ = {};
    combatStarted_ = finishError_ = false;
    returnClock_.clear();
    departureRoster_.clear();
    nativeReturn_.reset();
    scoreImage_.reset();
    scoreRows_.clear();
    installedGuest_.reset();
    nativeNeedsNewRevision_ = false;
    nativeMessage_.clear();
}

void CareerPanel::loadBoat(const std::filesystem::path& source) {
    auto boat = sh3::patrol::readBoat(source);
    const sh3::patrol::Exchange sample{"123456789ABC", 1, "193909011040", "AL36", false, false, boat};
    const auto payload = sh3::patrol::encode(sample);
    if (payload.empty() || payload.size() > 640) {
        throw std::runtime_error(l10n::textLoadoutTooLargeShareOverLan());
    }
    auto loadout = sh3::career::readSavedLoadout(source);
    nativeBoat_ = std::move(boat);
    nativeLoadout_ = std::move(loadout);
    nativeSource_ = source;
    port_.reset();
}

void CareerPanel::resetShare() {
    publisher_.reset();
    sharing_ = false;
    autoAttempted_ = autoWaiting_ = guestChoosing_ = verifiedLobby_ = false;
    lobbyGrid_.clear();
    guestSaves_ = {};
    saveError_.clear();
    peerError_ = false;
    seedId_.clear();
    seedRoot_.clear();
    missionRevision_ = 0;
    transferNotice_.clear();
    shareText_.clear();
    transferError_.clear();
    pendingPacket_.clear();
    departurePacket_.clear();
    retryAt_ = {};
}

void CareerPanel::startSharing() {
    selectNativeMode(true);
    try {
        publisher_ = std::make_unique<sh3::share::Publisher>(
            room_, nativeMission_->id, port_ ? sh3::share::packCareer(port_->root, port_->index)
                                             : sh3::share::packCareer(nativeSource_));
        sharing_ = true;
        seedRoot_ = port_ ? port_->root : nativeSource_.parent_path().parent_path();
    } catch (...) {
        nativeEnabled_ = false;
        throw;
    }
}

void CareerPanel::prepareMission() {
    auto prepared = *nativeMission_;
    autoAttempted_ = autoWaiting_ = verifiedLobby_ = false;
    lobbyGrid_.clear();
    if (nativeNeedsNewRevision_) ++prepared.revision;
    auto second = prepared;
    second.boat = nativePeer_->boat.name;
    second.boatClass = nativePeer_->boat.type;
    std::vector<sh3::career::Manifest> additional;
    for (size_t i = 2; i < fleet_.size(); ++i) {
        auto extra = prepared;
        extra.boat = fleet_[i].name;
        extra.boatClass = fleet_[i].type;
        additional.push_back(std::move(extra));
    }
    sh3::career::installMission(prepared, gamePath_, german_ ? "German" : "English", second,
                                port_ ? port_->patrolFolder() : nativeSource_, additional);
    freezeFleet();
    departurePacket_ = sh3::share::packMission(gamePath_, prepared, german_);
    if (publisher_) publisher_->setMission(prepared.revision, departurePacket_);
    nativeMission_ = std::move(prepared);
    nativeNeedsNewRevision_ = false;
    installedGuest_ = nativePeer_->boat;
    nativeMessage_ = sharing_ ? "" : l10n::textMissionInstalledHostSh3LanLobby();
}

void CareerPanel::acceptGuestBoat(bool changed) {
    guestChoosing_ = false;
    saveError_.clear();
    transferError_.clear();
    nativeMessage_.clear();
    if (changed) {
        missionRevision_ = 0;
        // Allow the host to withdraw a mission built for the previous loadout.
        if (nativePeer_ && nativePeer_->installed) {
            retryAt_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            pendingPacket_.clear();
            transferNotice_.clear();
        }
    }
}

void CareerPanel::updateShare(bool offered) {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (!offered) {
        if (nativePeer_ && sharing_) resetShare();
        transferNotice_.clear();
        return;
    }
    const auto& host = *nativePeer_;
    if (!sharing_ || (!seedId_.empty() && seedId_ != host.id)) {
        resetShare();
        sharing_ = true;
        nativeBoat_.reset();
        nativeSource_.clear();
        nativeReturn_.reset();
        port_.reset();
        nativeLoadout_ = {};
    }
    const int revision = seedId_ == host.id && host.installed ? host.revision : 0;
    const bool needSeed = seedId_ != host.id;
    if (transferId_ != host.id || transferRevision_ != revision) {
        retryAt_ = {};
        transferError_.clear();
    }
    const bool needMission = revision && revision != missionRevision_;
    bool installing = false;
    try {
        if (download_.valid()) {
            if (download_.wait_for(seconds(0)) != std::future_status::ready) return;
            pendingPacket_ = download_.get();
            if (transferId_ != host.id || transferRevision_ != revision) pendingPacket_.clear();
            else {
                transferNotice_ = revision ? l10n::overlayInstallingMission() : l10n::overlayInstallingCareer();
                return;
            }
        }
        // Watch only the installed guest copy. A stale solo clock can remain
        // visible in the menu, so use the shared launch state to freeze edits.
        if (!needSeed && !host.armed && host.returnDate.empty() && !nativeReturn_ &&
            !nativeStartup_.appliedFor(host) && !preparing()) {
            try {
                auto update = guestSaves_.poll(seedRoot_, gamePath_, guestChoosing_, now);
                if (update) {
                    const bool changed = !nativeBoat_ || !(*nativeBoat_ == update->boat);
                    nativeBoat_ = std::move(update->boat);
                    nativeSource_ = std::move(update->source);
                    nativeLoadout_ = std::move(update->loadout);
                    port_ = std::move(update->port);
                    acceptGuestBoat(changed);
                    shareText_ = l10n::textNewBoatProfileSentHost();
                    notify(l10n::overlayBoatUpdatedProfileSent());
                    return;
                }
                if (!guestSaves_.pending()) saveError_.clear();
            } catch (const std::exception& e) {
                if (saveError_.empty()) notify(l10n::overlayRetrySave());
                saveError_ = e.what();
            }
            if (guestEditing()) return;
        }
        if (needMission && fleet_.empty()) {
            shareText_ = l10n::textWaitingOtherBoatProfiles();
            return;
        }
        if (!pendingPacket_.empty()) {
            auto packet = std::move(pendingPacket_);
            pendingPacket_.clear();
            if (transferId_ != host.id || transferRevision_ != revision) return;
            transferNotice_.clear();
            installing = true;
            if (needSeed) {
                int portIndex = -1;
                const auto save = sh3::share::installCareer(packet, cfgPath_, host, gamePath_, &portIndex);
                if (std::filesystem::is_directory(save)) {
                    // An existing local copy can have a different patrol history.
                    // Never infer the guest's choice from the host's index.
                    seedRoot_ = save;
                    nativeBoat_ = host.boat;
                    guestChoosing_ = true;
                } else {
                    loadBoat(save);
                    seedRoot_ = save.parent_path().parent_path();
                    guestChoosing_ = *nativeBoat_ == host.boat;
                }
                guestSaves_.start(seedRoot_, gamePath_);
                seedId_ = host.id;
                shareText_ = guestChoosing_ ? l10n::textCareerAvailableSelectBoat() :
                                              l10n::textSavedBoatSentHost();
                notify(l10n::overlayCareerAvailable() + seedRoot_.filename().wstring());
            } else if (needMission && nativeBoat_) {
                sh3::share::installMission(packet, gamePath_, host, *nativeBoat_, fleet_);
                verifiedLobby_ = false;
                lobbyGrid_.clear();
                departurePacket_ = std::move(packet);
                missionRevision_ = revision;
                shareText_ = l10n::textMissionInstalledJoinSh3LanLobby();
                notify(l10n::overlayMissionInstalledOpenLan());
            }
            transferError_.clear();
            return;
        }
        if (now < retryAt_) return;
        if ((needMission || needSeed) && gamePath_.empty()) {
            shareText_ = l10n::textStartSh3CheckLoadoutInstallMission();
            return;
        }
        if (needSeed && (cfgPath_.empty() || !std::filesystem::is_directory(cfgPath_))) {
            shareText_ = l10n::textStartSh3OnceCreateItsDocuments();
            return;
        }
        if (needSeed || needMission) {
            transferId_ = host.id;
            transferRevision_ = revision;
            transferNotice_ = revision ? l10n::overlayReceivingMission() : l10n::overlayLoadingCareer();
            receivedPercent_ = 0;
            download_ = std::async(std::launch::async, [room = room_, id = host.id, revision, this] {
                return sh3::share::fetch(room, id, revision, receivedPercent_);
            });
            return;
        }
    } catch (const std::exception& error) {
        transferNotice_.clear();
        transferError_ = error.what();
        // Retrying a conflicting local save would re-download the entire archive indefinitely.
        retryAt_ = installing && needSeed ? steady_clock::time_point::max() : now + seconds(6);
        notify(l10n::overlayTransferFailedSeeCareer());
    }
}

void CareerPanel::drawTransfer() {
    if (!guest_ || !sharing_ || nativeReturn_) return;
    if (!saveError_.empty()) {
        ImGui::TextWrapped("%s %s", l10n::textRetrySave(), l10n::display(saveError_).c_str());
    } else if (guestSaves_.pending()) {
        ImGui::TextWrapped("%s", l10n::textWaitingSave());
    } else if (!transferNotice_.empty()) {
        const auto status = sh3::patrol::scoreCaptainLabel(l10n::display(transferNotice_));
        ImGui::TextUnformatted(status.c_str());
        if (download_.valid()) ImGui::ProgressBar(receivedPercent_.load() / 100.f);
    } else if (!shareText_.empty() && (!nativeBoat_ || gamePath_.empty())) ImGui::TextWrapped("%s", l10n::display(shareText_).c_str());
    if (!transferError_.empty()) ImGui::TextWrapped("%s", l10n::display(transferError_).c_str());
}

void CareerPanel::playerNames(std::string host, std::string guest) {
    hostName_ = std::move(host);
    guestName_ = std::move(guest);
}

bool CareerPanel::drawPreview(const PanelGraphics& graphics, const sh3::patrol::Boat& boat, size_t index, bool compact) {
    if (gamePath_ != previewGame_) {
        previewGame_ = gamePath_;
        previews_ = {};
        atlasLoaded_ = false;
    }
    auto& cache = previews_.at(index);
    const bool changed = cache.type != boat.type;
    if (changed) {
        cache.type = boat.type;
        cache.specs = sh3::career::boatSpecs(gamePath_, boat.type);
        cache.hull = {};
        if (graphics.device() && !cache.specs.preview.empty()) cache.hull.loadTga(graphics, cache.specs.preview);
    }
    if (changed || cache.equipment != boat.equipment) {
        cache.equipment = boat.equipment;
        cache.layers.clear();
        if (cache.hull.id()) {
            cache.layers = sh3::career::boatLayers(gamePath_, boat.type, boat.equipment);
            if (!cache.layers.empty() && !atlasLoaded_) {
                const auto atlas = gamePath_ / "data/Menu/Data/Damage";
                towerImage_.loadTga(graphics, atlas / "Coning.tga");
                gunImage_.loadTga(graphics, atlas / "Guns.tga");
                atlasLoaded_ = true;
            }
        }
    }
    if (cache.hull.id()) {
        const float available = ImGui::GetContentRegionAvail().x;
        const float width = compact ? std::min(available, ImGui::GetFontSize()*23.f) : available;
        if (width < 1.f) return false;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX()+(available-width)*.5f);
        // The barracks layout uses a 1024-wide hull, with its bottom-origin reference at 605.
        const float unit = width / 1024.f;
        const float top = !compact && cache.layers.empty() ? 8.f : 74.f;
        const float height = (top + 140.f) * unit;
        const auto start = ImGui::GetCursorScreenPos();
        auto& draw = *ImGui::GetWindowDrawList();
        const auto point = [&](float x, float y) {
            return ImVec2{start.x + x * unit, start.y + (top + y) * unit};
        };
        draw.AddRectFilled(start, {start.x+width,start.y+height}, IM_COL32(29,43,47,255), 6.f);
        draw.AddImage(cache.hull.id(), point(0,0), point(1024,128));
        for (const auto& layer : cache.layers) {
            const auto image = layer.tower ? towerImage_.id() : gunImage_.id();
            if (!image) continue;
            const auto& pos = layer.position;
            const auto& uv = layer.crop;
            draw.AddImage(image, point(pos[0],605-pos[1]), point(pos[0]+pos[2],605-pos[1]+pos[3]),
                          {uv[0],uv[1]}, {uv[0]+uv[2],uv[1]+uv[3]});
        }
        ImGui::Dummy({width,height});
        return true;
    }
    return false;
}

void CareerPanel::drawBoat(const PanelGraphics& graphics) {
    const auto& boat = *nativeBoat_;
    constexpr ImVec4 accent{.42f, .81f, .77f, 1};
    ImGui::BeginChild("boatSummary", {0,0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::TextColored(accent, l10n::textBoatType(), boat.name.c_str(), boat.type.c_str() + 6);
    ImGui::SameLine();
    ImGui::TextDisabled("·  %s", nativeSource_.filename().u8string().c_str());
    if (!drawPreview(graphics, boat, 0, false) && gamePath_.empty())
        ImGui::TextDisabled(l10n::textStartSh3SeeBoatPreviewSpecifications());
    const auto& specs = previews_[0].specs;
    const auto field = [](const char* title, const std::string& value) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", title);
        ImGui::TextWrapped("%s", value.empty() ? "—" : value.c_str());
    };
    const auto units = [](const std::string& value, const char* suffix) {
        return value.empty() ? std::string{} : value + suffix;
    };
    if (ImGui::BeginTable("boatStats", 4, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX)) {
        field(l10n::textLength(), units(specs.length, l10n::textMetres()));
        field(l10n::textBeam(), units(specs.width, l10n::textMetres()));
        field(l10n::textSurfaced(), units(specs.surface, l10n::textKnots()));
        field(l10n::textSubmerged(), units(specs.submerged, l10n::textKnots()));
        field(l10n::textMaxDepth(), units(specs.depth, l10n::textMetres()));
        field(l10n::textPeriscopeDepth(), units(specs.periscope, l10n::textMetres()));
        field(l10n::textSavedTorpedoes(), nativeLoadout_.torpedoes ? std::to_string(*nativeLoadout_.torpedoes) : "");
        field(l10n::textSavedCrew(), nativeLoadout_.crew ? std::to_string(nativeLoadout_.crew->aboard) : "");
        ImGui::EndTable();
    }
    if (ImGui::TreeNode(l10n::textSavedLoadout())) {
        drawBoatDetails(boat, false);
        ImGui::TextWrapped(l10n::textSh3SuppliesTorpedoesCrewLanGames());
        ImGui::TreePop();
    }
    ImGui::EndChild();
}

void CareerPanel::drawBoatDetails(const sh3::patrol::Boat& boat, bool own) {
    const auto field = [](const char* title, const std::string& value) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", title);
        ImGui::TextWrapped("%s", value.empty() ? "—" : value.c_str());
    };
    const auto gear = [&](std::initializer_list<size_t> indices) {
        std::string result;
        for (auto index : indices) {
            auto name = boat.equipment[index];
            if (name.empty() || name == "NULL") continue;
            name = name.substr(name.find_last_of('/') + 1);
            if (name.size() >= 5 && name.compare(name.size()-5, 5, "_High") == 0) name.resize(name.size()-5);
            std::replace(name.begin(), name.end(), '_', ' ');
            if (!result.empty()) result += "  /  ";
            result += name;
        }
        return result;
    };
    if (ImGui::BeginTable("equipment", 3, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX)) {
        field(l10n::textConningTower(), gear({0}));
        field(l10n::textDeckGun(), gear({1}));
        field(l10n::textAaGuns(), gear({2,3,4,5,6}));
        field(l10n::textHydrophones(), gear({11,12,13}));
        field(l10n::textRadar(), gear({14}));
        field(l10n::textRadarDetector(), gear({15}));
        field(l10n::textSnorkel(), gear({9}));
        field(l10n::textProtection(), gear({16,17,18}));
        field(l10n::textEmblems(), gear({7,8}));
        ImGui::EndTable();
    }
    if (own && (nativeLoadout_.crew || nativeLoadout_.torpedoes)) {
        ImGui::Separator();
        if (nativeLoadout_.torpedoes)
            ImGui::Text(l10n::textTorpedoesPortLoadout(), *nativeLoadout_.torpedoes);
        if (nativeLoadout_.crew) {
            const auto& crew = *nativeLoadout_.crew;
            ImGui::Text(l10n::textCrewAboardListed(), crew.aboard, crew.roster);
            ImGui::Text(l10n::textAwardsCrewRoster(), crew.medals);
        }
        ImGui::TextWrapped("%s", l10n::textSh3SuppliesTorpedoesCrewLanGames());
    }
}

void CareerPanel::choosePort(sh3::patrol::PortSave slot, bool career) {
    if (!slot.error.empty()) throw std::runtime_error(slot.error);
    if (career && guest_ && (!sharing_ || slot.root != seedRoot_ || !nativePeer_ || seedId_ != nativePeer_->id))
        throw std::runtime_error(l10n::textSelectSaveFromSharedCareer());
    if (career && !guest_) {
        if (slot.after) throw std::runtime_error(l10n::textSelectPreMissionSaveLoadOrders());
        const auto current = sh3::patrol::portDeparture(slot.root, gamePath_, slot.index);
        if (!(current.boat == slot.boat) || current.mission.grid != slot.mission.grid || current.mission.date != slot.mission.date)
            throw std::runtime_error(l10n::textSh3UpdatedSaveReopenListCheck());
        slot = current;
    }
    const auto source = slot.root / (slot.after ? "Careers.cfg" : "Careers_0.cfg");
    const auto loadout = slot.after ? sh3::career::SavedLoadout{} : sh3::career::readSavedLoadout(slot.patrolFolder());
    if (career && guest_) {
        guestSaves_.start(seedRoot_, gamePath_);
        acceptGuestBoat(!nativeBoat_ || !(*nativeBoat_ == slot.boat));
        shareText_ = l10n::textPortLoadoutSentHost();
    }
    nativeLoadout_ = loadout;
    nativeSource_ = source;
    nativeBoat_ = slot.boat;
    port_ = std::move(slot);
    if (career && !guest_) startSharing();
    if (!career && !guest_) selectNativeMode(false);
    nativeMessage_.clear();
}

void CareerPanel::drawRealismState(const sh3::patrol::Exchange& local, const sh3::patrol::Status& state) {
    if (local.realism >= 0) {
        ImGui::Text(l10n::textHostRealismBatteryDrain(), (local.realism & 1) ? l10n::textOn() : l10n::textOff());
        if (state.state == sh3::patrol::State::applied && !nativeReturn_) {
            if (state.realismReleased) {
                ImGui::TextDisabled(l10n::textPanelNoLongerControlsRealismThis());
            } else {
                if (state.liveRealism == local.realism)
                    ImGui::TextUnformatted(l10n::textAll17Sh3SettingsMatch());
                else
                    ImGui::TextWrapped(l10n::textSh3SettingsUnconfirmedCheckRealismEntries());
                if (state.liveRealism >= 0 && ImGui::SmallButton(l10n::textRestoreLocalSettingsAfterMatch()))
                    nativeStartup_.endRealism();
            }
        }
    } else {
        ImGui::TextDisabled(l10n::textSh3LobbyControlsRealism());
    }
}

namespace {
constexpr ImVec4 seaGreen{.42f, .81f, .77f, 1};

void beginPatrolCard(const char* id, const char* heading = nullptr) {
    const auto f = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {f*.85f, f*.65f});
    ImGui::BeginChild(id, {0,0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::PopStyleVar();
    if (heading) ImGui::TextColored(seaGreen, "%s", heading);
}

std::string equipmentLabel(const std::string& path) {
    if (path.empty() || path == "NULL") return "—";
    auto name = path.substr(path.find_last_of("/\\")+1);
    for (const std::string_view suffix : {"_High", "_hd"})
        if (name.size() >= suffix.size() && name.compare(name.size()-suffix.size(),suffix.size(),suffix)==0)
            name.resize(name.size()-suffix.size());
    std::replace(name.begin(),name.end(),'_', ' ');
    return name;
}

constexpr auto cardColumns = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX;
} // namespace

void CareerPanel::drawFleet(const PanelGraphics& graphics, const sh3::patrol::Exchange& order, bool started) {
    using namespace sh3::patrol;
    const auto& roster = started ? departureRoster_ : roomRoster_;
    const auto count = std::clamp<size_t>(roster.size(), 1, previews_.size());
    const auto f = ImGui::GetFontSize();
    const int columns = count == 1 || ImGui::GetContentRegionAvail().x < 34*f ? 1 : 2;
    if (!ImGui::BeginTable("departureFleet",columns,cardColumns)) return;
    // Show each received profile immediately, even while the remaining guests are choosing.
    // Once under way the original slots must not change when a guest leaves the room.
    const auto& boats = started ? preparedFleet_ : fleet_;
    const auto complete = boats.size()==count && count>1 && (started ||
        (nativePeer_ && samePatrol(order,*nativePeer_) && !guestChoosing_));
    const auto profiles = complete ? missionProfiles(boats, order.equipmentMode) : Fleet{};
    for (size_t i=0; i<count; ++i) {
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(i));
        beginPatrolCard("craft");
        const bool self = roster.empty() || roster[i].self;
        const auto captain = roster.empty() ? (guest_ ? guestName_ : hostName_) : captainLabel(i);
        const char* status = l10n::textAwaitingProfile();
        std::optional<Exchange> incoming;
        const Boat* boat = nullptr;
        if (complete) boat = &profiles[i];
        else if (self) boat = &*nativeBoat_;
        else if (guest_ && !i && nativePeer_) boat = &nativePeer_->boat;
        else if (!started) {
            const auto& packet = roster[i].career;
            if (packet=="B10 "+order.id) status = l10n::patrolChoosing();
            else if (packet=="E10 "+order.id || packet.rfind("F10 ",0)==0) status = l10n::textError();
            else {
                const bool shared = packet.rfind("C10 ",0)==0 || packet.rfind("M10 ",0)==0;
                incoming = decode(std::string_view(packet).substr(shared ? 4 : 0));
                if (incoming && samePatrol(order,*incoming)) boat = &incoming->boat;
            }
        }
        ImGui::TextColored(seaGreen,"%s",captain.c_str());
        if (boat) {
            ImGui::SameLine();
            ImGui::TextWrapped("%s  ·  %s",boat->name.c_str(),boat->type.substr(6).c_str());
            auto shown = *boat;
            if (order.equipmentMode==EquipmentMode::stock) shown.equipment={};
            drawPreview(graphics,shown,i,true);
            if (ImGui::SmallButton(l10n::patrolDetails())) ImGui::OpenPopup("gear");
            if (ImGui::BeginPopup("gear")) {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+f*32);
                ImGui::TextColored(seaGreen,"%s  ·  %s",captain.c_str(),l10n::textSavedLoadout());
                ImGui::Dummy({std::min(f*32,ImGui::GetIO().DisplaySize.x*.8f),0});
                drawBoatDetails(complete ? boats[i] : *boat,self);
                ImGui::PopTextWrapPos();
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            if (order.equipmentMode==EquipmentMode::stock) ImGui::TextDisabled("%s",l10n::textDefaultSh3Loadout());
            else {
                const auto radar = order.equipmentMode==EquipmentMode::mounts ? "LAN" : equipmentLabel(boat->equipment[14]);
                ImGui::TextWrapped("%s  ·  %s %s",equipmentLabel(boat->equipment[0]).c_str(),l10n::textRadar(),radar.c_str());
            }
        } else {
            const float width = ImGui::GetContentRegionAvail().x;
            const float height = std::min(width,23*f)*214.f/1024.f + ImGui::GetTextLineHeightWithSpacing();
            const auto corner = ImGui::GetCursorScreenPos();
            const auto size = ImGui::CalcTextSize(status);
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddText({corner.x+(width-size.x)*.5f,corner.y+(height-size.y)*.5f},
                          ImGui::GetColorU32(ImGuiCol_TextDisabled),status);
            ImGui::Dummy({width,height});
        }
        ImGui::EndChild();
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void CareerPanel::drawOrders(const sh3::patrol::Exchange& order, bool installed, bool started) {
    const bool returned = !order.returnDate.empty();
    const auto& progress = order.progress;
    const int seconds = std::clamp(progress.seconds, 0, sh3::career::patrolSeconds);
    beginPatrolCard("orders",l10n::patrolBrief());
    ImGui::SameLine();
    ImGui::TextDisabled("%s GMT",dateText(order.date).c_str());
    if (installed && !returned && !started) {
        const auto name = "Coop_" + order.id + "_1_R" + std::to_string(order.revision);
        ImGui::SameLine();
        ImGui::TextWrapped("%s",name.c_str());
    }
    const auto task = [&](const char* description, const char* status, bool done) {
        ImGui::TableNextColumn();
        ImGui::TextWrapped(description,order.grid.c_str());
        if (started || returned) {
            ImGui::TableNextColumn();
            ImGui::TextColored(done ? seaGreen : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),"%s",status);
        }
    };
    if (ImGui::BeginTable("objectives",started || returned ? 2 : 1,ImGuiTableFlags_NoPadOuterX)) {
        ImGui::TableSetupColumn("##order",ImGuiTableColumnFlags_WidthStretch);
        if (started || returned) ImGui::TableSetupColumn("##status",ImGuiTableColumnFlags_WidthFixed,ImGui::GetFontSize()*12);
        task(l10n::patrolReach(),progress.seconds>=0 ? l10n::textObjectiveComplete() :
             l10n::textObjectiveIncomplete(),progress.seconds>=0);
        const bool done = seconds==sh3::career::patrolSeconds;
        task(l10n::patrolStay(),done ? l10n::textObjectiveComplete() : returned ? l10n::textObjectiveIncomplete() :
             !progress.located ? l10n::textWaitingHostPosition() : progress.inside ? l10n::textCounting() :
             progress.seconds<0 ? l10n::textEnRoute() : l10n::textPaused(),done);
        ImGui::EndTable();
    }
    if (started || returned) {
        char timer[32]{};
        std::snprintf(timer,sizeof(timer),"%02d:%02d:%02d / 24:00:00",seconds/3600,seconds/60%60,seconds%60);
        ImGui::ProgressBar(float(seconds)/sh3::career::patrolSeconds,{-1,0},timer);
    }
    ImGui::EndChild();
}

bool CareerPanel::drawGeneration(HWND window, bool locked, const sh3::patrol::Exchange& order) {
    using sh3::patrol::EquipmentMode;
    const auto oldMode = equipmentMode_;
    const int before = lanRealism_;
    const auto f = ImGui::GetFontSize();
    const int columns = ImGui::GetContentRegionAvail().x < 34*f ? 1 : 2;
    if (!ImGui::BeginTable("generation",columns,cardColumns)) return false;
    ImGui::TableNextColumn();
    beginPatrolCard("transfer", l10n::patrolGeneration());
    const char* modes[]{l10n::textFullTransfer(), l10n::textTowerGunsEmblems(), l10n::textDefaultSh3Loadout()};
    const char* hints[]{l10n::textFullEquipmentHint(), l10n::textCareerTowerGunsEmblemsLanSupplies(), l10n::textStockEquipmentHint()};
    int selection = static_cast<int>(order.equipmentMode);
    bool choose = false;
    if (guest_) ImGui::TextWrapped("%s",modes[selection]);
    else {
        ImGui::BeginDisabled(locked || installedGuest_.has_value());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::Combo("##equipment",&selection,modes,3)) equipmentMode_ = static_cast<EquipmentMode>(selection);
        ImGui::EndDisabled();
    }
    ImGui::SetItemTooltip("%s",hints[selection]);
    if (!guest_) {
        ImGui::BeginDisabled(locked);
        if (gamePath_.empty()) choose = ImGui::SmallButton(l10n::textSelectSh3Exe());
        else if (ImGui::SmallButton(l10n::textGameFolderMissionLanguage())) ImGui::OpenPopup("location");
        if (ImGui::BeginPopup("location")) {
            ImGui::TextUnformatted(gamePath_.u8string().c_str());
            choose = ImGui::SmallButton(l10n::textSelectSh3Exe());
            int locale = german_ ? 1 : 0;
            const char* languages[]{l10n::englishLabel(), l10n::germanLabel()};
            ImGui::SetNextItemWidth(9*f);
            if (ImGui::Combo(l10n::textSh3Missions(), &locale, languages, 2)) {
                german_ = locale==1;
                nativeNeedsNewRevision_ = installedGuest_.has_value() || nativeNeedsNewRevision_;
                installedGuest_.reset();
            }
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
    ImGui::TableNextColumn();
    beginPatrolCard("restrictions",l10n::patrolRealism());
    if (guest_) {
        if (order.realism<0) ImGui::TextWrapped("%s",l10n::textSh3LobbyControlsRealism());
        else {
            ImGui::TextUnformatted(l10n::textShareRealismSettings());
            if (ImGui::SmallButton(l10n::patrolDetails())) ImGui::OpenPopup("guestRealism");
            if (ImGui::BeginPopup("guestRealism")) {
                for (size_t i=0; i<sh3::realism::options.size(); ++i) {
                    const bool enabled = (order.realism & (1<<i))!=0;
                    ImGui::TextColored(enabled ? seaGreen : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),
                        "%s  %s", enabled ? "+" : "−", sh3::realism::options[i].label());
                }
                ImGui::EndPopup();
            }
        }
    } else {
        ImGui::BeginDisabled(locked || installedGuest_.has_value());
        realismOptions(lanRealism_, cfgPath_/"GameplaySettings.cfg", true);
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
    ImGui::EndTable();
    if (choose) {
        const auto file = selectFile(window,FileMode::game,gamePath_);
        if (!file.empty() && file.parent_path()!=gamePath_) {
            gamePath_ = file.parent_path();
            nativeNeedsNewRevision_ = installedGuest_.has_value() || nativeNeedsNewRevision_;
            installedGuest_.reset();
        }
    }
    return before!=lanRealism_ || oldMode!=equipmentMode_ || (!guest_ && order.installed!=installedGuest_.has_value());
}

void CareerPanel::drawLaunch(HWND window, const sh3::patrol::Exchange& order, const sh3::patrol::Status& state, bool ready) {
    using sh3::patrol::State;
    const bool waiting = state.state==State::waiting;
    const bool applied = state.state==State::applied;
    const bool confirmed = waiting && nativeStartup_.peerReady();
    if (!guest_ && !applied && order.returnDate.empty()) {
        const bool canCreate = !waiting && !installedGuest_ && nativePeer_ && !fleet_.empty() &&
            !peerError_ && !gamePath_.empty() && sh3::patrol::samePatrol(order,*nativePeer_);
        const auto width = (ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f;
        const bool stack = width < ImGui::GetFontSize()*15;
        const ImVec2 size{stack ? -1.f : width,0};
        ImGui::BeginDisabled(!canCreate);
        const bool create = ImGui::Button(installedGuest_ ? l10n::patrolSent() :
            sharing_ ? l10n::textCreateSendMission() : l10n::textInstallGroupPatrol(),size);
        ImGui::EndDisabled();
        if (!stack) ImGui::SameLine();
        ImGui::BeginDisabled(!waiting && (!ready || !nativePid_ || nativeInMission_));
        const bool prepare = ImGui::Button(waiting ? l10n::textCancel() :
            sharing_ ? l10n::patrolManual() : l10n::textPrepareAllPanels(),size);
        ImGui::EndDisabled();
        if (sharing_ && !waiting && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s",l10n::patrolAuto());
        if (create) { prepareMission(); return; }
        if (prepare) {
            if (waiting) nativeStartup_.cancel();
            else armHost(order,false);
            return;
        }
    }
    if (state.state==State::failed && !state.detail.empty()) ImGui::TextWrapped("%s",l10n::display(state.detail).c_str());
    else if (!nativeMessage_.empty()) ImGui::TextWrapped("%s",l10n::display(nativeMessage_).c_str());
    else if (peerError_) ImGui::TextWrapped("%s",l10n::textGuestReportedInstallationErrorSeeTheir());
    else if (waiting) {
        if (confirmed) {
            ImGui::PushStyleColor(ImGuiCol_Text,seaGreen);
            ImGui::TextWrapped("%s",guest_ ? l10n::textProfileReadyReselectClassClickReady() :
                                              l10n::textAllPanelsReadyReselectClassesBefore());
            ImGui::PopStyleColor();
        } else ImGui::TextDisabled("%s",l10n::patrolPreparing());
    } else if (!applied && order.returnDate.empty() && transferNotice_.empty() && transferError_.empty() &&
               saveError_.empty() && !guestSaves_.pending()) {
        const char* hint = nullptr;
        if (ready) hint = !nativePid_ ? l10n::textWaitingSh3Exe() :
            guest_ ? l10n::textGuestLobbyHint() : sharing_ ? l10n::patrolAuto() : l10n::textLobbyClassHint();
        else if (guest_) hint = l10n::patrolAwaitMission();
        else if (installedGuest_) hint = l10n::textWaitingGuestsInstallMission();
        else if (roomRoster_.size()<2) hint = l10n::patrolPending();
        if (hint) ImGui::TextWrapped("%s",hint);
    }
    if (((!state.detail.empty() && state.state!=State::failed) || !state.journal.empty()) &&
        ImGui::TreeNode(l10n::patrolDetails())) {
        if (!state.detail.empty() && state.state!=State::failed)
            ImGui::TextWrapped("%s",l10n::display(state.detail).c_str());
        if (!state.journal.empty() && ImGui::SmallButton(l10n::textOpenLog()))
            ShellExecuteW(window,L"open",state.journal.parent_path().c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        ImGui::TreePop();
    }
}

void CareerPanel::drawNative(HWND window, bool career, const PanelGraphics& graphics) {
    const auto state = nativeStartup_.status();
    const bool working = state.state == sh3::patrol::State::waiting || state.state == sh3::patrol::State::applied;
    const bool picker = !working && (!guest_ || (!career && !sharing_) || (career && sharing_ && nativeBoat_ &&
        nativePeer_ && !nativePeer_->armed && seedId_ == nativePeer_->id && !nativeReturn_));
    if (picker) drawSavePicker(window, career);
    if (career) {
        if (!seedRoot_.empty()) {
            if (picker) ImGui::SameLine();
            ImGui::TextDisabled("%s",seedRoot_.filename().u8string().c_str());
        }
        drawTransfer();
    }
    if (!nativeBoat_) {
        if (career && guest_ && !sharing_) ImGui::TextWrapped(l10n::textWaitingHostCareer());
        if (!career) ImGui::TextWrapped("%s",l10n::saveLoadoutHint());
        if (!nativeMessage_.empty()) ImGui::TextWrapped("%s", l10n::display(nativeMessage_).c_str());
        return;
    }
    if (!career) {
        if (port_) ImGui::TextDisabled("%s · %d · %s", port_->root.filename().u8string().c_str(), port_->index + 1,
                                      port_->after ? l10n::textAfterMissionLabel() : l10n::textBeforeMissionLabel());
        drawBoat(graphics);
    }

    const bool showGuestReturn = guest_ && career && !nativePeer_ && nativeReturn_.has_value();
    bool active = guest_ ? showGuestReturn || (nativePeer_ && (ordinaryInvite() != career)) :
                           nativeEnabled_ && nativeMission_.has_value() == career;
    if (!active && !guest_ && !(career && port_ && port_->after)) {
        ImGui::BeginDisabled(working);
        const bool select = ImGui::Button(career ? l10n::textPreparePatrolFromSave() : l10n::textUseStandardLanMission());
        ImGui::EndDisabled();
        if (select) {
            if (career && port_) choosePort(*port_, true);
            else selectNativeMode(false);
            active = true;
        }
    }
    if (!active) {
        if (guest_) {
            ImGui::TextWrapped(career ? l10n::textWaitingHostCareerPatrol() : l10n::textWaitingHostStandardLanMission());
        }
        if (!nativeMessage_.empty()) ImGui::TextWrapped("%s", l10n::display(nativeMessage_).c_str());
        return;
    }

    const auto local = showGuestReturn ? nativeReturn_ : nativeExchange();
    const bool matched = local && nativePeer_ && sh3::patrol::samePatrol(*local, *nativePeer_);
    const bool ready = matched && !fleet_.empty() && !peerError_ && (!sharing_ || (guest_ ? missionRevision_ == local->revision : peerInstalled_)) &&
        (guest_ ? nativePeer_->installed : !career || installedGuest_.has_value());
    const bool started = career && local && nativeStartup_.appliedFor(*local);
    if (career && local) {
        drawFleet(graphics,*local,started);
        if (guestChoosing_ && guest_ && sharing_ && nativePeer_ && seedId_==nativePeer_->id &&
            !working && !nativePeer_->armed) {
            if (ImGui::Button(l10n::textKeepHostBoat())) {
                guestSaves_.start(seedRoot_, gamePath_);
                acceptGuestBoat(false);
                shareText_ = l10n::textHostLoadoutConfirmed();
            }
            ImGui::TextWrapped("%s",l10n::patrolGuestChoice());
        }
        if (local->orders == Orders::patrol)
            drawOrders(*local, guest_ ? missionRevision_==local->revision : installedGuest_.has_value(), started);
        if (!started && local->returnDate.empty()) {
            if (drawGeneration(window, working || nativeReturn_.has_value(), *local)) return;
        } else if (local->realism>=0) {
            beginPatrolCard("liveRealism",l10n::patrolRealism());
            drawRealismState(*local,state);
            ImGui::EndChild();
        }
        if (!guestChoosing_) drawLaunch(window,*local,state,ready);
    }
    if (!career) {
        if (!guest_) {
            const int before = lanRealism_;
            ImGui::PushID("lanRealism");
            ImGui::BeginDisabled(working || installedGuest_.has_value() || nativeReturn_.has_value());
            realismOptions(lanRealism_, cfgPath_ / "GameplaySettings.cfg");
            ImGui::EndDisabled();
            ImGui::PopID();
            if (before!=lanRealism_) return;
        }
        if (local) drawRealismState(*local,state);
        using sh3::patrol::EquipmentMode;
        if (!guest_ && local && roomRoster_.size() > 2 && fleet_.empty() && !nativeReturn_) {
            ImGui::TextWrapped(l10n::textJoinSh3LanLobbyRoomOrder());
            for (size_t i = 0; i < roomRoster_.size(); ++i) {
                const auto& data = roomRoster_[i].career;
                const auto reply = i ? sh3::patrol::decode(std::string_view(data).substr(
                    data.rfind("P9 ", 0) == 0 ? 0 : std::min<size_t>(4, data.size()))) : local;
                const bool valid = reply && sh3::patrol::samePatrol(*local, *reply);
                const auto statusText = data.rfind("F10 ", 0) == 0 || data.rfind("E10 ", 0) == 0 ? l10n::textError() :
                    !valid ? l10n::textAwaitingProfile() : reply->armed ? l10n::textReady() : data.rfind("M10 ", 0) == 0 ?
                    l10n::textMissionInstalled() : i ? l10n::textProfileReceived() : l10n::textHost();
                ImGui::Text("%s · %s · %s · %s", captainLabel(i).c_str(), valid ? reply->boat.name.c_str() : "…",
                            valid ? reply->boat.type.c_str() : "…", statusText);
            }
        } else if (matched && !fleet_.empty()) {
            ImGui::TextWrapped(l10n::textJoinSh3LanLobbyRoomOrder());
            const auto& profiles = fleet_;
            for (size_t i = 0; i < profiles.size(); ++i) {
                const auto& boat = profiles[i];
                if (local->equipmentMode == EquipmentMode::stock) {
                    ImGui::TextWrapped("%s · %s · %s · LAN", captainLabel(i).c_str(), boat.name.c_str(), boat.type.c_str());
                    continue;
                }
                const auto& tower = boat.equipment[0];
                const auto radar = local->equipmentMode == EquipmentMode::mounts ? "LAN" : boat.equipment[14].empty() || boat.equipment[14] == "NULL" ? "—" : boat.equipment[14].c_str();
                ImGui::TextWrapped(l10n::textBoatRadarSummary(), captainLabel(i).c_str(), boat.name.c_str(),
                    boat.type.c_str(), tower.substr(tower.find_last_of('/') + 1).c_str(), radar);
            }
        }
        else ImGui::TextUnformatted(guest_ ? l10n::textWaitingLanHostProfile() :
                                                             l10n::textWaitingPlayerProfilesFromLanRoom());

    }

    if (started) {
        if (combat_ && ImGui::CollapsingHeader(l10n::combatLog())) {
            const auto journal = combat_->history();
            ImGui::Text(l10n::combatSummary(),journal.merchants+journal.warships,
                        journal.merchantTons+journal.warshipTons,journal.planes);
            ImGui::TextDisabled("%s",l10n::combatHint());
            if (!journal.events.empty()) {
                ImGui::BeginChild("combatEntries",{0,ImGui::GetTextLineHeightWithSpacing()*5},ImGuiChildFlags_Borders);
                for (auto it=journal.events.rbegin();it!=journal.events.rend();++it) {
                    const auto amount = it->air ? std::string(l10n::combatPlane()) : std::to_string(it->tons)+" t";
                    ImGui::TextWrapped("%s  ·  %s  ·  %s  ·  %s",dateText(it->date).c_str(),
                        it->grid.c_str(),it->label.c_str(),amount.c_str());
                }
                ImGui::EndChild();
            }
        }
        if (!local->returnDate.empty()) {
            ImGui::Text(l10n::textReturnGmt(), dateText(local->returnDate).c_str());
            if (!guest_ && !local->scores) {
                const bool accepted = matched && nativePeer_->returnDate == local->returnDate;
                ImGui::TextDisabled("%s", accepted ? l10n::textAllGuestsSavedDate() : l10n::textWaitingGuestConfirmation());
            }
            drawNativeScores(window, *local);
        } else if (!guest_ && !lastPatrolDate_.empty()) {
            if (combat_ && fleetLog_.scores().journal) {
                drawCombatReturn();
                if (!fleetLog_.closing && (scoreImage_ || ImGui::CollapsingHeader(l10n::combatFallback())))
                    drawNativeScores(window,*local);
            } else drawNativeScores(window,*local);
        }
    }
    if (career) return;
    ImGui::TextWrapped(l10n::textStandardMissionHint());
    if (ready && !working && local->returnDate.empty()) ImGui::TextWrapped(guest_ ?
        l10n::textGuestLobbyHint() :
        l10n::textLobbyClassHint());
    if (!guest_ && state.state != sh3::patrol::State::applied) {
        ImGui::BeginDisabled(working || !ready || !nativePid_ || nativeInMission_ ||
                             (local && !local->returnDate.empty()));
        const bool armClicked = ImGui::Button(l10n::textPrepareAllPanels());
        ImGui::EndDisabled();
        if (armClicked) armHost(*local, false);
        if (state.state == sh3::patrol::State::waiting) {
            ImGui::SameLine();
            if (ImGui::SmallButton(l10n::textCancel())) nativeStartup_.cancel();
        }
    }
    if (ready && !working && (!guest_ || nativePeer_->armed)) {
        if (!nativePid_) ImGui::TextUnformatted(l10n::textWaitingSh3Exe());
        else if (nativeInMission_) ImGui::TextUnformatted(l10n::textReturnSh3LanLobbyPrepareProfiles());
    }
    if (state.state == sh3::patrol::State::waiting) {
        if (nativeStartup_.peerReady()) {
            ImGui::TextUnformatted(guest_ ? l10n::textProfileReadyReselectClassClickReady() :
                                           l10n::textAllPanelsReadyReselectClassesBefore());
        } else {
            ImGui::TextUnformatted(guest_ ? l10n::textWaitingHostPrepareProfiles() :
                                           l10n::textRequestSentWaitingAllGuestsConfirm());
        }
    }
    if (!state.detail.empty()) ImGui::TextWrapped("%s", l10n::display(state.detail).c_str());
    if (!state.journal.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton(l10n::textOpenLog())) {
            ShellExecuteW(window, L"open", state.journal.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    if (!nativeMessage_.empty()) ImGui::TextWrapped("%s", l10n::display(nativeMessage_).c_str());
}

void CareerPanel::cameraKey(bool jump) {
    if (!cameraAvailable_ || !sh3::isGameForeground(nativePid_)) return;
    if (cameraRestricted_) {
        if (jump) notify(l10n::cameraRestricted(),2);
        return;
    }
    if (!jump) {
        // Only used when the user has bound a different key. Native F12
        // normally passes straight to SH3 without any synthesized input.
        if (GetAsyncKeyState(VK_F12)&0x8000) return;
        INPUT key{};
        key.type=INPUT_KEYBOARD;
        key.ki.wVk=VK_F12;
        key.ki.wScan=static_cast<WORD>(MapVirtualKeyW(VK_F12,MAPVK_VK_TO_VSC));
        if (SendInput(1,&key,sizeof(key))==1) {
            Sleep(55);
            key.ki.dwFlags=KEYEVENTF_KEYUP;
            SendInput(1,&key,sizeof(key));
        }
        return;
    }
    cameraPending_=true;
    cameraRetry_=false;
    cameraDeadline_=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    if (camera_.busy()) notify(l10n::cameraBusy(),1);
}

void CareerPanel::updateCamera(bool sailing, const sh3::patrol::Status& state, const sh3::LiveState& live) {
    using namespace std::chrono;
    const auto now=steady_clock::now();
    const auto local=std::find_if(departureRoster_.begin(),departureRoster_.end(),
                                 [](const auto& member){return member.self;});
    cameraAvailable_=sailing && nativeInMission_ && departureRoster_.size()>=2 &&
        departureRoster_.size()==preparedFleet_.size() && departureRoster_.size()<=8 &&
        local!=departureRoster_.end() && (!live.scale || live.scale->appliedScale<=sh3::viewScaleLimit);
    if (!cameraAvailable_) { cameraPending_=false; return; }
    const auto settings=guest_ && nativePeer_ ? nativePeer_->realism : lanRealism_;
    const auto realism=state.liveRealism>=0 ? state.liveRealism : settings;
    cameraRestricted_=realism>=0 && (realism&(1<<13));
    if (cameraRestricted_) { cameraPending_=false; return; }
    if (cameraStart_==steady_clock::time_point{}) cameraStart_=now+seconds(1);
    auto locate=[&](bool departure) {
        std::vector<std::string> units;
        for (const auto& boat:preparedFleet_) units.push_back(boat.name);
        const auto self=static_cast<size_t>(local-departureRoster_.begin());
        camera_.prepare(nativePid_,{self,departure && (guest_ ? !seedRoot_.empty() : nativeMission_.has_value()),
                                   sh3::career::unitNames(std::move(units))});
        cameraStarted_=true;
    };
    if (!cameraStarted_ && (now>=cameraStart_ || cameraPending_)) locate(true);
    if (!cameraPending_) return;
    if (!sh3::isGameForeground(nativePid_)) { cameraPending_=false; return; }
    if (camera_.busy() && now<cameraDeadline_) return;
    unsigned present=0;
    for (size_t i=0;i<departureRoster_.size();++i)
        if (std::any_of(roomRoster_.begin(),roomRoster_.end(),[&](const auto& user){
            return user.id==departureRoster_[i].id;
        })) present|=1u<<i;
    using sh3::camera::Result;
    const auto result=camera_.jump(present & ~lostBoats_);
    if (result==Result::inactive && now+milliseconds(2350)<cameraDeadline_) return;
    if (result==Result::noTarget && !cameraRetry_ && now<cameraDeadline_) {
        cameraRetry_=true;
        // The first snapshot may have run while the port was still loading.
        // Only use the eye as our own reference before any successful jump.
        locate(camera_.slot()==static_cast<size_t>(local-departureRoster_.begin()));
        notify(l10n::cameraBusy(),1);
        return;
    }
    cameraPending_=false;
    const auto slot=camera_.slot();
    logPatrol("camera "+camera_.summary()+" result="+
              (result==Result::moved ? "moved" : result==Result::inactive ? "inactive" :
               result==Result::noTarget ? "no_target" : "unsupported")+
              " slot="+std::to_string(slot+1));
    if (result!=Result::moved) {
        notify(result==Result::inactive ? l10n::cameraInactive() :
               result==Result::noTarget ? l10n::cameraNoTarget() : l10n::cameraUnsupported(),3);
        return;
    }
    const auto& player=departureRoster_.at(slot);
    const auto name=player.profile ? player.profile->name : preparedFleet_.at(slot).name;
    wchar_t text[96]{};
    MultiByteToWideChar(CP_UTF8,0,name.c_str(),-1,text,96);
    notify(std::wstring(l10n::cameraBoat())+L" · "+text,2);
}

void CareerPanel::updateCombat() {
    if (!combat_ || nativeReturn_ || !fleetLog_.scores().journal) return;
    if (guest_) {
        if (nativePeer_ && nativeStartup_.appliedFor(*nativePeer_) &&
            fleetLog_.receive(nativePeer_->combatFrame) && fleetLog_.closing) combat_->finish();
        return;
    }
    const auto host=nativeExchange();
    if (!host || !nativeStartup_.appliedFor(*host)) return;
    if (fleetLog_.closing) combat_->finish();
    for (size_t slot=0;slot<departureRoster_.size();++slot) {
        const auto& member=departureRoster_[slot];
        std::string report;
        if (member.self) {
            report=combat_->report(fleetLog_.ack(slot));
        } else {
            auto current=std::find_if(roomRoster_.begin(),roomRoster_.end(),
                [&](const auto& peer){ return peer.id==member.id; });
            if (current==roomRoster_.end()) continue;
            std::string_view frame=current->career;
            if (frame.rfind("M10 ",0)==0 || frame.rfind("C10 ",0)==0) frame.remove_prefix(4);
            auto peer=sh3::patrol::decode(frame);
            if (!peer || !sh3::patrol::samePatrol(*host,*peer)) continue;
            report=peer->combatFrame;
        }
        const auto before=fleetLog_.credits().size();
        if (fleetLog_.accept(slot,report,host->date)) {
            logPatrol("combat slot="+std::to_string(slot+1)+" "+
                (before==fleetLog_.credits().size() ? "duplicate " : "credited ")+report);
        }
    }
    if (fleetLog_.ready() && !finishError_) saveCombat();
}

void CareerPanel::saveCombat() {
    auto result=nativeExchange();
    if (guest_ || !result || nativeReturn_ || !fleetLog_.closing || returnClock_.empty()) return;
    result->returnDate=returnClock_;
    result->scores=fleetLog_.scores();
    result->scores->lostBoats=lostBoats_;
    try {
        sh3::patrol::recordScores(nativeJournal_.parent_path(),*result);
        logPatrol("scores_saved source=journal date="+returnClock_);
        nativeReturn_=std::move(*result);
        scoreImage_.reset();
        nativeMessage_.clear();
        notify(l10n::overlayResultsSavedHoldTabReview());
    } catch (const std::exception& error) {
        finishError_=true;
        nativeMessage_=error.what();
    }
}

void CareerPanel::drawCombatReturn() {
    if (fleetLog_.closing) {
        ImGui::TextWrapped(l10n::combatSync());
        if ((finishError_ || std::chrono::steady_clock::now()>=forceReturnAt_) &&
            ImGui::Button(l10n::combatForce())) saveCombat();
        return;
    }
    ImGui::TextWrapped(l10n::combatReturnHint());
    if (ImGui::TreeNode(l10n::combatLosses())) {
        for (size_t i=0;i<departureRoster_.size();++i) {
            bool lost=(lostBoats_&(1u<<i))!=0;
            if (ImGui::Checkbox(captainLabel(i).c_str(),&lost)) lostBoats_^=1u<<i;
        }
        ImGui::TreePop();
    }
    const auto& credits=fleetLog_.credits();
    if (!credits.empty() && ImGui::TreeNode(l10n::combatOwners())) {
        ImGui::TextWrapped(l10n::combatOwnerHint());
        for (size_t i=0;i<credits.size();++i) {
            ImGui::PushID(static_cast<int>(i));
            const auto& c=credits[i];
            const auto& e=c.event;
            ImGui::Text("%s  %s  %s  %d t",dateText(e.date).c_str(),e.grid.c_str(),e.id.c_str(),e.tons);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##owner",captainLabel(c.owner).c_str())) {
                for (size_t k=0;k<departureRoster_.size();++k) {
                    if (ImGui::Selectable(captainLabel(k).c_str(),k==c.owner)) {
                        fleetLog_.assign(i,k);
                        logPatrol("combat reassigned entry="+std::to_string(i+1)+" slot="+std::to_string(c.owner+1));
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if (ImGui::Button(l10n::combatFinish())) {
        returnClock_=lastPatrolDate_;
        fleetLog_.closing=true;
        forceReturnAt_=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        scoreImage_.reset();
        logPatrol("combat closing date="+returnClock_);
    }
}

void CareerPanel::drawNativeScores(HWND window, const sh3::patrol::Exchange& local) {
    ImGui::SeparatorText(l10n::textPatrolResults());
    const auto points = [](int cents) {
        char text[24]{};
        const int magnitude = std::abs(cents);
        std::snprintf(text, sizeof(text), "%s%d,%02d", cents < 0 ? "-" : "", magnitude / 100, magnitude % 100);
        return std::string(text);
    };
    const auto row = [&](const char* title, const sh3::patrol::Score& score) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(title);
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%d", score.merchantTonnage);
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%d", score.warshipTonnage);
        ImGui::TableSetColumnIndex(3);
        ImGui::Text("%d", score.merchantTonnage + score.warshipTonnage);
        ImGui::TableSetColumnIndex(4);
        ImGui::TextUnformatted(points(score.renownHundredths).c_str());
    };
    if (local.scores) {
        if (ImGui::BeginTable("lanFinalScores", 5, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg)) {
            for (const char* title : {l10n::textPlayer(), l10n::textMerchantT(), l10n::textWarshipT(), l10n::textTotalT(), l10n::textRenown()}) ImGui::TableSetupColumn(title);
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < local.scores->size(); ++i)
                row((captainLabel(i) + ((local.scores->lostBoats & (1u << i)) ? l10n::textBoatLost() : "")).c_str(), local.scores->at(i));
            row(l10n::textTotal(), local.scores->total());
            ImGui::EndTable();
        }
        ImGui::TextWrapped(l10n::textAfterClosingSh3OpenCareerReturn());
        if (!guest_) {
            const bool confirmed = nativePeer_ && sh3::patrol::samePatrol(local, *nativePeer_) &&
                nativePeer_->returnDate == local.returnDate && nativePeer_->scores == local.scores;
            ImGui::TextDisabled("%s", confirmed ? l10n::textAllGuestsSavedResults() : l10n::textWaitingGuestConfirmationLabel());
        }
        return;
    }
    if (!local.returnDate.empty()) ImGui::TextDisabled(l10n::textOnlyDateSavedResultsAreUnconfirmed());
    if (guest_) {
        ImGui::TextDisabled(l10n::textWaitingHostResultsTable());
        return;
    }

    ImGui::TextWrapped(l10n::textScoreHotkeys());
    if (scoreReading_.valid()) {
        ImGui::TextDisabled(l10n::textReadingSh3Results());
        return;
    }
    if (ImGui::SmallButton(l10n::textImportPersonalResultsScreenshot())) {
        const auto file = selectFile(window, FileMode::scoreImage);
        if (!file.empty()) {
            scoreImage_.reset();
            scoreRows_.clear();
            automaticCapture_ = false;
            scoreDate_ = local.returnDate.empty() ? lastPatrolDate_ : local.returnDate;
            scoreImageJournal_ = nativeJournal_;
            logPatrol("scores_read source=file date=" + scoreDate_);
            scoreReading_ = std::async(std::launch::async, [file, count = departureRoster_.size()] { return sh3::patrol::readScoreImage(file, count); });
            nativeMessage_.clear();
            return;
        }
    }
    if (!scoreImage_) return;

    ImGui::TextWrapped(l10n::textCheckEachCaptainRowReturnGmt(), dateText(scoreDate_).c_str());
    for (size_t i = 0; i < scoreRows_.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextUnformatted(captainLabel(i).c_str());
        ImGui::SameLine();
        const auto label = [&](int index) {
            if (index < 0) return std::string(l10n::textSelectRow());
            const auto& item = scoreImage_->rows[index];
            return std::to_string(index+1) + " · " + sh3::patrol::scoreCaptainLabel(item.captain) +
                " · " + std::to_string(item.score.merchantTonnage) + l10n::textTonnesSlash() +
                std::to_string(item.score.warshipTonnage) + l10n::textTonnesSeparator() + points(item.score.renownHundredths);
        };
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##score", label(scoreRows_[i]).c_str())) {
            for (int j = 0; j < static_cast<int>(scoreRows_.size()); ++j) {
                if (ImGui::Selectable(label(j).c_str(), scoreRows_[i] == j)) {
                    const auto previous = std::find(scoreRows_.begin(), scoreRows_.end(), j);
                    if (previous != scoreRows_.end()) *previous = scoreRows_[i];
                    scoreRows_[i] = j;
                    if (scoreRows_.size() == 2) scoreRows_[1-i] = 1-j;
                    previewUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                }
            }
            ImGui::EndCombo();
        }
        bool lost = (lostBoats_ & (1u << i)) != 0;
        if (ImGui::Checkbox(l10n::textBoatLostLabel(), &lost)) lostBoats_ ^= 1u << i;
        ImGui::PopID();
    }
    if (scoreReady() && ImGui::Button(l10n::textSaveResultsSendGuests())) saveScores(local);
}

bool CareerPanel::scoreReady() const {
    if (!scoreImage_ || scoreRows_.size() < 2 || scoreRows_.size() != scoreImage_->rows.size() ||
        scoreRows_.size() != departureRoster_.size()) return false;
    for (size_t i = 0; i < scoreRows_.size(); ++i)
        if (std::count(scoreRows_.begin(), scoreRows_.end(), static_cast<int>(i)) != 1) return false;
    return true;
}

sh3::patrol::Scoreboard CareerPanel::matchedScores() const {
    const auto score = [&](size_t i) {return scoreImage_->rows[scoreRows_[i]].score;};
    sh3::patrol::Scoreboard scores{score(0), score(1)};
    scores.lostBoats = lostBoats_;
    for (size_t i = 2; i < scoreRows_.size(); ++i) scores.others.push_back(score(i));
    return scores;
}

void CareerPanel::notify(std::wstring text, int seconds) {
    notice_ = std::move(text);
    noticeUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
}

void CareerPanel::saveScores(sh3::patrol::Exchange local) {
    if (!scoreReady() || scoreImageJournal_ != nativeJournal_ ||
        !nativeStartup_.appliedFor(local) || local.scores) return;
    if (local.returnDate.empty()) local.returnDate = scoreDate_;
    local.scores = matchedScores();
    try {
        sh3::patrol::recordScores(nativeJournal_.parent_path(), local);
    } catch (const std::exception& error) {
        logPatrol(std::string("scores_save_failed ") + error.what());
        throw;
    }
    logPatrol("scores_saved host_row=" + std::to_string(scoreRows_.front() + 1) + " date=" + local.returnDate);
    nativeReturn_ = std::move(local);
    scoreImage_.reset();
    nativeMessage_.clear();
    notify(l10n::overlayResultsSavedHoldTabReview());
}

void CareerPanel::scoreShortcut(bool confirm, bool automatic) {
    const auto local = nativeExchange();
    if (!local || guest_ || fleetLog_.closing || local->date.empty() || !nativeStartup_.appliedFor(*local) || local->scores) return;
    try {
        if (confirm) {
            if (scoreReady() && std::chrono::steady_clock::now() < previewUntil_) {
                saveScores(*local);
            } else if (scoreReady()) {
                logPatrol("scores_preview_reopened");
                previewUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            } else {
                logPatrol("scores_confirmation_blocked");
                notify(l10n::overlayCheckTableUnderCareer());
            }
            return;
        }
        if (scoreReading_.valid()) return;
        scoreDate_ = local->returnDate.empty() ? lastPatrolDate_ : local->returnDate;
        if (scoreDate_.empty()) {
            logPatrol("scores_date_missing");
            notify(l10n::overlayNoGameDateThisPatrol());
            return;
        }
        scoreImage_.reset();
        scoreRows_.clear();
        automaticCapture_ = automatic;
        if (!automatic || lastAutoError_.empty()) {
            logPatrol(std::string("scores_read source=") + (automatic ? "auto" : "F8") + " date=" + scoreDate_);
        }
        scoreImageJournal_ = nativeJournal_;
        scoreReading_ = std::async(std::launch::async, [pid = nativePid_, count = departureRoster_.size()] { return sh3::patrol::readScoreWindow(pid, count); });
    } catch (const std::exception& error) {
        nativeMessage_ = error.what();
        notify(l10n::overlayResultsErrorSeeCareer());
    }
}

void CareerPanel::updateScores() {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    const auto local = nativeExchange();
    // A replacement sh3.exe cannot supply results for the crashed process.
    const bool active = nativePid_ && nativePid_ == departurePid_ && local && !local->date.empty() &&
        nativeStartup_.appliedFor(*local) && !local->scores;
    if (active && nativeInMission_ && nativeDate_ >= local->date) lastPatrolDate_ = nativeDate_;
    if (scoreReading_.valid()) {
        if (scoreReading_.wait_for(seconds(0)) != std::future_status::ready) return;
        const bool current = active && scoreImageJournal_ == nativeJournal_;
        try {
            auto image = scoreReading_.get();
            if (!current) return;
            wchar_t name[128]{};
            GetPrivateProfileStringW(L"Multiplayer", L"LANName", L"", name,
                                     static_cast<DWORD>(std::size(name)), (cfgPath_ / "main.cfg").c_str());
            scoreRows_.assign(image.rows.size(), -1);
            scoreRows_.front() = sh3::patrol::findScoreRow(image, name);
            if (scoreRows_.size() == 2 && scoreRows_[0] >= 0) scoreRows_[1] = 1-scoreRows_[0];
            else for (size_t i = 0; i < scoreRows_.size(); ++i) {
                const auto& player = departureRoster_[i].profile;
                if (!player || scoreRows_[i] >= 0) continue;
                const auto& utf8 = player->name;
                wchar_t nickname[64]{};
                if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.c_str(), -1, nickname, 64)) {
                    const int index = sh3::patrol::findScoreRow(image, nickname);
                    if (std::find(scoreRows_.begin(), scoreRows_.end(), index) == scoreRows_.end()) scoreRows_[i] = index;
                }
            }
            scoreImage_ = std::move(image);
            lastAutoError_.clear();
            logPatrol("scores_preview host_row=" + std::to_string(scoreRows_.front() + 1));
            previewUntil_ = now + seconds(20);
            if (!scoreReady()) notify(l10n::overlayMatchPlayerRowsUnderCareer());
            nativeMessage_.clear();
        } catch (const std::exception& error) {
            if (current && (!automaticCapture_ || lastAutoError_ != error.what())) {
                logPatrol(std::string(automaticCapture_ ? "scores_auto_failed " : "scores_read_failed ") + error.what());
                if (automaticCapture_) lastAutoError_ = error.what();
            }
            if (current && !automaticCapture_) {
                nativeMessage_ = error.what();
                notify(l10n::overlayTableUnreadableCtrlShiftF8());
            }
        }
        return;
    }
    if (combat_) return; // Screen import is opt-in for journal patrols.
    // Never sample the desktop. Watch only the attached game after its clock disappears or return is recorded.
    if (!active || !nativePid_ || scoreImage_ || lastPatrolDate_.empty() ||
        (nativeInMission_ && local->returnDate.empty()) || now < nextCapture_) return;
    DWORD owner = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &owner);
    if (owner != nativePid_) return;
    nextCapture_ = now + seconds(3);
    scoreShortcut(false, true);
}

void CareerPanel::overlay(OverlayContent& content, bool tab) const {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    const bool preview = !fleetLog_.closing && scoreReady() && now < previewUntil_;
    if (tab && !preview) {
        const auto offer=nativeReturn_ ? nativeReturn_ : nativeExchange();
        const auto& board=offer && offer->scores ? *offer->scores : fleetLog_.scores();
        if (offer && board.journal && (nativeReturn_ || (combat_ && nativeStartup_.appliedFor(*offer)))) {
            content={};
            content.score=content.patrol=content.orders=content.combat=true;
            content.caption=progressText(*offer);
            content.count=static_cast<int>(board.size());
            const auto row=[&](int i,const sh3::patrol::Score& s) {
                content.rows[i]={L"",std::to_wstring(s.merchantTonnage+s.warshipTonnage),
                    std::to_wstring(s.merchants+s.warships),std::to_wstring(s.merchants),
                    std::to_wstring(s.warships),std::to_wstring(s.planes)};
            };
            for (int i=0;i<content.count;++i) row(i,board.at(i));
            row(content.count,board.total());
            return;
        }
    }
    if (!preview && (!tab || !nativeReturn_ || !nativeReturn_->scores)) {
        if (tab) {
            const auto offer = nativeReturn_ ? nativeReturn_ : nativeExchange();
            if (offer && offer->orders != Orders::none && nativeStartup_.appliedFor(*offer)) {
                content.caption = progressText(*offer);
                content.orders = true;
            }
        }
        if (!tab && !transferNotice_.empty()) {
            content.caption = l10n::display(transferNotice_);
            if (download_.valid()) content.caption += L" " + std::to_wstring(receivedPercent_.load()) + L"%";
        } else if (!tab && preparing()) {
            if (nativeStartup_.peerReady())
                content.caption = guest_ ? l10n::overlayBoatReadySelectClassClickReady() : l10n::overlayAllPanelsReadyReselectClass();
            else content.caption = guest_ ? l10n::overlayWaitingHostConfirmation() : l10n::overlayMissionSelectedWaitingBoats();
        } else if (!tab && now < noticeUntil_) content.caption = l10n::display(notice_);
        return;
    }
    const auto scores = preview ? matchedScores() : *nativeReturn_->scores;
    content = {};
    content.score = content.patrol = true;
    content.caption = preview ? l10n::overlayScorePreviewKeys() : l10n::overlayPatrolResults();
    if (!preview && nativeReturn_->orders == Orders::patrol)
        content.caption = progressText(*nativeReturn_);
    const auto row = [&](int index, const sh3::patrol::Score& value) {
        wchar_t points[24]{};
        swprintf_s(points, L"%.2f", value.renownHundredths / 100.0);
        content.rows[index] = {L"", std::to_wstring(value.merchantTonnage + value.warshipTonnage), L"",
            std::to_wstring(value.merchantTonnage), std::to_wstring(value.warshipTonnage), points};
    };
    content.count = static_cast<int>(scores.size());
    for (int i = 0; i < content.count; ++i) row(i, scores.at(i));
    row(content.count, scores.total());
}

void CareerPanel::drawMultiplayer(HWND window, const PanelGraphics& graphics) {
    try {
        drawNative(window, false, graphics);
    } catch (const std::exception& error) {
        nativeMessage_ = error.what();
        ImGui::TextWrapped("%s", l10n::display(nativeMessage_).c_str());
    }
}

void ReturnPanel::draw(HWND window, bool guest, const std::filesystem::path& logs,
                       const std::filesystem::path& detectedGame) {
    namespace fs = std::filesystem;
    const auto cfg = configDirectory();
    if (cfg.empty()) {
        ImGui::TextWrapped(l10n::textSh3DocumentsFolderNotFound());
        return;
    }
    const auto careers = cfg / "Careers";
    if (game_.empty()) game_ = detectedGame;
    const auto invalidate = [&] {
        plan_.reset();
        notice_.clear();
    };
    const auto inspect = [&] {
        invalidate();
        if (game_.empty() || selected_.empty()) return;
        if (!source_.empty()) {
            plan_ = sh3::patrol::planReturn(selected_, guest, source_, game_, lost_);
            return;
        }
        // Never guess between two careers for the same departure.
        for (const auto& entry : fs::directory_iterator(careers)) {
            if (!entry.is_directory() || !fs::exists(entry.path() / "Patrols_0.cfg")) continue;
            std::optional<sh3::patrol::ReturnPlan> match;
            try {
                match = sh3::patrol::planReturn(selected_, guest, entry.path(), game_, lost_);
            } catch (const std::exception&) {
                continue;
            }
            if (plan_) {
                plan_.reset();
                notice_ = l10n::textMultipleCareersMatchSelectOriginalSave();
                return;
            }
            plan_ = std::move(match);
        }
        if (plan_)
            source_ = plan_->source;
        else
            notice_ = l10n::textSelectOriginalPatrols0CfgVerify();
    };
    try {
        bool refresh = ImGui::Button(l10n::textLatestReport()) || !opened_;
        opened_ = true;
        if (refresh) {
            selected_.clear();
            fs::file_time_type latest = fs::file_time_type::min();
            for (const auto& dir : {logs, logs.parent_path().parent_path() / "v28" / "logs",
                                    logs.parent_path().parent_path() / "v27" / "logs",
                                    logs.parent_path().parent_path() / "v26" / "logs"}) {
                if (!fs::is_directory(dir)) continue;
                for (const auto& child : fs::directory_iterator(dir)) {
                    const auto file = child.path() / "results.state";
                    if (child.path().filename().u8string().rfind(guest ? "guest-" : "host-", 0) ||
                        !fs::is_regular_file(file) || fs::last_write_time(file) <= latest)
                        continue;
                    latest = fs::last_write_time(file);
                    selected_ = child.path();
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(l10n::textSelectResultsState())) {
            const auto file = selectFile(window, FileMode::results, logs);
            if (!file.empty()) {
                selected_ = file.parent_path();
                refresh = true;
            }
        }
        if (refresh) {
            source_.clear();
            lost_ = false;
            invalidate();
        }
        if (selected_.empty()) {
            ImGui::TextWrapped(l10n::textConfirmScoresHostOrSelectResults());
            return;
        }
        ImGui::TextWrapped("%s", selected_.filename().u8string().c_str());
        if (ImGui::Button(l10n::textLocateSh3Exe())) {
            const auto file = selectFile(window, FileMode::game, game_);
            if (!file.empty()) {
                game_ = file.parent_path();
                refresh = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(l10n::textSelectCareer())) {
            const auto path = selectFile(window, FileMode::patrol, careers);
            if (!path.empty()) {
                if (!fs::equivalent(path.parent_path().parent_path(), careers))
                    throw std::runtime_error(l10n::textSelectPatrols0CfgFromDocuments());
                source_ = path.parent_path();
                refresh = true;
            }
        }
        if (game_.empty()) {
            ImGui::TextWrapped(l10n::textLocateSh3ExeLoadAwardsFlotilla());
            return;
        }
        if (ImGui::Checkbox(l10n::textMyBoatLostOlderReports(), &lost_)) refresh = true;
        if (refresh || (plan_ == std::nullopt && notice_.empty())) inspect();
        if (plan_) {
            const auto& p = *plan_;
            ImGui::SeparatorText(l10n::textPersonalResults());
            ImGui::TextWrapped("%s   /   %s   /   %s GMT", p.source.filename().u8string().c_str(), p.boat.c_str(),
                               dateText(p.end).c_str());
            ImGui::TextWrapped(l10n::textGrid(), p.grid.c_str(),
                               p.seconds < 0        ? l10n::textNotReached()
                               : p.seconds == 86400 ? l10n::textPatrolComplete()
                                                    : l10n::textReachedPatrolIncomplete());
            ImGui::TextWrapped(l10n::textMerchantTonnageTWarshipsT(), p.score.merchantTonnage,
                               p.score.warshipTonnage);
            if (p.score.planes) ImGui::Text(l10n::combatPlanesCount(),p.score.planes);
            if (p.counts.merchant || p.counts.warship)
                ImGui::Text(l10n::combatCredit(),p.counts.merchant,p.counts.warship);
            ImGui::TextWrapped(l10n::textRenownBalance(), p.score.renownHundredths / 100., p.balance);
            ImGui::TextWrapped(l10n::textAwardsFollowCoopRulesThresholdsBasic());
            ImGui::TextWrapped(l10n::textNewCaptainAwardsCrew(), p.medals, p.crew);
            ImGui::TextWrapped(l10n::textUBoatBadgesIronCrosses2Nd(), p.badges, p.crosses);
            if (p.lost)
                ImGui::TextWrapped(l10n::textReplacementBoatKeepsSameClassCrew(),
                                   p.replacement.c_str());
            ImGui::SeparatorText(l10n::textNextDeparture());
            ImGui::TextWrapped("%s   ·   %s GMT   ·   %s", p.name.c_str(), dateText(p.nextDate).c_str(),
                               p.nextGrid.c_str());
            if (fs::exists(p.source.parent_path() / p.name)) {
                ImGui::TextWrapped(l10n::textThisContinuationAlreadyExistsResultsCannot());
            } else {
                ImGui::TextWrapped(
                    l10n::textCloseSh3SeparateCareerWillBe());
                if (ImGui::Button(l10n::textCreateContinuationSh3())) {
                    if (!sh3::gameProcesses().empty()) throw std::runtime_error(l10n::textCloseSh3First());
                    sh3::patrol::applyReturn(p);
                    notice_ = l10n::textCopyCreatedSh3Select() + p.name + l10n::textBeforeMissionSuffix();
                }
            }
        }
    } catch (const std::exception& e) {
        notice_ = e.what();
    }
    if (!notice_.empty()) ImGui::TextWrapped("%s", l10n::display(notice_).c_str());
}

void CareerPanel::draw(HWND window, const PanelGraphics& graphics, ReturnPanel& returns) {
    if (!ImGui::BeginTabBar("careerTabs")) return;
    if (ImGui::BeginTabItem(l10n::departureTab())) {
        try {
            drawNative(window, true, graphics);
        } catch (const std::exception& error) {
            nativeMessage_ = error.what();
            ImGui::TextWrapped("%s", l10n::display(nativeMessage_).c_str());
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(l10n::returnTab())) {
        returns.draw(window,guest_,directory_.parent_path() / "logs",gamePath_);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}
