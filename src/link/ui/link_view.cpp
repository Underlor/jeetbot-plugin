#include "link/ui/link_view.hpp"

#include <QBoxLayout>
#include <QLabel>
#include <QPushButton>

#include "link/session.hpp"
#include "link/ui/dock.hpp"
#include "link/ui/parts.hpp"

namespace jbl {

namespace {

// Why the last linking ended without a link, or why a link is over.
const char *result_key(const SessionState &s)
{
	if (!s.link_failed)
		return s.disconnected ? "Link.Disconnected" : nullptr; // R110
	switch (*s.link_failed) {
	case AccountEvent::Why::Denied:
		return "Link.Denied";
	case AccountEvent::Why::Expired:
		return "Link.Expired";
	case AccountEvent::Why::NoChannel:
		return "Link.NoChannel";
	case AccountEvent::Why::NoAnswer:
		break;
	}
	return s.link_failure == WsClient::Open::Tls ? "Status.Insecure" : "Link.NoAnswer";
}

QBoxLayout *column(QWidget *box)
{
	auto *col = new QVBoxLayout(box);
	col->setContentsMargins(0, 0, 0, 0);
	col->setSpacing(6);
	return col;
}

} // namespace

LinkView::LinkView(Session &session)
{
	auto *col = column(this);

	idle_box_ = new QWidget;
	auto *idle = column(idle_box_);
	QLabel *intro = wrapped_label("jbl_intro");
	intro->setText(words("Link.Intro"));
	idle->addWidget(intro);
	QPushButton *connect_button = dock_button("jbl_connect", "Link.Connect");
	// the one thing to do here: in the theme's highlight, as the volume dock shows its main button
	connect_button->setStyleSheet(
		"QPushButton:enabled { background-color: palette(highlight); color: palette(highlighted-text); }");
	idle->addWidget(connect_button);
	// under the button, so that the button stays where it was pressed
	result_ = wrapped_label("jbl_result");
	idle->addWidget(result_);
	col->addWidget(idle_box_);

	code_box_ = new QWidget;
	auto *linking = column(code_box_);
	confirm_ = wrapped_label("jbl_confirm");
	linking->addWidget(confirm_);
	code_ = new QLabel;
	code_->setObjectName("jbl_code");
	code_->setTextFormat(Qt::RichText);
	code_->setAlignment(Qt::AlignCenter);
	code_->setTextInteractionFlags(Qt::TextSelectableByMouse);
	linking->addWidget(code_);
	buttons_ = new QBoxLayout(QBoxLayout::LeftToRight);
	buttons_->setSpacing(6);
	reopen_ = dock_button("jbl_reopen", "Link.Reopen");
	QPushButton *cancel = dock_button("jbl_cancel", "Link.Cancel");
	buttons_->addWidget(reopen_, 1);
	buttons_->addWidget(cancel, 1);
	linking->addLayout(buttons_);
	col->addWidget(code_box_);
	code_box_->hide();

	connect(connect_button, &QPushButton::clicked, this, [&session] { session.link(); });
	connect(cancel, &QPushButton::clicked, this, [&session] { session.cancel_link(); });
	connect(reopen_, &QPushButton::clicked, this, [this] { open_page(page_); });
}

void LinkView::apply(const SessionState &s)
{
	idle_box_->setVisible(!s.linking);
	code_box_->setVisible(s.linking);

	const char *result = result_key(s);
	result_->setText(result ? words(result) : QString());
	result_->setVisible(result != nullptr);

	page_ = s.link_page;
	const bool waiting = s.user_code.empty();
	confirm_->setText(words(waiting ? "Link.Wait" : "Link.Confirm"));
	const QString code = waiting ? QString(QChar(0x2026)) : QString::fromStdString(s.user_code).toHtmlEscaped();
	code_->setText("<span style=\"font-size: xx-large; font-weight: 600\">" + code + "</span>");
	reopen_->setEnabled(!waiting);

	if (!s.linking) {
		opened_code_.clear();
	} else if (!waiting && s.user_code != opened_code_) {
		opened_code_ = s.user_code;
		open_page(page_);
	}
}

void LinkView::set_narrow(bool narrow)
{
	buttons_->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
}

} // namespace jbl
