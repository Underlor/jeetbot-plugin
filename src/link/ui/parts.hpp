#pragma once

#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QWidget>

#include <functional>

#include "link/core/view.hpp"

// The small widgets of the «JeetBot» dock, in the theme's colours and fonts. T-UI only.

namespace jbl {

inline constexpr int kButtonHeight = 24; // as the buttons of the volume dock

// All user-visible text comes from the locale files.
QString words(const char *key);

// A label that wraps its text and never widens the dock.
QLabel *wrapped_label(const char *name);

// The status line: what `line` says, and the link to the page that helps, if it has one.
QString line_html(const Line &line, const QString &text, const std::string &site);

QPushButton *dock_button(const char *name, const char *key);

// A wrapped label that a click presses, for the words beside a tick.
class ClickLabel : public QLabel {
public:
	std::function<void()> on_click;

protected:
	void mouseReleaseEvent(QMouseEvent *) override;
};

// One line of the user's own text (a channel, a device): cut with an ellipsis, the whole of it in the tooltip.
class ElidedText : public QLabel {
public:
	ElidedText();
	void set_full(const QString &text);
	QSize minimumSizeHint() const override;

protected:
	void resizeEvent(QResizeEvent *) override;

private:
	void fit();
	QString full_;
};

// The microphone in use, with the list to choose another under it.
class MicButton : public QPushButton {
public:
	MicButton();
	void set_name(const QString &name);
	const QString &full_name() const { return full_; }

protected:
	void resizeEvent(QResizeEvent *) override;

private:
	void fit();
	QString full_;
};

// The recognised words. It takes the room it is given and no more: of a long phrase the end is shown, which is what is
// being said now.
class PhraseBox : public QLabel {
public:
	PhraseBox();
	void set_phrase(const QString &phrase);
	QSize sizeHint() const override;
	QSize minimumSizeHint() const override;

protected:
	void resizeEvent(QResizeEvent *) override;
	void changeEvent(QEvent *) override;
	void showEvent(QShowEvent *) override;

private:
	void fit();
	QString phrase_;
};

// The level of what is sent: 0 (nothing) to 1. Its place is there also when it shows nothing.
class LevelBar : public QWidget {
public:
	LevelBar();
	void set_level(float level);
	float level() const { return level_; }

protected:
	void paintEvent(QPaintEvent *) override;

private:
	float level_ = 0;
};

// The dot of the status line: red while the server takes the sound.
class StatusDot : public QWidget {
public:
	StatusDot();
	void set_red(bool red);

protected:
	void paintEvent(QPaintEvent *) override;

private:
	bool red_ = false;
};

} // namespace jbl
