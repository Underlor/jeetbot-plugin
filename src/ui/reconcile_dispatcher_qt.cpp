#include "ui/reconcile_dispatcher_qt.hpp"

#include <utility>

namespace {

constexpr int kTickMs = 2000;
constexpr int kSaveDelayMs = 2000;

} // namespace

QtReconcileDispatcher::QtReconcileDispatcher(std::function<void()> reconcile_all, std::function<void()> save)
	: reconcile_all_(std::move(reconcile_all)),
	  save_(std::move(save))
{
	save_timer_.setSingleShot(true);
	save_timer_.setInterval(kSaveDelayMs);

	QObject::connect(&tick_, &QTimer::timeout, &qt_, [this] { reconcile_all_(); });
	QObject::connect(&save_timer_, &QTimer::timeout, &qt_, [this] { save_(); });

	tick_.start(kTickMs);
}

QtReconcileDispatcher::~QtReconcileDispatcher()
{
	tick_.stop();
	save_timer_.stop();
}

void QtReconcileDispatcher::post(std::function<void()> fn)
{
	qt_.post(std::move(fn));
}

void QtReconcileDispatcher::set_tick_ms(int ms)
{
	tick_.start(ms);
}

void QtReconcileDispatcher::post_after(int ms, std::function<void()> fn)
{
	qt_.post_after(ms, std::move(fn));
}

void QtReconcileDispatcher::post_reconcile_all()
{
	if (reconcile_pending_.exchange(true))
		return;
	post([this] {
		reconcile_pending_.store(false);
		reconcile_all_();
	});
}

void QtReconcileDispatcher::request_save()
{
	if (!save_timer_.isActive())
		save_timer_.start();
}
