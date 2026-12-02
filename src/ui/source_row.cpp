#include "ui/source_row.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>

#include <cmath>

#include "core/gain.hpp"

namespace {

constexpr int kSliderSteps = 10000;

// A label that cuts long text with an ellipsis instead of widening the dock.
class ElidedLabel : public QLabel {
public:
	explicit ElidedLabel(QWidget *parent = nullptr) : QLabel(parent)
	{
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	}
	QSize minimumSizeHint() const override { return QSize(0, QLabel::minimumSizeHint().height()); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.drawText(rect(), static_cast<int>(alignment()) | Qt::AlignVCenter,
			   fontMetrics().elidedText(text(), Qt::ElideRight, width()));
	}
};

QToolButton *make_button(const QString &text, const QString &tip, bool checkable = false)
{
	auto *b = new QToolButton;
	b->setAutoRaise(true);
	b->setText(text);
	b->setToolTip(tip);
	b->setCheckable(checkable);
	b->setFocusPolicy(Qt::NoFocus);
	return b;
}

void keep_space_when_hidden(QWidget *w)
{
	QSizePolicy sp = w->sizePolicy();
	sp.setRetainSizeWhenHidden(true);
	w->setSizePolicy(sp);
}

} // namespace

QString jb_tr(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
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
	ear_ = make_button(QString(), QString());
	auto *name = new ElidedLabel;
	name_ = name;
	mute_ = make_button(QString::fromUtf8("🔇"), jb_tr("Row.MuteTip"), true);
	stock_ = make_button("=", jb_tr("Row.StockTip"));
	keep_space_when_hidden(mute_);
	keep_space_when_hidden(stock_);

	slider_ = new QSlider(Qt::Horizontal);
	slider_->setRange(0, kSliderSteps);
	slider_->setSingleStep(kSliderSteps / 1000); // 0.1 dB near the top of the OBS curve
	slider_->setPageStep(kSliderSteps / 20);

	auto *state = new ElidedLabel;
	state_ = state;

	hint_ = new QLabel(QString::fromUtf8("ⓘ ") + jb_tr("Row.AudioMonitorHint"));
	hint_->setWordWrap(true);
	hint_->setEnabled(false); // the theme's disabled text colour: a quiet line
	hint_->setVisible(false);

	auto *grid = new QGridLayout(this);
	grid->setContentsMargins(0, 2, 0, 2);
	grid->setSpacing(2);
	grid->addWidget(ear_, 0, 0);
	grid->addWidget(name_, 0, 1);
	grid->addWidget(mute_, 0, 2);
	grid->addWidget(stock_, 0, 3);
	auto *level = new QHBoxLayout;
	level->setSpacing(8);
	level->addWidget(slider_, 3);
	level->addWidget(state_, 2);
	grid->addLayout(level, 1, 1, 1, 3);
	grid->addWidget(hint_, 2, 1, 1, 3);
	grid->setColumnStretch(1, 1);

	connect(ear_, &QToolButton::clicked, this, [this] {
		jbm::UserAction a;
		a.kind = jbm::UserAction::ToggleEar;
		act(a);
	});
	connect(mute_, &QToolButton::clicked, this, [this](bool checked) {
		jbm::UserAction a;
		a.kind = jbm::UserAction::SetMuted;
		a.muted = checked;
		act(a);
	});
	connect(stock_, &QToolButton::clicked, this, [this] {
		jbm::UserAction a;
		a.kind = jbm::UserAction::UseStock;
		act(a);
	});
	// apply() blocks this signal, so what arrives here is the user: the mouse, the wheel or the keys.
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

void SourceRow::apply(const RowView &v)
{
	name_text_ = QString::fromStdString(v.name);
	name_->setText(name_text_);
	name_->setToolTip(name_text_);

	const bool heard = v.row != jbm::RowState::Off;
	ear_->setText(QString::fromUtf8(heard ? "◉" : "○"));
	ear_->setToolTip(jb_tr(heard ? "Row.EarOnTip" : "Row.EarOffTip"));
	ear_->setEnabled(v.row != jbm::RowState::StockOnly);

	const bool own = v.row == jbm::RowState::Own || v.row == jbm::RowState::OwnMuted ||
			 v.row == jbm::RowState::OwnBlocked;
	mute_->setVisible(own);
	stock_->setVisible(own);
	{
		QSignalBlocker block(mute_);
		mute_->setChecked(v.muted);
	}

	slider_->setEnabled(v.can_enter_own);
	if (!slider_->isSliderDown()) { // a drag in progress is the user's, not the snapshot's
		QSignalBlocker block(slider_);
		slider_->setValue(static_cast<int>(std::lround(jbm::db_to_pos(v.shown_db) * kSliderSteps)));
	}

	QString text;
	switch (v.row) {
	case jbm::RowState::Stock:
		text = jb_tr("State.Stock");
		break;
	case jbm::RowState::StockOnly:
		text = jb_tr("State.StockOnly");
		break;
	case jbm::RowState::Own:
	case jbm::RowState::OwnMuted:
		text = jb_tr("State.Level").arg(QString::fromStdString(jbm::format_db(v.shown_db)));
		break;
	case jbm::RowState::OwnBlocked:
		text = jb_tr("State.Blocked");
		break;
	default:
		text = jb_tr("State.Off");
		break;
	}
	state_->setText(text);
	state_->setToolTip(text);
	hint_->setVisible(v.am_filter);
}

NeedsRow::NeedsRow(const std::string &uuid, const QString &name, QWidget *parent) : QWidget(parent)
{
	auto *label = new ElidedLabel;
	name_ = label;
	auto *props = new QPushButton(jb_tr("Needs.Properties"));
	props->setFocusPolicy(Qt::NoFocus);

	auto *row = new QHBoxLayout(this);
	row->setContentsMargins(0, 1, 0, 1);
	row->addWidget(name_, 1);
	row->addWidget(props);
	set_name(name);

	connect(props, &QPushButton::clicked, this, [uuid] { open_properties(uuid); });
}

void NeedsRow::set_name(const QString &name)
{
	name_text_ = name;
	name_->setText(name);
	name_->setToolTip(name);
}
