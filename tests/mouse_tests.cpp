#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "game_input.h"
#include "ally_camera.h"

#include <iostream>
#include <stdexcept>

using sh3::MouseSensitivity;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Pointer {
    MouseSensitivity sensitivity;
    POINT current{};
    int writes = 0;
    bool writable = true;

    bool packet(LONG dx, LONG dy) {
        const POINT to{current.x + dx, current.y + dy};
        const auto inside = [](POINT p) {
            const RECT client{-1000, -1000, 1000, 1000};
            return PtInRect(&client, p) != FALSE;
        };
        bool handled = sensitivity.filter(current, to, inside, [&](POINT p) {
            ++writes;
            if (writable) current = p;
            return writable;
        });
        if (!handled) current = to;
        return handled;
    }
};

void motion() {
    Pointer p;
    require(!p.packet(5, -5) && !p.writes, "Default consumed movement");
    p.sensitivity.set(10);
    for (int i = 0; i < 10; ++i) p.packet(-1, 1);
    require(p.current.x == 4 && p.current.y == -4, "Slow movement lost");
    p.sensitivity.set(55);
    for (int i = 0; i < 100; ++i) p.packet(1, -2);
    require(p.current.x == 59 && p.current.y == -114, "Fraction drift");
    p.sensitivity.set(50);
    p.current = {300, 240}; // SH3 re-centred between packets.
    require(p.packet(20, -8) && p.current.x == 310 && p.current.y == 236, "Camera jumped");
    p.packet(1, 0);
    p.sensitivity.reset(); // Alt+Tab or a new sh3.exe.
    p.packet(1, 0);
    require(p.current.x == 310, "Stale fraction after focus change");
    p.sensitivity.set(200);
    p.packet(5, -9);
    require(p.current.x == 320 && p.current.y == 218, "Fast movement");
    p.current = {994, 0};
    const int writes = p.writes;
    require(!p.packet(4, 0) && !p.packet(9, 0) && !p.packet(-10, 0) && p.writes == writes,
            "Redirected a move across the game boundary");
    p.writable = false;
    require(!p.packet(-7, 0) && p.current.x == 990, "Swallowed a failed move");
    p.sensitivity.set(500);
    require(p.sensitivity.percent() == 100, "Invalid sensitivity accepted");
}

void hotkeys() {
    sh3::DoubleTap key;
    require(!key.down(100) && !key.down(160),"Held key counted as two taps");
    key.up();
    require(key.down(450),"Second tap lost");
    key.up();
    require(!key.down(470),"Third tap reused the previous pair");
    key.up();
    require(!key.down(821),"Late tap accepted");
    key.up();
    require(key.down(901),"Next pair missing");
    key.reset();
    require(!key.down(0xfffffffe),"Unexpected first tap");
    key.up();
    require(key.down(24),"Tick wrap broke double tap");
    key.reset();
    require(!key.down(50),"Stale tap after focus change");
    key.interrupt();
    require(key.held() && !key.down(59),"Interrupted key repeated");
    key.up();
    require(!key.down(67),"Another key did not cancel the pair");
}

void cameras() {
    using namespace sh3::camera;
    const Transform t{{0,0,-1},{0,1,0},{1,0,0},{100,2,200}};
    const auto p=t.local({103,5,199});
    require(t.valid() && p.x==1 && p.y==3 && p.z==3 && !Transform{}.valid(),"Parent transform");
    const auto view=viewpoint({0,0,11},{0,0,1});
    require(view.x==0 && view.y==.7f && view.z==6.5f,"Unexpected render scale");
    Fleet fleet{0,false,{"U-707","U-707-2","U-707-3"}};
    std::vector<Target> scene{{784,"Port",{}},{32,"U-707-3",{}},{24,"u-707-2",{}},{16,"U-707",{}}};
    auto slots=match(fleet,scene,{});
    require(slots[1].address==24 && slots[2].address==32,"Unit order depended on discovery");
    require(next(slots,0,0,7)==1u && next(slots,0,1,7)==2u && next(slots,0,2,7)==1u,"Ally rotation");
    require(!next(slots,0,1,1) && next(slots,1,1,3)==0u,"Skipped or disconnected slots");
    scene.push_back({31,"U-707-3",{}});
    require(!match(fleet,scene,{})[2].address,"Duplicate unit labels");
    scene.clear();
    fleet={3,true,{}};
    for (unsigned i=0;i<8;++i) {
        fleet.units.push_back("U-"+std::to_string(i));
        scene.insert(scene.begin(),{100+i,"NSS_Uboat7c",{2,0,12.f*i},{0,0,1}});
    }
    slots=match(fleet,scene,{2,0,36});
    for (size_t i=0;i<slots.size();++i) require(slots[i].address==100+i,"Eight-boat formation");
    fleet.units.resize(3);
    scene.erase(scene.begin(),scene.begin()+5);
    fleet.self=1;
    slots=match(fleet,scene,{2,0,12});
    require(slots[0].address==100 && slots[2].address==102,"Bow direction for middle slot");
    fleet.formation=false;
    require(!match(fleet,scene,{2,0,12})[2].address,"Ordinary mission assumed a patrol formation");
    fleet.formation=true;
    scene[0].position.x+=8;
    require(!match(fleet,scene,{2,0,12})[2].address,"Invalid formation accepted");
}

void profiles() {
    wchar_t file[MAX_PATH]{};
    require(GetTempFileNameW(std::filesystem::temp_directory_path().c_str(), L"sh3", 0, file) != 0,
            "Temp file");
    struct Cleanup {
        const wchar_t* file;
        ~Cleanup() { DeleteFileW(file); }
    } cleanup{file};
    using K = sh3::GameKeys;
    auto keys=K::load(file,true);
    require(keys.keys==K{}.keys && !keys.bind(K::camera,VK_TAB) && !keys.bind(K::camera,VK_ESCAPE) &&
            !keys.bind(K::faster,VK_F12),"Key defaults or conflict");
    require(keys.bind(K::camera,VK_F6) && keys.bind(K::faster,VK_F12) &&
            keys.bind(K::slower,'P') && keys.save(file,true),"Cannot remap");
    require(K::load(file,false).keys==K{}.keys && K::load(file,true).keys==keys.keys,"Host/guest keys mixed");
    require(K{}.save(file,true) && K::load(file,true).keys==K{}.keys,"Reset bindings");
    WritePrivateProfileStringW(L"Host",L"GameKeys",L"11",file);
    require(K::load(file,true).keys==K{}.keys,"Invalid keys");
    using M = MouseSensitivity;
    require(M::load(file, true) == 100 && M::load(file, false) == 100, "Default setting");
    require(M::save(file, true, 55) && M::save(file, false, 80), "Saving profiles");
    require(M::load(file, true) == 55 && M::load(file, false) == 80, "Profiles mixed");
    require(!M::save(file, true, 0) && M::save(file, false, 100) &&
            M::load(file, true) == 55 && M::load(file, false) == 100, "Reset changed host");
    WritePrivateProfileStringW(L"Host", L"MouseSensitivity", L"-1", file);
    require(M::load(file, true) == 100, "Invalid config");
}
} // namespace

int main() {
    try {
        motion();
        hotkeys();
        cameras();
        profiles();
        std::cout << "Mouse movement, boundaries and independent settings passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
