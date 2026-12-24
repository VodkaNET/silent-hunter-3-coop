<h1 align="center">
  <img src="assets/readme/atlantic.jpg" alt="Silent Hunter 3 CO-OP Tools" width="100%">
</h1>

<p align="center">
  <strong><a href="https://github.com/VodkaNET/silent-hunter-3-coop/releases">Releases</a></strong> &nbsp; · &nbsp;
  <a href="https://www.moddb.com/mods/silent-hunter-3-co-op-tools">ModDB</a> &nbsp; · &nbsp;
  <a href="https://discord.gg/HHJuX22pka">Discord</a> &nbsp; · &nbsp;
  <a href="https://boosty.to/vodkanet">Support on Boosty</a>
</p>

**Welcome aboard, fellow captains!** Take up to seven friends on patrol in *Silent Hunter III*. Each of you commands a separate U-boat. You share the patrol orders, the clock and the trouble you get into.

[How it works](#how-it-works) · [Installation](#installation) · [First patrol](#first-patrol) · [At sea](#at-sea) · [Return to port](#return-to-port) · [Build from source](#build-from-source)

## How it works

**The host leads the campaign.** CO-OP Tools generates a LAN mission from the host’s current single-player mission. The career save sets the date, patrol grid and campaign progress for everyone.

**Each captain outfits a boat.** Guests receive a copy of the shared career, choose their equipment and manage their crews. Their panels send the boat profiles back to the host before departure.

**Patrol results carry over.** The host reviews the shared combat log and ends the patrol. Once everyone has saved the results, each captain can create a continuation in SH3 and load it for the next patrol.

<p align="center">
  <a href="https://i.ibb.co/mCqFRDdr/sh3-Azmwyw-B0ng.png"><img src="https://i.ibb.co/mCqFRDdr/sh3-Azmwyw-B0ng.png" width="49%" alt="A two-player career patrol in the SH3 multiplayer mission list"></a>
  <a href="https://i.ibb.co/mVbwJfZp/sh3-NM4-Gy-V2n-Q0.jpg"><img src="https://i.ibb.co/mVbwJfZp/sh3-NM4-Gy-V2n-Q0.jpg" width="49%" alt="A player’s career U-boat alongside the quay in multiplayer"></a>
  <br>
  <em>Sample orders · Depart Saint-Nazaire, patrol grid BE52 for 24 hours and return to port.</em>
</p>

## Installation

> [!IMPORTANT]
> **Early Access** · Expect bugs and some extra setup. Back up your careers in `Documents\SH3\data\cfg\Careers` before sharing a save.
>
> **LAN only** · Everyone must be on the same local network. For online play, use a stable internet connection and a trusted virtual LAN such as Radmin VPN.

1. **Match your installations.** Use the same SH3 version, mods and [CO-OP Tools release](https://github.com/VodkaNET/silent-hunter-3-coop/releases) on every PC. Extract the tools outside the game folder.
2. **Connect to the same network.** Allow TCP and UDP traffic on port `36312` on your shared LAN. Start SH3 and leave it at the main menu.
3. **Open the panel for your role.** Select **EN** at the top to follow this guide in English. The panel remembers your choice.

| Role | Launch | In the **Room** tab |
| --- | --- | --- |
| Host | `SH3-LAN-Host.exe` | Share the room code and the IPv4 address for your shared network with the guests. |
| Guest | `SH3-LAN-Guest.exe` | Enter the host’s address and room code, then click **Connect**. |

## First patrol

1. **Host — Share the career.** Open **Career → Sail together → Choose save**. Select a green **✓ REC** entry and click **Share career**. If the list is empty, browse to your SH3 **Careers** folder.
2. **Guests — Outfit your boats.** Equip your boat in the shared career and return to the SH3 main menu. When SH3 saves, the guest panel sends your boat profile automatically. If SH3 skips the save, use **Choose save** or **Keep the host’s boat**.
3. **Host — Generate the mission.** Check the [boat loadouts](https://i.ibb.co/0RC5GKBH/SH3-LAN-Host-Vt3jovv0-BI.png), confirm the profiles have transferred and review the realism settings. Click **Create and send mission**.
4. **Host — Open the lobby.** Once everyone has the mission, select the new `Coop_…` mission in **Multiplayer → LAN**. The panels prepare automatically. Use **Prepare manually** only if the panels miss the lobby.
5. **Everyone — Join in order.** Guests join the lobby in the order shown in **Room**. Once the host sees **All panels ready**, everyone selects their assigned boat class. Guests click **Ready** and the host starts the patrol.

**Playing a standard mission?** Import your boats under **Multiplayer**. The host chooses a regular LAN mission and clicks **Prepare all panels** before anyone selects a boat class.

## At sea

![Two U-boats setting out on patrol](https://i.ibb.co/G3rZpJfs/sh3start.gif)

Keep the **host’s boat** inside the assigned grid for **24 in-game hours**. The other captains can spread out to search for shipping and regroup when someone spots a convoy.

| Default control | Action |
| --- | --- |
| <kbd>Numpad +</kbd> / <kbd>Numpad −</kbd> | Increase or decrease time compression in any multiplayer mission (host only). |
| Hold <kbd>Tab</kbd> | Check patrol progress and the shared score. |
| Press <kbd>F12</kbd> | Enter free view. |
| Double-tap <kbd>F12</kbd> | Jump to the next loaded allied boat (experimental). |

You can change the time compression and camera keys in **Options**.

## Return to port

> [!WARNING]
> Career continuation is experimental. You need at least one completed SH3 career patrol and a matching pre-mission save.

1. **Host — Review the results.** Hold **Tab** to check the shared score. In **Career → Sail together**, mark any **Lost boats**. The first captain to report a shared sighting gets credit by default. Change the credited captain if needed, then click **End patrol using combat log**.
2. **Everyone — Save and exit.** Wait for all guests to save the results before closing SH3.
3. **Everyone — Continue the campaign.** Open **Career → Return to port** and click **Create continuation in SH3**. Load your new `COOP_…` career for the next patrol.

## Build from source

Install **Visual Studio 2022** with **Desktop development with C++**, the x86 tools, a Windows SDK and **CMake 3.21+**. Run these commands in PowerShell from the repository root.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32 -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build --config Release --target sh3_panel
Copy-Item .\build\Release\sh3_sync_panel_v0.36.1.exe .\build\Release\SH3-LAN-Host.exe
Copy-Item .\build\Release\sh3_sync_panel_v0.36.1.exe .\build\Release\SH3-LAN-Guest.exe
```

The two executables in `build\Release` use their filenames to select the host and guest roles. Keep those names when sharing them.

---

<p align="center">
  Share a patrol story on <a href="https://discord.gg/HHJuX22pka">Discord</a> or <a href="https://github.com/VodkaNET/silent-hunter-3-coop/issues">report a bug</a>.<br>
  <strong>Good hunting, captains!</strong>
</p>
