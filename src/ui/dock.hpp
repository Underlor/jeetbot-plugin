#pragma once

#include <QWidget>

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "obs/controller.hpp"

class QFrame;
class QLabel;
class QPushButton;
class QToolButton;
class QVBoxLayout;
class Router;

class NeedsRow;
class SourceRow;

// The «Громкость для меня» dock: a header, the routing line, one row per audio source and the block of
// sources that need setup. It draws from the controller's snapshot and never reads libobs state. T-UI only,
// except request_render().
class MonitorDock : public QWidget {
public:
	MonitorDock(Controller &controller, Router &router);
	~MonitorDock() override;

	QSize sizeHint() const override;

	// Any thread. One redraw per burst, on the UI thread, from the controller's current snapshot.
	void request_render();
	// The controller and the router are about to go away: no further draws or actions.
	void detach();

private:
	void render();
	void build_routing();
	void render_routing(const Snapshot &);
	void render_rows(const Snapshot &);
	void render_needs(const Snapshot &);
	void set_expanded(bool);

	Controller *controller_;
	Router *router_;
	std::atomic<bool> render_pending_{false};

	QLabel *device_ = nullptr;
	QToolButton *recheck_ = nullptr; // in the header while the setup is checked and clean: "Check again"
	// The routing line: its text, its buttons (one set, shown by state) and the line under them.
	QFrame *routing_ = nullptr;
	QLabel *routing_text_ = nullptr;
	QLabel *routing_warn_ = nullptr;
	QPushButton *check_ = nullptr, *enable_ = nullptr, *more_ = nullptr, *howto_ = nullptr, *play_ = nullptr,
		    *yes_ = nullptr, *no_ = nullptr, *undo_ = nullptr;
	QLabel *empty_ = nullptr;
	QVBoxLayout *rows_layout_ = nullptr;
	QWidget *needs_box_ = nullptr;
	QLabel *needs_summary_ = nullptr;
	QWidget *needs_list_ = nullptr;
	QVBoxLayout *needs_layout_ = nullptr;

	std::vector<std::string> row_order_; // uuids, top to bottom
	std::map<std::string, SourceRow *> rows_;
	std::vector<std::string> needs_order_;
	std::map<std::string, NeedsRow *> needs_rows_;
	bool needs_expanded_ = false; // not stored: starts collapsed in every session
	bool needs_warning_ = false;
	int needs_count_ = 0;
};

// The module's side of the dock; T-UI. dock_create registers the dock with OBS (it must happen in
// obs_module_load, before OBS restores its dock layout), adds the Tools menu action and shows the dock once
// on the first run. dock_destroy runs before the controller goes.
void dock_create(Controller &, Router &);
void dock_destroy();
// Any thread: the controller's snapshot changed.
void dock_changed();
