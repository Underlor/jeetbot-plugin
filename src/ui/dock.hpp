#pragma once

#include <QWidget>

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "obs/controller.hpp"

class QAction;
class QLabel;
class QTimer;
class QVBoxLayout;
class Router;

class ElidedLabel;
class NeedsRow;
class SourceRow;
class StatusBand;
enum class BandAct;

// The «Громкость для меня» dock: the status band, one row per audio source and, at the end of the list, the browser
// sources not connected to OBS's audio, folded into one line until it is clicked. It draws from the controller's snapshot and never reads libobs state. T-UI
// only, except request_render().
class MonitorDock : public QWidget {
public:
	MonitorDock(Controller &controller, Router &router);
	~MonitorDock() override;

	QSize sizeHint() const override;

	// Any thread. One redraw per burst, on the UI thread, from the controller's current snapshot.
	void request_render();
	// The controller and the router are about to go away: no further draws or actions.
	void detach();

protected:
	void resizeEvent(QResizeEvent *) override;
	void leaveEvent(QEvent *) override;

private:
	void render();
	void build_menu();
	void on_band(BandAct);
	void render_rows(const Snapshot &);
	void render_needs(const Snapshot &);
	void toggle_needs();
	void update_meters();

	Controller *controller_;
	Router *router_;
	std::atomic<bool> render_pending_{false};

	StatusBand *band_ = nullptr;
	QAction *menu_recheck_ = nullptr, *menu_undo_ = nullptr, *menu_heard_ = nullptr;
	QLabel *empty_ = nullptr;
	QWidget *content_ = nullptr;
	QVBoxLayout *rows_layout_ = nullptr;
	QWidget *needs_head_ = nullptr;
	ElidedLabel *needs_label_ = nullptr;
	QVBoxLayout *needs_layout_ = nullptr;
	QWidget *needs_box_ = nullptr;
	QTimer *meters_ = nullptr;

	std::vector<std::string> row_order_; // uuids, top to bottom
	std::map<std::string, SourceRow *> rows_;
	std::vector<std::string> needs_order_;
	std::map<std::string, NeedsRow *> needs_rows_;
	bool narrow_ = false;
	bool heard_only_ = false;
	bool needs_open_ = false;
};

// The module's side of the dock; T-UI. dock_create registers the dock with OBS (it must happen in
// obs_module_load, before OBS restores its dock layout), adds the Tools menu action and shows the dock once
// on the first run. dock_destroy runs before the controller goes.
void dock_create(Controller &, Router &);
void dock_destroy();
// Any thread: the controller's snapshot changed.
void dock_changed();
