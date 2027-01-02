<div align="center">

<a href="https://www.youtube.com/watch?v=o9kAfuu79Ug"><img src="docs/images/cover.jpg" alt="Broforce: full game on PS Vita (3D render)" width="820"></a>

# Broforce for PS Vita and PS TV

**They said the Vita was dead. Nobody told the bros.**

An unofficial, fan-made native port. No streaming, no cloud.

### [⬇ Download the latest release](https://github.com/kygol304/broforce-vita/releases/latest)

![Platform](https://img.shields.io/badge/platform-PS%20Vita%20%7C%20PS%20TV-blue)
[![Release](https://img.shields.io/github/v/release/kygol304/broforce-vita?color=orange)](https://github.com/kygol304/broforce-vita/releases/latest)
![Game](https://img.shields.io/badge/game-not%20included-red)
[![Trailer](https://img.shields.io/badge/trailer-YouTube-FF0000?logo=youtube)](https://www.youtube.com/watch?v=o9kAfuu79Ug)

[Trailer](#trailer) · [Screenshots](#screenshots) · [Status](#status) · [Installation](#installation) · [Controls](#controls) · [How it works](#how-it-works) · [Credits](#credits)

</div>

> [!IMPORTANT]
> **You need your own copy of Broforce.** The game itself is not included, and it will not be shared. Please don't ask for it.

## Trailer

<div align="center">

<a href="https://www.youtube.com/watch?v=o9kAfuu79Ug"><img src="docs/images/trailer.gif" alt="Extract of the trailer" width="720"></a>

**[▶ Watch the full trailer on YouTube](https://www.youtube.com/watch?v=o9kAfuu79Ug)** (48 seconds)

</div>

## Screenshots

| | |
|:---:|:---:|
| ![Jungle](docs/images/jungle.png) | ![City](docs/images/city.png) |
| Jungle | City |
| ![Kazakhstan](docs/images/kazakhstan.png) | ![Industrial Kazakhstan](docs/images/industrial.png) |
| Kazakhstan | Industrial Kazakhstan |
| ![Hell](docs/images/hell.png) | ![White House](docs/images/white-house.png) |
| Hell | White House |

<div align="center"><img src="docs/images/banner.jpg" alt="Broforce on a PS Vita (3D render)" width="820"></div>

*Screenshots and trailer were captured in the Vita3K emulator, with an automatic player and extra grenades in the trailer. The consoles on this page are 3D renders.*

## Status

The game runs on a real PS TV, and a player reports that it runs on a **handheld PS Vita 2000** too, with a few freezes that are [being looked into](https://github.com/kygol304/broforce-vita/issues/1).

| | |
|---|---|
| Campaign, from the jungle to the aliens and beyond | ✅ Starts and plays |
| Arcade mode | ✅ Starts and plays |
| The bros, their weapons and special attacks | ✅ |
| Saves, sound, menus, controller | ✅ |
| Stable 30 FPS | 🚧 Not yet |
| Handheld PS Vita | 🚧 Runs on a PS Vita 2000, some freezes reported |
| Local multiplayer | ❔ Untested |
| Online play | ❌ Turned off |
| Converter for your own copy, on Linux | ✅ |
| Converter on Windows | ✅ Tested on a clean Windows 10: same files as on Linux |
| Converter on a Mac | 🚧 New, not tried on a real Mac yet |

**Performance.** The goal is a stable 30 FPS. In the last session measured on a PS TV, about 7 frames out of 10 were on time for 30 FPS. Heavy fights dropped to 21–25 FPS. Newer builds try to smooth out those moments, but have only been checked in the emulator so far.

To keep things fast, the port draws fewer particles and debris than the PC version.

## Installation

One command on your PC, one folder to copy, one VPK to install.

### You need

**On your computer** (64-bit Linux or Windows PC, or a Mac)

- Your own copy of Broforce on Steam, in its **Linux version** (on Windows or a Mac, see [below](#on-windows-or-a-mac-get-the-linux-version-of-the-game))
- Linux only: Python 3.11 to 3.14. On Windows and Mac there is nothing to install, the converter brings its own Python
- Mac: macOS 11 or newer on Apple Silicon (M1 and later), macOS 10.15 or newer on Intel
- 2 GB of free disk space and an Internet connection

**On your console**

- A hacked PS Vita or PS TV with [VitaShell](https://github.com/TheOfficialFloW/VitaShell), and about 400 MB free
- These two files, if you don't have them already:

| File | Where it goes |
|---|---|
| [`kubridge.skprx`](https://github.com/bythos14/kubridge/releases) | `ur0:tai/` |
| `libshacccg.suprx`, extracted by [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D/releases) | `ur0:data/` |

To enable `kubridge.skprx`, make a copy of `ur0:tai/config.txt`, add this line right below `*KERNEL`, then reboot. If `ux0:tai/config.txt` exists, the console uses that one instead.

```
ur0:tai/kubridge.skprx
```

### 1. Convert your game

Download the zip for your computer and extract it. It contains the converter and the VPK:

| Your computer | Download | Then |
|---|---|---|
| **Windows** | [broforce-vita-windows.zip](https://github.com/kygol304/broforce-vita/releases/latest/download/broforce-vita-windows.zip) | double-click `convert.bat` |
| **Linux** | [broforce-vita-linux.zip](https://github.com/kygol304/broforce-vita/releases/latest/download/broforce-vita-linux.zip) | run `sh convert.sh` in the folder |
| **Mac** | [broforce-vita-mac.zip](https://github.com/kygol304/broforce-vita/releases/latest/download/broforce-vita-mac.zip) | see [On a Mac](#on-a-mac) |

It finds the game in your Steam library. If it doesn't, give it the folder: `sh convert.sh "/path/to/Broforce"` or `convert.bat "C:\path\to\Broforce"`.

The first run downloads 270 MB from Unity's own server (the Android version of the engine the game uses). The conversion itself takes a few minutes. Your game is only read, never changed.

#### On a Mac

Get the [Linux version of the game](#on-windows-or-a-mac-get-the-linux-version-of-the-game) first. Then:

1. Open the **Terminal** app.
2. Type `sh` and a space, then drag `convert-mac.sh` from the extracted folder into the window.
3. Press Enter. If the game is not found, do it again and also drag the game's folder before pressing Enter.

Start it from the Terminal, not with a double-click. I am not a registered Apple developer, so macOS would block the converter's three small tools because they were downloaded: the script removes that mark from these three files only. Their source code is in `converter/`.

### 2. Copy the result

In VitaShell, press SELECT to start USB or FTP. Copy the folder `output/ux0/data/broforce` into `ux0:data/`, so that you get `ux0:data/broforce/base.apk`.

### 3. Install the VPK

Copy `broforce.vpk` (it is in the zip, next to the converter) to the console, open it with VitaShell and accept. Then start Broforce from the home screen.

The first launch and the first levels are slower: the console compiles the shaders once and keeps them.

### On Windows or a Mac: get the Linux version of the game

Steam installs the version made for your computer, which cannot be converted. To get the Linux one next to it:

1. Press Windows + R (on a Mac: use your browser) and open `steam://open/console`.
2. In the Steam console, type `download_depot 274190 274193`.
3. When Steam says it is done, run the converter. (These steps come from Steam's documented commands and have not been tried for this game yet.) If the game is not found, give it the folder shown by Steam.

### If it does not work

| Problem | What to check |
|---|---|
| "JIT memory allocation failed" or crash at launch | `kubridge.skprx`, its line below `*KERNEL`, and the reboot |
| Black screen | `ur0:data/libshacccg.suprx` |
| "Missing file" | the copy of `ux0:data/broforce/` is incomplete: copy it again |
| Error 0xFFFFFFFF when installing | the VPK was damaged during the copy: copy it again under another name |
| The converter stops | the file named in its message, in `converter/cache/work/logs/` |
| Anything else | `ux0:data/broforce/log.txt` |

## Controls

| Button | Action |
|---|---|
| Left stick or D-pad | Move, climb, choose in menus |
| Cross | Jump, confirm |
| Square | Shoot, join the game on the "Join Game" screen |
| Circle / Triangle | Special attack and other actions |
| Start | Pause |

## Saves and logs

- Saves: `ux0:data/broforce/save/`. Copy this folder to back them up.
- Log: `ux0:data/broforce/log.txt`. Attach it when you report a problem.

## How it works

Broforce is a Unity 2017.4 game whose code runs on Mono. There is no official way to build it for the Vita, so this port takes another road:

```mermaid
flowchart LR
    A["Your copy of the game<br/>(PC, Linux)"] --> B[Converter]
    U["Unity 2017.4.7<br/>Android player"] --> B
    B --> C["Game data<br/>for the Vita"]
    C --> D[Loader]
    D --> E["Unity engine + Mono<br/>(ARM)"]
    E --> F["vitaGL<br/>graphics"]
    F --> G["PS Vita / PS TV"]
```

- **The converter** translates the shaders to OpenGL ES, compresses the textures and sounds, and patches a few things in the game's code.
- **The loader** runs Unity's own Android engine on the Vita by providing the parts of Android it expects: files, threads, input, sound and graphics.
- **The speed** comes from replacing the slowest parts of the engine and the game with faster native code: collision queries, scenery, object searches, particles. In test builds, many of these replacements are compared with the original while the game runs.

## Build it yourself

| Folder | Content |
|---|---|
| `converter/` | the converter: `convert.py`, its `steps/`, the texture and sound encoders (`native/`) and the tool that patches the game's code (`patcher/`, C#) |
| `loader/` | the Vita program |
| `mono/` | the changes made to Unity's Mono, and how to build it |

The loader needs a [VitaSDK](https://vitasdk.org/) built with the **softfp** ABI, because the Android libraries use it:

```bash
cmake -S loader -B build -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake
cmake --build build
```

Add `-DNFH2_VITA3K=ON` for a build that runs in the Vita3K emulator. Never install that one on a real console.

## FAQ

**Can you send me the game?**
No. Buy it, it's great: [Broforce on Steam](https://store.steampowered.com/app/274190/Broforce/).

**Is it streaming?**
No. Everything runs on the console.

**Does it work on a handheld Vita?**
Yes: a player runs it on a PS Vita 2000 with firmware 3.60. They also had a few freezes: version 1.0.3 fixes one cause, still to be confirmed on their console. I only have a PS TV, so reports are welcome: open an issue and attach `ux0:data/broforce/log.txt`.

## Credits

- **Free Lives** and **Devolver Digital**, for Broforce
- **TheFloW, Rinnegatamante, Volodymyr Atamanenko** and [NFH2Vita](https://github.com/PKpro4/NFH2Vita), the base of the loader
- [vitaGL](https://github.com/Rinnegatamante/vitaGL), [kubridge](https://github.com/bythos14/kubridge) and [Vita3K](https://github.com/Vita3K/Vita3K)
- **wild1walker** ([portmaster-unity](https://github.com/ktgkevin28-prog/portmaster-unity)), **Ronax** ([Portmaster_Broforce](https://github.com/ronaxdevil/Portmaster_Broforce)) and **Gustavo Belmante Ribeiro** ([BroforceAndroid](https://github.com/BelmanteGu/BroforceAndroid)), for their open source Unity and Broforce work
- 3D model: "PS Vita Slim Model PCH-2000" by MadeByYeshe on Sketchfab, CC BY 4.0
- Developed with help from Claude Code

## Legal

This is an unofficial fan project. It is not affiliated with, or endorsed by, Free Lives, Devolver Digital, Unity or Sony. Broforce, its artwork and its trademarks belong to their owners; the icon and the loading screen of the VPK use the game's promotional artwork.

The loader is under the MIT license. The third-party code keeps its own licenses, next to each part: vitaGL (LGPL 3), Mono (LGPL 2 and others), FalsoJNI, so_util and the code patches (MIT).
