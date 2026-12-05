# States and behaviour

What the plugin does in each situation. A row id (`R1`, `R2`, ...) never changes and is never reused; a row that is no longer in use stays in the table marked "retired". Tests and code comments cite rows by id.

"Checked by": `unit` (a unit test of the decision logic), `bench` (an automated test against a real OBS on Linux), `manual` (by hand on Windows), `guide` (behaviour the user guide has to explain).

Words used below: the "ear" is the per-source switch for monitoring at the plugin's own level; STOCK is OBS's own monitoring; OWN is the plugin's own level for that source; "stream" is what goes to the recording and the stream tracks.

| Row | Behaviour | Checked by |
|---|---|---|
| R1 | Plugin installed, source never touched: the plugin does nothing for that source, and OBS behaves as it does without the plugin. | unit, bench |
| R2 | Ear switched on: the source is heard at its remembered own level, or at the current fader level if there is none; OBS's own monitoring stays off and the stream is unchanged. | unit, bench |
| R3 | Slider dragged while the source is in STOCK: OBS's own monitoring is switched off and the source moves to OWN at the dragged level; never two copies at once. | unit, bench |
| R4 | The stream fader is moved while the source is in OWN: the level for me does not change. | unit, bench |
| R5 | The "=" button in OWN: the plugin lets go of the source first, then OBS's own monitoring is switched on, and the saved mode becomes off. | unit, bench |
| R6 | OBS's own monitoring is switched on by anything while the source is in OWN: the plugin steps aside at once, the source becomes STOCK and the saved mode becomes off. | unit, bench |
| R7 | OBS's own monitoring is "Monitor Only" (OBS 31.1 and 32.x only): the row is read-only and the plugin never changes it; on 33.0 that mode does not exist. | unit, bench |
| R8 | The source is muted in the mixer while in OWN: it keeps playing for me; muting for me is a separate button. On 31.1 stock monitoring goes silent on mute, so there the two differ. | unit, bench, guide |
| R9 | Push-to-talk or push-to-mute source in OWN: it plays whatever the key state is. | unit, guide |
| R10 | Source not active (not in the program scene, or only in the preview in Studio Mode): not played; it plays again when it becomes active. | unit, bench |
| R11 | Scene transition: the source starts or stops for me when it becomes active or inactive, with no fade, as with stock monitoring. | manual |
| R12 | Browser source without "Control audio via OBS": it is counted in the setup block at the bottom and nothing is attached to it; ticking the box makes it a normal row. | unit, bench |
| R13 | "Control audio via OBS" is unticked while the source is in OWN: the plugin lets go of the source, which moves to the setup block, and the setting is kept. | unit, bench |
| R14 | Audio output capture of the monitoring device (Desktop Audio in the default setup): not listed and never attached, because it would feed back. Any other output capture is a normal row. If the monitoring device later becomes the capture's device, its row disappears and the setting is kept. | unit, bench |
| R15 | Global source (Mic/Aux): listed like any other source; its settings are saved in the scene collection. | unit, manual |
| R16 | Source renamed: the row label follows; settings are unaffected. | bench |
| R17 | Source removed, whether from the Sources list, with its scene, or by a script or remote request: the plugin releases what it created exactly once and the row goes; undo brings the source back with its settings. | bench, manual |
| R18 | Source duplicated: browser and Windows capture sources cannot be copied, so a duplicate is a second scene item of the same source and keeps one row. A source that can be copied gets a real copy with the same mode and level. | bench, manual |
| R19 | Source hidden in the mixer: its row is hidden unless it is in OWN. | unit |
| R20 | Scene collection switched: every source is released before OBS clears the old collection, then rows are built again from the new one. | bench |
| R21 | OBS start: the saved level is applied when the collection has loaded and is correct from the first sound, with no action from the user; a level set to silence is silent after a restart too. | bench |
| R22 | Saved data has both OBS's own monitoring on and mode OWN: STOCK wins and the mode is rewritten to off. | unit, bench |
| R23 | OBS exit during playback: everything the plugin created is released once; OBS reports no sources left behind and no extra leaks. | bench, manual |
| R24 | OBS crash or kill: at most the last two seconds of changes are lost, also during a continuous stream of changes. | bench |
| R25 | Monitoring device changed in OBS settings: playback moves to the new device, and the header, the conflict check and the list of output captures update within two seconds. | bench, manual |
| R26 | Monitoring device unplugged during playback (Windows): silent for me, the stream is unaffected, and sound returns when the device is back; if it does not, the refresh button restores it. | manual |
| R27 | Device missing when OWN starts, or at OBS start: silent for me until the refresh button is pressed or the ear is switched off and on; the log says so. This is the same as OBS's own monitoring. | bench, manual |
| R28 | Windows default output changed while monitoring is set to Default: playback follows the new default with no action. | manual |
| R29 | Device sample rate or channel count differs from OBS: the level stays within 0.3 dB of the expected one. | manual |
| R30 | OBS audio settings (rate, channels) changed: the plugin follows the new format at once. | manual |
| R31 | A matching capture is live (active, unmuted, fader above zero): OWN becomes blocked and silent for me, with a banner that gives the fix in order; the ear can still be armed, taking a STOCK row over with the slider is disabled, and the stream never gets a second copy. | unit, bench |
| R32 | The conflict ends (capture muted, its fader at minus infinity, out of the program scene, removed, or switched to another device): OWN resumes by itself at once. | unit, bench |
| R33 | Device ids cannot be compared: on Windows this does not happen; where exactly one side is "default" it is treated as a conflict. | bench, manual |
| R34 | Audio thread stalls: the log records the longest gap. When the source's sound stops for at least 100 ms and the queued chunks then arrive back to back, for one second the monitor copy is given no more than the time since the break plus 30 ms and the rest of that burst is dropped from it (stream and recording untouched; counted as `trim=` in the stats line), so a stall of OBS or of the source's audio thread leaves no delay. A stall on the PulseAudio side still leaves delay on Linux until the refresh button is pressed, as with stock monitoring. Sound that starts after silence at its normal pace is not cut; only what arrives faster than real time after the break is dropped from the monitor copy. | bench, manual |
| R35 | Session of many hours: the delay does not grow in one direction, and is within the same range as stock monitoring. | bench, manual |
| R36 | retired | - |
| R37 | OBS 33: the plugin uses the newer monitoring calls and writes no deprecation warning to the log. | bench |
| R38 | OBS older than 31.1: the plugin does not load, with one log line and no crash. | bench |
| R39 | Plugin removed, disabled in the Plugin Manager, or OBS in Safe Mode: sources that were in OWN are silent for me because OBS's own monitoring is off, the stream is unaffected, and the user can turn OBS monitoring on; leftover settings do nothing. | manual, guide |
| R40 | retired | - |
| R41 | Slider dragged fast: each change costs one atomic store and, only when the gain differs, one volume set; the collection is saved at most every two seconds. | bench, manual |
| R42 | Settings written by a newer plugin version: unknown keys are kept, and an unknown mode counts as off without being rewritten. | unit, bench |
| R43 | The private source the plugin plays through cannot be created: the original is untouched, the row stays OWN and silent, every refresh tries again, and the log gets one error line per source. | manual |
| R44 | Video source with its own picture (media, VLC, capture card) in OWN: audible at the own level but not lined up with the picture in the preview the way stock monitoring is on Windows; viewers are unaffected. | guide, manual |
| R45 | A source is removed at the same moment as something else uses it (refresh button, statistics tick, a level change): nothing is used after release and each release happens exactly once; a source removed this way can be heard by me for a few milliseconds more. | bench |
| R46 | Start on Linux: on OBS 32.2 and 33.0 some starts begin with a constant extra delay of a fraction of a second, and the refresh button removes it. Not expected on Windows. | bench, guide |
| R47 | Refresh button: every source's monitor is recreated and every OWN source plays again at its level, the stream is untouched, and there is a short silence for me while the device reopens; the delay is back to its fresh-start value. | bench, manual |
| R48 | Two captures match the monitoring device and one is removed or pointed elsewhere: still blocked while the other matches. | unit, bench |
| R49 | Windows default output switched while the capture or the monitoring device is "Default" and the other is explicit: the match can appear or disappear with no notice from OBS, and the plugin notices within two seconds; for up to two seconds a second copy may reach the stream. | manual |
| R50 | Source has an Audio Monitor (Exeldro) filter: that filter plays the source by itself, so the row shows a one-line hint and nothing is changed or blocked. | bench |
| R51 | Source has a sync offset: the offset delays the stream only; the level for me and OBS's own monitoring are not delayed by it. | guide |
| R52 | Browser sources without "Control audio via OBS", any number: one collapsed line at the bottom of the dock shows their count; a click expands it into rows with a Properties button; it never opens by itself and starts collapsed in every session. | bench |
| R53 | Setup-block sources exist and no device output capture is live: the summary line becomes a warning that these sources play past OBS, so if they have sound, viewers do not hear it. | bench, guide |
| R54 | A deleted source is restored by undo before OBS has finished destroying the old one: the late destruction of the old source does nothing to the new source, which gets a fresh attachment. | manual |
| R55 | Scene collection renamed or duplicated, also while a remote client removes a source: the plugin releases its sources right after OBS has removed them and builds rows again from the reloaded collection; OBS never hangs. | bench, manual |
| R56 | Routing check: runs only when the user clicks "Check", or "Enable" as its first step; never by itself, not at OBS start, not on an ear click, not after a stream, not when something changed. A one-line warning under the button says before the click that a quiet test sound will play for 2 seconds ("Enable": up to 8). It runs only while no OBS output that carries audio is active. While it runs (about 4 seconds) the plugin's own monitoring is held off; OBS's own monitoring keeps playing. The test sound is a soft sweep from 500 to 3000 Hz, peak −45 dBFS, raised with the measured background up to −30 dBFS and never above. Results are kept per device and input, so an unchanged setup is not checked again after a restart. An ear click on an unchecked input plays nothing and the dock says the sound is not checked yet. | unit, bench, manual |
| R58 | The check finds an input that records what monitoring plays, at −30 dB or louder relative to the test sound: while that input is live, OWN is blocked (R31) and the input is not listed (R14). A bleed below −30 dB counts as clean and is logged with its gain. | unit, bench, manual |
| R59 | The check cannot decide for an input because the input is too loud, or the monitoring device is missing: the input stays unchecked and the device-id rule alone decides for it; nothing is switched. The dock names the loud input and offers "Check". | unit, bench |
