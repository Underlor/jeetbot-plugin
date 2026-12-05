# Jeetbot plugin for OBS Studio

A plugin for OBS Studio 31.1 and newer, licensed GPL-2.0.

The first feature, "Volume for me", gives each audio source its own monitoring level, independent of the fader that
sets what the stream gets. The plugin is under construction and has no release yet.

User guide (Russian): [`docs/guide-ru.md`](docs/guide-ru.md). Build notes will be added here; the table of states is in `docs/states.md`.

## Routing check

The plugin can check whether OBS records what plays in your headphones. The check plays a quiet test sound through monitoring for about 2 seconds, only after you click "Check" (or "Enable") under a warning, and never during a stream, a recording or a replay buffer.

Limits:

- A route changed during a stream is not checked; after the stream the dock offers "Check".
- Nothing is ever re-tested by itself: the dock only shows a hint, and the test runs on your click.
- A mixer that holds the headset exclusively cannot be routed past; the manual fix in the guide is the way then.
- Before uninstalling the plugin press "Undo" in the dock, or pick the monitoring device yourself in Settings -> Audio -> Advanced.
