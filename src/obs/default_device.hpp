#pragma once

#include <string>

// Id of the default render endpoint, UTF-8, in the form libobs compares it in.
// "" on failure and on platforms where the ids are not Windows endpoint ids. T-UI only.
std::string default_render_device_id();

// The output-capture source type of this platform, "" where there is none the self-test can use.
const char *output_capture_kind();
// The device_id an output capture of this monitoring endpoint takes, and back: on PulseAudio a sink is captured
// through its monitor source "<sink>.monitor"; on Windows both are the endpoint id.
std::string capture_id_of_endpoint(const std::string &endpoint_id);
std::string endpoint_of_capture_id(const std::string &device_id);
