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

#include "obs/outputs.hpp"

#include <obs-frontend-api.h>
#include <obs.h>

namespace {

bool carries_audio(obs_output_t *output)
{
	return obs_output_active(output) && (obs_output_get_flags(output) & OBS_OUTPUT_AUDIO);
}

struct Walk {
	obs_output_t *stream, *record, *replay;
	AudioOutputs found;
};

} // namespace

AudioOutputs active_audio_outputs()
{
	Walk w{obs_frontend_get_streaming_output(),
	       obs_frontend_get_recording_output(),
	       obs_frontend_get_replay_buffer_output(),
	       {}};
	obs_enum_outputs(
		[](void *param, obs_output_t *output) {
			Walk &w = *static_cast<Walk *>(param);
			if (!carries_audio(output))
				return true;
			if (output == w.stream)
				w.found.streaming = true;
			else if (output == w.record)
				w.found.recording = true;
			else if (output == w.replay)
				w.found.replay_buffer = true;
			else
				w.found.other = true;
			return true;
		},
		&w);
	obs_output_release(w.stream);
	obs_output_release(w.record);
	obs_output_release(w.replay);
	return w.found;
}

bool any_audio_output_active()
{
	bool any = false;
	obs_enum_outputs(
		[](void *param, obs_output_t *output) {
			if (!carries_audio(output))
				return true;
			*static_cast<bool *>(param) = true;
			return false;
		},
		&any);
	return any;
}
