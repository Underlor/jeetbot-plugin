#include "ui/source_row.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QAction>
#include <QActionGroup>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>

#include "core/gain.hpp"
#include "ui/band.hpp"

namespace {

constexpr int kSliderSteps = 10000;
constexpr float kKeyStepDb = 0.1f;   // an arrow key
constexpr float kPageStepDb = 1.0f;  // Page Up / Page Down, and one notch of the wheel
constexpr float kMeterFallDb = 1.2f; // per frame of the dock's meter timer (33 ms): about 36 dB a second
// The value cell is 80 px, or as wide as the longest value in this locale and font needs: a cut "as in stream" would
// say nothing. The name gives the room back: 96 px in a dock of 340, less while the scroll bar or a warning sign is
// shown, down to 56 px, so that the value cell is never pushed past the dock's edge.
constexpr int kSliderW = 112, kValueW = 80, kNameMinW = 56;
const QColor kMeterGreen(0x5d, 0xbb, 0x63);

// The level slider. The wheel changes it only while it has focus (as OBS's mixer sliders do), so that scrolling
// the list never moves a level. Keys and the wheel step in dB: a step of the slider position rounds back to the
// same 0.1 dB near the top of the OBS curve and would do nothing there.
class LevelSlider : public QSlider {
public:
	std::function<void(float)> on_step;

	LevelSlider() : QSlider(Qt::Horizontal) { setFocusPolicy(Qt::StrongFocus); }

protected:
	void wheelEvent(QWheelEvent *e) override
	{
		if (!hasFocus()) {
			e->ignore(); // the dock's scroll area gets it
			return;
		}
		const int notches = e->angleDelta().y() / 120;
		if (notches != 0 && on_step)
			on_step(static_cast<float>(notches) * kPageStepDb);
		e->accept();
	}

	void keyPressEvent(QKeyEvent *e) override
	{
		float delta = 0;
		switch (e->key()) {
		case Qt::Key_Right:
		case Qt::Key_Up:
			delta = kKeyStepDb;
			break;
		case Qt::Key_Left:
		case Qt::Key_Down:
			delta = -kKeyStepDb;
			break;
		case Qt::Key_PageUp:
			delta = kPageStepDb;
			break;
		case Qt::Key_PageDown:
			delta = -kPageStepDb;
			break;
		default:
			QSlider::keyPressEvent(e);
			return;
		}
		if (on_step)
			on_step(delta);
		e->accept();
	}
};

// The small amber sign in front of a name; its tooltip says what it warns about.
class WarnMark : public QWidget {
public:
	WarnMark() { setFixedSize(12, 12); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		paint_icon(p, IconKind::Warn, QRectF(0, 0, 12, 12), palette());
	}
};

QString display_db(float db)
{
	QString s = QString::fromStdString(jbm::format_db(db));
	s.replace('-', QChar(0x2212)); // a real minus sign, as the mixer shows it
	return jb_tr("Row.Level").arg(s);
}

} // namespace

// The "for me" level, 2 px under the slider's groove: where the sound of the source is now, at the level for me.
class LevelMeter : public QWidget {
public:
	float frac = 0;

	LevelMeter() { setFixedHeight(2); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		QColor track = palette().color(QPalette::WindowText);
		track.setAlpha(28);
		p.fillRect(rect(), track);
		if (frac > 0)
			p.fillRect(QRectF(0, 0, width() * frac, height()), kMeterGreen);
	}
};

// The value of a row: "−12.0 dB", "as in stream" or "paused", with ▾; a click opens its menu. Flat, right-aligned.
class ValueButton : public QToolButton {
public:
	QColor color;

	ValueButton()
	{
		setAutoRaise(true);
		setPopupMode(QToolButton::InstantPopup);
		setFixedSize(kValueW, 22);
		QFont small = font();
		small.setPointSizeF(small.pointSizeF() * 11.0 / 12.0);
		setFont(small);
	}

protected:
	void keyPressEvent(QKeyEvent *e) override
	{
		if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
			showMenu();
			return;
		}
		QToolButton::keyPressEvent(e);
	}

	void paintEvent(QPaintEvent *) override
	{
		QStylePainter p(this);
		if (underMouse() || isDown() ||
		    hasFocus()) { // flat: the theme's button only under the pointer or the focus
			QStyleOptionToolButton opt;
			initStyleOption(&opt);
			opt.text.clear();
			opt.icon = QIcon();
			opt.features &= ~(QStyleOptionToolButton::HasMenu | QStyleOptionToolButton::MenuButtonPopup);
			p.drawComplexControl(QStyle::CC_ToolButton, opt);
		}

		const QRect r = rect().adjusted(3, 0, -3, 0);
		const int arrow = 8;
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(jb_quiet(this));
		const qreal ax = r.right() - arrow + 1, ay = r.center().y() - 2;
		const QPointF tri[] = {{ax, ay}, {ax + arrow - 1, ay}, {ax + (arrow - 1) / 2.0, ay + 4}};
		p.drawPolygon(tri, 3);
		p.setPen(color.isValid() ? color : palette().color(QPalette::ButtonText));
		const QRect tr = r.adjusted(0, 0, -(arrow + 3), 0);
		p.drawText(tr, Qt::AlignRight | Qt::AlignVCenter,
			   fontMetrics().elidedText(text(), Qt::ElideRight, tr.width()));
	}
};

QString jb_tr(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QColor jb_quiet(const QWidget *w)
{
	return w->palette().color(QPalette::Disabled, QPalette::WindowText);
}

QColor jb_amber()
{
	return QColor(0xe8, 0xb0, 0x4a);
}

void jb_paint_separator(QWidget *w)
{
	QPainter p(w);
	QColor c = w->palette().color(QPalette::WindowText);
	c.setAlpha(24);
	p.fillRect(QRect(0, w->height() - 1, w->width(), 1), c);
}

ElidedLabel::ElidedLabel(QWidget *parent) : QLabel(parent)
{
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	setTextFormat(Qt::PlainText);
}

QSize ElidedLabel::minimumSizeHint() const
{
	return QSize(0, QLabel::minimumSizeHint().height());
}

void ElidedLabel::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	if (color.isValid())
		p.setPen(color);
	const Qt::Alignment h = alignment() & Qt::AlignHorizontal_Mask;
	const QFontMetrics fm = fontMetrics();
	const int room = std::max(0, width() - fm.horizontalAdvance(tail));
	const QString t = short_text.isEmpty() || fm.horizontalAdvance(text()) <= room ? text() : short_text;
	const QString shown = fm.elidedText(t, Qt::ElideRight, room);
	// a text cut to nothing takes the separator before the tail with it: "тихо, 2 с", not "· тихо, 2 с"
	const bool gone = shown.isEmpty() || shown == QString(QChar(0x2026));
	const QString sep = QStringLiteral(" · ");
	p.drawText(rect(), static_cast<int>(h ? h : Qt::AlignLeft) | Qt::AlignVCenter,
		   gone && tail.startsWith(sep) ? tail.mid(sep.size()) : shown + tail);
}

void open_properties(const std::string &uuid)
{
	obs_source_t *src = obs_get_source_by_uuid(uuid.c_str());
	if (!src)
		return;
	obs_frontend_open_source_properties(src);
	obs_source_release(src);
}

SourceRow::SourceRow(Controller &controller, const std::string &uuid, std::function<void()> after_action,
		     QWidget *parent)
	: QWidget(parent),
	  controller_(controller),
	  uuid_(uuid),
	  after_action_(std::move(after_action))
{
	tick_ = new QCheckBox;
	tick_->setFixedWidth(16); // the indicator alone: the name is the label
	tick_->setToolTip(jb_tr("Row.TickTip"));
	warn_ = new WarnMark;
	warn_->setVisible(false);
	name_ = new ElidedLabel;
	name_->setMinimumWidth(kNameMinW);

	cell_ = new QWidget;
	auto *cell = new QVBoxLayout(cell_);
	cell->setContentsMargins(0, 0, 0, 0);
	cell->setSpacing(0);
	auto *slider = new LevelSlider;
	slider_ = slider;
	slider_->setRange(0, kSliderSteps);
	slider_->setSingleStep(kSliderSteps / 1000); // 0.1 dB near the top of the OBS curve
	slider_->setPageStep(kSliderSteps / 20);
	slider_->setFixedHeight(16);
	meter_ = new LevelMeter;
	only_ = new ElidedLabel;
	QFont small = font();
	small.setPointSizeF(small.pointSizeF() * 11.0 / 12.0);
	only_->setFont(small);
	only_->setText(jb_tr("Row.StockOnly"));
	only_->setVisible(false);
	cell->addWidget(slider_);
	cell->addWidget(meter_);
	cell->addWidget(only_);
	cell_->setFixedSize(kSliderW, 18);

	value_ = new ValueButton;
	{
		value_->ensurePolished(); // the theme's font, which the text is drawn in
		const QFontMetrics fm = value_->fontMetrics();
		int need = fm.horizontalAdvance(display_db(-30.0f));
		for (const char *key : {"Row.Stock", "Row.Paused"})
			need = std::max(need, fm.horizontalAdvance(jb_tr(key)));
		value_->setFixedWidth(
			std::max(kValueW, need + 18)); // the padding, the arrow and its gap, a pixel to spare
	}
	auto *menu = new QMenu(value_);
	auto *group = new QActionGroup(menu);
	own_ = menu->addAction(jb_tr("Row.Own"));
	stock_ = menu->addAction(jb_tr("Row.AsStream"));
	for (QAction *a : {own_, stock_}) {
		a->setCheckable(true);
		group->addAction(a);
	}
	value_->setMenu(menu);
	value_->setToolTip(jb_tr("Row.ValueTip"));
	QSizePolicy keep = value_->sizePolicy();
	keep.setRetainSizeWhenHidden(true);
	value_->setSizePolicy(keep);

	auto *col = new QVBoxLayout(this);
	col->setSpacing(0);
	auto *line1 = new QHBoxLayout;
	line1->setContentsMargins(0, 0, 0, 0);
	line1->setSpacing(4);
	line1->addWidget(tick_);
	line1->addWidget(warn_);
	line1->addWidget(name_, 1);
	line1->addWidget(cell_);
	line1->addWidget(value_);
	auto *line2 = new QHBoxLayout;
	line2->setContentsMargins(0, 0, 0, 0);
	line2->setSpacing(0);
	line2->addSpacing(19); // under the name
	col->addLayout(line1);
	col->addLayout(line2);
	set_narrow(false);

	connect(tick_, &QCheckBox::clicked, this, [this] {
		jbm::UserAction a;
		if (view_.row == jbm::RowState::OwnMuted) { // the tick is "heard": muted for me is not ticked
			a.kind = jbm::UserAction::SetMuted;
			a.muted = false;
		} else {
			a.kind = jbm::UserAction::ToggleEar;
		}
		act(a);
	});
	connect(own_, &QAction::triggered, this, [this] {
		jbm::UserAction a;
		switch (view_.row) {
		case jbm::RowState::Off:
			a.kind = jbm::UserAction::ToggleEar; // R2
			break;
		case jbm::RowState::Stock:
			a.kind = jbm::UserAction::SetLevel; // R3, at the level it shows
			a.db = view_.shown_db;
			break;
		case jbm::RowState::OwnMuted:
			a.kind = jbm::UserAction::SetMuted;
			a.muted = false;
			break;
		default:
			if (after_action_)
				after_action_(); // already own: the check mark comes back
			return;
		}
		act(a);
	});
	connect(stock_, &QAction::triggered, this, [this] {
		jbm::UserAction a;
		a.kind = jbm::UserAction::UseStock; // R5
		act(a);
	});
	slider->on_step = [this](float delta_db) {
		step_level(delta_db);
	};
	// apply() blocks this signal, so what arrives here is the user dragging or jumping (Home, End).
	connect(slider_, &QSlider::valueChanged, this, [this](int v) {
		float db = jbm::pos_to_db(static_cast<float>(v) / kSliderSteps);
		if (std::isfinite(db))
			db = std::round(db * 10.0f) / 10.0f;
		jbm::UserAction a;
		a.kind = jbm::UserAction::SetLevel;
		a.db = db;
		act(a);
	});
}

void SourceRow::act(const jbm::UserAction &a)
{
	controller_.user_action(uuid_, a);
	if (after_action_)
		after_action_();
}

void SourceRow::step_level(float delta_db)
{
	const float db = std::round(jbm::clamp_db(view_.shown_db + delta_db) * 10.0f) / 10.0f + 0.0f; // never -0.0
	jbm::UserAction a;
	a.kind = jbm::UserAction::SetLevel;
	a.db = db;
	act(a);
}

void SourceRow::set_narrow(bool on)
{
	narrow_ = on;
	auto *col = static_cast<QVBoxLayout *>(layout());
	auto *line1 = static_cast<QHBoxLayout *>(col->itemAt(0)->layout());
	auto *line2 = static_cast<QHBoxLayout *>(col->itemAt(1)->layout());
	line1->removeWidget(cell_);
	line2->removeWidget(cell_);
	if (on) {
		cell_->setMinimumWidth(0);
		cell_->setMaximumWidth(QWIDGETSIZE_MAX);
		line2->addWidget(cell_, 1);
		col->setContentsMargins(6, 3, 6, 0);
		setFixedHeight(kNarrowHeight);
	} else {
		cell_->setFixedWidth(kSliderW);
		line1->insertWidget(line1->indexOf(value_), cell_);
		col->setContentsMargins(6, 0, 6, 1);
		setFixedHeight(kHeight);
	}
}

bool SourceRow::heard() const
{
	return view_.row != jbm::RowState::Off && view_.row != jbm::RowState::OwnMuted;
}

void SourceRow::apply(const RowView &v, bool leak)
{
	view_ = v;
	name_text_ = QString::fromStdString(v.name);
	name_->setText(name_text_);
	name_->setToolTip(name_text_);
	tick_->setAccessibleName(name_text_);
	slider_->setAccessibleName(name_text_);

	const bool only = v.row == jbm::RowState::StockOnly; // R7: OBS's "Monitor Only", read-only here
	{
		QSignalBlocker block(tick_);
		tick_->setChecked(heard());
	}
	tick_->setEnabled(!only);
	const bool off = !heard();
	name_->color = off || only ? jb_quiet(this) : QColor();
	name_->update();

	// R50, R65: one sign in front of the name; the stream doubling is the louder of the two
	const bool twice = leak && v.row == jbm::RowState::Stock;
	warn_->setVisible(twice || v.am_filter);
	const QString warn_tip = jb_tr(twice ? "Row.Twice" : "Row.AudioMonitorHint");
	warn_->setToolTip(warn_tip);
	warn_->setAccessibleName(warn_tip);

	slider_->setVisible(!only);
	meter_->setVisible(!only);
	only_->setVisible(only);
	slider_->setEnabled(v.can_enter_own);
	if (!slider_->isSliderDown()) { // a drag in progress is the user's, not the snapshot's
		QSignalBlocker block(slider_);
		slider_->setValue(static_cast<int>(std::lround(jbm::db_to_pos(v.shown_db) * kSliderSteps)));
	}

	QString text, tip = jb_tr("Row.ValueTip");
	QColor color;
	switch (v.row) {
	case jbm::RowState::Stock:
		text = jb_tr("Row.Stock");
		color = palette().color(QPalette::WindowText);
		color.setAlpha(200);
		break;
	case jbm::RowState::OwnBlocked: // R31, R61: ticked under a leak, it plays after "Fix"
		text = jb_tr("Row.Paused");
		tip = jb_tr("Row.PausedTip");
		color = jb_amber();
		break;
	case jbm::RowState::Own:
		text = display_db(v.shown_db);
		break;
	default:
		text = display_db(v.shown_db);
		color = jb_quiet(this);
		break;
	}
	value_->setVisible(!only);
	value_->setText(text);
	value_->color = color;
	value_->setToolTip(tip);
	value_->setAccessibleName(name_text_ + ": " + text);
	value_->update();
	{
		QSignalBlocker b1(own_), b2(stock_);
		own_->setChecked(v.row == jbm::RowState::Own || v.row == jbm::RowState::OwnMuted ||
				 v.row == jbm::RowState::OwnBlocked);
		stock_->setChecked(v.row == jbm::RowState::Stock);
	}
	own_->setEnabled(v.row != jbm::RowState::Stock || v.can_enter_own);

	if (v.row != jbm::RowState::Own && meter_->frac > 0) { // only an own level has a meter
		meter_db_ = -INFINITY;
		meter_->frac = 0;
		meter_->update();
	}
}

void SourceRow::set_peak(float peak)
{
	float db = -INFINITY;
	if (view_.row == jbm::RowState::Own && peak > 0)
		db = 20.0f * std::log10(peak) + view_.shown_db;
	db = std::max(db, meter_db_ - kMeterFallDb);
	if (db == meter_db_ || (!std::isfinite(db) && !std::isfinite(meter_db_)))
		return;
	meter_db_ = db;
	const float frac = std::isfinite(db) ? jbm::db_to_pos(std::min(db, 0.0f)) : 0.0f;
	if (std::fabs(frac - meter_->frac) < 0.002f)
		return;
	meter_->frac = frac;
	meter_->update();
}

void SourceRow::paintEvent(QPaintEvent *)
{
	jb_paint_separator(this);
}

NeedsRow::NeedsRow(const std::string &uuid, const QString &name, QWidget *parent) : QWidget(parent)
{
	setFixedHeight(SourceRow::kHeight);
	auto *label = new ElidedLabel;
	name_ = label;
	name_->color = jb_quiet(this);
	auto *connect_button = new QPushButton(jb_tr("Needs.Connect"));
	connect_button->setAutoDefault(true); // Enter presses it, as Space does
	connect_button->setFixedHeight(22);
	// as wide as its word, at the right edge: the name takes the rest
	connect_button->setStyleSheet("QPushButton { min-width: 0; padding: 0 8px; }");
	connect_button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	connect_button->setToolTip(jb_tr("Needs.Hint"));

	auto *row = new QHBoxLayout(this);
	row->setContentsMargins(25, 0, 6, 1);
	row->setSpacing(6);
	row->addWidget(name_, 1);
	row->addWidget(connect_button);
	set_name(name);

	connect(connect_button, &QPushButton::clicked, this, [uuid] { open_properties(uuid); });
}

void NeedsRow::set_name(const QString &name)
{
	name_text_ = name;
	name_->setText(name);
	name_->setToolTip(name);
}

void NeedsRow::paintEvent(QPaintEvent *)
{
	jb_paint_separator(this);
}
