#pragma once

#include <functional>
#include <string>
#include <vector>

#include <obs.h>

#include "core/conflict.hpp"
#include "core/routing.hpp"

// T-UI. The monitoring device as the routing results are keyed (R60).
jbm::MonKey monitoring_key();
// T-UI. Whether a public input is in the capture set, the inputs that can hear a device: output and application
// captures (OBS_SOURCE_DO_NOT_SELF_MONITOR) and every source with a device_id. Fills its key when it is, and
// output_device, when given, with whether it captures an output device: the flag and a device_id, which is then the
// capture id of a render endpoint (endpoint_of_capture_id). An application capture's window and a microphone's id
// are no render endpoint.
bool capture_input_key(obs_source_t *src, jbm::InputKey &key, bool *output_device = nullptr);

struct CaptureInput {
	jbm::InputKey key;
	std::string name;
	bool output_device = false; // as capture_input_key says
};

// Finds the capture-set inputs in the leak set - those that record the monitoring device by id, and those a stored
// check result says hear it (R14, R31, R58) - and watches what can change the answer. Everything but start/stop and
// the trigger is T-UI only.
class ConflictWatch {
public:
	// trigger runs on any thread, from a libobs signal; it must only post (the caller coalesces).
	void start(std::function<void()> trigger);
	// After stop() returns no handler of ours calls the trigger any more.
	void stop();

	// The stored check results; the next rescan reads the leak set from them.
	void set_results(const jbm::ResultStore &results) { results_ = results; }
	// Rebuilds the capture list, connects new captures, logs changes.
	void rescan();

	bool active() const;                                     // the predicate; false under the bench override
	bool any_capture_live() const;                           // R53
	bool is_feedback_capture(const std::string &uuid) const; // R14: in the leak set
	std::string source_name() const;                         // first live member of the leak set
	// As the last rescan saw them.
	const jbm::MonKey &mon() const { return mon_; }
	std::vector<CaptureInput> inputs() const;

private:
	struct Entry {
		CaptureInput in;
		jbm::Capture cap{};
	};

	std::vector<Entry> captures_;
	jbm::MonKey mon_;
	jbm::ResultStore results_;
	bool dedup_connected_ = false;
};
