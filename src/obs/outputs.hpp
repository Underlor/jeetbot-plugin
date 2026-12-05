/*
Jeetbot plugin for OBS Studio
Copyright (C) 2026 Underlor

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#pragma once

// The OBS outputs that carry audio (R57): the stream, the recording, the replay buffer and any other plugin's output
// with the audio flag. The virtual camera has none.
struct AudioOutputs {
	bool streaming = false;
	bool recording = false;
	bool replay_buffer = false;
	bool other = false;
	bool any() const { return streaming || recording || replay_buffer || other; }
};

// T-UI: tells the frontend's own outputs apart.
AudioOutputs active_audio_outputs();
// Any thread; walks the outputs only. The self-test's worker asks it before every chunk it plays.
bool any_audio_output_active();
