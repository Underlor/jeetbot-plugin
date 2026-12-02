#include "doctest.h"

#include "core/gain.hpp"
#include "core/state.hpp"

#include <cmath>
#include <cstring>
#include <limits>

using namespace jbm;

namespace {
constexpr float kInf = std::numeric_limits<float>::infinity();

// A listed, active source that was never touched.
SourceFacts base()
{
	SourceFacts f;
	f.is_audio_input = true;
	f.audio_active = true;
	return f;
}

SourceFacts own(float db = -18.0f)
{
	SourceFacts f = base();
	f.s.mode = Mode::Own;
	f.s.has_db = true;
	f.s.db = db;
	return f;
}

UserAction toggle()
{
	return UserAction{UserAction::ToggleEar};
}
UserAction level(float db)
{
	UserAction a{UserAction::SetLevel};
	a.db = db;
	return a;
}
UserAction mute(bool m)
{
	UserAction a{UserAction::SetMuted};
	a.muted = m;
	return a;
}
UserAction stock()
{
	return UserAction{UserAction::UseStock};
}

// What the controller does with a plan: store the settings, set core monitoring.
SourceFacts apply(SourceFacts f, const ActionPlan &p)
{
	f.s = p.s;
	if (p.set_core_monitoring)
		f.core = *p.set_core_monitoring ? CoreMon::On : CoreMon::Off;
	return f;
}
} // namespace

TEST_CASE("R1 untouched_source_is_passive")
{
	const Decision d = decide(base());
	CHECK(d.row == RowState::Off);
	CHECK_FALSE(d.attach);
	CHECK_FALSE(d.forward);
	CHECK_FALSE(d.write_mode_off);
}

TEST_CASE("R2 ear_on_uses_remembered_level_else_fader")
{
	SourceFacts f = base();
	f.fader_db = -7.0f;
	ActionPlan p = plan_action(f, toggle());
	REQUIRE(p.ok);
	CHECK(p.s.mode == Mode::Own);
	CHECK(p.s.has_db);
	CHECK(p.s.db == doctest::Approx(-7.0f));
	CHECK(p.write_settings);
	CHECK_FALSE(p.set_core_monitoring.has_value()); // OBS's own monitoring stays off

	f.s.has_db = true;
	f.s.db = -30.0f;
	p = plan_action(f, toggle());
	REQUIRE(p.ok);
	CHECK(p.s.db == doctest::Approx(-30.0f));

	const Decision d = decide(apply(f, p));
	CHECK(d.row == RowState::Own);
	CHECK(d.attach);
	CHECK(d.forward);
	CHECK(d.twin_mul == doctest::Approx(db_to_mul(-30.0f)));
}

TEST_CASE("R2 ear_on_clears_mute_for_me")
{
	SourceFacts f = base();
	f.s.muted = true;
	f.s.has_db = true;
	f.s.db = -20.0f;
	const ActionPlan p = plan_action(f, toggle());
	REQUIRE(p.ok);
	CHECK_FALSE(p.s.muted);
	const Decision d = decide(apply(f, p));
	CHECK(d.row == RowState::Own);
	CHECK(d.forward);
}

TEST_CASE("R3 slider_in_stock_takes_over")
{
	SourceFacts f = base();
	f.core = CoreMon::On;
	const ActionPlan p = plan_action(f, level(-12.0f));
	REQUIRE(p.ok);
	CHECK(p.s.mode == Mode::Own);
	CHECK(p.s.db == doctest::Approx(-12.0f));
	REQUIRE(p.set_core_monitoring.has_value());
	CHECK_FALSE(*p.set_core_monitoring);
	const Decision d = decide(apply(f, p));
	CHECK(d.row == RowState::Own);
	CHECK(d.forward);
}

TEST_CASE("R4 fader_does_not_move_own_level")
{
	SourceFacts f = own(-18.0f);
	const Decision a = decide(f);
	f.fader_db = -40.0f;
	const Decision b = decide(f);
	CHECK(a.row == RowState::Own);
	CHECK(b.row == RowState::Own);
	CHECK(a.twin_mul == b.twin_mul);
	CHECK(a.shown_db == b.shown_db);
}

TEST_CASE("R5 use_stock_detaches_first_then_core_on")
{
	const SourceFacts f = own();
	const ActionPlan p = plan_action(f, stock());
	REQUIRE(p.ok);
	CHECK(p.detach_first);
	REQUIRE(p.set_core_monitoring.has_value());
	CHECK(*p.set_core_monitoring);
	CHECK(p.s.mode == Mode::Off);
	CHECK(p.write_settings);
	const Decision d = decide(apply(f, p));
	CHECK(d.row == RowState::Stock);
	CHECK_FALSE(d.attach);
	CHECK_FALSE(d.write_mode_off);
}

TEST_CASE("R6 core_on_while_own_becomes_stock")
{
	SourceFacts f = own();
	f.core = CoreMon::On;
	f.fader_db = -5.0f;
	const Decision d = decide(f);
	CHECK(d.row == RowState::Stock);
	CHECK_FALSE(d.attach);
	CHECK_FALSE(d.forward);
	CHECK(d.write_mode_off);
	CHECK(d.shown_db == doctest::Approx(-5.0f));
}

TEST_CASE("R7 monitor_only_is_read_only")
{
	SourceFacts f = base();
	f.core = CoreMon::MonitorOnly;
	const Decision d = decide(f);
	CHECK(d.row == RowState::StockOnly);
	CHECK_FALSE(d.can_enter_own);
	CHECK_FALSE(d.attach);
	const UserAction all[] = {toggle(), level(-10.0f), mute(true), stock()};
	for (const UserAction &a : all) {
		const ActionPlan p = plan_action(f, a);
		CHECK_FALSE(p.ok);
		CHECK(std::strcmp(p.error, "monitor_only") == 0);
		CHECK_FALSE(p.write_settings);
		CHECK_FALSE(p.set_core_monitoring.has_value());
	}
}

TEST_CASE("R8 R9 stream_mute_and_ptt_do_not_stop_own")
{
	// The facts carry no stream mute or push-to-talk state: a source whose fader is all the way down
	// (or that is muted/keyed off for the stream) is still heard at its own level.
	SourceFacts f = own(-18.0f);
	f.fader_db = -kInf;
	const Decision d = decide(f);
	CHECK(d.row == RowState::Own);
	CHECK(d.forward);
	CHECK(d.twin_mul == doctest::Approx(db_to_mul(-18.0f)));
}

TEST_CASE("R10 inactive_source_is_not_played")
{
	SourceFacts f = own();
	f.audio_active = false;
	Decision d = decide(f);
	CHECK(d.row == RowState::Hidden);
	CHECK_FALSE(d.attach);
	CHECK_FALSE(d.forward);
	f.audio_active = true; // resumes when active again
	d = decide(f);
	CHECK(d.row == RowState::Own);
	CHECK(d.forward);
	// an inactive source is never a normal row, whatever its mode
	f = base();
	f.audio_active = false;
	CHECK(decide(f).row == RowState::Hidden);
}

TEST_CASE("R12 browser_without_control_audio_needs_setup")
{
	SourceFacts f = base();
	f.audio_active = false; // such a source reports no audio
	f.browser_unrouted = true;
	Decision d = decide(f);
	CHECK(d.row == RowState::NeedsSetup);
	CHECK_FALSE(d.attach);
	CHECK_FALSE(d.forward);
	f.browser_unrouted = false;
	f.audio_active = true; // ticking the box makes it a normal row
	CHECK(decide(f).row == RowState::Off);
}

TEST_CASE("R13 unticking_control_audio_detaches_and_keeps_setting")
{
	SourceFacts f = own(-20.0f);
	f.browser_unrouted = true;
	const Decision d = decide(f);
	CHECK(d.row == RowState::NeedsSetup);
	CHECK_FALSE(d.attach);
	CHECK_FALSE(d.write_mode_off); // the setting is kept
	f.browser_unrouted = false;
	CHECK(decide(f).row == RowState::Own);
}

TEST_CASE("R14 feedback_capture_is_not_listed")
{
	SourceFacts f = own();
	f.feedback_capture = true;
	Decision d = decide(f);
	CHECK(d.row == RowState::Hidden);
	CHECK_FALSE(d.attach);
	CHECK_FALSE(d.forward);
	const ActionPlan p = plan_action(f, toggle());
	CHECK_FALSE(p.ok);
	CHECK(std::strcmp(p.error, "not_listed") == 0);
	f.feedback_capture = false; // the capture moved to another device
	CHECK(decide(f).row == RowState::Own);
}

TEST_CASE("R15 global_source_is_listed_like_any")
{
	// A global source (Mic/Aux) differs from a scene source only in being always active.
	const SourceFacts f = own();
	CHECK(decide(f).row == RowState::Own);
	CHECK(decide(base()).row == RowState::Off);
}

TEST_CASE("R19 mixer_hidden_hides_all_but_own")
{
	SourceFacts f = base();
	f.mixer_hidden = true;
	CHECK(decide(f).row == RowState::Hidden);
	f.core = CoreMon::On;
	CHECK(decide(f).row == RowState::Hidden);
	f = own();
	f.mixer_hidden = true;
	CHECK(decide(f).row == RowState::Own);
	f.s.muted = true;
	CHECK(decide(f).row == RowState::OwnMuted);
	f.conflict = true;
	CHECK(decide(f).row == RowState::OwnBlocked);
}

TEST_CASE("R22 stock_wins_over_stored_own")
{
	SourceFacts f = own();
	f.core = CoreMon::On;
	const Decision d = decide(f);
	CHECK(d.row == RowState::Stock);
	CHECK(d.write_mode_off);
	CHECK_FALSE(d.attach);
	f.core = CoreMon::MonitorOnly;
	CHECK(decide(f).write_mode_off);
	f.core = CoreMon::On;
	f.s.mode = Mode::Off;
	CHECK_FALSE(decide(f).write_mode_off);
}

TEST_CASE("ear_arms_during_conflict")
{
	// R31
	SourceFacts f = base();
	f.conflict = true;
	CHECK(decide(f).can_enter_own);
	const ActionPlan p = plan_action(f, toggle());
	REQUIRE(p.ok);
	CHECK(p.s.mode == Mode::Own);
	const Decision d = decide(apply(f, p));
	CHECK(d.row == RowState::OwnBlocked);
	CHECK(d.attach);
	CHECK_FALSE(d.forward); // never a second copy on the stream
}

TEST_CASE("slider_takeover_refused_during_conflict")
{
	// R31
	SourceFacts f = base();
	f.core = CoreMon::On;
	f.conflict = true;
	CHECK_FALSE(decide(f).can_enter_own);
	const ActionPlan p = plan_action(f, level(-12.0f));
	CHECK_FALSE(p.ok);
	CHECK(std::strcmp(p.error, "blocked") == 0);
	CHECK_FALSE(p.write_settings);
	CHECK_FALSE(p.set_core_monitoring.has_value());
	CHECK(decide(f).row == RowState::Stock); // STOCK untouched by the conflict
}

TEST_CASE("R31 own_blocked_is_silent_but_ready")
{
	SourceFacts f = own();
	f.conflict = true;
	const Decision d = decide(f);
	CHECK(d.row == RowState::OwnBlocked);
	CHECK(d.attach);
	CHECK_FALSE(d.forward);
	CHECK(d.twin_mul == doctest::Approx(db_to_mul(-18.0f)));
	// use_stock and ear off work during the conflict
	CHECK(plan_action(f, stock()).ok);
	CHECK(plan_action(f, toggle()).ok);
}

TEST_CASE("R32 conflict_ends_own_resumes")
{
	SourceFacts f = own();
	f.conflict = true;
	CHECK(decide(f).row == RowState::OwnBlocked);
	f.conflict = false;
	const Decision d = decide(f);
	CHECK(d.row == RowState::Own);
	CHECK(d.forward);
}

TEST_CASE("own_muted_attaches_but_does_not_forward")
{
	SourceFacts f = own();
	f.s.muted = true;
	const Decision d = decide(f);
	CHECK(d.row == RowState::OwnMuted);
	CHECK(d.attach);
	CHECK_FALSE(d.forward);
	const ActionPlan p = plan_action(own(), mute(true));
	REQUIRE(p.ok);
	CHECK(p.s.muted);
	CHECK(p.write_settings);
}

TEST_CASE("ear_off_from_own_and_stock")
{
	ActionPlan p = plan_action(own(), toggle());
	REQUIRE(p.ok);
	CHECK(p.s.mode == Mode::Off);
	CHECK(p.s.has_db); // the level is remembered
	CHECK_FALSE(p.set_core_monitoring.has_value());

	SourceFacts f = base();
	f.core = CoreMon::On;
	p = plan_action(f, toggle());
	REQUIRE(p.ok);
	REQUIRE(p.set_core_monitoring.has_value());
	CHECK_FALSE(*p.set_core_monitoring);
	CHECK_FALSE(p.write_settings); // mode was already off
	CHECK(decide(apply(f, p)).row == RowState::Off);
}

TEST_CASE("set_level_in_own_and_off")
{
	ActionPlan p = plan_action(own(), level(-40.0f));
	REQUIRE(p.ok);
	CHECK(p.s.mode == Mode::Own);
	CHECK(p.s.db == doctest::Approx(-40.0f));
	CHECK_FALSE(p.set_core_monitoring.has_value());

	p = plan_action(base(), level(-40.0f)); // Off: the level is stored, the ear stays off
	REQUIRE(p.ok);
	CHECK(p.s.mode == Mode::Off);
	CHECK(p.s.has_db);
	CHECK(p.s.db == doctest::Approx(-40.0f));
}

TEST_CASE("R22 any_action_in_stock_drops_stale_own")
{
	SourceFacts f = own();
	f.core = CoreMon::On;
	const ActionPlan p = plan_action(f, mute(true));
	REQUIRE(p.ok);
	CHECK(p.s.mode == Mode::Off);
	CHECK(p.write_settings);
	CHECK_FALSE(decide(apply(f, p)).write_mode_off);
}

TEST_CASE("use_stock_in_stock_changes_nothing")
{
	SourceFacts f = base();
	f.core = CoreMon::On;
	const ActionPlan p = plan_action(f, stock());
	REQUIRE(p.ok);
	CHECK_FALSE(p.write_settings);
	CHECK_FALSE(p.detach_first);
	CHECK_FALSE(p.set_core_monitoring.has_value());
}

TEST_CASE("unlisted_rows_refuse_every_action")
{
	SourceFacts f = base();
	f.audio_active = false;
	const UserAction all[] = {toggle(), level(-10.0f), mute(true), stock()};
	for (const UserAction &a : all) {
		const ActionPlan p = plan_action(f, a);
		CHECK_FALSE(p.ok);
		CHECK(std::strcmp(p.error, "not_listed") == 0);
	}
}

TEST_CASE("bottom_level_is_stored_finite")
{
	// R21: JSON drops a non-finite number and the level would come back as 0 dB
	ActionPlan p = plan_action(base(), level(-kInf));
	REQUIRE(p.ok);
	CHECK(p.s.has_db);
	CHECK(p.s.db == kMinDb);

	SourceFacts f = base();
	f.fader_db = -kInf;
	p = plan_action(f, toggle());
	REQUIRE(p.ok);
	CHECK(p.s.has_db);
	CHECK(p.s.db == kMinDb);
	const Decision d = decide(apply(f, p));
	CHECK(d.row == RowState::Own);
	CHECK(d.twin_mul == 0.0f);

	for (float v : {kInf, std::nanf(""), 12.0f, -200.0f}) {
		p = plan_action(base(), level(v));
		REQUIRE(p.ok);
		CHECK(std::isfinite(p.s.db));
		CHECK(p.s.db >= kMinDb);
		CHECK(p.s.db <= kMaxDb);
	}
}

TEST_CASE("invariants_exhaustive")
{
	const float fader[] = {-kInf, -18.0f, 0.0f};
	const float stored[] = {-kInf, -96.0f, -18.0f, 0.0f};
	const CoreMon cores[] = {CoreMon::Off, CoreMon::On, CoreMon::MonitorOnly};
	const UserAction actions[] = {toggle(), level(-kInf), level(-18.0f), mute(true), mute(false), stock()};
	long combos = 0;
	for (unsigned bits = 0; bits < (1u << 9); ++bits) {
		for (CoreMon core : cores)
			for (float fd : fader)
				for (float sdb : stored) {
					SourceFacts f;
					f.is_audio_input = bits & 1;
					f.audio_active = bits & 2;
					f.feedback_capture = bits & 4;
					f.browser_unrouted = bits & 8;
					f.mixer_hidden = bits & 16;
					f.conflict = bits & 32;
					f.s.mode = (bits & 64) ? Mode::Own : Mode::Off;
					f.s.has_db = bits & 128;
					f.s.muted = bits & 256;
					f.s.db = sdb;
					f.core = core;
					f.fader_db = fd;
					++combos;

					const Decision d = decide(f);
					// never two copies, and "for me" never reaches the stream
					if (d.forward) {
						CHECK(d.attach);
						CHECK(f.core == CoreMon::Off);
						CHECK_FALSE(f.conflict);
						CHECK_FALSE(f.s.muted);
						CHECK(f.s.mode == Mode::Own);
						CHECK(f.audio_active);
						CHECK_FALSE(f.feedback_capture);
					}
					if (d.attach)
						CHECK((d.row == RowState::Own || d.row == RowState::OwnMuted ||
						       d.row == RowState::OwnBlocked));
					// stale persistence: STOCK wins
					if (f.core != CoreMon::Off && f.s.mode == Mode::Own)
						CHECK(d.write_mode_off);
					CHECK(std::isfinite(d.twin_mul));

					for (const UserAction &a : actions) {
						const ActionPlan p = plan_action(f, a);
						// never a change to a MonitorOnly source's core monitoring
						if (f.core == CoreMon::MonitorOnly) {
							CHECK_FALSE(p.set_core_monitoring.has_value());
							CHECK_FALSE(p.ok);
						}
						if (!p.ok) {
							CHECK(p.error != nullptr);
							CHECK_FALSE(p.write_settings);
							CHECK_FALSE(p.set_core_monitoring.has_value());
							continue;
						}
						CHECK(p.error == nullptr);
						// what is stored is finite
						if (p.s.has_db) {
							CHECK(std::isfinite(p.s.db));
							CHECK(p.s.db >= kMinDb);
							CHECK(p.s.db <= kMaxDb);
						}
						// core on is only ever paired with mode off
						if (p.set_core_monitoring && *p.set_core_monitoring)
							CHECK(p.s.mode == Mode::Off);
						// the state after the plan is applied is consistent
						const Decision after = decide(apply(f, p));
						CHECK_FALSE(after.write_mode_off);
						if (after.forward)
							CHECK_FALSE(f.core == CoreMon::MonitorOnly);
					}
				}
	}
	CHECK(combos == 512 * 3 * 3 * 4);
}
