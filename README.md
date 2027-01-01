# xSpec32

A portable system information, device inventory and software list tool for **Windows XP through Windows 11**.

**Join the Discord:** [Windows NT 6.x Community](https://discord.gg/6FQtHUmU57)

Run xSpec32 on any PC to see its hardware and Windows details, save the machine into an organised **Device List**, and keep a list of the software each PC needs, with download links you can fetch and install in one go. Keep one copy on a USB stick for every computer you work on.

- No installer, no runtimes, no admin rights for normal use.
- Works from read-only and removable drives.
- Downloads use HTTPS through a built-in TLS library, so they work on Windows XP too.

## Download

Download **[xSpec32.zip](https://github.com/XMTLXY/xSpec32/releases/latest/download/xSpec32.zip)** (latest release), unzip it and run `xSpec32.exe`. That's all.

All versions are on the [Releases page](https://github.com/XMTLXY/xSpec32/releases).

## Features

**About**: a "View basic information about your computer"-style summary.
- Windows logo and edition, plus the PC maker's (OEM) logo
- Processor, installed RAM, graphics, motherboard and computer name
- Windows Experience Index scores (Vista and newer), with a **Rate this PC** button

**Scan This PC**: the full spec list.
- OS, system, CPU, each RAM stick, disks, graphics, motherboard, BIOS, network adapters
- Battery health for laptops (health %, rating, capacities, charge cycles)
- Suggests a category (Laptops / Desktops / Other), optional nickname and `.txt` copy
- Recognises a PC you've already saved, even under another name, and offers to update it instead of saving it twice

**Software**: the programs a PC needs.
- Opens this PC's list automatically; pick any other saved device to edit its list
- Add programs with download links (several versions per program for different Windows versions or 32/64-bit)
- Tick programs and download them, checked with SHA-256; files already downloaded aren't fetched again
- Install the downloads one after another, in the order you set (steps), silently if you add the switches
- Copy the list of another saved device with *Import...*, to set up a PC like one you've done before

**Drivers**: every device and its driver, Device Manager-style, with problem devices flagged.
- **Install Queue**: runs installers (`.exe`, `.msi`), batch files (`.bat`, `.cmd`) and drivers one after another; each item can run as administrator (on by default for batch files). *Match INF...* adds a driver for every device on the PC that an `.inf` or a folder of drivers fits. Save the queue as a driver pack to reuse it.
- Driver installation, Match INF and the Install Queue are experimental: test them on a machine you can restore first.

**Saved Devices**: browse and manage everything you've saved, with each device's specs and software list.
- **This PC**: the PC you're on is shown in bold, marked *(This PC)* and selected when xSpec32 starts. It's recognised by its hardware ID, so it's found even after Windows is reinstalled or the PC is renamed, and two PCs of the same model are never mixed up.
- **Update Specs**: upgraded the RAM or swapped a disk? Refresh a saved device's specs from the PC you're on. Its name, folder, software list and notes are kept.
- **Dual-boot PCs**: a PC saved once per Windows install (say Windows 7 and Windows 10) shows as one entry, named after its model (rename it with F2), with a **Windows install** box to pick which one you're looking at. Each install keeps its own software list and notes.
- **Notes**: write as many notes as you like for each device (how to install its drivers, what to set up, ...) and sort them into folders, like *Setup* and *To Do*. They are plain `.txt` files in a folder next to the device, so they also open in Notepad, and they move with the device.

Press **Alt** for the menu bar (Help → About xSpec32).

## How saving works

```
xSpec32\
    xSpec32.exe         <- start xSpec32 with this
    App\                <- program files
    Drivers\            <- your driver packs
    Downloads\          <- software downloads
    Device List\
        Laptops\
        Desktops\
        Other\
        <your own folders>\
```

Each device is one JSON file named after its nickname or hostname, holding its specs and its software list, plus a `<name> notes` folder once it has notes (note folders are subfolders of it). If a device with the same name already exists, you can overwrite it (its software list and notes are kept) or keep a dated copy (`NAME_YYYY-MM-DD.json`).

To recognise the PC you're on, each device file also stores the PC's hardware ID (system UUID, BIOS serial number, such as a Dell Service Tag, and motherboard serial number) and an ID of its Windows install. Keep that in mind before sharing a device file.

## Building from source

You only need this if you want to change xSpec32 or build it yourself. The build runs on Windows, and nothing has to be installed: the compilers are plain folders.

**1. Get the compilers** (MinGW-w64 GCC 8.1.0, `.7z` files; unpack them with [7-Zip](https://www.7-zip.org/))

| Compiler | For | Download |
|---|---|---|
| 32-bit (`i686-posix-dwarf`, rt_v6) | xSpec32 itself (required) | [i686-8.1.0-release-posix-dwarf-rt_v6-rev0.7z](https://sourceforge.net/projects/mingw-w64/files/Toolchains%20targetting%20Win32/Personal%20Builds/mingw-builds/8.1.0/threads-posix/dwarf/i686-8.1.0-release-posix-dwarf-rt_v6-rev0.7z) |
| 64-bit (`x86_64-posix-seh`, rt_v6) | `xSpec32Drv64.exe`, the driver helper for 64-bit Windows | [x86_64-8.1.0-release-posix-seh-rt_v6-rev0.7z](https://sourceforge.net/projects/mingw-w64/files/Toolchains%20targetting%20Win64/Personal%20Builds/mingw-builds/8.1.0/threads-posix/seh/x86_64-8.1.0-release-posix-seh-rt_v6-rev0.7z) |

Unpack them to short paths, such as `C:\mingw32` and `C:\mingw64`; the 64-bit compiler fails from a long path. Don't use UCRT or MCF builds of MinGW: what they build doesn't run on Windows XP.

**2. Get the source**: clone this repository, or click *Code → Download ZIP* and unzip it.

**3. Build**: open a Command Prompt in the source folder and run:

```
set MINGW_BIN=C:\mingw32\bin
set MINGW64_BIN=C:\mingw64\bin
build.bat
```

The first build also compiles Mbed TLS, which takes a few minutes; later builds reuse it. Without `MINGW64_BIN` everything except the 64-bit driver helper is built.

**4. Run it**: the finished portable folder is `build\xSpec32\`. Start `xSpec32.exe` in it.

`build.bat` ends with `OK: ... import check passed` when all is well. It checks that the programs only use Windows functions that exist on XP SP3 (the list is `tools\post_xp_imports.txt`). Exit codes: 0 = OK, 1 = the build failed, 2 = built, but the import check found a problem.

### Source layout

| Path | What it is |
|---|---|
| `src\` | The main program: C++17, raw Win32 and WMI |
| `src\sw\` | The Software tab (list format: `src\sw\library-format.md`) |
| `launcher\` | The `xSpec32.exe` in the top folder, which starts `App\xSpec32.exe` |
| `helper\` | `xSpec32Drv64.exe`, the 64-bit driver helper |
| `res\` | Dialogs, manifest, app icon, Windows logos, trusted certificates |
| `third_party\` | Mbed TLS 3.6.2 (with a small change for XP) and cJSON 1.7.18 |
| `tools\` | The XP import check list and the Windows logo script |
| `release\package\` | Extra files that go into the portable folder |

To change the version number, edit `src\version.h` and the `assemblyIdentity` version in `res\app.manifest`.

## Credits

- **Vibecoded by:** [XMTLXY](https://github.com/XMTLXY)
- **AI used:** [Claude Code](https://claude.com/claude-code)
- **Windows logos:** [Windows Logo Icon Set](https://www.rw-designer.com/icon-set/winlogos) (CC BY-SA); the logo artwork itself is by Microsoft
- **HTTPS:** [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache 2.0)
- **JSON:** [cJSON](https://github.com/DaveGamble/cJSON) (MIT)
- **Trusted certificates:** the Mozilla CA bundle (MPL 2.0)

Windows and the Windows logos are trademarks of Microsoft. xSpec32 is not affiliated with or endorsed by Microsoft.

## License

xSpec32 is released under the [MIT License](LICENSE). The third-party code, Windows logos and app icon artwork keep their own terms; see `LICENSE`.
