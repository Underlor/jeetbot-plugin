#pragma once

#include <QWidget>

#include <string>

class QCheckBox;
class QLabel;
class QMenu;
class QPushButton;
class QTimer;
class QToolButton;

namespace jbl {

class ElidedText;
class LevelBar;
class MicButton;
class PhraseBox;
class Session;
class StatusDot;
struct SessionState;

// The dock of a linked account: the channel, the microphone, the switch, the status line, «Check», the level of what is
// sent and the words recognised. Every part keeps its place whatever it shows. T-UI only.
class MicView : public QWidget {
public:
	explicit MicView(Session &session);

	void apply(const SessionState &state);
	bool metering() const; // the level is being read

protected:
	void showEvent(QShowEvent *) override;
	void hideEvent(QHideEvent *) override;
	void resizeEvent(QResizeEvent *) override;
	void changeEvent(QEvent *) override;

private:
	void build_account_row();
	void fill_mics(QMenu *menu);
	void reserve();
	void run_meter(bool visible);
	void update_level();

	Session &session_;
	ElidedText *account_ = nullptr;
	MicButton *mic_ = nullptr;
	QCheckBox *listen_ = nullptr;
	StatusDot *dot_ = nullptr;
	QLabel *status_ = nullptr, *probe_ = nullptr; // probe_: measures the status texts, never shown
	LevelBar *level_ = nullptr;
	QWidget *action_ = nullptr;
	QPushButton *check_ = nullptr;
	PhraseBox *phrase_ = nullptr;
	QLabel *newer_ = nullptr, *unsaved_ = nullptr;
	QTimer *meter_ = nullptr;
	std::string site_;
	bool sending_ = false; // the server takes the sound: there is a level to show
};

} // namespace jbl
