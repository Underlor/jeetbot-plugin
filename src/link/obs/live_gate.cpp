#include "link/obs/live_gate.hpp"

#include <vector>

#include "shared/log.hpp"

namespace jbl {

namespace {

constexpr const char *kStopSignals[] = {"stopping", "stop"};
constexpr const char *kStartSignal = "starting";
constexpr const char *kActiveSignal = "start"; // it sends now, after its delay if it has one

// Every output that sends to a streaming service, each with a reference. Nothing is done with them inside the
// enumeration, which holds libobs's list of outputs.
std::vector<obs_output_t *> service_outputs()
{
	std::vector<obs_output_t *> found;
	obs_enum_outputs(
		[](void *param, obs_output_t *output) {
			if (obs_output_get_flags(output) & OBS_OUTPUT_SERVICE)
				if (obs_output_t *ref = obs_output_get_ref(output))
					static_cast<std::vector<obs_output_t *> *>(param)->push_back(ref);
			return true;
		},
		&found);
	return found;
}

// The audio encoder at index 0 is what the viewers of a stream hear; index 1 is the track of the recording of past
// broadcasts.
uint32_t live_track(obs_output_t *output)
{
	obs_encoder_t *encoder = obs_output_get_audio_encoder(output, 0); // borrowed
	return encoder ? 1u << static_cast<uint32_t>(obs_encoder_get_mixer_index(encoder)) : 0u;
}

} // namespace

LiveGate::~LiveGate()
{
	stop();
	Output *o = head_.exchange(nullptr);
	while (o) {
		Output *next = o->next.load();
		delete o;
		o = next;
	}
}

LiveState LiveGate::poll()
{
	drop_gone();
	std::vector<OutputFact> facts;
	for (obs_output_t *output : service_outputs()) {
		facts.push_back(look_at(output));
		obs_output_release(output);
	}
	const LiveState state = live_state(facts);
	if (state.live != last_.live || state.tracks != last_.tracks)
		jb_log(LOG_INFO, "stream: %s, tracks 0x%x", state.live ? "live" : "not live", state.tracks);
	last_ = state;
	return state;
}

void LiveGate::stop()
{
	for (Output *o = head_.load(); o; o = o->next.load()) {
		if (!o->weak)
			continue;
		// an output that is gone has freed its handlers with it
		if (obs_output_t *output = obs_weak_output_get_output(o->weak)) {
			signal_handler_t *sh = obs_output_get_signal_handler(output);
			for (const char *signal : kStopSignals)
				signal_handler_disconnect(sh, signal, stop_cb, o);
			signal_handler_disconnect(sh, kStartSignal, start_cb, o);
			signal_handler_disconnect(sh, kActiveSignal, active_cb, o);
			obs_output_release(output);
		}
		obs_weak_output_release(o->weak);
		o->weak = nullptr;
	}
}

// An address is reused by the next output, so what is known about a gone one is dropped before anything is compared.
void LiveGate::drop_gone()
{
	for (Output *o = head_.load(); o; o = o->next.load()) {
		if (!o->weak)
			continue;
		if (obs_output_t *output = obs_weak_output_get_output(o->weak)) {
			obs_output_release(output);
			continue;
		}
		obs_weak_output_release(o->weak);
		o->weak = nullptr;
		o->state.store(0);
	}
}

LiveGate::Output &LiveGate::entry_of(obs_output_t *output)
{
	for (Output *o = head_.load(); o; o = o->next.load())
		if (o->weak && obs_weak_output_references_output(o->weak, output))
			return *o;
	Output *o = new Output;
	o->gate = this;
	o->weak = obs_output_get_weak_output(output);
	o->next.store(head_.load());
	head_.store(o);
	return *o;
}

OutputFact LiveGate::look_at(obs_output_t *output)
{
	Output &entry = entry_of(output);
	// every time: libobs ignores a pair it already has
	signal_handler_t *sh = obs_output_get_signal_handler(output);
	for (const char *signal : kStopSignals)
		signal_handler_connect(sh, signal, stop_cb, &entry);
	signal_handler_connect(sh, kStartSignal, start_cb, &entry);
	signal_handler_connect(sh, kActiveSignal, active_cb, &entry);

	const bool active = obs_output_active(output);
	if (active)
		entry.state.fetch_or(kActive);
	else
		entry.state.store(0); // the next time it is active it counts again
	return {true, active, (entry.state.load() & kStopping) != 0, live_track(output)};
}

void LiveGate::stop_cb(void *param, calldata_t *)
{
	Output &o = *static_cast<Output *>(param);
	o.gate->on_stop(o);
}

void LiveGate::start_cb(void *param, calldata_t *)
{
	Output &o = *static_cast<Output *>(param);
	o.gate->on_start(o);
}

void LiveGate::active_cb(void *param, calldata_t *)
{
	static_cast<Output *>(param)->gate->changed_();
}

// R74: with a stream delay «stopping» comes at the press of «Stop» and the output stays active for the length of the
// delay, so this is the only end there is in time. "deactivate" is no end: a reconnect sends it too.
void LiveGate::on_stop(Output &o)
{
	if (o.state.fetch_or(kStopping) & kStopping)
		return; // the second signal of the same stop
	if (!any_counting())
		flag_.cut();
	changed_();
}

// A start during a delayed stop never makes the output inactive, so the mark has to go here, on «starting», which
// comes at every press of «Start». Not on "start": with a delay it comes when the delay has run out, also after a
// «Stop» pressed sooner than that.
void LiveGate::on_start(Output &o)
{
	o.state.fetch_and(static_cast<uint8_t>(~kStopping));
	changed_();
}

bool LiveGate::any_counting() const
{
	for (const Output *o = head_.load(); o; o = o->next.load())
		if (o->state.load() == kActive)
			return true;
	return false;
}

} // namespace jbl
