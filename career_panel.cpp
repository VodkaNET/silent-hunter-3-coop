#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "career_panel.h"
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
        mask = shared ? sh3::realism::read(file).value_or(normal) : -1;
    }
    if (!shared) return;
    if (ImGui::SmallButton("Прочитать текущие настройки SH3")) mask = sh3::realism::read(file).value_or(mask);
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

CareerPanel::CareerPanel(std::filesystem::path directory, bool guest)
    : directory_(std::move(directory)), file_(directory_ / "campaign.state"), cfgPath_(configDirectory()), guest_(guest) {
    try {
        if (!guest_) campaign_ = sh3::career::load(file_);
    } catch (const std::exception& error) {
        fileError_ = true;
        message_ = error.what();
    }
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

void CareerPanel::update(const sh3::LiveState& live, const std::string& received) {
    nativePid_ = live.pid;
    nativeDate_ = live.missionTime.size() >= 16
        ? dateDigits(std::string_view(live.missionTime).substr(0, 16)) : std::string{};
    nativeInMission_ = sh3::career::validDate(nativeDate_);
    nativePeer_ = sh3::patrol::decode(received);
    nativeStartup_.observePeer(nativePeer_);
    if (!guest_ && installedGuest_ && nativePeer_ && !(*installedGuest_ == nativePeer_->boat)) {
        installedGuest_.reset();
        nativeNeedsNewRevision_ = nativeMission_.has_value();
    }
    auto nativeState = nativeStartup_.status();
    if (nativeState.state == sh3::patrol::State::waiting &&
        (!nativePeer_ || (guest_ ? !nativePeer_->armed || !nativePeer_->installed || !nativeStartup_.armedFor(*nativePeer_)
                                 : !installedGuest_))) {
        nativeStartup_.cancel();
        nativeState = nativeStartup_.status();
        nativeMessage_ = "Подготовка профилей остановлена. Хост может запустить её снова.";
    }
    if (guest_) {
        try {
            const auto pid = nativeInMission_ ? 0 : nativePid_;
            if (nativeStartup_.followHost(pid, cfgPath_, directory_.parent_path() / "logs", nativePeer_, nativeBoat_)) {
                nativeState = nativeStartup_.status();
                nativeMessage_.clear();
            }
        } catch (const std::exception& error) {
            nativeMessage_ = error.what();
        }
    }
    if (nativeState.journal != nativeJournal_) {
        nativeJournal_ = nativeState.journal;
        lastNativeClock_.clear();
        nativeReturn_.reset();
        scoreImage_.reset();
        scoreHostRow_ = -1;
        nextReturnWrite_ = {};
    }
    if (guest_ && nativePeer_ && !nativePeer_->returnDate.empty() &&
        (!nativeReturn_ || (nativePeer_->scores && !nativeReturn_->scores)) &&
        nativeStartup_.appliedFor(*nativePeer_) && std::chrono::steady_clock::now() >= nextReturnWrite_) {
        try {
            if (nativePeer_->scores) sh3::patrol::recordScores(nativeJournal_.parent_path(), *nativePeer_);
            else sh3::patrol::recordReturn(nativeJournal_.parent_path(), *nativePeer_);
            nativeReturn_ = *nativePeer_;
            nativeMessage_.clear();
        } catch (const std::exception& error) {
            nativeMessage_ = error.what();
            nextReturnWrite_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
    }
    if (nativeState.state == sh3::patrol::State::applied && nativeInMission_ &&
        live.missionTime != lastNativeClock_) {
        SYSTEMTIME utc{};
        GetSystemTime(&utc);
        char time[24]{};
        std::snprintf(time, sizeof(time), "%02u:%02u:%02u.%03uZ",
                      utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds);
        std::ofstream out(nativeState.journal, std::ios::app);
        out << time << " mission_time=" << live.missionTime << '\n';
        lastNativeClock_ = live.missionTime;
    }
    if (live.pid && live.pid != lastPid_) {
        lastPid_ = live.pid;
        if (gamePath_.empty()) gamePath_ = processDirectory(live.pid);
    }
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
    if ((!guest_ && nativeEnabled_) || (guest_ && nativePeer_)) {
        if (const auto native = nativeExchange()) return sh3::patrol::encode(*native);
        return {};
    }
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
    local.armed = nativeStartup_.armedFor(local);
    if (nativeReturn_ && sh3::patrol::samePatrol(local, *nativeReturn_)) {
        local.returnDate = nativeReturn_->returnDate;
        local.scores = nativeReturn_->scores;
    }
    return local;
}

void CareerPanel::selectNativeMode(bool career) {
    if (career) {
        nativeMission_ = sh3::career::importSave(nativeSource_, sh3::newRoomCode()).next;
    } else {
        nativeMission_.reset();
        multiplayerId_ = sh3::newRoomCode();
    }
    nativeEnabled_ = true;
    nativeReturn_.reset();
    scoreImage_.reset();
    scoreHostRow_ = -1;
    installedGuest_.reset();
    nativeNeedsNewRevision_ = false;
    nativeMessage_.clear();
}

void CareerPanel::importBoat(HWND window) {
    const auto source = selectFile(window, FileMode::careerSave,
                                   cfgPath_.empty() ? cfgPath_ : cfgPath_ / "Careers");
    if (source.empty()) return;
    auto boat = sh3::patrol::readBoat(source);
    const sh3::patrol::Exchange sample{"123456789ABC", 1, "193909011040", "AL36", false, false, boat};
    const auto payload = sh3::patrol::encode(sample);
    if (payload.empty() || payload.size() > 640) {
        throw std::runtime_error("Комплектация лодки слишком велика для обмена по LAN.");
    }
    auto loadout = sh3::career::readSavedLoadout(source);
    nativeBoat_ = std::move(boat);
    nativeLoadout_ = std::move(loadout);
    nativeSource_ = source;
    if (!guest_) selectNativeMode(false);
    nativeMessage_ = "Профиль лодки импортирован.";
}

void CareerPanel::drawNative(HWND window, bool career) {
    const auto state = nativeStartup_.status();
    const bool working = state.state == sh3::patrol::State::waiting || state.state == sh3::patrol::State::applied;
    if (!career) {
        ImGui::BeginDisabled(working);
        const bool chooseBoat = ImGui::Button("Импортировать мою лодку (.psc)");
        ImGui::EndDisabled();
        if (chooseBoat) importBoat(window);
    }
    if (!nativeBoat_) {
        ImGui::TextWrapped(career ? "Импортируй лодку на вкладке «Мультиплеер», чтобы использовать её в походе." :
                                    "Выбери .psc из свежего сейва SH3.");
        return;
    }
    ImGui::Text("Твоя лодка · %s · %s", nativeBoat_->name.c_str(), nativeBoat_->type.c_str());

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
            ImGui::TextWrapped("У этого .psc нет доступных файлов торпедной конфигурации и экипажа.");
        }
        ImGui::TextWrapped("Эти данные показаны для сверки. LAN использует свои торпеды и экипаж.");
        ImGui::TreePop();
    }

    const bool showGuestReturn = guest_ && career && !nativePeer_ && nativeReturn_.has_value();
    bool active = guest_ ? showGuestReturn || (nativePeer_ && (ordinaryInvite() != career)) :
                           nativeEnabled_ && nativeMission_.has_value() == career;
    if (!active && !guest_) {
        ImGui::BeginDisabled(working);
        const bool select = ImGui::Button(career ? "Подготовить выход по сохранению" : "Использовать в обычной LAN-миссии");
        ImGui::EndDisabled();
        if (select) {
            selectNativeMode(career);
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

    if (career && !guest_) {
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

    const auto local = showGuestReturn ? nativeReturn_ : nativeExchange();
    const bool matched = local && nativePeer_ && sh3::patrol::samePatrol(*local, *nativePeer_);
    if (matched) ImGui::Text("%s · %s · %s", guest_ ? "Хост" : "Гость",
                                nativePeer_->boat.name.c_str(), nativePeer_->boat.type.c_str());
    else if (!showGuestReturn) ImGui::TextUnformatted(guest_ ? "Ожидаю профиль хоста из комнаты LAN." :
                                                         "Ожидаю профиль гостя из комнаты LAN.");

    ImGui::BeginDisabled(working || guest_ || !matched || gamePath_.empty() || installedGuest_.has_value() ||
                         (local && !local->returnDate.empty()));
    const bool installClicked = career && !guest_ && ImGui::Button("Установить поход для двух лодок");
    ImGui::EndDisabled();
    if (installClicked) {
        auto prepared = *nativeMission_;
        if (nativeNeedsNewRevision_) ++prepared.revision;
        auto second = prepared;
        second.boat = nativePeer_->boat.name;
        second.boatClass = nativePeer_->boat.type;
        sh3::career::installMission(prepared, gamePath_, german_ ? "German" : "English", &second, nativeSource_);
        nativeMission_ = std::move(prepared);
        nativeNeedsNewRevision_ = false;
        installedGuest_ = nativePeer_->boat;
        nativeMessage_ = "Миссия установлена. Создай её в штатном LAN-лобби.";
        ImGui::TextWrapped("%s", nativeMessage_.c_str());
        return;
    }

    const bool ready = matched && (guest_ ? nativePeer_->installed : !career || installedGuest_.has_value());
    if (career && local) {
        ImGui::Text("Старт · %s   ·   Квадрат %s", dateText(local->date).c_str(), local->grid.c_str());
        ImGui::BulletText("Выйти в квадрат %s", local->grid.c_str());
        ImGui::BulletText("Патрулировать квадрат %s в течение 24 часов", local->grid.c_str());
        ImGui::TextDisabled("Учёт выполнения приказов в LAN пока недоступен.");
        if (ready) {
            const auto name = "Coop_" + local->id + "_1_R" + std::to_string(local->revision);
            ImGui::Text("Миссия SH3 · %s", name.c_str());
        }
    }
    if (career && local && nativeStartup_.appliedFor(*local)) {
        if (!local->returnDate.empty()) {
            ImGui::Text("Возвращение · %s GMT", dateText(local->returnDate).c_str());
            if (!guest_ && !local->scores) {
                const bool accepted = matched && nativePeer_->returnDate == local->returnDate;
                ImGui::TextDisabled("%s", accepted ? "Гость сохранил дату" : "Ожидаю подтверждение гостя");
            }
            drawNativeScores(window, *local);
        } else if (!guest_ && state.state == sh3::patrol::State::applied && nativeInMission_ &&
                   nativeDate_ >= local->date) {
            if (ImGui::SmallButton("Зафиксировать возвращение")) {
                auto returned = *local;
                returned.returnDate = nativeDate_;
                sh3::patrol::recordReturn(state.journal.parent_path(), returned);
                nativeReturn_ = std::move(returned);
                nativeMessage_.clear();
            }
        }
    }
    if (!career) ImGui::TextWrapped("Открой обычную LAN-миссию в SH3. Панель перенесёт настройки лодок. Дату и приказы задаёт миссия.");
    if (ready) ImGui::TextWrapped(guest_ ?
        "Выбери свой класс и нажми Ready в LAN-лобби SH3. Панель подготовит профили по команде хоста." :
        "Выбери свой класс в LAN-лобби SH3 и подготовь обе панели перед стартом.");
    if (!guest_) {
        ImGui::BeginDisabled(working || !ready || !nativePid_ || nativeInMission_ ||
                             (local && !local->returnDate.empty()));
        const bool armClicked = ImGui::Button("Подготовить обе панели");
        ImGui::EndDisabled();
        if (armClicked) {
            auto request = *local;
            request.installed = true;
            nativeStartup_.arm(nativePid_, cfgPath_, directory_.parent_path() / "logs", request, nativePeer_->boat, false);
            installedGuest_ = nativePeer_->boat;
            nativeStartup_.observePeer(nativePeer_);
            nativeMessage_.clear();
        }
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
            ImGui::TextUnformatted(guest_ ? "Обе панели готовы. Жду запуска от хоста." :
                                           "Обе панели готовы. Запусти поход в штатном лобби SH3.");
        } else {
            ImGui::TextUnformatted(guest_ ? "Жду, пока хост подготовит профили." :
                                           "Запрос отправлен. Жду подтверждения гостевой панели.");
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
        const auto& a = local.scores->host;
        const auto& b = local.scores->guest;
        if (ImGui::BeginTable("lanFinalScores", 5, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg)) {
            for (const char* title : {"Игрок", "Торговый, т", "Военный, т", "Всего, т", "Заслуги"}) ImGui::TableSetupColumn(title);
            ImGui::TableHeadersRow();
            row("Хост", a);
            row("Гость", b);
            row("Всего", {a.merchantTonnage + b.merchantTonnage, a.warshipTonnage + b.warshipTonnage,
                          a.renownHundredths + b.renownHundredths});
            ImGui::EndTable();
        }
        if (!guest_) {
            const bool confirmed = nativePeer_ && sh3::patrol::samePatrol(local, *nativePeer_) &&
                nativePeer_->returnDate == local.returnDate && nativePeer_->scores == local.scores;
            ImGui::TextDisabled("%s", confirmed ? "Гость сохранил итоги." : "Ожидаю подтверждение гостя.");
        }
        return;
    }
    if (guest_) {
        ImGui::TextDisabled("Ожидаю итоговую таблицу от хоста.");
        return;
    }

    if (scoreReading_.valid() &&
        scoreReading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (scoreImageJournal_ != nativeJournal_) {
            try { scoreReading_.get(); } catch (const std::exception&) {}
        } else {
            scoreImage_ = scoreReading_.get();
            wchar_t name[128]{};
            GetPrivateProfileStringW(L"Multiplayer", L"LANName", L"", name,
                                     static_cast<DWORD>(std::size(name)), (cfgPath_ / "main.cfg").c_str());
            scoreHostRow_ = sh3::patrol::findHostRow(*scoreImage_, name);
            nativeMessage_.clear();
        }
    }
    if (scoreReading_.valid()) {
        ImGui::TextDisabled("Читаю таблицу SH3…");
        return;
    }
    if (ImGui::SmallButton("Импортировать снимок персональных результатов")) {
        const auto file = selectFile(window, FileMode::scoreImage);
        if (!file.empty()) {
            scoreImage_.reset();
            scoreHostRow_ = -1;
            scoreImageJournal_ = nativeJournal_;
            scoreReading_ = std::async(std::launch::async, [file] { return sh3::patrol::readScoreImage(file); });
            nativeMessage_.clear();
            return;
        }
    }
    if (!scoreImage_) return;

    ImGui::TextWrapped("Сверь цифры со снимком и отметь строку хоста.");
    for (size_t i = 0; i < scoreImage_->rows.size(); ++i) {
        const auto& item = scoreImage_->rows[i];
        const auto label = sh3::patrol::scoreCaptainLabel(item.captain);
        ImGui::PushID(static_cast<int>(i));
        ImGui::RadioButton(label.c_str(), &scoreHostRow_, static_cast<int>(i));
        ImGui::SameLine();
        ImGui::Text("%d т торговых · %d т военных · %s заслуг", item.score.merchantTonnage,
                    item.score.warshipTonnage, points(item.score.renownHundredths).c_str());
        ImGui::PopID();
    }
    if (scoreHostRow_ >= 0 && ImGui::Button("Сохранить итоги и отправить гостю")) {
        auto result = local;
        result.scores = sh3::patrol::Scoreboard{scoreImage_->rows[scoreHostRow_].score,
                                               scoreImage_->rows[1 - scoreHostRow_].score};
        sh3::patrol::recordScores(nativeJournal_.parent_path(), result);
        nativeReturn_ = std::move(result);
        scoreImage_.reset();
        nativeMessage_.clear();
    }
}

void CareerPanel::drawMultiplayer(HWND window) {
    try {
        drawNative(window, false);
    } catch (const std::exception& error) {
        nativeMessage_ = error.what();
        ImGui::TextWrapped("%s", nativeMessage_.c_str());
    }
}

void CareerPanel::draw(HWND window, const PanelGraphics& graphics) {
    if (!ImGui::BeginTabBar("careerTabs")) return;
    if (ImGui::BeginTabItem("Выход вдвоём")) {
        try {
            drawNative(window, true);
        } catch (const std::exception& error) {
            nativeMessage_ = error.what();
            ImGui::TextWrapped("%s", nativeMessage_.c_str());
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Архив кампании")) {
        ImGui::TextWrapped("Архив запускает поход со штатной комплектацией LAN.");
        const auto state = nativeStartup_.status().state;
        if (!guest_ && nativeEnabled_ &&
            state != sh3::patrol::State::waiting && state != sh3::patrol::State::applied &&
            ImGui::SmallButton("Использовать архив в этой комнате")) {
            nativeEnabled_ = false;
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
