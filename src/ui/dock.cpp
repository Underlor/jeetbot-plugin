#include "ui/dock.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QAction>
#include <QCollator>
#include <QDesktopServices>
#include <QDockWidget>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMetaObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <set>

#include "obs/config.hpp"
#include "obs/router.hpp"
#include "ui/source_row.hpp"

namespace {

constexpr const char *kDockId = "jeetbot_monitor_dock";
constexpr const char *kGuideUrl = "https://github.com/Underlor/jeetbot-plugin/blob/master/docs/guide-ru.md";
constexpr const char *kManualFixAnchor = "#как-настроить-вручную";

// The summary line of the block. A click, Space or Enter calls on_click; Tab reaches it (a click does not focus it)
// and a faint background shows where the focus is. Its accessible name is its text.
class ClickLabel : public QLabel {
public:
	std::function<void()> on_click;

	ClickLabel() { setFocusPolicy(Qt::TabFocus); }

protected:
	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (e->button() == Qt::LeftButton && on_click)
			on_click();
	}

	void keyPressEvent(QKeyEvent *e) override
	{
		if ((e->key() == Qt::Key_Space || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) &&
		    on_click) {
			on_click();
			return;
		}
		QLabel::keyPressEvent(e);
	}

	void paintEvent(QPaintEvent *e) override
	{
		if (hasFocus()) {
			QPainter p(this);
			p.fillRect(rect(), QColor(128, 128, 128, 50));
		}
		QLabel::paintEvent(e);
	}
};

// 0 one, 1 few, 2 many; which rule applies is a key of the locale file.
int plural_index(int n)
{
	if (jb_tr("Plural.Rule") == "ru") {
		const int n10 = n % 10, n100 = n % 100;
		if (n10 == 1 && n100 != 11)
			return 0;
		if (n10 >= 2 && n10 <= 4 && (n100 < 10 || n100 >= 20))
			return 1;
		return 2;
	}
	return n == 1 ? 0 : 2;
}

// prefix is "Needs.Count"; the three keys under it hold the forms with %1 for the number.
QString count_text(const std::string &prefix, int n)
{
	static const char *const suffix[] = {".One", ".Few", ".Many"};
	return jb_tr((prefix + suffix[plural_index(n)]).c_str()).arg(n);
}

void open_guide(const char *anchor = "")
{
	QDesktopServices::openUrl(QUrl(QString::fromUtf8(kGuideUrl) + QString::fromUtf8(anchor)));
}

// Index at which a source of this name goes among the existing rows, so that the list stays sorted by name
// the way the user's language sorts. Existing rows are never moved: a name is compared once, on insertion.
template<typename Map> int sorted_index(const std::vector<std::string> &order, const Map &rows, const QString &name)
{
	QCollator collator{QLocale(QString::fromUtf8(obs_get_locale()))};
	collator.setCaseSensitivity(Qt::CaseInsensitive);
	collator.setNumericMode(true);
	int i = 0;
	for (const std::string &u : order) {
		if (collator.compare(rows.at(u)->name(), name) > 0)
			break;
		++i;
	}
	return i;
}

} // namespace

MonitorDock::MonitorDock(Controller &controller, Router &router)
	: QWidget(nullptr),
	  controller_(&controller),
	  router_(&router)
{
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(4, 4, 4, 4);
	outer->setSpacing(4);

	auto *head = new QHBoxLayout;
	device_ = new QLabel;
	device_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	device_->setToolTip(jb_tr("Header.DeviceTip"));
	// Left of the fixed buttons, so they never move when it comes and goes.
	recheck_ = jb_tool_button(QString::fromUtf8("✓"), jb_tr("Header.RecheckTip"), true);
	recheck_->setVisible(false);
	auto *resync = jb_tool_button(QString::fromUtf8("⟳"), jb_tr("Header.ResyncTip"));
	auto *guide = jb_tool_button("?", jb_tr("Header.GuideTip"));
	head->addWidget(device_, 1);
	head->addWidget(recheck_);
	head->addWidget(resync);
	head->addWidget(guide);
	outer->addLayout(head);
	connect(resync, &QToolButton::clicked, this, [this] {
		if (controller_)
			controller_->resync();
	});
	connect(guide, &QToolButton::clicked, this, [] { open_guide(); });
	connect(recheck_, &QToolButton::clicked, this, [this](bool on) {
		if (router_)
			router_->recheck(on);
	});

	build_routing();
	outer->addWidget(routing_);

	auto *scroll = new QScrollArea;
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	auto *content = new QWidget;
	auto *col = new QVBoxLayout(content);
	col->setContentsMargins(0, 0, 0, 0);
	col->setSpacing(4);
	scroll->setWidget(content);
	outer->addWidget(scroll, 1);

	empty_ = new QLabel(jb_tr("Empty"));
	empty_->setEnabled(false);
	empty_->setAlignment(Qt::AlignCenter);
	col->addWidget(empty_);

	auto *rows = new QWidget;
	rows_layout_ = new QVBoxLayout(rows);
	rows_layout_->setContentsMargins(0, 0, 0, 0);
	rows_layout_->setSpacing(2);
	col->addWidget(rows);
	col->addStretch(1);

	needs_box_ = new QWidget;
	auto *needs_col = new QVBoxLayout(needs_box_);
	needs_col->setContentsMargins(0, 0, 0, 0);
	needs_col->setSpacing(2);
	auto *line = new QFrame;
	line->setFrameShape(QFrame::HLine);
	line->setFrameShadow(QFrame::Sunken);
	needs_col->addWidget(line);
	auto *summary = new ClickLabel;
	summary->setWordWrap(true);
	summary->setTextFormat(Qt::PlainText);
	summary->setCursor(Qt::PointingHandCursor);
	summary->on_click = [this] {
		set_expanded(!needs_expanded_);
	};
	needs_summary_ = summary;
	needs_col->addWidget(needs_summary_);
	needs_list_ = new QWidget;
	needs_layout_ = new QVBoxLayout(needs_list_);
	needs_layout_->setContentsMargins(12, 0, 0, 0);
	needs_layout_->setSpacing(0);
	auto *needs_hint = new QLabel(jb_tr("Needs.Hint"));
	needs_hint->setWordWrap(true);
	needs_hint->setEnabled(false);
	needs_layout_->addWidget(needs_hint);
	needs_list_->setVisible(false);
	needs_col->addWidget(needs_list_);
	needs_box_->setVisible(false);
	col->addWidget(needs_box_);

	render();
}

MonitorDock::~MonitorDock() = default;

QSize MonitorDock::sizeHint() const
{
	return QSize(340, 280);
}

void MonitorDock::detach()
{
	controller_ = nullptr;
	router_ = nullptr;
}

// One frame under the header, above the rows: its place never moves, and its height changes with its state only.
void MonitorDock::build_routing()
{
	routing_ = new QFrame;
	routing_->setObjectName("jbRouting");
	auto *col = new QVBoxLayout(routing_);
	col->setContentsMargins(6, 4, 6, 4);
	col->setSpacing(2);
	routing_text_ = new QLabel;
	routing_text_->setWordWrap(true);
	routing_text_->setTextFormat(Qt::PlainText);
	col->addWidget(routing_text_);

	auto *buttons = new QHBoxLayout;
	buttons->addStretch(1);
	auto button = [this, buttons](const char *key, std::function<void(Router &)> press) {
		auto *b = new QPushButton(jb_tr(key));
		b->setAutoDefault(true); // Enter presses it, as Space does
		buttons->addWidget(b);
		connect(b, &QPushButton::clicked, this, [this, press] {
			if (router_)
				press(*router_);
		});
		return b;
	};
	// R56: a test sound plays only from these clicks, under the warning line that is on screen before them
	check_ = button("Routing.Check", [](Router &r) { r.check(); });
	enable_ = button("Routing.Enable", [](Router &r) { r.route(); });
	play_ = button("Routing.Play", [](Router &r) { r.play(); });
	yes_ = button("Routing.Yes", [](Router &r) { r.answer(true); });
	no_ = button("Routing.No", [](Router &r) { r.answer(false); });
	undo_ = button("Routing.Undo", [](Router &r) { r.undo(); });
	more_ = button("Routing.More", [](Router &) { open_guide(kManualFixAnchor); });
	howto_ = button("Routing.HowTo", [](Router &) { open_guide(kManualFixAnchor); });
	col->addLayout(buttons);

	routing_warn_ = new QLabel;
	routing_warn_->setWordWrap(true);
	routing_warn_->setTextFormat(Qt::PlainText);
	routing_warn_->setEnabled(false);
	routing_warn_->setAlignment(Qt::AlignRight);
	col->addWidget(routing_warn_);
}

void MonitorDock::request_render()
{
	if (render_pending_.exchange(true))
		return;
	QMetaObject::invokeMethod(
		this,
		[this] {
			render_pending_ = false;
			render();
		},
		Qt::QueuedConnection);
}

void MonitorDock::set_expanded(bool on)
{
	needs_expanded_ = on;
	needs_list_->setVisible(on);
	render();
}

void MonitorDock::render()
{
	if (!controller_)
		return;
	const std::shared_ptr<const Snapshot> snap = controller_->snapshot();
	const QString dev = !snap->device_name.empty() ? QString::fromStdString(snap->device_name)
			    : !snap->device_id.empty() ? QString::fromStdString(snap->device_id)
						       : jb_tr("Header.DeviceUnknown");
	device_->setText(jb_tr("Header.Device").arg(dev));

	needs_count_ = static_cast<int>(std::count_if(snap->rows.begin(), snap->rows.end(), [](const RowView &r) {
		return r.row == jbm::RowState::NeedsSetup;
	}));
	needs_warning_ = snap->unrouted_unheard;
	render_routing(*snap);
	render_rows(*snap);
	render_needs(*snap);
	empty_->setVisible(rows_.empty() && needs_rows_.empty());
}

void MonitorDock::render_routing(const Snapshot &snap)
{
	using L = jbm::RoutingLine;
	const RoutingView &v = snap.routing;
	QString text;
	switch (v.line) {
	case L::Unchecked:
		text = jb_tr("Routing.Unchecked");
		break;
	case L::Hint:
		text = jb_tr("Routing.Hint");
		break;
	case L::Checking:
		text = jb_tr("Routing.Checking");
		break;
	case L::Blocked:
		break; // the stop text below is the whole line
	case L::Clean:
		break; // nothing to say: the line is hidden
	case L::Recheck:
		text = jb_tr("Routing.Recheck");
		break;
	case L::LeakFix:
		text = jb_tr("Routing.LeakFix");
		break;
	case L::LeakOnly:
		text = jb_tr("Routing.LeakOnly");
		break;
	case L::Asking:
		text = jb_tr(v.ask_answer ? "Routing.AskAnswer" : "Routing.AskPlay");
		break;
	case L::Routed:
		text = jb_tr("Routing.Routed").arg(QString::fromStdString(v.route_device));
		if (v.stock_note)
			text += " " + jb_tr("Routing.StockNote");
		break;
	case L::Missing:
		text = jb_tr("Routing.Missing").arg(QString::fromStdString(v.route_device));
		break;
	case L::Noisy:
		text = jb_tr("Routing.Noisy").arg(QString::fromStdString(v.noisy_input));
		break;
	}

	const char *stop = nullptr; // R57: what to stop before a test sound may play
	switch (v.blocked_by) {
	case jbm::OutputKind::Stream:
		stop = "Routing.Blocked.Stream";
		break;
	case jbm::OutputKind::Recording:
		stop = "Routing.Blocked.Recording";
		break;
	case jbm::OutputKind::ReplayBuffer:
		stop = "Routing.Blocked.ReplayBuffer";
		break;
	case jbm::OutputKind::Other:
		stop = "Routing.Blocked.Output";
		break;
	case jbm::OutputKind::None:
		break;
	}
	if (v.line == L::Blocked)
		text = stop ? jb_tr(stop) : QString();

	const bool leak = v.line == L::LeakFix || v.line == L::LeakOnly;
	const bool asking = v.line == L::Asking;
	const bool check = v.line == L::Unchecked || v.line == L::Hint || v.line == L::Noisy || v.line == L::LeakOnly ||
			   v.line == L::Recheck;
	const bool enable = v.line == L::LeakFix;
	const bool play = asking && !v.ask_answer;
	check_->setVisible(check);
	enable_->setVisible(enable);
	more_->setVisible(enable);
	howto_->setVisible(v.line == L::LeakOnly);
	play_->setVisible(play);
	yes_->setVisible(asking && v.ask_answer);
	no_->setVisible(asking && v.ask_answer);
	undo_->setVisible(v.line == L::Routed || v.line == L::Missing); // R64: also while live
	recheck_->setVisible(v.line == L::Clean || v.line == L::Recheck);
	recheck_->setChecked(v.line == L::Recheck);
	// Nothing that plays a sound while an output carries audio; the line under the buttons says what to stop.
	const bool live = stop != nullptr;
	check_->setEnabled(!live);
	enable_->setEnabled(!live);
	play_->setEnabled(!live);

	QString warn;
	if (live && (check || enable || play))
		warn = jb_tr(stop);
	else if (enable)
		warn = jb_tr("Routing.WarnEnable");
	else if (check)
		warn = jb_tr("Routing.Warn");
	routing_warn_->setText(warn);
	routing_warn_->setVisible(!warn.isEmpty());

	routing_text_->setText(text);
	routing_->setAccessibleName(text);
	routing_->setVisible(!text.isEmpty());
	// The one place with colours of our own: a warning. Translucent, so it reads on any theme.
	routing_->setStyleSheet(leak || v.line == L::Missing
					? "#jbRouting { border: 1px solid #d9822b; border-radius: 3px; "
					  "background: rgba(217, 130, 43, 45); }"
					: "");
}

void MonitorDock::render_rows(const Snapshot &snap)
{
	std::set<std::string> wanted;
	for (const RowView &v : snap.rows)
		if (v.row != jbm::RowState::NeedsSetup && v.row != jbm::RowState::Hidden)
			wanted.insert(v.uuid);

	for (auto it = row_order_.begin(); it != row_order_.end();) {
		if (wanted.count(*it)) {
			++it;
			continue;
		}
		SourceRow *w = rows_.at(*it);
		rows_.erase(*it);
		rows_layout_->removeWidget(w);
		w->hide();
		w->deleteLater();
		it = row_order_.erase(it);
	}

	for (const RowView &v : snap.rows) {
		if (!wanted.count(v.uuid))
			continue;
		auto found = rows_.find(v.uuid);
		if (found == rows_.end()) {
			auto *w = new SourceRow(*controller_, v.uuid, [this] { request_render(); });
			const int at = sorted_index(row_order_, rows_, QString::fromStdString(v.name));
			rows_layout_->insertWidget(at, w);
			row_order_.insert(row_order_.begin() + at, v.uuid);
			found = rows_.emplace(v.uuid, w).first;
		}
		found->second->apply(v);
	}
}

void MonitorDock::render_needs(const Snapshot &snap)
{
	std::set<std::string> wanted;
	for (const RowView &v : snap.rows)
		if (v.row == jbm::RowState::NeedsSetup)
			wanted.insert(v.uuid);

	for (auto it = needs_order_.begin(); it != needs_order_.end();) {
		if (wanted.count(*it)) {
			++it;
			continue;
		}
		NeedsRow *w = needs_rows_.at(*it);
		needs_rows_.erase(*it);
		needs_layout_->removeWidget(w);
		w->hide();
		w->deleteLater();
		it = needs_order_.erase(it);
	}

	for (const RowView &v : snap.rows) {
		if (!wanted.count(v.uuid))
			continue;
		const QString name = QString::fromStdString(v.name);
		auto found = needs_rows_.find(v.uuid);
		if (found == needs_rows_.end()) {
			auto *w = new NeedsRow(v.uuid, name);
			const int at = sorted_index(needs_order_, needs_rows_, name);
			needs_layout_->insertWidget(at + 1, w); // index 0 is the hint
			needs_order_.insert(needs_order_.begin() + at, v.uuid);
			found = needs_rows_.emplace(v.uuid, w).first;
		}
		found->second->set_name(name);
	}

	needs_box_->setVisible(needs_count_ > 0);
	const QString count = count_text("Needs.Count", needs_count_);
	const QString arrow = QString::fromUtf8(needs_expanded_ ? "▾ " : "▸ ");
	const QString summary = arrow + jb_tr(needs_warning_ ? "Needs.Warning" : "Needs.Summary").arg(count);
	needs_summary_->setText(summary);
	needs_summary_->setAccessibleName(summary);
	// The one warning of this block; colour only, so it reads on either theme.
	needs_summary_->setStyleSheet(needs_warning_ ? "color: #e0a030;" : "");
}

namespace {

QPointer<MonitorDock> g_dock;

void show_dock()
{
	if (!g_dock)
		return;
	QWidget *w = g_dock->parentWidget() ? g_dock->parentWidget() : g_dock.data();
	w->show();
	w->raise();
}

// The dock is created hidden and floating; on the very first run it is shown once.
void on_frontend_event(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_FINISHED_LOADING)
		return;
	ModuleConfig cfg = config_load();
	if (cfg.dock_shown_once)
		return;
	show_dock();
	cfg.dock_shown_once = true;
	config_save(cfg);
}

} // namespace

void dock_create(Controller &controller, Router &router)
{
	auto *dock = new MonitorDock(controller, router);
	if (!obs_frontend_add_dock_by_id(kDockId, obs_module_text("Dock.Title"), dock)) {
		delete dock;
		return;
	}
	g_dock = dock;
	if (auto *action = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(obs_module_text("Menu.Action"))))
		QObject::connect(action, &QAction::triggered, dock, [] { show_dock(); });
	obs_frontend_add_event_callback(on_frontend_event, nullptr);
}

void dock_destroy()
{
	if (!g_dock) // OBS's window is gone, and with it the frontend callbacks
		return;
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	g_dock->detach();
	obs_frontend_remove_dock(kDockId); // OBS deletes the widget; null already when OBS's window is gone
}

void dock_changed()
{
	if (g_dock)
		g_dock->request_render();
}
