#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "guest_saves.h"
#include "patrol_share.h"
#include "ui_text.h"

#include <stdexcept>

namespace sh3::patrol {
namespace fs = std::filesystem;

GuestSaveWatch::Snapshot GuestSaveWatch::inspect(const Path& root) {
    // latestSave validates the root and ignores unpaired sea saves.
    Snapshot s;
    s.save = share::latestSave(root, false);
    const auto stamp = [](const Path& path) -> Stamp {
        if (!fs::exists(path)) return {};
        const auto flags = GetFileAttributesW(path.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES || (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            throw std::runtime_error(l10n::textCheckSh3FoldersLocalFileAccess());
        return {fs::last_write_time(path), fs::file_size(path)};
    };
    s.before = {stamp(root / "Careers_0.cfg"), stamp(root / "Patrols_0.cfg")};
    s.after = {stamp(root / "Careers.cfg"), stamp(root / "Patrols.cfg")};
    if (!s.save.empty()) s.sea = {stamp(s.save), stamp(Path(s.save).replace_extension(".sav"))};
    return s;
}

GuestSaveWatch::Ports GuestSaveWatch::latestPorts(const Path& root, const Path& game) {
    Ports result;
    for (auto& slot : portSaves(root, game)) {
        auto& current = result[slot.after ? 1 : 0];
        if (!current || slot.index > current->index) current = std::move(slot);
    }
    return result;
}

void GuestSaveWatch::start(const Path& root, const Path& game) {
    // Installation and explicit selections are baselines, never an edit by the guest.
    const auto snapshot = inspect(root);
    Ports ports;
    if (snapshot.before[1].second || snapshot.after[1].second) {
        try { ports = latestPorts(root, game); }
        catch (const std::exception&) { /* A sea save can exist without usable port records. */ }
    }
    accepted_ = observed_ = snapshot;
    ports_ = std::move(ports);
    pending_ = false;
    next_ = {};
}

std::optional<GuestLoadout> GuestSaveWatch::poll(const Path& root, const Path& game, bool choosing,
                                                  Clock::time_point now) {
    using namespace std::chrono_literals;
    if (now < next_) return {};
    next_ = now + 400ms;
    Snapshot snapshot;
    try {
        snapshot = inspect(root);
    } catch (const std::exception&) {
        // Keep readiness suspended between retries, even if the directory
        // itself is briefly unavailable during a save.
        pending_ = true;
        stableAt_ = now + 1s;
        throw;
    }
    if (snapshot == accepted_) {
        pending_ = false;
        return {};
    }
    if (!pending_ || !(snapshot == observed_)) {
        pending_ = true;
        observed_ = snapshot;
        stableAt_ = now + 1s;
        return {};
    }
    if (now < stableAt_) return {};

    // SH3 rewrites several files on a single exit from the base. Only parse
    // after they settle, then recheck them before replacing the active boat.
    const bool sea = !snapshot.save.empty() &&
        (snapshot.save != accepted_.save || snapshot.sea != accepted_.sea) &&
        snapshot.sea[0].first >= accepted_.sea[0].first;
    const bool before = snapshot.before != accepted_.before;
    const bool after = snapshot.after != accepted_.after;
    // A paused writer can keep the same size and timestamp. Probe for open
    // writers without holding an exclusive lock while reading the game data.
    const auto readable = [](const Path& path) {
        const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            throw std::runtime_error(l10n::textFileChangedOrBusyWaitSh3());
        CloseHandle(file);
    };
    next_ = now + 1s; // Rate-limit retries of incomplete or locked saves.
    std::optional<GuestLoadout> update;
    auto ports = ports_;
    if (sea) {
        if (!snapshot.sea[0].second || !snapshot.sea[1].second)
            throw std::runtime_error(l10n::textFileChangedOrBusyWaitSh3());
        readable(snapshot.save);
        readable(Path(snapshot.save).replace_extension(".sav"));
        auto boat = readBoat(snapshot.save);
        const auto frame = encode({"123456789ABC", 1, "193909011040", "AL36", false, false, boat});
        if (frame.empty() || frame.size() > 640)
            throw std::runtime_error(l10n::textLoadoutTooLargeShareOverLan());
        update = GuestLoadout{std::move(boat), snapshot.save, {}, career::readSavedLoadout(snapshot.save)};
    } else if (before || after) {
        if (before) {
            readable(root / "Careers_0.cfg");
            readable(root / "Patrols_0.cfg");
        }
        if (after) {
            readable(root / "Careers.cfg");
            if (snapshot.after[1].second) readable(root / "Patrols.cfg");
        }
        ports = latestPorts(root, game);
        // A whole-file rewrite may touch both histories. Prefer an actual
        // equipment change, then the newest pre-mission slot on a tie.
        std::optional<PortSave> selected;
        for (int i : {0, 1}) {
            if (!(i ? after : before)) continue;
            const auto& files = i ? snapshot.after : snapshot.before;
            const auto& slot = ports[i];
            if (!slot && !ports_[i] && !files[1].second && i == 1) continue;
            if (!slot || !files[0].second || !files[1].second ||
                (ports_[i] && slot->index < ports_[i]->index))
                throw std::runtime_error(l10n::textFileChangedOrBusyWaitSh3());
            if (!slot->error.empty()) throw std::runtime_error(slot->error);
            if (!ports_[i] || !ports_[i]->error.empty() || slot->index != ports_[i]->index ||
                !(slot->boat == ports_[i]->boat)) {
                selected = slot;
                break;
            }
            // Patrol metadata alone does not confirm the guest's choice.
            const auto& previous = i ? accepted_.after : accepted_.before;
            if (choosing && !selected && files[0] != previous[0]) selected = slot;
        }
        if (selected) {
            const auto source = root / (selected->after ? "Careers.cfg" : "Careers_0.cfg");
            auto loadout = selected->after ? career::SavedLoadout{} : career::readSavedLoadout(selected->patrolFolder());
            update = GuestLoadout{selected->boat, source, selected, std::move(loadout)};
        }
    }
    if (!(inspect(root) == snapshot)) return {};
    next_ = now + 400ms;
    accepted_ = snapshot;
    ports_ = std::move(ports);
    pending_ = false;
    return update;
}
} // namespace sh3::patrol
