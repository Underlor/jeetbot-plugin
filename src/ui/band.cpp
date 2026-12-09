#include "ui/band.hpp"

#include <obs-module.h>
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
constexpr int kRowSpacing = 6;     // between the buttons and the hint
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

// "Heard in: <device>": the label quiet, the device in the text colour, cut in the middle.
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
			   fm.elidedText(device, Qt::ElideMiddle, width() - used));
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

// What a device is called first: Windows names an endpoint "Type (Product)", and a bare type word says little, so
// "Наушники (Arctis Nova Pro Wireless)" is "Arctis Nova Pro Wireless". A name of its own before the brackets stays:
// "SteelSeries Sonar - Gaming (SteelSeries Sonar Virtual Audio Device)" is "SteelSeries Sonar - Gaming".
QString friendly_device(const QString &name)
{
	if (!name.endsWith(')'))
		return name;
	int depth = 0, open = -1;
	for (int i = int(name.size()) - 1; i >= 0 && open < 0; i--) {
		if (name[i] == ')')
			depth++;
		else if (name[i] == '(' && --depth == 0)
			open = i;
	}
	const QString type = open > 0 ? name.left(open).trimmed() : QString();
	if (type.isEmpty())
		return name;
	if (type.count(' ') >= 2)
		return type;
	const QString product = name.mid(open + 1, name.size() - open - 2).trimmed();
	return product.isEmpty() ? name : product;
}

struct Slot {
	BandAct act = BandAct::None;
	const char *key = nullptr;
	bool enabled = true;
	bool primary = false;
	int width = 0;
	bool short_always = false; // the short label at any width (the full one stays in the tooltip)
	bool short_last = false;   // the short label only where the sound warning itself would be cut
};

struct Spec {
	IconKind icon = IconKind::Info;
	QString head, head_short; // the short one where the full one does not fit
	QString head_tip;         // "" for the full head
	Slot btn[3];
	QString hint, hint_short, hint_tail, hint_tip;
	QString info, info_device, info_tip;
	bool amber = false;
	bool keep = false; // a check runs: the second row stays as it was, disabled
	bool ask_progress = false;
};

void set_head(Spec &s, const char *key)
{
	s.head = jb_tr(key);
	s.head_short = jb_tr((std::string(key) + ".Short").c_str());
}

void set_hint(Spec &s, const char *key)
{
	s.hint = jb_tr(key);
	s.hint_short = jb_tr((std::string(key) + ".Short").c_str());
}

// A note that gives way, then the sound warning of the button beside it, which never does: "другого нет · тихо, 2 с".
void set_note_and_sound(Spec &s, const char *note, const char *sound)
{
	set_hint(s, note);
	s.hint_tail = " · " + jb_tr((std::string(sound) + ".Short").c_str());
	s.hint_tip = s.hint + " · " + jb_tr(sound);
}

// The short label of a button where the locale has one ("<key>.Short"), else empty.
QString short_label(const char *key)
{
	const char *out = nullptr;
	return key && obs_module_get_string((std::string(key) + ".Short").c_str(), &out) ? QString::fromUtf8(out)
											 : QString();
}

// Every routing line as the band shows it (R56, R57, R59-R66).
Spec spec_of(const RoutingView &v, const QString &device)
{
	using L = jbm::RoutingLine;
	const bool live = v.blocked_by != jbm::OutputKind::None;
	Spec s;
	switch (v.line) {
	case L::Unchecked:
		s.btn[0] = {BandAct::CheckSetup, "Band.CheckSetup", !live, true};
		if (v.untested_input.empty()) {
			set_head(s, "Band.Unchecked");
			set_hint(s, "Band.Sound8");
			break;
		}
		{ // R59: the last check could not hear this input; the head names it and the tooltip says what to do
			const QString name = QString::fromStdString(v.untested_input);
			const std::string why = v.untested_filter ? "Band.UntestedFilter" : "Band.UntestedTime";
			set_head(s, why.c_str());
			s.head = s.head.arg(name);
			s.head_tip = jb_tr((why + ".Tip").c_str()).arg(name);
			if (v.untested_filter)
				set_note_and_sound(s, "Band.UntestedFilterHint", "Band.Sound8");
			else
				set_hint(s, "Band.Sound8");
		}
		break;
	case L::Hint:
		s.icon = IconKind::Refresh;
		set_head(s, "Band.Hint");
		s.btn[0] = {BandAct::Check, "Band.Check", !live, true};
		set_hint(s, "Band.Sound2");
		break;
	case L::Noisy:
		s.icon = IconKind::Loud;
		set_head(s, "Band.Noisy");
		s.head = s.head.arg(QString::fromStdString(v.noisy_input));
		s.btn[0] = {BandAct::Check, "Band.Check", !live, true};
		set_note_and_sound(s, "Band.NoisyHint", "Band.Sound2");
		break;
	case L::Blocked:
		s.icon = IconKind::Live;
		s.head = live ? live_tr(v.blocked_by, ".Head") : QString();
		s.head_short = live ? live_tr(v.blocked_by, ".Head.Short") : QString();
		s.info = live ? live_tr(v.blocked_by, ".Info") : QString();
		break;
	case L::Checking:
		s.icon = IconKind::Spin;
		s.head = jb_tr("Band.Checking");
		s.keep = true;
		break;
	case L::Clean:
	case L::Routed: {
		s.icon = IconKind::Ok;
		set_head(s, "Band.Working");
		s.info = jb_tr("Band.HeardIn");
		const QString full = v.line == L::Routed ? QString::fromStdString(v.route_device) : device;
		s.info_device = friendly_device(full);
		s.info_tip = full;
		if (v.stock_note)
			s.info_tip += "\n" + jb_tr("Band.StockNote");
		break;
	}
	case L::Recheck:
		s.icon = IconKind::Refresh;
		set_head(s, "Band.Recheck");
		s.btn[0] = {BandAct::Check, "Band.Check", !live, true};
		s.btn[1] = {BandAct::CancelRecheck, "Band.Cancel"};
		if (live)
			s.hint = live_tr(v.blocked_by, ".Check");
		else
			set_hint(s, "Band.Sound2");
		break;
	case L::LeakFix:
		s.icon = IconKind::Warn;
		s.amber = true;
		set_head(s, "Band.Leak");
		s.btn[0] = {BandAct::Fix, "Band.Fix", !live, true};
		s.btn[1] = {BandAct::Why, "Band.Why"};
		s.btn[1].short_always = live; // "?": the live hint needs the room
		if (live) {
			s.hint = live_tr(v.blocked_by, ".Fix");
			s.hint_short = live_tr(v.blocked_by, ".Fix.Short");
		} else {
			set_hint(s, "Band.Sound8");
		}
		break;
	case L::LeakOnly:
		s.icon = IconKind::Warn;
		s.amber = true;
		set_head(s, "Band.Leak");
		s.btn[0] = {BandAct::WhatToDo, "Band.WhatToDo"};
		s.btn[0].short_last = true; // "?" in a narrow dock, so that "тихо, 2 с" stays
		s.btn[1] = {BandAct::Check, "Band.CheckAgain", !live};
		if (live)
			s.hint = live_tr(v.blocked_by, ".Check");
		else
			set_note_and_sound(s, "Band.NoDevice", "Band.Sound2");
		break;
	case L::Asking:
		s.icon = IconKind::Ask;
		if (!v.ask_answer) {
			set_head(s, "Band.Ask");
			s.btn[0] = {BandAct::Play, "Band.Play", !live, true, kSlotWide};
			// the device is cut, never the sound warning after it
			const QString f = jb_tr("Band.AskHint");
			const int at = f.indexOf("%1");
			const QString dev = QString::fromStdString(v.ask_device);
			s.hint = at < 0 ? f : f.left(at) + friendly_device(dev);
			s.hint_tail = at < 0 ? QString() : f.mid(at + 2);
			s.hint_tip = at < 0 ? f : QString(f).replace("%1", dev);
		} else { // "Again" takes the slot of "Play signal"; "Yes" and "No" wait for the end of the signal
			set_head(s, "Band.Heard");
			s.btn[0] = {BandAct::Play, "Band.Again", !live, false, kSlotWide};
			s.btn[1] = {BandAct::Yes, "Band.Yes", !v.ask_playing, true};
			s.btn[2] = {BandAct::No, "Band.No", !v.ask_playing, false, kSlotNo};
			s.ask_progress = !v.ask_playing && v.ask_deadline_ns != 0;
		}
		break;
	case L::Missing:
		s.icon = IconKind::Plug;
		s.amber = true;
		set_head(s, "Band.Missing");
		s.head = s.head.arg(QString::fromStdString(v.route_device));
		s.btn[0] = {BandAct::Undo, "Band.Undo"}; // R64: also while live
		break;
	case L::UndoFailed: { // R64: OBS did not take the device; nothing changed, "Undo" can be pressed again
		const QString dev = QString::fromStdString(v.undo_device);
		s.icon = IconKind::Warn;
		s.amber = true;
		set_head(s, "Band.UndoFailed");
		s.head = s.head.arg(dev);
		s.head_tip = jb_tr("Band.UndoFailed.Tip").arg(dev);
		s.btn[0] = {BandAct::Undo, "Band.Undo"};
		break;
	}
	}
	// a moved setup under a line that asks for a check still says where monitoring was moved to
	if (!v.route_device.empty() && s.info.isEmpty() && v.line != L::Missing && v.line != L::UndoFailed)
		s.head_tip = (s.head_tip.isEmpty() ? s.head : s.head_tip) + "\n" + jb_tr("Band.HeardIn") +
			     QString::fromStdString(v.route_device);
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
	bottom->setSpacing(kRowSpacing);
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
	row_ = new QWidget;
	row_->setFixedHeight(24);
	row_->setLayout(bottom);
	col->addWidget(row_);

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

void StatusBand::show_view(const RoutingView &v, const QString &device)
{
	const Spec s = spec_of(v, device);

	icon_->kind = s.icon;
	icon_->update();
	head_->setText(s.head);
	head_->short_text = s.head_short;
	head_->update();
	head_->setToolTip(s.head_tip.isEmpty() ? s.head : s.head_tip);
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
		QString label, label_short;
		int width = 0;
		bool enabled = false, primary = false, short_always = false, short_last = false;
		if (s.keep) { // the buttons of the state the check started from, all disabled
			acts_[i] = BandAct::None;
			const bool first = !kept_.any && i == 0;
			label = kept_.any ? kept_.label[i] : (first ? jb_tr("Band.CheckSetup") : QString());
			label_short = kept_.any ? kept_.label_short[i]
						: (first ? short_label("Band.CheckSetup") : QString());
			short_always = kept_.short_always[i];
			short_last = kept_.short_last[i];
			width = kept_.width[i];
		} else {
			acts_[i] = s.btn[i].act;
			label = s.btn[i].key ? jb_tr(s.btn[i].key) : QString();
			label_short = short_label(s.btn[i].key);
			short_always = s.btn[i].short_always;
			short_last = s.btn[i].short_last;
			width = s.btn[i].width;
			enabled = s.btn[i].enabled;
			primary = s.btn[i].primary;
			kept_.label[i] = label;
			kept_.label_short[i] = label_short;
			kept_.short_always[i] = short_always;
			kept_.short_last[i] = short_last;
			kept_.width[i] = width;
		}
		full_[i] = short_always && !label_short.isEmpty() ? label_short : label;
		short_[i] = label_short;
		last_[i] = short_last && !label_short.isEmpty();
		b->setText(full_[i]);
		b->setToolTip(label_short.isEmpty() ? QString() : label);
		b->setAccessibleName(label);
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
	if (!s.keep) {
		kept_.hint = s.hint;
		kept_.hint_short = s.hint_short;
		kept_.hint_tail = s.hint_tail;
		kept_.hint_tip = s.hint_tip;
		kept_.any = true;
	} else if (!kept_.any) {
		kept_.hint = jb_tr("Band.Sound8");
		kept_.hint_short = jb_tr("Band.Sound8.Short");
	}
	hint_->setText(kept_.hint);
	hint_->short_text = kept_.hint_short;
	hint_->tail = kept_.hint_tail;
	hint_->setToolTip(kept_.hint_tip.isEmpty() ? kept_.hint + kept_.hint_tail : kept_.hint_tip);
	hint_->update();
	hint_->setVisible(s.info.isEmpty());
	info_->label = s.info;
	info_->device = s.info_device;
	info_->setToolTip(s.info_tip);
	info_->setVisible(!s.info.isEmpty());
	info_->update();
	fit_buttons();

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
	QFrame::resizeEvent(e); // the layout has already placed the rows
	fit_buttons();
	place_progress();
}

// The buttons with a short form take it only where their full labels would cut the short form of the sound hint after
// them ("тихо, 8 с", or a note and the sound: "другого нет · тихо, 2 с"). A last-resort short form ("?") only where
// even the sound after a note would be cut. A hint with no short form ("check after the stream") leaves the buttons
// as they are.
void StatusBand::fit_buttons()
{
	bool any_short = false;
	for (int i = 0; i < 3; i++)
		any_short |= !buttons_[i]->isHidden() && !short_[i].isEmpty();
	if (!any_short)
		return;
	const auto set = [this](int i, const QString &label) {
		QPushButton *b = buttons_[i];
		b->setText(label);
		b->setMinimumWidth(b->sizeHint().width());
	};
	int need = 0;
	for (int i = 0; i < 3; i++) {
		if (buttons_[i]->isHidden())
			continue;
		if (!short_[i].isEmpty())
			set(i, full_[i]);
		need += buttons_[i]->minimumWidth() + kRowSpacing;
	}
	if (hint_->isHidden() || hint_->short_text.isEmpty())
		return;
	const QFontMetrics fm = hint_->fontMetrics();
	need += fm.horizontalAdvance(hint_->short_text) + fm.horizontalAdvance(hint_->tail);
	if (need <= row_->width())
		return;
	need = fm.horizontalAdvance(hint_->tail);
	for (int i = 0; i < 3; i++) {
		if (!buttons_[i]->isHidden() && !short_[i].isEmpty() && !last_[i])
			set(i, short_[i]);
		need += buttons_[i]->isHidden() ? 0 : buttons_[i]->minimumWidth() + kRowSpacing;
	}
	if (need <= row_->width())
		return;
	for (int i = 0; i < 3; i++)
		if (!buttons_[i]->isHidden() && last_[i])
			set(i, short_[i]);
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
