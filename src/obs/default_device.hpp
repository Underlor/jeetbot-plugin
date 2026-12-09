#pragma once

#include <obs.h>

#include <string>

// Id of the default render endpoint, UTF-8, in the form libobs compares it in.
// "" on failure and on platforms where the ids are not Windows endpoint ids. T-UI only.
std::string default_render_device_id();
// The same for the default communications endpoint (a Game/Chat headset puts Chat there). T-UI only.
std::string default_comms_device_id();
// Whether the render endpoint with this id is a Bluetooth Hands-Free one (enumerated by BTHHFENUM). false where
// the system does not tell. T-UI only.
bool endpoint_is_bt_hf(const std::string &id);

// The output-capture source type of this platform, "" where there is none the self-test can use.
const char *output_capture_kind();
// Ends the stream of a private audio capture of ours (an ears probe, a check's copy of an input) before its last
// release. PulseAudio: pulse-input frees its data right after it asks the server to drop the stream, and the record
// data the server sent before its answer still reaches the freed data (pulse_stream_read in OBS: a crash once the
// memory is reused). Here the stream ends while the source lives, and the update returns only after a round trip the
// server answers after the drop. T-UI only.
void close_capture(obs_source_t *capture);
// Whether the routing check may make a private copy of an input of this kind: the system's shared audio captures
// only, which take another client on the same device without disturbing the input. Never a kind that can open a
// device for one client alone (ASIO, ALSA) or a video device.
bool capture_copy_allowed(const char *kind);
// Whether a capture stamps its audio by the device's clock rather than by when it arrived: a WASAPI capture with
// "use device timing" (an output capture's default) or an application capture. PulseAudio, ALSA and the rest stamp by
// arrival. The routing check moves only device-stamped audio to where its stamps say (core/listen.hpp).
bool device_timed_capture(obs_source_t *capture);
// The device_id an output capture of this monitoring endpoint takes, and back: on PulseAudio a sink is captured
// through its monitor source "<sink>.monitor"; on Windows both are the endpoint id.
std::string capture_id_of_endpoint(const std::string &endpoint_id);
std::string endpoint_of_capture_id(const std::string &device_id);
