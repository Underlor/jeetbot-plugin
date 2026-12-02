#include "ui/dispatcher_qt.hpp"

#include <QMetaObject>

#include <utility>

namespace {

constexpr int kTickMs = 2000;
constexpr int kSaveDelayMs = 2000;

} // namespace

QtDispatcher::QtDispatcher(std::function<void()> reconcile_all, std::function<void()> save)
	: reconcile_all_(std::move(reconcile_all)),
	  save_(std::move(save)),
	  tick_(this),
	  after_(this),
	  save_timer_(this)
{
	after_.setSingleShot(true);
	save_timer_.setSingleShot(true);
	save_timer_.setInterval(kSaveDelayMs);

	connect(&tick_, &QTimer::timeout, this, [this] { reconcile_all_(); });
	connect(&after_, &QTimer::timeout, this, [this] {
		std::function<void()> fn = std::move(after_fn_);
		after_fn_ = nullptr;
		if (fn)
			fn();
	});
	connect(&save_timer_, &QTimer::timeout, this, [this] { save_(); });

	tick_.start(kTickMs);
}

QtDispatcher::~QtDispatcher()
{
	tick_.stop();
	after_.stop();
	save_timer_.stop();
}

void QtDispatcher::post(std::function<void()> fn)
{
	QMetaObject::invokeMethod(this, [fn = std::move(fn)] { fn(); }, Qt::QueuedConnection);
}

void QtDispatcher::set_tick_ms(int ms)
{
	tick_.start(ms);
}

void QtDispatcher::post_after(int ms, std::function<void()> fn)
{
	after_fn_ = std::move(fn);
	after_.start(ms);
}

void QtDispatcher::post_reconcile_all()
{
	if (reconcile_pending_.exchange(true))
		return;
	post([this] {
		reconcile_pending_.store(false);
		reconcile_all_();
	});
}

void QtDispatcher::request_save()
{
	if (!save_timer_.isActive())
		save_timer_.start();
}
