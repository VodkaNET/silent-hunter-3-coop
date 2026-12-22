#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "career_panel.h"
#include <shobjidl.h>
#include <algorithm>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using sh3::saves::Record;
using sh3::saves::Stage;
using sh3::ui::FileMode;
using sh3::ui::selectFile;
constexpr ImVec4 ink{.96f,.86f,.69f,1}, orange{1.f,.57f,.23f,1}, green{.39f,.9f,.56f,1};

fs::path pickFolder(HWND owner) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        FAILED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR)))
        throw std::runtime_error(l10n::savePickError());
    const auto hr = dialog->Show(owner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(hr) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path)))
        throw std::runtime_error(l10n::savePickError());
    fs::path result(path);
    CoTaskMemFree(path);
    return result;
}

std::string date(const std::string& value, bool clock = false) {
    if (value.size()!=12) return "—";
    const auto day = value.substr(6,2), month = value.substr(4,2), year = value.substr(0,4);
    auto text = l10n::language() == l10n::Language::english ? month+"/"+day+"/"+year : day+"."+month+"."+year;
    if (clock) text += "  " + value.substr(8,2)+":"+value.substr(10,2);
    return text;
}

std::string status(const Record& s) {
    if (s.stage == Stage::before) return l10n::saveBefore();
    if (s.stage == Stage::after) return l10n::saveAfter();
    return std::string(l10n::saveSea())+" ("+s.source.stem().u8string()+")";
}

// Keep the table compact, including when a player uses a long save name.
void cell(const std::string& value, ImVec4 color) {
    const auto text = value.empty() ? "—" : value.c_str();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::TextColored(color,"%s",text);
    if (ImGui::GetItemRectSize().x > width && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem))
        ImGui::SetTooltip("%s",text);
}

void details(const Record& s) {
    if (!ImGui::BeginTable("details",4,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersOuter |
                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg)) return;
    for (int i=0;i<4;++i)
        ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthStretch,i % 2 ? 1.18f : 1.f);
    auto line = [](const char* key, const std::string& value, const char* key2, const std::string& value2) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); cell(key,ink);
        ImGui::TableNextColumn(); cell(value,orange);
        ImGui::TableNextColumn(); cell(key2,ink);
        ImGui::TableNextColumn(); cell(value2,orange);
    };
    line(l10n::saveName(),s.name+(s.rank.empty() ? "" : " · "+s.rank), l10n::saveState(),status(s));
    line(l10n::saveStart(),date(s.start), l10n::saveEnd(),date(s.end));
    line(l10n::saveHull(),s.boat,l10n::saveClass(),s.type);
    line(l10n::saveFleet(),s.flotilla,l10n::saveBase(),s.base);
    line(l10n::saveCount(),std::to_string(s.index+int(s.stage==Stage::after)),l10n::saveShips(),s.ships);
    line(l10n::saveRenown(),s.renown,l10n::saveTons(),s.tonnage);
    line(l10n::saveGrid(),s.grid,l10n::saveDeparture(),s.port && !s.port->after ? date(s.port->mission.date,true) : "—");
    ImGui::EndTable();
}

void recommendation() {
    const float f = ImGui::GetFontSize();
    const auto p = ImGui::GetCursorScreenPos();
    auto draw = ImGui::GetWindowDrawList();
    const auto tint = ImGui::GetColorU32(green);
    draw->AddLine({p.x,p.y+.5f*f},{p.x+.24f*f,p.y+.74f*f},tint,2.f);
    draw->AddLine({p.x+.24f*f,p.y+.74f*f},{p.x+.72f*f,p.y+.22f*f},tint,2.f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX()+f);
    ImGui::TextColored(green,"REC");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem))
        ImGui::SetTooltip("%s",l10n::saveRecommended());
}
} // namespace

void CareerPanel::applySave(const Record& record, bool career) {
    if (career && guest_ && (!sharing_ || !nativeBoat_ || !nativePeer_ || seedId_ != nativePeer_->id ||
                             nativePeer_->armed || record.root != seedRoot_))
        throw std::runtime_error(l10n::textSelectSaveFromSharedCareer());
    // A guest may have changed the loadout while the picker was open.
    std::error_code ec;
    if (fs::last_write_time(record.source,ec) != record.stamp || ec)
        throw std::runtime_error(l10n::saveSelectionChanged());
    if (record.stage != Stage::sea) {
        if (!record.port) throw std::runtime_error(l10n::saveNoLoadout());
        choosePort(*record.port, career);
        return;
    }
    const auto& file = record.source;
    if (career) {
        if (file.parent_path().parent_path()!=record.root ||
            !fs::is_regular_file(fs::path(file).replace_extension(".sav")))
            throw std::runtime_error(l10n::textSelectPscWithMatchingSavFrom());
        if (!guest_) sh3::career::importSave(file,"123456789ABC");
    }
    const auto previous = nativeBoat_;
    loadBoat(file);
    if (career && guest_) {
        guestSaves_.start(seedRoot_,gamePath_);
        acceptGuestBoat(!previous || !(*previous == *nativeBoat_));
        shareText_ = l10n::textSelectedBoatSentHost();
    } else if (career) startSharing();
    else {
        if (!guest_) selectNativeMode(false);
        nativeMessage_ = l10n::textBoatProfileImported();
    }
}

void CareerPanel::drawSavePicker(HWND window, bool career) {
    const bool own = career && guest_, host = career && !guest_;
    const fs::path documents = cfgPath_.empty() ? fs::path{} : cfgPath_/"Careers";
    auto refresh = [&](const fs::path& folder) {
        const auto previous = saves_.empty() ? Record{} : saves_[saveIndex_];
        pickerFolder_ = folder;
        pickerError_.clear();
        saves_.clear();
        saveIndex_ = 0;
        scrollToSave_ = true;
        pickerGame_ = gamePath_;
        try {
            saves_ = sh3::saves::list(folder,gamePath_);
            for (size_t i=0;i<saves_.size();++i) {
                const auto& s = saves_[i];
                if (s.source == previous.source && s.index == previous.index && s.stage == previous.stage) {
                    saveIndex_ = i;
                    return;
                }
                if (s.root != saves_.front().root) continue;
                if (!host ? s.error.empty() : s.departure() ||
                    (s.stage == Stage::sea && s.error.empty() && !saves_[saveIndex_].departure())) saveIndex_ = i;
            }
        } catch (const std::exception& e) { pickerError_ = e.what(); }
    };
    if (ImGui::Button(l10n::saveOpen())) {
        refresh(own ? seedRoot_ : manualFolder_.empty() ? documents : manualFolder_);
        ImGui::OpenPopup(l10n::saveTitle());
    }
    const auto display = ImGui::GetIO().DisplaySize;
    const float f = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({display.x*.5f,display.y*.5f},ImGuiCond_Appearing,{.5f,.5f});
    ImGui::SetNextWindowSize({std::min(display.x-12,65*f),std::min(display.y-12,39*f)});
    const bool compact = display.y < 30*f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{f,compact ? f*.45f : f*.8f});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{f*.6f,compact ? f*.18f : f*.42f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{f*.55f,compact ? f*.22f : f*.38f});
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,{f*.35f,compact ? f*.12f : f*.24f});
    bool open = true;
    if (!ImGui::BeginPopupModal(l10n::saveTitle(),&open,ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::PopStyleVar(4);
        return;
    }
    if (gamePath_ != pickerGame_ || (own && seedRoot_ != pickerFolder_))
        refresh(own ? seedRoot_ : pickerFolder_);
    try {
        if (!own) {
            if (ImGui::Button(l10n::saveBrowse())) {
                const auto dir = pickFolder(window);
                if (!dir.empty()) {
                    manualFolder_ = sh3::saves::resolveFolder(dir);
                    refresh(manualFolder_);
                }
            }
            ImGui::SameLine();
            if (!manualFolder_.empty()) {
                if (ImGui::Button(l10n::saveAuto())) {
                    manualFolder_.clear();
                    refresh(documents);
                }
                ImGui::SameLine();
            }
            if (!career) {
                if (ImGui::Button(l10n::saveFile())) {
                    auto file = selectFile(window,FileMode::careerSave,pickerFolder_);
                    if (!file.empty()) {
                        loadBoat(file);
                        if (!guest_) selectNativeMode(false);
                        nativeMessage_ = l10n::textBoatProfileImported();
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::SameLine();
            }
        }
        if (ImGui::Button(l10n::saveRefresh())) refresh(pickerFolder_);
        if (gamePath_.empty() || !fs::is_regular_file(gamePath_/"data/Cfg/Basic.cfg")) {
            ImGui::SameLine();
            if (ImGui::Button(l10n::textSelectSh3Exe())) {
                const auto exe = selectFile(window,FileMode::game,gamePath_);
                if (!exe.empty()) {
                    gamePath_ = exe.parent_path();
                    refresh(pickerFolder_);
                }
            }
        }
    } catch (const std::exception& e) { pickerError_ = e.what(); }
    if (!compact) cell(fs::path(pickerFolder_).make_preferred().u8string(),ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const auto& style = ImGui::GetStyle();
    const float footer = 7*(f+2*style.CellPadding.y)+2*f+ImGui::GetFrameHeight()+4*style.ItemSpacing.y;
    const auto tableHeight = std::max(f*4.5f,ImGui::GetContentRegionAvail().y-footer);
    const auto flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp |
                       ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH;
    if (ImGui::BeginTable("savedCareers",5,flags,{0,tableHeight})) {
        ImGui::TableSetupScrollFreeze(0,1);
        ImGui::TableSetupColumn(l10n::saveCareer(),ImGuiTableColumnFlags_WidthStretch,1.f);
        ImGui::TableSetupColumn(l10n::savePatrol(),ImGuiTableColumnFlags_WidthStretch,1.08f);
        ImGui::TableSetupColumn(l10n::saveState(),ImGuiTableColumnFlags_WidthStretch,1.46f);
        ImGui::TableSetupColumn(l10n::saveTime(),ImGuiTableColumnFlags_WidthStretch,1.2f);
        ImGui::TableSetupColumn("##rec",ImGuiTableColumnFlags_WidthFixed,f*3);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(saves_.size()));
        if (scrollToSave_ && !saves_.empty()) clipper.IncludeItemByIndex(static_cast<int>(saveIndex_));
        while (clipper.Step()) for (int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
            const auto& s = saves_[i];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto pos = ImGui::GetCursorScreenPos();
            const bool selected = saveIndex_ == size_t(i);
            if (ImGui::Selectable("##record",selected,ImGuiSelectableFlags_SpanAllColumns |
                    ImGuiSelectableFlags_NoAutoClosePopups,{0,f})) {
                saveIndex_ = i;
                pickerError_.clear();
            }
            if (selected && scrollToSave_) { ImGui::SetScrollHereY(.5f); scrollToSave_ = false; }
            const auto color = selected ? orange : ink;
            ImGui::SetCursorScreenPos(pos);
            cell(s.root.filename().u8string(),color);
            ImGui::TableNextColumn(); cell(std::to_string(s.index+1)+" · "+date(s.date),color);
            ImGui::TableNextColumn(); cell(status(s),color);
            ImGui::TableNextColumn(); cell(date(s.saved,true),color);
            ImGui::TableNextColumn();
            if (s.departure()) recommendation();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    const auto* choice = saves_.empty() ? nullptr : &saves_[saveIndex_];
    std::string problem;
    if (choice) {
        details(*choice);
        if (!choice->error.empty()) problem = l10n::display(choice->error);
        if (host && choice->stage == Stage::after) problem = l10n::textNoNewOrdersAvailableStandardMissions();
        else if (host && choice->stage == Stage::before && !choice->departure() && problem.empty())
            problem = l10n::textNoValidOrdersOrDeparturePoint();
        if (choice->stage != Stage::sea && gamePath_.empty()) problem = l10n::saveNeedGame();
    } else problem = own ? l10n::saveSharedOnly() : l10n::saveEmpty();
    const auto hint = host ? l10n::saveShareHint() : own ? l10n::saveSharedOnly() : l10n::saveLoadoutHint();
    ImGui::TextWrapped("%s",!pickerError_.empty() ? l10n::display(pickerError_).c_str() :
                           !problem.empty() ? problem.c_str() : hint);
    // Keep actions aligned even when the contextual hint fits on one line.
    const float remaining = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeight();
    if (remaining > 0) ImGui::SetCursorPosY(ImGui::GetCursorPosY()+remaining);
    ImGui::BeginDisabled(!choice || !problem.empty());
    const bool clicked = ImGui::Button(host ? l10n::saveSend() : own ? l10n::saveSendBoat() : l10n::saveUse());
    ImGui::EndDisabled();
    if (clicked && choice && problem.empty()) {
        try {
            applySave(*choice,career);
            ImGui::CloseCurrentPopup();
        } catch (const std::exception& e) { pickerError_ = e.what(); }
    }
    ImGui::SameLine();
    if (ImGui::Button(l10n::textCancelEdit()) || ImGui::IsKeyPressed(ImGuiKey_Escape))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    ImGui::PopStyleVar(4);
}
