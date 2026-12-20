/*
 *  Copyright (C) 2001-2025 The Exult Team
 *  Modified 2026 for the Britannia Relit fork (HD lighting, smooth walking).
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "keyactions.h"

#include "Audio.h"
#include "Face_stats.h"
#include "File_gump.h"
#include "Gamemenu_gump.h"
#include "LightingOptions_gump.h"
#include "TestPlaces_gump.h"
#include "Gump_manager.h"
#include "Mixer_gump.h"
#include "Newfile_gump.h"
#include "Notebook_gump.h"
#include "Scroll_gump.h"
#include "ShortcutBar_gump.h"
#include "Yesno_gump.h"
#include "actors.h"
#include "cheat.h"
#include "combat_opts.h"
#include "tactical.h"
#include "common_types.h"
#include "effects.h"
#include "exult.h"
#include "exult_constants.h"
#include "game.h"
#include "gamemap.h"
#include "gamerend.h"
#include "gamewin.h"
#include "gump_utils.h"
#include "ignore_unused_variable_warning.h"
#include "items.h"
#include "keys.h"
#include "lightrender.h"
#include "mouse.h"
#include "palette.h"
#include "party.h"
#include "perf.h"
#include "screencap.h"
#include "ucmachine.h"
#include "version.h"

namespace {
	class Strings {
	public:
		static auto SavingGameFailed() {
			return get_text_msg(0x6FA - msg_file_start);
		}

		static auto GameSaved() {
			return get_text_msg(0x6FB - msg_file_start);
		}

		static auto RestoringGameFailed() {
			return get_text_msg(0x6FC - msg_file_start);
		}

		static auto GameRestored() {
			return get_text_msg(0x6FD - msg_file_start);
		}

		static auto ObjectCreated() {
			return get_text_msg(0x6FE - msg_file_start);
		}
	};
}    // namespace

/*
 *  Get the i'th party member, with the 0'th being the Avatar.
 */

static Actor* Get_party_member(int num    // 0=avatar.
) {
	int npc_num = 0;    // Default to Avatar
	if (num > 0) {
		npc_num = Game_window::get_instance()->get_party_man()->get_member(num - 1);
	}
	return Game_window::get_instance()->get_npc(npc_num);
}

//  { ActionQuit, 0, "Quit", normal_keys, NONE },
void ActionQuit(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window::get_instance()->get_gump_man()->okay_to_quit();
}

// { ActionOldFileGump, 0, "Save/restore", normal_keys, NONE },
void ActionOldFileGump(const int* params) {
	ignore_unused_variable_warning(params);
	auto* fileio = new File_gump();
	Game_window::get_instance()->get_gump_man()->do_modal_gump(fileio, Mouse::hand);
	delete fileio;
}

// { ActionMenuGump, 0, "GameMenu", normal_keys, NONE },
void ActionMenuGump(const int* params) {
	ignore_unused_variable_warning(params);
	auto* gmenu = new Gamemenu_gump();
	Game_window::get_instance()->get_gump_man()->do_modal_gump(gmenu, Mouse::hand);
	delete gmenu;
}

// { ActionMixerGump, 0, "Mixer", normal_keys, NONE },
void ActionMixerGump(const int* params) {
	ignore_unused_variable_warning(params);
	auto* mixer = new Mixer_gump();
	Game_window::get_instance()->get_gump_man()->do_modal_gump(mixer, Mouse::hand);
	delete mixer;
}

// { ActionFileGump, 0, "Save/restore", normal_keys, NONE },
void ActionFileGump(const int* params) {
	ignore_unused_variable_warning(params);
	auto* fileio = new Newfile_gump();
	Game_window::get_instance()->get_gump_man()->do_modal_gump(fileio, Mouse::hand);
	delete fileio;
}

//  { ActionQuicksave, 0, "Quick-save", normal_keys, NONE },
void ActionQuicksave(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	try {
		gwin->write();
	} catch (exult_exception& /*e*/) {
		gwin->get_effects()->center_text(Strings::SavingGameFailed());
		return;
	}
	gwin->get_effects()->center_text(Strings::GameSaved());
	gwin->got_bad_feeling(8);
}

//  { ActionQuickrestore, 0, "Quick-restore", normal_keys, NONE },
void ActionQuickrestore(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	try {
		gwin->read();
	} catch (exult_exception& /*e*/) {
		gwin->get_effects()->center_text(Strings::RestoringGameFailed());
		return;
	}
	gwin->get_effects()->center_text(Strings::GameRestored());
	gwin->paint();
}

//  { ActionAbout, 0, "About Exult", normal_keys, NONE },
void ActionAbout(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	Scroll_gump* scroll;
	scroll = new Scroll_gump();

	scroll->set_from_help(true);
	// add_text has strange behaviour
	// \n and ~ both act as a newline with slightly different spacing
	// it automatically adds a newline if the
	// added text does not start with a ~
	// so ending a line with a newline causes double newlines
	scroll->add_text("Exult V" VERSION "~");
	scroll->add_text("(C) 1998-2025 Exult Team~");
	scroll->add_text("Available under the terms of the ");
	scroll->add_text("GNU General Public License~");
	scroll->add_text("https://exult.info~");
	std::string gitinfo = VersionGetGitInfo(true);
	scroll->add_text(gitinfo.c_str());

	scroll->paint();
	do {
		int x;
		int y;
		Get_click(x, y, Mouse::hand);
	} while (scroll->show_next_page());
	gwin->paint();
	delete scroll;
}

//  { ActionHelp, 0, "List keys", normal_keys, NONE },
void ActionHelp(const int* params) {
	ignore_unused_variable_warning(params);
	keybinder->ShowHelp();
}

//  { ActionCloseGumps, 0, "Close gumps", dont_show, NONE },
void ActionCloseGumps(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window::get_instance()->get_gump_man()->close_all_gumps();
}

//  { ActionCloseOrMenu, "Game menu", normal_keys, NONE },
void ActionCloseOrMenu(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	if (gwin->get_gump_man()->showing_gumps(true)) {
		gwin->get_gump_man()->close_all_gumps();
	} else {
		ActionMenuGump(nullptr);
	}
}

//  { ActionScreenshot, 0, "Take screenshot", normal_keys, NONE },
void ActionScreenshot(const int* params) {
	ignore_unused_variable_warning(params);
	Screen_capture::screenshot();
}

//  { ActionRecordVideo, 0, "Start or stop recording a video", normal_keys, NONE },
void ActionRecordVideo(const int* params) {
	ignore_unused_variable_warning(params);
	Screen_capture::toggle_recording();
}

//  { ActionRepaint, 0, "Repaint screen", dont_show, NONE },
void ActionRepaint(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window::get_instance()->paint();
}

//  { ActionScalevalIncrease, 0, "Increase scaleval", cheat_keys, NONE },
void ActionScalevalIncrease(const int* params) {
	ignore_unused_variable_warning(params);
	increase_scaleval();
}

//  { ActionScalevalDecrease, 0, "Decrease scaleval", cheat_keys, NONE },
void ActionScalevalDecrease(const int* params) {
	ignore_unused_variable_warning(params);
	decrease_scaleval();
}

//  { ActionBrighter, 0, "Increase brightness", normal_keys, NONE },
void ActionBrighter(const int* params) {
	ignore_unused_variable_warning(params);
	change_gamma(true);
}

//  { ActionDarker, 0, "Decrease brightness", normal_keys, NONE },
void ActionDarker(const int* params) {
	ignore_unused_variable_warning(params);
	change_gamma(false);
}

//  { ActionToggleHdLighting, 0, "Toggle new lighting", normal_keys, NONE },
void ActionToggleHdLighting(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	if (!gwin->get_win()->has_hd_lighting()) {
		gwin->get_effects()->center_text("New lighting needs a restart");
		return;
	}
	gwin->toggle_hd_lighting();
	gwin->get_effects()->center_text(gwin->is_hd_lighting_on() ? "New lighting" : "Original lighting");
}

//  { ActionCrt, 0, "Next CRT screen", normal_keys, NONE },
void ActionCrt(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	if (!gwin->is_hd_lighting_on()) {
		gwin->get_effects()->center_text("The CRT screen needs the new lighting");
		return;
	}
	Light_frame& f = Light_frame::get();
	f.set_crt((f.crt_kind + 1) % Light_frame::crt_count());
	static const char* const names[] = {"CRT screen off", "CRT: home TV (slot mask)", "CRT: arcade monitor (shadow mask)",
										"CRT: studio monitor (aperture grille)"};
	gwin->get_effects()->center_text(names[f.crt_kind]);
	config->set("config/video/hd_crt", Light_frame::crt_names[f.crt_kind], true);
	gwin->set_all_dirty();
}

//  { ActionIsometric, 0, "Isometric camera", normal_keys, NONE },
void ActionIsometric(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	Light_frame& f    = Light_frame::get();
	f.iso             = !f.iso;
	if (f.iso && f.classic()) {
		gwin->get_effects()->center_text("Isometric camera: needs the new lighting (F7)");
	} else {
		gwin->get_effects()->center_text(f.iso ? "Isometric camera on" : "Isometric camera off");
	}
	config->set("config/video/hd_isometric", f.iso ? "yes" : "no", true);
	gwin->set_all_dirty();
}

//  { ActionParallax, 0, "Parallax (test)", normal_keys, NONE },
void ActionParallax(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	Light_frame& f    = Light_frame::get();
	f.parallax        = f.parallax > 0.0f ? 0.0f : 0.003f;
	gwin->get_effects()->center_text(f.parallax > 0.0f ? "Parallax on (test)" : "Parallax off (test)");
	gwin->set_all_dirty();
}

//  { ActionLightingOptions, 0, "Relit options", normal_keys, NONE },
void ActionLightingOptions(const int* params) {
	ignore_unused_variable_warning(params);
	LightingOptions_gump opts;
	Game_window::get_instance()->get_gump_man()->do_modal_gump(&opts, Mouse::hand);
}

//  { ActionTestWindow, 0, "Test window", normal_keys, NONE },
void ActionTestWindow(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window*    gwin = Game_window::get_instance();
	TestPlaces_gump test;
	gwin->get_gump_man()->do_modal_gump(&test, Mouse::hand);
	const Tile_coord t = test.get_chosen();
	if (t.tx >= 0 && gwin->get_main_actor()) {
		gwin->teleport_party(t, true);
	}
}

//  { ActionDebugView, 1, "Lighting debug view", normal_keys, NONE },
void ActionDebugView(const int* params) {
	Game_window* gwin = Game_window::get_instance();
	if (!gwin->is_hd_lighting_on()) {
		gwin->get_effects()->center_text("Debug views need the new lighting");
		return;
	}
	// (By number, as lighting.frag has them.)
	static const char* const names[] = {"Normal view",
										"Original glass and effects",
										"Debug view: height",
										"Debug view: surface direction",
										"Debug view: light only",
										"Debug view: sun shadow",
										"Debug view: contact shadow",
										"Debug view: glow",
										"Debug view: nearest light",
										"Debug view: materials",
										"Debug view: ambient occlusion",
										"Debug view: weather kept off indoors",
										"Debug view: cave water and crystals",
										"Debug view: the gale",
										"Debug view: walkways and ice",
										"Debug view: Felucca's shadow"};
	constexpr int count = int(sizeof(names) / sizeof(names[0]));
	const int     want  = params[0] >= 0 && params[0] < count ? params[0] : 0;
	Light_frame&  frame = Light_frame::get();
	frame.view          = frame.view == want ? 0 : want;    // (Again: back to the normal view.)
	gwin->set_all_dirty();
	gwin->get_effects()->center_text(names[frame.view]);
}

//  { ActionFullscreen, 0, "Toggle fullscreen", normal_keys, NONE },
void ActionFullscreen(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	setup_video(!gwin->get_win()->is_fullscreen(), TOGGLE_FULLSCREEN);
	const char* msg;
	if (gwin->get_win()->is_fullscreen()) {
		msg = "Fullscreen applied.\nKeep?";
	} else {
		msg = "Windowed mode.\nKeep?";
	}
	if (Countdown_gump::ask(msg, 20)) {
		config->set("config/video/fullscreen", gwin->get_win()->is_fullscreen() ? "yes" : "no", true);
	} else {
		setup_video(!gwin->get_win()->is_fullscreen(), TOGGLE_FULLSCREEN);
	}
}

//  { ActionUseItem, 3, "Use item", dont_show, NONE },
// params[0] = shape nr.
// params[1] = frame nr.
// params[2] = quality
void ActionUseItem(const int* params) {
	const int framenum = params[1] == -1 ? c_any_framenum : params[1];
	const int qual     = params[2] == -1 ? c_any_qual : params[2];
	Game_window::get_instance()->activate_item(params[0], framenum, qual);

	Mouse::mouse()->set_speed_cursor();
}

//  { ActionUseItem, 3, "Use food", dont_show, NONE },
void ActionUseFood(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	if (GAME_SI) {
		int p[2];
		p[0] = 1557;
		p[1] = 0;
		ActionCallUsecode(p);
	} else if (
			gwin->activate_item(377) ||    // Food
			gwin->activate_item(616)) {    // Drinks
		Mouse::mouse()->set_speed_cursor();
	}
}

//  { ActionCallUsecode, 2, "Call usecode", dont_show, NONE },
// params[0] = usecode function.
// params[1] = event id.
void ActionCallUsecode(const int* params) {
	Usecode_machine* usecode = Game_window::get_instance()->get_usecode();
	usecode->call_usecode(params[0], nullptr, static_cast<Usecode_machine::Usecode_events>(params[1]));

	Mouse::mouse()->set_speed_cursor();
}

//  { ActionCombat, 0, "Toggle combat", normal_keys, NONE },
void ActionCombat(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	gwin->toggle_combat();
	gwin->paint();
	Mouse::mouse()->set_speed_cursor();
}

//  { ActionCombatPause, 0, "Pause combat", normal_keys, NONE },
void ActionCombatPause(const int* params) {
	ignore_unused_variable_warning(params);
	Combat::toggle_pause();
	Mouse::mouse()->set_speed_cursor();
}

//  { ActionSlowMotion, 0, "Slow motion", normal_keys, NONE },
void ActionSlowMotion(const int* params) {
	ignore_unused_variable_warning(params);
	Tactical::toggle_slow();
}

//  { ActionTarget, 0, "Target mode", normal_keys, NONE },
void ActionTarget(const int* params) {
	ignore_unused_variable_warning(params);
	int x;
	int y;
	if (!Get_click(x, y, Mouse::greenselect)) {
		return;
	}
	Game_window::get_instance()->double_clicked(x, y);
	Mouse::mouse()->set_speed_cursor();
}

//  { ActionInventory, 1, "Show inventory", normal_keys, NONE },
// params[0] = party member (0-7), or -1 for 'next'
void ActionInventory(const int* params) {
	Game_window* gwin           = Game_window::get_instance();
	static int   inventory_page = -1;
	Actor*       actor;

	if (params[0] == -1) {
		Gump_manager* gump_man    = gwin->get_gump_man();
		const int     party_count = gwin->get_party_man()->get_count();

		for (int i = 0; i <= party_count; ++i) {
			actor = Get_party_member(i);
			if (!actor) {
				continue;
			}

			const int shapenum = actor->inventory_shapenum();
			// Check if this actor's inventory page is open or not
			if (!gump_man->find_gump(actor, shapenum) && actor->can_act_charmed()) {
				gump_man->add_gump(actor, shapenum, true);    // force showing inv.
				inventory_page = i;
				return;
			}
		}
		inventory_page = (inventory_page + 1) % (party_count + 1);
	} else {
		inventory_page = params[0];
		if (inventory_page < 0 || inventory_page > gwin->get_party_man()->get_count()) {
			return;
		}
	}

	actor = Get_party_member(inventory_page);
	if (actor && actor->can_act_charmed()) {
		actor->show_inventory();    // force showing inv.
	}

	Mouse::mouse()->set_speed_cursor();
}

//  { ActionTryKeys, 0, "Try keys", normal_keys, NONE },
void ActionTryKeys(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	int          x;
	int          y;    // Allow dragging.
	if (!Get_click(x, y, Mouse::greenselect, nullptr, true)) {
		return;
	}
	// Look for obj. in open gump.
	Gump* gump = gwin->get_gump_man()->find_gump(x, y);
	int   gx;
	int   gy;
	gwin->get_gump_man()->map_game_to_gump(gump, x, y, gx, gy);
	Game_object* obj;
	if (gump) {
		obj = gump->find_object(gx, gy);
	} else {    // Search rest of world.
		obj = gwin->find_object(x, y);
	}
	if (!obj) {
		return;
	}
	const int qual = obj->get_quality();    // Key quality should match.
	Actor*    party[10];                    // Get ->party members.
	const int party_cnt = gwin->get_party(&party[0], 1);
	for (int i = 0; i < party_cnt; i++) {
		Actor*             act = party[i];
		Game_object_vector keys;    // Get keys.
		if (act->get_objects(keys, 641, qual, c_any_framenum)) {
			for (size_t i = 0; i < keys.size(); i++) {
				if (!keys[i]->inside_locked()) {
					// intercept the click_on_item call made by the key-usecode
					Usecode_machine* ucmachine = gwin->get_usecode();
					Game_object*     oldtarg;
					Tile_coord*      oldtile;
					ucmachine->save_intercept(oldtarg, oldtile);
					ucmachine->intercept_click_on_item(obj);
					keys[0]->activate();
					ucmachine->restore_intercept(oldtarg, oldtile);
					return;
				}
			}
		}
	}
	Mouse::mouse()->flash_shape(Mouse::redx);    // Nothing matched.
}

//  { ActionStats, 1, "Show stats", normal_keys, NONE },
// params[0] = party member (0-7), or -1 for 'next'
void ActionStats(const int* params) {
	Game_window* gwin       = Game_window::get_instance();
	static int   stats_page = -1;
	Actor*       actor;

	if (params[0] == -1) {
		Gump_manager* gump_man    = gwin->get_gump_man();
		const int     party_count = gwin->get_party_man()->get_count();
		const int     shapenum    = game->get_shape("gumps/statsdisplay");

		for (int i = 0; i <= party_count; ++i) {
			actor = Get_party_member(i);
			if (!actor) {
				continue;
			}

			// Check if this actor's stats page is open or not
			if (!gump_man->find_gump(actor, shapenum)) {
				gump_man->add_gump(actor, shapenum);    // force showing stats.
				stats_page = i;
				return;
			}
		}
		stats_page = (stats_page + 1) % (party_count + 1);
	} else {
		stats_page = params[0];
		if (stats_page < 0 || stats_page >= gwin->get_party_man()->get_count()) {
			stats_page = 0;
		}
	}

	actor = Get_party_member(stats_page);
	if (actor) {
		gwin->get_gump_man()->add_gump(actor, game->get_shape("gumps/statsdisplay"));
	}

	Mouse::mouse()->set_speed_cursor();
}

//  { ActionCombatStats, 0, "Show Combat stats", normal_keys, SERPENT_ISLE }
void ActionCombatStats(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	const int    cnt  = gwin->get_party_man()->get_count();
	gwin->get_gump_man()->add_gump(nullptr, game->get_shape("gumps/cstats/1") + cnt);
}

//  { ActionFaceStats, 0, "Change Face Stats State", normal_keys, NONE }
void ActionFaceStats(const int* params) {
	ignore_unused_variable_warning(params);
	Face_stats::AdvanceState();
	Face_stats::save_config(config);
}

void ActionUseHealingItems(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	if (gwin->activate_item(827)) {    // bandage
		return;
	}

	// Potions are wasted if at full health so we will check for that
	int x;
	int y;
	if (!is_party_item(340, 1) || !Get_click(x, y, Mouse::greenselect)) {
		return;
	}
	Game_object* obj = gwin->find_object(x, y);
	if (obj) {
		Actor* target = obj->as_actor();
		if (target && target->get_property(Actor::health) < target->get_property(Actor::strength)) {
			Game_object*     oldtarg;
			Tile_coord*      oldtile;
			Usecode_machine* ucmachine = gwin->get_usecode();

			ucmachine->save_intercept(oldtarg, oldtile);
			ucmachine->intercept_click_on_item(obj);
			gwin->activate_item(340, 1);    // healing potion
			ucmachine->restore_intercept(oldtarg, oldtile);
			return;
		}
	}
}

//  { ActionSIIntro, 0,  "Show SI intro", cheat_keys, SERPENT_ISLE },
void ActionSIIntro(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	game->set_jive();
	game->play_intro();
	game->clear_jive();
	gwin->clear_screen(true);
	gwin->get_pal()->set(0);
	gwin->paint();
	gwin->get_pal()->fade(50, 1, 0);
}

//  { ActionEndgame, 1, "Show endgame", cheat_keys, BLACK_GATE },
// params[0] = -1,0 = won, 1 = lost
void ActionEndgame(const int* params) {
	Game_window* gwin = Game_window::get_instance();
	game->end_game(params[0] != 1, true);
	gwin->clear_screen(true);
	gwin->get_pal()->set(0);
	gwin->paint();
	gwin->get_pal()->fade(50, 1, 0);
}

//  { ActionScrollLeft, 0, "Scroll left", cheat_keys, NONE },
void ActionScrollLeft(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	for (int i = 16; i; i--) {
		gwin->view_left();
	}
}

//  { ActionScrollRight, 0, "Scroll right", cheat_keys, NONE },
void ActionScrollRight(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	for (int i = 16; i; i--) {
		gwin->view_right();
	}
}

//  { ActionScrollUp, 0, "Scroll up", cheat_keys, NONE },
void ActionScrollUp(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	for (int i = 16; i; i--) {
		gwin->view_up();
	}
}

//  { ActionScrollDown, 0, "Scroll down", cheat_keys, NONE },
void ActionScrollDown(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	for (int i = 16; i; i--) {
		gwin->view_down();
	}
}

int get_walking_speed(const int* params) {
	Game_window* gwin = Game_window::get_instance();
	const int    parm = params ? params[0] : 0;
	int          speed;
	if (parm == 2) {
		speed = Mouse::slow_speed_factor;
	} else if (gwin->in_combat()) {
		speed = Mouse::medium_combat_speed_factor;
	} else if (gwin->is_hostile_nearby() && !cheat.in_god_mode()) {
		speed = parm == 1 ? Mouse::medium_speed_factor : Mouse::hostile_speed_factor;    // (A little slowed.)
	} else {
		speed = parm == 1 ? Mouse::medium_speed_factor : Mouse::fast_speed_factor;
	}
	return 200 * gwin->get_std_delay() / speed;
}

/*
 *  Walking with the keys: the walking keys held down (a bit each, as in
 *  Walk_keys below) give the way to go, so two held together walk on the
 *  diagonal, and letting one go walks on the way the others still give
 *  (it used to stop, though another was held, until the key repeated).
 */
namespace {
	unsigned walk_keys_held  = 0;
	int      walk_keys_speed = 0;    // The pace they asked for.
	const int Walk_keys[8][2] = {
			{-1,  0},
            { 1,  0},
            { 0, -1},
            { 0,  1},
            { 1, -1},
            { 1,  1},
            {-1, -1},
            {-1,  1}
    };
}    // namespace

static void Walk_key(const int* params, int which, bool down) {
	if (down) {
		walk_keys_held |= 1u << which;
	} else {
		walk_keys_held &= ~(1u << which);
	}
	walk_keys_speed = get_walking_speed(params);
	Walk_keys_tick(true);
}

/*
 *  Once a frame (and when the keys change): while walking keys are held,
 *  keep walking their way (a step at a time, as with the mouse button held;
 *  the keyboard only repeats the key pressed last).
 */
void Walk_keys_tick(bool changed) {
	Game_window* gwin = Game_window::get_instance();
	if (!walk_keys_held && !changed) {
		return;
	}
	if (!changed) {
		// (A key let go while the window was in the background never says so:
		// if none is down at all, none's held.)
		int         nkeys = 0;
		const bool* keys  = SDL_GetKeyboardState(&nkeys);
		bool        any   = false;
		for (int k = 0; k < nkeys && !any; k++) {
			any = keys[k];
		}
		if (!any && !SDL_getenv("EXULT_DEV_SCRIPT")) {
			walk_keys_held = 0;
			return;
		}
		if (gwin->is_moving() && gwin->get_step_tile_delta() != 1) {
			return;
		}
	}
	int dx = 0;
	int dy = 0;
	for (int k = 0; k < 8; k++) {
		if (walk_keys_held & (1u << k)) {
			dx += Walk_keys[k][0];
			dy += Walk_keys[k][1];
		}
	}
	dx = std::clamp(dx, -1, 1);
	dy = std::clamp(dy, -1, 1);
	if (dx == 0 && dy == 0) {
		if (changed) {
			walk_keys_held = 0;
			gwin->stop_actor();
		}
		return;
	}
	if (!gwin->main_actor_can_act_charmed()) {
		return;
	}
	int ax;
	int ay;
	gwin->get_main_actor_screen(ax, ay);
	gwin->start_actor(ax + 50 * dx, ay + 50 * dy, walk_keys_speed);
}

//  { ActionWalkWest, 0, "Walk west", normal_keys, NONE },
void ActionWalkWest(const int* params) {
	Walk_key(params, 0, true);
}

void ActionStopWalkWest(const int* params) {
	Walk_key(params, 0, false);
}

//  { ActionWalkEast, 0, "Walk east", normal_keys, NONE },
void ActionWalkEast(const int* params) {
	Walk_key(params, 1, true);
}

void ActionStopWalkEast(const int* params) {
	Walk_key(params, 1, false);
}

//  { ActionWalkNorth, 0, "Walk north", normal_keys, NONE },
void ActionWalkNorth(const int* params) {
	Walk_key(params, 2, true);
}

void ActionStopWalkNorth(const int* params) {
	Walk_key(params, 2, false);
}

//  { ActionWalkSouth, 0, "Walk south", normal_keys, NONE },
void ActionWalkSouth(const int* params) {
	Walk_key(params, 3, true);
}

void ActionStopWalkSouth(const int* params) {
	Walk_key(params, 3, false);
}

//  { ActionWalkNorthEast, 0, "Walk north-east", normal_keys, NONE },
void ActionWalkNorthEast(const int* params) {
	Walk_key(params, 4, true);
}

void ActionStopWalkNorthEast(const int* params) {
	Walk_key(params, 4, false);
}

//  { ActionWalkSouthEast, 0, "Walk south-east", normal_keys, NONE },
void ActionWalkSouthEast(const int* params) {
	Walk_key(params, 5, true);
}

void ActionStopWalkSouthEast(const int* params) {
	Walk_key(params, 5, false);
}

//  { ActionWalkNorthWest, 0, "Walk north-west", normal_keys, NONE },
void ActionWalkNorthWest(const int* params) {
	Walk_key(params, 6, true);
}

void ActionStopWalkNorthWest(const int* params) {
	Walk_key(params, 6, false);
}

//  { ActionWalkSouthWest, 0, "Walk south-west", normal_keys, NONE },
void ActionWalkSouthWest(const int* params) {
	Walk_key(params, 7, true);
}

void ActionStopWalkSouthWest(const int* params) {
	Walk_key(params, 7, false);
}

//  { ActionStopWalking, 0, "Stop Walking", cheat_keys, NONE },
void ActionStopWalking(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	walk_keys_held    = 0;
	gwin->stop_actor();
}

//  { ActionCenter, 0, "Center screen", cheat_keys, NONE },
void ActionCenter(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window* gwin = Game_window::get_instance();
	gwin->center_view(gwin->get_camera_actor()->get_tile());
	gwin->paint();
}

//  { ActionShapeBrowser, 0, "Shape browser", cheat_keys, NONE },
void ActionShapeBrowser(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.shape_browser();
}

void ActionShapeBrowserHelp(const int* params) {
	ignore_unused_variable_warning(params);
	keybinder->ShowBrowserKeys();
}

//  { ActionCreateShape, 3, "Create last shape", cheat_keys, NONE },
// params[0] = shape nr., or -1 for 'last selected shape in browser'
// params[1] = frame nr.
// params[2] = quantity
// params[3] = quality
void ActionCreateShape(const int* params) {
	if (params[0] == -1) {
		cheat.create_last_shape();
	} else {
		Game_window* gwin     = Game_window::get_instance();
		const int    delta    = params[2] == -1 ? 1 : params[2];
		const int    shapenum = params[0];
		const int    qual     = params[2] == -1 ? c_any_qual : params[2];
		const int    framenum = params[1] == -1 ? 0 : params[1];
		gwin->get_main_actor()->add_quantity(delta, shapenum, qual, framenum);
		gwin->get_effects()->center_text(Strings::ObjectCreated());
	}
}

//  { ActionDeleteObject, 0, "Delete object", cheat_keys, NONE },
void ActionDeleteObject(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.delete_object();
}

//  { ActionDeleteSelected, "Delete selected", true, true, NONE, false },
void ActionDeleteSelected(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.delete_selected();
}

//  { ActionMoveSelected, 3, "Move selected", cheat_keys, NONE },
// params[0] = deltax (tiles)
// params[1] = deltay
// params[2] = deltaz
void ActionMoveSelected(const int* params) {
	cheat.move_selected(params[0], params[1], params[2]);
}

//  { ActionClearSelected, "Clear selected", true, true, NONE, false },
void ActionClearSelected(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.clear_selected();
}

void ActionCycleFrames(const int* params) {
	cheat.cycle_selected_frame(params[0]);
}

void ActionRotateFrames(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.rotate_selected_frame();
}

//  { ActionToggleEggs, 0, "Toggle egg display", cheat_keys, NONE },
void ActionToggleEggs(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.toggle_eggs();
}

//  { ActionToggleEggAreas, 0, "Toggle egg area display", cheat_keys, NONE },
void ActionToggleEggAreas(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.toggle_egg_areas();
}

//  { ActionGodMode, 1, "Toggle god mode", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionGodMode(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_god();
	} else {
		cheat.set_god(params[0] != 0);
	}
}

//  { ActionGender, 0, "Change gender", cheat_keys, NONE },
void ActionGender(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.change_gender();
}

//  { ActionCheatHelp, 0, "List cheat keys", cheat_keys, NONE },
void ActionCheatHelp(const int* params) {
	ignore_unused_variable_warning(params);
	keybinder->ShowCheatHelp();
}

//  { ActionMapeditHelp, 0, "List mapedit keys", mapedit_keys, NONE },
void ActionMapeditHelp(const int* params) {
	ignore_unused_variable_warning(params);
	keybinder->ShowMapeditHelp();
}

//  { ActionInfravision, 1, "Toggle infravision", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionInfravision(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_infravision();
	} else {
		cheat.set_infravision(params[0] != 0);
	}
}

//  { ActionSkipLift, 1, "Change skiplift", cheat_keys, NONE },
// params[0] = level, or -1 to decrease one
void ActionSkipLift(const int* params) {
	if (params[0] == -1) {
		cheat.dec_skip_lift();
	} else {
		cheat.set_skip_lift(params[0]);
	}
}

//  { ActionLevelup, 1, "Level-up party", cheat_keys, NONE },
// params[0] = nr. of levels (or -1 for one)
void ActionLevelup(const int* params) {
	const int cnt = params[0] == -1 ? 1 : params[0];
	for (int i = 0; i < cnt; i++) {
		cheat.levelup_party();
	}
}

//  { ActionMapEditor, 1, "Toggle map-editor mode", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionMapEditor(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_map_editor();
	} else {
		cheat.set_map_editor(params[0] != 0);
	}
}

// { ActionHackMover, "Toggle hack-mover mode", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionHackMover(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_hack_mover();
	} else {
		cheat.set_hack_mover(params[0] != 0);
	}
}

//  { ActionMapTeleport, 0, "Map teleport", cheat_keys, NONE },
void ActionMapTeleport(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.map_teleport();
}

//  { ActionWriteMiniMap, 0, "Write minimap", cheat_keys, NONE },
void ActionWriteMiniMap(const int* params) {
	ignore_unused_variable_warning(params);
	Game_map::write_minimap();
}

//  { ActionTeleport, 0, "Teleport to cursor", cheat_keys, NONE },
void ActionTeleport(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.cursor_teleport();
}

void ActionTeleportTargetMode(const int* params) {
	ignore_unused_variable_warning(params);
	int x;
	int y;
	if (!Get_click(x, y, Mouse::redx)) {
		return;
	}
	cheat.cursor_teleport();
}

//  { ActionNextMapTeleport, 0, "Teleport to next map", cheat_keys, NONE },
void ActionNextMapTeleport(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.next_map_teleport();
}

//  { ActionTime, 0, "Next time period", cheat_keys, NONE },
void ActionTime(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.fake_time_period();
}

//  { ActionWizard, 1, "Toggle archwizard mode", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionWizard(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_wizard();
	} else {
		cheat.set_wizard(params[0] != 0);
	}
}

//  { ActionHeal, 0, "Heal party", cheat_keys, NONE },
void ActionHeal(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.heal_party();
}

//  { ActionCheatScreen, 0, "Cheat Screen", cheat_keys, NONE },
void ActionCheatScreen(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.cheat_screen();
}

//  { ActionPickPocket, 1, "Toggle Pickpocket", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionPickPocket(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_pickpocket();
	} else {
		cheat.set_pickpocket(params[0] != 0);
	}
}

//  { ActionPickPocket, 1, "Toggle Pickpocket", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionNPCNumbers(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_number_npcs();
	} else {
		cheat.set_number_npcs(params[0] != 0);
	}
}

//  { ActionGrabActor, 1, "Grab Actor for Cheatscreen", cheat_keys, NONE },
// params[0] = -1 for toggle, 0 for off, 1 for on
void ActionGrabActor(const int* params) {
	if (params[0] == -1) {
		cheat.toggle_grab_actor();
	} else {
		cheat.set_grab_actor(params[0] != 0);
	}
}

//  { ActionCut, "Cut Selected Objects", normal_keys, NONE, true},
void ActionCut(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.cut(false);
}

//  { ActionCopy, "Copy Selected Objects", normal_keys, NONE, true},
void ActionCopy(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.cut(true);
}

//  { ActionPaste, "Paste Selected Objects", normal_keys, NONE, true},
void ActionPaste(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.paste();
}

//  { ActionPlayMusic, 1, "Play song", cheat_keys, NONE },
// params[0] = song nr., or -1 for next, -2 for previous
void ActionPlayMusic(const int* params) {
	static int mnum = 0;

	if (params[0] == -1) {
		Audio::get_ptr()->start_music(mnum++, false);
	} else if (params[0] == -2) {
		if (mnum > 0) {
			Audio::get_ptr()->start_music(--mnum, false);
		}
	} else {
		mnum = params[0];
		Audio::get_ptr()->start_music(mnum, false);
	}
}

//  { ActionNaked, 0, "Toggle naked mode", cheat_keys, SERPENT_ISLE },
void ActionNaked(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.toggle_naked();
}

//  { ActionPetra, 0, "Toggle Petra mode", cheat_keys, SERPENT_ISLE },
void ActionPetra(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.toggle_Petra();
}

//  { ActionSkinColour, 0 "Change skin colour", cheat_keys, NONE },
void ActionSkinColour(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.change_skin();
}

//   { ActionNotebook, 0, "Show notebook", normal_keys, NONE, false },
void ActionNotebook(const int* params) {
	ignore_unused_variable_warning(params);
	Game_window*   gwin  = Game_window::get_instance();
	Gump_manager*  gman  = gwin->get_gump_man();
	Notebook_gump* notes = Notebook_gump::get_instance();
	if (notes) {
		gman->remove_gump(notes);    // Want to raise to top.
	} else {
		notes = Notebook_gump::create();
	}
	gman->add_gump(notes);
	gwin->paint();
}

//  { ActionSoundTester, 0, "Sound tester", cheat_keys, NONE }
void ActionSoundTester(const int* params) {
	ignore_unused_variable_warning(params);
	cheat.sound_tester();
}

void ActionTest(const int* params) {
	ignore_unused_variable_warning(params);
}

void ActionToggleBBoxes(const int* /*params*/) {
	Game_window::get_instance()->get_render()->increment_bbox_index();
}

void ActionPerfMetrics(const int* /*params*/) {
	PerformanceTimer::IncMode();
}
