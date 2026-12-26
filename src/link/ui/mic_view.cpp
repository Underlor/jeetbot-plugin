#include "link/ui/mic_view.hpp"

#include <QCheckBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "link/session.hpp"
#include "link/ui/dock.hpp"
#include "link/ui/parts.hpp"

namespace jbl {

namespace {

constexpr int kSpacing = 6;
constexpr int kPhraseLines = 3;
constexpr int kMeterMs = 33;
constexpr float kFloorDb = -60.0f; // the quietest the level shows
constexpr float kFall = 0.02f;     // per frame: about 36 dB a second, as the meters of the volume dock

// The words of the status line, with what they count filled in.
QString status_words(const Line &line, int64_t check_left_ms, const std::string &site)
{
	QString text = words(line.key);
	if (text.contains("%1"))
		text = text.arg(minutes_left(check_left_ms));
	return line_html(line, text, site);
}

// "⋯", as the volume dock paints it.
QIcon dots_icon(const QPalette &pal)
{
	QPixmap pm(28, 28);
	pm.setDevicePixelRatio(2.0);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	QColor dot = pal.color(QPalette::WindowText);
	dot.setAlpha(200);
	p.setBrush(dot);
	for (qreal x : {2.9, 7.0, 11.1})
		p.drawEllipse(QPointF(x, 7.0), 1.0, 1.0);
	return QIcon(pm);
}

QLabel *link_label(const char *name)
{
	QLabel *label = wrapped_label(name);
	label->setTextFormat(Qt::RichText);
	label->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
	QObject::connect(label, &QLabel::linkActivated, [](const QString &url) { open_page(url.toStdString()); });
	return label;
}

} // namespace

MicView::MicView(Session &session) : session_(session)
{
	auto *col = new QVBoxLayout(this);
	col->setContentsMargins(0, 0, 0, 0);
	col->setSpacing(kSpacing);
	build_account_row();

	mic_ = new MicButton;
	mic_->setObjectName("jbl_mic");
	auto *mics = new QMenu(mic_);
	mics->setToolTipsVisible(true);
	connect(mics, &QMenu::aboutToShow, this, [this, mics] { fill_mics(mics); });
	mic_->setMenu(mics);
	col->addWidget(mic_);

	auto *switch_row = new QHBoxLayout;
	switch_row->setSpacing(kSpacing);
	listen_ = new QCheckBox;
	listen_->setObjectName("jbl_listen");
	listen_->setAccessibleName(words("Listen.Switch"));
	auto *label = new ClickLabel;
	label->setObjectName("jbl_listen_label");
	label->setText(words("Listen.Switch"));
	label->setWordWrap(true);
	QSizePolicy policy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	policy.setHeightForWidth(true);
	label->setSizePolicy(policy);
	label->on_click = [this] {
		listen_->click();
	};
	switch_row->addWidget(listen_, 0, Qt::AlignTop);
	switch_row->addWidget(label, 1);
	col->addLayout(switch_row);
	connect(listen_, &QCheckBox::clicked, this, [this](bool on) { session_.set_listen(on); });

	auto *status_row = new QHBoxLayout;
	status_row->setSpacing(kSpacing);
	dot_ = new StatusDot;
	auto *dot_box = new QVBoxLayout; // the dot beside the first line of the text
	dot_box->setContentsMargins(0, 4, 0, 0);
	dot_box->addWidget(dot_);
	dot_box->addStretch(1);
	status_ = link_label("jbl_status");
	status_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
	probe_ = link_label("");
	probe_->setParent(this);
	probe_->hide();
	status_row->addLayout(dot_box);
	status_row->addWidget(status_, 1);
	col->addLayout(status_row);

	level_ = new LevelBar;
	col->addWidget(level_);

	// «Check» with the words under it, in a box of one height: during a stream the words take the button's place too
	action_ = new QWidget;
	auto *action = new QVBoxLayout(action_);
	action->setContentsMargins(0, 0, 0, 0);
	action->setSpacing(kSpacing);
	check_ = dock_button("jbl_check", "Check.Start");
	phrase_ = new PhraseBox;
	action->addWidget(check_);
	action->addWidget(phrase_, 1);
	col->addWidget(action_);
	connect(check_, &QPushButton::clicked, this, [this] { session_.check(); });

	// the notes are last: nothing above moves when one appears
	newer_ = link_label("jbl_newer");
	unsaved_ = wrapped_label("jbl_unsaved");
	unsaved_->setText(words("Note.Unsaved"));
	col->addWidget(newer_);
	col->addWidget(unsaved_);

	meter_ = new QTimer(this);
	meter_->setInterval(kMeterMs);
	connect(meter_, &QTimer::timeout, this, [this] { update_level(); });
}

void MicView::build_account_row()
{
	auto *row = new QHBoxLayout;
	row->setSpacing(kSpacing);
	account_ = new ElidedText;
	account_->setObjectName("jbl_account");
	QFont bold = account_->font();
	bold.setBold(true);
	account_->setFont(bold);
	auto *more = new QToolButton;
	more->setObjectName("jbl_more");
	more->setAutoRaise(true);
	more->setFixedSize(22, 20);
	more->setIcon(dots_icon(palette()));
	more->setIconSize(QSize(14, 14));
	more->setToolTip(words("Dock.More"));
	more->setAccessibleName(words("Dock.More"));
	more->setStyleSheet("#jbl_more:!hover:!pressed { background: transparent; border-color: transparent; }");
	row->addWidget(account_, 1);
	row->addWidget(more);
	static_cast<QVBoxLayout *>(layout())->addLayout(row);

	auto *menu = new QMenu(more);
	QAction *unlink = menu->addAction(words("Account.Unlink"));
	connect(unlink, &QAction::triggered, this, [this] { session_.unlink(); }); // R114: no second question
	// under "⋯", its right edge on the button's
	connect(more, &QToolButton::clicked, this, [more, menu] {
		menu->popup(more->mapToGlobal(QPoint(more->width() - menu->sizeHint().width(), more->height())));
	});
}

// The global Mic/Aux channels and the input captures; every source with sound under «Other source…».
void MicView::fill_mics(QMenu *menu)
{
	menu->clear();
	const std::vector<SourceEntry> sources = session_.sources();
	if (sources.empty()) {
		menu->addAction(words("Mic.None"))->setEnabled(false);
		return;
	}
	const std::string chosen = session_.state().mic.uuid;
	const auto add = [this, &chosen](QMenu *to, const SourceEntry &e) {
		QAction *action = to->addAction(QString::fromStdString(e.name).replace('&', "&&"));
		action->setCheckable(true);
		action->setChecked(e.uuid == chosen);
		connect(action, &QAction::triggered, this, [this, uuid = e.uuid] { session_.choose_mic(uuid); });
	};
	for (const SourceEntry &e : sources)
		if (e.channel || input_capture_kind(e.kind))
			add(menu, e);
	if (!menu->isEmpty())
		menu->addSeparator();
	QMenu *other = menu->addMenu(words("Mic.Other"));
	for (const SourceEntry &e : sources)
		add(other, e);
}

void MicView::apply(const SessionState &s)
{
	account_->set_full(s.channel_name.empty() ? words("Account.Linked") : QString::fromStdString(s.channel_name));
	mic_->set_name(s.mic.found ? QString::fromStdString(s.mic.name) : words("Mic.Choose"));
	listen_->setChecked(s.listen);

	StatusFacts facts;
	facts.status = s.status;
	facts.refusal = s.refusal;
	facts.insecure = s.insecure;
	facts.unreachable = s.unreachable;
	facts.mic_lost = s.mic.lost_at_ms.has_value();
	if (s.site != site_) {
		site_ = s.site;
		reserve(); // the links are part of the texts
	}
	status_->setText(status_words(status_text(facts), s.check_left_ms, site_));
	dot_->set_red(takes_sound(s.status));
	sending_ = takes_sound(s.status);

	const CheckButton button = check_button(s.live, s.listen, s.check_left_ms);
	check_->setText(words(button.stops ? "Check.Stop" : "Check.Start"));
	check_->setEnabled(button.enabled);
	check_->setVisible(button.shown);
	phrase_->set_phrase(QString::fromStdString(s.phrase));

	const bool newer = !s.newer_version.empty();
	newer_->setVisible(newer);
	if (newer)
		newer_->setText(line_html({"Note.NewVersion", Page::Download},
					  words("Note.NewVersion").arg(QString::fromStdString(s.newer_version)),
					  site_));
	unsaved_->setVisible(!s.saved);

	run_meter(isVisible());
}

// The status line and the box under it keep the height of the longest thing they can say at this width.
void MicView::reserve()
{
	probe_->ensurePolished();
	const int width = status_->width();
	int tallest = 0;
	const auto measure = [&](const StatusFacts &facts) {
		probe_->setText(status_words(status_text(facts), kCheckMs, site_));
		tallest = std::max(tallest, probe_->heightForWidth(width));
	};
	for (int status = 0; status <= static_cast<int>(Status::Waiting); status++) {
		StatusFacts facts;
		facts.status = static_cast<Status>(status);
		measure(facts);
		facts.mic_lost = facts.unreachable = true;
		measure(facts);
		facts.insecure = true;
		measure(facts);
	}
	for (int error = 0; error <= static_cast<int>(ServerError::Unknown); error++) {
		StatusFacts facts;
		facts.status = Status::Refused;
		facts.refusal = static_cast<ServerError>(error);
		measure(facts);
	}
	status_->setMinimumHeight(tallest);

	phrase_->ensurePolished();
	action_->setFixedHeight(kButtonHeight + kSpacing + kPhraseLines * phrase_->fontMetrics().lineSpacing());
}

void MicView::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	reserve();
	run_meter(true);
}

void MicView::hideEvent(QHideEvent *e)
{
	QWidget::hideEvent(e);
	run_meter(false);
}

void MicView::resizeEvent(QResizeEvent *e)
{
	QWidget::resizeEvent(e); // the layout has already placed the parts
	reserve();
}

void MicView::changeEvent(QEvent *e)
{
	QWidget::changeEvent(e);
	if (e->type() == QEvent::StyleChange && status_)
		reserve();
}

bool MicView::metering() const
{
	return meter_->isActive();
}

// The level is read only while it is on the screen and there is something to show.
void MicView::run_meter(bool visible)
{
	if (visible && sending_) {
		if (!meter_->isActive()) {
			session_.take_level(); // what piled up while nobody looked
			meter_->start();
		}
		return;
	}
	meter_->stop();
	level_->set_level(0);
}

void MicView::update_level()
{
	const float peak = session_.take_level();
	const float db = peak > 0 ? 20.0f * std::log10(peak) : kFloorDb;
	const float level = std::clamp(1.0f - db / kFloorDb, 0.0f, 1.0f);
	level_->set_level(std::max(level, level_->level() - kFall));
}

} // namespace jbl
