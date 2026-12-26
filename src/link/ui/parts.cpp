#include "link/ui/parts.hpp"

#include <obs-module.h>

#include <QEvent>
#include <QFontMetrics>
#include <QPainter>
#include <QStringList>

#include <algorithm>

namespace jbl {

namespace {

const QColor kRed(0xe0, 0x4b, 0x4b);
const QColor kMeterGreen(0x5d, 0xbb, 0x63); // as the meters of the volume dock
constexpr int kMicPadding = 40;             // the theme's padding of a button and its menu arrow

// Qt takes a single & of a button or a menu entry for a shortcut.
QString literal(QString text)
{
	return text.replace('&', "&&");
}

} // namespace

QString words(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QLabel *wrapped_label(const char *name)
{
	auto *label = new QLabel;
	label->setObjectName(name);
	label->setWordWrap(true);
	label->setTextFormat(Qt::PlainText);
	QSizePolicy policy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	policy.setHeightForWidth(true);
	label->setSizePolicy(policy);
	return label;
}

QString line_html(const Line &line, const QString &text, const std::string &site)
{
	QString html = text.toHtmlEscaped();
	if (line.page != Page::None)
		html += QString(" <a href=\"%1\">%2</a>")
				.arg(QString::fromStdString(page_url(line.page, site)),
				     words(page_link_key(line.page)).toHtmlEscaped());
	return html;
}

QPushButton *dock_button(const char *name, const char *key)
{
	auto *button = new QPushButton(words(key));
	button->setObjectName(name);
	button->setFixedHeight(kButtonHeight);
	button->setAutoDefault(true); // Enter presses it, as Space does
	return button;
}

void ClickLabel::mouseReleaseEvent(QMouseEvent *)
{
	if (underMouse() && on_click)
		on_click();
}

ElidedText::ElidedText()
{
	setTextFormat(Qt::PlainText);
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
}

void ElidedText::set_full(const QString &text)
{
	if (text == full_)
		return;
	full_ = text;
	fit();
}

QSize ElidedText::minimumSizeHint() const
{
	return QSize(0, QLabel::minimumSizeHint().height());
}

void ElidedText::resizeEvent(QResizeEvent *e)
{
	QLabel::resizeEvent(e);
	fit();
}

void ElidedText::fit()
{
	const QString shown = fontMetrics().elidedText(full_, Qt::ElideRight, width());
	setText(shown);
	setToolTip(shown == full_ ? QString() : full_);
}

MicButton::MicButton()
{
	setFixedHeight(kButtonHeight);
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
}

void MicButton::set_name(const QString &name)
{
	if (name == full_)
		return;
	full_ = name;
	fit();
}

void MicButton::resizeEvent(QResizeEvent *e)
{
	QPushButton::resizeEvent(e);
	fit();
}

// A device's name says what it is at both ends, "Microphone (Realtek …)": it is cut in the middle.
void MicButton::fit()
{
	const QString shown = fontMetrics().elidedText(full_, Qt::ElideMiddle, std::max(0, width() - kMicPadding));
	setText(literal(shown));
	setToolTip(shown == full_ ? QString() : full_);
	setAccessibleName(full_);
}

PhraseBox::PhraseBox()
{
	setObjectName("jbl_phrase");
	setTextFormat(Qt::PlainText);
	setWordWrap(true);
	setAlignment(Qt::AlignLeft | Qt::AlignTop);
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
}

void PhraseBox::set_phrase(const QString &phrase)
{
	if (phrase == phrase_)
		return;
	phrase_ = phrase;
	fit();
}

QSize PhraseBox::sizeHint() const
{
	return QSize(0, 0);
}

QSize PhraseBox::minimumSizeHint() const
{
	return QSize(0, 0);
}

void PhraseBox::resizeEvent(QResizeEvent *e)
{
	QLabel::resizeEvent(e);
	fit();
}

void PhraseBox::changeEvent(QEvent *e)
{
	QLabel::changeEvent(e);
	if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange)
		fit();
}

void PhraseBox::showEvent(QShowEvent *e)
{
	QLabel::showEvent(e);
	fit();
}

void PhraseBox::fit()
{
	// a long phrase takes many measurements: none while nobody sees it
	if (!isVisible())
		return;
	const QFontMetrics fm = fontMetrics();
	const auto height = [&](const QString &text) {
		return fm.boundingRect(QRect(0, 0, width(), 100000), Qt::TextWordWrap, text).height();
	};
	QStringList parts = phrase_.split(' ', Qt::SkipEmptyParts);
	QString shown = phrase_;
	while (parts.size() > 1 && height(shown) > this->height()) {
		parts.removeFirst();
		shown = QChar(0x2026) + QString(" ") + parts.join(' ');
	}
	setText(shown);
}

LevelBar::LevelBar()
{
	setObjectName("jbl_level");
	setFixedHeight(4);
}

void LevelBar::set_level(float level)
{
	if (level == level_)
		return;
	level_ = level;
	update();
}

void LevelBar::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	QColor track = palette().color(QPalette::WindowText);
	track.setAlpha(28);
	p.fillRect(rect(), track);
	if (level_ > 0)
		p.fillRect(QRectF(0, 0, width() * static_cast<double>(level_), height()), kMeterGreen);
}

StatusDot::StatusDot()
{
	setObjectName("jbl_dot");
	setFixedSize(8, 8);
}

void StatusDot::set_red(bool red)
{
	if (red == red_)
		return;
	red_ = red;
	update();
}

void StatusDot::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(red_ ? kRed : palette().color(QPalette::Disabled, QPalette::WindowText));
	p.drawEllipse(rect());
}

} // namespace jbl
