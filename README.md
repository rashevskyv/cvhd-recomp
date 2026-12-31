# Castlevania: Harmony of Despair (Xbox 360) on Nintendo Switch

Static recompilation of the Xbox Live Arcade game for Nintendo Switch (homebrew NRO, libnx + deko3d), with Linux and
Windows builds as well (the SDK's Vulkan renderer), built on the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk).
**No game data is included.** You need your own copy of the XBLA package (`tools/stfs_extract.py` unpacks it).

> **EXPERIMENTAL. READ THIS FIRST.**
>
> - **Switch: 60 fps at stock CPU and GPU clocks**, measured in handheld mode on six test levels of one console.
>   The port raises the memory clock to 1600 MHz and overclocks nothing. Docked mode is not measured yet. Level 1
>   has a short hitch just after you enter it (one frame of up to 66 ms).
> - **No multiplayer.** The Xbox 360 game has online play through Xbox LIVE only and no local co-op. The port
>   cannot do either. Only one controller is used.
> - **Very little testing.** Only a few hours of single-player were played, on one console. Most stages, all
>   six characters and most menus have not been checked. All DLC load (see DLC), with very little testing.
> - **Graphical glitches are possible**, and so are **crashes and freezes**. Save data may be lost.
> - Use at your own risk. Quit with EXIT GAME in the port menu, not by resetting the console.

## Install

Download your platform from [Releases](https://github.com/rashevskyv/cvhd-recomp/releases). The release files contain
the recompiled game program, which is a derived work of the game, but no game data (no graphics, sound or text). Use
them only with a copy of the game you own. You can also build everything yourself (see Build).

First extract your XBLA package and its title update (TU, version 0.0.2.4, needed by DLC chapters 8-11):
`python tools/stfs_extract.py <package> <out>`. From the game you need `default.xex` and `data/`; from the title
update `default.xexp`, `data/player_dll/*.dllp` and its `data/` files.

**Builds from the repository after 0.300 are recompiled from the title update** and need its files; the release
0.292/0.295 is recompiled from the base game and must NOT get `default.xexp` (a patch the program was not made from
breaks it).

**Switch** (Atmosphère and hbmenu):
1. Unzip the Switch zip to the root of the SD card. It creates `sdmc:/switch/cvhd/` (`cvhd.nro`, `deko3d`; the shaders are inside the NRO).
2. Copy `default.xex` and `data/` into `sdmc:/switch/cvhd/game/`.
   Builds after 0.300: also `default.xexp` into `game/`, the six `dll*.dllp` into `game/data/player_dll/`, and the
   whole extracted title update into `sdmc:/switch/cvhd/update/` (the game reads `update:\data\...`; the log
   prints a WARNING when these files are missing).
3. Start as a title takeover: hold R on any game and launch "Castlevania HD". Applet mode is not tested.

Logs: `sdmc:/switch/cvhd/cvhd_log.txt` and `cvhd_rex_log.txt`.

**Nintendo Switch 2** (homebrew under kaiHEN; **experimental: not run on a console yet**, no release, build it yourself):
the same folder and game files as on the Switch, without `deko3d` (this build draws with Vulkan, OunceVK).
The port's settings menu is not drawn. Hold L3 + R3 for one second to leave the game.

**Windows 10/11 x64 and Linux x86-64** (a GPU with Vulkan 1.1):
1. Unpack the zip (Windows) or the tar.gz (Linux).
2. Put `default.xex` and `data/` into a folder `game/` next to `cvhd.exe` (Linux: next to `cvhd`). Builds after
   0.300: the title update as on the Switch, `update/` next to the exe.
3. Start `cvhd.exe` (Linux: `./cvhd.sh`). Or pass `--game_data_root=<folder>`.

The PC builds were only checked up to the title screen. They do not have the Switch settings menu.

**Android 11 or newer, arm64, Vulkan 1.1** (**experimental: not run on a device yet**):
1. Install the APK (from Releases since 0.324, signed with a debug key, or build it yourself) and start it. Press "Allow all files access": the game folder is `/sdcard/CastlevaniaHD/`.
2. Copy `default.xex` and `data/` into `/sdcard/CastlevaniaHD/game/`.
3. Copy the title update package (`TU_...`) and your DLC packages, as they are, into `/sdcard/CastlevaniaHD/install/`.
4. Go back to the app. It lists what it found and what is missing. Press "Start". The first start unpacks the packages:
   the screen stays black until this ends. The start screen shows the result the next time you open it
   (`/sdcard/CastlevaniaHD/logs/install.log`).

The GPU driver must also have the Vulkan features `independentBlend`, `fragmentStoresAndAtomics` and
`vertexPipelineStoresAndAtomics`. Without one of them the game closes at the start; the newest file in
`/sdcard/CastlevaniaHD/logs/` names it. Systems with 16 KB memory pages are not supported.

Saves and installed DLC are in `/sdcard/CastlevaniaHD/user/cvhd/`, logs in `/sdcard/CastlevaniaHD/logs/`. Both stay when you
uninstall the app.

## DLC and the title update

All 12 DLC packages work in builds after 0.300: the six characters (**Simon, Richter, Maria, Julius, Yoko, Getsu
Fuma**), chapters 7-11 and the two BGM packs. Chapters 8-11 need the **title update** (TU, version 0.0.2.4), and
builds after 0.300 need it for every game, DLC or not. The release 0.292/0.295 is made from the base game: it must
not get the TU, and there chapters 8-11 crash the game about 40 s after start. Playing DLC content has had very
little testing.

The port includes no DLC and no title update. You need your own files: the STFS packages from an Xbox 360 hard drive
or USB stick. The DLC packages are in `Content/0000000000000000/58410A7A/00000002/` (one file per DLC, content type
2). The title update is a file named `TU_...` (content type `B0000`, title `58410A7A`), for example from an Xbox 360
system cache. Install them in one of two ways. Both give the same files on the SD card:

| What | Where on the SD card |
|---|---|
| each DLC | `sdmc:/switch/cvhd/user/0000000000000000/58410A7A/00000002/<name>/` and `.../58410A7A/Headers/00000002/<name>.header` |
| the title update | `sdmc:/switch/cvhd/update/` (all its files) |
| the title update's code patches | `sdmc:/switch/cvhd/game/default.xexp` and `sdmc:/switch/cvhd/game/data/player_dll/*.dllp` |

### Way 1: with the script (Python 3)

1. Insert the SD card into the PC. Run, with all your packages (DLC and the title update):
   ```
   python tools/dlc_install.py <SD>/switch/cvhd "<path>/TU_1C422JQ_..." "<path>/Ch07..." "<path>/Add Character - Simon Belmont"
   ```
   `<SD>` is the root of the SD card. You can also give any folder and copy its contents to `sdmc:/switch/cvhd/` later.
2. The script checks every file (title `58410A7A`, content type 2 = DLC or `B0000` = title update) and writes the
   files of the table above. It refuses other packages.
3. Start the game on the Switch.

### Way 2: with the Windows version of the port

1. Make a folder `install` next to the `game` folder of the Windows port and copy the package files into it as they
   are (no renaming, no unpacking).
2. Start `cvhd.exe` once. Before the game loads, it unpacks every package: a DLC into `Documents\cvhd\0000000000000000\...`,
   the title update into `update\` next to `cvhd.exe` and its `default.xexp` / `*.dllp` into `game\`. Each installed
   package moves to `install\done\`. Close the game.
3. Copy to the SD card:
   - `Documents\cvhd\0000000000000000` to `sdmc:/switch/cvhd/user/0000000000000000`;
   - `update\` (next to `cvhd.exe`) to `sdmc:/switch/cvhd/update/`;
   - `game\default.xexp` to `sdmc:/switch/cvhd/game/`, and `game\data\player_dll\*.dllp` to
     `sdmc:/switch/cvhd/game/data/player_dll/`.

This needs a Windows build made after 0.303 (the release 0.292 has no installer and no title update support).

The Switch build has the same installer: package files put as they are into `sdmc:/switch/cvhd/install/` are unpacked
at the next start (one `[install]` line per package in `sdmc:/switch/cvhd/cvhd_log.txt`). An installed package moves
to `sdmc:/switch/cvhd/install/done/` and is not installed again.

The folder `sdmc:/switch/cvhd/user/` holds the saves **and** the installed DLC. If you delete it (for example for a new
save or a clean reinstall), the DLC is gone too: move the packages from `install/done/` back to `install/` and start
the game once.

To remove a DLC, delete its folder and its `.header` file.

## Controls

In the game, every button goes by its position on the Xbox controller: Switch B (bottom) = Xbox A, A (right) = B,
Y (left) = X, X (top) = Y. In menus, A and B are exchanged: Switch A confirms, B cancels. The button pictures show the
Switch letters. In the releases 0.353 and 0.409, A and B go by their letters in the game too. `+` = START, `-` = BACK
(the game's own menu). **L3 + R3** (press both sticks) opens the port's settings menu: frame rate (60 / 30),
rumble, volume, fps counter, button icons (Switch / Xbox), subweapon exp, exit game. Settings are saved in
`sdmc:/switch/cvhd/settings.txt`. The default is 60 fps with the fps counter on. A `settings.txt` from an older
release keeps its frame rate: set FRAME RATE to 60 in the menu.
Since 0.353 the picture is 720p in handheld mode and 1080p docked.

**SUBWEAPON EXP** (X1 / X2 / X5 / X10, default X1 = the original game) multiplies the experience that a subweapon or a
spell gets for a hit. The levels are saved with the game: a lower setting later does not take them back. On PC the
same setting is `subweapon_exp` in `cvhd.toml` (or `--subweapon_exp=5`).

On PC a gamepad works as on the Xbox. At the first start the keyboard also plays as pad 1 (the SDK's keyboard
bindings: Enter = START, Space = A, Backspace = B, WASD = left stick); `cvhd.toml` next to the exe keeps the settings.

On Android the game takes a gamepad or the on-screen pad, which hides while a gamepad is connected (a touch shows it).
The phone's own Back, pressed twice, quits. **Second screen** (for example the bottom screen of the AYN Thor): the start
screen then has a checkbox for a panel on it, on by default. The panel has the buttons BACK, START, LB, RB and R3, the
SUBWEAPON EXP setting (X1 / X2 / X5 / X10) and the achievements with your progress. It does not show the map, the items or
the health. Without a second display there is no panel and no checkbox. With a TV or a cast display the panel would take that
screen: clear the checkbox to mirror the game there.

## Build

Switch: `switch/build.sh` in WSL (devkitA64 and libnx; the SDK patches are in `switch/sdk-edits.py`). Switch 2:
`switch2/build.sh` (also `libounce`, `ouncevk` and `libkaihen` from devkitPro's `[ounce]` repository). Linux:
`cmake --preset linux-amd64-release` (clang 18+). Windows: clang with the MSVC target and the VS 2022 Build Tools
(the method of the Guardian Heroes port). Android: `android/build.sh` in WSL or Linux (NDK r27c, build-tools 34.0.0,
platform android-34, JDK 17, no Gradle; it takes the generated code and the `rexglue` CLI of the Linux build; the SDK side
is `patches/sdk-edits-android.py`). You must supply the game files yourself: the recompiled code is generated
from your `default.xex` and is never stored in this repository. Details: [CLAUDE.md](CLAUDE.md) (dated findings) and
[docs/PORTING-EXPERIENCE.md](docs/PORTING-EXPERIENCE.md) (the whole porting method, in English).

## More

- Release notes (Ukrainian): [docs/RELEASE-NOTES.md](docs/RELEASE-NOTES.md)
- Porting guide for the next Xbox 360 title: [docs/PORTING-EXPERIENCE.md](docs/PORTING-EXPERIENCE.md)
- Castlevania and all game content belong to Konami. This is an unofficial fan project. It is not affiliated with
  Konami, Microsoft or Nintendo.

---

## Українською (коротко)

Статична рекомпіляція Xbox 360 версії Castlevania: Harmony of Despair для Switch. Файли гри не додано: потрібна
власна копія XBLA-пакета.

**Обмеження:**
- Switch: 60 fps на стокових частотах CPU і GPU. Порт сам піднімає лише пам'ять до 1600 МГц. Виміряно в
  портативному режимі на шести тестових рівнях однієї консолі; у доці ще не вимірювали. 60 fps тепер за
  замовчуванням; старий `settings.txt` зберігає свою частоту кадрів (меню L3 + R3).
- Мультиплеєра немає: оригінал грає лише через Xbox LIVE.
- Тестування дуже мале: можливі графічні артефакти, вильоти, зависання, втрата збережень.
- Збірки після 0.300 зроблені з title update (потрібні `default.xexp`, `*.dllp` і тека `update/`) і вантажать усі
  DLC (розділ "DLC and the title update" вище: скрипт `tools/dlc_install.py` або Windows-версія порту). Реліз 0.292/0.295 — з базової гри: глави 8–11 там вилітають.

Готові збірки для Switch, Windows і Linux: [Releases](https://github.com/rashevskyv/cvhd-recomp/releases). Вони містять
перекомпільований код гри, але без даних гри. Меню налаштувань порту на Switch: L3 + R3. Встановлення: розділ Install вище.
Android (11+, arm64): експериментальний APK у Releases (з 0.324) або `android/build.sh`. На пристрої його ще не перевіряли.
