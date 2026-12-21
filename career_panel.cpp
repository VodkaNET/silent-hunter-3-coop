#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "career_panel.h"
#include "game_overlay.h"
#include "lan_transport.h"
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
    case FileMode::careerSave: dialog.lpstrFilter = L"Сохранение карьеры (*.psc)\0*.psc\0"; break;
    case FileMode::game: dialog.lpstrFilter = L"Silent Hunter III (sh3.exe)\0sh3.exe\0"; break;
    case FileMode::patrol: dialog.lpstrFilter = L"Журнал карьеры (Patrols_0.cfg)\0Patrols_0.cfg\0"; break;
    case FileMode::results: dialog.lpstrFilter = L"Итоги похода (results.state)\0results.state\0"; break;
    case FileMode::scoreImage: dialog.lpstrFilter = L"Снимок экрана (*.png;*.jpg;*.jpeg;*.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0"; break;
    case FileMode::openArchive:
    case FileMode::saveArchive:
        dialog.lpstrFilter = L"Кампания CO-OP (*.state)\0*.state\0";
        dialog.lpstrDefExt = L"state";
        break;
    }
    dialog.lpstrFile = file;
    dialog.nMaxFile = static_cast<DWORD>(std::size(file));
    dialog.lpstrInitialDir = initial.empty() ? nullptr : initial.c_str();
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    const bool saving = mode == FileMode::saveArchive;
    dialog.Flags |= saving ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST;
    if (saving ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog)) return file;
    if (CommDlgExtendedError()) throw std::runtime_error("Не удалось открыть окно выбора файла.");
    return {};
}

} // namespace sh3::ui

namespace {

using sh3::career::Manifest;
using sh3::career::Result;
using sh3::career::Totals;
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

template<size_t Size> void setText(std::array<char, Size>& buffer, const std::string& text) {
    std::snprintf(buffer.data(), buffer.size(), "%s", text.c_str());
}

std::string renownText(std::int64_t tenths) {
    return std::to_string(tenths / 10) + "," + std::to_string(tenths % 10);
}

std::optional<int> renownValue(std::string_view text) {
    if (text.empty()) return {};
    int tenths = 0;
    size_t i = 0;
    for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
        tenths = tenths * 10 + text[i] - '0';
        if (tenths > 1000000) return {};
    }
    if (i == 0) return {};
    tenths *= 10;
    if (i == text.size()) return tenths;
    if (i + 2 == text.size() && (text[i] == ',' || text[i] == '.') && text[i + 1] >= '0' && text[i + 1] <= '9') {
        return tenths + text[i + 1] - '0';
    }
    return {};
}

void showTotals(const char* role, const Totals& totals) {
    ImGui::Text("%s  ·  %lld т  ·  %s заслуг", role, static_cast<long long>(totals.tonnage),
                renownText(totals.renownTenths).c_str());
}

void beginSetup() {
    ImGui::SetNextWindowSize({580, 640}, ImGuiCond_Appearing);
    ImGui::OpenPopup("Кампания CO-OP");
}

void realismOptions(int& mask, const std::filesystem::path& file) {
    constexpr int normal = (1 << 0) | (1 << 2) | (1 << 5) | (1 << 9) | (1 << 10);
    bool shared = mask >= 0;
    if (ImGui::Checkbox("Общие настройки реализма", &shared)) {
        mask = shared ? sh3::realism::read(file).value_or(-1) : -1;
        if (shared && mask < 0) ImGui::OpenPopup("realismReadError");
    }
    bool failed = false;
    if (mask >= 0 && ImGui::TreeNode("Настроить реализм")) {
        if (ImGui::SmallButton("Прочитать текущие настройки SH3")) {
            if (const auto current = sh3::realism::read(file)) mask = *current;
            else failed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Все включены")) mask = (1 << sh3::realism::options.size()) - 1;
        ImGui::SameLine();
        if (ImGui::SmallButton("Обычные")) mask = normal;
        if (ImGui::BeginTable("realism", 2, ImGuiTableFlags_SizingStretchSame)) {
            for (size_t i = 0; i < sh3::realism::options.size(); ++i) {
                ImGui::TableNextColumn();
                const auto bit = 1 << i;
                bool checked = (mask & bit) != 0;
                if (ImGui::Checkbox(sh3::realism::options[i].label, &checked)) mask ^= bit;
            }
            ImGui::EndTable();
        }
        ImGui::TreePop();
    }
    if (failed) ImGui::OpenPopup("realismReadError");
    if (ImGui::BeginPopup("realismReadError")) {
        ImGui::TextUnformatted("Не удалось прочитать все 17 параметров [Current] в GameplaySettings.cfg.");
        ImGui::TextUnformatted("Сохрани настройки реализма в SH3 и повтори попытку.");
        ImGui::EndPopup();
    }
}

} // namespace

void CareerPanel::ReportFields::draw(const char* role) {
    ImGui::PushID(role);
    ImGui::TextUnformatted(role);
    ImGui::SetNextItemWidth(95);
    ImGui::InputInt("Тоннаж", &tonnage, 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(95);
    ImGui::InputTextWithHint("Заслуги", "0,0", renown.data(), renown.size());
    ImGui::Checkbox("Указать число судов по типам", &hasCounts);
    if (hasCounts) {
        ImGui::SetNextItemWidth(65);
        ImGui::InputInt("Торговые", &counts.merchant, 0);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(65);
        ImGui::InputInt("Боевые", &counts.warship, 0);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(65);
        ImGui::InputInt("Прочие", &counts.other, 0);
    }
    ImGui::PopID();
}

void CareerPanel::ReportFields::set(const Result& value) {
    tonnage = value.tonnage;
    setText(renown, renownText(value.renownTenths));
    hasCounts = value.ships.has_value();
    counts = value.ships.value_or(sh3::career::ShipCounts{});
}

std::optional<Result> CareerPanel::ReportFields::read(bool requireRenown) const {
    const auto amount = !requireRenown && renown[0] == '\0' ? std::optional<int>{0} : renownValue(renown.data());
    if (!amount) return {};
    const Result value{tonnage, *amount, hasCounts ? std::optional{counts} : std::nullopt};
    return sh3::career::validResult(value) ? std::optional<Result>{value} : std::nullopt;
}

CareerPanel::CareerPanel(std::filesystem::path directory, const sh3::LanSettings& room)
    : directory_(std::move(directory)), file_(directory_ / "campaign.state"), cfgPath_(configDirectory()), guest_(!room.host()), room_(room) {
    try {
        if (!guest_) campaign_ = sh3::career::load(file_);
    } catch (const std::exception& error) {
        fileError_ = true;
        message_ = error.what();
    }
}

void CareerPanel::logPatrol(const std::string& line) const {
    if (nativeJournal_.empty()) return;
    using namespace std::chrono;
    std::ofstream out(nativeJournal_.parent_path() / "patrol.log", std::ios::app);
    out << duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()
        << ' ' << line.substr(0, line.find_first_of("\r\n")) << '\n';
}

void CareerPanel::resetReports() {
    hostFields_ = {};
    guestFields_ = {};
    submitted_.reset();
    hostReport_.reset();
    returnDate_ = {};
    outcome_ = 0;
    gameDate_.clear();
}

std::string CareerPanel::captainLabel(size_t i) const {
    const auto& roster = !nativeReturn_ && !scoreImage_ ? roomRoster_ : departureRoster_;
    const auto name = i < roster.size() && roster[i].profile ? roster[i].profile->name :
                      !i ? hostName_ : i == 1 ? guestName_ : "Гость";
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
        nativeMessage_ = "Выбор миссии изменился. Ожидаю подготовленный поход в LAN.";
    }
    if (!match || autoAttempted_ || !sharing_ || !peerInstalled_ || peerError_ || fleet_.empty() ||
        !nativePeer_ || !sh3::patrol::samePatrol(*local, *nativePeer_) || !local->returnDate.empty() ||
        state == sh3::patrol::State::waiting) return;
    try {
        armHost(*local, true);
    } catch (const std::exception& error) {
        nativeMessage_ = error.what();
        notify(L"Проверь подготовку лодок в панели");
    }
}

namespace {
using sh3::career::Orders;
std::wstring progressText(const sh3::patrol::Exchange& offer) {
    const auto& p = offer.progress;
    const std::wstring name(offer.grid.begin(), offer.grid.end());
    if (p.seconds == sh3::career::patrolSeconds) return name + L" · Обе задачи выполнены";
    const bool finished = !offer.returnDate.empty();
    if (p.seconds < 0) return name + (finished ? L" · Квадрат не достигнут" :
        p.located ? L" · Выйти в квадрат · 0 / 24 ч" : L" · Жду позицию хоста · 0 / 24 ч");
    wchar_t line[120]{};
    swprintf_s(line, L"%s · Вход засчитан · %02d:%02d:%02d / 24 ч · %s", name.c_str(),
        p.seconds/3600, p.seconds/60%60, p.seconds%60,
        finished ? L"Не завершён" : !p.located ? L"нет позиции" : p.inside ? L"в зоне" : L"пауза");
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
            if (seconds == sh3::career::patrolSeconds) notify(L"Патруль выполнен · 24 часа");
            else if (watch_.progress.seconds < 0) notify(L"Квадрат достигнут · начало патруля");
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
    if (event == sh3::patrol::StationEvent::completed) notify(L"Патруль выполнен · 24 часа");
    else if (event == sh3::patrol::StationEvent::entered) notify(L"Вход в район · идёт отсчёт");
    else if (event == sh3::patrol::StationEvent::exited) notify(L"Выход из района · отсчёт приостановлен");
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
        nativeMessage_ = "Подготовка профилей остановлена. Хост может запустить её снова.";
    }
    updateLobby();
    nativeState = nativeStartup_.status();
    if (guest_) {
        try {
            const bool waitingForFiles = sharing_ && (!nativePeer_ || seedId_ != nativePeer_->id ||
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
    if (guest_) {
        remote_ = sh3::career::decodeHost(received);
        if (!remote_) return;
        const auto mission = sh3::career::missionName(remote_->mission);
        if (lastMission_ != mission) {
            lastMission_ = mission;
            preparedMission_.clear();
            resetReports();
            message_.clear();
        }
    } else {
        request_ = sh3::career::decodeGuest(received);
        if (campaign_ && campaign_->underway && live.missionTime.size() >= 16) {
            const auto time = dateDigits(std::string_view(live.missionTime).substr(0, 16));
            if (sh3::career::validDate(time) && time >= campaign_->next.date) gameDate_ = time;
        }
    }
}

const sh3::career::GuestUpdate* CareerPanel::matchingGuest() const {
    if (!campaign_ || !request_) return nullptr;
    const auto& m = campaign_->next;
    return request_->campaign == m.id && request_->patrol == m.patrol && request_->revision == m.revision &&
        (campaign_->guestId.empty() || request_->identity == campaign_->guestId) ? &*request_ : nullptr;
}

std::optional<sh3::career::PortView> CareerPanel::score() const {
    if (guest_) {
        if (!remote_ || (!remote_->guestId.empty() && remote_->guestId != identity_)) return {};
        auto state = *remote_;
        if (state.underway && submitted_) state.guestReport = submitted_;
        return state;
    }
    if (!campaign_) return {};
    auto state = sh3::career::view(*campaign_);
    if (state.underway) {
        state.hostReport = hostReport_;
        if (const auto* guest = matchingGuest()) state.guestReport = guest->report;
    }
    return state;
}

std::string CareerPanel::outgoing() const {
    if (guest_ && sharing_ && nativePeer_ && !transferError_.empty() && seedId_ != nativePeer_->id)
        return "E10 " + nativePeer_->id;
    if ((!guest_ && nativeEnabled_) || (guest_ && nativePeer_)) {
        if (const auto native = nativeExchange()) {
            auto frame = sh3::patrol::encode(*native);
            if (!sharing_ || frame.empty()) return frame;
            if (guest_ && seedId_ != native->id) return {};
            if (guest_ && !transferError_.empty()) return "F10 " + frame;
            if (guest_ && guestChoosing_) return "B10 " + native->id;
            return (guest_ && missionRevision_ == native->revision ? "M10 " : "C10 ") + frame;
        }
        return {};
    }
    if (roomRoster_.size() > 2) return {};
    if (!guest_) {
        const auto state = score();
        return state ? sh3::career::encode(*state) : std::string{};
    }
    if (!remote_ || identity_.empty() ||
        (!remote_->guestId.empty() && remote_->guestId != identity_)) return {};
    return sh3::career::encode(sh3::career::GuestUpdate{identity_, remote_->mission.id, remote_->mission.patrol,
        preparedMission_ == sh3::career::missionName(remote_->mission), submitted_, remote_->mission.revision});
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
            if (port_->after) throw std::runtime_error("Для приказа выбери запись до похода.");
            nativeMission_ = port_->mission;
            nativeMission_->id = id;
        } else nativeMission_ = sh3::career::importSave(nativeSource_, id).next;
        if (!sh3::career::station(nativeMission_->grid))
            throw std::runtime_error("Неизвестный квадрат патрулирования " + nativeMission_->grid +
                                     ". Проверь приказ в сохранении хоста.");
    } else {
        nativeMission_.reset();
        multiplayerId_ = sh3::newRoomCode();
    }
    nativeEnabled_ = true;
    watch_ = {};
    departureRoster_.clear();
    nativeReturn_.reset();
    scoreImage_.reset();
    scoreRows_.clear();
    installedGuest_.reset();
    nativeNeedsNewRevision_ = false;
    nativeMessage_.clear();
}

void CareerPanel::importBoat(HWND window, bool share) {
    const auto source = selectFile(window, FileMode::careerSave,
                                   cfgPath_.empty() ? cfgPath_ : cfgPath_ / "Careers");
    if (source.empty()) return;
    if (share) {
        const auto folder = source.parent_path().parent_path();
        if (cfgPath_.empty() || !std::filesystem::equivalent(folder.parent_path(), cfgPath_ / "Careers"))
            throw std::runtime_error("Выбери сохранение из Документы / SH3 / data / cfg / Careers.");
        sh3::career::importSave(source, "123456789ABC");
    }
    loadBoat(source);
    if (share) startSharing();
    else {
        if (!guest_) selectNativeMode(false);
        nativeMessage_ = "Профиль лодки импортирован.";
    }
}

void CareerPanel::loadBoat(const std::filesystem::path& source) {
    auto boat = sh3::patrol::readBoat(source);
    const sh3::patrol::Exchange sample{"123456789ABC", 1, "193909011040", "AL36", false, false, boat};
    const auto payload = sh3::patrol::encode(sample);
    if (payload.empty() || payload.size() > 640) {
        throw std::runtime_error("Комплектация лодки слишком велика для обмена по LAN.");
    }
    auto loadout = sh3::career::readSavedLoadout(source);
    boatStamp_ = std::filesystem::last_write_time(source);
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
    lastScannedSave_.clear();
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
    sh3::career::installMission(prepared, gamePath_, german_ ? "German" : "English", &second,
                                port_ ? port_->patrolFolder() : nativeSource_, additional);
    freezeFleet();
    departurePacket_ = sh3::share::packMission(gamePath_, prepared, german_);
    if (publisher_) publisher_->setMission(prepared.revision, departurePacket_);
    nativeMission_ = std::move(prepared);
    nativeNeedsNewRevision_ = false;
    installedGuest_ = nativePeer_->boat;
    nativeMessage_ = sharing_ ? "" : "Миссия установлена. Создай её в штатном LAN-лобби.";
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
                transferNotice_ = revision ? L"Установка миссии…" : L"Установка карьеры…";
                return;
            }
        }
        if (needMission && fleet_.empty()) {
            shareText_ = "Жду профили остальных лодок.";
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
                    lastScannedSave_ = sh3::share::latestSave(seedRoot_, false);
                    if (!lastScannedSave_.empty()) lastScannedStamp_ = std::filesystem::last_write_time(lastScannedSave_);
                    nativeBoat_ = host.boat;
                    guestChoosing_ = true;
                } else {
                    loadBoat(save);
                    seedRoot_ = save.parent_path().parent_path();
                    lastScannedSave_ = save;
                    lastScannedStamp_ = boatStamp_;
                    guestChoosing_ = *nativeBoat_ == host.boat;
                }
                seedId_ = host.id;
                shareText_ = guestChoosing_ ? "Карьера доступна. Выбери свою лодку." :
                                              "Твоя сохранённая лодка отправлена хосту.";
                notify(L"Карьера доступна · " + seedRoot_.filename().wstring());
            } else if (needMission && nativeBoat_) {
                sh3::share::installMission(packet, gamePath_, host, *nativeBoat_, fleet_);
                verifiedLobby_ = false;
                lobbyGrid_.clear();
                departurePacket_ = std::move(packet);
                missionRevision_ = revision;
                shareText_ = "Миссия установлена. Войди в LAN-лобби SH3.";
                notify(L"Миссия установлена · открой LAN");
            }
            transferError_.clear();
            return;
        }
        if (now < retryAt_) return;
        if ((needMission || needSeed) && gamePath_.empty()) {
            shareText_ = "Запусти SH3 для проверки комплектации и установки миссии.";
            return;
        }
        if (needSeed && (cfgPath_.empty() || !std::filesystem::is_directory(cfgPath_))) {
            shareText_ = "Запусти SH3 один раз, чтобы игра создала папку документов.";
            return;
        }
        if (needSeed || needMission) {
            transferId_ = host.id;
            transferRevision_ = revision;
            transferNotice_ = revision ? L"Получение миссии…" : L"Загрузка карьеры…";
            receivedPercent_ = 0;
            download_ = std::async(std::launch::async, [room = room_, id = host.id, revision, this] {
                return sh3::share::fetch(room, id, revision, receivedPercent_);
            });
            return;
        }
        if (host.armed || !host.returnDate.empty() || nativeStartup_.appliedFor(host) || now < scanAt_) return;
        scanAt_ = now + seconds(1);
        const auto save = sh3::share::latestSave(seedRoot_, false);
        if (save.empty()) return;
        const auto stamp = std::filesystem::last_write_time(save);
        if ((save != lastScannedSave_ || stamp != lastScannedStamp_) &&
            std::filesystem::file_time_type::clock::now() - stamp > seconds(1)) {
            const auto prior = nativeBoat_;
            loadBoat(save);
            lastScannedSave_ = save;
            lastScannedStamp_ = boatStamp_;
            guestChoosing_ = false;
            if (!prior || !(*prior == *nativeBoat_)) missionRevision_ = 0;
            transferError_.clear();
            shareText_ = "Новый профиль лодки отправлен хосту.";
            notify(L"Лодка обновлена · профиль отправлен");
        }
    } catch (const std::exception& error) {
        transferNotice_.clear();
        transferError_ = error.what();
        // Retrying a conflicting local save would re-download the entire archive indefinitely.
        retryAt_ = installing && needSeed ? steady_clock::time_point::max() : now + seconds(6);
        notify(L"Ошибка обмена · см. «Карьера»");
    }
}

void CareerPanel::drawShare() {
    if (!seedRoot_.empty()) ImGui::Text("Карьера · %s", seedRoot_.filename().u8string().c_str());
    if (guest_) {
        if (!transferNotice_.empty()) {
            const auto status = sh3::patrol::scoreCaptainLabel(transferNotice_);
            ImGui::TextUnformatted(status.c_str());
            if (download_.valid()) ImGui::ProgressBar(receivedPercent_.load() / 100.f);
        } else if (!shareText_.empty()) ImGui::TextWrapped("%s", shareText_.c_str());
        if (!transferError_.empty()) ImGui::TextWrapped("%s", transferError_.c_str());
    } else {
        const auto local = nativeExchange();
        for (size_t i = 1; local && i < roomRoster_.size(); ++i) {
            if (roomRoster_[i].career == "B10 " + local->id)
                ImGui::TextWrapped("%s · выбирает оснащение в карьере", captainLabel(i).c_str());
        }
        const bool synced = local && nativePeer_ && sh3::patrol::samePatrol(*local, *nativePeer_);
        ImGui::TextWrapped("%s", peerError_ ? "Гость сообщил об ошибке установки. Подробности на его панели." : !synced ? "Жду установку карьеры и выбор лодок у гостей." : !installedGuest_ ?
            "Профили получены. Сверь рубки и радары перед созданием миссии." :
            peerInstalled_ ? "Все гости подтвердили установку миссии." : "Жду установку миссии у гостей.");
    }
}

void CareerPanel::playerNames(std::string host, std::string guest) {
    hostName_ = std::move(host);
    guestName_ = std::move(guest);
}

void CareerPanel::drawBoat(const PanelGraphics& graphics) {
    const auto& boat = *nativeBoat_;
    if (specsGame_ != gamePath_ || specsType_ != boat.type || previewEquipment_ != boat.equipment) {
        specsGame_ = gamePath_;
        specsType_ = boat.type;
        specs_ = sh3::career::boatSpecs(gamePath_, boat.type);
        boatImage_ = {};
        previewEquipment_ = boat.equipment;
        previewLayers_.clear();
        if (!specs_.preview.empty() && boatImage_.loadTga(graphics, specs_.preview)) {
            previewLayers_ = sh3::career::boatLayers(gamePath_, boat.type, boat.equipment);
            const auto atlas = gamePath_ / "data/Menu/Data/Damage";
            if (!previewLayers_.empty()) {
                towerImage_.loadTga(graphics, atlas / "Coning.tga");
                gunImage_.loadTga(graphics, atlas / "Guns.tga");
            }
        }
    }
    constexpr ImVec4 accent{.42f, .81f, .77f, 1};
    ImGui::BeginChild("boatSummary", {0,0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::TextColored(accent, "%s   /   Тип %s", boat.name.c_str(), boat.type.c_str() + 6);
    ImGui::SameLine();
    ImGui::TextDisabled("·  %s", nativeSource_.filename().u8string().c_str());
    if (boatImage_.id()) {
        const float width = ImGui::GetContentRegionAvail().x;
        // The barracks layout uses a 1024-wide hull, with its bottom-origin reference at 605.
        const float unit = width / 1024.f;
        const float top = previewLayers_.empty() ? 8.f : 74.f;
        const float height = (top + 140.f) * unit;
        const auto start = ImGui::GetCursorScreenPos();
        auto& draw = *ImGui::GetWindowDrawList();
        const auto point = [&](float x, float y) {
            return ImVec2{start.x + x * unit, start.y + (top + y) * unit};
        };
        draw.AddRectFilled(start, {start.x+width,start.y+height}, IM_COL32(29,43,47,255), 6.f);
        draw.AddImage(boatImage_.id(), point(0,0), point(1024,128));
        for (const auto& layer : previewLayers_) {
            const auto image = layer.tower ? towerImage_.id() : gunImage_.id();
            if (!image) continue;
            const auto& pos = layer.position;
            const auto& uv = layer.crop;
            draw.AddImage(image, point(pos[0],605-pos[1]), point(pos[0]+pos[2],605-pos[1]+pos[3]),
                          {uv[0],uv[1]}, {uv[0]+uv[2],uv[1]+uv[3]});
        }
        ImGui::Dummy({width,height});
    } else if (gamePath_.empty()) {
        ImGui::TextDisabled("Запусти SH3 для просмотра миниатюры и характеристик.");
    }
    const auto field = [](const char* title, const std::string& value) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", title);
        ImGui::TextWrapped("%s", value.empty() ? "—" : value.c_str());
    };
    const auto units = [](const std::string& value, const char* suffix) {
        return value.empty() ? std::string{} : value + suffix;
    };
    if (ImGui::BeginTable("boatStats", 4, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX)) {
        field("Длина", units(specs_.length, " м"));
        field("Ширина", units(specs_.width, " м"));
        field("Над водой", units(specs_.surface, " уз."));
        field("Под водой", units(specs_.submerged, " уз."));
        field("Макс. глубина", units(specs_.depth, " м"));
        field("Перископная", units(specs_.periscope, " м"));
        field("Торпеды в сейве", nativeLoadout_.torpedoes ? std::to_string(*nativeLoadout_.torpedoes) : "");
        field("Экипаж в сейве", nativeLoadout_.crew ? std::to_string(nativeLoadout_.crew->aboard) : "");
        ImGui::EndTable();
    }
    if (ImGui::TreeNode("Оснащение из сохранения")) {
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
            field("Рубка", gear({0}));
            field("Палубное орудие", gear({1}));
            field("ПВО", gear({2,3,4,5,6}));
            field("Гидроакустика", gear({11,12,13}));
            field("Радар", gear({14}));
            field("Детектор", gear({15}));
            field("Шноркель", gear({9}));
            field("Защита", gear({16,17,18}));
            field("Эмблемы", gear({7,8}));
            ImGui::EndTable();
        }
        ImGui::TextWrapped("В матче торпеды и экипаж выдаёт SH3. Значения из сейва показаны для сверки.");
        ImGui::TreePop();
    }
    ImGui::EndChild();
}

void CareerPanel::choosePort(sh3::patrol::PortSave slot, bool career) {
    if (!slot.error.empty()) throw std::runtime_error(slot.error);
    if (career && guest_ && (!sharing_ || slot.root != seedRoot_ || !nativePeer_ || seedId_ != nativePeer_->id))
        throw std::runtime_error("Выбери запись из полученной карьеры.");
    if (career && !guest_) {
        if (slot.after) throw std::runtime_error("Для приказа выбери запись до похода.");
        const auto current = sh3::patrol::portDeparture(slot.root, gamePath_, slot.index);
        if (!(current.boat == slot.boat) || current.mission.grid != slot.mission.grid || current.mission.date != slot.mission.date)
            throw std::runtime_error("SH3 обновила запись. Снова открой список и проверь лодку.");
        slot = current;
    }
    const auto source = slot.root / (slot.after ? "Careers.cfg" : "Careers_0.cfg");
    const auto loadout = slot.after ? sh3::career::SavedLoadout{} : sh3::career::readSavedLoadout(slot.patrolFolder());
    if (career && guest_) {
        lastScannedSave_ = sh3::share::latestSave(seedRoot_, false);
        if (!lastScannedSave_.empty()) lastScannedStamp_ = std::filesystem::last_write_time(lastScannedSave_);
        if (!nativeBoat_ || !(*nativeBoat_ == slot.boat)) missionRevision_ = 0;
        guestChoosing_ = false;
        transferError_.clear();
        shareText_ = "Портовая комплектация отправлена хосту.";
    }
    nativeLoadout_ = loadout;
    nativeSource_ = source;
    nativeBoat_ = slot.boat;
    port_ = std::move(slot);
    if (career && !guest_) startSharing();
    if (!career && !guest_) selectNativeMode(false);
    nativeMessage_.clear();
}

void CareerPanel::drawPortSelector(bool career) {
    namespace fs = std::filesystem;
    const bool ownCopy = career && guest_;
    if (ImGui::Button("Из базы SH3")) {
        portFolders_.clear();
        portChoices_.clear();
        if (gamePath_.empty()) throw std::runtime_error("Сначала запусти SH3.");
        if (ownCopy) portFolders_.push_back(seedRoot_);
        else if (!cfgPath_.empty() && fs::is_directory(cfgPath_ / "Careers")) {
            for (const auto& entry : fs::directory_iterator(cfgPath_ / "Careers")) {
                if (entry.is_directory() && fs::is_regular_file(entry.path() / "Careers.cfg"))
                    portFolders_.push_back(entry.path());
            }
            std::sort(portFolders_.begin(), portFolders_.end());
        }
        if (portFolders_.empty()) throw std::runtime_error("В документах SH3 нет сохранённых карьер.");
        if (portFolders_.size() == 1) portChoices_ = sh3::patrol::portSaves(portFolders_.front(), gamePath_);
        ImGui::OpenPopup("Портовые сохранения");
    }
    ImGui::SetNextWindowSizeConstraints({360, 0}, {650, 420});
    if (!ImGui::BeginPopup("Портовые сохранения")) return;
    std::optional<sh3::patrol::PortSave> selected;
    std::optional<fs::path> folder;
    ImGui::TextDisabled("%s", career && !guest_ ? "Выбери приказ для отправки карьеры" : "Выбери сохранённую комплектацию");
    for (const auto& root : portFolders_) {
        if (ImGui::SmallButton(root.filename().u8string().c_str())) folder = root;
    }
    ImGui::Separator();
    if (portChoices_.empty()) ImGui::TextDisabled("Выбери карьеру с портовыми записями.");
    for (const auto& slot : portChoices_) {
        ImGui::PushID(&slot);
        const auto& tower = slot.boat.equipment[0];
        const bool locked = career && !guest_ && slot.after;
        const auto caption = slot.root.filename().u8string() + "  ·  " + std::to_string(slot.index + 1) +
            (slot.after ? "  ·  После похода" : "  ·  До похода") + "  " + slot.mission.grid;
        ImGui::BeginDisabled(locked || !slot.error.empty());
        if (ImGui::Selectable(caption.c_str())) selected = slot;
        ImGui::EndDisabled();
        if (!slot.error.empty()) ImGui::TextWrapped("%s", slot.error.c_str());
        else ImGui::TextDisabled("%s  ·  %s  ·  %s  ·  %s", dateText(slot.mission.date).c_str(),
            slot.boat.name.c_str(), tower.substr(tower.find_last_of('/') + 1).c_str(), slot.boat.equipment[14].c_str());
        if (locked) ImGui::TextDisabled("Нет нового приказа. Доступно для обычных миссий.");
        ImGui::PopID();
    }
    ImGui::EndPopup();
    if (folder) {
        portChoices_.clear();
        portChoices_ = sh3::patrol::portSaves(*folder, gamePath_);
    }
    if (selected) choosePort(std::move(*selected), career);
}

void CareerPanel::drawNative(HWND window, bool career, const PanelGraphics& graphics) {
    const auto state = nativeStartup_.status();
    const bool working = state.state == sh3::patrol::State::waiting || state.state == sh3::patrol::State::applied;
    if (!working && (!guest_ || (!career && !sharing_) || (career && sharing_ && nativeBoat_ &&
        nativePeer_ && !nativePeer_->armed && seedId_ == nativePeer_->id && !nativeReturn_))) {
        drawPortSelector(career);
        if (!career || !guest_) ImGui::SameLine();
    }
    if (career && !guest_) {
        ImGui::BeginDisabled(working);
        const bool send = ImGui::Button("Выбрать .psc и отправить карьеру");
        ImGui::EndDisabled();
        if (send) importBoat(window, true);
        if (!sharing_) ImGui::TextWrapped("«Из базы SH3» → карьера → «До похода». Выбор отправит гостям копию всей карьеры. Также можно выбрать морской .psc.");
    }
    if (career && sharing_ && !nativeReturn_) {
        drawShare();
        if (!nativeSource_.empty()) ImGui::TextDisabled("Профиль · %s", (nativeSource_.parent_path().filename() / nativeSource_.filename()).generic_u8string().c_str());
        if (guest_ && nativeBoat_ && nativePeer_ && seedId_ == nativePeer_->id && !working && !nativePeer_->armed) {
            if (guestChoosing_) {
                ImGui::TextWrapped("Выбери свою запись через «Из базы SH3» или загрузи .psc. Пока показана комплектация хоста.");
                if (ImGui::Button("Оставить лодку хоста")) {
                    guestChoosing_ = false;
                    shareText_ = "Подтверждена комплектация хоста.";
                }
                ImGui::SameLine();
            }
            if (ImGui::Button("Выбрать свой .psc")) {
                const auto save = selectFile(window, FileMode::careerSave, seedRoot_);
                if (!save.empty()) {
                    if (!std::filesystem::equivalent(save.parent_path().parent_path(), seedRoot_) ||
                        !std::filesystem::is_regular_file(std::filesystem::path(save).replace_extension(".sav")))
                        throw std::runtime_error("Выбери .psc с парным .sav из полученной карьеры.");
                    const auto latest = sh3::share::latestSave(seedRoot_);
                    const auto stamp = std::filesystem::last_write_time(latest);
                    const auto prior = *nativeBoat_;
                    loadBoat(save);
                    lastScannedSave_ = latest;
                    lastScannedStamp_ = stamp;
                    if (!(prior == *nativeBoat_)) missionRevision_ = 0;
                    guestChoosing_ = false;
                    shareText_ = "Выбранная лодка отправлена хосту.";
                    transferError_.clear();
                }
            }
        }
    }
    if (!career) {
        ImGui::BeginDisabled(working || (guest_ && sharing_));
        const bool chooseBoat = ImGui::Button("Импортировать мою лодку (.psc)");
        ImGui::EndDisabled();
        if (chooseBoat) importBoat(window);
    }
    if (!nativeBoat_) {
        if (career && guest_ && !sharing_) ImGui::TextWrapped("Ожидаю карьеру от хоста.");
        if (!career) ImGui::TextWrapped("Выбери лодку из базы SH3 или из .psc.");
        if (!nativeMessage_.empty()) ImGui::TextWrapped("%s", nativeMessage_.c_str());
        return;
    }
    if (guest_ && career && guestChoosing_) {
        drawBoat(graphics);
        if (!nativeMessage_.empty()) ImGui::TextWrapped("%s", nativeMessage_.c_str());
        return;
    }
    if (port_) ImGui::TextDisabled("%s · %d · %s", port_->root.filename().u8string().c_str(), port_->index + 1,
                                  port_->after ? "После похода" : "До похода");
    if (!career) drawBoat(graphics);
    else ImGui::Text("Твоя лодка · %s · %s", nativeBoat_->name.c_str(), nativeBoat_->type.c_str());

    if (career && ImGui::TreeNode("Проверить оснащение")) {
        drawBoat(graphics);
        ImGui::TreePop();
    }
    if (career && ImGui::TreeNode("Торпеды и экипаж в выбранном сейве")) {
        if (nativeLoadout_.torpedoes) {
            ImGui::Text("Торпеды по конфигурации в порту · %d", *nativeLoadout_.torpedoes);
        }
        if (nativeLoadout_.crew) {
            const auto& crew = *nativeLoadout_.crew;
            ImGui::Text("Экипаж на борту · %d из %d в списке", crew.aboard, crew.roster);
            ImGui::Text("Награды в списке экипажа · %d", crew.medals);
        }
        if (!nativeLoadout_.torpedoes && !nativeLoadout_.crew) {
            ImGui::TextWrapped("У этой записи нет доступных файлов торпедной конфигурации и экипажа.");
        }
        ImGui::TextWrapped("Эти данные показаны для сверки. LAN использует свои торпеды и экипаж.");
        ImGui::TreePop();
    }

    const bool showGuestReturn = guest_ && career && !nativePeer_ && nativeReturn_.has_value();
    bool active = guest_ ? showGuestReturn || (nativePeer_ && (ordinaryInvite() != career)) :
                           nativeEnabled_ && nativeMission_.has_value() == career;
    if (!active && !guest_ && !(career && port_ && port_->after)) {
        ImGui::BeginDisabled(working);
        const bool select = ImGui::Button(career ? "Подготовить выход по сохранению" : "Использовать в обычной LAN-миссии");
        ImGui::EndDisabled();
        if (select) {
            if (career && port_) choosePort(*port_, true);
            else selectNativeMode(career);
            active = true;
        }
    }
    if (!active) {
        if (guest_) {
            ImGui::TextWrapped(career ? "Ожидаю карьерный поход от хоста." : "Ожидаю обычную LAN-миссию от хоста.");
        }
        if (!nativeMessage_.empty()) ImGui::TextWrapped("%s", nativeMessage_.c_str());
        return;
    }

    if (career && !guest_ && (gamePath_.empty() || ImGui::CollapsingHeader("Папка игры и язык миссий"))) {
        ImGui::BeginDisabled(working);
        const bool chooseGame = ImGui::SmallButton("Выбрать sh3.exe");
        ImGui::SetNextItemWidth(120);
        int locale = german_ ? 1 : 0;
        const char* languages[]{"English", "German"};
        if (ImGui::Combo("Миссии SH3", &locale, languages, 2)) {
            german_ = locale == 1;
            nativeNeedsNewRevision_ = installedGuest_.has_value() || nativeNeedsNewRevision_;
            installedGuest_.reset();
        }
        ImGui::EndDisabled();
        if (chooseGame) {
            const auto file = selectFile(window, FileMode::game, gamePath_);
            if (!file.empty() && file.parent_path() != gamePath_) {
                gamePath_ = file.parent_path();
                nativeNeedsNewRevision_ = installedGuest_.has_value() || nativeNeedsNewRevision_;
                installedGuest_.reset();
            }
        }
    }

    using sh3::patrol::EquipmentMode;
    if (!guest_) {
        const int before = lanRealism_;
        const auto oldMode = equipmentMode_;
        ImGui::PushID("lanRealism");
        ImGui::BeginDisabled(working || installedGuest_.has_value() || nativeReturn_.has_value());
        if (career) {
            const char* modes[]{"Полный перенос", "Рубка, орудия и эмблемы", "Штатное оснащение SH3"};
            int selection = static_cast<int>(equipmentMode_);
            ImGui::SetNextItemWidth(270);
            if (ImGui::Combo("Оснащение группы", &selection, modes, 3))
                equipmentMode_ = static_cast<EquipmentMode>(selection);
        }
        realismOptions(lanRealism_, cfgPath_ / "GameplaySettings.cfg");
        ImGui::EndDisabled();
        ImGui::PopID();
        if (before != lanRealism_ || oldMode != equipmentMode_) return; // Give the roster a frame to invalidate old acknowledgements.
    }
    const auto local = showGuestReturn ? nativeReturn_ : nativeExchange();
    if (career && local) {
        ImGui::TextWrapped("%s", local->equipmentMode == EquipmentMode::mounts ?
            "Рубка, орудия и эмблемы из карьеры. Датчики, шноркель и спецоборудование выдаёт LAN." :
            local->equipmentMode == EquipmentMode::stock ?
            "Всё оснащение выдаёт LAN. Панель не меняет таблицу вооружения." :
            "Все улучшения из сохранения. Если SH3 вылетает, попробуйте оставить приборы LAN.");
    }
    if (local && local->realism >= 0) {
        ImGui::Text("Реализм хоста · расход АКБ %s", (local->realism & 1) ? "включён" : "отключён");
        if (state.state == sh3::patrol::State::applied && !nativeReturn_) {
            if (state.realismReleased) {
                ImGui::TextDisabled("Панель больше не управляет реализмом этой игры.");
            } else {
                if (state.liveRealism == local->realism)
                    ImGui::TextUnformatted("Все 17 настроек в SH3 совпадают.");
                else
                    ImGui::TextWrapped("Настройки SH3 не подтверждены. Проверь строки realism в launch.log.");
                if (state.liveRealism >= 0 && ImGui::SmallButton("Вернуть местные настройки после матча"))
                    nativeStartup_.endRealism();
            }
        }
    } else if (local) {
        ImGui::TextDisabled("Реализм задаёт лобби SH3.");
    }
    const bool matched = local && nativePeer_ && sh3::patrol::samePatrol(*local, *nativePeer_);
    if (!guest_ && local && roomRoster_.size() > 2 && fleet_.empty() && !nativeReturn_) {
        ImGui::TextWrapped("Входите в LAN-лобби SH3 в порядке номеров комнаты. Сверьте классы перед стартом.");
        for (size_t i = 0; i < roomRoster_.size(); ++i) {
            const auto& data = roomRoster_[i].career;
            const auto reply = i ? sh3::patrol::decode(std::string_view(data).substr(
                data.rfind("P9 ", 0) == 0 ? 0 : std::min<size_t>(4, data.size()))) : local;
            const bool valid = reply && sh3::patrol::samePatrol(*local, *reply);
            const auto statusText = data.rfind("F10 ", 0) == 0 || data.rfind("E10 ", 0) == 0 ? "Ошибка" :
                !valid ? "Жду профиль" : reply->armed ? "Готов" : data.rfind("M10 ", 0) == 0 ?
                "Миссия установлена" : i ? "Профиль получен" : "Хост";
            ImGui::Text("%s · %s · %s · %s", captainLabel(i).c_str(), valid ? reply->boat.name.c_str() : "…",
                        valid ? reply->boat.type.c_str() : "…", statusText);
        }
    } else if (matched && !fleet_.empty()) {
        ImGui::TextWrapped("Входите в LAN-лобби SH3 в порядке номеров комнаты. Сверьте классы перед стартом.");
        const auto profiles = career ? sh3::patrol::missionProfiles(fleet_, local->equipmentMode) : fleet_;
        for (size_t i = 0; i < profiles.size(); ++i) {
            const auto& boat = profiles[i];
            if (local->equipmentMode == EquipmentMode::stock) {
                ImGui::TextWrapped("%s · %s · %s · LAN", captainLabel(i).c_str(), boat.name.c_str(), boat.type.c_str());
                continue;
            }
            const auto& tower = boat.equipment[0];
            const auto radar = local->equipmentMode == EquipmentMode::mounts ? "LAN" : boat.equipment[14].empty() || boat.equipment[14] == "NULL" ? "—" : boat.equipment[14].c_str();
            ImGui::TextWrapped("%s · %s · %s · %s · радар %s", captainLabel(i).c_str(), boat.name.c_str(),
                boat.type.c_str(), tower.substr(tower.find_last_of('/') + 1).c_str(), radar);
        }
    }
    else if (!showGuestReturn) ImGui::TextUnformatted(guest_ ? "Ожидаю профиль хоста из комнаты LAN." :
                                                         "Ожидаю профили игроков из комнаты LAN.");

    ImGui::BeginDisabled(working || guest_ || !matched || fleet_.empty() || peerError_ || gamePath_.empty() || installedGuest_.has_value() ||
                         (local && !local->returnDate.empty()));
    const bool installClicked = career && !guest_ && ImGui::Button(sharing_ ? "Создать и отправить миссию" : "Установить поход для группы");
    ImGui::EndDisabled();
    if (installClicked) {
        prepareMission();
        ImGui::TextWrapped("%s", nativeMessage_.c_str());
        return;
    }

    const bool ready = matched && !fleet_.empty() && !peerError_ && (!sharing_ || (guest_ ? missionRevision_ == local->revision : peerInstalled_)) &&
        (guest_ ? nativePeer_->installed : !career || installedGuest_.has_value());
    if (career && local && local->orders == Orders::patrol) {
        const auto& progress = local->progress;
        const bool returned = !local->returnDate.empty();
        const int seconds = std::max(progress.seconds, 0);
        ImGui::Text("Приказы группы · %s   ·   %s GMT", local->grid.c_str(), dateText(local->date).c_str());
        if (!returned) {
            if (const auto area = sh3::career::station(local->grid)) {
                ImGui::TextDisabled("Ориентир по карте SH3 · %.2f° %s, %.2f° %s",
                    std::abs(area->y/120000), area->y > 0 ? "N" : "S", std::abs(area->x/120000), area->x > 0 ? "E" : "W");
            }
        }
        ImGui::BulletText("Выйти в квадрат %s · %s", local->grid.c_str(),
            progress.seconds >= 0 ? "Выполнена" : "Выполнена не полностью");
        ImGui::BulletText("Патрулировать квадрат %s в течение 24 часов · %s", local->grid.c_str(),
            seconds == sh3::career::patrolSeconds ? "Выполнена" : returned ? "Выполнена не полностью" :
            !nativeStartup_.appliedFor(*local) ? "До выхода" : !progress.located ? "Жду позицию хоста" :
            progress.inside ? "Идёт отсчёт" : progress.seconds < 0 ? "В пути" : "Пауза");
        char timer[32]{};
        std::snprintf(timer, sizeof(timer), "%02d:%02d:%02d / 24:00:00", seconds/3600, seconds/60%60, seconds%60);
        ImGui::ProgressBar(float(seconds) / sh3::career::patrolSeconds, {-1, 0}, timer);
        if (!returned) ImGui::TextDisabled("Засчитывается и стоянка хоста в квадрате. Общий прогресс по Tab.");
        if (ready && !returned) {
            const auto name = "Coop_" + local->id + "_1_R" + std::to_string(local->revision);
            ImGui::Text("Миссия SH3 · %s", name.c_str());
        }
    }
    if (career && local && nativeStartup_.appliedFor(*local)) {
        if (!local->returnDate.empty()) {
            ImGui::Text("Возвращение · %s GMT", dateText(local->returnDate).c_str());
            if (!guest_ && !local->scores) {
                const bool accepted = matched && nativePeer_->returnDate == local->returnDate;
                ImGui::TextDisabled("%s", accepted ? "Все гости сохранили дату" : "Ожидаю подтверждения гостей");
            }
            drawNativeScores(window, *local);
        } else if (!guest_ && !lastPatrolDate_.empty()) {
            drawNativeScores(window, *local);
        }
        if (!guest_ && local->returnDate.empty() && !scoreImage_ && state.state == sh3::patrol::State::applied && nativeInMission_ &&
                   nativeDate_ >= local->date) {
            if (ImGui::SmallButton("Сохранить только дату возвращения")) {
                auto returned = *local;
                returned.returnDate = nativeDate_;
                sh3::patrol::recordReturn(state.journal.parent_path(), returned);
                nativeReturn_ = std::move(returned);
                logPatrol("return_date_only date=" + nativeDate_);
                notify(L"Дата сохранена · итоги пока не записаны");
                nativeMessage_.clear();
            }
            ImGui::TextDisabled("Для записи итогов, даже нулевых, подтверди таблицу SH3.");
        }
    }
    if (!career) ImGui::TextWrapped("Открой обычную LAN-миссию в SH3. Панель перенесёт настройки лодок. Дату и приказы задаёт миссия.");
    if (ready && !working && local->returnDate.empty()) ImGui::TextWrapped(guest_ ?
        "Войди в LAN-лобби SH3. Дождись подготовки профилей перед выбором лодки и Ready." :
        career && sharing_ ? "Выбери эту миссию в LAN. Дождись сообщения «Все панели готовы» перед стартом." :
        "Выбери свой класс в LAN-лобби SH3 и подготовь все панели перед стартом.");
    if (!guest_ && state.state != sh3::patrol::State::applied) {
        ImGui::BeginDisabled(working || !ready || !nativePid_ || nativeInMission_ ||
                             (local && !local->returnDate.empty()));
        const bool armClicked = ImGui::Button("Подготовить все панели");
        ImGui::EndDisabled();
        if (armClicked) armHost(*local, false);
        if (state.state == sh3::patrol::State::waiting) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Отменить")) nativeStartup_.cancel();
        }
    }
    if (ready && !working && (!guest_ || nativePeer_->armed)) {
        if (!nativePid_) ImGui::TextUnformatted("Ожидаю подключения к sh3.exe.");
        else if (nativeInMission_) ImGui::TextUnformatted("Вернись в LAN-лобби SH3, чтобы подготовить профили.");
    }
    if (state.state == sh3::patrol::State::waiting) {
        if (nativeStartup_.peerReady()) {
            ImGui::TextUnformatted(guest_ ? "Профиль готов. Заново выбери свой класс и нажми Ready." :
                                           "Все панели готовы. Заново выберите свои классы перед стартом.");
        } else {
            ImGui::TextUnformatted(guest_ ? "Жду, пока хост подготовит профили." :
                                           "Запрос отправлен. Жду подтверждения всех гостей.");
        }
    }
    if (!state.detail.empty()) ImGui::TextWrapped("%s", state.detail.c_str());
    if (!state.journal.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Открыть журнал")) {
            ShellExecuteW(window, L"open", state.journal.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    if (!nativeMessage_.empty()) ImGui::TextWrapped("%s", nativeMessage_.c_str());
}

void CareerPanel::drawNativeScores(HWND window, const sh3::patrol::Exchange& local) {
    ImGui::SeparatorText("Итоги похода");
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
            for (const char* title : {"Игрок", "Торговый, т", "Военный, т", "Всего, т", "Заслуги"}) ImGui::TableSetupColumn(title);
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < local.scores->size(); ++i)
                row((captainLabel(i) + ((local.scores->lostBoats & (1u << i)) ? " · лодка потеряна" : "")).c_str(), local.scores->at(i));
            row("Общее", local.scores->total());
            ImGui::EndTable();
        }
        ImGui::TextWrapped("Для переноса в SH3 открой «Карьера → Возвращение» после закрытия игры.");
        if (!guest_) {
            const bool confirmed = nativePeer_ && sh3::patrol::samePatrol(local, *nativePeer_) &&
                nativePeer_->returnDate == local.returnDate && nativePeer_->scores == local.scores;
            ImGui::TextDisabled("%s", confirmed ? "Все гости сохранили итоги." : "Ожидаю подтверждения гостей.");
        }
        return;
    }
    if (!local.returnDate.empty()) ImGui::TextDisabled("Сохранена только дата. Итоги не подтверждены.");
    if (guest_) {
        ImGui::TextDisabled("Ожидаю итоговую таблицу от хоста.");
        return;
    }

    ImGui::TextWrapped("В SH3 открой «Персональные результаты». Ctrl+Shift+F8 читает окно, Ctrl+Shift+F9 подтверждает показанные итоги.");
    if (scoreReading_.valid()) {
        ImGui::TextDisabled("Читаю таблицу SH3…");
        return;
    }
    if (ImGui::SmallButton("Импортировать снимок персональных результатов")) {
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

    ImGui::TextWrapped("Сверь строки капитанов. Возвращение · %s GMT", dateText(scoreDate_).c_str());
    for (size_t i = 0; i < scoreRows_.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextUnformatted(captainLabel(i).c_str());
        ImGui::SameLine();
        const auto label = [&](int index) {
            if (index < 0) return std::string("Выбрать строку");
            const auto& item = scoreImage_->rows[index];
            return std::to_string(index+1) + " · " + sh3::patrol::scoreCaptainLabel(item.captain) +
                " · " + std::to_string(item.score.merchantTonnage) + " т / " +
                std::to_string(item.score.warshipTonnage) + " т · " + points(item.score.renownHundredths);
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
        if (ImGui::Checkbox("Лодка потеряна", &lost)) lostBoats_ ^= 1u << i;
        ImGui::PopID();
    }
    if (scoreReady() && ImGui::Button("Сохранить итоги и отправить гостям")) saveScores(local);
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
    notify(L"Итоги сохранены · Tab для сверки");
}

void CareerPanel::scoreShortcut(bool confirm, bool automatic) {
    const auto local = nativeExchange();
    if (!local || guest_ || local->date.empty() || !nativeStartup_.appliedFor(*local) || local->scores) return;
    try {
        if (confirm) {
            if (scoreReady() && std::chrono::steady_clock::now() < previewUntil_) {
                saveScores(*local);
            } else if (scoreReady()) {
                logPatrol("scores_preview_reopened");
                previewUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            } else {
                logPatrol("scores_confirmation_blocked");
                notify(L"Проверь таблицу в разделе «Карьера»");
            }
            return;
        }
        if (scoreReading_.valid()) return;
        scoreDate_ = local->returnDate.empty() ? lastPatrolDate_ : local->returnDate;
        if (scoreDate_.empty()) {
            logPatrol("scores_date_missing");
            notify(L"Нет игровой даты этого похода");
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
        notify(L"Ошибка итогов · см. «Карьера»");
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
            if (!scoreReady()) notify(L"Сопоставь строки игроков в разделе «Карьера»");
            nativeMessage_.clear();
        } catch (const std::exception& error) {
            if (current && (!automaticCapture_ || lastAutoError_ != error.what())) {
                logPatrol(std::string(automaticCapture_ ? "scores_auto_failed " : "scores_read_failed ") + error.what());
                if (automaticCapture_) lastAutoError_ = error.what();
            }
            if (current && !automaticCapture_) {
                nativeMessage_ = error.what();
                notify(L"Таблица не прочитана · Ctrl+Shift+F8");
            }
        }
        return;
    }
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
    const bool preview = scoreReady() && now < previewUntil_;
    if (!preview && (!tab || !nativeReturn_ || !nativeReturn_->scores)) {
        if (tab) {
            const auto offer = nativeReturn_ ? nativeReturn_ : nativeExchange();
            if (offer && offer->orders != Orders::none && nativeStartup_.appliedFor(*offer)) {
                content.caption = progressText(*offer);
                content.orders = true;
            }
        }
        if (!tab && !transferNotice_.empty()) {
            content.caption = transferNotice_;
            if (download_.valid()) content.caption += L" " + std::to_wstring(receivedPercent_.load()) + L"%";
        } else if (!tab && preparing()) {
            if (nativeStartup_.peerReady())
                content.caption = guest_ ? L"Лодка готова · выбери класс и нажми Ready" : L"Все панели готовы · выберите класс заново";
            else content.caption = guest_ ? L"Жду подтверждения хоста" : L"Миссия выбрана · жду готовности лодок";
        } else if (!tab && now < noticeUntil_) content.caption = notice_;
        return;
    }
    const auto scores = preview ? matchedScores() : *nativeReturn_->scores;
    content = {};
    content.score = content.patrol = true;
    content.caption = preview ? L"Сверь итоги · Ctrl+Shift+F9 сохранить · Ctrl+Shift+F8 перечитать" : L"Итоги похода";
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
        ImGui::TextWrapped("%s", nativeMessage_.c_str());
    }
}

void ReturnPanel::draw(HWND window, bool guest, const std::filesystem::path& logs,
                       const std::filesystem::path& detectedGame) {
    namespace fs = std::filesystem;
    const auto cfg = configDirectory();
    if (cfg.empty()) {
        ImGui::TextWrapped("Не найдена папка документов SH3.");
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
                notice_ = "Подходят несколько карьер. Выбери исходную запись.";
                return;
            }
            plan_ = std::move(match);
        }
        if (plan_)
            source_ = plan_->source;
        else
            notice_ = "Выбери исходный Patrols_0.cfg, чтобы сверить приказ и оснащение.";
    };
    try {
        bool refresh = ImGui::Button("Последний отчёт") || !opened_;
        opened_ = true;
        if (refresh) {
            selected_.clear();
            fs::file_time_type latest = fs::file_time_type::min();
            for (const auto& dir : {logs, logs.parent_path().parent_path() / "v26" / "logs"}) {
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
        if (ImGui::Button("Выбрать results.state")) {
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
            ImGui::TextWrapped("Подтверди таблицу итогов на хосте или выбери results.state в своей папке logs.");
            return;
        }
        ImGui::TextWrapped("%s", selected_.filename().u8string().c_str());
        if (ImGui::Button("Указать sh3.exe")) {
            const auto file = selectFile(window, FileMode::game, game_);
            if (!file.empty()) {
                game_ = file.parent_path();
                refresh = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Выбрать карьеру")) {
            const auto path = selectFile(window, FileMode::patrol, careers);
            if (!path.empty()) {
                if (!fs::equivalent(path.parent_path().parent_path(), careers))
                    throw std::runtime_error("Выбери Patrols_0.cfg из Документы / SH3 / data / cfg / Careers.");
                source_ = path.parent_path();
                refresh = true;
            }
        }
        if (game_.empty()) {
            ImGui::TextWrapped("Укажи sh3.exe для чтения наград и приказов флотилии.");
            return;
        }
        if (ImGui::Checkbox("Моя лодка потеряна (для старых отчётов)", &lost_)) refresh = true;
        if (refresh || (plan_ == std::nullopt && notice_.empty())) inspect();
        if (plan_) {
            const auto& p = *plan_;
            ImGui::SeparatorText("Личный результат");
            ImGui::TextWrapped("%s   /   %s   /   %s GMT", p.source.filename().u8string().c_str(), p.boat.c_str(),
                               dateText(p.end).c_str());
            ImGui::TextWrapped("Квадрат %s · %s", p.grid.c_str(),
                               p.seconds < 0        ? "не достигнут"
                               : p.seconds == 86400 ? "патруль выполнен"
                                                    : "достигнут, патруль не завершён");
            ImGui::TextWrapped("Торговый тоннаж %d т   ·   Военный %d т", p.score.merchantTonnage,
                               p.score.warshipTonnage);
            ImGui::TextWrapped("Заслуги %+.2f   ·   Баланс %.2f", p.score.renownHundredths / 100., p.balance);
            ImGui::TextWrapped("Награды рассчитываются по правилам CO-OP и порогам Basic.cfg.");
            ImGui::TextWrapped("Новые награды капитана %d   ·   Экипаж %d чел.", p.medals, p.crew);
            ImGui::TextWrapped("Знаки подводника %d   ·   Железные кресты II класса %d", p.badges, p.crosses);
            if (p.lost)
                ImGui::TextWrapped("Замена на %s того же класса с сохранением экипажа и оснащения.",
                                   p.replacement.c_str());
            ImGui::SeparatorText("Следующий выход");
            ImGui::TextWrapped("%s   ·   %s GMT   ·   %s", p.name.c_str(), dateText(p.nextDate).c_str(),
                               p.nextGrid.c_str());
            if (fs::exists(p.source.parent_path() / p.name)) {
                ImGui::TextWrapped("Продолжение с таким именем уже есть. Повторное начисление заблокировано.");
            } else {
                ImGui::TextWrapped(
                    "Закрой SH3. Будет создана отдельная карьера. Исходные сохранения останутся на месте.");
                if (ImGui::Button("Создать продолжение в SH3")) {
                    if (!sh3::gameProcesses().empty()) throw std::runtime_error("Сначала закрой SH3.");
                    sh3::patrol::applyReturn(p);
                    notice_ = "Копия создана. В SH3 выбери " + p.name + " и запись «До похода».";
                }
            }
        }
    } catch (const std::exception& e) {
        notice_ = e.what();
    }
    if (!notice_.empty()) ImGui::TextWrapped("%s", notice_.c_str());
}

void CareerPanel::draw(HWND window, const PanelGraphics& graphics, ReturnPanel& returns) {
    if (!ImGui::BeginTabBar("careerTabs")) return;
    if (ImGui::BeginTabItem("Совместный выход")) {
        try {
            drawNative(window, true, graphics);
        } catch (const std::exception& error) {
            nativeMessage_ = error.what();
            ImGui::TextWrapped("%s", nativeMessage_.c_str());
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Возвращение")) {
        returns.draw(window,guest_,directory_.parent_path() / "logs",gamePath_);
        ImGui::EndTabItem();
    }
    if (roomRoster_.size() <= 2 && ImGui::BeginTabItem("Архив кампании")) {
        ImGui::TextWrapped("Архив запускает поход со штатной комплектацией LAN.");
        const auto state = nativeStartup_.status().state;
        if (!guest_ && nativeEnabled_ &&
            state != sh3::patrol::State::waiting && state != sh3::patrol::State::applied &&
            ImGui::SmallButton("Использовать архив в этой комнате")) {
            nativeEnabled_ = false;
            resetShare();
        }
        try {
            if (guest_) drawGuest(window);
            else drawHost(window, graphics);
        } catch (const std::exception& error) {
            message_ = error.what();
        }
        if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

void CareerPanel::commit(sh3::career::Campaign campaign) {
    sh3::career::save(file_, campaign);
    campaign_ = std::move(campaign);
}

void CareerPanel::drawLocalSetup(HWND window, const Manifest& mission) {
    if (ImGui::SmallButton("Выбрать sh3.exe")) {
        const auto file = selectFile(window, FileMode::game, gamePath_);
        if (!file.empty()) {
            gamePath_ = file.parent_path();
            preparedMission_.clear();
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120);
    int locale = german_ ? 1 : 0;
    const char* languages[]{"English", "German"};
    if (ImGui::Combo("Миссии SH3", &locale, languages, 2)) {
        german_ = locale == 1;
        preparedMission_.clear();
    }
    if (!gamePath_.empty()) ImGui::TextWrapped("%s", gamePath_.u8string().c_str());

    const auto boat = sh3::career::boatDisplayName(mission, gamePath_);
    ImGui::TextWrapped("В штатном лобби выбери %s. Проверь модель перед стартом матча.", boat.c_str());
    const auto now = std::chrono::steady_clock::now();
    if (!cfgPath_.empty() && now >= nextLocalRead_) {
        localClass_ = sh3::realism::selectedClass(cfgPath_, guest_ ? 1u : 0u);
        localRealism_ = sh3::realism::read(cfgPath_ / "GameplaySettings.cfg");
        nextLocalRead_ = now + std::chrono::seconds(1);
    }
    if (!localClass_.empty() && localClass_ != mission.boatClass) {
        ImGui::TextWrapped("Последний выбор SH3 для этого места — %s. В карьере задана %s.",
                           localClass_.c_str(), mission.boatClass.c_str());
    }
    if (mission.realism >= 0 && !cfgPath_.empty()) {
        const auto file = cfgPath_ / "GameplaySettings.cfg";
        const bool matches = localRealism_ == mission.realism;
        ImGui::TextUnformatted(matches ? "В файле SH3 выставлен реализм кампании." :
                                        "Реализм кампании готов к применению на этом ПК.");
        if (!matches && ImGui::SmallButton("Применить реализм к SH3")) {
            if (!sh3::gameProcesses().empty()) {
                message_ = "Закрой SH3, примени настройки и запусти игру снова.";
            } else {
                sh3::realism::apply(file, mission.realism);
                nextLocalRead_ = {};
                message_ = "Настройки записаны. SH3 прочитает их при запуске.";
            }
        }
    }
}

void CareerPanel::drawProgress(const sh3::career::PortView& state, bool guest) const {
    ImGui::Text("%s GMT  ·  Поход %d  ·  Квадрат %s", dateText(state.mission.date).c_str(),
                state.mission.patrol, state.mission.grid.c_str());
    ImGui::TextUnformatted(state.underway ? "Поход открыт" : "Подготовка в порту");
    if (state.mission.zone) ImGui::TextUnformatted("Приказ · достичь заданного района");
    if (state.mission.tonnageGoal) ImGui::Text("Приказ · потопить %d т вражеского флота", state.mission.tonnageGoal);
    showTotals(guest ? "Твой итог" : "Итог хоста", guest ? state.guest : state.host);
    if (!guest) showTotals("Итог гостя", state.guest);
    if (state.last) {
        const auto& personal = guest ? state.last->guest : state.last->host;
        ImGui::Text("Последний поход  ·  %d т  ·  %s заслуг", personal.tonnage, renownText(personal.renownTenths).c_str());
        if (state.last->completed) ImGui::Text("Приказ · %s", *state.last->completed ? "выполнен" : "не выполнен");
    }
}

void CareerPanel::install(const Manifest& mission) {
    sh3::career::installMission(mission, gamePath_, german_ ? "German" : "English");
    preparedMission_ = sh3::career::missionName(mission);
}

void CareerPanel::drawSetup(HWND window, const PanelGraphics& graphics) {
    bool visible = true;
    if (!ImGui::BeginPopupModal("Кампания CO-OP", &visible)) return;
    bool close = false;
    try {
        graphics.drawLogo(166);
        ImGui::SeparatorText(editing_ ? "Настройки похода" : "Создание кампании");
        if (!editing_) {
            if (ImGui::Button("Импортировать карьеру (.psc)")) {
                const auto source = selectFile(window, FileMode::careerSave,
                                               cfgPath_.empty() ? cfgPath_ : cfgPath_ / "Careers");
                if (!source.empty()) {
                    draft_ = sh3::career::importSave(source, sh3::newRoomCode());
                    setupMessage_.clear();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Открыть архив кампании")) {
                const auto source = selectFile(window, FileMode::openArchive, directory_);
                if (!source.empty()) {
                    const auto archived = sh3::career::load(source);
                    if (archived) {
                        commit(*archived);
                        resetReports();
                        close = true;
                    }
                }
            }
        }
        if (!close && draft_) {
            auto& m = draft_->next;
            ImGui::Text("%s   ·   %s   ·   %s", m.boat.c_str(), m.boatClass.c_str(), m.grid.c_str());
            ImGui::SeparatorText("Приказы");
            ImGui::SetNextItemWidth(130);
            ImGui::InputInt("Тоннаж цели, т  (0 — отключить)", &m.tonnageGoal, 0);
            bool zone = m.zone.has_value();
            if (ImGui::Checkbox("Добавить достижение района", &zone)) {
                if (zone) m.zone = sh3::career::PatrolZone{0, 0, 20};
                else m.zone.reset();
            }
            if (m.zone) {
                ImGui::SetNextItemWidth(130);
                ImGui::InputDouble("Long редактора миссий, м", &m.zone->longitude, 0, 0, "%.0f");
                ImGui::SetNextItemWidth(130);
                ImGui::InputDouble("Lat редактора миссий, м", &m.zone->latitude, 0, 0, "%.0f");
                ImGui::SetNextItemWidth(130);
                ImGui::InputDouble("Радиус района, км", &m.zone->radiusKm, 0, 0, "%.1f");
            }
            ImGui::SeparatorText("Реализм");
            realismOptions(m.realism, cfgPath_ / "GameplaySettings.cfg");
            if (ImGui::Button(editing_ ? "Сохранить настройки" : "Создать кампанию")) {
                if (!sh3::career::validSettings(m)) {
                    setupMessage_ = "Проверь параметры приказа. Нужна хотя бы одна цель.";
                } else {
                    if (editing_) {
                        m.revision = campaign_->next.revision + 1;
                        draft_->underway = false;
                        if (!sh3::career::validSettings(m)) throw std::runtime_error("Достигнут предел правок похода.");
                    }
                    commit(*draft_);
                    resetReports();
                    preparedMission_.clear();
                    close = true;
                }
            }
        } else if (!close) {
            ImGui::TextWrapped("Выбери .psc после выхода из порта или открой сохранённый архив кампании CO-OP.");
        }
    } catch (const std::exception& error) {
        setupMessage_ = error.what();
    }
    if (!close && !setupMessage_.empty()) ImGui::TextWrapped("%s", setupMessage_.c_str());
    if (close) {
        draft_.reset();
        setupMessage_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void CareerPanel::drawHost(HWND window, const PanelGraphics& graphics) {
    if (!campaign_) {
        if (fileError_) {
            ImGui::TextWrapped("Исправь или восстанови файл кампании и перезапусти панель.");
            ImGui::TextWrapped("%s", file_.u8string().c_str());
            return;
        }
        if (ImGui::Button("Создать или открыть кампанию")) {
            editing_ = false;
            draft_.reset();
            setupMessage_.clear();
            beginSetup();
        }
        drawSetup(window, graphics);
        return;
    }

    auto state = sh3::career::view(*campaign_);
    drawProgress(state, false);
    const auto& mission = state.mission;
    const auto* guest = matchingGuest();
    if (ImGui::SmallButton("Экспорт кампании")) {
        const auto destination = selectFile(window, FileMode::saveArchive, directory_);
        if (!destination.empty()) {
            sh3::career::save(destination, *campaign_);
            message_ = "Архив кампании записан.";
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(state.underway ? "Переподготовить поход" : "Настройки похода")) {
        editing_ = true;
        draft_ = campaign_;
        setupMessage_ = state.underway ? "Сохранение настроек вернёт этот поход в подготовку. Итоги прошлых походов сохранятся." : "";
        beginSetup();
    }

    drawLocalSetup(window, mission);
    if (!state.underway) {
        ImGui::TextUnformatted(guest && guest->ready ? "Гость готов" : "Ожидаю готовности гостя");
        if (guest && guest->ready && !gamePath_.empty()) {
            if (ImGui::Button("Подготовить поход")) {
                auto updated = sh3::career::prepare(*campaign_, *guest);
                install(updated.next);
                commit(std::move(updated));
                resetReports();
                message_.clear();
            }
        } else {
            ImGui::BeginDisabled();
            ImGui::Button("Подготовить поход");
            ImGui::EndDisabled();
        }
    } else {
        ImGui::TextWrapped("Создай штатную LAN-игру с миссией %s. Лодка хоста — %s.",
                           sh3::career::missionName(mission).c_str(), mission.boat.c_str());
        if (ImGui::SmallButton("Установить миссию повторно")) {
            install(mission);
            message_.clear();
        }
        if (guest && guest->report && ImGui::SmallButton("Подставить отчёт гостя")) guestFields_.set(*guest->report);
        drawFinish();
    }
    drawSetup(window, graphics);
}

void CareerPanel::drawFinish() {
    ImGui::SeparatorText("Отчёты и итоги похода");
    ImGui::TextWrapped("Введи данные из результатов SH3. Таблица Tab показывает опубликованные отчёты игроков.");
    hostFields_.draw("Хост");
    if (ImGui::SmallButton("Опубликовать отчёт хоста")) {
        if (const auto result = hostFields_.read(false)) {
            hostReport_ = result;
            message_ = "Отчёт хоста опубликован.";
        } else {
            message_ = "Проверь тоннаж и число судов.";
        }
    }
    guestFields_.draw("Гость");
    ImGui::SetNextItemWidth(199);
    const char* outcomes[]{"Выбери итог приказа", "Выполнено", "Не выполнено"};
    ImGui::Combo("Приказы SH3", &outcome_, outcomes, 3);
    ImGui::SetNextItemWidth(180);
    ImGui::InputTextWithHint("Дата возвращения GMT", "ГГГГ-ММ-ДД ЧЧ:ММ", returnDate_.data(), returnDate_.size());
    if (!gameDate_.empty() && ImGui::SmallButton("Взять время SH3")) setText(returnDate_, dateText(gameDate_));
    if (ImGui::Button("Завершить поход")) {
        const auto date = dateDigits(returnDate_.data());
        if (!hostFields_.read(true) || !guestFields_.read(true) || !outcome_ ||
            !sh3::career::validDate(date) || date < campaign_->next.date) {
            message_ = "Проверь итог приказа, тоннаж, заслуги и дату возвращения. Она должна быть не раньше выхода.";
        } else {
            ImGui::OpenPopup("Подтвердить итоги");
        }
    }
    if (ImGui::BeginPopupModal("Подтвердить итоги", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Записать результаты капитанам и открыть следующий поход?");
        bool complete = false;
        if (ImGui::Button("Записать итоги")) {
            complete = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Назад")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        if (complete) {
            commit(sh3::career::finish(*campaign_, dateDigits(returnDate_.data()),
                   *hostFields_.read(true), *guestFields_.read(true), outcome_ == 1));
            resetReports();
            message_ = "Итоги сохранены. Можно готовить следующий поход.";
        }
    }
}

void CareerPanel::drawGuest(HWND window) {
    if (!remote_) {
        ImGui::TextUnformatted("Ожидаю данные карьеры от хоста.");
        return;
    }
    if (identity_.empty()) identity_ = sh3::career::guestIdentity(directory_ / "guest.id", sh3::newRoomCode());
    if (!remote_->guestId.empty() && remote_->guestId != identity_) {
        ImGui::TextWrapped("Эта кампания привязана к другому профилю гостя.");
        return;
    }
    drawProgress(*remote_, true);
    drawLocalSetup(window, remote_->mission);
    const auto name = sh3::career::missionName(remote_->mission);
    if (preparedMission_ != name) {
        ImGui::BeginDisabled(gamePath_.empty());
        const bool prepare = ImGui::Button(remote_->underway ? "Установить миссию" : "Установить миссию и отметить готовность");
        ImGui::EndDisabled();
        if (prepare) {
            install(remote_->mission);
            message_.clear();
        }
    } else if (!remote_->underway) {
        ImGui::TextUnformatted("Готовность отправлена хосту.");
        if (ImGui::SmallButton("Снять готовность")) preparedMission_.clear();
    }
    if (!remote_->underway) return;

    ImGui::TextWrapped("Войди в штатную LAN-игру хоста с миссией %s и займи второе место.", name.c_str());
    ImGui::SeparatorText("Личный отчёт");
    guestFields_.draw("Гость");
    if (ImGui::Button("Опубликовать отчёт гостя")) {
        const auto report = guestFields_.read(false);
        if (report) {
            submitted_ = report;
            message_ = "Отчёт опубликован. Хост сможет подставить его в итоги.";
        } else {
            message_ = "Проверь тоннаж, заслуги и число судов.";
        }
    }
}
