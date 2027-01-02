# Personal Broadcast Controller

PBC sends one window or screen to an extended HDMI display on Windows 11 x64.
It uses Windows Graphics Capture and Direct3D 11. Audio stays on your existing route.

[Download from the Office of Practical Technomancy at the Church of Divine Apathy Official Site](https://opt.divineapathy.com/) · [Source for 0.1.9](https://github.com/phaedri/personal-broadcast-controller/tree/v0.1.9)

## Use

1. Set the display connected to your capture card to **Extend** in Windows.
2. Select that secondary display in PBC and choose **Start output**.
3. Type in **What to share** to filter the list. Select a screen or window and choose **Share selected**.
4. Use **Holding screen** or Ctrl+Alt+F12 to hide the picture. Press the same shortcut again or toggle the tray holding command to resume the original source, even if the selection has changed. **Stop output** exposes the extended desktop.

Closing the panel hides it to the tray. Exit stops PBC. Minimized source windows may stop drawing. PBC keeps the last frame and resumes capture when restored. Protected content may be blank.

Startup sharing is opt-in. Share once to save both selections before enabling it. PBC waits up to 90 seconds for unique matches and requires the exact window title. Launch with Windows and starting in the tray are separate settings.

## Build locally

Install Visual Studio 2022 with Desktop development with C++, a Windows 11 SDK and CMake 3.24 or newer. From the repository root in PowerShell run

```powershell
cmake -S . -B build/local -G "Visual Studio 17 2022" -A x64
cmake --build build/local --config Release
.\build\local\Release\PersonalBroadcastController.exe
```

See [packaging instructions](installer/README.md) for the optional Inno Setup installer. No signing credentials are required to compile PBC. The public key in src/update-key.h verifies official releases. Forks should use their own update location and key or disable updates.

## Microsoft Store build

Run `./store/build-msix.ps1` in PowerShell to make an unsigned local preview with the Windows SDK. It uses a test identity and cannot be installed as a trusted Store release. For submission use `./store/build-msix.ps1 -IdentityFile store/identity.local.json` with the values from Partner Center's Product identity page and the reserved display name.

```json
{
  "Name": "Package/Identity/Name",
  "Publisher": "Package/Identity/Publisher",
  "PublisherDisplayName": "Package/Properties/PublisherDisplayName",
  "DisplayName": "Personal Broadcast Controller"
}
```

The Store build runs as a full-trust desktop app for Win32 window enumeration, graphics capture, tray controls, global hotkeys and the HDMI presentation window. Windows manages startup through an opt-in packaged task. Store updates replace the direct updater. Package-local settings start fresh. Turn off Launch with Windows in the old copy and exit it before switching editions. Only one copy can run at a time.

## Privacy

Capture frames stay on the PC and are rendered to the selected display. PBC saves settings locally, including selected display identifiers, app path and window title. The direct installer offers manual and opt-in automatic HTTPS update checks against www.churchofdivineapathy.com. Enable **Automatically check for updates** in Preferences or the tray menu. Automatic checks run at launch and every six hours when enabled. A notification and tray menu item announce new versions. Choose Install update now to download and verify the installer, stop broadcasting and restart PBC with your saved startup preferences. Choose I'll update later to keep the update available in the tray. Ordinary exits never install updates. Update requests do not contain capture frames or saved selections. The host receives standard connection information such as the IP address.

## License

Copyright 2026 Practical Technomancy. PBC is free software under the [GNU General Public License version 3 only](LICENSE) (SPDX GPL-3.0-only), without warranty. You may modify and redistribute it under those terms.
