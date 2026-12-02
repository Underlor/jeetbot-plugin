#pragma once

#include <QString>
#include <QWidget>

#include <functional>
#include <string>

#include "obs/controller.hpp"

// All user-visible text comes from the locale files.
QString jb_tr(const char *key);

class QLabel;
class QToolButton;
class QSlider;

// A flat tool button that Tab reaches and Space or Enter presses. Its accessible name is the tooltip, since most of
// these show a glyph only.
QToolButton *jb_tool_button(const QString &text, const QString &tip, bool checkable = false);

// One source in the list. Created once per source and reused; apply() brings it to the state of a snapshot.
// T-UI only.
class SourceRow : public QWidget {
public:
	// after_action runs after each user action, so the dock redraws whatever the action left unchanged.
	SourceRow(Controller &controller, const std::string &uuid, std::function<void()> after_action,
		  QWidget *parent = nullptr);

	void apply(const RowView &);
	const QString &name() const { return name_text_; }

private:
	void act(const jbm::UserAction &);
	void step_level(float delta_db);

	Controller &controller_;
	std::string uuid_;
	std::function<void()> after_action_;
	QString name_text_;
	float shown_db_ = 0;
	QToolButton *ear_;
	QLabel *name_;
	QToolButton *mute_;
	QToolButton *stock_;
	QSlider *slider_;
	QLabel *state_;
	QLabel *hint_;
};

// A source of the block "without Control audio via OBS": its name and [Properties].
class NeedsRow : public QWidget {
public:
	NeedsRow(const std::string &uuid, const QString &name, QWidget *parent = nullptr);
	const QString &name() const { return name_text_; }
	void set_name(const QString &);

private:
	QString name_text_;
	QLabel *name_;
};

// Opens the properties window of the source, if it still exists.
void open_properties(const std::string &uuid);
