<div align="center">

<img src="https://i.ibb.co/XxVs5WzZ/sh3logo.png" alt="Silent Hunter III" width="460">

# Silent Hunter 3 CO-OP Tools

**Welcome to cooperative Silent Hunter III!** Take up to seven friends on patrol. Each captain commands a U-boat. You share the patrol grid, the clock, and the trouble you get into.

[Installation](#installation) · [First patrol](#first-patrol) · [Return to port](#return-to-port) · [Build from source](#build-from-source)

![Two U-boats setting out on patrol](https://i.ibb.co/G3rZpJfs/sh3start.gif)

</div>

<h2 align="center">Installation</h2>

1. Use the same SH3 version, mods, and CO-OP Tools release on every PC. Back up your careers in `Documents\SH3\data\cfg\Careers`.
2. Extract the tools outside the game folder. Connect everyone to the same LAN or trusted VPN and allow TCP and UDP port `36312`.
3. Start SH3 and leave it at the main menu. The **host** runs `SH3-LAN-Host.exe` and shares the room code and IPv4 address from **Комната**. **Guests** run `SH3-LAN-Guest.exe`, enter both, and click **Подключиться**.

<h2 align="center">First patrol</h2>

1. **Host** — Open **Карьера → Совместный выход → Из базы SH3** and select a **До похода** (In Base before mission) save. This sends a copy of the career to every guest.
2. **Guests** — Equip your boat in your copy of the career, save in SH3, then select your own save under **Из базы SH3**.
3. **Host** — Check the roster, click **Создать и отправить миссию**, and wait for installation to finish on every PC. Select the new `Coop_…` mission in **Multiplayer → LAN**.
4. **Everyone** — Guests join the LAN lobby in the order shown in **Комната**. Once the host sees **Все панели готовы**, select your assigned boat class. Guests click **Ready** and the host starts the patrol.

At sea, the host uses **Numpad + / −** to change time compression. Hold **Tab** to check progress. Keep the host’s boat inside the assigned grid for 24 in-game hours.

**Standard missions** — Import your boats under **Мультиплеер**. The host chooses a regular LAN mission and clicks **Подготовить все панели** before everyone selects their boat class.

<h2 align="center">Return to port</h2>

1. **Host** — Open **Personal Results** in SH3. Check each score in **Карьера → Совместный выход**, mark any lost boats with **Лодка потеряна**, and click **Сохранить итоги и отправить гостям**.
2. **Everyone** — Once all guests have saved the results, close SH3. Open **Карьера → Возвращение** and click **Создать продолжение в SH3**. Load your new `COOP_…` career for the next patrol.

Career continuation is experimental and requires at least one completed SH3 career patrol and a matching pre-mission save.

<h2 align="center">Build from source</h2>

Install **Visual Studio 2022** with **Desktop development with C++**, the x86 tools, a Windows SDK, and **CMake 3.21+**. Run these commands in PowerShell from the repository root.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32 -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build --config Release --target sh3_panel
Copy-Item .\build\Release\sh3_sync_panel_v27.exe .\build\Release\SH3-LAN-Host.exe
Copy-Item .\build\Release\sh3_sync_panel_v27.exe .\build\Release\SH3-LAN-Guest.exe
```

The two executables in `build\Release` use their filenames to select the host and guest roles. Keep those names when sharing them.
