#pragma once

#include <QWidget>

#include <string>

class QBoxLayout;
class QLabel;
class QPushButton;

namespace jbl {

class Session;
struct SessionState;

// The dock while no account is linked: what the module is for and «Connect»; while linking, the code to check in the
// browser. T-UI only.
class LinkView : public QWidget {
public:
	explicit LinkView(Session &session);

	// Also opens the linking page when its code arrives.
	void apply(const SessionState &state);
	// Too narrow for two buttons side by side.
	void set_narrow(bool narrow);

private:
	QWidget *idle_box_ = nullptr, *code_box_ = nullptr;
	QLabel *result_ = nullptr, *confirm_ = nullptr, *code_ = nullptr;
	QPushButton *reopen_ = nullptr;
	QBoxLayout *buttons_ = nullptr;
	std::string page_;        // of the code shown
	std::string opened_code_; // the code whose page was opened by itself
};

} // namespace jbl
