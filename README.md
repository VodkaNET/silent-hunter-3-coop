<div align="center">

<img src="https://i.ibb.co/XxVs5WzZ/sh3logo.png" alt="Silent Hunter III" width="460">

# Silent Hunter 3 CO-OP Tools

**Welcome to cooperative Silent Hunter III!** Take up to seven friends on patrol in this timeless submarine simulator. Each of you commands a U-boat. You share a patrol grid, a clock, and a very good reason to keep the nearest destroyer busy.

[Installation](#installation) · [First patrol](#sail-a-career-patrol) · [Controls](#on-patrol) · [Build from source](#build-from-source)

![Two U-boats setting out on patrol](https://i.ibb.co/G3rZpJfs/sh3start.gif)

## A solo experience, shared with friends

Try a classic wolf pack attack. Approach a convoy from opposite sides and time your first salvo together. Or draw the escorts away while your friend slips in for a second attack. How close you sail and who takes the first shot are up to you.

![A torpedo attack during a co-op patrol](https://i.ibb.co/MrRMZQJ/sh3torpedo.gif)

*Let's see how brave that lone destroyer feels now.*

**How does it work?** Version 27 supports **2–8 captains** in a LAN room, one host and up to seven guests. SH3 runs the battle through its built-in multiplayer mode. The tools turn a career save into a shared patrol, synchronize time compression, and send every captain the patrol results. You can also take your boats into a standard LAN mission.

**Career progress**<br>
Results stay in the co-op logs. You can't yet resume a LAN patrol at sea or carry awards and progress back into your SH3 career.

## Installation

**1.** Install the same Windows build of Silent Hunter III and the same mods on every PC. Back up your careers in `Documents\SH3\data\cfg\Careers`.

**2.** Use **v27** on every PC to share boat profiles and optional realism settings. Extract your copy to a writable folder outside the game directory. If you have the source code, [build both executables](#build-from-source) first.

**3.** Connect all PCs to the same LAN or a trusted VPN that supports SH3's LAN lobby. Allow the tools through the firewall on **UDP and TCP port 36312**. Career and mission transfers are unencrypted.

### Mod support

The tools run alongside the 32-bit `sh3.exe` and need no `d3d9.dll` wrapper. Mods that change the executable or the memory layout of `Utils.dll` can interfere with time compression.

For career patrols, each PC needs write access to `data\MultiMissions\English` or `data\MultiMissions\German`. The host selects the mission language. The tools install generated scenarios there and temporarily update the LAN boat profiles. **Close SH3 before closing the tools** so they can restore the original profiles.

## Join a room

![Silent Hunter 3 CO-OP Tools control panel](https://i.ibb.co/27wtmmn1/image.png)

The panel is in Russian. Look for the bold labels below.

**1. All captains**<br>
Launch SH3 and leave it at the main menu. The tools detect the game automatically.

**2. Host**<br>
Run `SH3-LAN-Host.exe` and open **Комната** (Room). Share the 12-character room code and the IPv4 address of the shared LAN or VPN adapter.

**3. Each guest**<br>
Run `SH3-LAN-Guest.exe`, enter the host's address and code, and click **Подключиться** (Connect).

**4.** Wait until everyone appears in **Комната**. The host is #1. Guests take slots #2–8 in connection order. Click the pencil on your avatar to change your nickname or picture.

**Discord Rich Presence**<br>
Run the Discord desktop app alongside the host or guest panel. The **Discord Rich Presence** checkbox in **Комната** is on by default. Turn it off there to hide the activity. No extra files are needed.

While you wait, Discord shows *Waiting U-BOAT Ready...* and the room count. At sea it switches to *Hunts in the Atlantic Ocean* and shows your assigned grid, such as *Patrol: BD-39*, when available. The timer tracks real time, even at ×1024. Your room code and IP stay out of the activity.

Once you're connected, choose one of the two setups below. Both use SH3's **Multiplayer → LAN** lobby.

## Choose your mission

> **Experimental support for 3–8 players** — The tools assign numbered boat profiles in room order. Check that SH3 uses the same order and that all boats have a clear path out of port. Boats start 120 m apart along the host's heading, measured between centres. Long hulls get more space to avoid overlap. The legacy **Архив кампании** tab is for two players only.

**Optional LAN realism (experimental)**<br>
After selecting a boat, the host can enable **Общие настройки реализма** in either setup. Do this before creating the patrol or preparing a standard mission. The panel reads all 17 options from the host's saved `[Current]` section in `GameplaySettings.cfg`. Open **Настроить реализм** to adjust them. Clear **Расход батарей** for unlimited battery power. Leaving sharing off keeps SH3's LAN rules.

Guests receive the selection automatically. Each panel checks the local SH3 1.4 settings in memory during loading. At sea, check for **Все 17 настроек в SH3 совпадают** on each PC. The panel records the battery flag in `launch.log`. Some SH3 features may read their settings earlier. Check actual battery use while submerged.

The LAN option leaves configuration files alone. On a confirmed return, a detected menu reset or panel shutdown, the tools attempt to restore the previous local values if they still match the override. If SH3 keeps the last mission clock after a match, click **Вернуть местные настройки после матча** on each panel before playing another mission.

### Sail a career patrol

**1. Host**<br>
Create or load a career in SH3. For the first transfer, pick a name that none of the guests already use. Outfit your boat and check that SH3 lists an **In Base before mission** save. Only changes written to disk can be imported. Loading an earlier save in SH3 can erase later saves.

**2. Host**<br>
Open **Карьера → Совместный выход → Из базы SH3** (Career → Sail together → From base). Check the patrol number, grid and tower. Selecting **До похода** (Before mission) sends a copy of the **entire career** to the guests. If no departure orders are available, use **Выбрать .psc и отправить карьеру** with a single-player save made at sea.

**3. Each guest**<br>
Wait for **Карьера доступна** (Career available). Equip your boat in the local copy of the career and let SH3 save your changes. Click **Из базы SH3** and select your own **До похода** or latest **После похода** (After mission) record. The host supplies the orders and date. You can also use **Выбрать свой .psc** for a sea save or **Оставить лодку хоста** to keep the host’s equipment. Your local copy is preserved on reconnect.

**4. Host**<br>
Choose **Оснащение группы** (Group equipment) before creating the mission. This setting applies to everyone on the patrol.

| Setting | What goes to sea |
| --- | --- |
| **Рубка, орудия и эмблемы** (default) | Your saved tower, guns and emblems. SH3 supplies the LAN sensors, snorkel and special equipment. |
| **Штатное оснащение SH3** | All equipment comes from SH3. The tools skip the weapon preset changes. Try this if SH3 crashes during a patrol. |
| **Полный перенос** | The full set of supported upgrades from each save, as in v24. This mode is experimental. |

Check each captain’s slot and boat class. Repeated hull names get a suffix in the LAN mission only, so two U-707s can sail together as U-707 and U-707-2.

The host’s save assigns two shared orders automatically. **Reach the assigned grid** and **patrol it for 24 in-game hours**. Check the grid and the estimated centre on the career panel before sailing.

SH3 shows a circular arrival target in the mission orders. The tools track the host inside the surrounding rectangle using approximate chart boundaries. The two indicators can differ near the edges. Sail towards the centre and hold **Tab** to see the shared count. Coastal and irregular grids still need verification at sea.

Verify the departure date, which can include days spent in port. Click **Создать и отправить миссию** (Create and send mission). Wait for every guest to confirm installation and note the `Coop_…` mission name.

### Bring your boats into a standard mission

Open **Мультиплеер** (Multiplayer). Select your own **Из базы SH3** record or import a .psc file. Choose a LAN mission with enough playable submarines for everyone in SH3. It supplies the date, starting positions and orders.

### Start the match

**1.** The **host** creates a game in **Multiplayer → LAN** and selects the mission. Guests join **in the order shown in the tools room**. If the roster changes before launch, check the new slot numbers and regenerate the career mission.

**2.** Wait for profile preparation before clicking **Ready**. For a shared career, selecting the matching LAN mission starts preparation after every guest has installed it. For standard missions, or if automatic detection fails, the host clicks **Подготовить все панели** (Prepare all panels).

**3.** When the host sees **Все панели готовы** (All panels ready), each captain selects the exact boat class shown for their slot. If it was already selected, switch away and back to refresh the loadout. Guests click **Ready** and the host starts the game.

**Experimental crew stations.** With saved towers and guns on the supported SH3 1.4 build, each panel temporarily sets the local hull’s tower and gun presets in memory during LAN preparation. The panel checks the installed equipment catalog and crew layout first. It restores the presets when the simulation starts, preparation is cancelled or the loading timeout expires. It leaves Basic.cfg untouched. On unsupported builds only profile substitution is available. If you leave the lobby before launch, cancel preparation in the tools before starting another mission.

**4.** At **×1**, check every boat, the date and the time. Open crew management, assign gunners to every AA station and verify ammunition before accelerating. The tools transfer boat names and supported upgrades. SH3's LAN mode still supplies the crews and torpedoes. Let the tools locate the host before accelerating. Hold **Tab** to check the grid and status on each PC.

## On patrol

Once the host is inside the grid, even a stationary boat earns time. Leaving pauses the counter and returning resumes it. The entire group shares one clock. Brief position gaps of up to eight game seconds count only if both fixes are well inside the grid. Longer outages and jumps over 15 game minutes earn no time. Keep the host’s `patrol.log` if tracking stops.

![Navigating the chart during a shared patrol](https://i.ibb.co/tMP50HNT/sh3map.gif)

| Action | Control |
| :---: | :---: |
| Adjust mouse sensitivity | Open **Опции → Чувствительность мыши** on either panel. Try **50%** for slower movement. **Сбросить** restores 100%. |
| Change time compression | Host presses **Numpad +** or **Numpad −** in SH3. Tap several times to select a speed from **×1 to ×1024**. |
| Adjust the delay after the last tap | Host opens **Опции → Ожидание до ускорения** and picks **0.5, 1, or 2 seconds**. |
| Plot a course at high speed | By default, interacting with the map above ×32 requests ×1 for the entire group. Repeat the action at ×1. The host can disable this safeguard under **Опции → Свободная карта**. |
| Check patrol progress or results | Hold **Tab** in SH3. The scoreboard appears once the host confirms the results. |

Mouse sensitivity is local to each captain. The slider scales cursor movement from 10% to 200% inside the active SH3 window, including menus and the chart. The tools save host and guest values separately in `sh3-coop.ini` and leave Windows pointer settings alone. Guests can set it before joining. Mods that read raw mouse input may ignore cursor scaling.

Above ×32, keep SH3 in focus on every PC. The tools switch all players to the map. The host waits for all players to acknowledge the speed change. A lost connection or a clock stall of one second at high speed triggers a request for ×1.

### Record a career patrol

During a patrol, each panel writes a progress snapshot to `patrol.partial` in the session log folder. If SH3 closes unexpectedly, keep that file, `launch.log`, the CSV and its matching `.exit.log`. A snapshot helps diagnose an interrupted patrol. It cannot reload the battle or award points.

Confirming the return date or saving the results freezes the shared patrol time. Each panel records the grid, accumulated seconds and both objective statuses in `patrol.state` in the session log folder. Confirming the scores also writes `results.state`. Keep the entire session folder, including `departure`.

**1. Host**<br>
Open **Personal Results** in SH3 with all players visible. If the preview doesn't appear automatically, press **Ctrl + Shift + F8**.

**2.** Check each captain's tonnage and renown. If names differ between SH3 and the tools, match each captain to one row under **Карьера → Совместный выход** and click **Сохранить итоги и отправить гостям** instead of using the shortcut.

If a boat was lost, check **Лодка потеряна** beside that captain before confirming the scores. SH3's multiplayer results do not report the fate of each boat to the tools.

**3.** To confirm the preview in SH3, press **Ctrl + Shift + F9** while it's visible. Wait for **Все гости сохранили итоги** (All guests saved the results) before closing the game.

**Сохранить только дату возвращения** records the return date and patrol progress without a scoreboard. Confirm the results table even if no one sank a ship.

### Sail again with your personal results

**Experimental in v27.** Use a career with a completed patrol and a matching **До похода** snapshot for the LAN departure. A standalone sea save is insufficient. Every captain needs their own copy of this career and their own session log. Use matching Basic.cfg and Flotilla.cfg files.

1. Close SH3 after the results have arrived. Before joining the next room, open **Карьера → Возвращение** on each PC. Guests can do this offline.
2. Check the latest report or choose your own `results.state`. Locate sh3.exe and the original `Patrols_0.cfg` if prompted. For older reports, tick **Моя лодка потеряна** if needed.
3. Review the personal tonnage, renown, awards, boat and next orders. Click **Создать продолжение в SH3**. The tools create a separate `COOP_…` career and refuse to replace an existing folder.
4. Open that career in SH3 and check the new **До похода** entry. Equip your boat and save. For the next LAN match, select the new career on both panels and have the host generate the mission as usual.

The tools apply each captain's confirmed score once. Co-op uses positive renown as captain XP, reads medal thresholds from Basic.cfg and adds crew awards to the pool for manual distribution in port. A lost boat gets a new number, keeping the class, upgrades and crew. The shared calendar includes refit days. The next grid comes from the flotilla's monthly orders. The LAN scoreboard only reports tonnage and renown. Individual ship counts, aircraft kills, damage and casualties cannot be reconstructed from those totals.

## Build from source

Install **Visual Studio 2022** with **Desktop development with C++**, the x86 build tools, a Windows SDK, and **CMake 3.21+**. Dear ImGui and the application assets are included.

Run these commands in PowerShell from the repository root.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32 -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build --config Release --target sh3_panel
Copy-Item .\build\Release\sh3_sync_panel_v27.exe .\build\Release\SH3-LAN-Host.exe
Copy-Item .\build\Release\sh3_sync_panel_v27.exe .\build\Release\SH3-LAN-Guest.exe
```

The two copies use their filenames to select the host and guest roles. Keep those names when sharing the executables. To work in Visual Studio, open `build\SilentHunter3Coop.sln` and select **Release | Win32**.

</div>
