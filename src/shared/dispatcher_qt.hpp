#pragma once

#include <QObject>
#include <QTimer>

#include <functional>

#include "shared/dispatcher.hpp"

// Dispatcher on the Qt UI thread: posted calls and the one-shot hold behind post_after. Created and destroyed on the UI
// thread. Queued calls that are still pending when it is destroyed are dropped.
class QtDispatcher final : public QObject, public Dispatcher {
public:
	QtDispatcher();
	~QtDispatcher() override;

	void post(std::function<void()> fn) override;
	void post_after(int ms, std::function<void()> fn) override;

private:
	std::function<void()> after_fn_;
	QTimer after_;
};
