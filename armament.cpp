#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "armament.h"
#include "time_control.h"

#include <tlhelp32.h>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace sh3::patrol {
namespace {
using Address = std::uintptr_t;
using Path = std::filesystem::path;

// SH3 1.4 x86: the ten hull/capacity integers, year list and seven equipment
// indices were checked against Basic.cfg in the main menu. Never edit pointers,
// ammunition counters, crew records, executable pages or the on-disk catalog.
constexpr DWORD timestamp = 0x42ae9b3e, imageSize = 0x235000;
constexpr Address hullTable = 0x166a70, stride = 0xa5c, yearOffset = 0x84, mountOffset = 0x7b4;
static_assert(sizeof(Mounts) == 28 && mountOffset + 10 * sizeof(Mounts) <= stride);

template<class T>
bool read(HANDLE game, Address at, T& value) {
    SIZE_T size = 0;
    return ReadProcessMemory(game, reinterpret_cast<const void*>(at), &value, sizeof(value), &size) &&
           size == sizeof(value);
}

bool writable(HANDLE game, Address at, Address base) {
    MEMORY_BASIC_INFORMATION region{};
    return VirtualQueryEx(game, reinterpret_cast<const void*>(at), &region, sizeof(region)) == sizeof(region) &&
        region.Type == MEM_IMAGE && region.State == MEM_COMMIT && region.Protect == PAGE_READWRITE &&
        reinterpret_cast<Address>(region.AllocationBase) == base &&
        at + sizeof(Mounts) <= reinterpret_cast<Address>(region.BaseAddress) + region.RegionSize;
}

bool store(HANDLE game, Address at, const Mounts& row) {
    SIZE_T size = 0;
    Mounts check{};
    return WriteProcessMemory(game, reinterpret_cast<void*>(at), &row, sizeof(row), &size) &&
        size == sizeof(row) && read(game, at, check) && check == row;
}

struct Row { Address at; Mounts original; };
struct Verified {
    Address base;
    Mounts desired;
    std::vector<Row> rows;
    std::string summary;
};

Verified inspect(HANDLE game, DWORD pid, const Boat& local) {
    Handle modules(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid));
    MODULEENTRY32W exe{};
    exe.dwSize = sizeof(exe);
    if (!Module32FirstW(modules.get(), &exe) || _wcsicmp(exe.szModule, L"sh3.exe") ||
        exe.modBaseSize != imageSize) throw std::runtime_error("unsupported game image");
    const auto base = reinterpret_cast<Address>(exe.modBaseAddr);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 pe{};
    if (!read(game, base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 64 || dos.e_lfanew > 4096 ||
        !read(game, base + dos.e_lfanew, pe) || pe.Signature != IMAGE_NT_SIGNATURE ||
        pe.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 || pe.FileHeader.TimeDateStamp != timestamp ||
        pe.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC || pe.OptionalHeader.SizeOfImage != imageSize)
        throw std::runtime_error("unsupported SH3 version");
    const auto plan = armamentPlan(Path(exe.szExePath).parent_path(), local);
    Verified result{base, plan.local, {}, {}};
    for (const auto& hull : plan.hulls) {
        const auto start = base + hullTable + hull.index * stride;
        std::array<int, 10> header{};
        if (!read(game, start, header) || header != hull.header) throw std::runtime_error("hull mismatch");
        for (size_t j = 0; j < hull.years.size(); ++j) {
            int year = 0;
            const auto at = start + mountOffset + j * sizeof(Mounts);
            Mounts stock{};
            if (!read(game, start + yearOffset + j * sizeof(int), year) || year != hull.years[j] ||
                !writable(game, at, base) || !read(game, at, stock) || stock != hull.stock[j])
                throw std::runtime_error("preset mismatch in hull " + std::to_string(hull.index) +
                                         " year " + std::to_string(hull.years[j]));
            if (stock != plan.local) result.rows.push_back({at, stock});
        }
    }
    std::ostringstream out;
    out << local.type << " rows=" << result.rows.size() << " mounts=";
    for (int id : result.desired) out << id << ' ';
    result.summary = out.str();
    return result;
}

void note(const Path& file, const char* event, const std::string& message = {}) noexcept {
    try { std::ofstream(file, std::ios::app) << "armament " << event << ' ' << message << '\n'; }
    catch (...) {}
}
} // namespace

std::string checkArmament(DWORD pid, const Boat& local) {
    requireGame(pid, gameProcesses());
    Handle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid));
    return inspect(process.get(), pid, local).summary;
}

struct LobbyArmament::State {
    Handle process;
    Verified plan;
    Path journal;
    size_t changed = 0;

    State(DWORD pid, const Boat& local, const Path& file)
        : process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | writeAccess | SYNCHRONIZE, FALSE, pid)),
          plan(inspect(process.get(), pid, local)), journal(file) {}

#ifdef SH3_ARMAMENT_TEST
    State(const Path& file, Verified fixture)
        : process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | writeAccess | SYNCHRONIZE,
                              FALSE, GetCurrentProcessId())), plan(std::move(fixture)), journal(file) {}
#endif

    void apply() {
        for (const auto& row : plan.rows) {
            Mounts before{};
            if (!read(process.get(), row.at, before) || before != row.original ||
                !writable(process.get(), row.at, plan.base)) throw std::runtime_error("preset changed before launch");
            ++changed;
            if (!store(process.get(), row.at, plan.desired)) throw std::runtime_error("preset verification failed");
        }
        note(journal, "prepared", plan.summary);
    }

    ~State() {
        if (WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT) return;
        bool ok = true;
        while (changed) {
            const auto& row = plan.rows[--changed];
            Mounts current{};
            if (!read(process.get(), row.at, current)) { ok = false; continue; }
            if (current == row.original) continue;
            if (current != plan.desired || !writable(process.get(), row.at, plan.base) ||
                !store(process.get(), row.at, row.original)) ok = false;
        }
        note(journal, ok ? "restored" : "restore_conflict");
    }
};

#ifdef SH3_ARMAMENT_TEST
void LobbyArmament::testRestoration(const Path& journal, const Mounts& desired) {
    // Use real writable data in the test executable, never an external game.
    static Mounts data[2]{{5,1,8,-100,-100,-100,-100}, {6,-1,6,6,-100,-100,-100}};
    const Verified fixture{reinterpret_cast<Address>(GetModuleHandleW(nullptr)), desired,
        {{reinterpret_cast<Address>(&data[0]), data[0]}, {reinterpret_cast<Address>(&data[1]), data[1]}}, "test"};
    {
        State test(journal, fixture);
        test.apply();
        if (data[0] != desired || data[1] != desired) throw std::runtime_error("Rows not applied");
    }
    if (data[0] != fixture.rows[0].original || data[1] != fixture.rows[1].original)
        throw std::runtime_error("Lobby cancellation did not restore presets");
    auto conflict = fixture;
    conflict.rows[1].original[1] = 777;
    bool stopped = false;
    try {
        State test(journal, conflict);
        test.apply();
    } catch (const std::runtime_error&) { stopped = true; }
    if (!stopped || data[0] != fixture.rows[0].original || data[1] != fixture.rows[1].original)
        throw std::runtime_error("Partial application rollback failed");
    {
        State test(journal, fixture);
        test.apply();
        data[1][0] = 99;
    }
    if (data[1][0] != 99 || data[0] != fixture.rows[0].original)
        throw std::runtime_error("External preset edit was overwritten");
    data[1] = fixture.rows[1].original;
}
#endif

LobbyArmament::LobbyArmament(DWORD pid, const Boat& local, const Path& journal) {
    try {
        requireGame(pid, gameProcesses());
        auto pending = std::make_unique<State>(pid, local, journal);
        pending->apply();
        state_ = std::move(pending);
    } catch (const std::exception& e) {
        note(journal, "skipped", e.what());
    }
}

LobbyArmament::~LobbyArmament() = default;
void LobbyArmament::restore() noexcept { state_.reset(); }
} // namespace sh3::patrol
