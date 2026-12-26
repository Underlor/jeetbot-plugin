#include "link/ui/dock.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QDesktopServices>
#include <QFrame>
#include <QMetaObject>
#include <QPointer>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>

#ifdef JBM_BENCH_HOOKS
#include <obs.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QLabel>
#include <QMenu>

#include <vector>
#endif

#include "link/session.hpp"
#include "link/ui/link_view.hpp"
#include "link/ui/mic_view.hpp"
#include "link/ui/parts.hpp"

namespace jbl {

namespace {

constexpr const char *kDockId = "jeetbot_link_dock";
constexpr int kNarrowBelow = 300; // as in the volume dock

// The dock's one column: the page of the account's state. It draws from the session's state.
class LinkDock : public QWidget {
public:
	explicit LinkDock(Session &session) : session_(session)
	{
		auto *outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 0, 0, 0);
		auto *scroll = new QScrollArea;
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		auto *content = new QWidget;
		auto *col = new QVBoxLayout(content);
		col->setContentsMargins(7, 6, 7, 6);
		link_ = new LinkView(session);
		mic_ = new MicView(session);
		mic_->hide();
		col->addWidget(link_);
		col->addWidget(mic_);
		col->addStretch(1);
		scroll->setWidget(content);
		outer->addWidget(scroll);
		render();
	}

	QSize sizeHint() const override { return QSize(340, 320); }

	// One redraw per burst, after whatever is running now: a button's own handler may have changed the state.
	void request_render()
	{
		if (render_pending_)
			return;
		render_pending_ = true;
		QMetaObject::invokeMethod(
			this,
			[this] {
				render_pending_ = false;
				render();
			},
			Qt::QueuedConnection);
	}

	const MicView &mic() const { return *mic_; }

protected:
	void resizeEvent(QResizeEvent *e) override
	{
		QWidget::resizeEvent(e);
		link_->set_narrow(width() < kNarrowBelow);
	}

private:
	void render()
	{
		const SessionState &state = session_.state();
		link_->apply(state);
		mic_->apply(state);
		link_->setVisible(!state.linked);
		mic_->setVisible(state.linked);
	}

	Session &session_;
	bool render_pending_ = false;
	LinkView *link_ = nullptr;
	MicView *mic_ = nullptr;
};

QPointer<LinkDock> g_dock;

#ifdef JBM_BENCH_HOOKS
std::vector<std::string> g_opened; // in place of the browser
#endif

QWidget *dock_window()
{
	return g_dock->parentWidget() ? g_dock->parentWidget() : g_dock.data();
}

void show_dock()
{
	if (!g_dock)
		return;
	dock_window()->show();
	dock_window()->raise();
}

// The dock is created hidden and floating; after the installation it is shown once.
void on_frontend_event(enum obs_frontend_event event, void *data)
{
	Session &session = *static_cast<Session *>(data);
	if (event != OBS_FRONTEND_EVENT_FINISHED_LOADING || session.dock_shown_once())
		return;
	show_dock();
	session.dock_shown();
}

Session *g_session = nullptr;

} // namespace

void dock_create(Session &session)
{
	auto *dock = new LinkDock(session);
	if (!obs_frontend_add_dock_by_id(kDockId, obs_module_text("Dock.Title"), dock)) {
		delete dock;
		return;
	}
	g_dock = dock;
	g_session = &session;
	session.on_change([] {
		if (g_dock)
			g_dock->request_render();
	});
	obs_frontend_add_event_callback(on_frontend_event, &session);
}

void dock_destroy()
{
	if (!g_dock) // OBS's window is gone, and with it the frontend callbacks
		return;
	obs_frontend_remove_event_callback(on_frontend_event, g_session);
	g_session->on_change(nullptr);
	obs_frontend_remove_dock(kDockId); // OBS deletes the widget
}

void open_page(const std::string &url)
{
	if (!site_page(url))
		return;
#ifdef JBM_BENCH_HOOKS
	g_opened.push_back(url);
#else
	QDesktopServices::openUrl(QUrl(QString::fromStdString(url)));
#endif
}

#ifdef JBM_BENCH_HOOKS
namespace {

QString text_of(const QWidget *w)
{
	if (const auto *label = qobject_cast<const QLabel *>(w))
		return label->text();
	if (const auto *button = qobject_cast<const QAbstractButton *>(w))
		return button->text();
	return QString();
}

// Whether something of the widget cannot be read: text taller or wider than the widget, or a part outside the dock.
bool is_cut(const QWidget *w)
{
	if (const auto *label = qobject_cast<const QLabel *>(w)) {
		const bool fitted = dynamic_cast<const PhraseBox *>(w) || dynamic_cast<const ElidedText *>(w);
		if (!fitted && label->wordWrap() && label->height() < label->heightForWidth(label->width()))
			return true;
		if (!fitted && !label->wordWrap() && label->width() < label->sizeHint().width())
			return true;
	}
	if (const auto *button = qobject_cast<const QAbstractButton *>(w)) {
		const bool fitted = dynamic_cast<const MicButton *>(w) || button->text().isEmpty(); // an icon alone
		if (!fitted && button->width() < button->sizeHint().width())
			return true;
	}
	const int left = w->mapTo(g_dock.data(), QPoint(0, 0)).x();
	return left < 0 || left + w->width() > g_dock->width();
}

void put_geometry(obs_data_t *item, const QWidget *w, const QRect &local)
{
	const QPoint at = w->mapToGlobal(local.topLeft());
	obs_data_set_int(item, "x", at.x());
	obs_data_set_int(item, "y", at.y());
	obs_data_set_int(item, "w", local.width());
	obs_data_set_int(item, "h", local.height());
}

// The entries of the open menu, so that a test can click one.
void put_menu(obs_data_t *answer)
{
	OBSDataArrayAutoRelease entries = obs_data_array_create();
	const auto *menu = qobject_cast<const QMenu *>(QApplication::activePopupWidget());
	for (QAction *action : menu ? menu->actions() : QList<QAction *>()) {
		if (action->isSeparator())
			continue;
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "text", action->text().toUtf8().constData());
		obs_data_set_bool(item, "checked", action->isChecked());
		obs_data_set_bool(item, "enabled", action->isEnabled());
		put_geometry(item, menu, menu->actionGeometry(action));
		obs_data_array_push_back(entries, item);
	}
	obs_data_set_array(answer, "menu", entries);
}

} // namespace

void dock_bench_show(bool show)
{
	if (show)
		show_dock();
	else if (g_dock) // hide(): closing a dock makes OBS open a message box of its own
		dock_window()->hide();
}

void dock_bench_info(obs_data_t *answer)
{
	if (!g_dock)
		return;
	obs_data_set_bool(answer, "visible", g_dock->isVisible());
	obs_data_set_int(answer, "width", g_dock->width());
	obs_data_set_bool(answer, "meter_running", g_dock->mic().metering());

	OBSDataArrayAutoRelease widgets = obs_data_array_create();
	for (const QWidget *w : g_dock->findChildren<QWidget *>()) {
		if (!w->objectName().startsWith("jbl_") || !w->isVisibleTo(g_dock.data()))
			continue;
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "name", w->objectName().mid(4).toUtf8().constData());
		obs_data_set_string(item, "text", text_of(w).toUtf8().constData());
		obs_data_set_bool(item, "enabled", w->isEnabled());
		obs_data_set_bool(item, "cut", is_cut(w));
		if (const auto *button = qobject_cast<const QAbstractButton *>(w))
			obs_data_set_bool(item, "checked", button->isChecked());
		if (const auto *level = dynamic_cast<const LevelBar *>(w))
			obs_data_set_double(item, "level", static_cast<double>(level->level()));
		put_geometry(item, w, w->rect());
		obs_data_array_push_back(widgets, item);
	}
	obs_data_set_array(answer, "widgets", widgets);
	put_menu(answer);

	OBSDataArrayAutoRelease opened = obs_data_array_create();
	for (const std::string &url : g_opened) {
		OBSDataAutoRelease item = obs_data_create();
		obs_data_set_string(item, "url", url.c_str());
		obs_data_array_push_back(opened, item);
	}
	obs_data_set_array(answer, "opened", opened);
}
#endif

} // namespace jbl
