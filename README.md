# PSOLauncher

PSOLauncher is a native Windows launcher for Pro Soccer Online, written in C++20 using Win32. It installs the game on first run and downloads only missing or changed files on subsequent updates. If an update changes a single DLL or PAK file, the launcher downloads only that game file.

## Getting started

1. Download `PSOLauncher.exe` from **Releases** or build it from source using the steps below.
2. Open the launcher. It checks for updates automatically and downloads the game files on a fresh installation.
3. When the installation or update is complete, click **Play**. The launcher closes after the game window opens.
4. Use **Check for updates** to run another check manually.

The game installs to the `pso1` folder at the root of the drive where Windows is installed, such as `C:\pso1` or `D:\pso1`.

The launcher shows download progress, estimated time remaining, and the active player count reported by the lobby service. The **Music** toggle pauses and resumes the background music.

## How updates work

The launcher fetches `manifest.tsv` over HTTPS. This manifest lists each game file's relative path, size in bytes, and SHA-256 hash.

1. The launcher checks the size and SHA-256 hash of each local file listed in the manifest.
2. It downloads files that are missing or differ from the published version.
3. It stages the downloads in a temporary folder and applies them to the game installation after their sizes and hashes match the manifest.

## Network requests and verification

During normal use, the launcher sends HTTPS `GET` requests to the endpoints below. You can use the launcher without signing in to Steam.

| Purpose | Endpoint |
| --- | --- |
| Game files and update manifest | `https://ohiohook.cc/pso1/` |
| Lobby data for the active player count | `https://ohiohook.cc/relay-test/api/lobbies?v=15` |

SHA-256 verifies that game files match the manifest served by the update server. The launcher relies on HTTPS for the manifest and performs no separate signature verification. You can review the network and update code in [Launcher.cpp](PSOLauncher/Launcher.cpp) and build your own copy.

## Build from source

You need Visual Studio 2026 with the **Desktop development with C++** workload, the MSVC `v145` toolset, and Windows SDK 10.0.

1. Clone the repository or download it as a ZIP.
2. Open [PSOLauncher.slnx](PSOLauncher.slnx) in Visual Studio.
3. Select **Release** and **x64**.
4. Choose **Build → Build Solution**.

The build produces `x64\Release\PSOLauncher.exe` in the solution directory. [Launcher.rc](PSOLauncher/Launcher.rc) embeds `PSOLogo.ico`, `Media/psobanner.mp4`, and `Media/music.wav` in the executable. Keep these files at their expected paths inside the project directory.

## Reporting issues

Open an issue on GitHub and include your Windows version, launcher version, the exact error message, and the steps to reproduce the issue.
