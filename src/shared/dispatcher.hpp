#pragma once

#include <functional>

// Where the Qt side (or a test) lets a module's logic run things on the UI thread.
struct Dispatcher {
	virtual void post(std::function<void()>) = 0;               // any thread
	virtual void post_after(int ms, std::function<void()>) = 0; // T-UI; one pending call, a new one replaces it
	virtual ~Dispatcher() = default;
};
