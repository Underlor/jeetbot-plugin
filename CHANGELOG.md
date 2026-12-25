# Changelog

## Unreleased

- "Volume for me" is now shown as "Jeetbot Volume": in the Plugin Manager of OBS 32 and newer and in its menu item, Tools → "Volume for me (Jeetbot Volume)". The plugin folder, the settings and the dock position stay.

## 0.1.0 — 2026-12-09

First release, a pre-release for a small group of streamers. Windows 10/11 x64, OBS Studio 31.1 or newer; one build for 31.1, 32 and 33.

"Volume for me":

- Each audio source gets its own level in your headphones, independent of the fader that sets what the stream gets. The stream is never changed by the plugin.
- A dock (Tools → "Volume for me (Jeetbot)") with a status band and one line per source: a tick to hear it, a slider for your own level, and a menu to switch the source back to OBS's own monitoring. English and Russian.
- Browser sources without "Control audio via OBS" are listed under "Not connected", with "Connect" to open their properties; the line turns amber when nothing captures desktop audio, so their sound would not reach viewers.
- The plugin detects when the device you monitor on is also captured into the stream (Desktop Audio in the default setup) and pauses your own level instead of putting a second copy on the stream.
- Routing check: on your click only, and never while a stream, recording or replay buffer runs, it plays a quiet test sound for about 2 seconds and finds out which inputs record your headphones, mixers included. Every button that plays the sound says so beside it first. Inputs with filters (a noise gate, noise suppression) are heard after their filters and before them, and the test sound rises with the room noise a gate keeps out, so such an input is not left too loud to check; when hearing it before its filters is not possible, the dock says the input is behind its filters.
- "Fix" moves OBS's monitoring device to one that nothing records and that you hear; "Undo" brings the previous device back exactly; if OBS does not take that device, the dock says so and offers "Undo" again.
- "Restart sound" reopens the monitoring device and drops any delay that built up.
- Levels are saved in the scene collection and restored at OBS start; sources renamed, duplicated, removed and restored by undo, and scene collection switches are followed.

Install: a setup for an installed OBS, a zip for an installed OBS and a zip for a portable OBS; the Plugin Manager of OBS 32 and 33 lists it as "Jeetbot", OBS 33 without the "Legacy" mark. Debug symbols come as a separate zip.
