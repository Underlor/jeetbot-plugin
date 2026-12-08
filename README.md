# Jeetbot plugin for OBS Studio

A plugin for OBS Studio 31.1 and newer, licensed GPL-2.0.

The first feature, "Volume for me", gives each audio source its own monitoring level, independent of the fader that
sets what the stream gets. The plugin is under construction and has no release yet.

User guide (Russian): [`docs/guide-ru.md`](docs/guide-ru.md). Build notes will be added here; the table of states is in `docs/states.md`.

## The dock

"Volume for me" lives in a dock (Tools -> "Volume for me (Jeetbot)"). A status band at the top says what the sound is
doing and holds the one button that matters now; the quiet text on the button's line says whether it plays a sound
and for how long. Below it, one line per source: a tick (hear it or not), a slider for your own level with a thin meter
under it, and the value ("-12.0 dB", "as in stream", "paused") whose menu switches between your own level and OBS's
own monitoring. Browser sources without "Control audio via OBS" are listed at the end with "Connect". The "⋯" menu holds
"Check again", "Undo" (after "Fix"), "Restart sound", "Show only what I hear" and "Help".

## Routing check

The plugin can check whether OBS records what plays in your headphones. The check plays a quiet test sound through monitoring for about 2 seconds, only after you click "Check", "Check and set up" or "Fix" (the text next to the button says so first), and never during a stream, a recording or a replay buffer.

Limits:

- A route changed during a stream is not checked; after the stream the dock offers "Check".
- Nothing is ever re-tested by itself: the dock only shows a hint, and the test runs on your click.
- A mixer that holds the headset exclusively cannot be routed past; the manual fix in the guide is the way then.
- Before uninstalling the plugin choose "Undo" in the dock's "⋯" menu, or pick the monitoring device yourself in Settings -> Audio -> Advanced.
