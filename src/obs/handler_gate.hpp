#pragma once

#include <util/platform.h>

#include <atomic>

// What a signal handler without data of its own runs against. Per-source connections are never disconnected,
// so such a handler can run on any thread at any time, also after its object is gone. No lock is held while a
// handler runs: a thread that emits while it holds a libobs lock never waits for another handler of ours.
// close() takes the object away and returns once no handler is inside. Never call it from a handler.
template<class T> class HandlerGate {
public:
	void open(T *object) { object_.store(object); }

	void close()
	{
		object_.store(nullptr);
		// A handler that loaded the object before the store above has already counted itself in.
		while (inside_.load() != 0)
			os_sleep_ms(1);
	}

	// Calls fn(object) unless the gate is closed.
	template<class Fn> void run(Fn &&fn)
	{
		inside_.fetch_add(1);
		if (T *object = object_.load())
			fn(*object);
		inside_.fetch_sub(1);
	}

private:
	std::atomic<T *> object_{nullptr};
	std::atomic<int> inside_{0};
};
