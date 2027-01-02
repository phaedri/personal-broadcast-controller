# Installer and release packaging

`VERSION` is the release version (`major.minor.patch`). CMake embeds it into the executable's Windows file/product version resource. Keep the production App ID in `pbc.iss` unchanged across releases.

Run from PowerShell:

```powershell
.\installer\build-installer.ps1
# Or use an installed compiler:
.\installer\build-installer.ps1 -CompilerPath 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
```

The build script creates a static-runtime application, verifies its version, compiles the installer, and packages the portable ZIP. It does not install PBC or publish anything. Outputs are under `dist`, with versioned filenames.

## Toolchain

Packaging was verified with [Inno Setup 6.7.4](https://github.com/jrsoftware/issrc/releases/tag/is-6_7_4), obtained from the [official download page](https://jrsoftware.org/inno-setup/downloads). Its Authenticode signature was Valid with publisher Pyrsys B.V. The compiler is available locally at `build/tools/InnoSetup/ISCC.exe`, extracted using the official installer's `/CURRENTUSER /PORTABLE=1 /VERYSILENT /NOICONS /TASKS="" /DIR="..."` options. Tool binaries/downloads are ignored build artifacts, not source files. A fresh checkout needs an Inno Setup compiler supplied through `-CompilerPath` or at the default build-tools path.

## Installed behavior

- Per-user default location: `%LOCALAPPDATA%\Programs\PersonalBroadcastController`.
- Windows 11 x64-compatible machines; no administrator prompt is requested by setup.
- Start menu shortcut, optional desktop shortcut, and an Installed apps entry.
- A stable App ID updates the existing installation. Settings are outside the installation directory and are never installed over.
- Installation and removal use the same named mutex as PBC to require exiting the app first. Setup does not automatically stop a stream or restart the app. The final Open checkbox is unchecked.
- A fresh install does not enable Windows startup. An existing, recognizable PBC startup command is redirected to the installed path, preserving opt-in when moving from a portable build.
- Uninstall removes its files/shortcuts and deletes the startup value only if it still points to this installation. Redirected entries are preserved.
- Interactive uninstall offers to remove preferences, defaulting to No. Silent uninstall also keeps preferences unless explicitly passed `/REMOVEPREFERENCES=1`.
- Preference removal deletes only `settings.json`, `settings.json.bak`, and `settings.json.tmp`. It never recursively deletes the preference directory, unrelated files, or custom holding images.

The installer is unsigned. PBC checks a signed update feed and verifies the installer before launch. From 0.1.7 onward, confirming Exit and update starts silent Setup with /PBCUPDATE=1. Only a successful in-place update with that flag relaunches PBC. Regular installs keep the interactive wizard.

## Isolated lifecycle test

```powershell
.\installer\test-installer.ps1
```

This builds separate 0.1.0 and 0.1.1 test executables/installers with a test App ID, test shortcut names, test mutex, workspace install/settings directories, and a non-startup registry key. It never installs the production package or launches the application normally. The installed executable is exercised in `--self-test` mode only, with no HDMI output or saved-preference loading.

The test refuses to overwrite existing test installation targets. After a prior run, an empty `build/installer-test/install` directory may remain briefly during uninstaller self-cleanup; inspect it before removing or rerunning. Logs/results remain under `build/installer-test`. Inno's uninstall launcher spawns a temporary second-phase process, so the test uses `Start-Process -Wait` to wait for the full process tree.

Validated on 2026-11-27:

- Fresh installation, executable version, shortcut targets, per-user uninstall registration, and no fresh startup opt-in.
- Installed executable hardware/capture initialization.
- Actual upgrade from executable version 0.1.0 to 0.1.1, with preference bytes preserved and existing startup opt-in migrated.
- Default uninstall removes application, shortcuts, registration, and its own startup value while keeping preferences.
- Explicit preference removal deletes only known settings files; unrelated sentinels and holding images remain.
- A startup value redirected to another installation is preserved.
- Real user preference bytes and the real Windows startup entry were unchanged.

Interactive preference-prompt wording and Windows sign-in behavior were not exercised by these silent lifecycle checks. The production installer was built, not installed over the user's running app.
