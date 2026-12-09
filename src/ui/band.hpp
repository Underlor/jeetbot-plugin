#pragma once

#include <QFrame>
#include <QString>

#include <cstdint>
#include <functional>
#include <string>

#include "obs/controller.hpp"

class QPushButton;
class QTimer;
class QToolButton;

class BandIcon;
class BandInfo;
class ElidedLabel;

class QPainter;
class QPalette;
class QRectF;

enum class IconKind { Info, Spin, Warn, Ok, Live, Refresh, Plug, Ask, Loud };
// The band's state icons, drawn in r (any size; drawn on a 24-unit grid).
void paint_icon(QPainter &, IconKind, const QRectF &r, const QPalette &);

// What a button of the band does; the dock carries it out.
enum class BandAct { None, CheckSetup, Check, Fix, Why, WhatToDo, Undo, Play, Yes, No, CancelRecheck };

// The status band at the top of the dock (R56-R66): an icon, a one-line headline and "⋯" on the first row; button
// slots at fixed places and a quiet hint (the sound warning of the button that plays one) on the second; a thin
// progress line along the bottom while a check runs or a question waits. 58 px in every state, so nothing under it
// ever moves. Colours of its own only for a leak and a missing device: a translucent amber frame. T-UI only.
class StatusBand : public QFrame {
public:
	static constexpr int kHeight = 58;

	explicit StatusBand(QWidget *parent = nullptr);

	// device: the monitoring device, for the line of a working setup. A headline or a hint that does not fit the
	// band's width gives way to its short form; the full one is in the tooltip. So do the buttons that have a short
	// form ("Check" for "Check and set up", "?" for "Why?"), when their full labels would cut the short sound hint;
	// "Why?" of a leak is "?" at any width while an output is live, so the live hint after it has the room (and its
	// short form, "after the stream", where even that is not enough).
	void show_view(const RoutingView &, const QString &device);
	QToolButton *more() const { return more_; }

	std::function<void(BandAct)> on_act;

protected:
	void resizeEvent(QResizeEvent *) override;

private:
	enum class Progress { None, Checking, Ask };
	void place_progress();
	void fit_buttons();

	BandIcon *icon_;
	ElidedLabel *head_;
	QToolButton *more_;
	QPushButton *buttons_[3];
	BandAct acts_[3] = {BandAct::None, BandAct::None, BandAct::None};
	// The label of each button where there is room (the short one for a "short_always" slot), and its short form.
	QString full_[3], short_[3];
	bool last_[3] = {false, false, false}; // a short form only where the sound warning would be cut
	ElidedLabel *hint_;
	QWidget *row_;
	BandInfo *info_;
	QWidget *progress_;
	QTimer *timer_;
	Progress prog_ = Progress::None;
	uint64_t prog_from_ns_ = 0, prog_to_ns_ = 0;
	bool amber_ = false;
	bool styled_ = false;

	// What the second row showed before a check began: the check keeps it, disabled.
	struct Kept {
		QString label[3], label_short[3];
		bool short_always[3] = {false, false, false};
		bool short_last[3] = {false, false, false};
		int width[3] = {0, 0, 0};
		QString hint, hint_short, hint_tail, hint_tip;
		bool any = false;
	} kept_;
	bool checking_ = false;
};
