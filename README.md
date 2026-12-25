# Jeetbot plugin for OBS Studio

A plugin for OBS Studio on Windows, licensed GPL-2.0. Its first feature, "Volume for me", gives each audio source its
own monitoring level, the level you hear in your headphones, independent of the fader that sets what the stream gets.
The plugin never changes what the stream gets.

User guide (Russian): [`docs/guide-ru.md`](docs/guide-ru.md). What the plugin does in each situation:
[`docs/states.md`](docs/states.md). Changes: [`CHANGELOG.md`](CHANGELOG.md).

## Requirements

- Windows 10 or 11, 64-bit.
- OBS Studio 31.1 or newer. One build serves 31.1, 32 and 33; it was tested on 31.1.2, 32.2.2 and 33.0.3.

## Install

Download one file from [Releases](https://github.com/Underlor/jeetbot-plugin/releases), close OBS Studio, then:

- **Setup** (`jeetbot-<version>-windows-x64-setup.exe`), for an OBS Studio installed the usual way: run it. It puts
  the plugin into `C:\ProgramData\obs-studio\plugins\jeetbot`, stops with a message if the installed OBS Studio is
  older than 31.1, and replaces an older copy of the plugin in place when run again. English and Russian.
- **Zip** (`jeetbot-<version>-windows-x64.zip`), the same without setup: copy the folder `jeetbot` from the zip into
  `C:\ProgramData\obs-studio\plugins\` (create `plugins` if it is missing).
- **Portable zip** (`jeetbot-<version>-windows-x64-portable.zip`), for a portable OBS Studio, one unpacked from a zip
  with a `portable_mode.txt` in its folder: unpack it into the OBS folder, the one that holds the folders `bin` and
  `data`.

The release also has `jeetbot-<version>-windows-x64-pdb.zip`, the debug symbols of the same DLL for reading crash
reports; it is not needed to install.

An OBS Studio unpacked from a zip without `portable_mode.txt` is not portable: it loads plugins from `C:\ProgramData`
and shares its settings with an installed OBS Studio, so it takes the setup or the zip.

Then start OBS Studio: the dock is in Tools → "Volume for me (Jeetbot Volume)", and OBS 32 and newer list the plugin
as "Jeetbot Volume" in Tools → "Plugin Manager". `README-install.txt` in both zips says the same in English and
Russian.

Each package holds the DLL twice, because the OBS versions look in different places, and each version loads one copy:

| | OBS 33 | OBS 31.1 and 32 |
|---|---|---|
| Installed | `plugins\jeetbot\jeetbot.dll` | `plugins\jeetbot\bin\64bit\jeetbot.dll` |
| Portable | `plugins\jeetbot\jeetbot.dll` | `obs-plugins\64bit\jeetbot.dll`, data in `data\obs-plugins\jeetbot` |

OBS 33 also reads the places of 31.1 and 32 but marks a plugin found there as "Legacy" and skips that copy once it has
loaded the first one (its log says "Skipping legacy plugin"). Keep both copies, so the plugin is still found after an
OBS update.

**Unsigned.** The files are not signed. Windows SmartScreen may stop the setup with "Windows protected your PC":
click "More info", then "Run anyway". Each release has `SHA256SUMS`; compare a file with it in PowerShell:
`Get-FileHash .\jeetbot-<version>-windows-x64-setup.exe -Algorithm SHA256`.

**Uninstall.** If you pressed "Fix" in the dock, first choose "Undo" in the dock's "⋯" menu, or pick the monitoring
device yourself in Settings → Audio → Advanced: otherwise monitoring stays on the device "Fix" chose, as an ordinary
OBS setting (R70). Then remove "Jeetbot for OBS Studio" in Windows Settings → Apps, which deletes
`C:\ProgramData\obs-studio\plugins\jeetbot` and nothing else; for the zips, delete what you copied. Sources you heard
at your own level are silent for you afterwards until you turn OBS monitoring on for them; the stream is unaffected
(R39).

## Use

"Volume for me" lives in a dock (Tools → "Volume for me (Jeetbot Volume)"). A status band at the top says what the sound is
doing and holds the one button that matters now; the quiet text on the button's line says whether it plays a sound
and for how long. Below it, one line per source: a tick (hear it or not), a slider for your own level with a thin meter
under it, and the value ("-12.0 dB", "as in stream", "paused") whose menu switches between your own level and OBS's
own monitoring. Browser sources without "Control audio via OBS" are listed at the end with "Connect". The "⋯" menu holds
"Check again", "Undo" (after "Fix"), "Restart sound", "Show only what I hear" and "Help".

### Routing check

The plugin can check whether OBS records what plays in your headphones. The check plays a quiet test sound through
monitoring for about 2 seconds ("Check and set up" and "Fix": up to 8), only after you click a band button that plays
it: "Check", "Check again", "Check and set up" or "Fix". Each of these buttons has a quiet text beside it that says so
first ("quiet sound, 2 s"), also "Check" on the line that asks you to pause a loud source and "Check again" on the
line with no other device to move to. The sound never plays during a stream, a recording or a replay buffer. When
something records your headphones, "Fix" moves OBS's monitoring device to one that nothing records; "Undo" brings the
previous device back exactly.

An audio input or output capture with a filter (a noise gate, noise suppression) is heard after its filters and, where
it can be, before them as well, through a copy of it without filters (R58). The test sound then waits up to 1.5 s for
that copy's first quarter of a second, and is raised by the background the copy hears as well as by the input's own,
never above −30 dBFS: room noise that a gate keeps out does not leave the input too loud to check. When it could not
be heard without its filters, the band says "Not checked: "…" is behind its filters": turn its filters off for the
check, click "Check and set up", then turn them back on (R59).

## Limits

- **Desktop Audio.** When a capture records the device you monitor on (Desktop Audio in the default setup), your own
  level would reach the stream a second time, so it pauses (R31) until "Fix" moves monitoring or you follow the manual
  fix in the guide. Its order matters: first turn on "Control audio via OBS" for every browser source the dock lists
  under "Not connected", then tick them, and only then mute Desktop Audio or pick another monitoring device. With
  Desktop Audio muted first, those sources drop off the stream; the "Not connected" line then turns amber, unless
  another output capture is live (R53).
- A route changed during a stream is not checked; after the stream the dock offers "Check".
- Nothing is ever re-tested by itself: the dock only shows a hint, and the test runs on your click.
- A mixer that holds the headset exclusively cannot be routed past; the manual fix in the guide is the way then.
- The check does not see (R58):
  - a route that delays the sound by more than 1.5 s; it reads as clean;
  - an application audio capture behind a filter that keeps the quiet test sound out, such as a noise gate; its
    silence reads as clean;
  - the audio of a video capture device (DirectShow). Such a device records your headphones only through an audio
    device that mixes the output in, such as "Stereo Mix".
- Devices behave as with OBS's own monitoring: an unplugged device is silent, and if the sound does not come back once
  it is plugged in again, "Restart sound" in the "⋯" menu reopens it (R26, R27, R47).
- Sync Offset delays the stream only, not monitoring, neither the plugin's nor OBS's own (R51).
- A video source with its own picture (media, VLC, a capture card) at your own level is not lined up with the preview
  picture the way OBS's own monitoring is; viewers are unaffected (R44).
- An Audio Monitor filter on a source plays it by itself, so with the plugin on as well you may hear it twice; the row
  shows an amber sign (R50).
- Linux: the plugin builds and is tested there, but is not released. On Linux some starts begin with a constant extra
  delay that "Restart sound" removes (R46).

## Build

The project follows the OBS plugin template and builds against the OBS 31.1.1 sources and the obs-deps named in
`buildspec.json`. On Windows with Visual Studio 2022:

```
cmake --preset windows-x64
cmake --build --preset windows-x64 --config Release
```

CI builds the Windows files in `.github/workflows/build-windows.yml` and packages them with
`.github/scripts/Package-Windows.ps1` (the setup script is `packaging/windows/installer.iss`). A tag `v<version>`
runs `.github/workflows/release.yml`, which builds the same files and creates a draft release with them, the symbols
zip and `SHA256SUMS`.

## Tests

- Unit tests of the decision logic, without OBS:
  `cmake -S tests/unit -B build-unit && cmake --build build-unit && ctest --test-dir build-unit`.
- Bench tests against real OBS 31.1.2, 32.2.2 and 33.0.3 on Linux, in Docker: `tests/bench/run.sh 33` (see
  `tests/bench/README.md`). They need a build with `JBM_BENCH_HOOKS=ON`, which adds a test-only obs-websocket interface.
  Release files never contain it: CI checks every product DLL with `tools/scan_hooks.sh`.
- `tools/check_rules.sh`, `tools/check_rows.sh` and `tools/check_locale.sh` check repository rules, that every state
  row has its test, and that both locale files define the same keys.

## Licence

GPL-2.0, see [`LICENSE`](LICENSE).
