# Neko FPS

A portable C++ frame counter for Windows. A tiny kaomoji changes expression with your frame rate, blinks, falls asleep after a minute without input, and reacts to stutters and new session records.

[Preview and download](https://abdulla.one/neko/) · [Code signing policy](#code-signing-policy) · [Privacy](#privacy)

## Run

Extract the ZIP and run **Neko FPS.exe**. Use the x64 package for Intel and AMD. The ARM64 app runs natively on Windows 11 on Arm and uses Windows x64 emulation for Intel's bundled PresentMon helper.

Left-click the tray cat to open settings. Add a game's executable to remember its appearance and placement by filename. Use borderless fullscreen if a game hides the overlay. Run with `--preview` to try simulated frames without a capture session.

| Shortcut | Action |
| --- | --- |
| Ctrl+Alt+F6 | Drag once, then return to click-through mode |
| Ctrl+Alt+F7 | Next corner |
| Ctrl+Alt+F8 | Toggle visibility |
| Ctrl+Alt+F9 | Quit |

The display uses a rolling second of application presentation intervals from [PresentMon](https://github.com/GameTechDev/PresentMon). Frame time is their average in milliseconds. The 1% low is 1000 divided by the mean of the slowest 1% of intervals, rounded up to at least one interval. The busiest foreground swap chain supplies the readings.

Windows requires either administrator privileges or Performance Log Users membership for PresentMon tracing. On launch, Neko FPS automatically requests elevation if your account is not already elevated or in Performance Log Users (pass `--preview` or `--no-elevate` to skip). If you decline, settings open so you can retry with **Enable FPS**. When **Start with Windows** is enabled while elevated, Neko FPS registers a per-user Windows logon task so capture starts automatically after reboot without a UAC prompt; otherwise it uses a per-user Run entry. The app does not change group membership. To uninstall, turn off **Start with Windows**, quit, delete the extracted folder and optionally remove `%LOCALAPPDATA%\NekoFPS`.

## Build

On a Windows x64 development machine, run `./build.ps1` in PowerShell. The script downloads and checks the pinned LLVM-MinGW toolchain, JSON header, PresentMon binary and notices. It compiles x64 and ARM64 packages into `dist` and runs the native x64 tests. Use `-Architecture x64` or `-Architecture arm64` for a single target. Cross-built ARM64 packages require testing on Windows on Arm.

[Windows builds](https://github.com/TammyIsStuckInMyOven/neko-fps/actions/workflows/windows.yml) run on pushes to main, version tags and pull requests. CI produces unsigned artifacts. Only the maintainer can publish signed releases. The public verification certificate is in this repository. Its private key stays outside the build artifacts and CI.

## Code signing policy

[TammyIsStuckInMyOven](https://github.com/TammyIsStuckInMyOven) maintains the project, reviews outside contributions and approves releases. The maintainer reviews source changes and build results before signing the project's own Windows binaries. PresentMon is distributed unmodified with its original signature. Current Neko FPS builds are self-signed and can trigger Windows publisher warnings. SignPath Foundation approval is pending an application.

Free code signing provided by SignPath.io, certificate by SignPath Foundation.

For a prepared application summary and the remaining submission steps, see [SIGNPATH-APPLICATION.md](SIGNPATH-APPLICATION.md).

## Privacy

FPS readings, process selection and game profiles stay on the computer. Profiles and preferences are saved locally. Update requests go to abdulla.one at startup, every 24 hours while running, or on manual request. These requests expose normal HTTPS request information, including the IP address and requested architecture. Users can disable automatic checks and update notifications separately. The app verifies the release signature and SHA-256 before installing an update for the next launch.

## License

[MIT](LICENSE). The portable ZIP includes third-party notices for PresentMon, nlohmann/json and the LLVM runtime.
