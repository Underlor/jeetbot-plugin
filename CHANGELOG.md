# Changelog

## Unreleased

A second plugin, "JeetBot":

- It links OBS to your account on jeetbot.cc by a code you confirm on the site, and gives the bot your microphone while you are live, for live subtitles, with no browser tab to keep open. A plan with subtitles is needed.
- It sends the one source you chose, only while a stream is running, and only what viewers can hear: a muted microphone, a push-to-talk key that is up, a fader all the way down or a source that is not in the program goes out as silence. A recording, the replay buffer and the virtual camera are not a stream.
- "Check" tries the microphone without a stream, for 5 minutes at most, and shows the recognised phrase.
- Its dock (Docks → "JeetBot") says what it is doing: waiting for the stream, listening, muted in OBS, no connection. A lost connection comes back by itself. English and Russian.
- "Disconnect account" ends the access; the sign-in is stored encrypted for your Windows user.

Setup and packages:

- The setup has a page with two boxes, "Jeetbot Volume" and "JeetBot". Each plugin works without the other; unticking one on a later run removes it and keeps its settings. The zips hold two folders, `jeetbot` and `jeetbot-link`.

"Volume for me":

- It is now shown as "Jeetbot Volume": in the Plugin Manager of OBS 32 and newer and in its menu item, Tools → "Volume for me (Jeetbot Volume)". The plugin folder, the settings and the dock position stay.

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
