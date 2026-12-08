#include "ui/dock.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QAction>
#include <QCollator>
#include <QDesktopServices>
#include <QDialog>
#include <QDockWidget>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <set>

#include "obs/config.hpp"
#include "obs/router.hpp"
#include "ui/band.hpp"
#include "ui/source_row.hpp"

namespace {

constexpr const char *kDockId = "jeetbot_monitor_dock";
constexpr const char *kGuideUrl = "https://github.com/Underlor/jeetbot-plugin/blob/master/docs/guide-ru.md";
constexpr const char *kManualFixAnchor = "#как-настроить-вручную";
constexpr int kNarrowBelow = 300; // narrower than this, every row puts its slider on a second line
constexpr int kMeterMs = 33;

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

// The head of the sources not connected to OBS's audio: a quiet line on a faint fill; a click (Space, Enter) shows or
// hides the rows under it.
class NeedsHead : public QWidget {
public:
	std::function<void()> on_click;

	NeedsHead()
	{
		setFocusPolicy(Qt::TabFocus); // the frame of the focus for the keyboard, not after a click
		setCursor(Qt::PointingHandCursor);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		QColor fill = palette().color(QPalette::WindowText);
		fill.setAlpha(underMouse() ? 20 : 10);
		p.fillRect(rect(), fill);
		if (hasFocus()) {
			p.setPen(palette().color(QPalette::Highlight));
			p.drawRect(rect().adjusted(0, 0, -1, -2));
		}
		p.end();
		jb_paint_separator(this);
	}

	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && on_click)
			on_click();
	}

	void keyPressEvent(QKeyEvent *e) override
	{
		if ((e->key() == Qt::Key_Space || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) &&
		    on_click) {
			on_click();
			return;
		}
		QWidget::keyPressEvent(e);
	}

	void enterEvent(QEnterEvent *) override { update(); }
	void leaveEvent(QEvent *) override { update(); }
};

// "Why?": a few lines inside OBS, with the guide one click away. Window-modal, and gone with the dock.
void show_why(QWidget *parent)
{
	auto *dlg = new QDialog(parent);
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	dlg->setWindowTitle(jb_tr("Why.Title"));
	auto *col = new QVBoxLayout(dlg);
	col->setContentsMargins(12, 12, 12, 12);
	col->setSpacing(10);
	auto *text = new QLabel(jb_tr("Why.Text"));
	text->setWordWrap(true);
	text->setTextFormat(Qt::PlainText);
	col->addWidget(text);
	auto *buttons = new QHBoxLayout;
	auto *help = new QLabel(
		QString("<a href=\"%1\">%2</a>").arg(QString::fromUtf8(kGuideUrl), jb_tr("Why.Help").toHtmlEscaped()));
	help->setTextFormat(Qt::RichText);
	help->setOpenExternalLinks(true);
	auto *ok = new QPushButton(jb_tr("Why.Ok"));
	ok->setDefault(true);
	buttons->addWidget(help, 1);
	buttons->addWidget(ok);
	col->addLayout(buttons);
	QObject::connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
	dlg->setFixedWidth(300);
	dlg->open();
}

} // namespace

MonitorDock::MonitorDock(Controller &controller, Router &router)
	: QWidget(nullptr),
	  controller_(&controller),
	  router_(&router)
{
	const ModuleConfig cfg = config_load();
	heard_only_ = cfg.heard_only;
	needs_open_ = cfg.needs_open;

	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);

	band_ = new StatusBand;
	band_->on_act = [this](BandAct a) {
		on_band(a);
	};
	outer->addWidget(band_);
	build_menu();

	auto *scroll = new QScrollArea;
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	content_ = new QWidget;
	auto *col = new QVBoxLayout(content_);
	col->setContentsMargins(0, 0, 0, 0);
	col->setSpacing(0);
	scroll->setWidget(content_);
	outer->addWidget(scroll, 1);

	empty_ = new QLabel(jb_tr("Empty"));
	empty_->setEnabled(false);
	empty_->setAlignment(Qt::AlignCenter);
	empty_->setFixedHeight(36);
	col->addWidget(empty_);

	auto *rows = new QWidget;
	rows_layout_ = new QVBoxLayout(rows);
	rows_layout_->setContentsMargins(0, 0, 0, 0);
	rows_layout_->setSpacing(0);
	col->addWidget(rows);

	auto *needs_head = new NeedsHead;
	needs_head->on_click = [this] {
		toggle_needs();
	};
	needs_head_ = needs_head;
	needs_head_->setFixedHeight(24);
	auto *head = new QHBoxLayout(needs_head_);
	head->setContentsMargins(8, 0, 8, 1);
	needs_label_ = new ElidedLabel;
	QFont small = needs_label_->font();
	small.setPointSizeF(small.pointSizeF() * 11.0 / 12.0);
	needs_label_->setFont(small);
	head->addWidget(needs_label_);
	needs_head_->setVisible(false);
	col->addWidget(needs_head_);
	needs_box_ = new QWidget;
	needs_layout_ = new QVBoxLayout(needs_box_);
	needs_layout_->setContentsMargins(0, 0, 0, 0);
	needs_layout_->setSpacing(0);
	col->addWidget(needs_box_);
	col->addStretch(1);

	meters_ = new QTimer(this);
	meters_->setInterval(kMeterMs);
	connect(meters_, &QTimer::timeout, this, [this] { update_meters(); });
	meters_->start();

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
	meters_->stop();
}

// "⋯": what the band has no room for. Check again and Undo are one menu away, never one misclick away.
void MonitorDock::build_menu()
{
	auto *menu = new QMenu(band_->more());
	menu->setToolTipsVisible(true);
	menu_recheck_ = menu->addAction(jb_tr("Menu.Recheck"));
	menu_undo_ = menu->addAction(jb_tr("Menu.Undo"));
	menu->addSeparator();
	QAction *resync = menu->addAction(jb_tr("Menu.Resync"));
	resync->setToolTip(jb_tr("Menu.ResyncTip"));
	menu_heard_ = menu->addAction(jb_tr("Menu.HeardOnly"));
	menu_heard_->setCheckable(true);
	menu_heard_->setChecked(heard_only_);
	menu->addSeparator();
	QAction *help = menu->addAction(jb_tr("Menu.Help"));
	// Under "⋯", its right edge on the button's: it opens over the dock, never past its edge.
	connect(band_->more(), &QToolButton::clicked, this, [this, menu] {
		QToolButton *b = band_->more();
		menu->popup(b->mapToGlobal(QPoint(b->width() - menu->sizeHint().width(), b->height())));
	});

	connect(menu_recheck_, &QAction::triggered, this, [this] {
		if (router_)
			router_->recheck(
				true); // R56: the band then offers "Check" under its warning; nothing plays yet
	});
	connect(menu_undo_, &QAction::triggered, this, [this] { on_band(BandAct::Undo); });
	connect(resync, &QAction::triggered, this, [this] {
		if (controller_)
			controller_->resync();
	});
	connect(menu_heard_, &QAction::toggled, this, [this](bool on) {
		heard_only_ = on;
		ModuleConfig cfg = config_load();
		cfg.heard_only = on;
		config_save(cfg);
		render();
	});
	connect(help, &QAction::triggered, this, [] { open_guide(); });
}

void MonitorDock::on_band(BandAct a)
{
	if (!router_)
		return;
	Router &r = *router_;
	switch (a) {
	case BandAct::CheckSetup: // "Enable" starts with a check and moves monitoring only when it finds a leak
	case BandAct::Fix:
		r.route();
		break;
	case BandAct::Check:
		r.check();
		break;
	case BandAct::Why:
		show_why(this);
		break;
	case BandAct::WhatToDo:
		open_guide(kManualFixAnchor);
		break;
	case BandAct::Undo:
		r.undo();
		break;
	case BandAct::Play:
		r.play();
		break;
	case BandAct::Yes:
	case BandAct::No:
		r.answer(a == BandAct::Yes);
		break;
	case BandAct::CancelRecheck:
		r.recheck(false);
		break;
	case BandAct::None:
		break;
	}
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

void MonitorDock::resizeEvent(QResizeEvent *e)
{
	QWidget::resizeEvent(e);
	const bool narrow = width() < kNarrowBelow;
	if (narrow == narrow_)
		return;
	narrow_ = narrow;
	for (auto &kv : rows_)
		kv.second->set_narrow(narrow);
	render();
}

void MonitorDock::render()
{
	if (!controller_)
		return;
	const std::shared_ptr<const Snapshot> snap = controller_->snapshot();
	const QString dev = !snap->device_name.empty() ? QString::fromStdString(snap->device_name)
						       : QString::fromStdString(snap->device_id);
	const RoutingView &v = snap->routing;
	band_->show_view(v, dev);
	menu_recheck_->setEnabled(v.line == jbm::RoutingLine::Clean || v.line == jbm::RoutingLine::Routed);
	menu_undo_->setVisible(v.routed);
	render_rows(*snap);
	render_needs(*snap);
	empty_->setVisible(rows_.empty());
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

	const bool leak = snap.routing.line == jbm::RoutingLine::LeakFix ||
			  snap.routing.line == jbm::RoutingLine::LeakOnly;
	for (const RowView &v : snap.rows) {
		if (!wanted.count(v.uuid))
			continue;
		auto found = rows_.find(v.uuid);
		if (found == rows_.end()) {
			auto *w = new SourceRow(*controller_, v.uuid, [this] { request_render(); });
			w->set_narrow(narrow_);
			const int at = sorted_index(row_order_, rows_, QString::fromStdString(v.name));
			rows_layout_->insertWidget(at, w);
			row_order_.insert(row_order_.begin() + at, v.uuid);
			found = rows_.emplace(v.uuid, w).first;
		}
		found->second->apply(v, leak);
		found->second->setVisible(!heard_only_ || found->second->heard());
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
			needs_layout_->insertWidget(at, w);
			needs_order_.insert(needs_order_.begin() + at, v.uuid);
			found = needs_rows_.emplace(v.uuid, w).first;
		}
		found->second->set_name(name);
	}

	// R52, R53: always at the end of the list, folded into their line until it is clicked; amber when they may have
	// sound that no capture brings to the stream
	const int n = static_cast<int>(needs_rows_.size());
	needs_head_->setVisible(n > 0);
	needs_box_->setVisible(n > 0 && needs_open_);
	const QString head = jb_tr("Needs.Head").arg(n);
	needs_label_->setText(head);
	needs_label_->tail = QString(" ") + QChar(needs_open_ ? 0x25BE : 0x25B8); // ▾ open, ▸ folded
	needs_label_->color = snap.unrouted_unheard ? jb_amber() : jb_quiet(this);
	needs_label_->update();
	const QString tip = jb_tr(snap.unrouted_unheard ? "Needs.Warning" : "Needs.Hint");
	needs_head_->setToolTip(tip);
	needs_head_->setAccessibleName(head + ". " + tip);
}

void MonitorDock::toggle_needs()
{
	needs_open_ = !needs_open_;
	ModuleConfig cfg = config_load();
	cfg.needs_open = needs_open_;
	config_save(cfg);
	// Folding at the end of a scrolled list would shorten it and pull the line down under the pointer: the list keeps
	// its height until the pointer leaves the dock.
	if (!needs_open_)
		content_->setMinimumHeight(content_->height());
	render();
}

void MonitorDock::leaveEvent(QEvent *e)
{
	QWidget::leaveEvent(e);
	content_->setMinimumHeight(0);
}

// The meters: one timer for the dock, and only the rows on screen read their source's peak.
void MonitorDock::update_meters()
{
	if (!controller_ || !isVisible())
		return;
	for (auto &kv : rows_) {
		SourceRow *row = kv.second;
		if (row->isVisible() && !row->visibleRegion().isEmpty())
			row->set_peak(controller_->take_peak(kv.first));
	}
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
