#pragma once

#include <string>

// Id of the default render endpoint, UTF-8, in the form libobs compares it in.
// "" on failure and on platforms where the ids are not Windows endpoint ids. T-UI only.
std::string default_render_device_id();
