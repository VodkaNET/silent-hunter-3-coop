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
3. Start SH3 and leave it at the main menu. The **host** runs `SH3-LAN-Host.exe` and shares the room code and IPv4 address from **Room**. **Guests** run `SH3-LAN-Guest.exe`, enter both, and click **Connect**.

Select **EN** at the top of either panel to follow this guide in English. The panel remembers your choice.

<h2 align="center">First patrol</h2>

1. **Host** — Open **Career → Sail together → Choose save**. Select a green **✓ REC** entry and click **Share career**. If the list is empty, browse to your SH3 **Careers** folder.
2. **Guests** — Equip your boat in the shared career and return to the main menu. When SH3 saves, the guest panel automatically sends your boat profile to the host. If SH3 skips the save, use **Choose save** or **Keep the host’s boat**.
3. **Host** — Check the boats, loadout transfer and realism settings. Click **Create and send mission**. Once everyone has it, select the new `Coop_…` mission in **Multiplayer → LAN**. The panels prepare automatically. Use **Prepare manually** only if the lobby goes undetected.
4. **Everyone** — Guests join the LAN lobby in the order shown in **Room**. Once the host sees **All panels ready**, select your assigned boat class. Guests click **Ready** and the host starts the patrol.

At sea, the host uses **Numpad + / −** to change time compression. Press **F12** for free view or double-tap it to jump to the next loaded allied boat (experimental). Change these keys in **Options**. Hold **Tab** to check progress. Keep the host’s boat inside the assigned grid for 24 in-game hours.

**Standard missions** — Import your boats under **Multiplayer**. The host chooses a regular LAN mission and clicks **Prepare all panels** before everyone selects their boat class.

<h2 align="center">Return to port</h2>

1. **Host** — Hold **Tab** to see the shared score. In **Career → Sail together**, mark any **Lost boats** and click **End patrol using combat log**. The first report gets credit for a shared sighting. You can change the captain before ending the patrol.
2. **Everyone** — Once all guests have saved the results, close SH3. Open **Career → Return to port** and click **Create continuation in SH3**. Load your new `COOP_…` career for the next patrol.

Career continuation is experimental and requires at least one completed SH3 career patrol and a matching pre-mission save.

<h2 align="center">Build from source</h2>

Install **Visual Studio 2022** with **Desktop development with C++**, the x86 tools, a Windows SDK, and **CMake 3.21+**. Run these commands in PowerShell from the repository root.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32 -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build --config Release --target sh3_panel
Copy-Item .\build\Release\sh3_sync_panel_v0.36.0.exe .\build\Release\SH3-LAN-Host.exe
Copy-Item .\build\Release\sh3_sync_panel_v0.36.0.exe .\build\Release\SH3-LAN-Guest.exe
```

The two executables in `build\Release` use their filenames to select the host and guest roles. Keep those names when sharing them.
