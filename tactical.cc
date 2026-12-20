/*
 *  tactical.cc - Tactical combat mode: real time with pause, auto-pause
 *  triggers, standing orders and a visible action gauge.
 *
 *  Copyright (C) 2026 Britannia Relit. Distributed under the GNU GPL, version 2
 *  or later, like Exult.
 */

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "tactical.h"

#include "CombatOrder_gump.h"
#include "Configuration.h"
#include "Gump_manager.h"
#include "actors.h"
#include "combat.h"
#include "combat_opts.h"
#include "databuf.h"
#include "effects.h"
#include "game.h"
#include "gamemap.h"
#include "gamerend.h"
#include "gamewin.h"
#include "hdtext.h"
#include "ibuf8.h"
#include "lightrender.h"
#include "monstinf.h"
#include "mouse.h"
#include "paths.h"
#include "ready.h"
#include "schedule.h"
#include "screenframe.h"
#include "shapeinf.h"
#include "ucmachine.h"
#include "weaponinf.h"
#include "relit_sounds.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <vector>

namespace {
	struct Pending_order {    // Read from a save before the NPCs exist.
		int npc, kind, target, tx, ty, tz;
	};

	struct State {
		Tactical::Settings         settings;
		Game_object_weak           selected;
		Tactical::Targeting        targeting = Tactical::Targeting::none;
		std::string                reason;    // Why the game paused.
		std::string                message;   // Short feedback.
		uint32                     message_time = 0;
		bool                       engaged      = false;    // Enemies about.
		uint32                     last_enemy   = 0;
		uint32                     last_kill    = 0;    // When an enemy last died in this fight.
		uint32                     scan_time    = 0;
		uint32                     last_pause   = 0;
		int                        last_trigger = -1;
		bool                       slow         = false;
		bool                       resume_pending = false;
		uint32                     left_combat  = 0;    // When the player last ended combat.
		CombatOrder_gump*          gump           = nullptr;
		int                        gump_x = -1, gump_y = -1;    // Where the player put it; -1: the corner.
		bool                       gump_moved     = false;      // Not yet in the config.
		bool                       world_press    = false;      // The button went down on the world, not a gump.
		std::vector<Pending_order> pending;
	} st;

	const char* const trigger_names[Tactical::trigger_count]
			= {"enemy_sighted", "member_ready", "member_hurt", "member_down", "out_of_ammo", "spell_done", "target_slain"};
	const char* const trigger_labels[Tactical::trigger_count]
			= {"Pause: enemy sighted", "Pause: member ready", "Pause: member hurt", "Pause: member down",
			   "Pause: out of ammo",   "Pause: spell cast",   "Pause: target slain"};

	Game_window* window() {
		return Game_window::get_instance();
	}

	bool is_party(const Actor* actor) {
		return actor && (actor == window()->get_main_actor() || actor->is_in_party());
	}

	bool living(const Actor* actor) {
		return actor && !actor->is_dead() && actor->get_map() == window()->get_map();
	}

	bool can_take_orders(Actor* actor) {
		return living(actor) && is_party(actor) && !actor->get_flag(Obj_flags::asleep) && !actor->get_flag(Obj_flags::paralyzed)
			   && !actor->is_knocked_out() && actor->can_act_charmed();
	}

	// Somebody the party fights: hostile by alignment, or attacking a member.
	bool is_enemy(Actor* actor) {
		if (!living(actor) || is_party(actor)) {
			return false;
		}
		if (Combat_schedule::is_enemy(Actor::good, actor->get_effective_alignment())) {
			return true;
		}
		Game_object* target = actor->get_target();
		Actor*       victim = target ? target->as_actor() : nullptr;
		return victim && is_party(victim);
	}

	std::vector<Actor*> party_members() {
		std::vector<Actor*> result;
		Actor*              list[9];
		const int           count = window()->get_party(list, 1);
		for (int i = 0; i < count; ++i) {
			if (living(list[i])) {
				result.push_back(list[i]);
			}
		}
		return result;
	}

	std::vector<Actor*> enemies_near(int radius) {
		std::vector<Actor*> result;
		Actor_vector        nearby;
		window()->get_main_actor()->find_nearby_actors(nearby, c_any_shapenum, radius);
		for (Actor* actor : nearby) {
			if (is_enemy(actor)) {
				result.push_back(actor);
			}
		}
		return result;
	}

	// Enemies still fighting: alive and not knocked out. An unconscious foe
	// is beaten; the companions finish it off by themselves.
	bool foes_fighting(int radius) {
		for (Actor* foe : enemies_near(radius)) {
			if (!foe->is_knocked_out()) {
				return true;
			}
		}
		return false;
	}

	// Enemies the fight is not won without: alive, knocked out or not, and
	// not running away (as for the victory music, Combat_schedule::monster_died).
	bool foes_remaining(int radius) {
		for (Actor* foe : enemies_near(radius)) {
			if (foe->get_attack_mode() != Actor::flee) {
				return true;
			}
		}
		return false;
	}

	// Enemies engaging the party: a member's live target, or somebody
	// attacking a member.
	bool enemies_engaged() {
		Game_window* gw = window();
		for (Actor* member : party_members()) {
			Game_object* target = member->get_target();
			Actor*       foe    = target ? target->as_actor() : nullptr;
			if (foe && is_enemy(foe) && member->distance(foe) <= 24) {
				return true;
			}
			const int oppressor = member->get_oppressor();
			Actor*    attacker  = oppressor >= 0 ? gw->get_npc(oppressor) : nullptr;
			if (attacker && is_enemy(attacker) && attacker->get_target() == member && attacker->distance(member) <= 24) {
				return true;
			}
		}
		return false;
	}

	void dirty() {
		window()->set_all_dirty();
	}

	std::string reason_text(Tactical::Trigger trigger, Actor* who, const char* detail) {
		const std::string name = who ? who->get_name() : "Somebody";
		switch (trigger) {
		case Tactical::combat_start:
			return "Enemy sighted";
		case Tactical::member_ready:
			return name + " is ready for orders";
		case Tactical::member_hurt:
			return name + " is badly hurt";
		case Tactical::member_down:
			return name + " " + (detail ? detail : "is down");
		case Tactical::out_of_ammo:
			return name + " is out of ammunition";
		case Tactical::spell_done:
			return name + "'s spell is cast";
		case Tactical::target_slain:
			return name + "'s target has fallen";
		default:
			return "Paused";
		}
	}

	void set_slow(bool on) {
		if (on && !(Tactical::enabled() && window()->in_combat())) {
			window()->get_effects()->center_text("Slow motion needs tactical combat");
			return;
		}
		if (st.slow == on) {
			return;
		}
		st.slow = on;
		Game::set_time_scale(on ? 1.0f / std::max(2, st.settings.slow_divisor) : 1.0f);
		Relit_sounds::play(on ? "slowmo" : "resume", on ? 170 : 120);
		if (!Combat::is_paused()) {
			window()->get_effects()->center_text(on ? "Slow motion" : "Normal speed");
		}
		dirty();
	}

	void clear_orders() {
		for (Actor* member : party_members()) {
			member->get_combat_order().clear();
			member->get_combat_order().prompted = false;
		}
	}

	// Pause the game on 'who', or on the nearest member able to act.
	void pause_for(const std::string& reason, Actor* who) {
		st.reason = reason;
		if (!can_take_orders(who)) {
			who = nullptr;
			for (Actor* member : party_members()) {
				if (can_take_orders(member)) {
					who = member;
					break;
				}
			}
		}
		st.selected  = weak_from_obj(who);
		st.targeting = Tactical::Targeting::none;
		Combat::pause(true);
		if (st.gump) {
			st.gump->set_actor(who);
		}
		if (!Hd_text::available()) {
			window()->get_effects()->center_text(reason.c_str());    // No overlay banner.
		}
		dirty();
	}

	// The native-resolution overlay.
	constexpr uint32 ivory = 0xfff1e8d6, gold = 0xffd4b781, muted = 0xffa9b3af;
	constexpr uint32 green = 0xff83c9ae, red = 0xffdf9b8d, panel = 0xe6111c1c;
	int    hd_layer = -1, hd_width = 0, hd_height = 0;
	size_t hd_stamp = 0;

	struct Floating_result {
		Game_object_weak actor;
		Tile_coord       tile;
		int              offset_x = 0, offset_y = 0;
		uint32           born = 0, colour = 0;
		std::string      text;
	};

	std::vector<Floating_result> floating_results;

	struct Hud_rect {
		int x, y, w, h;

		bool contains(int px, int py) const {
			return px >= x && py >= y && px < x + w && py < y + h;
		}

		bool overlaps(const Hud_rect& o, int gap) const {
			return x < o.x + o.w + gap && x + w + gap > o.x && y < o.y + o.h + gap && y + h + gap > o.y;
		}
	};

	struct Hud_layout {
		int   width, height;
		int   logical_width, logical_height;
		float ratio_x, ratio_y;
		float scale;
		int   left, top, right, bottom;    // The game area, in overlay pixels.

		int px(float value) const {
			return int(std::lround(value * scale));
		}
	};

	Hud_layout hud_layout() {
		auto*      gw  = window();
		auto*      win = gw->get_win();
		Hud_layout l{};
		l.logical_width  = win->get_display_width();
		l.logical_height = win->get_display_height();
		SDL_FRect present{};
		SDL_GetRenderLogicalPresentationRect(SDL_GetRenderer(win->get_screen_window()), &present);
		Screen_frame::get().picture_rect(present);    // (Framed full screen: the picture is smaller than the screen.)
		l.width   = present.w > 0 ? int(std::lround(present.w)) : l.logical_width;
		l.height  = present.h > 0 ? int(std::lround(present.h)) : l.logical_height;
		l.ratio_x = l.width / float(std::max(1, l.logical_width));
		l.ratio_y = l.height / float(std::max(1, l.logical_height));
		l.scale   = std::clamp(std::min(l.width / 1024.0f, l.height / 760.0f), 0.7f, 3.0f);
		int left, top, right, bottom;
		win->game_to_screen(0, 0, false, left, top);
		win->game_to_screen(gw->get_width(), gw->get_height(), false, right, bottom);
		l.left   = std::max(0, int(std::lround(left * l.ratio_x)));
		l.top    = std::max(0, int(std::lround(top * l.ratio_y)));
		l.right  = std::min(l.width, int(std::lround(right * l.ratio_x)));
		l.bottom = std::min(l.height, int(std::lround(bottom * l.ratio_y)));
		return l;
	}

	void add_result(Actor* actor, const std::string& text, uint32 colour) {
		if (!actor) {
			return;
		}
		auto*        gw   = window();
		const auto   rect = gw->get_shape_rect(actor);
		const auto   tile = actor->get_tile();
		const uint32 now  = SDL_GetTicks();
		int          stack = 0;
		for (const auto& old : floating_results) {
			if (old.actor.lock().get() == actor && now - old.born < 800) {
				++stack;
			}
		}
		floating_results.push_back(
				{actor->weak_from_this(), tile, rect.x + rect.w / 2 - gw->tile_screen_x(tile.tx),
				 rect.y - gw->tile_screen_y(tile.ty) - 3 - stack * 6, now, colour, text});
		if (floating_results.size() > 32) {
			floating_results.erase(floating_results.begin());
		}
	}

	// The actor under the mouse, when it is over the world.
	Actor* hovered_actor() {
		auto*     gw = window();
		const int mx = Mouse::mouse()->get_mousex();
		const int my = Mouse::mouse()->get_mousey();
		if (mx < 0 || my < 0 || mx >= gw->get_width() || my >= gw->get_height() || gw->get_gump_man()->find_gump(mx, my)) {
			return nullptr;
		}
		Game_object* object = gw->find_object(mx, my);
		Actor*       actor  = object ? object->as_actor() : nullptr;
		return living(actor) ? actor : nullptr;
	}
}    // namespace

namespace Tactical {
	Settings& settings() {
		return st.settings;
	}

	const char* trigger_name(Trigger trigger) {
		return trigger_names[trigger];
	}

	const char* trigger_label(Trigger trigger) {
		return trigger_labels[trigger];
	}

	void load_config(Configuration* config) {
		Settings& s = st.settings;
		for (int i = 0; i < trigger_count; ++i) {
			std::string value;
			config->value(std::string("config/gameplay/combat/tactical/pause_") + trigger_names[i], value, "yes");
			s.triggers[i] = value != "no";
		}
		config->value("config/gameplay/combat/tactical/hurt_percent", s.hurt_percent, 33);
		s.hurt_percent = std::clamp(s.hurt_percent, 10, 90);
		config->value("config/gameplay/combat/tactical/slow_divisor", s.slow_divisor, 3);
		s.slow_divisor = std::clamp(s.slow_divisor, 2, 4);
		std::string value;
		config->value("config/gameplay/combat/tactical/hover_info", value, "yes");
		s.hover_info = value != "no";
		config->value("config/gameplay/combat/tactical/portrait_gauge", value, "yes");
		s.portrait_gauge = value != "no";
		config->value("config/gameplay/combat/tactical/floating_numbers", value, "yes");
		s.floating_numbers = value != "no";
		config->value("config/gameplay/combat/tactical/hit_stop", value, "yes");
		s.hit_stop = value != "no";
		config->value("config/gameplay/combat/tactical/stagger", value, "yes");
		s.stagger = value != "no";
		config->value("config/gameplay/combat/tactical/gump_x", st.gump_x, -1);
		config->value("config/gameplay/combat/tactical/gump_y", st.gump_y, -1);
	}

	void save_config(Configuration* config) {
		const Settings& s = st.settings;
		for (int i = 0; i < trigger_count; ++i) {
			config->set(std::string("config/gameplay/combat/tactical/pause_") + trigger_names[i], s.triggers[i] ? "yes" : "no", false);
		}
		config->set("config/gameplay/combat/tactical/hurt_percent", s.hurt_percent, false);
		config->set("config/gameplay/combat/tactical/slow_divisor", s.slow_divisor, false);
		config->set("config/gameplay/combat/tactical/hover_info", s.hover_info ? "yes" : "no", false);
		config->set("config/gameplay/combat/tactical/portrait_gauge", s.portrait_gauge ? "yes" : "no", false);
		config->set("config/gameplay/combat/tactical/floating_numbers", s.floating_numbers ? "yes" : "no", false);
		config->set("config/gameplay/combat/tactical/hit_stop", s.hit_stop ? "yes" : "no", false);
		config->set("config/gameplay/combat/tactical/stagger", s.stagger ? "yes" : "no", false);
		config->set("config/gameplay/combat/tactical/gump_x", st.gump_x, false);
		config->set("config/gameplay/combat/tactical/gump_y", st.gump_y, false);
		if (st.slow) {
			Game::set_time_scale(1.0f / std::max(2, s.slow_divisor));
		}
	}

	bool enabled() {
		return Combat::mode == Combat::tactical;
	}

	bool paused() {
		return enabled() && Combat::is_paused();
	}

	bool floating_numbers() {
		return enabled() && st.settings.floating_numbers && Hd_text::available();
	}

	/*
	 *  Triggers.
	 */

	bool auto_pause(Trigger trigger, Actor* who, const char* detail) {
		if (!enabled() || !st.settings.triggers[trigger] || Combat::is_paused()) {
			return false;
		}
		Game_window* gw = window();
		if (!who || !is_party(who) || gw->main_actor_dont_move() || gw->get_usecode()->in_usecode()
			|| gw->get_gump_man()->modal_gump_mode() || who->get_schedule_type() == Schedule::duel) {
			return false;
		}
		if (!gw->in_combat()) {
			// The party is not fighting yet: only an attack on it is worth a
			// pause, and then the party draws its weapons. A player who just
			// sheathed them keeps that choice for a while, unless somebody
			// is hurt.
			if (trigger != combat_start && trigger != member_hurt && trigger != member_down) {
				return false;
			}
			const uint32 now = Game::get_ticks();
			if (trigger == combat_start && st.left_combat && now - st.left_combat < 10000) {
				return false;
			}
			gw->toggle_combat();
			if (!gw->in_combat()) {
				return false;
			}
		}
		// Prompts about the party's next move wait while somebody still
		// fights: none once the last foe has fallen.
		if ((trigger == member_ready || trigger == target_slain || trigger == spell_done || trigger == out_of_ammo)
			&& !foes_fighting(24)) {
			return false;
		}
		const uint32 now = Game::get_ticks();
		// Several members sighting the same foe, or the same cause twice
		// within a moment, pause once.
		if (int(trigger) == st.last_trigger && now - st.last_pause < 1500 && trigger != member_ready) {
			return false;
		}
		st.last_trigger = trigger;
		st.last_pause   = now;
		// The first pause of a fight starts with the Avatar selected.
		Actor* focus = trigger == combat_start && can_take_orders(gw->get_main_actor()) ? gw->get_main_actor() : who;
		pause_for(reason_text(trigger, who, detail), focus);
		return true;
	}

	void enemy_sighted(Actor* who) {
		if (!enabled()) {
			return;
		}
		st.last_enemy = Game::get_ticks();
		if (st.engaged) {
			return;
		}
		st.engaged = true;
		auto_pause(combat_start, who);
	}

	bool ready_for_orders(Actor* npc, bool gauge_full) {
		if (!enabled() || !gauge_full || !st.settings.triggers[member_ready] || !is_party(npc) || !st.engaged) {
			return false;
		}
		Combat_order& order = npc->get_combat_order();
		if (order.active() || order.prompted || !can_take_orders(npc) || !foes_fighting(20)) {
			return false;
		}
		order.prompted = true;    // Ask once per idle spell.
		return auto_pause(member_ready, npc);
	}

	void target_lost(Actor* npc) {
		if (!enabled() || !is_party(npc)) {
			return;
		}
		Game_object*  old   = npc->get_target();
		Actor*        act   = old ? old->as_actor() : nullptr;
		Combat_order& order = npc->get_combat_order();
		const bool    slain = act && act->is_dead();
		if (order.kind == Combat_order::attack && order.target.lock().get() == old && (slain || !old)) {
			order.clear();
		}
		if (slain) {
			order.prompted = true;    // One pause for this, not two.
			auto_pause(target_slain, npc);
		}
	}

	void note_health(Actor* actor, int old_hp, int new_hp) {
		if (!enabled() || !actor || old_hp == new_hp) {
			return;
		}
		Game_window* gw = window();
		if (floating_numbers() && actor->get_map() == gw->get_map() && (gw->in_combat() || st.engaged || new_hp < old_hp)
			&& gw->get_game_rect().intersects(gw->get_shape_rect(actor))) {
			const int delta = old_hp - new_hp;
			add_result(actor, (delta > 0 ? "-" : "+") + std::to_string(std::abs(delta)), delta > 0 ? 0xffffce9a : 0xff91dfb1);
		}
		if (is_party(actor) && new_hp > 0 && new_hp < old_hp) {
			const int maximum = std::max(1, actor->get_property(Actor::strength));
			const int percent = st.settings.hurt_percent;
			if (old_hp * 100 >= maximum * percent && new_hp * 100 < maximum * percent) {
				auto_pause(member_hurt, actor);
			}
		}
	}

	void note_member_down(Actor* actor, const char* what) {
		if (!enabled() || !is_party(actor)) {
			return;
		}
		if (actor == window()->get_main_actor() && actor->is_dead()) {
			return;    // The Avatar's death has its own scene.
		}
		auto_pause(member_down, actor, what);
	}

	void note_death(Actor* actor) {
		if (enabled() && is_enemy(actor) && (st.engaged || window()->in_combat())) {
			st.last_kill = Game::get_ticks();
		}
	}

	/*
	 *  How blows feel.
	 */

	namespace {
		Game_object_weak shaking;             // Who shakes in a hit-stop,
		uint32           shake_until = 0;     // and till when (real time).
		uint32           last_stop   = 0;

		bool on_screen(Game_object* obj) {
			Game_window* gw = window();
			return obj && obj->get_map() == gw->get_map() && gw->get_game_rect().intersects(gw->get_shape_rect(obj));
		}

		// Time stands still for a moment, the victim shaking.  (Not twice
		// in quick succession, unless it's a kill.)
		void stop_time(Actor* victim, int ms, bool kill) {
			const uint32 now = SDL_GetTicks();
			if (!kill && now - last_stop < 250) {
				return;
			}
			last_stop = now;
			Game::hit_stop(ms);
			shaking     = weak_from_obj(victim);
			shake_until = now + ms + 50;
			window()->set_all_dirty();
		}

		int footprint(Actor* actor) {
			const Shape_info& info  = actor->get_info();
			const int         frame = actor->get_framenum();
			return info.get_3d_xtiles(frame) * info.get_3d_ytiles(frame);
		}

		// Staggered by a heavy blow at close quarters: it loses some gauge,
		// and is knocked back a tile if there's room and the one striking
		// is at least its size.
		void stagger(Actor* target, Actor* attacker) {
			Game_window* gw = window();
			if (!target->can_act() || target->get_flag(Obj_flags::asleep) || target->get_flag(Obj_flags::paralyzed)
				|| target->is_knocked_out()) {
				return;
			}
			// (Only a blow in melee, within the weapon's reach: not an arrow,
			// nor a spell.)
			int                points;
			const Weapon_info* winf = attacker->get_weapon(points);
			if ((winf && winf->get_uses() == Weapon_info::ranged) || attacker->distance(target) > 2) {
				return;
			}
			if (auto* combat = dynamic_cast<Combat_schedule*>(target->get_schedule())) {
				combat->stagger(15);    // (Half a blow's worth.)
			}
			if (footprint(target) > footprint(attacker) || (gw->get_moving_barge() && is_party(target))) {
				return;
			}
			const Tile_coord from = target->get_tile();
			const Tile_coord by   = attacker->get_tile();
			auto             way  = [](int d) {
                d = (d + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
                return d < 0 ? -1 : d > 0 ? 1 : 0;
			};
			const int dx = way(from.tx - by.tx);
			const int dy = way(from.ty - by.ty);
			if (!dx && !dy) {
				return;
			}
			Tile_coord to = from + Tile_coord(dx, dy, 0);
			if (target->is_blocked(to) || std::abs(to.tz - from.tz) > 1) {
				return;
			}
			target->move(to);
			target->change_frame(target->get_dir_framenum(target->get_facing_direction(attacker), Actor::standing));
			if (gw->is_smooth_walk()) {
				// (Drawn sliding back from where it stood.)
				const int dz = from.tz - to.tz;
				target->slide_from(
						(from.tx - to.tx) * c_tilesize - dz * 4, (from.ty - to.ty) * c_tilesize - dz * 4, 170);
			}
		}
	}    // namespace

	void struck(Actor* target, Game_object* attacker, int damage, int type, int old_hp, int new_hp) {
		if (!target || !attacker || damage <= 0) {
			return;    // (Poison, hunger, a fire underfoot: no blow struck.)
		}
		const Monster_info* minf = target->get_info().get_monster_info_safe();
		int                 kind;
		switch (type) {
		case Weapon_data::normal_damage:
			kind = minf->cant_bleed() ? Impact::bone : Impact::blood;
			break;
		case Weapon_data::fire_damage:
			kind = Impact::fire;
			break;
		case Weapon_data::lightning_damage:
			kind = Impact::shock;
			break;
		default:
			kind = Impact::magic;
			break;
		}
		const int  maximum = std::max(1, target->get_property(Actor::strength));
		const bool kill    = new_hp <= 0 && old_hp > 0;
		const bool heavy   = kill || damage >= std::max(4, maximum / 4);
		Game_render::note_impact(target, kind, attacker, heavy);
		Game_window* gw  = window();
		Actor*       att = attacker->as_actor();
		if (!heavy || !on_screen(target) || gw->main_actor_dont_move()) {
			return;
		}
		if (st.settings.hit_stop && (is_party(target) || is_party(att))) {
			stop_time(target, kill ? 110 : 70, kill);
		}
		if (!kill && att && enabled() && st.settings.stagger) {
			stagger(target, att);
		}
	}

	void glanced(Actor* target, Game_object* attacker) {
		if (target) {
			Game_render::note_impact(target, Impact::glance, attacker, false);
		}
	}

	void fallen(Actor* actor) {
		if (actor && on_screen(actor)) {
			// (As the body lands, once it has gone down; a big one lands
			// harder.)
			Game_render::note_impact(actor, Impact::thud, nullptr, footprint(actor) > 1, 350);
		}
	}

	int shake_offset(const Game_object* obj, uint32 now) {
		if (!shake_until || int(shake_until - now) <= 0 || obj != shaking.lock().get()) {
			return 0;
		}
		return (now / 35) % 2 ? 1 : -1;
	}

	void paused_changed(bool now_paused) {
		if (!enabled()) {
			return;
		}
		Game_window* gw = window();
		Relit_sounds::play(now_paused ? "pause" : "resume", 150);
		if (now_paused) {
			if (!st.gump) {
				st.gump = new CombatOrder_gump();
				gw->get_gump_man()->add_gump(st.gump);
			}
			if (!can_take_orders(selected())) {
				Actor* who = nullptr;
				for (Actor* member : party_members()) {
					if (can_take_orders(member)) {
						who = member;
						break;
					}
				}
				st.selected = weak_from_obj(who);
			}
			if (st.reason.empty()) {
				st.reason = "Paused";
			}
			st.gump->set_actor(selected());
		} else {
			if (st.gump) {
				gw->get_gump_man()->close_gump(st.gump);    // Deletes it; gump_closed() clears the pointer.
				st.gump = nullptr;
			}
			st.reason.clear();
			st.targeting = Targeting::none;
		}
		Mouse::mouse()->set_speed_cursor();
		dirty();
	}

	void combat_toggled(bool in_combat) {
		if (in_combat) {
			st.left_combat = 0;
			return;
		}
		clear_orders();
		st.engaged     = false;
		st.last_kill   = 0;
		st.left_combat = Game::get_ticks();
		set_slow(false);
		st.selected.reset();
		st.targeting = Targeting::none;
	}

	void tick(uint32 now) {
		if (shake_until) {    // (A victim shaking in a hit-stop.)
			window()->set_all_dirty();
			if (int(SDL_GetTicks() - shake_until) > 0) {
				shake_until = 0;
				shaking.reset();
			}
		}
		if (st.resume_pending) {
			st.resume_pending = false;
			Combat::resume();
		}
		if (!enabled()) {
			if (st.slow) {
				set_slow(false);
			}
			return;
		}
		if (now - st.scan_time < 300) {
			return;
		}
		st.scan_time = now;
		Game_window* gw = window();
		// The fight is won: an enemy died and nobody is left standing. Once
		// the body has dropped (and the victory music begun), the party
		// sheathes its weapons, as the player would.
		if (st.last_kill && !Combat::is_paused() && gw->in_combat()) {
			if (foes_remaining(24) || enemies_engaged()) {
				if (now - st.last_kill > 30000) {
					st.last_kill = 0;    // Still fighting long after: not the end.
				}
			} else if (now - st.last_kill > 1200 && !gw->main_actor_dont_move() && !gw->get_usecode()->in_usecode()
					   && !gw->get_gump_man()->modal_gump_mode()) {
				gw->toggle_combat();    // Clears the orders and slow motion.
				st.left_combat = 0;     // A new foe engages at once.
				st.engaged     = false;
				return;
			}
		}
		if (enemies_engaged()) {
			enemy_sighted(window()->get_main_actor());
		} else if (st.engaged && now - st.last_enemy > 8000) {
			st.engaged = false;
			for (Actor* member : party_members()) {
				member->get_combat_order().prompted = false;
			}
			if (st.slow && !Combat::is_paused()) {
				set_slow(false);
			}
		}
		if (!window()->in_combat()) {
			st.engaged = false;
			if (st.slow) {
				set_slow(false);
			}
		}
	}

	void reset() {
		st.gump = nullptr;    // The gump manager deletes all gumps.
		st.selected.reset();
		st.targeting = Targeting::none;
		st.reason.clear();
		st.message.clear();
		st.engaged   = false;
		st.last_kill = 0;
		st.slow      = false;
		st.resume_pending = false;
		st.pending.clear();
		Game::set_time_scale(1.0f);
		floating_results.clear();
		hd_stamp = 0;
	}

	void gump_closed(CombatOrder_gump* gump) {
		if (st.gump == gump) {
			st.gump = nullptr;
		}
		if (st.gump_moved && config) {    // The spot outlives the game.
			st.gump_moved = false;
			config->set("config/gameplay/combat/tactical/gump_x", st.gump_x, false);
			config->set("config/gameplay/combat/tactical/gump_y", st.gump_y, true);
		}
	}

	void gump_position(int& x, int& y, int w, int h) {
		if (st.gump_x < 0 || st.gump_y < 0) {
			return;    // The default corner.
		}
		Game_window* gw = window();
		x = std::clamp(st.gump_x, 0, std::max(0, gw->get_width() - w));
		y = std::clamp(st.gump_y, 0, std::max(0, gw->get_height() - h));
	}

	void gump_moved(int x, int y) {
		if (x == st.gump_x && y == st.gump_y) {
			return;
		}
		st.gump_x     = std::max(0, x);
		st.gump_y     = std::max(0, y);
		st.gump_moved = true;
	}

	/*
	 *  Selection and orders.
	 */

	Actor* selected() {
		auto object = st.selected.lock();
		Actor* actor = object ? object->as_actor() : nullptr;
		return living(actor) ? actor : nullptr;
	}

	void select(Actor* actor) {
		st.selected  = weak_from_obj(actor);
		st.targeting = Targeting::none;
		if (st.gump) {
			st.gump->set_actor(actor);
		}
		dirty();
	}

	void select_next(int direction) {
		const std::vector<Actor*> members = party_members();
		if (members.empty()) {
			return;
		}
		Actor* current = selected();
		int    index   = -1;
		for (size_t i = 0; i < members.size(); ++i) {
			if (members[i] == current) {
				index = int(i);
			}
		}
		const int count = int(members.size());
		index           = ((index < 0 ? (direction > 0 ? -1 : 0) : index) + direction + count) % count;
		select(members[index]);
	}

	Actor* attacker_for_info() {
		Actor* who = paused() ? selected() : nullptr;
		return who ? who : window()->get_main_actor();
	}

	Targeting targeting() {
		return st.targeting;
	}

	void begin_targeting(Targeting what) {
		Actor* who = selected();
		if (!can_take_orders(who)) {
			message(who ? who->get_name() + " cannot act" : "Nobody selected");
			return;
		}
		st.targeting = what;
		message(what == Targeting::attack ? "Click the enemy " + who->get_name() + " should attack"
										  : "Click where " + who->get_name() + " should go");
		Mouse::mouse()->set_speed_cursor();
		dirty();
	}

	bool give_order(Actor* actor, int kind, Game_object* target, const Tile_coord& tile) {
		if (!actor || !is_party(actor)) {
			return false;
		}
		if (kind != Combat_order::none && !can_take_orders(actor)) {
			message(actor->get_name() + " cannot act");
			return false;
		}
		Game_window*  gw    = window();
		Combat_order& order = actor->get_combat_order();
		order.clear();
		order.prompted = false;
		order.kind     = static_cast<Combat_order::Kind>(kind);
		if (kind == Combat_order::attack) {
			Actor* foe = target ? target->as_actor() : nullptr;
			if (!target || (foe && (is_party(foe) || foe->is_dead())) || target->get_info().is_body_shape()) {
				order.clear();
				Mouse::mouse()->flash_shape(Mouse::redx);
				return false;
			}
			order.target = weak_from_obj(target);
		} else if (kind == Combat_order::move) {
			order.tile = tile;
		}
		if (actor->get_schedule_type() != Schedule::combat) {
			actor->set_schedule_type(Schedule::combat);
		}
		if (auto* combat = dynamic_cast<Combat_schedule*>(actor->get_schedule())) {
			combat->order_changed();
		}
		switch (kind) {
		case Combat_order::attack:
			actor->set_target(target);
			message(actor->get_name() + " will attack " + target->get_name());
			break;
		case Combat_order::move:
			actor->set_target(nullptr);
			if (!actor->walk_path_to_tile(tile, gw->get_std_delay(), 0, 1)) {
				order.clear();
				Mouse::mouse()->flash_shape(Mouse::blocked);
				message("No way there");
				return false;
			}
			order.tries = 1;
			message(actor->get_name() + " will move there");
			break;
		case Combat_order::hold:
			actor->set_target(nullptr);
			message(actor->get_name() + " holds position");
			break;
		case Combat_order::defend:
			actor->set_target(nullptr);
			message(actor->get_name() + " defends");
			break;
		case Combat_order::retreat:
			actor->set_target(nullptr);
			message(actor->get_name() + " retreats");
			break;
		default:
			message(actor->get_name() + " acts on their own");
			break;
		}
		st.targeting = Targeting::none;
		if (st.gump) {
			st.gump->update_gump();
		}
		Mouse::mouse()->set_speed_cursor();
		dirty();
		return true;
	}

	std::string order_text(const Actor* actor) {
		if (!actor) {
			return "";
		}
		const Combat_order& order = actor->get_combat_order();
		switch (order.kind) {
		case Combat_order::attack: {
			auto target = order.target.lock();
			return "Attack " + (target ? target->get_name() : std::string("target"));
		}
		case Combat_order::move:
			return "Move";
		case Combat_order::hold:
			return "Hold";
		case Combat_order::defend:
			return "Defend";
		case Combat_order::retreat:
			return "Retreat";
		default: {
			static const char* const tactics[]
					= {"nearest", "weakest", "strongest", "berserk", "protect", "defend", "flank", "flee", "random", "manual"};
			const int mode = actor->get_attack_mode();
			return mode >= 0 && mode < 10 ? std::string("tactic: ") + tactics[mode] : "";
		}
		}
	}

	void open_inventory(Actor* actor) {
		if (!actor) {
			return;
		}
		actor->show_inventory();
	}

	void open_spellbook(Actor* actor) {
		if (!actor) {
			return;
		}
		for (const int spot : {lhand, rhand}) {
			Game_object* obj = actor->get_readied(spot);
			if (obj && obj->get_info().get_shape_class() == Shape_info::spellbook) {
				obj->activate();
				return;
			}
		}
		message(actor->get_name() + " has no spellbook in hand");
	}

	void resume() {
		if (Combat::is_paused()) {
			st.resume_pending = true;    // From the main loop: a gump button may be calling.
		}
	}

	void message(const std::string& text) {
		st.message      = text;
		st.message_time = SDL_GetTicks();
		if (!Hd_text::available() && !text.empty()) {
			window()->get_effects()->center_text(text.c_str());
		}
		dirty();
	}

	/*
	 *  Input while paused.
	 */

	bool handle_click(int x, int y, int button, bool down) {
		if (!paused()) {
			return false;
		}
		Game_window* gw = window();
		// Gumps keep their clicks, and a press on a gump (dragging it, or
		// a button) keeps its release, wherever the mouse is let go.
		if (gw->get_gump_man()->find_gump(x, y) || gw->is_dragging()) {
			if (down) {
				st.world_press = false;
			}
			return false;
		}
		if (down) {
			st.world_press = true;
			return true;    // Act on the release.
		}
		if (!st.world_press) {
			return false;
		}
		st.world_press = false;
		Game_object* object = gw->find_object(x, y);
		Actor*       actor  = object ? object->as_actor() : nullptr;
		if (button == 3) {    // Right: pick a member, or cancel targeting.
			if (st.targeting != Targeting::none) {
				st.targeting = Targeting::none;
				message("");
				Mouse::mouse()->set_speed_cursor();
			} else if (actor && is_party(actor)) {
				select(actor);
			}
			return true;
		}
		if (button != 1) {
			return true;
		}
		if (st.targeting == Targeting::none && actor && is_party(actor)) {
			select(actor);
			return true;
		}
		Actor* who = selected();
		if (!who) {
			Mouse::mouse()->flash_shape(Mouse::redx);
			return true;
		}
		const bool enemy_clicked = actor && !is_party(actor) && !actor->is_dead();
		if (st.targeting != Targeting::move && enemy_clicked) {
			give_order(who, Combat_order::attack, actor);
			return true;
		}
		if (st.targeting == Targeting::attack) {
			Mouse::mouse()->flash_shape(Mouse::redx);    // Wanted an enemy.
			return true;
		}
		// Walk there (within a tile).
		const int lift = who->get_lift();
		int       wx = x, wy = y;
		gw->world_pixel(wx, wy);    // (The isometric camera, the parallax.)
		const Tile_coord dest(gw->screen_tile_x(wx + 4 * lift), gw->screen_tile_y(wy + 4 * lift), lift);
		give_order(who, Combat_order::move, nullptr, dest);
		return true;
	}

	bool key(int keycode, bool down) {
		if (!down || !paused()) {
			return false;
		}
		Actor* who = selected();
		switch (keycode) {
		case SDLK_TAB:
			select_next((SDL_GetModState() & SDL_KMOD_SHIFT) ? -1 : 1);
			return true;
		case SDLK_1:
		case SDLK_2:
		case SDLK_3:
		case SDLK_4:
		case SDLK_5:
		case SDLK_6:
		case SDLK_7:
		case SDLK_8: {
			const std::vector<Actor*> members = party_members();
			const size_t              index   = size_t(keycode - SDLK_1);
			if (index < members.size()) {
				select(members[index]);
			}
			return true;
		}
		case SDLK_A:
			begin_targeting(Targeting::attack);
			return true;
		case SDLK_M:
			begin_targeting(Targeting::move);
			return true;
		case SDLK_H:
			give_order(who, Combat_order::hold);
			return true;
		case SDLK_D:
			give_order(who, Combat_order::defend);
			return true;
		case SDLK_U:
			open_inventory(who);
			return true;
		case SDLK_B:
			open_spellbook(who);
			return true;
		case SDLK_R:
			give_order(who, Combat_order::retreat);
			return true;
		case SDLK_X:
			give_order(who, Combat_order::none);
			return true;
		case SDLK_ESCAPE:
			if (st.targeting != Targeting::none) {
				st.targeting = Targeting::none;
				message("");
				Mouse::mouse()->set_speed_cursor();
				return true;
			}
			return false;
		default:
			return false;
		}
	}

	/*
	 *  Slow motion.
	 */

	bool slow() {
		return st.slow;
	}

	void toggle_slow() {
		set_slow(!st.slow);
	}

	/*
	 *  Rules.
	 */

	int hit_chance(Actor* attacker, Actor* target) {
		if (!attacker || !target || attacker == target) {
			return -1;
		}
		int                points;
		int                weapon_shape;
		Game_object*       weapon;
		const Weapon_info* winf = attacker->get_weapon(points, weapon_shape, weapon);
		int                reach;
		if (winf) {
			reach = winf->get_range();
		} else {
			const Monster_info* minf = attacker->get_info().get_monster_info();
			reach                    = minf ? minf->get_reach() : Monster_info::get_default()->get_reach();
		}
		const int  dist   = attacker->distance(target);
		const bool ranged = winf ? (winf->get_uses() == Weapon_info::ranged || dist > reach) : dist > reach;
		if (attacker->get_effective_range(winf, reach) < dist) {
			return -2;
		}
		// As Combat_schedule::attack_target() and Actor::try_to_hit() figure it.
		const bool trg_party = is_party(target);
		const bool att_party = is_party(attacker);
		int        attval    = attacker->get_effective_prop(static_cast<int>(Actor::combat)) + (winf && winf->lucky() ? 3 : 0);
		const int  bias      = trg_party ? Combat::difficulty : (att_party ? -Combat::difficulty : 0);
		attval += 2 * bias;
		if (ranged) {
			attval += 6;
			if (winf && winf->get_uses() == Weapon_info::poor_thrown) {
				attval -= dist;
			} else if (winf && winf->get_uses() == Weapon_info::good_thrown) {
				attval -= dist / 2;
			}
		} else {
			attval += attack_bonus(attacker, target);
		}
		const int defval = target->get_effective_prop(static_cast<int>(Actor::combat))
						   + (target->get_flag(Obj_flags::protection) ? 3 : 0) + defence_bonus(target);
		const int wins = std::clamp(16 + attval - defval, 1, 29);    // Of 30 rolls.
		return wins * 100 / 30;
	}

	int defence_bonus(const Actor* actor) {
		if (!enabled() || !actor || !is_party(actor)) {
			return 0;
		}
		return actor->get_combat_order().kind == Combat_order::defend ? 3 : 0;
	}

	int attack_bonus(const Actor* attacker, Game_object* target) {
		if (!enabled() || !attacker || !target) {
			return 0;
		}
		Actor* victim = target->as_actor();
		if (!victim || victim->get_info().has_strange_movement()) {
			return 0;
		}
		// Where the attacker stands relative to the way the victim faces.
		const int facing = victim->get_dir_facing();
		const int toward = victim->get_direction(const_cast<Actor*>(attacker));
		const int turn   = (toward - facing + 8) % 8;
		if (turn >= 3 && turn <= 5) {
			return 2;    // From behind.
		}
		if (turn == 2 || turn == 6) {
			return 1;    // From the side.
		}
		return 0;
	}

	unsigned int attack_cost(const Actor* actor, int weapon_shape) {
		constexpr unsigned int base = 30;
		if (!enabled() || !actor || weapon_shape < 0) {
			return base;
		}
		const Shape_info& info = ShapeID::get_info(weapon_shape);
		if (!info.get_weapon_info()) {
			return base;
		}
		if (info.get_ready_type() == both_hands) {
			return base + 6;    // Heavy, two-handed: a slower swing.
		}
		if (info.get_weight() <= 1) {
			return base - 4;    // A knife or a dagger: quick.
		}
		return base;
	}

	int gauge_percent(Actor* actor) {
		if (!enabled() || !actor || !window()->in_combat()) {
			return -1;
		}
		auto* combat = dynamic_cast<Combat_schedule*>(actor->get_schedule());
		if (!combat) {
			return -1;
		}
		const unsigned int cost = std::max(1u, combat->attack_cost());
		return int(std::min(combat->get_gauge(), cost) * 100 / cost);
	}

	/*
	 *  Drawing.
	 */

	void paint() {
		if (!paused()) {
			return;
		}
		Game_window*     gw       = window();
		Image_buffer8*   buffer   = gw->get_win()->get_ib8();
		// (With the isometric camera, outlines turn with the world, so they
		// can't be left unlit as the overlay is.)
		const Gbuf_stamp previous = buffer->set_gstamp(Gbuf_stamp::constant(
				Light_frame::get().iso_active() ? Gbuf::pack(0, 0, Gbuf::Face_top, Gbuf::Solid) : Gbuf::unlit_pixel));
		Actor*           who      = selected();
		if (who) {
			who->paint_outline(PROTECT_PIXEL);
			const Combat_order& order  = who->get_combat_order();
			Game_object*        target = order.kind == Combat_order::attack ? order.target.lock().get() : nullptr;
			if (target && target->get_map() == gw->get_map()) {
				target->paint_outline(HIT_PIXEL);
			}
		}
		if (st.targeting != Targeting::none) {
			Actor* hover = hovered_actor();
			if (hover && hover != who && st.targeting == Targeting::attack && !is_party(hover)) {
				hover->paint_outline(HIT_PIXEL);
			}
		}
		buffer->set_gstamp(previous);
	}

	bool paint_overlay() {
		const uint32 now = SDL_GetTicks();
		floating_results.erase(
				std::remove_if(
						floating_results.begin(), floating_results.end(),
						[now](const Floating_result& result) {
							return now - result.born >= 1600;
						}),
				floating_results.end());
		Game_window* gw   = window();
		const bool   show = enabled() && (paused() || gw->in_combat() || !floating_results.empty()) && !gw->main_actor_dont_move();
		if (!show) {
			if (hd_layer < 0) {
				return false;
			}
			gw->destroy_layer(hd_layer);
			hd_layer = -1;
			hd_stamp = 0;
			return true;
		}
		if (!Hd_text::available()) {
			return false;
		}
		auto*            win = gw->get_win();
		const Hud_layout l   = hud_layout();
		if (l.width <= 0 || l.height <= 0) {
			return false;
		}
		if (hd_layer >= 0 && (hd_width != l.width || hd_height != l.height)) {
			gw->destroy_layer(hd_layer);
			hd_layer = -1;
		}
		if (hd_layer < 0) {
			hd_width  = l.width;
			hd_height = l.height;
			hd_stamp  = 0;
			hd_layer  = gw->create_layer("Tactical combat overlay", l.width, l.height, 255, 1, (1 << 18) - 1);
			if (hd_layer < 0) {
				return false;
			}
			gw->layer_set_ui_kind(hd_layer, Image_window::UiLayerTextEffects);
		}
		// SDL applies its logical presentation transform once when compositing:
		// a physical-resolution source mapped over these logical bounds is 1:1.
		gw->layer_set_dest(hd_layer, 0, 0, l.logical_width, l.logical_height);

		const bool is_paused = paused();
		Actor*     who       = selected();
		Actor*     shooter   = attacker_for_info();
		Actor*     hover     = (st.settings.hover_info || is_paused) ? hovered_actor() : nullptr;
		const bool show_message = !st.message.empty() && now - st.message_time < 2500;
		int        mouse_x, mouse_y;
		win->game_to_screen(Mouse::mouse()->get_mousex(), Mouse::mouse()->get_mousey(), false, mouse_x, mouse_y);
		mouse_x = int(std::lround(mouse_x * l.ratio_x));
		mouse_y = int(std::lround(mouse_y * l.ratio_y));

		// Who gets a label: the party, and the enemies in view.
		std::vector<Actor*> labelled;
		if (is_paused) {
			for (Actor* member : party_members()) {
				labelled.push_back(member);
			}
			for (Actor* foe : enemies_near(24)) {
				if (gw->get_game_rect().intersects(gw->get_shape_rect(foe))) {
					labelled.push_back(foe);
				}
			}
		}

		// Upload again only when something shown changed.
		size_t stamp = std::hash<std::string>{}(st.reason + "|" + (show_message ? st.message : ""));
		auto   mix   = [&](size_t value) {
            stamp ^= value + 0x9e3779b9u + (stamp << 6) + (stamp >> 2);
		};
		for (int value : {l.width, l.height, int(is_paused), int(st.targeting), int(st.slow), int(gw->in_combat()),
						  st.gump ? st.gump->get_x() : -1, st.gump ? st.gump->get_y() : -1,
						  who ? who->get_npc_num() : -1, hover ? hover->get_npc_num() : -1, hover ? mouse_x : 0,
						  hover ? mouse_y : 0}) {
			mix(size_t(value));
		}
		auto mix_actor = [&](Actor* actor) {
			const auto rect = gw->get_shape_rect(actor);
			mix(std::hash<std::string>{}(actor->get_name()));
			mix(std::hash<std::string>{}(order_text(actor)));
			for (int value : {rect.x, rect.y, rect.w, rect.h, actor->get_property(Actor::health), actor->get_property(Actor::strength),
							  gauge_percent(actor), shooter ? hit_chance(shooter, actor) : -1,
							  int(actor->get_flag(Obj_flags::asleep)), int(actor->get_flag(Obj_flags::paralyzed)),
							  int(actor->get_flag(Obj_flags::poisoned))}) {
				mix(size_t(value));
			}
		};
		for (Actor* actor : labelled) {
			mix_actor(actor);
		}
		if (hover) {
			mix_actor(hover);
		}
		mix(floating_results.size());
		if (!floating_results.empty()) {
			mix(now / 33);
		}
		if (hd_stamp == stamp) {
			return false;
		}
		hd_stamp = stamp;
		uint32* pixels = win->layer_argb_buffer(hd_layer);
		if (!pixels) {
			return false;
		}
		Hd_text::Canvas canvas(pixels, l.width, l.height);
		canvas.clear();
		auto px = [&](float value) {
            return l.px(value);
		};
		auto text = [&](const std::string& value, int x, int y, int size, uint32 colour = ivory, Hd_text::Face face = Hd_text::body) {
			canvas.text(value, x, y, px(size), colour, face);
		};
		auto screen = [&](int gx, int gy) {
			int x, y;
			win->game_to_screen(gx, gy, false, x, y);
			return std::pair<int, int>{int(std::lround(x * l.ratio_x)), int(std::lround(y * l.ratio_y))};
		};
		// (A point in the world: where the isometric camera shows it.)
		auto world_screen = [&](int gx, int gy) {
			window()->screen_from_world(gx, gy);
			return screen(gx, gy);
		};
		auto bar = [&](int x, int y, int w, int h, int value, int maximum, uint32 colour) {
			canvas.rect(x, y, w, h, 0xff2a3633);
			canvas.rect(x, y, w * std::clamp(value, 0, std::max(1, maximum)) / std::max(1, maximum), h, colour);
		};

		// Labels above the party and the enemies in view, moved apart when
		// they would overlap.
		std::vector<Hud_rect> labels;
		for (Actor* actor : labelled) {
			const auto rect   = gw->get_shape_rect(actor);
			const auto [x, y] = world_screen(rect.x + rect.w / 2, rect.y);
			if (x < l.left || x >= l.right || y < l.top || y >= l.bottom) {
				continue;
			}
			const bool  party   = is_party(actor);
			const int   health  = actor->get_property(Actor::health);
			const int   maximum = std::max(1, actor->get_property(Actor::strength));
			std::string line    = party ? order_text(actor) : "";
			if (!party && shooter) {
				const int chance = hit_chance(shooter, actor);
				line             = chance >= 0 ? std::to_string(chance) + "% to hit" : chance == -2 ? "out of range" : "";
			}
			if (actor->get_flag(Obj_flags::asleep)) {
				line = "asleep";
			} else if (actor->get_flag(Obj_flags::paralyzed)) {
				line = "paralysed";
			}
			const std::string caption = actor->get_name() + "  " + std::to_string(std::max(0, health));
			const int         width   = std::clamp(
                    std::max(Hd_text::width(caption, px(13), Hd_text::bold), Hd_text::width(line, px(11))) + px(18), px(84), px(180));
			const int height = px(line.empty() ? 30 : 42);
			Hud_rect  label{x - width / 2, y - height - px(8), width, height};
			label.x = std::clamp(label.x, l.left + px(3), std::max(l.left + px(3), l.right - width - px(3)));
			label.y = std::max(label.y, l.top + px(3));
			for (int attempt = 0; attempt < 12; ++attempt) {
				bool clear = true;
				for (const auto& old : labels) {
					if (label.overlaps(old, px(3))) {
						clear = false;
						label.y = old.y - height - px(4);
					}
				}
				if (clear || label.y < l.top) {
					break;
				}
			}
			if (label.y < l.top + px(3)) {
				label.y = l.top + px(3);
			}
			labels.push_back(label);
			const uint32 colour = actor == who ? gold : party ? green : red;
			const int    anchor = std::clamp(x, label.x + px(5), label.x + label.w - px(5));
			canvas.rect(anchor, label.y + label.h, 1, std::max(0, y - label.y - label.h), 0x809ab1a4);
			canvas.rect(label.x, label.y, label.w, label.h, actor == who ? 0xe6202c1e : 0xd9111c1c, px(5));
			if (actor == who) {
				canvas.rect(label.x, label.y, px(2), label.h, gold);
			}
			text(Hd_text::fit(caption, px(13), label.w - px(12), Hd_text::bold), label.x + px(6), label.y + px(3), 13, colour, Hd_text::bold);
			bar(label.x + px(6), label.y + px(21), label.w - px(12), px(2), health, maximum, colour);
			if (party) {
				const int gauge = gauge_percent(actor);
				if (gauge >= 0) {
					bar(label.x + px(6), label.y + px(25), label.w - px(12), px(2), gauge, 100, gauge >= 100 ? gold : 0xff8d7a4a);
				}
			}
			if (!line.empty()) {
				text(Hd_text::fit(line, px(11), label.w - px(12)), label.x + px(6), label.y + px(29), 11, muted);
			}
		}

		// No banner while paused: the command gump and the labels say it all.
		if (!is_paused && st.slow) {
			const std::string tag = "SLOW MOTION  1/" + std::to_string(std::max(2, st.settings.slow_divisor));
			const int         w   = Hd_text::width(tag, px(11), Hd_text::bold) + px(16);
			const int         x   = (l.left + l.right - w) / 2;
			canvas.rect(x, l.top + px(10), w, px(22), panel, px(5));
			text(tag, x + px(8), l.top + px(15), 11, gold, Hd_text::bold);
		}
		if (show_message) {
			const int w = Hd_text::width(st.message, px(13)) + px(20);
			const int x = (l.left + l.right - w) / 2;
			const int y = l.top + px(12);
			canvas.rect(x, y, w, px(24), panel, px(5));
			text(st.message, x + px(10), y + px(5), 13, ivory);
		}

		// What the mouse is over.
		if (hover && (gw->in_combat() || is_paused) && (hover != who || !is_paused)) {
			std::vector<std::string> lines;
			lines.push_back(hover->get_name());
			lines.push_back(
					std::to_string(std::max(0, hover->get_property(Actor::health))) + " / "
					+ std::to_string(hover->get_property(Actor::strength)) + " hp");
			if (is_party(hover)) {
				const int gauge = gauge_percent(hover);
				if (gauge >= 0) {
					lines.push_back(gauge >= 100 ? "ready to act" : "gauge " + std::to_string(gauge) + "%");
				}
				const std::string order = order_text(hover);
				if (!order.empty()) {
					lines.push_back(order);
				}
			} else if (shooter) {
				const int chance = hit_chance(shooter, hover);
				if (chance >= 0) {
					lines.push_back(shooter->get_name() + ": " + std::to_string(chance) + "% to hit");
				} else if (chance == -2) {
					lines.push_back(shooter->get_name() + ": out of range");
				}
			}
			int w = 0;
			for (size_t i = 0; i < lines.size(); ++i) {
				w = std::max(w, Hd_text::width(lines[i], px(i == 0 ? 13 : 12), i == 0 ? Hd_text::bold : Hd_text::body));
			}
			w += px(16);
			const int h = px(8) + px(16) + px(15) * int(lines.size() - 1);
			// Beside the mouse, kept off the command gump wherever it was put.
			int x = mouse_x + px(18);
			int y = mouse_y + px(18);
			if (x + w > l.right - px(4)) {
				x = mouse_x - w - px(10);
			}
			if (y + h > l.bottom - px(4)) {
				y = mouse_y - h - px(10);
			}
			if (st.gump) {
				const TileRect g      = st.gump->get_rect();
				const auto [gx0, gy0] = screen(g.x, g.y);
				const auto [gx1, gy1] = screen(g.x + g.w, g.y + g.h);
				const Hud_rect gump_box{gx0, gy0, gx1 - gx0, gy1 - gy0};
				if (Hud_rect{x, y, w, h}.overlaps(gump_box, px(4))) {
					const int other_x = x > mouse_x ? mouse_x - w - px(10) : mouse_x + px(18);
					if (!Hud_rect{other_x, y, w, h}.overlaps(gump_box, px(4))) {
						x = other_x;
					} else {
						y = y > mouse_y ? mouse_y - h - px(10) : mouse_y + px(18);
					}
				}
			}
			canvas.rect(x, y, w, h, 0xe0111c1c, px(5));
			canvas.rect(x, y, px(2), h, is_party(hover) ? green : red);
			for (size_t i = 0; i < lines.size(); ++i) {
				text(lines[i], x + px(8), y + px(4) + (i ? px(16) + px(15) * int(i - 1) : 0), i == 0 ? 13 : 12,
					 i == 0 ? (is_party(hover) ? green : red) : ivory, i == 0 ? Hd_text::bold : Hd_text::body);
			}
		}

		// Rising damage and healing numbers.
		for (const auto& result : floating_results) {
			const float age  = (now - result.born) / 1600.0f;
			Tile_coord  tile = result.tile;
			if (auto object = result.actor.lock(); object && object->get_map() == gw->get_map()) {
				tile = object->get_tile();
			}
			const auto [x, y] = world_screen(gw->tile_screen_x(tile.tx) + result.offset_x, gw->tile_screen_y(tile.ty) + result.offset_y);
			const int    size   = px(result.text.size() > 5 ? 18 : 28);
			const int    alpha  = int(255 * std::clamp((1.0f - age) / 0.35f, 0.0f, 1.0f));
			const uint32 colour = (result.colour & 0x00ffffffu) | (uint32(alpha) << 24);
			const int    width  = Hd_text::width(result.text, size, Hd_text::bold);
			const int    text_x = std::clamp(x - width / 2, px(8), std::max(px(8), l.width - width - px(8)));
			const int    text_y = std::max(l.top, y - px(22 + 42 * age));
			canvas.rect(text_x - px(6), text_y - px(2), width + px(12), size + px(8), (uint32(alpha * 90 / 100) << 24) | 0x0013201eu, px(5));
			canvas.text(result.text, text_x, text_y, size, colour, Hd_text::bold, true);
		}
		gw->layer_set_dirty(hd_layer);
		return true;
	}

	/*
	 *  Saving.
	 */

	void write(ODataSource& out) {
		std::vector<Actor*> ordered;
		for (Actor* member : party_members()) {
			if (member->get_combat_order().active()) {
				ordered.push_back(member);
			}
		}
		out.write1(static_cast<uint8>(ordered.size()));
		for (Actor* member : ordered) {
			const Combat_order& order  = member->get_combat_order();
			Game_object*        target = order.target.lock().get();
			Actor*              foe    = target ? target->as_actor() : nullptr;
			out.write2(static_cast<uint16>(member->get_npc_num()));
			out.write1(order.kind);
			out.write2(foe ? static_cast<uint16>(foe->get_npc_num()) : 0xffff);
			out.write2(static_cast<uint16>(order.tile.tx));
			out.write2(static_cast<uint16>(order.tile.ty));
			out.write1(static_cast<uint8>(order.tile.tz));
		}
	}

	void read(IDataSource& in) {
		st.pending.clear();
		const int count = in.read1();
		if (!in.good()) {
			return;    // An older save.
		}
		for (int i = 0; i < count; ++i) {
			Pending_order p{};
			p.npc            = in.read2();
			p.kind           = in.read1();
			const int target = in.read2();
			p.target         = target == 0xffff ? -1 : target;
			p.tx             = in.read2();
			p.ty             = in.read2();
			p.tz             = in.read1();
			if (!in.good()) {
				st.pending.clear();
				return;
			}
			st.pending.push_back(p);
		}
	}

	void restore_orders() {
		Game_window* gw = window();
		for (const Pending_order& p : st.pending) {
			Actor* member = gw->get_npc(p.npc);
			if (!member || !is_party(member) || p.kind <= Combat_order::none || p.kind > Combat_order::retreat) {
				continue;
			}
			Combat_order& order = member->get_combat_order();
			order.clear();
			if (p.kind == Combat_order::attack) {
				Actor* foe = p.target >= 0 ? gw->get_npc(p.target) : nullptr;
				if (!foe || foe->is_dead() || is_party(foe)) {
					continue;
				}
				order.target = foe->weak_from_this();
			} else if (p.kind == Combat_order::move) {
				order.tile = Tile_coord(p.tx, p.ty, p.tz);
			}
			order.kind = static_cast<Combat_order::Kind>(p.kind);
		}
		st.pending.clear();
	}

	void report(std::ostream& out) {
		out << "[tactical] mode " << (enabled() ? "tactical" : "other") << " combat " << window()->in_combat() << " paused "
			<< Combat::is_paused() << " engaged " << st.engaged << " last_kill " << st.last_kill << " slow " << st.slow << " selected "
			<< (selected() ? selected()->get_name() : "-") << " targeting " << int(st.targeting) << " reason '" << st.reason
			<< "' game_ticks " << Game::get_ticks() << " real_ticks " << SDL_GetTicks() << " hover "
			<< (hovered_actor() ? hovered_actor()->get_name() : "-") << " mouse " << Mouse::mouse()->get_mousex() << ' '
			<< Mouse::mouse()->get_mousey() << '\n';
		for (int i = 0; i < trigger_count; ++i) {
			out << "[tactical] trigger " << trigger_names[i] << " " << (st.settings.triggers[i] ? "on" : "off") << '\n';
		}
		for (Actor* member : party_members()) {
			const Tile_coord tile = member->get_tile();
			out << "[tactical] " << member->get_name() << " npc " << member->get_npc_num() << " hp "
				<< member->get_property(Actor::health) << "/" << member->get_property(Actor::strength) << " gauge "
				<< gauge_percent(member) << " pos " << tile.tx << " " << tile.ty << " " << tile.tz << " order '"
				<< order_text(member) << "' prompted " << member->get_combat_order().prompted << " target "
				<< (member->get_target() ? member->get_target()->get_name() : "-") << " sched " << member->get_schedule_type() << '\n';
		}
		for (Actor* foe : enemies_near(24)) {
			const Tile_coord tile = foe->get_tile();
			out << "[tactical] enemy " << foe->get_name() << " npc " << foe->get_npc_num() << " hp " << foe->get_property(Actor::health)
				<< " pos " << tile.tx << " " << tile.ty << " " << tile.tz << " target "
				<< (foe->get_target() ? foe->get_target()->get_name() : "-") << " hit% " << hit_chance(attacker_for_info(), foe) << '\n';
		}
		out << std::flush;
	}
}    // namespace Tactical
