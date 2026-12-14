/*
Copyright (C) 2026 Britannia Relit

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "TestPlaces_gump.h"

#include "Configuration.h"
#include "Gump_ToggleButton.h"
#include "Gump_button.h"
#include "Text_button.h"
#include "actors.h"
#include "climate.h"
#include "effects.h"
#include "exult.h"
#include "font.h"
#include "game.h"
#include "gameclk.h"
#include "gamewin.h"
#include "lightrender.h"
#include "terrain.h"

#include <SDL3/SDL_clipboard.h>

#include <cstdio>
#include <iostream>
#include <tuple>

namespace {
	struct Place {
		const char* name;
		int         page;    // 0 towns, 1 other places.
		int         tx, ty, tz;
	};

	// (Black Gate.  Towns by where someone who lives there stands.)
	const Place places_bg[] = {
			{          "Trinsic", 0, 1040, 2214, 0},
			{          "Britain", 0,  871, 1413, 0},
			{   "Castle British", 0,  926, 1135, 0},
			{             "Paws", 0,  827, 1736, 0},
			{             "Cove", 0, 1559, 1357, 0},
			{            "Minoc", 0, 1672,  503, 0},
			{           "Vesper", 0, 2182, 1129, 0},
			{              "Yew", 0,  500,  471, 0},
			{     "Empath Abbey", 0,  333,  334, 0},
			{       "Skara Brae", 0,  171, 1380, 0},
			{           "Jhelom", 0,  234, 2550, 0},
			{   "Serpent's Hold", 0, 1428, 2742, 0},
			{  "Buccaneer's Den", 0, 1576, 1963, 0},
			{         "Moonglow", 0, 2742, 1625, 0},
			{         "Lycaeum", 0, 2678, 1555, 0},
			{           "Terfin", 0, 2153, 2823, 0},
			{       "Fens (swamp)", 1, 1320, 1128, 0},
			{      "Deep forest", 1,  216,  936, 0},
			{           "Jungle", 1, 2344,  616, 0},
			{    "Poppy meadow", 1, 1160,  808, 0},
			{      "Sand, dunes", 1, 2430,  968, 0},
			{       "River ford", 1, 1096, 1328, 0},
			{      "Beach, surf", 1, 2760, 1420, 0},
			{         "Open sea", 1, 2810, 1420, 0},
			{      "Mill stream", 1, 1688,  480, 4},
			{    "Trinsic docks", 1, 1132, 2204, 0},
			{         "Moongate", 1, 1026, 2436, 0},
			{   "Britain bakery", 1,  884, 1404, 0},
			{    "Trinsic house", 1, 1065, 2228, 0},
			{      "Cave, fire", 1,  653, 1871, 0},
			{    "Cave daylight", 1,  840,  990, 0},
			{     "Yew graveyard", 1,  245,  258, 0},
			{         "Yew crypt", 1,  150, 1396, 0},
			{    "Treasure room", 1, 2853, 2756, 0},
			{    "Magic weapons", 1, 1458, 2711, 0},
			{   "Fellowship hall", 1, 2790, 1497, 0},
			{   "Ship (sailing)", 1, 1732, 1968, 0},
			{   "Hoe of Destr.", 1, 1190, 1352, 0},
			{   "The Black Gate", 1, 2603, 2600, 0},
			{        "The ether", 1, 2921, 2414, 0},
    };

	// (Serpent Isle, likewise.)
	const Place places_si[] = {
			{          "Monitor", 0,  975, 2551, 0},
			{             "Fawn", 0, 1061, 1881, 0},
			{      "Fawn, north", 0,  950, 1720, 0},
			{        "Moonshade", 0, 2245, 1858, 0},
			{      "Seminarium", 0, 2386, 2085, 0},
			{    "Sleeping Bull", 0, 1290, 2235, 0},
			{    "Mad Mage Isle", 0, 2068, 1323, 0},
			{  "Shamino's castle", 0, 1826,  627, 0},
			{      "Bull Tower", 0, 1020, 2090, 0},
			{   "Goblin village", 0,  715, 1340, 0},
			{    "Gwani village", 0, 1160,  838, 0},
			{   "Draygan's camp", 0, 1585, 1100, 0},
			{  "Start: the ship", 1,  398, 2483, 1},
			{ "Start: the beach", 1,  478, 2483, 0},
			{      "Deep forest", 1,  600, 1900, 0},
			{     "Gorlab swamp", 1, 1560, 1480, 0},
			{        "Snowfield", 1, 1503,  928, 0},
			{  "Snow mountains", 1, 1566,  940, 0},
			{         "Icebergs", 1,  672,  546, 0},
			{         "Icy sea", 1,  607,  287, 0},
			{         "Ice cave", 1, 1432,  735, 0},
			{   "Furnace, lava", 1, 1500, 2580, 0},
			{  "Moonshade meadow", 1, 2208, 1763, 0},
			{      "Dream world", 1, 2918, 1079, 0},
    };

	// The places of the game that's running.
	const Place* Places(int& count) {
		if (GAME_SI) {
			count = int(std::size(places_si));
			return places_si;
		}
		count = int(std::size(places_bg));
		return places_bg;
	}

	constexpr int col_w   = 104;    // Width of a place's button.
	constexpr int col_gap = 4;
	constexpr int columns = 3;
	constexpr int left    = 6;
	constexpr int rows    = 8;    // Places per column.
	// (A little wider than the places: room for all the weathers in a row.)
	constexpr int width   = 2 * left + columns * col_w + (columns - 1) * col_gap + 24;
}    // namespace

using TestPlaces_button  = CallbackTextButton<TestPlaces_gump>;
using TestPlace_button   = CallbackTextButton<TestPlaces_gump, int>;
using TestPage_button    = CallbackTextButton<TestPlaces_gump, int>;
using TestTime_button    = CallbackTextButton<TestPlaces_gump, int, int>;
using TestTime_button1   = CallbackTextButton<TestPlaces_gump, int>;
using TestPlaces_toggle  = CallbackToggleTextButton<TestPlaces_gump>;

TestPlaces_gump::TestPlaces_gump() : Modal_gump(nullptr, -1) {
	SetProceduralBackground(TileRect(0, 0, width, yForRow(rows + 1) + 8 + 9 * 15 + 14), -1);
	// Row 0: the pages, and closing.
	common.push_back(std::make_unique<TestPage_button>(this, &TestPlaces_gump::show_page, std::tuple<int>(0), "Towns", left, yForRow(0), 60));
	common.push_back(std::make_unique<TestPage_button>(
			this, &TestPlaces_gump::show_page, std::tuple<int>(1), "Other places", left + 64, yForRow(0), 80));
	common.push_back(std::make_unique<TestPlaces_button>(this, &TestPlaces_gump::close, "Close", width - left - 50, yForRow(0), 50));
	// The places, a column at a time.
	int count[2] = {0, 0};
	int          total = 0;
	const Place* list  = Places(total);
	for (int i = 0; i < total; i++) {
		const Place& p   = list[i];
		const int    n   = count[p.page]++;
		const int    col = n / rows;
		const int    row = n % rows;
		if (col >= columns) {
			continue;
		}
		places[p.page].push_back(std::make_unique<TestPlace_button>(
				this, &TestPlaces_gump::go_to, std::tuple<int>(i), p.name, left + col * (col_w + col_gap), yForRow(row + 1) + 4,
				col_w));
	}
	// The time of day, the weather, the ground.
	const int ty = yForRow(rows + 1) + 8;
	common.push_back(std::make_unique<TestTime_button>(this, &TestPlaces_gump::set_time, std::tuple<int, int>(6, 0), "Dawn", left + 58, ty, 46));
	common.push_back(std::make_unique<TestTime_button>(this, &TestPlaces_gump::set_time, std::tuple<int, int>(12, 0), "Noon", left + 108, ty, 46));
	common.push_back(std::make_unique<TestTime_button>(this, &TestPlaces_gump::set_time, std::tuple<int, int>(18, 30), "Dusk", left + 158, ty, 46));
	common.push_back(std::make_unique<TestTime_button>(this, &TestPlaces_gump::set_time, std::tuple<int, int>(23, 0), "Night", left + 208, ty, 46));
	const int wy                         = ty + 15;
	const char* const weathers[]         = {"Auto", "Clear", "Rain", "Storm", "Snow", "Blizzard", "Fog"};
	// (Side by side, each as wide as its name.)
	for (int i = 0, wx = left + 58; i < 7; i++) {
		auto btn = std::make_unique<TestTime_button1>(this, &TestPlaces_gump::set_weather, std::tuple<int>(i - 1), weathers[i], wx, wy, 30);
		wx += btn->get_rect().w + 3;
		common.push_back(std::move(btn));
	}
	const int         gy        = wy + 15;
	const char* const grounds[] = {"Dry", "Wet", "Snowy", "Icy"};
	for (int i = 0; i < 4; i++) {
		common.push_back(std::make_unique<TestTime_button1>(
				this, &TestPlaces_gump::set_ground, std::tuple<int>(i), grounds[i], left + 58 + i * 50, gy, 46));
	}
	const int         ky       = gy + 15;
	const char* const skies[] = {"Auto", "None", "Few", "Many"};
	for (int i = 0; i < 4; i++) {
		common.push_back(std::make_unique<TestTime_button1>(
				this, &TestPlaces_gump::set_clouds, std::tuple<int>(i), skies[i], left + 58 + i * 50, ky, 46));
	}
	const int sy = ky + 15;
	for (int i = 0; i < 4; i++) {
		common.push_back(std::make_unique<TestTime_button1>(
				this, &TestPlaces_gump::set_season, std::tuple<int>(i), Climate::season_name(Climate::Season(i)),
				left + 58 + i * 53, sy, 50));
	}
	// The moons: as the days go, both new, Trammel full, Felucca full, both
	// gibbous (days of their month; the status line names the phases).
	const int         my       = sy + 15;
	const char* const moons[]  = {"Auto", "New", "Trammel", "Felucca", "Both"};
	const int         days[]   = {-1, 1, 6, 8, 7};
	for (int i = 0, mx = left + 58; i < 5; i++) {
		auto btn = std::make_unique<TestTime_button1>(this, &TestPlaces_gump::set_moons, std::tuple<int>(days[i]), moons[i], mx, my, 30);
		mx += btn->get_rect().w + 3;
		common.push_back(std::move(btn));
	}
	// The hills (terrain.h), and the view that shows how the land lies.
	const int         hy        = my + 15;
	const char* const terrain[] = {"Off", "Subtle", "Normal", "Bold", "Contours", "Raised"};
	for (int i = 0, hx = left + 58; i < 6; i++) {
		auto btn = std::make_unique<TestTime_button1>(this, &TestPlaces_gump::set_terrain, std::tuple<int>(i), terrain[i], hx, hy, 40);
		hx += btn->get_rect().w + 3;
		common.push_back(std::move(btn));
	}
	// Copying where the Avatar is, and the clock.
	const int cy = hy + 18;
	common.push_back(std::make_unique<TestPlaces_button>(this, &TestPlaces_gump::copy_position, "Copy position", left, cy, 90));
	const std::vector<std::string> off_on = {"Clock: off", "Clock: on"};
	common.push_back(std::make_unique<TestPlaces_toggle>(
			this, &TestPlaces_gump::toggle_clock, off_on, gwin->is_clock_shown() ? 1 : 0, width - left - 70, cy, 70));
}

TestPlaces_gump::~TestPlaces_gump() = default;

void TestPlaces_gump::go_to(int index) {
	int          total = 0;
	const Place& p     = Places(total)[index];
	chosen             = Tile_coord(p.tx, p.ty, p.tz);
	done           = true;
}

void TestPlaces_gump::set_time(int hour, int minute) {
	Game_clock* clock   = gwin->get_clock();
	const int   now     = clock->get_hour() * 60 + clock->get_minute();
	const int   advance = (hour * 60 + minute - now + 24 * 60) % (24 * 60);
	if (advance) {
		clock->increment(advance);
	}
	gwin->set_all_dirty();
	gwin->paint();
	gwin->update_clock();
	paint();
}

/*
 *  Weather, started as the game does (for a couple of game hours), or
 *  stopped.
 */

void TestPlaces_gump::set_weather(int kind) {
	Effects_manager* eman = gwin->get_effects();
	eman->remove_weather_effects();
	Climate::get().quiet  = kind >= 0;    // (Auto: as the seasons have it.)
	if (kind < 0) {
		status = Climate::active() ? "Weather: as the seasons have it" : "Weather: as the game has it";
		gwin->set_all_dirty();
		gwin->paint();
		paint();
		return;
	}
	constexpr int minutes = 120;
	switch (kind) {
	case 1:    // (Gentle: no thunder.  The game itself only has storms.)
		eman->add_effect(std::make_unique<Storm_effect>(minutes, 0, nullptr, false));
		break;
	case 2:
		eman->add_effect(std::make_unique<Storm_effect>(minutes, 0));
		eman->add_effect(std::make_unique<Lightning_effect>(minutes, 0));
		break;
	case 3:
	case 4:    // (A blizzard: the snow on a gale.)
		eman->add_effect(std::make_unique<Snowstorm_effect>(minutes, 0, nullptr, kind == 4));
		break;
	case 5:
		eman->add_effect(std::make_unique<Fog_effect>(minutes, 0));
		break;
	default:
		break;
	}
	static const char* const names[] = {"Clear", "Rain", "Storm", "Snow", "Blizzard", "Fog"};
	status                           = std::string("Weather: ") + names[kind];
	gwin->set_all_dirty();
	gwin->paint();
	paint();
}

/*
 *  Go to the middle of a season (the clock's day; the time of day stays).
 */

void TestPlaces_gump::set_season(int season) {
	Game_clock* clock = gwin->get_clock();
	clock->set_day(Climate::day_for(clock->get_day(), Climate::Season(season), Climate::season_days / 2));
	status = "Date: " + Climate::date_text(clock->get_day());
	gwin->set_all_dirty();
	gwin->paint();
	gwin->update_clock();
	paint();
}

/*
 *  The moons held as on a day of their month (1-28), or as the days go (-1).
 */

void TestPlaces_gump::set_moons(int day) {
	Light_frame&      f     = Light_frame::get();
	const Game_clock* clock = gwin->get_clock();
	f.lunar_day_held        = day;
	Climate::moons_for(clock->get_total_minutes(), f.moon_phase, f.lunar_day_held);
	const int dom = day > 0 ? day : Climate::lunar_day(clock->get_day());
	status        = std::string("Moons: Trammel ") + Climate::phase_name(Climate::moon_phase(0, dom)) + ", Felucca "
			 + Climate::phase_name(Climate::moon_phase(1, dom)) + (day > 0 ? " (held)" : "");
	gwin->set_all_dirty();
	gwin->paint();
	paint();
}

/*
 *  The ground at once (it gets wet in the rain and snow settles over some
 *  minutes otherwise).  Icy: a light snow, the puddles frozen over.
 */

/*
 *  The hills (terrain.h): how much the land rolls (for this run; the
 *  lighting options keep it), or the view of how it lies, on or off.
 */
void TestPlaces_gump::set_terrain(int level) {
	Light_frame& f = Light_frame::get();
	if (level == 5) {    // (Drawn raised too, or only lit so.)
		Terrain::get().set_raise(!Terrain::get().raise_wanted());
		status = Terrain::get().raise_wanted() ? "Hills: drawn raised" : "Hills: only lit (not raised)";
	} else if (level == 4) {
		constexpr int contours = 16;    // (lighting.frag: VIEW_TERRAIN.)
		f.view                 = f.view == contours ? 0 : contours;
		status                 = f.view == contours ? "Hills: contours shown" : "Hills: contours hidden";
	} else {
		static const char* const names[] = {"off", "subtle", "normal", "bold"};
		f.terrain_level                  = level;
		status                           = std::string("Hills: ") + names[level];
	}
	gwin->set_all_dirty();
	gwin->paint();
	paint();
}

void TestPlaces_gump::set_ground(int kind) {
	Light_frame& f = Light_frame::get();
	f.wetness      = kind == 1 ? 0.95f : 0.0f;
	f.snow_cover   = kind == 2 ? 1.0f : kind == 3 ? 0.4f : 0.0f;
	f.ice          = kind == 3 ? 1.0f : 0.0f;
	f.ground_held  = kind != 0;    // (As chosen, not drying or melting; dry: as the weather has it.)
	f.fx_wetness    = 0;
	f.fx_snow_cover = 0;
	static const char* const names[] = {"dry", "wet", "snowy", "icy"};
	status                           = std::string("Ground: ") + names[kind];
	gwin->set_all_dirty();
	gwin->paint();
	paint();
}

/*
 *  Clouds' shadows: as the weather has them, none, a few or many (kept in
 *  the settings).
 */

void TestPlaces_gump::set_clouds(int mode) {
	Light_frame& f = Light_frame::get();
	f.cloud_mode   = mode;
	f.save_settings(config);
	config->write_back();
	static const char* const names[] = {"as the weather has them", "none", "a few", "many"};
	status                           = std::string("Clouds: ") + names[mode];
	gwin->set_all_dirty();
	gwin->paint();
	paint();
}

/*
 *  Copy where the Avatar is, and the time, to the clipboard, as a line for
 *  the dev script (so it can be given back to whoever's debugging).
 */

void TestPlaces_gump::copy_position() {
	const Actor* av = gwin->get_main_actor();
	if (!av) {
		return;
	}
	const Tile_coord  t     = av->get_tile();
	const Game_clock* clock = gwin->get_clock();
	char              line[96];
	std::snprintf(line, sizeof(line), "tp %d %d %d; time %d %d", t.tx, t.ty, t.tz, clock->get_hour(), clock->get_minute());
	if (SDL_SetClipboardText(line)) {
		status = std::string("Copied: ") + line;
	} else {
		status = std::string("(Couldn't copy) ") + line;
	}
	std::cout << "[test] " << line << std::endl;
	paint();
}

void TestPlaces_gump::toggle_clock(int state) {
	gwin->set_clock_shown(state != 0);
}

Gump_button* TestPlaces_gump::on_button(int mx, int my) {
	for (auto* list : {&common, &places[page]}) {
		for (auto& btn : *list) {
			if (auto* found = btn ? btn->on_button(mx, my) : nullptr) {
				return found;
			}
		}
	}
	return Modal_gump::on_button(mx, my);
}

void TestPlaces_gump::paint() {
	Modal_gump::paint();
	for (auto* list : {&common, &places[page]}) {
		for (auto& btn : *list) {
			if (btn) {
				btn->paint();
			}
		}
	}
	Image_window8* iwin = gwin->get_win();
	// Which page is showing, under its button.
	const int mark_x = page == 0 ? left + 30 : left + 64 + 40;
	font->paint_text(iwin->get_ib8(), "^", x + mark_x - font->get_text_width("^") / 2, y + yForRow(0) + 11);
	const int ty = yForRow(rows + 1) + 8;
	font->paint_text(iwin->get_ib8(), "Time:", x + left, y + ty + 1);
	font->paint_text(iwin->get_ib8(), "Weather:", x + left, y + ty + 16);
	font->paint_text(iwin->get_ib8(), "Ground:", x + left, y + ty + 31);
	font->paint_text(iwin->get_ib8(), "Clouds:", x + left, y + ty + 46);
	font->paint_text(iwin->get_ib8(), "Season:", x + left, y + ty + 61);
	font->paint_text(iwin->get_ib8(), "Moons:", x + left, y + ty + 76);
	font->paint_text(iwin->get_ib8(), "Hills:", x + left, y + ty + 91);
	if (!status.empty()) {
		font->paint_text(iwin->get_ib8(), status.c_str(), x + left, y + ty + 126);
	}
	gwin->set_painted();
}
