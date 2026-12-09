#pragma once

#include <QColor>
#include <QLabel>
#include <QString>
#include <QWidget>

#include <cmath>
#include <functional>
#include <string>

#include "obs/controller.hpp"

// All user-visible text comes from the locale files.
QString jb_tr(const char *key);

// The theme's disabled text colour: quiet lines and values that do nothing now.
QColor jb_quiet(const QWidget *);
// The one colour of our own, for a leak and what it pauses; reads on dark and light themes.
QColor jb_amber();
// The thin line under a row of the list.
void jb_paint_separator(QWidget *);

// A label that cuts long text with an ellipsis instead of widening the dock. Its colour is the palette's foreground,
// or `color` when that is valid. `tail` follows the text and is never cut: what the text is about stays readable; a
// tail that starts with " · " drops it when the text is cut to nothing.
// `short_text`, when set, is drawn in place of a text that does not fit; only what does not fit even then is cut.
class ElidedLabel : public QLabel {
public:
	explicit ElidedLabel(QWidget *parent = nullptr);
	QSize minimumSizeHint() const override;
	QColor color;
	QString tail;
	QString short_text;

protected:
	void paintEvent(QPaintEvent *) override;
};

class QAction;
class QCheckBox;
class QSlider;
class LevelMeter;
class ValueButton;

// One source in the list: one line of 28 px (tick, name, slider with the meter under its groove, value), or two lines
// of 44 px in a narrow dock, where the slider goes under the name. Created once per source and reused; apply() brings
// it to the state of a snapshot. T-UI only.
class SourceRow : public QWidget {
public:
	static constexpr int kHeight = 28, kNarrowHeight = 44;

	// after_action runs after each user action, so the dock redraws whatever the action left unchanged.
	SourceRow(Controller &controller, const std::string &uuid, std::function<void()> after_action,
		  QWidget *parent = nullptr);

	// leak: the band shows a live leak, so a source "as in stream" plays twice in the stream (R65).
	void apply(const RowView &, bool leak);
	void set_narrow(bool);
	// The loudest sample the tap passed on since the last call; the meter shows it at the level for me.
	void set_peak(float peak);
	const QString &name() const { return name_text_; }
	const std::string &uuid() const { return uuid_; }
	// Ticked and not muted: what "Show only what I hear" keeps.
	bool heard() const;

protected:
	void paintEvent(QPaintEvent *) override;

private:
	void act(const jbm::UserAction &);
	void step_level(float delta_db);

	Controller &controller_;
	std::string uuid_;
	std::function<void()> after_action_;
	QString name_text_;
	RowView view_;
	bool narrow_ = false;
	float meter_db_ = -INFINITY;
	QCheckBox *tick_;
	QWidget *warn_; // a small amber sign: plays twice in the stream, or an Audio Monitor filter (R50)
	ElidedLabel *name_;
	QWidget *cell_; // the slider with its meter, or "monitor only"
	QSlider *slider_;
	LevelMeter *meter_;
	ElidedLabel *only_;
	ValueButton *value_;
	QAction *own_, *stock_;
};

// A browser source without "Control audio via OBS", at the end of the list: its name and [Connect].
class NeedsRow : public QWidget {
public:
	NeedsRow(const std::string &uuid, const QString &name, QWidget *parent = nullptr);
	const QString &name() const { return name_text_; }
	void set_name(const QString &);

protected:
	void paintEvent(QPaintEvent *) override;

private:
	QString name_text_;
	ElidedLabel *name_;
};

// Opens the properties window of the source, if it still exists.
void open_properties(const std::string &uuid);
