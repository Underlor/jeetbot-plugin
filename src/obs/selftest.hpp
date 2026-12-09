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

#include <obs.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/listen.hpp"
#include "core/routing.hpp"
#include "obs/controller.hpp"

// The routing check (R56-R59, R69): a probe twin plays a short soft marker to the monitoring device while listeners
// record every input that can hear a device, and the recordings tell which ones heard it.

// What one listener callback writes to. Filled on T-UI before the callback is added and only read afterwards, except
// for `written`, `first` and `delivered`, which the callback alone sets. Where a chunk goes: core/listen.hpp.
struct Listener {
	jbm::ListenBuffer buf;
	size_t channels = 0;                 // of the mix
	std::atomic<size_t> written{0};      // frames below it are final
	std::atomic<size_t> first{SIZE_MAX}; // where its first sound landed; published with `written`
	std::atomic<bool> delivered{false};  // a chunk came, whether or not it could be placed
};

// The capture callback of every listened input and ears probe; `listener` is the Listener it was added with.
void listen_cb(void *listener, obs_source_t *src, const audio_data *ad, bool muted);

// T-UI. What OBS lists as monitoring devices (Settings -> Advanced shows the same list), with the Hands-Free flag.
std::vector<jbm::Endpoint> monitoring_endpoints();
// T-UI. "default" always counts as listed.
bool monitoring_listed(const std::string &id);

enum class CheckVerdict { Clean, Leak, Noisy, Aborted, Untestable };
const char *verdict_name(CheckVerdict);

struct TestedInput {
	jbm::InputKey key;
	std::string name;
	jbm::InputResult r;              // what counts: with a copy, the worse of the two below
	bool output_device = false;      // as capture_input_key says
	bool copied = false;             // also heard before its filters, through a copy
	jbm::InputResult after_filters;  // copied: what the input heard
	jbm::InputResult before_filters; // copied: what the copy heard
};
// An input the check listened to without an answer: it keeps no result, so the line still asks for a check and says
// why (R59).
struct UntestedInput {
	jbm::InputKey key;
	std::string name;
	const char *why = ""; // for the log
	bool filter = false;  // its filters stood in the way: switched off for a check, it can be checked
};
struct EarsResult {
	jbm::Endpoint endpoint;
	jbm::InputResult r;
};
struct CheckOutcome {
	CheckVerdict verdict = CheckVerdict::Aborted;
	bool output_started = false; // aborted because an audio output became active
	jbm::MonKey mon;
	std::vector<TestedInput> inputs; // tested to the end; an input removed meanwhile is not here
	std::vector<UntestedInput> untested;
	std::vector<EarsResult> ears;
};

// Everything on T-UI except the worker. Owned by an object that outlives the dispatcher's pending calls.
class SelfTest {
public:
	struct Request {
		const char *reason = "button";   // "button" or "route", for the log
		std::vector<jbm::Endpoint> ears; // endpoints to probe; the caller has applied probe_allowed
	};
	using Done = std::function<void(const CheckOutcome &)>;

	// hold(true) holds every tap off while the test plays, hold(false) ends that.
	SelfTest(Dispatcher &ui, std::function<void(bool)> hold);
	~SelfTest();

	SelfTest(const SelfTest &) = delete;
	SelfTest &operator=(const SelfTest &) = delete;

	// From a button handler only. false, with nothing played, when a test or chime runs or an audio output is
	// active. Otherwise done comes later through the dispatcher, also for a test that ends at once.
	bool start(const Request &req, Done done);
	// From the ask step's button only: plays the chime once; done(true) when it played to the end. false as start.
	bool chime(std::function<void(bool)> done);
	// The collection or profile goes, an output starts during a move, OBS exits or the module unloads: the worker
	// stops within one chunk, everything is torn down and done gets an aborted outcome (the chime: false). Nothing
	// when idle. A monitoring device that changed meanwhile, the default endpoint behind "default" included, aborts
	// the test by itself when the sound has played: what was measured belongs to no one device.
	void abort(const char *why);
	bool running() const { return phase_ != Phase::Idle; }

private:
	enum class Phase { Idle, Playing, Analysing };
	struct Target {
		std::unique_ptr<Listener> l; // the input itself, after its filters, or the ears probe
		std::vector<float> storage;
		std::unique_ptr<Listener> cl; // copied: the copy without filters
		std::vector<float> copy_storage;
		std::string uuid;              // a public input; "" for an ears probe
		uintptr_t address = 0;         // the public input; never dereferenced
		obs_source_t *probe = nullptr; // an ears probe, or the input's copy without filters: our reference
		jbm::InputKey key;
		std::string name;
		jbm::Endpoint endpoint;            // of an ears probe
		bool output_device = false;        // as capture_input_key says
		bool device_timed = false;         // as device_timed_capture says
		bool filtered = false;             // the input has an enabled audio filter
		bool copied = false;               // also listened to through a copy without its filters (probe)
		bool gone = false;                 // removed during the test, or never listened to: not tested
		jbm::InputResult r;                // the worker's, after the analysis
		jbm::InputResult before_filters;   // the worker's: what the copy heard
		bool heard_before_filters = false; // the worker's: before_filters is an answer
		const char *untested = nullptr;    // the worker's: why its result does not count
		bool untested_filter = false;      // the worker's: its filters stood in the way
	};

	void gather_inputs();
	void add_probes(const std::vector<jbm::Endpoint> &ears);
	bool begin(const char *reason);
	void finish_now(CheckOutcome outcome);
	void teardown();
	void join();

	void work(uint64_t gen);
	bool wait_for_copies();
	jbm::InputResult hear(const std::vector<float> &storage, size_t n, std::vector<float> &input) const;
	void hear_before_filters(Target &t, std::vector<float> &input) const;
	bool sleep_until(uint64_t ns);
	bool play(const std::vector<float> &samples);
	void send_chunk(const float *mono, size_t frames);
	void on_captured(uint64_t gen);
	void on_analysed(uint64_t gen);
	void report(CheckOutcome &out);

	Dispatcher &ui_;
	std::function<void(bool)> hold_;

	// T-UI.
	Phase phase_ = Phase::Idle;
	bool chime_ = false;
	bool held_ = false;
	const char *reason_ = "button";
	Done done_;
	std::function<void(bool)> chime_done_;
	std::vector<Target> targets_;
	obs_source_t *probe_twin_ = nullptr;
	jbm::MonKey mon_;
	uint64_t gen_ = 0;
	std::thread worker_;

	// Set on T-UI before the worker starts and read by it.
	uint32_t rate_ = 0;
	speaker_layout speakers_ = SPEAKERS_UNKNOWN;
	size_t channels_ = 0;
	uint32_t seed_ = 0;
	uint64_t base_ns_ = 0; // frame 0 of every listener's buffer

	// The worker's until it posts, T-UI's afterwards.
	std::vector<float> marker_; // as played
	float marker_db_ = 0;
	size_t marker_at_ = 0; // where the marker started in every buffer
	std::atomic<size_t> played_{0};
	std::atomic<bool> stop_{false};
	std::atomic<bool> output_started_{false};
	bool played_out_ = false;

	std::mutex mutex_; // with cv_: T-UI tells the worker to analyse, or to stop
	std::condition_variable cv_;
	bool analyse_ = false;
};
