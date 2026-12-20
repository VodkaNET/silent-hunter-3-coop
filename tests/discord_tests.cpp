#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "discord_presence.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <cstdio>
#include <stdexcept>

namespace {
using winrt::Windows::Data::Json::JsonObject;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// This server never opens a real Discord endpoint, even if Discord is running.
struct Server {
    std::wstring prefix = L"sh3-presence-test-" + std::to_wstring(GetCurrentProcessId()) + L"-";
    winrt::handle pipe{CreateNamedPipeW((L"\\\\.\\pipe\\" + prefix + L"2").c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_REJECT_REMOTE_CLIENTS,
        1, 8192, 8192, 0, nullptr)};

    void read(void* data, DWORD size) {
        DWORD n = 0;
        check(ReadFile(pipe.get(), data, size, &n, nullptr) && n == size, "read");
    }

    std::string receive(DWORD op) {
        DWORD header[2]{};
        read(header, sizeof(header));
        check(header[0] == op && header[1] < 8192, "unexpected IPC header");
        std::string body(header[1], '\0');
        read(body.data(), header[1]);
        return body;
    }

    void send(DWORD op, const std::string& body, bool split = false) {
        DWORD n = 0;
        DWORD header[]{op, static_cast<DWORD>(body.size())};
        check(WriteFile(pipe.get(), header, sizeof(header), &n, nullptr) && n == sizeof(header), "header");
        if (split) Sleep(300);
        if (!body.empty()) check(WriteFile(pipe.get(), body.data(), header[1], &n, nullptr) && n == header[1], "body");
    }

    void connect() {
        check(ConnectNamedPipe(pipe.get(), nullptr) || GetLastError() == ERROR_PIPE_CONNECTED, "connect");
        check(receive(0) == R"({"v":1,"client_id":"1583933516687876119"})", "application id");
        send(3, "keepalive");
        check(receive(4) == "keepalive", "ping before ready");
        send(1, R"({"cmd":"DISPATCH", "evt": "READY", "data":{}})", true);
    }

    double activity(const wchar_t* details, const wchar_t* state, int players) {
        const auto cmd = JsonObject::Parse(winrt::to_hstring(receive(1)));
        check(cmd.GetNamedString(L"cmd") == L"SET_ACTIVITY", "command");
        const auto args = cmd.GetNamedObject(L"args");
        check(args.GetNamedNumber(L"pid") == GetCurrentProcessId(), "pid");
        const auto activity = args.GetNamedObject(L"activity");
        check(activity.GetNamedString(L"details") == details && activity.GetNamedString(L"state") == state, "labels");
        check(activity.GetNamedObject(L"assets").GetNamedString(L"large_image") == L"sh3_coop", "asset");
        const auto size = activity.GetNamedObject(L"party").GetNamedArray(L"size");
        check(size.GetNumberAt(0) == players && size.GetNumberAt(1) == 8, "party");
        send(1, R"({"cmd":"SET_ACTIVITY","evt":null,"nonce":"1","data":{}})");
        return activity.GetNamedObject(L"timestamps").GetNamedNumber(L"start");
    }

    void cleared() {
        check(receive(1).find(R"("activity":null)") != std::string::npos, "clear activity");
    }
};

void test() {
    Server server;
    {
        sh3::discord::Presence presence(server.prefix);
        presence.update(true, 0, false, "BD39", 0);
        server.connect();
        const auto waiting = server.activity(L"Waiting U-BOAT Ready...", L"Players", 1);
        Sleep(1100);
        presence.update(true, 123, true, "BD39", 2);
        const auto start = server.activity(L"Hunts in the Atlantic Ocean", L"Patrol: BD-39", 2);
        check(start > waiting && waiting > 0, "patrol timer");
        presence.update(true, 123, false, "BD39", 2);
        Sleep(400);
        presence.update(true, 123, true, "BD39", 8);
        check(server.activity(L"Hunts in the Atlantic Ocean", L"Patrol: BD-39", 8) == start, "stable timer");
        server.send(2, "{}");
        Sleep(400);
        check(DisconnectNamedPipe(server.pipe.get()), "disconnect");
        presence.update(true, 123, true, "AL36", 3);
        server.connect();
        check(server.activity(L"Hunts in the Atlantic Ocean", L"Patrol: AL-36", 3) == start, "reconnect");
        presence.update(true, 123, true, "bad\"grid", 3);
        server.activity(L"Hunts in the Atlantic Ocean", L"Players", 3);
        presence.update(true, 0, false, "AL36", 1);
        check(server.activity(L"Waiting U-BOAT Ready...", L"Players", 1) > start, "return to port");
        presence.update(false, 0, false, {}, 1);
        server.cleared();
        check(DisconnectNamedPipe(server.pipe.get()), "disabled");
        presence.update(true, 0, false, {}, 1);
        server.connect();
        server.activity(L"Waiting U-BOAT Ready...", L"Players", 1);
    }
    server.cleared();
}
} // namespace

int main() {
    try {
        winrt::init_apartment();
        test();
        winrt::uninit_apartment();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    } catch (const winrt::hresult_error& e) {
        std::fwprintf(stderr, L"%ls\n", e.message().c_str());
        return 1;
    }
}
