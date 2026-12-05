#include "core/state.hpp"

#include "core/gain.hpp"

namespace jbm {

namespace {

bool same(const SourceSettings &a, const SourceSettings &b)
{
	return a.mode == b.mode && a.has_db == b.has_db && a.muted == b.muted && (!a.has_db || a.db == b.db);
}

ActionPlan refuse(const SourceFacts &f, const char *error)
{
	ActionPlan p;
	p.error = error;
	p.s = f.s;
	return p;
}

ActionPlan accept(const SourceFacts &f, const SourceSettings &s)
{
	ActionPlan p;
	p.ok = true;
	p.s = s;
	// Whatever is stored goes through clamp_db, including a level that was already there.
	if (p.s.has_db)
		p.s.db = clamp_db(p.s.db);
	p.write_settings = !same(f.s, s);
	return p;
}

} // namespace

Decision decide(const SourceFacts &f)
{
	Decision d;
	// The level that is stored, or the fader's when none is: always finite.
	const float own_db = f.s.has_db ? clamp_db(f.s.db) : clamp_db(f.fader_db);
	d.shown_db = own_db;
	// R22: OBS's own monitoring wins over a stored OWN, whatever the row is.
	d.write_mode_off = f.core != CoreMon::Off && f.s.mode == Mode::Own;

	if (!f.is_audio_input || f.feedback_capture) // R14: any member of the leak set
		return d;
	if (f.browser_unrouted) { // R12, R13
		d.row = RowState::NeedsSetup;
		return d;
	}
	if (!f.audio_active) // R10: never a normal row, whatever the mode
		return d;

	if (f.core == CoreMon::MonitorOnly) { // R7
		d.row = RowState::StockOnly;
		return d;
	}
	if (f.core == CoreMon::On) { // R6, R22
		d.row = f.mixer_hidden ? RowState::Hidden : RowState::Stock;
		d.shown_db = f.fader_db;
		d.can_enter_own = !f.conflict;
		return d;
	}
	if (f.s.mode == Mode::Off) {
		d.row = f.mixer_hidden ? RowState::Hidden : RowState::Off; // R19
		d.can_enter_own = true;                                    // also during the conflict (R31)
		return d;
	}

	d.attach = true;
	d.can_enter_own = true;
	d.twin_mul = db_to_mul(own_db);
	if (f.conflict) { // R31
		d.row = RowState::OwnBlocked;
	} else if (f.s.muted) {
		d.row = RowState::OwnMuted;
	} else {
		d.row = RowState::Own;
		d.forward = true;
	}
	return d;
}

ActionPlan plan_action(const SourceFacts &f, const UserAction &a)
{
	const Decision d = decide(f);
	if (d.row == RowState::Hidden || d.row == RowState::NeedsSetup)
		return refuse(f, "not_listed");
	if (d.row == RowState::StockOnly)
		return refuse(f, "monitor_only");

	SourceSettings s = f.s;
	if (d.row == RowState::Stock) // R22: a stale OWN is dropped by any action
		s.mode = Mode::Off;
	switch (a.kind) {
	case UserAction::ToggleEar: {
		if (d.row == RowState::Off) {
			// R2: the remembered level, else the fader's
			s.db = f.s.has_db ? clamp_db(f.s.db) : clamp_db(f.fader_db);
			s.has_db = true;
			s.mode = Mode::Own;
			s.muted = false; // the ear means "heard"; mute-for-me is its own button
			return accept(f, s);
		}
		s.mode = Mode::Off;
		ActionPlan p = accept(f, s);
		if (d.row == RowState::Stock)
			p.set_core_monitoring = false;
		return p;
	}
	case UserAction::SetLevel: {
		s.db = clamp_db(a.db);
		s.has_db = true;
		if (d.row == RowState::Stock) { // R3
			if (f.conflict)
				return refuse(f, "blocked");
			s.mode = Mode::Own;
			ActionPlan p = accept(f, s);
			p.set_core_monitoring = false;
			return p;
		}
		return accept(f, s);
	}
	case UserAction::SetMuted:
		s.muted = a.muted;
		return accept(f, s);
	case UserAction::UseStock: { // R5
		if (d.row == RowState::Stock)
			return accept(f, s);
		s.mode = Mode::Off;
		ActionPlan p = accept(f, s);
		p.detach_first = true;
		p.set_core_monitoring = true;
		return p;
	}
	}
	return refuse(f, "not_listed");
}

} // namespace jbm
