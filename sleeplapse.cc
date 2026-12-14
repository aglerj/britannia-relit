/*
 *  sleeplapse.cc - Sleeping as a time-lapse (sleeplapse.h).
 *
 *  Copyright (C) 2026 Britannia Relit. Distributed under the GNU GPL, version 2
 *  or later, like Exult.
 */

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "sleeplapse.h"

#include "Configuration.h"
#include "actions.h"
#include "actors.h"
#include "chunks.h"
#include "dir.h"
#include "game.h"
#include "gameclk.h"
#include "gamemap.h"
#include "gamewin.h"
#include "ignore_unused_variable_warning.h"
#include "party.h"
#include "paths.h"
#include "schedule.h"
#include "shapeinf.h"
#include "ucmachine.h"
#include "ucsched.h"
#include "relit_sounds.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr int   step_ms          = 20;      // How often the clock moves on.
constexpr int   min_ms           = 3000;    // The shortest lapse.
constexpr int   park_extra_ms    = 2000;    // The wake-up waits this past the lapse's end
											// (in case it's lost, say to a restored game).
constexpr int   wake_ms          = 200;     // From the lapse's end to the wake-up.
constexpr int   hurry_ms         = 800;     // A hurried lapse ends this soon.
constexpr int   grace_ms         = 1000;    // Clicks this soon after the start (past
											// "Pleasant dreams.") don't hurry it.
constexpr float cloud_per_minute = 0.35f;    // Seconds of cloud drift per game minute.

bool  armed        = false;    // The sleep usecode is running.
bool  fade_skipped = false;    // Its fade out was skipped: skip the fade in.
int   pending      = 0;        // Minutes it asked the clock to advance.
float clouds       = 0;        // Cloud drift ahead (seconds).

int Seconds_per_night() {
	int secs = 10;
	config->value("config/gameplay/sleep_timelapse_seconds", secs, 10);
	return std::clamp(secs, 0, 120);
}

// Under the stars, by the fire, the night goes by slower.
int Seconds_per_camp() {
	int secs = 20;
	config->value("config/gameplay/camp_timelapse_seconds", secs, 20);
	return std::clamp(secs, 1, 120);
}

/*
 *  A camp: on a bedroll, a fire is lit at its foot and the companions walk
 *  over and bed down round it.  The fire burns out towards morning, and
 *  they're up before the Avatar.
 */

constexpr int   bedroll_shape  = 1011;    // Unrolled (the bedroll is 583).
constexpr int   camp_walk_ms   = 2500;    // Who hasn't walked to their place by then is put there.
constexpr float douse_at       = 0.9f;    // Through the lapse when the fire goes out.
constexpr int   body_long      = 4;       // Tiles a sleeper's art covers, lying.
constexpr int   body_wide      = 2;

// The unrolled bedroll's frame.
int Bedroll_frame() {
	return GAME_SI ? 21 : 17;
}

// The campfire, and its frame burning.  The Black Gate's has a burnt-out
// frame too (0): it's laid so, and left so.  Serpent Isle's only burns: it's
// there from when they've lain down until it would have burnt out.
int Campfire_shape() {
	return GAME_SI ? 796 : 825;
}

int Campfire_lit() {
	return GAME_SI ? 3 : 1;
}

bool Campfire_burns_out() {
	return !GAME_SI;
}

struct Camper {
	Game_object_weak npc;
	Tile_coord       spot;     // Where they lie (for the lying frame).
	int              frame;    // Lying.
	bool             down;
};

class Camp {
	Game_object_weak    fire;
	Tile_coord          fire_at{-1, -1, -1};    // Its place (kept free until it's lit).
	std::vector<Camper> campers;
	unsigned long       pitched = 0;
	bool                lit     = false;

	static Actor* Npc_of(const Camper& c) {
		const Game_object_shared obj = c.npc.lock();
		return obj ? obj->as_actor() : nullptr;
	}

	// Is the area (anchored at its south-east corner, as objects are) free
	// for the shape on the ground at this lift?
	static bool Free(const TileRect& r, int shape, int frame, int lift, Tile_coord& at) {
		const Tile_coord t = Map_chunk::find_spot(Tile_coord(r.x + r.w - 1, r.y + r.h - 1, lift), 0, shape, frame, 0);
		if (t.tx < 0 || t.tz != lift) {
			return false;
		}
		at = t;
		return true;
	}

public:
	void pitch(Game_object* bed) {
		strike();
		Game_window* gwin = Game_window::get_instance();
		Actor*       av   = gwin->get_main_actor();
		if (!av || bed->get_shapenum() != bedroll_shape || bed->get_framenum() != Bedroll_frame()) {
			return;
		}
		Relit_sounds::play("bedroll", 130);
		const TileRect    bfoot = bed->get_footprint();
		const int         lift  = bed->get_lift();
		const int         campfire_shape = Campfire_shape();
		const int         lit_frame      = Campfire_lit();
		const Shape_info& finfo          = ShapeID::get_info(campfire_shape);
		const int         fw             = finfo.get_3d_xtiles(lit_frame);
		const int         fh             = finfo.get_3d_ytiles(lit_frame);
		// The fire: at the bedroll's foot (south, towards the viewer) if
		// there's room, else at a side, a tile clear of it.
		static const int sides[][2] = {
				{ 0,  1},
				{ 1,  0},
				{-1,  0},
				{ 0, -1},
				{ 1,  1},
				{-1,  1},
				{ 1, -1},
				{-1, -1}
        };
		TileRect   frect;
		Tile_coord fat(-1, -1, -1);
		for (const auto& side : sides) {
			frect = TileRect(
					side[0] > 0 ? bfoot.x + bfoot.w + 1 : side[0] < 0 ? bfoot.x - 1 - fw : bfoot.x + (bfoot.w - fw) / 2,
					side[1] > 0 ? bfoot.y + bfoot.h + 1 : side[1] < 0 ? bfoot.y - 1 - fh : bfoot.y + (bfoot.h - fh) / 2, fw, fh);
			if (Free(frect, campfire_shape, lit_frame, lift, fat)) {
				break;
			}
			fat.tx = -1;
		}
		if (fat.tx < 0) {
			return;    // No room: they stand about, as in the game.
		}
		// Laid unlit (as burnt out, which doesn't burn): lit once they've
		// walked past it and lain down.
		fire_at = fat;
		if (Campfire_burns_out()) {
			const Game_object_shared fire_obj = gwin->get_map()->create_ireg_object(campfire_shape, 0);
			fire_obj->set_flag(Obj_flags::is_temporary);
			fire_obj->move(fat);
			fire = weak_from_obj(fire_obj.get());
		}
		pitched = Game::get_ticks();
		lit     = false;

		// The companions: spread round the fire, the Avatar's bedroll taking
		// one of the places.
		std::vector<Actor*> party;
		Party_manager*      pm = gwin->get_party_man();
		for (int i = 0; i < pm->get_count(); i++) {
			Actor* npc = gwin->get_npc(pm->get_member(i));
			if (npc && npc != av && !npc->is_dead() && !npc->get_flag(Obj_flags::asleep)
				&& !npc->get_flag(Obj_flags::paralyzed) && npc->get_tile().tz / 5 == lift / 5 && npc->distance(bed) <= 20) {
				party.push_back(npc);
			}
		}
		const float           fcx   = frect.x + fw * 0.5f;
		const float           fcy   = frect.y + fh * 0.5f;
		const float           to_av = std::atan2(bfoot.y + bfoot.h * 0.5f - fcy, bfoot.x + bfoot.w * 0.5f - fcx);
		const float           step  = 2 * 3.14159265f / float(party.size() + 1);
		std::vector<TileRect> taken = {TileRect(bfoot).enlarge(1)};
		TileRect              near_fire(frect);
		near_fire.enlarge(1);
		for (size_t k = 0; k < party.size(); k++) {
			Actor*            npc   = party[k];
			const float       place = to_av + step * float(k + 1);
			bool              found = false;
			// Near the place, swinging either way and further out until
			// there's room.
			for (int tries = 0; tries < 30 && !found; tries++) {
				const float       swing = float((tries % 10 + 1) / 2) * 0.3f * (tries % 2 ? 1.0f : -1.0f);
				const float       ang   = place + swing;
				const float       c     = std::cos(ang);
				const float       s     = std::sin(ang);
				const int         north_fr = npc->get_dir_framenum(north, Actor::sleep_frame);
				const int         west_fr  = npc->get_dir_framenum(west, Actor::sleep_frame);
				// Lying with the fire at their feet, along the line to it (the
				// west-facing one lies along x, as in the east-west beds).
				const bool        along_x = std::fabs(c) >= std::fabs(s);
				const int         frame   = along_x ? west_fr : north_fr;
				// Room for the whole body: its art is longer than its footprint.
				const int         xs  = along_x ? body_long : body_wide;
				const int         ys  = along_x ? body_wide : body_long;
				const float       rad = std::max(fw, fh) * 0.5f + 1.5f + body_long * 0.5f + float(tries / 10);
				const float       px  = fcx + c * rad;
				const float       py  = fcy + s * rad;
				const TileRect    r(int(std::floor(px - xs * 0.5f + 0.5f)), int(std::floor(py - ys * 0.5f + 0.5f)), xs, ys);
				Tile_coord        at;
				int               ground = 0;
				if (r.intersects(near_fire)
					|| std::any_of(taken.begin(), taken.end(), [&r](const TileRect& t) {
						   return r.intersects(t);
					   })
					|| Map_chunk::is_blocked(1, lift, r.x, r.y, r.w, r.h, ground, MOVE_WALK, 0) || ground != lift
					|| !Free(TileRect(r.x + r.w - 1, r.y + r.h - 1, 1, 1), npc->get_shapenum(), frame, lift, at)) {
					continue;
				}
				found = true;
				taken.push_back(r);
				campers.push_back({weak_from_obj(npc), at, frame, false});
				// Over there (not loitering, as the game has them).
				npc->set_schedule_type(Schedule::wait);
				Actor_pathfinder_client cost(npc, 0);
				if (Actor_action* path = Path_walking_actor_action::create_path(npc->get_tile(), at, cost)) {
					npc->set_action(path);
					npc->start(gwin->get_std_delay());
				}
			}
		}
		gwin->set_all_dirty();
	}

	// Each step: those who've got to their places lie down.
	void settle(unsigned long now, float through) {
		const bool late = now - pitched >= camp_walk_ms;
		for (Camper& c : campers) {
			Actor* npc = Npc_of(c);
			if (c.down || !npc || npc->is_dead()) {
				c.down = true;
				continue;
			}
			const Tile_coord t = npc->get_tile();
			if (!late && !(t.tx == c.spot.tx && t.ty == c.spot.ty) && npc->get_action()) {
				continue;
			}
			c.down = true;
			npc->set_action(nullptr);
			npc->change_frame(c.frame);
			npc->force_sleep();
			npc->move(c.spot);
			// (So their sleep lasts: the timer wakes those on other schedules.)
			npc->set_schedule_type(Schedule::sleep);
		}
		Game_object_shared fire_obj = fire.lock();
		if (!lit && fire_at.tx >= 0 && std::all_of(campers.begin(), campers.end(), [](const Camper& c) {
				return c.down;
			})) {
			lit = true;
			if (!fire_obj && !Campfire_burns_out() && through < douse_at) {
				fire_obj = Game_window::get_instance()->get_map()->create_ireg_object(Campfire_shape(), Campfire_lit());
				fire_obj->set_flag(Obj_flags::is_temporary);
				fire_obj->move(fire_at);
				fire = weak_from_obj(fire_obj.get());
			} else if (fire_obj) {
				fire_obj->change_frame(Campfire_lit());
			}
		} else if (lit && through >= douse_at && fire_obj) {
			if (!Campfire_burns_out()) {
				douse();
			} else if (fire_obj->get_framenum() != 0) {
				fire_obj->change_frame(0);    // Burnt out, smoking.
			}
		}
	}

	// A fire that can't burn out is taken away.
	void douse() {
		const Game_object_shared fire_obj = fire.lock();
		if (fire_obj && !Campfire_burns_out()) {
			Game_window::get_instance()->add_dirty(fire_obj.get());
			fire_obj->remove_this();
		}
		fire = Game_object_weak();
	}

	// Up they get (the wake-up has them follow the Avatar again too).
	void strike() {
		for (const Camper& c : campers) {
			Actor* npc = Npc_of(c);
			if (npc && !npc->is_dead() && npc->get_schedule_type() != Schedule::combat) {
				npc->set_schedule_type(Schedule::follow_avatar);
			}
		}
		campers.clear();
		douse();
		fire_at = Tile_coord(-1, -1, -1);
	}
};

Camp camp;

/*
 *  The clock running on.
 */

class Lapse : public Time_sensitive {
	long                         total   = 0;    // Clock ticks to add.
	long                         done    = 0;    // Added so far.
	long                         length  = 0;    // Milliseconds it takes.
	long                         elapsed = 0;    // Milliseconds through it.
	long                         rate    = 1;    // > 1 when hurried.
	unsigned long                last    = 0;
	unsigned long                started = 0;
	Game_object_weak             bed;
	std::vector<Usecode_script*> held;    // The wake-up scripts (on the bed).

	// The bed's scripts, still queued.
	template <typename Fn>
	void each_script(Fn fn) {
		const Game_object_shared bed_obj = bed.lock();
		Time_queue*              tq      = Game_window::get_instance()->get_tqueue();
		if (!bed_obj) {
			return;
		}
		for (Usecode_script* scr = Usecode_script::find(bed_obj.get()); scr; scr = Usecode_script::find(bed_obj.get(), scr)) {
			if (tq->find(scr)) {
				fn(scr);
			}
		}
	}

public:
	void start(Game_object* b, int minutes) {
		Game_window* gwin = Game_window::get_instance();
		Game_clock*  clock = gwin->get_clock();
		// To the minute the clock would have jumped to (Game_clock::increment
		// rounds to 15 minutes).
		minutes += 7;
		minutes -= minutes % 15;
		total   = std::max(0L, long(minutes) * ticks_per_minute - clock->get_ticks());
		done    = 0;
		elapsed = 0;
		rate    = 1;
		const bool camping = b->get_shapenum() == bedroll_shape && b->get_framenum() == Bedroll_frame();
		length = std::max(long(min_ms), long(camping ? Seconds_per_camp() : Seconds_per_night()) * 1000 * minutes / (8 * 60));
		bed     = weak_from_obj(b);
		// Hold the wake-up (the bed's script: the fade in, "Arise...") until
		// it's over.
		const unsigned long now = Game::get_ticks();
		Time_queue*         tq  = gwin->get_tqueue();
		held.clear();
		each_script([&](Usecode_script* scr) {
			const long delay = tq->find_delay(scr, now);
			tq->remove(scr);
			tq->add(now + delay + length + park_extra_ms, scr, gwin->get_usecode());
			held.push_back(scr);
		});
		camp.pitch(b);
		Relit_sounds::play("timelapse", 190);
		last    = now;
		started = now;
		tq->add(now + step_ms, this, nullptr);
	}

	void hurry() {
		if (Game::get_ticks() - started >= grace_ms) {
			rate = std::max(1L, (length - elapsed) / hurry_ms);
		}
	}

	// Done (or woken): the wake-up follows at once.
	void finish() {
		Game_window* gwin = Game_window::get_instance();
		Time_queue*  tq   = gwin->get_tqueue();
		tq->remove(this);
		if (elapsed >= length) {    // (Slept the night through, not woken.)
			Relit_sounds::play("dawn", 170);
		}
		camp.strike();
		const unsigned long now = Game::get_ticks();
		each_script([&](Usecode_script* scr) {
			// (Only those it held: compared, never followed, as a restored
			// game deletes them.)
			if (std::find(held.begin(), held.end(), scr) != held.end()) {
				tq->remove(scr);
				tq->add(now + wake_ms, scr, gwin->get_usecode());
			}
		});
		held.clear();
		gwin->set_all_dirty();
	}

	void handle_event(unsigned long curtime, uintptr udata) override {
		ignore_unused_variable_warning(udata);
		Game_window* gwin = Game_window::get_instance();
		Actor*       av   = gwin->get_main_actor();
		if (!av || !av->get_flag(Obj_flags::asleep)) {
			finish();    // Woken (attacked, say).
			return;
		}
		// (A long gap is a pause: the game's, or a hitch.)
		const long dt = std::clamp(long(curtime) - long(last), 0L, 100L);
		last          = curtime;
		elapsed       = std::min(length, elapsed + dt * rate);
		const double t    = double(elapsed) / double(length);
		const double ease = t * t * (3 - 2 * t);    // Slow to start and to end.
		const long   want = std::lround(ease * double(total));
		camp.settle(curtime, float(t));
		if (want > done) {
			gwin->get_clock()->advance_ticks(int(want - done));
			clouds += float(want - done) / ticks_per_minute * cloud_per_minute;
			done = want;
			gwin->set_all_dirty();
		}
		if (elapsed >= length) {
			finish();
			return;
		}
		gwin->get_tqueue()->add(curtime + step_ms, this, nullptr);
	}
};

Lapse lapse;
}    // namespace

namespace Sleep_lapse {
void begin_nap() {
	armed        = (GAME_BG || GAME_SI) && Seconds_per_night() > 0 && !lapse.in_queue();
	fade_skipped = false;
	pending      = 0;
}

void end_nap(Game_object* bed) {
	if (armed && pending > 0) {
		lapse.start(bed, pending);
	}
	armed   = false;
	pending = 0;
}

bool take_fade(bool fade_in) {
	if (!fade_in) {
		if (armed) {
			fade_skipped = true;
		}
		return armed;
	}
	const bool skip = fade_skipped;
	fade_skipped    = false;
	return skip;
}

bool take_advance(int minutes) {
	if (!armed || minutes <= 0) {
		return false;
	}
	pending += minutes;
	return true;
}

bool running() {
	return lapse.in_queue();
}

void hurry() {
	if (running()) {
		lapse.hurry();
	}
}

float cloud_time() {
	// (Kept small, for the shader's float.)
	return std::fmod(clouds, 100000.0f);
}

bool nap_nearest(int dist) {
	Actor* av = Game_window::get_instance()->get_main_actor();
	if (!av) {
		return false;
	}
	Game_object_vector beds;
	for (const int shape : {696, 1011, 583}) {    // Beds, a bedroll.
		av->find_nearby(beds, shape, dist, 0);
	}
	Game_object* best = nullptr;
	for (Game_object* obj : beds) {
		if (obj->get_owner()) {
			continue;    // A bedroll in somebody's pack: the one on the ground is meant.
		}
		if (!best || av->distance(obj) < av->distance(best)) {
			best = obj;
		}
	}
	if (!best) {
		return false;
	}
	best->activate();    // As a double-click.
	return true;
}
}    // namespace Sleep_lapse
