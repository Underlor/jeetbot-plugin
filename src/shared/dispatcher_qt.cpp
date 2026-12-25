#include "shared/dispatcher_qt.hpp"

#include <QMetaObject>

#include <utility>

QtDispatcher::QtDispatcher() : after_(this)
{
	after_.setSingleShot(true);

	connect(&after_, &QTimer::timeout, this, [this] {
		std::function<void()> fn = std::move(after_fn_);
		after_fn_ = nullptr;
		if (fn)
			fn();
	});
}

QtDispatcher::~QtDispatcher()
{
	after_.stop();
}

void QtDispatcher::post(std::function<void()> fn)
{
	QMetaObject::invokeMethod(this, [fn = std::move(fn)] { fn(); }, Qt::QueuedConnection);
}

void QtDispatcher::post_after(int ms, std::function<void()> fn)
{
	after_fn_ = std::move(fn);
	after_.start(ms);
}
