#include "ui/band.hpp"

#include <util/platform.h>

#include <QHBoxLayout>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "obs/router.hpp"
#include "ui/source_row.hpp"

namespace {

constexpr int kSlotWide = 106;     // "Play signal" and "Again" share a slot: neither moves the buttons after it
constexpr int kSlotNo = 52;        // "No"
constexpr int kFrameMs = 33;       // the progress line
constexpr double kCheckTauS = 3.0; // a check has no known length: the line closes in on the end, never reaches it

// The accents of the icons: mid tones that read on dark and light themes.
const QColor kBlue(0x8f, 0xa8, 0xff);
const QColor kGreen(0x6c, 0xc2, 0x7a);

QColor neutral(const QPalette &pal)
{
	QColor c = pal.color(QPalette::WindowText);
	c.setAlpha(200);
	return c;
}

void dot(QPainter &p, qreal x, qreal y)
{
	p.drawLine(QPointF(x, y), QPointF(x, y + 0.4));
}

} // namespace

void paint_icon(QPainter &p, IconKind kind, const QRectF &r, const QPalette &pal)
{
	p.save();
	p.setRenderHint(QPainter::Antialiasing);
	p.translate(r.topLeft());
	p.scale(r.width() / 24.0, r.height() / 24.0);
	QColor c = neutral(pal);
	switch (kind) {
	case IconKind::Spin:
	case IconKind::Refresh:
	case IconKind::Ask:
		c = kBlue;
		break;
	case IconKind::Warn:
	case IconKind::Plug:
		c = jb_amber();
		break;
	case IconKind::Ok:
		c = kGreen;
		break;
	default:
		break;
	}
	p.setPen(QPen(c, kind == IconKind::Spin ? 2.4 : 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.setBrush(Qt::NoBrush);
	const QRectF circle(3, 3, 18, 18);
	switch (kind) {
	case IconKind::Info:
		p.drawEllipse(circle);
		p.drawLine(QPointF(12, 11), QPointF(12, 17));
		dot(p, 12, 7.5);
		break;
	case IconKind::Spin: {
		QPainterPath path(QPointF(12, 3));
		path.arcTo(circle, 90, 270);
		p.drawPath(path);
		break;
	}
	case IconKind::Warn: {
		const QPointF tri[] = {{12, 3.5}, {2.5, 20}, {21.5, 20}};
		p.drawPolygon(tri, 3);
		p.drawLine(QPointF(12, 10), QPointF(12, 14.5));
		dot(p, 12, 17.5);
		break;
	}
	case IconKind::Ok: {
		p.drawEllipse(circle);
		const QPointF tick[] = {{8, 12.5}, {10.8, 15.3}, {16.5, 9.5}};
		p.drawPolyline(tick, 3);
		break;
	}
	case IconKind::Live:
		p.drawEllipse(QPointF(12, 12), 2.5, 2.5);
		p.drawArc(QRectF(6, 6, 12, 12), 135 * 16, 90 * 16);
		p.drawArc(QRectF(6, 6, 12, 12), -45 * 16, 90 * 16);
		p.drawArc(QRectF(2, 2, 20, 20), 135 * 16, 90 * 16);
		p.drawArc(QRectF(2, 2, 20, 20), -45 * 16, 90 * 16);
		break;
	case IconKind::Refresh: {
		p.drawArc(QRectF(4, 4, 16, 16), 15 * 16, 140 * 16);
		p.drawArc(QRectF(4, 4, 16, 16), 195 * 16, 140 * 16);
		const QPointF a[] = {{4, 3.5}, {4, 8}, {8.5, 8}};
		const QPointF b[] = {{20, 20.5}, {20, 16}, {15.5, 16}};
		p.drawPolyline(a, 3);
		p.drawPolyline(b, 3);
		break;
	}
	case IconKind::Plug:
		p.drawArc(QRectF(4, 4, 16, 16), 180 * 16, -135 * 16);
		p.drawLine(QPointF(4, 12), QPointF(4, 15));
		p.drawRoundedRect(QRectF(3, 14, 4, 6), 1.5, 1.5);
		p.drawRoundedRect(QRectF(17, 14, 4, 6), 1.5, 1.5);
		p.drawLine(QPointF(3, 3), QPointF(21, 21));
		break;
	case IconKind::Ask: {
		p.drawEllipse(circle);
		QPainterPath q(QPointF(9.5, 9.5));
		q.arcTo(QRectF(9.4, 7, 5.2, 5.2), 180, -250);
		q.lineTo(12, 13.2);
		q.lineTo(12, 13.8);
		p.drawPath(q);
		dot(p, 12, 17);
		break;
	}
	case IconKind::Loud: {
		const QPointF cone[] = {{4, 9.5}, {7.5, 9.5}, {12, 5.5}, {12, 18.5}, {7.5, 14.5}, {4, 14.5}};
		p.drawPolygon(cone, 6);
		p.drawArc(QRectF(8.85, 8, 8, 8), int(48.6 * 16), int(-97.2 * 16));
		p.drawArc(QRectF(4.7, 4, 16, 16), int(43.4 * 16), int(-86.8 * 16));
		break;
	}
	}
	p.restore();
}

// The 14 px state icon of the first row.
class BandIcon : public QWidget {
public:
	IconKind kind = IconKind::Info;

	BandIcon() { setFixedSize(14, 14); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		paint_icon(p, kind, QRectF(0, 0, 14, 14), palette());
	}
};

// "Heard in: <device>": the label quiet, the device in the text colour, cut at the right edge.
class BandInfo : public QWidget {
public:
	QString label, device;

	BandInfo()
	{
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		setFixedHeight(20);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		const QFontMetrics fm = fontMetrics();
		const QString l = fm.elidedText(label, Qt::ElideRight, width());
		p.setPen(jb_quiet(this));
		p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, l);
		const int used = fm.horizontalAdvance(l);
		if (used >= width() || device.isEmpty())
			return;
		p.setPen(palette().color(QPalette::WindowText));
		p.drawText(rect().adjusted(used, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
			   fm.elidedText(device, Qt::ElideRight, width() - used));
	}
};

namespace {

// The band's colours of its own: the amber frame of a leak or a missing device (a transparent one otherwise, so the
// contents never move by a pixel), and the main button in the theme's highlight colour.
QString band_style(bool amber)
{
	return QString("#jbBand { border: 1px solid %1; background: %2; }"
		       "QPushButton[jbPrimary=\"true\"]:enabled { background-color: palette(highlight);"
		       " color: palette(highlighted-text); }"
		       "#jbBand QPushButton { padding: 0 9px; }"
		       "#jbMore:!hover:!pressed { background: transparent; border-color: transparent; }")
		.arg(amber ? "rgba(232, 176, 74, 140)" : "transparent",
		     amber ? "rgba(232, 176, 74, 20)" : "transparent");
}

QIcon dots_icon(const QPalette &pal)
{
	QPixmap pm(28, 28);
	pm.setDevicePixelRatio(2.0);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(neutral(pal));
	for (qreal x : {2.9, 7.0, 11.1})
		p.drawEllipse(QPointF(x, 7.0), 1.0, 1.0);
	return QIcon(pm);
}

const char *live_prefix(jbm::OutputKind k)
{
	switch (k) {
	case jbm::OutputKind::Stream:
		return "Band.Live.Stream";
	case jbm::OutputKind::Recording:
		return "Band.Live.Recording";
	case jbm::OutputKind::ReplayBuffer:
		return "Band.Live.ReplayBuffer";
	case jbm::OutputKind::Other:
		return "Band.Live.Output";
	case jbm::OutputKind::None:
		break;
	}
	return nullptr;
}

QString live_tr(jbm::OutputKind k, const char *suffix)
{
	return jb_tr((std::string(live_prefix(k)) + suffix).c_str());
}

struct Slot {
	BandAct act = BandAct::None;
	const char *key = nullptr;
	bool enabled = true;
	bool primary = false;
	int width = 0;
};

struct Spec {
	IconKind icon = IconKind::Info;
	QString head;
	Slot btn[3];
	QString hint, hint_tail;
	QString info, info_device, info_tip;
	bool amber = false;
	bool keep = false; // a check runs: the second row stays as it was, disabled
	bool ask_progress = false;
};

// Every routing line as the band shows it (R56, R57, R59-R66).
Spec spec_of(const RoutingView &v, const QString &device, bool narrow)
{
	using L = jbm::RoutingLine;
	const bool live = v.blocked_by != jbm::OutputKind::None;
	const QString sound2 = jb_tr(narrow ? "Band.Sound2.Short" : "Band.Sound2");
	const QString sound8 = jb_tr(narrow ? "Band.Sound8.Short" : "Band.Sound8");
	Spec s;
	switch (v.line) {
	case L::Unchecked:
		s.head = jb_tr("Band.Unchecked");
		s.btn[0] = {BandAct::CheckSetup, "Band.CheckSetup", !live, true};
		s.hint = sound8;
		break;
	case L::Hint:
		s.icon = IconKind::Refresh;
		s.head = jb_tr("Band.Hint");
		s.btn[0] = {BandAct::Check, "Band.Check", !live, true};
		s.hint = sound2;
		break;
	case L::Noisy:
		s.icon = IconKind::Loud;
		s.head = jb_tr("Band.Noisy").arg(QString::fromStdString(v.noisy_input));
		s.btn[0] = {BandAct::Check, "Band.Check", !live, true};
		s.hint = jb_tr("Band.NoisyHint");
		break;
	case L::Blocked:
		s.icon = IconKind::Live;
		s.head = live ? live_tr(v.blocked_by, ".Head") : QString();
		s.info = live ? live_tr(v.blocked_by, ".Info") : QString();
		break;
	case L::Checking:
		s.icon = IconKind::Spin;
		s.head = jb_tr("Band.Checking");
		s.keep = true;
		break;
	case L::Clean:
	case L::Routed:
		s.icon = IconKind::Ok;
		s.head = jb_tr("Band.Working");
		s.info = jb_tr("Band.HeardIn");
		s.info_device = v.line == L::Routed ? QString::fromStdString(v.route_device) : device;
		s.info_tip = s.info_device;
		if (v.stock_note)
			s.info_tip += "\n" + jb_tr("Band.StockNote");
		break;
	case L::Recheck:
		s.icon = IconKind::Refresh;
		s.head = jb_tr("Band.Recheck");
		s.btn[0] = {BandAct::Check, "Band.Check", !live, true};
		s.btn[1] = {BandAct::CancelRecheck, "Band.Cancel"};
		s.hint = live ? live_tr(v.blocked_by, ".Check") : sound2;
		break;
	case L::LeakFix:
		s.icon = IconKind::Warn;
		s.amber = true;
		s.head = jb_tr("Band.Leak");
		s.btn[0] = {BandAct::Fix, "Band.Fix", !live, true};
		s.btn[1] = {BandAct::Why, "Band.Why"};
		s.hint = live ? live_tr(v.blocked_by, ".Fix") : sound8;
		break;
	case L::LeakOnly:
		s.icon = IconKind::Warn;
		s.amber = true;
		s.head = jb_tr("Band.Leak");
		s.btn[0] = {BandAct::WhatToDo, "Band.WhatToDo"};
		s.btn[1] = {BandAct::Check, "Band.CheckAgain", !live};
		s.hint = live ? live_tr(v.blocked_by, ".Check") : jb_tr("Band.NoDevice");
		break;
	case L::Asking:
		s.icon = IconKind::Ask;
		if (!v.ask_answer) {
			s.head = jb_tr("Band.Ask");
			s.btn[0] = {BandAct::Play, "Band.Play", !live, true, kSlotWide};
			// the device is cut, never the sound warning after it
			const QString f = jb_tr("Band.AskHint");
			const int at = f.indexOf("%1");
			s.hint = at < 0 ? f : f.left(at) + QString::fromStdString(v.ask_device);
			s.hint_tail = at < 0 ? QString() : f.mid(at + 2);
		} else { // "Again" takes the slot of "Play signal"; "Yes" and "No" wait for the end of the signal
			s.head = jb_tr("Band.Heard");
			s.btn[0] = {BandAct::Play, "Band.Again", !live, false, kSlotWide};
			s.btn[1] = {BandAct::Yes, "Band.Yes", !v.ask_playing, true};
			s.btn[2] = {BandAct::No, "Band.No", !v.ask_playing, false, kSlotNo};
			s.ask_progress = !v.ask_playing && v.ask_deadline_ns != 0;
		}
		break;
	case L::Missing:
		s.icon = IconKind::Plug;
		s.amber = true;
		s.head = jb_tr("Band.Missing").arg(QString::fromStdString(v.route_device));
		s.btn[0] = {BandAct::Undo, "Band.Undo"}; // R64: also while live
		break;
	}
	return s;
}

} // namespace

StatusBand::StatusBand(QWidget *parent) : QFrame(parent)
{
	setObjectName("jbBand");
	setFixedHeight(kHeight);
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	setStyleSheet(band_style(false));

	auto *col = new QVBoxLayout(this);
	col->setContentsMargins(7, 4, 7, 4);
	col->setSpacing(4);

	auto *top = new QHBoxLayout;
	top->setSpacing(6);
	icon_ = new BandIcon;
	head_ = new ElidedLabel;
	QFont bold = head_->font();
	bold.setBold(true);
	head_->setFont(bold);
	more_ = new QToolButton;
	more_->setObjectName("jbMore");
	more_->setAutoRaise(true);
	more_->setFixedSize(22, 20);
	more_->setIcon(dots_icon(palette()));
	more_->setIconSize(QSize(14, 14));
	more_->setToolTip(jb_tr("Band.More"));
	more_->setAccessibleName(jb_tr("Band.More"));
	top->addWidget(icon_);
	top->addWidget(head_, 1);
	top->addWidget(more_);
	auto *topw = new QWidget;
	topw->setFixedHeight(20);
	topw->setLayout(top);
	top->setContentsMargins(0, 0, 0, 0);
	col->addWidget(topw);

	auto *bottom = new QHBoxLayout;
	bottom->setContentsMargins(0, 0, 0, 0);
	bottom->setSpacing(6);
	QFont small = font();
	small.setPointSizeF(small.pointSizeF() * 11.0 / 12.0);
	for (int i = 0; i < 3; i++) {
		auto *b = new QPushButton;
		b->setFixedHeight(24);
		b->setAutoDefault(true); // Enter presses it, as Space does
		b->setVisible(false);
		bottom->addWidget(b);
		buttons_[i] = b;
		connect(b, &QPushButton::clicked, this, [this, i] {
			if (on_act && acts_[i] != BandAct::None)
				on_act(acts_[i]);
		});
	}
	hint_ = new ElidedLabel;
	hint_->setFont(small);
	hint_->setAlignment(Qt::AlignRight);
	info_ = new BandInfo;
	info_->setVisible(false);
	bottom->addWidget(info_, 1);
	bottom->addWidget(hint_, 1);
	auto *bottomw = new QWidget;
	bottomw->setFixedHeight(24);
	bottomw->setLayout(bottom);
	col->addWidget(bottomw);

	progress_ = new QWidget(this);
	progress_->setAutoFillBackground(true);
	QPalette pp = progress_->palette();
	pp.setColor(QPalette::Window, palette().color(QPalette::Highlight));
	progress_->setPalette(pp);
	progress_->setVisible(false);

	timer_ = new QTimer(this);
	timer_->setInterval(kFrameMs);
	connect(timer_, &QTimer::timeout, this, [this] { place_progress(); });
}

void StatusBand::show_view(const RoutingView &v, const QString &device, bool narrow)
{
	const Spec s = spec_of(v, device, narrow);

	icon_->kind = s.icon;
	icon_->update();
	head_->setText(s.head);
	head_->setToolTip(s.head);
	setAccessibleName(s.head);

	if (s.amber != amber_ || !styled_) {
		amber_ = s.amber;
		styled_ = true;
		setStyleSheet(band_style(s.amber));
	}

	const bool was_checking = checking_;
	checking_ = s.keep;
	for (int i = 0; i < 3; i++) {
		QPushButton *b = buttons_[i];
		QString label;
		int width = 0;
		bool enabled = false, primary = false;
		if (s.keep) { // the buttons of the state the check started from, all disabled
			acts_[i] = BandAct::None;
			label = kept_.any ? kept_.label[i] : (i == 0 ? jb_tr("Band.CheckSetup") : QString());
			width = kept_.width[i];
		} else {
			acts_[i] = s.btn[i].act;
			label = s.btn[i].key ? jb_tr(s.btn[i].key) : QString();
			width = s.btn[i].width;
			enabled = s.btn[i].enabled;
			primary = s.btn[i].primary;
			kept_.label[i] = label;
			kept_.width[i] = width;
		}
		b->setText(label);
		b->setVisible(!label.isEmpty());
		b->setEnabled(enabled);
		if (width > 0) {
			// the slot of "Play signal" and "Again" fits the longer of the two, so "Yes" never moves under the pointer
			if (width == kSlotWide) {
				const QFontMetrics fm = b->fontMetrics();
				width = std::max({width, fm.horizontalAdvance(jb_tr("Band.Play")) + 22,
						  fm.horizontalAdvance(jb_tr("Band.Again")) + 22});
			} else {
				width = std::max(width, b->sizeHint().width());
			}
			b->setFixedWidth(width);
		} else {
			b->setMaximumWidth(QWIDGETSIZE_MAX);
			b->setMinimumWidth(b->sizeHint().width()); // cut neither: the hint gives way
		}
		if (b->property("jbPrimary").toBool() != primary) {
			b->setProperty("jbPrimary", primary);
			b->style()->unpolish(b);
			b->style()->polish(b);
		}
	}
	QString hint = s.keep ? (kept_.any ? kept_.hint : jb_tr(narrow ? "Band.Sound8.Short" : "Band.Sound8")) : s.hint;
	QString tail = s.keep ? kept_.hint_tail : s.hint_tail;
	if (!s.keep) {
		kept_.hint = s.hint;
		kept_.hint_tail = s.hint_tail;
		kept_.any = true;
	}
	hint_->setText(hint);
	hint_->tail = tail;
	hint_->setToolTip(hint + tail);
	hint_->update();
	hint_->setVisible(s.info.isEmpty());
	info_->label = s.info;
	info_->device = s.info_device;
	info_->setToolTip(s.info_tip);
	info_->setVisible(!s.info.isEmpty());
	info_->update();

	// The progress line: a check from its start; a question from now to its deadline.
	Progress prog = Progress::None;
	if (s.keep) {
		prog = Progress::Checking;
		if (!was_checking)
			prog_from_ns_ = os_gettime_ns();
	} else if (s.ask_progress) {
		prog = Progress::Ask;
		if (prog_to_ns_ != v.ask_deadline_ns) {
			prog_to_ns_ = v.ask_deadline_ns;
			prog_from_ns_ = v.ask_deadline_ns - uint64_t(Router::kAskSeconds) * 1000000000ull;
		}
	}
	if (prog != Progress::Ask)
		prog_to_ns_ = 0;
	prog_ = prog;
	if (prog_ == Progress::None)
		timer_->stop();
	else if (!timer_->isActive())
		timer_->start();
	place_progress();
}

void StatusBand::resizeEvent(QResizeEvent *e)
{
	QFrame::resizeEvent(e);
	place_progress();
}

void StatusBand::place_progress()
{
	if (prog_ == Progress::None) {
		progress_->setVisible(false);
		return;
	}
	const uint64_t now = os_gettime_ns();
	double frac = 0;
	if (prog_ == Progress::Checking) {
		const double t = double(now - prog_from_ns_) / 1e9;
		frac = 1.0 - std::exp(-t / kCheckTauS);
	} else if (prog_to_ns_ > prog_from_ns_) { // what is left of the 30 s
		frac = now >= prog_to_ns_ ? 0.0 : double(prog_to_ns_ - now) / double(prog_to_ns_ - prog_from_ns_);
	}
	frac = std::clamp(frac, 0.0, 1.0);
	progress_->setGeometry(0, height() - 2, int(std::lround(width() * frac)), 2);
	progress_->setVisible(true);
	progress_->raise();
}
