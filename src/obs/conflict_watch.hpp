#pragma once

#include <functional>
#include <string>
#include <vector>

#include "core/conflict.hpp"

// Finds the audio output captures that record the monitoring device and watches what can change the answer.
// Everything but start/stop and the trigger is T-UI only.
class ConflictWatch {
public:
	// trigger runs on any thread, from a libobs signal; it must only post (the caller coalesces).
	void start(std::function<void()> trigger);
	// After stop() returns no handler of ours calls the trigger any more.
	void stop();

	// Rebuilds the capture list, connects new captures, logs changes.
	void rescan();

	bool active() const;                                     // the predicate; false under the bench override
	bool any_capture_live() const;                           // R53
	bool is_feedback_capture(const std::string &uuid) const; // R14
	std::string source_name() const;                         // first matching live capture, for the banner

private:
	struct Entry {
		std::string uuid;
		std::string name;
		std::string device_id;
		jbm::Capture cap{};
	};

	std::vector<Entry> captures_;
	bool dedup_connected_ = false;
};
