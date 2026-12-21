#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include "patrol_share.h"
#include "port_save.h"
#include "mission_cleanup.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>

namespace sh3::share {
namespace {
namespace fs = std::filesystem;
constexpr size_t limit = 64 * 1024 * 1024;
constexpr size_t itemLimit = 16 * 1024 * 1024;

void require(bool ok, const char* message = "Пакет SH3 повреждён или имеет неподдерживаемый формат.") {
    if (!ok) throw std::runtime_error(message);
}

void put(std::string& out, std::string_view item) {
    require(item.size() <= itemLimit && out.size() + 4 + item.size() <= limit,
            "Слишком большая карьера. Лимит 64 МБ на копию и 16 МБ на файл.");
    const auto length = htonl(static_cast<u_long>(item.size()));
    out.append(reinterpret_cast<const char*>(&length), 4);
    out.append(item);
}

std::string_view take(std::string_view& in, size_t maxBytes = 512) {
    require(in.size() >= 4);
    u_long size = 0;
    std::memcpy(&size, in.data(), 4);
    in.remove_prefix(4);
    size = ntohl(size);
    require(size <= maxBytes && size <= in.size());
    const auto result = in.substr(0, size);
    in.remove_prefix(size);
    return result;
}

bool safeName(std::wstring text) {
    if (text.empty() || text.size() > 96 || text.front() == L'.' || text.front() == L' ' ||
        text.back() == L' ' || text.back() == L'.' || text.find(L"..") != text.npos) return false;
    for (auto c : text) {
        if (!IsCharAlphaNumericW(c) && c != L' ' && c != L'_' && c != L'-' && c != L'.') return false;
    }
    text = text.substr(0, text.find(L'.'));
    while (!text.empty() && text.back() == L' ') text.pop_back();
    CharUpperBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text != L"CON" && text != L"NUL" && text != L"AUX" && text != L"PRN" &&
           !(text.size() == 4 && (text.rfind(L"COM", 0) == 0 || text.rfind(L"LPT", 0) == 0));
}

bool numeric(std::wstring_view part) {
    return !part.empty() && part.size() <= 6 && part.find_first_not_of(L"0123456789") == part.npos;
}

bool config(const Path& file) {
    if (!safeName(file.wstring()) || _wcsicmp(file.extension().c_str(), L".cfg")) return false;
    auto stem = file.stem().wstring();
    CharLowerBuffW(stem.data(), static_cast<DWORD>(stem.size()));
    if (stem == L"careers" || stem == L"patrols") return true;
    for (std::wstring_view prefix : {L"careers_", L"patrols_", L"crew_career_", L"log_"}) {
        if (stem.rfind(prefix, 0) == 0 && numeric(stem.substr(prefix.size()))) return true;
    }
    return false;
}

bool saveFile(const Path& file) {
    if (!safeName(file.wstring())) return false;
    auto ext = file.extension().wstring();
    CharLowerBuffW(ext.data(), static_cast<DWORD>(ext.size()));
    if (ext == L".cfg") return _wcsnicmp(file.c_str(), L"crew_config_", 12) == 0;
    for (auto allowed : {L".psc", L".sav", L".clg", L".crp", L".isf", L".map", L".rmr", L".rms", L".rsf"})
        if (ext == allowed) return true;
    return false;
}

Path relativeSave(std::string_view name, bool allowConfig) {
    const auto slash = name.find('/');
    if (slash == name.npos) {
        const auto file = fs::u8path(name);
        require(allowConfig && config(file));
        return file;
    }
    const auto folder = fs::u8path(name.substr(0, slash));
    const auto file = fs::u8path(name.substr(slash + 1));
    require(numeric(folder.wstring()) && saveFile(file));
    return folder / file;
}

void regular(const Path& file, bool directory) {
    const auto attributes = GetFileAttributesW(file.c_str());
    require(attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            !!(attributes & FILE_ATTRIBUTE_DIRECTORY) == directory,
            "Проверь папки SH3 и доступ к локальным файлам. Ссылки не поддерживаются.");
}

std::string read(const Path& file) {
    regular(file, false);
    const auto stamp = fs::last_write_time(file);
    const auto size = fs::file_size(file);
    require(size <= itemLimit);
    std::string data(static_cast<size_t>(size), '\0');
    std::ifstream input(file, std::ios::binary);
    require(input.read(data.data(), data.size()) && input.peek() == EOF && !input.bad() &&
            fs::last_write_time(file) == stamp, "Файл изменился или занят. Дождись завершения сохранения в SH3.");
    return data;
}

void writeNew(const Path& path, std::string_view bytes) {
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(file != INVALID_HANDLE_VALUE, "Не удалось создать файл SH3. Проверь доступ к папке.");
    DWORD count = 0;
    const bool written = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) != FALSE;
    require(CloseHandle(file) && written && count == bytes.size(), "Ошибка записи файла SH3.");
}

// New directories only. An interrupted or rejected transfer cannot replace a live save.
class Staging {
public:
    explicit Staging(const Path& parent) : path(parent / (".sh3coop-" + newRoomCode())) {
        regular(parent, true);
        require(fs::create_directory(path));
    }
    ~Staging() {
        if (!published) {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    }
    void publish(const Path& destination) {
        require(MoveFileExW(path.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE,
                "Не удалось установить папку SH3. Проверь имя и права записи.");
        published = true;
    }
    const Path path;
private:
    bool published = false;
};

Path missionRoot(const Path& game, std::string_view language) {
    require(game.is_absolute() && (language == "English" || language == "German"));
    regular(game / "sh3.exe", false);
    regular(game / "data", true);
    regular(game / "data/MultiMissions", true);
    const auto root = game / "data/MultiMissions" / std::string(language);
    regular(root, true);
    return root;
}

} // namespace

std::string packCareer(const Path& source, int portIndex) {
    const bool port = portIndex >= 0;
    const auto root = port ? source : source.parent_path().parent_path();
    require(root.is_absolute() && safeName(root.filename().wstring()) && portIndex >= -1 && portIndex < 1000);
    regular(root, true);
    regular(root / "Careers.cfg", false);
    if (port) {
        regular(root / "Careers_0.cfg", false);
        regular(root / "Patrols_0.cfg", false);
    } else {
        require(numeric(source.parent_path().filename().wstring()) && saveFile(source.filename()) &&
                !_wcsicmp(source.extension().c_str(), L".psc"),
                "Выбери .psc из папки Careers / имя карьеры / номер похода.");
        regular(source.parent_path(), true);
        regular(source, false);
        regular(Path(source).replace_extension(".sav"), false);
    }
    std::string packet;
    put(packet, root.filename().u8string());
    put(packet, port ? "port:" + std::to_string(portIndex) : source.lexically_relative(root).generic_u8string());
    std::map<Path, fs::file_time_type> stamps;
    const auto add = [&](const Path& path) {
        require(stamps.size() < 2048, "В карьере больше 2048 файлов.");
        regular(path, false);
        stamps.emplace(path, fs::last_write_time(path));
        put(packet, path.lexically_relative(root).generic_u8string());
        put(packet, read(path));
    };
    for (const auto& entry : fs::directory_iterator(root)) {
        const auto name = entry.path().filename();
        if (config(name)) add(entry.path());
        else if (numeric(name.wstring()) && entry.is_directory()) {
            regular(entry.path(), true);
            for (const auto& item : fs::directory_iterator(entry.path())) {
                if (saveFile(item.path().filename())) add(item.path());
            }
        }
    }
    for (const auto& [file, stamp] : stamps)
        require(fs::last_write_time(file) == stamp, "Игра обновила карьеру. Выбери сохранение ещё раз.");
    return packet;
}

void publishContinuation(const Path& source, int index, const std::string& name, bool guest,
                         const std::function<void(const Path&)>& prepare) {
    require(safeName(fs::u8path(name).wstring()));
    const auto parent = source.parent_path(), destination = parent / fs::u8path(name);
    require(!fs::exists(destination), "Продолжение уже существует. Повторное начисление отменено.");
    const auto snapshot = packCareer(source, index);
    std::string_view packet(snapshot);
    take(packet); // folder
    take(packet); // selector
    Staging stage(parent.parent_path());
    while (!packet.empty()) {
        const auto file = stage.path / relativeSave(take(packet), true);
        fs::create_directories(file.parent_path());
        writeNew(file, take(packet, itemLimit));
    }
    prepare(stage.path);
    if (guest) writeNew(stage.path / ".sh3coop-origin", name);
    require(snapshot == packCareer(source, index), "Карьера изменилась во время переноса.");
    stage.publish(destination);
}

Path latestSave(const Path& root, bool required) {
    regular(root, true);
    Path result;
    auto latest = fs::file_time_type::min();
    for (const auto& folder : fs::directory_iterator(root)) {
        if (!numeric(folder.path().filename().wstring()) || !folder.is_directory()) continue;
        regular(folder.path(), true);
        for (const auto& item : fs::directory_iterator(folder.path())) {
            if (_wcsicmp(item.path().extension().c_str(), L".psc") || !saveFile(item.path().filename())) continue;
            regular(item.path(), false);
            if (item.last_write_time() > latest && fs::is_regular_file(Path(item.path()).replace_extension(".sav"))) {
                result = item.path();
                latest = item.last_write_time();
            }
        }
    }
    require(!required || !result.empty(), "В копии нет сохранения лодки. Выйди из порта и сохрани игру.");
    return result;
}

Path installCareer(std::string_view packet, const Path& cfg, const patrol::Exchange& offer,
                   const Path& game, int* portIndex) {
    require(cfg.is_absolute() && packet.size() <= limit);
    const auto name = fs::u8path(take(packet));
    require(safeName(name.wstring()));
    const auto selector = take(packet);
    const bool port = selector.rfind("port:", 0) == 0;
    Path source;
    if (portIndex) *portIndex = -1;
    if (port) {
        const auto digits = selector.substr(5);
        require(portIndex && !digits.empty() && digits.size() <= 3 &&
                digits.find_first_not_of("0123456789") == digits.npos);
        *portIndex = std::stoi(std::string(digits));
    } else {
        source = relativeSave(selector, false);
        require(!_wcsicmp(source.extension().c_str(), L".psc"));
    }
    regular(cfg, true);
    const auto parent = cfg / "Careers";
    fs::create_directory(parent);
    regular(parent, true);
    const auto destination = parent / name;
    constexpr auto marker = ".sh3coop-origin";
    if (fs::exists(destination)) {
        regular(destination, true);
        require(fs::is_regular_file(destination / marker) && read(destination / marker) == name.u8string(),
                "Уже есть своя карьера с таким именем. Она сохранена. Хосту нужно выбрать другое имя.");
        if (port) return destination;
        const auto save = latestSave(destination, !portIndex);
        return save.empty() ? destination : save;
    }
    Staging stage(cfg);
    int count = 0;
    while (!packet.empty()) {
        require(++count <= 2048);
        const auto file = stage.path / relativeSave(take(packet), true);
        fs::create_directories(file.parent_path());
        writeNew(file, take(packet, itemLimit));
    }
    regular(stage.path / "Careers.cfg", false);
    if (port) {
        const auto slot = patrol::portDeparture(stage.path, game, *portIndex);
        require(slot.mission.grid == offer.grid && slot.mission.date == offer.date && slot.boat == offer.boat,
                "Проверь сохранение и соответствие Basic.cfg у обоих игроков.");
        writeNew(stage.path / marker, name.u8string());
        stage.publish(destination);
        return destination;
    }
    regular(Path(stage.path / source).replace_extension(".sav"), false);
    const auto saved = stage.path / source;
    const auto m = career::importSave(saved, offer.id).next;
    require(m.grid == offer.grid && m.date == offer.date && patrol::readBoat(saved) == offer.boat,
            "Копия не совпадает с объявленной лодкой хоста.");
    writeNew(stage.path / marker, name.u8string());
    // The chosen departure must win over any older snapshots in the same folder.
    const auto now = fs::file_time_type::clock::now();
    for (const auto& entry : fs::recursive_directory_iterator(stage.path)) {
        if (!_wcsicmp(entry.path().extension().c_str(), L".psc"))
            fs::last_write_time(entry.path(), now - std::chrono::seconds(2));
    }
    fs::last_write_time(saved, now);
    stage.publish(destination);
    return destination / source;
}

std::string packMission(const Path& game, const career::Manifest& mission, bool german) {
    const auto language = german ? "German" : "English";
    const auto name = career::missionName(mission);
    const auto root = missionRoot(game, language) / name;
    regular(root, true);
    std::string packet;
    put(packet, language);
    put(packet, read(root / (name + ".mis")));
    return packet;
}

namespace {
struct Scenario {
    std::string name;
    std::string_view language, data;
};

Scenario parseScenario(std::string_view packet, const patrol::Exchange& offer, const patrol::Boat& guest, const patrol::Fleet& fleet) {
    require(!patrol::encode(offer).empty() && !offer.date.empty() && offer.installed);
    const auto language = take(packet);
    require(language == "English" || language == "German");
    const auto data = take(packet, 32768);
    const auto name = "Coop_" + offer.id + "_1_R" + std::to_string(offer.revision);
    const auto unit = [](int slot, const patrol::Boat& boat) {
        return "\r\n[Unit " + std::to_string(slot) + "]\r\nName=" + boat.name + "\r\nClass=" + boat.type + "\r\nType=200\r\n";
    };
    const auto boats = fleet.empty() ? patrol::Fleet{offer.boat, guest} : fleet;
    require(boats.size() >= 2 && boats.size() <= maxCaptains && boats.front() == offer.boat &&
            std::find(boats.begin()+1, boats.end(), guest) != boats.end());
    const auto profiles = patrol::missionProfiles(boats, offer.equipmentMode);
    for (size_t i = 0; i < profiles.size(); ++i)
        require(data.find(unit(static_cast<int>(i + 1), profiles[i])) != data.npos,
                "Миссия не совпадает с составом лодок.");
    require(offer.orders == career::Orders::patrol);
    const auto area = career::station(offer.grid);
    constexpr std::string_view key = "\r\nObjName=";
    const auto pos = data.find(key);
    require(area && pos != data.npos);
    auto title = data.substr(pos + key.size());
    title = title.substr(0, title.find("\r\n"));
    require(title.size() <= 96 && title.find_first_of("[]\r\n%|") == title.npos &&
            title.find(offer.grid) != title.npos);
    const auto tail = career::reachSection(*area, title, offer.grid);
    require(data.size() > tail.size() && data.substr(data.size()-tail.size()) == tail,
            "Зона приказа не совпала с заданием хоста.");
    require(packet.empty() && data.find('\0') == data.npos &&
            data.rfind("\r\n[Mission]\r\nTitle=" + name + "\r\nMissionType=1\r\n", 0) == 0 &&
            data.find("\r\nCfgDate=" + offer.date.substr(0, 8) + "\r\n") != data.npos &&
            std::count(data.begin(), data.end(), '[') == static_cast<int>(boats.size() + 3), "Миссия не совпадает с лодками и датой похода.");
    return {name, language, data};
}
} // namespace

bool lobbyMatches(const Path& cfg, std::string_view packet) {
    if (cfg.empty() || packet.empty()) return false;
    try {
        const auto language = take(packet);
        if (language != "English" && language != "German") return false;
        const auto data = take(packet, 32768);
        const auto map = cfg / "themap.map";
        return packet.empty() && !data.empty() && fs::file_size(map) == data.size() && read(map) == data;
    } catch (const std::exception&) {
        // A missing or partially written lobby file is not a match.
        return false;
    }
}

void archiveDeparture(std::string_view packet, const Path& logs, const patrol::Exchange& offer,
                      const patrol::Boat& guest, const patrol::Fleet& fleet) {
    const auto scenario = parseScenario(packet, offer, guest, fleet);
    require(offer.returnDate.empty());
    auto profile = offer;
    profile.installed = profile.armed = false;
    const auto hostData = patrol::encode(profile);
    profile.boat = fleet.empty() ? guest : fleet.at(1);
    const auto guestData = patrol::encode(profile);
    require(!hostData.empty() && !guestData.empty());
    Staging stage(logs);
    writeNew(stage.path / (scenario.name + ".mis"), scenario.data);
    writeNew(stage.path / "host.state", hostData);
    writeNew(stage.path / "guest.state", guestData);
    for (size_t i = 2; i < fleet.size(); ++i) {
        profile.boat = fleet[i];
        const auto bytes = patrol::encode(profile);
        require(!bytes.empty());
        writeNew(stage.path / ("guest-" + std::to_string(i) + ".state"), bytes);
    }
    writeNew(stage.path / "language.txt", scenario.language);
    stage.publish(logs / "departure");
}

void installMission(std::string_view packet, const Path& game, const patrol::Exchange& offer,
                    const patrol::Boat& guest, const patrol::Fleet& fleet) {
    const auto [name, language, data] = parseScenario(packet, offer, guest, fleet);
    const auto root = missionRoot(game, language);
    const auto destination = root / name;
    const auto filename = name + ".mis";
    if (fs::exists(destination)) {
        regular(destination, true);
        require(read(destination / filename) == data, "В SH3 уже есть другая миссия с таким именем.");
        return;
    }
    Staging stage(root);
    writeNew(stage.path / filename, data);
    stage.publish(destination);
    missions::installed(game, destination, data);
}

namespace {
struct Winsock {
    Winsock() {
        WSADATA data{};
        require(!WSAStartup(MAKEWORD(2, 2), &data));
    }
    ~Winsock() { WSACleanup(); }
};

struct Socket {
    explicit Socket(SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) : handle(s) {
        require(handle != INVALID_SOCKET, "Не удалось открыть TCP для обмена SH3.");
    }
    Socket(const Socket&) = delete;
    ~Socket() { closesocket(handle); }
    SOCKET handle;
};

void timeouts(SOCKET s) {
    const DWORD ms = 3500;
    for (int option : {SO_SNDTIMEO, SO_RCVTIMEO}) {
        require(!setsockopt(s, SOL_SOCKET, option, reinterpret_cast<const char*>(&ms), sizeof(ms)));
    }
}

bool readable(SOCKET s) {
    fd_set input{};
    FD_SET(s, &input);
    timeval timeout{0, 150000};
    return select(0, &input, nullptr, nullptr, &timeout) == 1;
}

void sendAll(SOCKET s, std::string_view bytes, const std::atomic<bool>* stop = nullptr) {
    while (!bytes.empty()) {
        const auto n = send(s, bytes.data(), static_cast<int>(std::min<size_t>(bytes.size(), 65536)), 0);
        require(n > 0 && (!stop || !*stop), "Соединение SH3 прервано.");
        bytes.remove_prefix(n);
    }
}

std::string receive(SOCKET s, size_t size, Progress* progress = nullptr) {
    std::string result(size, '\0');
    auto deadline = GetTickCount64() + (progress ? 120000 : 6000);
    for (size_t pos = 0; pos < size;) {
        const auto n = recv(s, result.data() + pos, static_cast<int>(size - pos), 0);
        require(n > 0 && GetTickCount64() < deadline, "Передача SH3 прервана. Повторяю подключение.");
        pos += n;
        if (progress) *progress = static_cast<int>(100.0 * pos / size);
    }
    return result;
}

std::string request(const LanSettings& settings, const std::string& id, int revision) {
    require(settings.roomCode.size() == 12 && id.size() == 12 && revision >= 0 && revision <= 10000);
    return "SH3-FILES-1 " + settings.roomCode + " " + id + " " + std::to_string(100000 + revision);
}
} // namespace

struct Publisher::Server {
    Winsock winsock;
    Socket listener;
    std::atomic<bool> stop{false};
    std::vector<uint32_t> peers;
    bool allowed(uint32_t address) {
        const std::lock_guard lock(mutex);
        return address && std::find(peers.begin(), peers.end(), address) != peers.end();
    }
    std::mutex mutex;
    std::shared_ptr<const std::string> career, mission;
    const LanSettings settings;
    const std::string id;
    int revision = 0;
    std::thread thread;

    Server(const LanSettings& room, std::string key, std::string data)
        : career(std::make_shared<const std::string>(std::move(data))), settings(room), id(std::move(key)) {
        const BOOL exclusive = TRUE;
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(room.port);
        require(room.host() && !setsockopt(listener.handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) &&
                !bind(listener.handle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) &&
                !listen(listener.handle, 8), "Не удалось открыть TCP-порт комнаты SH3. Проверь вторую панель хоста.");
        thread = std::thread([this] {
            std::vector<std::future<void>> transfers;
            while (!stop) {
                if (!readable(listener.handle)) continue;
                try {
                    sockaddr_in from{};
                    int length = sizeof(from);
                    auto client = std::make_shared<Socket>(accept(listener.handle, reinterpret_cast<sockaddr*>(&from), &length));
                    transfers.erase(std::remove_if(transfers.begin(), transfers.end(), [](auto& task) {
                        return task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                    }), transfers.end());
                    const auto ip = from.sin_addr.s_addr;
                    if (transfers.size() >= maxCaptains - 1 || !allowed(ip)) continue;
                    transfers.push_back(std::async(std::launch::async, [this, client, ip]() mutable {
                        const auto connection = std::move(client);
                        serve(connection->handle, ip);
                    }));
                } catch (const std::exception&) {
                    // A client can retry the same immutable snapshot.
                }
            }
            // Futures join here, before the server releases its settings and buffers.
        });
    }

    void serve(SOCKET client, uint32_t ip) {
        timeouts(client);
        const auto seed = request(settings, id, 0);
        const auto key = receive(client, seed.size());
        std::shared_ptr<const std::string> data;
        {
            const std::lock_guard lock(mutex);
            if (key == seed) data = career;
            else if (mission && key == request(settings, id, revision)) data = mission;
        }
        if (!data || stop || !allowed(ip)) return;
        const auto bytes = htonl(static_cast<u_long>(data->size()));
        sendAll(client, {reinterpret_cast<const char*>(&bytes), 4});
        sendAll(client, *data, &stop);
        shutdown(client, SD_SEND);
    }
    ~Server() {
        stop = true;
        thread.join();
    }
};

Publisher::Publisher(const LanSettings& room, std::string id, std::string data)
    : server_(std::make_unique<Server>(room, std::move(id), std::move(data))) {}
Publisher::~Publisher() = default;
void Publisher::setPeer(uint32_t address) { setPeers({address}); }
void Publisher::setPeers(std::vector<uint32_t> addresses) {
    const std::lock_guard lock(server_->mutex);
    server_->peers = std::move(addresses);
}
void Publisher::setMission(int revision, std::string data) {
    const std::lock_guard lock(server_->mutex);
    server_->mission = std::make_shared<const std::string>(std::move(data));
    server_->revision = revision;
}

std::string fetch(const LanSettings& room, const std::string& id, int revision, Progress& progress) {
    Winsock winsock;
    Socket client;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(room.port);
    require(!room.host() && InetPtonW(AF_INET, room.address.c_str(), &address.sin_addr) == 1);
    u_long mode = 1;
    require(!ioctlsocket(client.handle, FIONBIO, &mode));
    if (connect(client.handle, reinterpret_cast<sockaddr*>(&address), sizeof(address))) {
        fd_set writable{}, failed{};
        FD_SET(client.handle, &writable);
        FD_SET(client.handle, &failed);
        timeval timeout{3, 0};
        require(WSAGetLastError() == WSAEWOULDBLOCK &&
                select(0, nullptr, &writable, &failed, &timeout) == 1 && FD_ISSET(client.handle, &writable),
                "Нет связи с хостом по TCP. Проверь доступ к порту комнаты 36312.");
    }
    mode = 0;
    require(!ioctlsocket(client.handle, FIONBIO, &mode));
    timeouts(client.handle);
    sendAll(client.handle, request(room, id, revision));
    const auto header = receive(client.handle, 4);
    u_long size = 0;
    std::memcpy(&size, header.data(), 4);
    size = ntohl(size);
    require(size && size <= (revision ? 65536 : limit));
    return receive(client.handle, size, &progress);
}

} // namespace sh3::share
