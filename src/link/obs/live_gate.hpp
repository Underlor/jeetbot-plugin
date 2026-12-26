#pragma once

#include <obs.h>

#include <atomic>
#include <cstdint>
#include <functional>

#include "link/core/decide.hpp"
#include "link/core/send_flag.hpp"

namespace jbl {

// Which stream outputs run, and on which audio tracks (R73-R76). poll() on the UI thread finds them; the handlers of
// their signals only mark them, take the send flag away when the last one is told to stop, and ask for another look.
class LiveGate {
public:
	// `changed` is called from the handlers, on any thread: it must not block.
	LiveGate(SendFlag &flag, std::function<void()> changed) : flag_(flag), changed_(std::move(changed)) {}
	~LiveGate();

	LiveGate(const LiveGate &) = delete;
	LiveGate &operator=(const LiveGate &) = delete;

	// T-UI. Looks at the outputs that exist now and connects to the new ones.
	LiveState poll();
	// T-UI. Disconnects every handler; after it none of ours is running or will run. poll() is not called again.
	void stop();

private:
	// An output we have seen. The handlers get a pointer to it, so it lives as long as the gate.
	struct Output {
		LiveGate *gate = nullptr;
		obs_weak_output_t *weak = nullptr; // T-UI; null once the output is gone
		std::atomic<uint8_t> state{0};     // kActive, kStopping
		std::atomic<Output *> next{nullptr};
	};
	static constexpr uint8_t kActive = 1;   // active at the last poll
	static constexpr uint8_t kStopping = 2; // told to stop, and not started again since

	static void stop_cb(void *param, calldata_t *);
	static void start_cb(void *param, calldata_t *);
	static void active_cb(void *param, calldata_t *); // only asks for a look
	void on_stop(Output &);
	void on_start(Output &);
	bool any_counting() const;

	void drop_gone();                         // T-UI
	Output &entry_of(obs_output_t *output);   // T-UI
	OutputFact look_at(obs_output_t *output); // T-UI

	SendFlag &flag_;
	std::function<void()> changed_;
	std::atomic<Output *> head_{nullptr}; // T-UI adds at the front; any handler walks
	LiveState last_;                      // T-UI, for the log
};

} // namespace jbl
