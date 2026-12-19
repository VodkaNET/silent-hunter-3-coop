#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "career_panel.h"
#include "lan_transport.h"
#include "imgui.h"

#include <commdlg.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace {

using sh3::career::Manifest;
using sh3::career::Result;
using sh3::career::Totals;

std::filesystem::path selectFile(HWND owner, bool save) {
    wchar_t file[32768]{};
    PWSTR documents = nullptr;
    if (save && FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) documents = nullptr;
    auto initial = documents ? std::filesystem::path(documents) / L"SH3/data/cfg/Careers" : std::filesystem::path{};
    CoTaskMemFree(documents);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = save ? L"Сохранение карьеры (*.psc)\0*.psc\0" : L"Silent Hunter III (sh3.exe)\0sh3.exe\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = static_cast<DWORD>(std::size(file));
    dialog.lpstrInitialDir = initial.empty() ? nullptr : initial.c_str();
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (GetOpenFileNameW(&dialog)) return file;
    if (CommDlgExtendedError()) throw std::runtime_error("Не удалось открыть окно выбора файла.");
    return {};
}

std::filesystem::path processDirectory(DWORD pid) {
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t name[32768]{};
    DWORD size = static_cast<DWORD>(std::size(name));
    const auto found = QueryFullProcessImageNameW(process, 0, name, &size);
    CloseHandle(process);
    return found ? std::filesystem::path(name).parent_path() : std::filesystem::path{};
}

std::string pathText(const std::filesystem::path& path) {
    return path.u8string();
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

std::optional<Result> result(int tonnage, std::string_view renown) {
    const auto amount = renownValue(renown);
    if (!amount) return {};
    const Result value{tonnage, *amount};
    return sh3::career::validResult(value) ? std::optional<Result>{value} : std::nullopt;
}

void showTotals(const char* role, const Totals& totals) {
    ImGui::Text("%s  ·  %lld т  ·  %s заслуг", role, static_cast<long long>(totals.tonnage),
                renownText(totals.renownTenths).c_str());
}

template<size_t Size>
void resultFields(const char* role, int& tonnage, std::array<char, Size>& renown) {
    ImGui::PushID(role);
    ImGui::TextUnformatted(role);
    ImGui::SetNextItemWidth(135);
    ImGui::InputInt("Тоннаж", &tonnage, 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(125);
    ImGui::InputTextWithHint("Заслуги", "0,0", renown.data(), renown.size());
    ImGui::PopID();
}

} // namespace

CareerPanel::CareerPanel(std::filesystem::path directory, bool guest)
    : directory_(std::move(directory)), file_(directory_ / "campaign.state"), guest_(guest) {
    try {
        if (!guest_) campaign_ = sh3::career::load(file_);
    } catch (const std::exception& error) {
        fileError_ = true;
        message_ = error.what();
    }
}

void CareerPanel::update(const sh3::LiveState& live, const std::string& received) {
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
            submitted_.reset();
            guestTonnage_ = 0;
            guestRenown_ = {};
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

std::string CareerPanel::outgoing() const {
    if (!guest_) return campaign_ ? sh3::career::encode(sh3::career::view(*campaign_)) : std::string{};
    if (!remote_ || identity_.empty() ||
        (!remote_->guestId.empty() && remote_->guestId != identity_)) return {};
    return sh3::career::encode(sh3::career::GuestUpdate{identity_, remote_->mission.id, remote_->mission.patrol,
        preparedMission_ == sh3::career::missionName(remote_->mission), submitted_});
}

void CareerPanel::draw(HWND window) {
    try {
        if (guest_) drawGuest(window);
        else drawHost(window);
    } catch (const std::exception& error) {
        message_ = error.what();
    }
    if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
}

void CareerPanel::commit(sh3::career::Campaign campaign) {
    sh3::career::save(file_, campaign);
    campaign_ = std::move(campaign);
}

void CareerPanel::drawGameFolder(HWND window) {
    if (ImGui::SmallButton("Выбрать sh3.exe")) {
        const auto file = selectFile(window, false);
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
    if (!gamePath_.empty()) ImGui::TextWrapped("%s", pathText(gamePath_).c_str());
}

void CareerPanel::drawProgress(const sh3::career::PortView& state, bool guest) const {
    ImGui::Text("%s GMT  ·  Поход %d  ·  Квадрат %s", dateText(state.mission.date).c_str(),
                state.mission.patrol, state.mission.grid.c_str());
    ImGui::TextUnformatted(state.underway ? "Поход открыт" : "Подготовка в порту");
    showTotals(guest ? "Твой итог" : "Итог хоста", guest ? state.guest : state.host);
    if (!guest) showTotals("Итог гостя", state.guest);
    if (state.last) {
        const auto& personal = guest ? state.last->guest : state.last->host;
        ImGui::Text("Последний поход  ·  %d т  ·  %s заслуг", personal.tonnage, renownText(personal.renownTenths).c_str());
    }
}

void CareerPanel::install(const Manifest& mission) {
    sh3::career::installMission(mission, gamePath_, german_ ? "German" : "English");
    preparedMission_ = sh3::career::missionName(mission);
}

void CareerPanel::drawHost(HWND window) {
    if (!campaign_) {
        if (fileError_) {
            ImGui::TextWrapped("Исправь или восстанови файл кампании и перезапусти панель.");
            ImGui::TextWrapped("%s", pathText(file_).c_str());
            return;
        }
        ImGui::TextWrapped("Создай карьеру в SH3, начни выход из порта и сохрани игру. Затем выбери файл .psc этого сейва.");
        if (ImGui::Button("Импортировать карьеру")) {
            const auto source = selectFile(window, true);
            if (!source.empty()) {
                commit(sh3::career::importSave(source, sh3::newRoomCode()));
                message_.clear();
            }
        }
        return;
    }

    auto state = sh3::career::view(*campaign_);
    drawProgress(state, false);
    const auto& mission = state.mission;
    const auto guest = request_ && request_->campaign == mission.id && request_->patrol == mission.patrol &&
                       (state.guestId.empty() || request_->identity == state.guestId);
    drawGameFolder(window);
    if (!state.underway) {
        ImGui::TextUnformatted(guest && request_->ready ? "Гость готов" : "Ожидаю готовности гостя");
        if (guest && request_->ready && !gamePath_.empty()) {
            if (ImGui::Button("Подготовить поход")) {
                auto updated = sh3::career::prepare(*campaign_, *request_);
                install(updated.next);
                commit(std::move(updated));
                std::fill(returnDate_.begin(), returnDate_.end(), '\0');
                hostTonnage_ = guestTonnage_ = 0;
                hostRenown_ = {};
                guestRenown_ = {};
                gameDate_.clear();
                message_.clear();
            }
        } else {
            ImGui::BeginDisabled();
            ImGui::Button("Подготовить поход");
            ImGui::EndDisabled();
        }
        return;
    }
    ImGui::TextWrapped("Создай штатную LAN-игру с миссией %s. Лодка хоста — %s.",
                       sh3::career::missionName(mission).c_str(), mission.boat.c_str());
    if (ImGui::SmallButton("Установить миссию повторно")) {
        install(mission);
        message_.clear();
    }

    if (guest && request_->report && ImGui::SmallButton("Подставить отчёт гостя")) {
        guestTonnage_ = request_->report->tonnage;
        setText(guestRenown_, renownText(request_->report->renownTenths));
    }
    drawFinish();
}

void CareerPanel::drawFinish() {
    ImGui::SeparatorText("Итоги похода");
    ImGui::TextWrapped("Перенеси тоннаж и заслуги из штатного экрана результатов. Для пустого результата введи 0.");
    resultFields("Хост", hostTonnage_, hostRenown_);
    resultFields("Гость", guestTonnage_, guestRenown_);
    ImGui::SetNextItemWidth(180);
    ImGui::InputTextWithHint("Дата возвращения GMT", "ГГГГ-ММ-ДД ЧЧ:ММ", returnDate_.data(), returnDate_.size());
    if (!gameDate_.empty() && ImGui::SmallButton("Взять время SH3")) setText(returnDate_, dateText(gameDate_));
    if (ImGui::Button("Завершить поход")) {
        const auto host = result(hostTonnage_, hostRenown_.data());
        const auto guest = result(guestTonnage_, guestRenown_.data());
        const auto date = dateDigits(returnDate_.data());
        if (!host || !guest || !sh3::career::validDate(date) || date < campaign_->next.date) {
            message_ = "Проверь тоннаж, заслуги и дату возвращения. Она должна быть не раньше выхода.";
        } else {
            ImGui::OpenPopup("Подтвердить итоги");
        }
    }
    if (ImGui::BeginPopupModal("Подтвердить итоги", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Записать результаты обоим капитанам и открыть следующий поход?");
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
                   *result(hostTonnage_, hostRenown_.data()), *result(guestTonnage_, guestRenown_.data())));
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
    drawGameFolder(window);
    const auto name = sh3::career::missionName(remote_->mission);
    if (preparedMission_ != name) {
        bool prepare = false;
        ImGui::BeginDisabled(gamePath_.empty());
        prepare = ImGui::Button(remote_->underway ? "Установить миссию" : "Установить миссию и отметить готовность");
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

    ImGui::TextWrapped("Войди в штатную LAN-игру хоста с миссией %s и займи вторую лодку.", name.c_str());
    ImGui::SeparatorText("Личный отчёт");
    resultFields("Гость", guestTonnage_, guestRenown_);
    if (ImGui::Button("Отправить отчёт хосту")) {
        const auto report = result(guestTonnage_, guestRenown_.data());
        if (report) {
            submitted_ = report;
            message_ = "Отчёт отправляется хосту до записи итогов.";
        } else {
            message_ = "Проверь тоннаж и заслуги из экрана результатов.";
        }
    }
}
