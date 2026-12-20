/*
 *  devscript.cc - Scripted actions for development and testing.
 *
 *  Copyright (C) 2026  Britannia Relit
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

#include "devscript.h"

#include "actors.h"
#include "barge.h"
#include "cheat.h"
#include "chunks.h"
#include "climate.h"
#include "combat_opts.h"
#include "tactical.h"
#include "terrain.h"
#include "respawn.h"
#include "Gump_manager.h"
#include "egg.h"
#include "effects.h"
#include "gamemap.h"
#include "gamerend.h"
#include "objiter.h"
#include "ordinfo.h"
#include "ready.h"
#include "ibuf8.h"
#include "iregobjs.h"
#include "items.h"
#include "shapeid.h"
#include "shapeinf.h"
#include "spellbook.h"
#include "vgafile.h"
#include "gameclk.h"
#include "palette.h"
#include "treelayer.h"
#include "gamewin.h"
#include "monsters.h"
#include "mouse.h"
#include "npctime.h"
#include "ucmachine.h"
#include "party.h"
#include "schedule.h"
#include "sleeplapse.h"
#include "lightrender.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <map>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

void Dev_print_birds();    // (gamerend.cc)
void Dev_fish_jump();      // (gamerend.cc)
void Dev_frog_leap(int tx, int ty);    // (gamerend.cc)
void Dev_frog_spots(int tx, int ty, int r);    // (gamerend.cc)

namespace {
	// The moons' phases, where they are and the light they give, to the log.
	void print_moons(const Game_clock* clock) {
		const Light_frame& f   = Light_frame::get();
		const int          dom = f.lunar_day_held > 0 ? f.lunar_day_held : Climate::lunar_day(clock->get_day());
		std::cout << "[dev] moons day " << dom << " of " << Climate::lunar_days << (f.lunar_day_held > 0 ? " (held)" : "");
		for (int i = 0; i < 2; i++) {
			float       dir[3];
			float       elev;
			float       rgb[3];
			const float lit = f.moon_direction(i, dir, elev);
			f.moon_light(i, rgb);
			std::cout << (i == 0 ? "; Trammel " : "; Felucca ") << Climate::phase_name(Climate::moon_phase(i, dom)) << " phase "
					  << f.moon_phase[i] << " lit " << lit << " elevation " << elev << " towards " << dir[0] << "," << dir[1]
					  << " light " << 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
		}
		const Light_frame::Key_lights keys = f.key_lights();
		std::cout << "; night " << keys.night << (f.on(Light_frame::Fx_moons) ? "" : " (moons off)") << std::endl;
	}

	std::deque<std::string> commands;
	bool                    loaded = false;
	Uint64                  resume = 0;    // Don't run before this tick.
	// 'steer': walk the Avatar as holding the right mouse button at a spot
	// (window pixels of the game area) does, until 'steer off'.
	int  track_frames = 0;
	bool steering = false;
	int  steer_x  = 0;
	int  steer_y  = 0;
	int  steer_speed = 0;
	// A file commands can be dropped into while the game runs
	// (EXULT_DEV_INBOX): read and emptied a few times a second.
	std::string inbox;
	Uint64      inbox_checked = 0;

	void parse(const std::string& text) {
		std::istringstream in(text);
		std::string        cmd;
		while (std::getline(in, cmd, ';')) {
			const auto start = cmd.find_first_not_of(" \t\n");
			const auto end   = cmd.find_last_not_of(" \t\n");
			if (start != std::string::npos) {
				commands.push_back(cmd.substr(start, end - start + 1));
			}
		}
	}

	void load() {
		loaded = true;
		if (const char* box = SDL_getenv("EXULT_DEV_INBOX")) {
			inbox = box;
		}
		const char* text = SDL_getenv("EXULT_DEV_SCRIPT");
		if (text) {
			parse(text);
		}
	}

	void check_inbox() {
		if (inbox.empty() || SDL_GetTicks() < inbox_checked + 250) {
			return;
		}
		inbox_checked = SDL_GetTicks();
		std::ifstream f(inbox);
		if (!f) {
			return;
		}
		std::stringstream ss;
		ss << f.rdbuf();
		f.close();
		const std::string text = ss.str();
		if (text.find_first_not_of(" \t\n") != std::string::npos) {
			std::ofstream(inbox, std::ios::trunc).close();
			std::string t = text;
			std::replace(t.begin(), t.end(), '\n', ';');
			parse(t);
		}
	}

	void push_click(float x, float y) {
		SDL_Event ev{};
		ev.type          = SDL_EVENT_MOUSE_BUTTON_DOWN;
		ev.button.button = SDL_BUTTON_LEFT;
		ev.button.down   = true;
		ev.button.clicks = 1;
		ev.button.x      = x;
		ev.button.y      = y;
		SDL_PushEvent(&ev);
		ev.type        = SDL_EVENT_MOUSE_BUTTON_UP;
		ev.button.down = false;
		SDL_PushEvent(&ev);
	}

	void push_key(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE) {
		SDL_Event ev{};
		ev.type     = SDL_EVENT_KEY_DOWN;
		ev.key.key  = key;
		ev.key.mod  = mod;
		ev.key.down = true;
		SDL_PushEvent(&ev);
		ev.type     = SDL_EVENT_KEY_UP;
		ev.key.down = false;
		SDL_PushEvent(&ev);
	}

	// Run one command; returns how long to wait before the next (ms).
	Uint64 run(const std::string& line) {
		Game_window*       gwin = Game_window::get_instance();
		std::istringstream in(line);
		std::string        cmd;
		in >> cmd;
		std::cout << "[dev] " << line << std::endl;
		if (cmd == "wait") {
			Uint64 ms = 0;
			in >> ms;
			return ms;
		} else if (cmd == "click") {
			int count = 1;
			in >> count;
			if (count > 1) {
				commands.push_front("click " + std::to_string(count - 1));
			}
			int w;
			int h;
			SDL_GetWindowSize(SDL_GetMouseFocus() ? SDL_GetMouseFocus() : SDL_GetKeyboardFocus(), &w, &h);
			push_click(w / 2.0f, h / 2.0f);
			return 600;    // Slow enough not to be a double-click.
		} else if (cmd == "quality") {    // quality <0-2>: low, medium, high (not saved).
			int q = 2;
			in >> q;
			Light_frame::quality_effects(q, Light_frame::get().effect_on);
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "fx") {    // fx <name> on|off: one of the lighting's effects (names as in the config).
			std::string name;
			std::string state;
			in >> name >> state;
			Light_frame& f = Light_frame::get();
			for (int i = 0; i < Light_frame::Fx_count; i++) {
				if (name == Light_frame::effect_keys[i]) {
					f.effect_on[i] = state != "off";
				}
			}
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "track") {    // track <n>: log the camera and Avatar for n presented frames.
			in >> track_frames;
			return 0;
		} else if (cmd == "steer") {    // steer <x> <y> [slow|medium|fast] | steer off
			std::string a;
			in >> a;
			if (a == "off") {
				steering = false;
				gwin->stop_actor();
				return 0;
			}
			std::string pace = "fast";
			steer_x          = std::atoi(a.c_str());
			in >> steer_y >> pace;
			const int factor = pace == "slow" ? 100 : pace == "medium" ? 200 : 400;
			steer_speed      = 200 * gwin->get_std_delay() / factor;    // (As the mouse: mouse.cc.)
			steering         = true;
			return 0;
		} else if (cmd == "resize") {    // Resize the window to exercise responsive overlays.
			int width = 1024, height = 768;
			in >> width >> height;
			SDL_SetWindowSize(gwin->get_win()->get_screen_window(), std::clamp(width, 640, 3840), std::clamp(height, 480, 2160));
			return 600;
		} else if (cmd == "mouseat") {    // mouseat <x> <y>: move the mouse there (window pixels).
			float x = 0;
			float y = 0;
			in >> x >> y;
			SDL_Event ev{};
			ev.type     = SDL_EVENT_MOUSE_MOTION;
			ev.motion.x = x;
			ev.motion.y = y;
			SDL_PushEvent(&ev);
			return 300;
		} else if (cmd == "clickat") {    // clickat <x> <y>: click there (window pixels, like a screenshot).
			float x = 0;
			float y = 0;
			in >> x >> y;
			push_click(x, y);
			return 600;
		} else if (cmd == "dragat") {    // dragat <x0> <y0> <x1> <y1>: press there, move, let go (window pixels).
			float x0 = 0;
			float y0 = 0;
			float x1 = 0;
			float y1 = 0;
			in >> x0 >> y0 >> x1 >> y1;
			SDL_Event ev{};
			ev.type          = SDL_EVENT_MOUSE_BUTTON_DOWN;
			ev.button.button = SDL_BUTTON_LEFT;
			ev.button.down   = true;
			ev.button.clicks = 1;
			ev.button.x      = x0;
			ev.button.y      = y0;
			SDL_PushEvent(&ev);
			constexpr int steps = 12;
			for (int i = 1; i <= steps; i++) {
				SDL_Event mv{};
				mv.type         = SDL_EVENT_MOUSE_MOTION;
				mv.motion.state = SDL_BUTTON_LMASK;
				mv.motion.x     = x0 + (x1 - x0) * i / steps;
				mv.motion.y     = y0 + (y1 - y0) * i / steps;
				mv.motion.xrel  = (x1 - x0) / steps;
				mv.motion.yrel  = (y1 - y0) / steps;
				SDL_PushEvent(&mv);
			}
			ev.type        = SDL_EVENT_MOUSE_BUTTON_UP;
			ev.button.down = false;
			ev.button.x    = x1;
			ev.button.y    = y1;
			SDL_PushEvent(&ev);
			return 600;
		} else if (cmd == "talkto") {    // talkto [npc#]: talk to this NPC, or the nearest non-party person.
			Actor*       av = gwin->get_main_actor();
			Actor_vector nearby;
			av->find_nearby_actors(nearby, c_any_shapenum, 16);
			std::cout << "[dev] talkto: " << nearby.size() << " people near" << std::endl;
			Actor* best = nullptr;
			int    bd   = 1 << 30;
			for (Actor* a : nearby) {
				if (a != av && a->get_party_id() < 0 && !a->is_dead() && a->distance(av) < bd) {
					bd   = a->distance(av);
					best = a;
				}
			}
			int npc_num;
			if (in >> npc_num) best = gwin->get_npc(npc_num);
			if (best) {
				int x;
				int y;
				gwin->get_shape_location(best, x, y);
				int sx;
				int sy;
				gwin->get_win()->game_to_screen(x - 4, y - 10, false, sx, sy);
				std::cout << "[dev] talkto " << best->get_name() << " at " << sx << "," << sy << std::endl;
				push_click(float(sx), float(sy));
				push_click(float(sx), float(sy));
			}
			return 600;
		} else if (cmd == "speedat") {    // speedat <dx> <dy>: the walking speed with the mouse that far (game px) from the Avatar.
			int dx = 0;
			int dy = 0;
			in >> dx >> dy;
			int ax;
			int ay;
			gwin->get_main_actor_screen(ax, ay);
			int mx = ax + dx;
			int my = ay + dy;
			Mouse::mouse()->move(mx, my);
			Mouse::mouse()->set_speed_cursor();
			std::cout << "[dev]   mouse " << dx << "," << dy << " from the Avatar: speed " << Mouse::mouse()->avatar_speed << " ms a step"
					  << std::endl;
			return 0;
		} else if (cmd == "keydown" || cmd == "keyup") {    // keydown/keyup <name>: hold a key down, let it go.
			std::string name;
			in >> name;
			SDL_Event ev{};
			ev.type     = cmd == "keydown" ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
			ev.key.key  = SDL_GetKeyFromName(name.c_str());
			ev.key.down = cmd == "keydown";
			SDL_PushEvent(&ev);
			return 0;
		} else if (cmd == "key") {
			// Name, with any of Shift-, Ctrl-, Alt- in front.
			std::string name;
			in >> name;
			SDL_Keymod mod = SDL_KMOD_NONE;
			for (const auto& [prefix, bit] : {std::pair<std::string, SDL_Keymod>{"Shift-", SDL_KMOD_LSHIFT},
											  {"Ctrl-", SDL_KMOD_LCTRL},
											  {"Alt-", SDL_KMOD_LALT}}) {
				if (name.rfind(prefix, 0) == 0) {
					mod |= bit;
					name = name.substr(prefix.size());
				}
			}
			push_key(SDL_GetKeyFromName(name.c_str()), mod);
			return 300;
		} else if (cmd == "tp") {
			int x = 0;
			int y = 0;
			int z = 0;
			in >> x >> y >> z;
			gwin->teleport_party(Tile_coord(x, y, z), true);
			return 300;
		} else if (cmd == "time") {
			int hour   = 0;
			int minute = 0;
			in >> hour >> minute;
			Game_clock* clock   = gwin->get_clock();
			const int   now     = clock->get_hour() * 60 + clock->get_minute();
			const int   target  = hour * 60 + minute;
			const int   advance = (target - now + 24 * 60) % (24 * 60);
			if (advance) {
				clock->increment(advance);
			}
			gwin->set_all_dirty();
			return 100;
		} else if (cmd == "light") {
			std::string state;
			in >> state;
			if ((state == "on") != gwin->is_hd_lighting_on()) {
				gwin->toggle_hd_lighting();
			}
			return 100;
		} else if (cmd == "shot") {
			std::string path;
			in >> path;
			// (Without the mouse cursor: it sat wherever the real pointer
			// happened to be over the window.)
			Mouse::mouse()->hide();
			gwin->paint();
			SDL_IOStream* dst = SDL_IOFromFile(path.c_str(), "wb");
			if (!dst || !gwin->get_win()->screenshot(dst, false)) {
				std::cerr << "[dev] screenshot to '" << path << "' failed" << std::endl;
			}
			Mouse::mouse()->show();
			return 50;
		} else if (cmd == "frameshot") {    // frameshot <path>: the frame as it's shown now (nothing repainted).
			std::string path;
			in >> path;
			if (SDL_IOStream* dst = SDL_IOFromFile(path.c_str(), "wb")) {
				gwin->get_win()->screenshot(dst, false);
			}
			std::cout << "[frame] " << path << " t " << SDL_GetTicks() << " cam " << gwin->painted_cam_x << " " << gwin->painted_cam_y << " av "
					  << gwin->painted_av_x << " " << gwin->painted_av_y << std::endl;
			return 0;
		} else if (cmd == "rawcheck") {    // rawcheck <path>: the 8-bit image as painted bit by bit, then painted whole (<path>.full.png).
			std::string path;
			in >> path;
			// (And where the two differ: what's painted over the first such
			// pixel in each, in order.)
			Image_buffer8* ib   = gwin->get_win()->get_ib8();
			auto           grab = [&]() {
                const int                  w = ib->get_width();
                const int                  h = ib->get_height();
                std::vector<unsigned char> out(size_t(w) * h);
                for (int y = 0; y < h; y++) {
                    std::memcpy(&out[size_t(y) * w], ib->get_bits() + size_t(y) * ib->get_line_width(), w);
                }
                return out;
			};
			std::vector<Game_object*> log_bits;
			std::vector<Game_object*> log_whole;
			Game_render::paint_log = &log_bits;
			gwin->paint_dirty();
			Game_render::paint_log = nullptr;
			const std::vector<unsigned char> bits = grab();
			if (SDL_IOStream* dst = SDL_IOFromFile(path.c_str(), "wb")) {
				gwin->get_win()->raw_screenshot(dst);
			}
			Game_render::paint_log = &log_whole;
			gwin->paint();
			Game_render::paint_log = nullptr;
			const std::vector<unsigned char> whole = grab();
			if (SDL_IOStream* dst = SDL_IOFromFile((path + ".full.png").c_str(), "wb")) {
				gwin->get_win()->raw_screenshot(dst);
			}
			std::cout << "[frame] " << path << " cam " << gwin->get_view_px() << " " << gwin->get_view_py() << std::endl;
			const int w     = ib->get_width();
			int       count = 0;
			int       fx    = -1;
			int       fy    = -1;
			for (size_t i = 0; i < bits.size(); i++) {
				if (bits[i] != whole[i]) {
					if (!count++) {
						fx = int(i % w);
						fy = int(i / w);
					}
				}
			}
			if (count) {
				// (Rows of the image start 'ty' above the view's.)
				int cx;
				int cy;
				int cw;
				int ch;
				ib->get_clip(cx, cy, cw, ch);
				std::cout << "[dev] rawcheck: " << count << " pixels differ, the first at " << fx << "," << fy << " (clip " << cx
						  << "," << cy << " " << cw << "x" << ch << ")" << std::endl;
				for (int pass = 0; pass < 2; pass++) {
					std::cout << "  " << (pass ? "whole:" : "bit by bit:");
					for (Game_object* o : pass ? log_whole : log_bits) {
						TileRect r = gwin->get_shape_rect(o);
						r.enlarge(24);    // (Rows of the image may start above the view's.)
						if (r.has_point(fx + cx, fy + cy)) {
							const Tile_coord t = o->get_tile();
							std::cout << " " << o->get_shapenum() << ":" << o->get_framenum() << (o->as_actor() ? "p" : "") << "@"
									  << t.tx << "," << t.ty << "," << t.tz << "[" << r.x + 24 << "," << r.y + 24 << " " << r.w - 48
									  << "x" << r.h - 48 << "]";
						}
					}
					std::cout << std::endl;
				}
			}
			return 0;
		} else if (cmd == "rawshot") {    // rawshot <path>: the 8-bit image as painted, margin and all.
			std::string path;
			in >> path;
			gwin->paint_dirty();
			if (SDL_IOStream* dst = SDL_IOFromFile(path.c_str(), "wb")) {
				gwin->get_win()->raw_screenshot(dst);
			}
			std::cout << "[frame] " << path << " cam " << gwin->get_view_px() << " " << gwin->get_view_py() << std::endl;
			return 0;
		} else if (cmd == "liveshot") {
			// The frame as painted bit by bit (scrolling, people walking), then
			// the same moment painted whole, to <path>.full.png: any
			// difference is something painting bit by bit missed.
			std::string path;
			in >> path;
			gwin->paint_dirty();
			if (SDL_IOStream* dst = SDL_IOFromFile(path.c_str(), "wb")) {
				gwin->get_win()->screenshot(dst, false);
			}
			gwin->paint();
			if (SDL_IOStream* dst = SDL_IOFromFile((path + ".full.png").c_str(), "wb")) {
				gwin->get_win()->screenshot(dst, false);
			}
			return 0;
		} else if (cmd == "effect") {
			// Play an effect sprite near the Avatar (looping, harmless).
			int sprite = 1;
			int dx     = 0;
			int dy     = 0;
			int reps   = 40;
			in >> sprite >> dx >> dy >> reps;
			Tile_coord t = gwin->get_main_actor()->get_tile();
			t.tx += dx;
			t.ty += dy;
			gwin->get_effects()->add_effect(std::make_unique<Sprites_effect>(sprite, t, 0, 0, 0, 0, reps));
			return 50;
		} else if (cmd == "flash") {
			// Screenshot a lightning flash (they're too brief to catch).
			std::string path;
			in >> path;
			gwin->get_pal()->set(PALETTE_LIGHTNING);
			gwin->paint();
			if (SDL_IOStream* dst = SDL_IOFromFile(path.c_str(), "wb")) {
				gwin->get_win()->screenshot(dst, false);
			}
			gwin->get_clock()->set_palette();
			return 50;
		} else if (cmd == "weather") {
			// Start weather as the game does: rain (gentle), storm, snow, fog
			// or lightning, lasting some game minutes.
			std::string kind;
			int         minutes = 60;
			in >> kind >> minutes;
			Effects_manager* eman = gwin->get_effects();
			if (kind == "rain") {
				eman->add_effect(std::make_unique<Storm_effect>(minutes, 0, nullptr, false));
			} else if (kind == "storm") {
				eman->add_effect(std::make_unique<Storm_effect>(minutes, 0));
			} else if (kind == "snow") {
				eman->add_effect(std::make_unique<Snowstorm_effect>(minutes, 0));
			} else if (kind == "blizzard") {    // (Snow on a gale: the lighting's.)
				eman->add_effect(std::make_unique<Snowstorm_effect>(minutes, 0, nullptr, true));
			} else if (kind == "fog") {
				eman->add_effect(std::make_unique<Fog_effect>(minutes, 0));
			} else if (kind == "lightning") {
				eman->add_effect(std::make_unique<Lightning_effect>(minutes, 0));
			} else if (kind == "clear") {    // (The seasons' weather too, as the test window's Clear.)
				eman->remove_weather_effects();
				Climate::get().quiet = true;
			} else if (kind == "auto") {    // As the seasons have it.
				eman->remove_weather_effects();
				Climate::get().quiet = false;
			}
			return 100;
		} else if (cmd == "report") {    // report: the weather as the lighting has it, to the log.
			const Light_frame& f         = Light_frame::get();
			int                lightning = 0;
			gwin->get_effects()->for_each_effect([&](const Special_effect& effect) {
				lightning += dynamic_cast<const Lightning_effect*>(&effect) != nullptr;
			});
			std::cout << "[dev] report rain " << f.rain << " snow " << f.snow << " fog " << f.fog << " overcast " << f.overcast
					  << " clouds " << f.clouds << " wetness " << f.wetness << " snow_cover " << f.snow_cover << " gale " << f.gale
					  << " ice " << f.ice << " inside "
					  << gwin->is_main_actor_inside() << " lightning " << lightning << " windows " << f.lit_windows << " smokes "
					  << f.smokes.size() << " (first " << (f.smokes.empty() ? 0.0f : f.smokes[0].amount) << ") breaths "
					  << f.breaths.size() << " at " << gwin->get_main_actor()->get_tile().tx
					  << " " << gwin->get_main_actor()->get_tile().ty << std::endl;
			print_moons(gwin->get_clock());
			return 1;
		} else if (cmd == "seasons") {    // seasons <0|1>: Britannia's own weather off or on (not saved).
			int on = 1;
			in >> on;
			Light_frame::get().seasons = on != 0;
			return 1;
		} else if (cmd == "date") {    // date <spring|summer|autumn|winter> <day>: go to that day (the time stays).
			std::string season;
			int         in_season = 1;
			in >> season >> in_season;
			static const char* const names[] = {"spring", "summer", "autumn", "winter"};
			for (int i = 0; i < 4; i++) {
				if (season == names[i]) {
					Game_clock* clock = gwin->get_clock();
					clock->set_day(Climate::day_for(clock->get_day(), Climate::Season(i), in_season));
					std::cout << "[dev] date " << Climate::date_text(clock->get_day()) << " (day " << clock->get_day() << ")"
							  << std::endl;
				}
			}
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "climate") {
			// climate: the seasons' weather where the Avatar is, now.
			// climate stats <tx> <ty>: how often each kind comes there over a
			// year, season by season (hourly; ground at noon).
			std::string what;
			in >> what;
			if (what == "stats") {
				int tx    = 0;
				int ty    = 0;
				int years = 1;
				in >> tx >> ty >> years;
				years = std::max(years, 1);
				for (int season = 0; season < 4; season++) {
					int   hours = 0, fair = 0, cloudy = 0, grey = 0, rain = 0, snow = 0, fog = 0, storm = 0, white = 0, days = 0;
					int   gale = 0, blizzard = 0, icy = 0;
					float temp = 0;
					for (int year = 0; year < years; year++)
					for (int day = Climate::day_for(Climate::year_days, Climate::Season(season), 1) + year * Climate::year_days,
							 last = day + Climate::season_days;
						 day < last; day++) {
						for (int hour = 0; hour < 24; hour++) {
							const Climate::Sky sky = Climate::sample(tx, ty, (day * 24 + hour) * 60.0 + 30);
							hours++;
							temp += sky.temp;
							fair += sky.cloud < 0.3f;
							cloudy += sky.cloud >= 0.3f && sky.cloud < 0.7f;
							grey += sky.cloud >= 0.7f;
							rain += sky.rain > 0.1f;
							snow += sky.snow > 0.1f;
							fog += sky.fog > 0.3f;
							storm += sky.storm > 0.5f;
							gale += sky.gale > 0.5f;
							blizzard += sky.blizzard() > 0.3f;
						}
						days++;
						const Climate::Ground g = Climate::ground_at(tx, ty, (day * 24 + 12) * 60.0);
						white += g.snow > 0.5f;
						icy += g.ice > 0.3f;
					}
					auto pc = [&](int n) {
						return int(100.0f * float(n) / float(hours) + 0.5f);
					};
					std::cout << "[dev] climate " << tx << " " << ty << " " << Climate::season_name(Climate::Season(season))
							  << ": fair " << pc(fair) << "% cloudy " << pc(cloudy) << "% grey " << pc(grey) << "% rain " << pc(rain)
							  << "% snow " << pc(snow) << "% fog " << pc(fog) << "% storm " << pc(storm) << "% gale " << pc(gale)
							  << "% blizzard " << pc(blizzard) << "% temp " << int(temp / float(hours)) << " white days " << white
							  << "/" << days << " icy days " << icy << "/" << days << std::endl;
				}
				return 1;
			}
			if (what == "next") {    // climate next <clear|cloudy|rain|storm|snow|blizzard|fog>: on to when it's that here.
				std::string      kind;
				in >> kind;
				const Tile_coord at    = gwin->get_main_actor()->get_tile();
				Game_clock*      clock = gwin->get_clock();
				const long       now   = long(clock->get_total_minutes());
				for (long h = now / 60 + 1; h < now / 60 + 24 * 2 * Climate::year_days; h++) {
					const Climate::Sky sky = Climate::sample(at.tx, at.ty, h * 60.0 + 30);
					const bool         hit = kind == "clear"    ? sky.cloud < 0.15f
											 : kind == "cloudy" ? sky.cloud > 0.5f && sky.rain + sky.snow < 0.05f && sky.fog < 0.2f
											 : kind == "rain"   ? sky.rain > 0.3f && sky.storm < 0.1f
											 : kind == "storm"  ? sky.storm > 0.6f
											 : kind == "snow"   ? sky.snow > 0.5f
											 : kind == "blizzard" ? sky.blizzard() > 0.5f
											 : kind == "fog"    ? sky.fog > 0.7f
																: false;
					if (hit) {
						clock->increment(int(h * 60 + 30 - now));
						std::cout << "[dev] climate next " << kind << ": " << Climate::date_text(clock->get_day()) << " "
								  << clock->get_hour() << ":" << clock->get_minute() << std::endl;
						break;
					}
				}
				gwin->set_all_dirty();
				return 100;
			}
			const Tile_coord   at  = gwin->get_main_actor()->get_tile();
			const Game_clock*  clk = gwin->get_clock();
			const Climate::Sky sky = Climate::sample(at.tx, at.ty, clk->get_total_minutes());
			const Climate::Ground g = Climate::ground_at(at.tx, at.ty, clk->get_total_minutes());
			std::cout << "[dev] climate " << Climate::date_text(clk->get_day()) << " " << clk->get_hour() << ":" << clk->get_minute()
					  << " cloud " << sky.cloud << " rain " << sky.rain << " snow " << sky.snow << " fog " << sky.fog << " storm "
					  << sky.storm << " gale " << sky.gale << " temp " << sky.temp << " ground wet " << g.wet << " snow " << g.snow
					  << " ice " << g.ice
					  << " active " << Climate::active() << std::endl;
			float        dir[3];
			float        elev;
			const float  daylight = Light_frame::get().sun_direction(dir, elev);
			std::cout << "[dev] sun day_length " << Light_frame::get().day_length << " hour " << Light_frame::get().hour
					  << " elevation " << elev << " daylight " << daylight << std::endl;
			return 1;
		} else if (cmd == "respawn") {    // respawn original|1|3|7|never|report: remembered defeats (respawn.h).
			std::string mode;
			in >> mode;
			if (mode == "original") {
				Respawn::settings().cooldown_days = 0;
			} else if (mode == "never") {
				Respawn::settings().cooldown_days = -1;
			} else if (!mode.empty() && mode != "report") {
				Respawn::settings().cooldown_days = std::clamp(std::atoi(mode.c_str()), 1, 365);
			}
			Respawn::report(std::cout);
			return 0;
		} else if (cmd == "eggs") {    // eggs [radius] | eggs all [max]: monster eggs and their records.
			std::string first;
			in >> first;
			const bool       all    = first == "all";
			int              radius = all ? 0 : (first.empty() ? 20 : std::atoi(first.c_str()));
			int              max    = 30;
			if (all) {
				in >> max;
			}
			Game_map*        map = gwin->get_map();
			const Tile_coord av  = gwin->get_main_actor()->get_tile();
			struct Found_egg {
				Egg_object* egg;
				int         dist;
			};
			std::vector<Found_egg> found;
			const int cy0 = all ? 0 : std::max(0, (av.ty - radius) / c_tiles_per_chunk);
			const int cy1 = all ? c_num_chunks - 1 : std::min(c_num_chunks - 1, (av.ty + radius) / c_tiles_per_chunk);
			const int cx0 = all ? 0 : std::max(0, (av.tx - radius) / c_tiles_per_chunk);
			const int cx1 = all ? c_num_chunks - 1 : std::min(c_num_chunks - 1, (av.tx + radius) / c_tiles_per_chunk);
			for (int cy = cy0; cy <= cy1; cy++) {
				for (int cx = cx0; cx <= cx1; cx++) {
					if (all) {
						map->ensure_chunk_read(cx, cy);
					}
					Object_iterator next(map->get_chunk(cx, cy)->get_objects());
					Game_object*    obj;
					while ((obj = next.get_next()) != nullptr) {
						Egg_object* egg = obj->as_egg();
						if (egg && egg->get_type() == Egg_object::monster && egg->get_monster_shape() >= 0
							&& (all || obj->get_tile().distance(av) <= radius)) {
							found.push_back({egg, obj->get_tile().distance(av)});
						}
					}
				}
			}
			std::sort(found.begin(), found.end(), [](const Found_egg& a, const Found_egg& b) {
				return a.dist < b.dist;
			});
			static const char* const criteria[] = {"cached_in",      "party_near",     "avatar_near",  "avatar_far",
												   "avatar_footpad", "party_footpad", "something_on", "external"};
			std::cout << "[dev]   " << found.size() << " monster eggs" << std::endl;
			for (size_t i = 0; i < found.size() && int(i) < max; i++) {
				Egg_object*       egg   = found[i].egg;
				const Tile_coord  t     = egg->get_tile();
				const int         shape = egg->get_monster_shape();
				const char*       name  = get_item_name(shape);
				const Respawn::Key key{map->get_num(), t.tx, t.ty, t.tz, shape};
				std::cout << "[dev]   egg " << t.tx << " " << t.ty << " " << t.tz << " dist " << found[i].dist << " shape " << shape
						  << " '" << (name ? name : "") << "' x" << egg->get_monster_count() << " prob " << egg->get_probability()
						  << " " << criteria[egg->get_criteria() & 7] << (egg->is_once() ? " once" : "")
						  << (egg->is_hatched() ? " hatched" : "") << (egg->is_auto_reset() ? " auto_reset" : "")
						  << (egg->is_nocturnal() ? " nocturnal" : "") << (Respawn::is_permanent(shape) ? " PERMANENT" : "")
						  << " -> " << (egg->is_once() ? "untracked" : Respawn::describe(key)) << std::endl;
			}
			return 0;
		} else if (cmd == "slay") {    // slay [radius] [max] [shape]: kill the live monsters near the Avatar (not the party).
			int radius = 20;
			int max    = 99;
			int shape  = -1;
			in >> radius >> max >> shape;
			const Tile_coord            av = gwin->get_main_actor()->get_tile();
			std::vector<Game_object_shared> victims;
			for (Monster_actor* m = Monster_actor::get_first_in_world(); m; m = m->get_next_in_world()) {
				if (!m->is_dead() && !m->is_in_party() && m->get_map() == gwin->get_map() && m->get_tile().distance(av) <= radius
					&& (shape < 0 || m->get_shape_real() == shape) && int(victims.size()) < max) {
					victims.push_back(m->shared_from_this());
				}
			}
			for (auto& victim : victims) {
				victim->as_actor()->die(gwin->get_main_actor());
			}
			std::cout << "[dev] slay: " << victims.size() << " slain" << std::endl;
			gwin->set_all_dirty();
			return 200;
		} else if (cmd == "tpe") {    // tpe <x> <y> [z]: teleport the party, letting eggs at the spot hatch.
			int x = 0;
			int y = 0;
			int z = 0;
			in >> x >> y >> z;
			gwin->teleport_party(Tile_coord(x, y, z), false);
			return 300;
		} else if (cmd == "hatch") {    // hatch <x> <y> [z] [must]: hatch the egg at that tile as a step would.
			Tile_coord  at(0, 0, 0);
			std::string must;
			in >> at.tx >> at.ty >> at.tz >> must;
			Game_map*       map = gwin->get_map();
			Object_iterator next(map->get_chunk(at.tx / c_tiles_per_chunk, at.ty / c_tiles_per_chunk)->get_objects());
			Game_object*    obj;
			int             hatched = 0;
			while ((obj = next.get_next()) != nullptr) {
				Egg_object* egg = obj->as_egg();
				if (egg && obj->get_tile() == at) {
					egg->hatch(gwin->get_main_actor(), must == "must");
					hatched++;
				}
			}
			std::cout << "[dev] hatch: " << hatched << " eggs at " << at.tx << " " << at.ty << " " << at.tz << std::endl;
			gwin->set_all_dirty();
			return 300;
		} else if (cmd == "walkto") {    // walkto <x> <y> [z]: the Avatar walks there (steps hatch eggs; a tp does not).
			Tile_coord dest(0, 0, 0);
			in >> dest.tx >> dest.ty >> dest.tz;
			Actor* av = gwin->get_main_actor();
			if (!av->walk_path_to_tile(dest, gwin->get_std_delay(), 0, 1)) {
				std::cout << "[dev] walkto: no path to " << dest.tx << " " << dest.ty << " " << dest.tz << std::endl;
			}
			return 100;
		} else if (cmd == "days") {    // days <n>: the calendar moves on n days (the time of day stays).
			int n = 1;
			in >> n;
			Game_clock* clock = gwin->get_clock();
			clock->set_day(clock->get_day() + n);
			std::cout << "[dev] days: now day " << clock->get_day() << " hour " << clock->get_hour() << std::endl;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "nap") {    // nap [dist]: the Avatar sleeps in the nearest bed or bedroll.
			int dist = 12;
			in >> dist;
			const bool ok = Sleep_lapse::nap_nearest(dist);
			std::cout << "[dev] nap: " << (ok ? "to bed" : "no bed near") << std::endl;
			return 100;
		} else if (cmd == "saveload") {    // saveload: save the game and load it again in place.
			gwin->write(true);
			gwin->read();
			std::cout << "[dev] saveload done" << std::endl;
			return 500;
		} else if (cmd == "combat") {    // combat on|off: the party's combat mode (as the C key).
			std::string state;
			in >> state;
			const bool want = state != "off";
			if (gwin->in_combat() != want) {
				gwin->toggle_combat();
			}
			return 100;
		} else if (cmd == "tactical") {    // tactical <action>: drive tactical combat mode (tactical.h).
			std::string action;
			in >> action;
			Actor* who = Tactical::selected() ? Tactical::selected() : gwin->get_main_actor();
			if (action == "on") {
				Combat::mode = Combat::tactical;
			} else if (action == "off") {
				Combat::resume();
				Tactical::reset();
				Combat::mode = Combat::original;
			} else if (action == "pause") {
				if (!gwin->in_combat()) {
					gwin->toggle_combat();
				}
				Combat::pause(true);
			} else if (action == "resume") {
				Combat::resume();
			} else if (action == "slow") {
				Tactical::toggle_slow();
			} else if (action == "select") {
				int npc = 0;
				in >> npc;
				Tactical::select(gwin->get_npc(npc));
			} else if (action == "next") {
				Tactical::select_next(1);
			} else if (action == "trigger") {    // tactical trigger <name>|all on|off
				std::string name, state;
				in >> name >> state;
				for (int i = 0; i < Tactical::trigger_count; i++) {
					if (name == "all" || name == Tactical::trigger_name(static_cast<Tactical::Trigger>(i))) {
						Tactical::settings().triggers[i] = state != "off";
					}
				}
			} else if (action == "order") {    // tactical order attack [npc#]|move x y z|hold|defend|retreat|clear
				std::string kind;
				in >> kind;
				if (kind == "attack") {
					int npc = -1;
					in >> npc;
					Game_object* target = npc >= 0 ? gwin->get_npc(npc) : nullptr;
					if (!target) {    // The nearest enemy.
						Actor_vector nearby;
						who->find_nearby_actors(nearby, c_any_shapenum, 24);
						int best = 1000;
						for (Actor* actor : nearby) {
							if (!actor->is_in_party() && actor != gwin->get_main_actor() && !actor->is_dead()
								&& actor->get_effective_alignment() != Actor::good && who->distance(actor) < best) {
								best   = who->distance(actor);
								target = actor;
							}
						}
					}
					Tactical::give_order(who, Combat_order::attack, target);
				} else if (kind == "move") {
					Tile_coord tile;
					in >> tile.tx >> tile.ty >> tile.tz;
					Tactical::give_order(who, Combat_order::move, nullptr, tile);
				} else if (kind == "hold") {
					Tactical::give_order(who, Combat_order::hold);
				} else if (kind == "defend") {
					Tactical::give_order(who, Combat_order::defend);
				} else if (kind == "retreat") {
					Tactical::give_order(who, Combat_order::retreat);
				} else {
					Tactical::give_order(who, Combat_order::none);
				}
			}
			Tactical::report(std::cout);
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "wetness") {    // wetness <0-1>: how wet things are.
			in >> Light_frame::get().wetness;
			Light_frame::get().ground_held = true;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "avatar") {
			// Show the Avatar (hidden until the opening scene is played).
			gwin->get_main_actor()->clear_flag(Obj_flags::bg_dont_render);
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "torch") {
			int brightness = 5;
			in >> brightness;
			gwin->get_main_actor()->add_light_source(brightness);
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "wield") {    // wield <shape> [frame]: into the Avatar's weapon hand.
			int shape = 0;
			int frame = 0;
			in >> shape >> frame;
			Actor* av = gwin->get_main_actor();
			if (Game_object* old = av->get_readied(lhand)) {
				old->remove_this();
			}
			Game_object_shared obj = gwin->get_map()->create_ireg_object(shape, frame);
			if (!av->add_readied(obj.get(), lhand, true, true)) {
				std::cout << "[dev] can't wield " << shape << std::endl;
			}
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "place") {    // place <shape> [frame [dx dy]]: an object on the ground by the Avatar.
			int shape = 0;
			int frame = 0;
			int dx    = 2;
			int dy    = 0;
			in >> shape >> frame >> dx >> dy;
			const Tile_coord         av  = gwin->get_main_actor()->get_tile();
			const Game_object_shared obj = gwin->get_map()->create_ireg_object(shape, frame);
			obj->set_flag(Obj_flags::okay_to_take);
			obj->move(Tile_coord(av.tx + dx, av.ty + dy, av.tz));
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "walk") {    // walk <dx> <dy>: the Avatar walks that many tiles.
			int dx = 0;
			int dy = 0;
			in >> dx >> dy;
			Actor*           av = gwin->get_main_actor();
			const Tile_coord t  = av->get_tile();
			av->walk_to_tile(t.tx + dx, t.ty + dy, t.tz);
			return 50;
		} else if (cmd == "sail") {    // sail <dx> <dy>: the nearest ship (barge) sails that far; sail on|off: under way (steered with the mouse, no deed needed), or stopped.
			std::string a;
			in >> a;
			int dx = 0;
			int dy = 0;
			if (a != "on" && a != "off") {
				dx = a.empty() ? 0 : std::atoi(a.c_str());
				in >> dy;
			}
			const Tile_coord av   = gwin->get_main_actor()->get_tile();
			Barge_object*    best = nullptr;
			int              bd   = 1 << 30;
			for (int cy = -3; cy <= 3; cy++) {
				for (int cx = -3; cx <= 3; cx++) {
					Map_chunk* chunk = gwin->get_map()->get_chunk(
							(av.tx / c_tiles_per_chunk + cx + c_num_chunks) % c_num_chunks,
							(av.ty / c_tiles_per_chunk + cy + c_num_chunks) % c_num_chunks);
					Object_iterator next(chunk->get_objects());
					Game_object*    obj;
					while ((obj = next.get_next()) != nullptr) {
						if (Barge_object* b = obj->as_barge()) {
							const int d = b->get_tile().distance(av);
							if (d < bd) {
								bd   = d;
								best = b;
							}
						}
					}
				}
			}
			if (best) {
				const Tile_coord t = best->get_tile();
				if (a == "on" || a == "off") {    // (As the ship's usecode does once the deed's shown.)
					gwin->set_moving_barge(a == "on" ? best : nullptr);
				} else if (dx || dy) {
					gwin->set_moving_barge(best);    // (Only that one moves.)
					best->travel_to_tile(Tile_coord(t.tx + dx, t.ty + dy, t.tz), 120);
				}
				std::cout << "[dev]   barge at " << t.tx << " " << t.ty << " " << t.tz << " size " << best->get_xtiles() << "x"
						  << best->get_ytiles() << " moving " << best->is_moving() << " under way " << (gwin->get_moving_barge() == best)
						  << " avatar aboard " << best->contains(gwin->get_main_actor()) << std::endl;
			}
			return 50;
		} else if (cmd == "door") {    // door: open (or close) the nearest door, as double-clicking it.
			const Tile_coord av   = gwin->get_main_actor()->get_tile();
			Game_object*     best = nullptr;
			int              bd   = 1 << 30;
			for (int cy = -1; cy <= 1; cy++) {
				for (int cx = -1; cx <= 1; cx++) {
					Map_chunk* chunk = gwin->get_map()->get_chunk(
							(av.tx / c_tiles_per_chunk + cx + c_num_chunks) % c_num_chunks,
							(av.ty / c_tiles_per_chunk + cy + c_num_chunks) % c_num_chunks);
					Object_iterator next(chunk->get_objects());
					Game_object*    obj;
					while ((obj = next.get_next()) != nullptr) {
						if (obj->get_info().is_door() && obj->get_lift() <= av.tz + 2) {
							const int d = obj->get_tile().distance(av);
							if (d < bd) {
								bd   = d;
								best = obj;
							}
						}
					}
				}
			}
			if (best) {
				const Tile_coord t = best->get_tile();
				std::cout << "[dev]   door " << best->get_shapenum() << ":" << best->get_framenum() << " at " << t.tx << " " << t.ty
						  << std::endl;
				best->activate();
			}
			return 300;
		} else if (cmd == "hit") {    // hit [kind [heavy [npc#]]]: the Avatar is struck (kind: Impact::Kind,
									  // 0 glances off), by that NPC (the spray flies away from them).
			int kind  = 1;
			int heavy = 0;
			int from  = -1;
			in >> kind >> heavy >> from;
			Game_render::note_impact(gwin->get_main_actor(), kind, from >= 0 ? gwin->get_npc(from) : nullptr, heavy != 0);
			return 0;
		} else if (cmd == "scorch") {    // scorch [radius dx dy]: the ground scorched by the Avatar.
			float radius = 1.5f;
			int   dx     = 2;
			int   dy     = 0;
			in >> radius >> dx >> dy;
			Game_render::note_scorch(gwin->get_main_actor()->get_tile() + Tile_coord(dx, dy, 0), radius);
			return 0;
		} else if (cmd == "snowcover") {    // snowcover <0-1>
			in >> Light_frame::get().snow_cover;
			Light_frame::get().ground_held = true;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "ice") {    // ice <0-1>: puddles frozen over (and the ground held, as wetness).
			in >> Light_frame::get().ice;
			Light_frame::get().ground_held = true;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "gale") {    // gale <0-1|auto>: the wind held (eased to it), or as the weather has it.
			std::string v;
			in >> v;
			Light_frame::get().gale_held = v == "auto" ? -1.0f : std::clamp(std::strtof(v.c_str(), nullptr), 0.0f, 1.0f);
			return 50;
		} else if (cmd == "overcast") {    // overcast <0-1|auto>: the cloud cover held, or as the weather has it.
			std::string v;
			in >> v;
			Light_frame::get().overcast_held = v == "auto" ? -1.0f : std::clamp(std::strtof(v.c_str(), nullptr), 0.0f, 1.0f);
			return 50;
		} else if (cmd == "lights") {    // lights: the lights this frame (on the screen: x - z, y - z), nearest first.
			for (const Point_light& l : Light_frame::get().lights) {
				std::cout << "[dev]   light at screen " << int(l.x - l.z) << "," << int(l.y - l.z) << " z " << int(l.z) << " radius "
						  << int(l.radius) << " colour " << l.r << "," << l.g << "," << l.b << (l.shadow ? " own box +-" : " no shadows, own box +-")
						  << l.half_x << "," << l.half_y << " z " << l.z_min << ".." << l.z_max << std::endl;
			}
			return 1;
		} else if (cmd == "moons") {    // moons [<1-28>|auto]: the moons held as on that day of their month, or let go; and where they are.
			std::string       v;
			Light_frame&      f     = Light_frame::get();
			const Game_clock* clock = gwin->get_clock();
			if (in >> v) {
				f.lunar_day_held = v == "auto" ? -1 : std::clamp(std::atoi(v.c_str()), 1, Climate::lunar_days);
				Climate::moons_for(
						clock->get_total_minutes() + clock->get_ticks() / double(ticks_per_minute), f.moon_phase, f.lunar_day_held);
				gwin->set_all_dirty();
			}
			print_moons(clock);
			return 50;
		} else if (cmd == "enchant") {    // enchant <flag> [0]: set (or clear) a flag on the Avatar.
			int flag = 0;
			int on   = 1;
			in >> flag >> on;
			Actor* av = gwin->get_main_actor();
			if (on) {
				av->set_flag(flag);
			} else {
				av->clear_flag(flag);
			}
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "effects") {
			Light_frame& f = Light_frame::get();
			in >> f.bloom >> f.tilt_shift >> f.vignette;
			return 50;
		} else if (cmd == "ao") {    // ao <0-3>: ambient occlusion off, low, normal, strong (not saved).
			int level = 2;
			in >> level;
			Light_frame::get().set_ao(level);
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "lut") {    // lut <name|path|none> [strength] | lut strength <0-1> | lut list: the look (post.frag; not saved).
			std::string  a;
			Light_frame& f = Light_frame::get();
			in >> a;
			if (a == "list") {
				for (const std::string& name : Light_frame::lut_names()) {
					std::cout << "[dev] lut " << name << std::endl;
				}
			} else if (a == "strength") {
				in >> f.lut_strength;
			} else {
				f.lut = a == "none" || a == "off" ? std::string() : a;
				float strength;
				if (in >> strength) {
					f.lut_strength = strength;
				}
			}
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "resorttime") {
			// resorttime [n]: every chunk in view sorted again n times
			// (Map_chunk::sort_again): ms a chunk, and things in them.
			int n = 10;
			in >> n;
			std::vector<Map_chunk*> chunks;
			const int cx0 = gwin->get_scrolltx() / c_tiles_per_chunk;
			const int cy0 = gwin->get_scrollty() / c_tiles_per_chunk;
			const int cx1 = (gwin->get_scrolltx() + gwin->get_width() / c_tilesize) / c_tiles_per_chunk;
			const int cy1 = (gwin->get_scrollty() + gwin->get_height() / c_tilesize) / c_tiles_per_chunk;
			int       things = 0;
			for (int cy = cy0; cy <= cy1; cy++) {
				for (int cx = cx0; cx <= cx1; cx++) {
					if (Map_chunk* c = gwin->get_map()->get_chunk_safely(cx, cy)) {
						chunks.push_back(c);
						Nonflat_object_iterator next(c);
						while (next.get_next()) {
							things++;
						}
					}
				}
			}
			const Uint64 start = SDL_GetPerformanceCounter();
			for (int i = 0; i < n; i++) {
				for (Map_chunk* c : chunks) {
					c->sort_again();
				}
			}
			const double ms = double(SDL_GetPerformanceCounter() - start) * 1000.0 / double(SDL_GetPerformanceFrequency());
			std::cout << "[dev] resorttime: " << chunks.size() << " chunks, " << things << " things, "
					  << ms / double(std::max<size_t>(1, chunks.size() * n)) << " ms a chunk" << std::endl;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "iso") {    // iso <0|1> [zoom]: the isometric camera (post.frag, iso_uv; not saved).
			int on = 0;
			in >> on;
			Light_frame::get().iso = on != 0;
			float zoom             = 0;
			if (in >> zoom) {
				Light_frame::get().iso_zoom = std::clamp(zoom, 0.25f, 4.0f);
			}
			std::cout << "[dev] iso " << Light_frame::get().iso << " zoom " << Light_frame::get().iso_zoom
					  << (Light_frame::get().iso_active() ? "" : " (not in the picture now)") << std::endl;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "parallax") {    // parallax [s]: motion parallax (post.frag; 0 none; not saved).
			in >> Light_frame::get().parallax;
			std::cout << "[dev] parallax " << Light_frame::get().parallax << std::endl;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "skippass") {    // skippass <mask>: leave out screen passes for timing (1 water, 2 air, 4 post).
			in >> Light_frame::get().skip_passes;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "closegumps") {    // closegumps: close every open gump (a journal or backpack left open).
			gwin->get_gump_man()->close_all_gumps(true);
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "depth") {
			// depth [auto|0-3] [relief x] [haze x] [radius units] [range units]:
			// depth cues without 3D glasses (post.frag, depth_cues; part of the
			// hills, as strong as they are, until set here; 'auto' gives them
			// back to the hills; not saved).
			Light_frame& f = Light_frame::get();
			std::string  a;
			while (in >> a) {
				if (a == "auto") {
					f.depth_tuned = false;
					continue;
				}
				f.depth_tuned = true;
				if (std::isdigit(static_cast<unsigned char>(a[0]))) {
					const int level = std::atoi(a.c_str());
					f.depth_relief  = Light_frame::depth_relief_for(level);
					f.depth_haze    = Light_frame::depth_haze_for(level);
					continue;
				}
				float v;
				if (!(in >> v)) {
					break;
				}
				if (a == "relief") {
					f.depth_relief = v;
				} else if (a == "haze") {
					f.depth_haze = v;
				} else if (a == "radius") {
					f.depth_radius = v;
				} else if (a == "range") {
					f.depth_range = v;
				}
			}
			const int hl = Terrain::get().active() ? f.terrain_level : 0;
			std::cout << "[dev] depth " << (f.depth_tuned ? "set" : "auto") << ": relief "
					  << (f.depth_tuned ? f.depth_relief : Light_frame::depth_relief_for(hl)) << " haze "
					  << (f.depth_tuned ? f.depth_haze : Light_frame::depth_haze_for(hl))
					  << " radius " << f.depth_radius << " range " << f.depth_range << std::endl;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "crt") {
			// crt [off|tv|pvm|arcade] [setting value]...: the CRT screen
			// (crt.frag; not saved).  Settings: mask (0-3), curve, maskstr,
			// scan, beammin, beammax, halo, bright, soft, triad, corners.
			Light_frame& f = Light_frame::get();
			std::string  a;
			while (in >> a) {
				bool found = false;
				for (int i = 0; i < Light_frame::crt_count(); i++) {
					if (a == Light_frame::crt_names[i]) {
						f.set_crt(i);
						found = true;
					}
				}
				float v;
				if (found || !(in >> v)) {
					continue;
				}
				Light_frame::Crt& t = f.crt;
				if (a == "mask") {
					t.mask = int(v);
				} else if (a == "curve") {
					t.curvature = v;
				} else if (a == "maskstr") {
					t.mask_str = v;
				} else if (a == "scan") {
					t.scanlines = v;
				} else if (a == "beammin") {
					t.beam_min = v;
				} else if (a == "beammax") {
					t.beam_max = v;
				} else if (a == "halo") {
					t.halation = v;
				} else if (a == "bright") {
					t.brightness = v;
				} else if (a == "soft") {
					t.softness = v;
				} else if (a == "triad") {
					t.triad = v;
				} else if (a == "corners") {
					t.corners = v;
				}
			}
			const Light_frame::Crt& t = f.crt;
			std::cout << "[dev] crt " << Light_frame::crt_names[f.crt_kind] << ": mask " << t.mask << " curve " << t.curvature
					  << " maskstr " << t.mask_str << " scan " << t.scanlines << " beammin " << t.beam_min << " beammax "
					  << t.beam_max << " halo " << t.halation << " bright " << t.brightness << " soft " << t.softness
					  << " triad " << t.triad << " corners " << t.corners << std::endl;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "cheats") {    // cheats on|off: Exult's cheat keys (F2 etc.; saved in the config).
			std::string state;
			in >> state;
			cheat.set_enabled(state != "off");
			std::cout << "[dev] cheats " << (state != "off" ? "on" : "off") << std::endl;
			return 50;
		} else if (cmd == "join") {    // join <npc#>: the NPC joins the party, beside the Avatar.
			int npc_num = -1;
			in >> npc_num;
			Actor* npc = gwin->get_npc(npc_num);
			Actor* av  = gwin->get_main_actor();
			if (!npc || npc->is_dead()) {
				std::cout << "[dev] join: no living NPC " << npc_num << std::endl;
			} else if (npc->is_in_party()) {
				std::cout << "[dev] join: " << npc->get_name() << " is in the party already" << std::endl;
			} else {
				const Tile_coord spot = Map_chunk::find_spot(av->get_tile(), 3, npc, 1);
				if (spot.tx != -1) {
					npc->move(spot);
				}
				gwin->get_party_man()->add_to_party(npc);
				npc->set_schedule_type(Schedule::follow_avatar);
				npc->set_alignment(Actor::good);
				std::cout << "[dev] join: " << npc->get_name() << " joins (party of " << gwin->get_party_man()->get_count()
						  << " plus the Avatar)" << std::endl;
			}
			return 100;
		} else if (cmd == "bark") {    // bark <npc#> <text>: float text over an NPC (0 the Avatar), as usecode would.
			int npc_num = -1;
			in >> npc_num;
			std::string text;
			std::getline(in, text);
			while (!text.empty() && text[0] == ' ') {
				text.erase(0, 1);
			}
			Actor* npc = npc_num == 0 ? gwin->get_main_actor() : gwin->get_npc(npc_num);
			if (npc && !text.empty()) {
				npc->say(text.c_str());
				std::cout << "[dev] bark: " << npc->get_name() << " says " << text << std::endl;
			} else {
				std::cout << "[dev] bark: no NPC " << npc_num << " or no text" << std::endl;
			}
			return 100;
		} else if (cmd == "ucall") {    // ucall <name>: call a patch usecode function by name, with the Avatar as item.
			std::string name;
			in >> name;
			const int fun = gwin->get_usecode()->find_function(name.c_str(), true);
			if (fun < 0) {
				std::cout << "[dev] ucall: no usecode function named " << name << std::endl;
			} else {
				std::cout << "[dev] ucall: " << name << " is function " << fun << std::endl;
				gwin->get_usecode()->call_usecode(fun, gwin->get_main_actor(), Usecode_machine::party_idle);
			}
			return 100;
		} else if (cmd == "partytalk") {    // partytalk [bored]: run the patch usecode's party_idle function at the next check.
			std::string which;
			in >> which;
			Party_talk_timer::poke(which == "bored");
			const std::string why = Party_talk_timer::why_not();
			std::cout << "[dev] partytalk: " << (why.empty() ? "fires within a second" : "blocked by: " + why) << std::endl;
			return 1500;
		} else if (cmd == "god") {    // god on|off: the party comes to no harm (and is healed first).
			std::string state;
			in >> state;
			const bool on = state != "off";
			cheat.set_god(on);
			if (on) {
				Actor*    party[9];
				const int cnt = gwin->get_party(party, 1);
				for (int i = 0; i < cnt; i++) {
					party[i]->set_property(Actor::health, party[i]->get_property(Actor::strength));
					party[i]->clear_flag(Obj_flags::poisoned);
				}
			}
			std::cout << "[dev] god mode " << (on ? "on" : "off") << std::endl;
			return 50;
		} else if (cmd == "wizard") {    // wizard on|off: spells need no reagents or mana.
			std::string state;
			in >> state;
			cheat.set_wizard(state != "off");
			std::cout << "[dev] wizard mode " << (state != "off" ? "on" : "off") << std::endl;
			return 50;
		} else if (cmd == "spells") {    // spells: every spell in the Avatar's spellbook (given one if need be).
			Actor*           av     = gwin->get_main_actor();
			Shapes_vga_file& shapes = Shape_manager::get_instance()->get_shapes();
			int              shnum  = -1;
			for (int s = 0; s < shapes.get_num_shapes() && shnum < 0; s++) {
				if (ShapeID::get_info(s).get_shape_class() == Shape_info::spellbook) {
					shnum = s;
				}
			}
			if (shnum < 0) {
				std::cout << "[dev] no spellbook shape in this game" << std::endl;
				return 50;
			}
			Game_object* book = av->find_item(shnum, c_any_qual, c_any_framenum);
			if (!book) {
				Game_object_shared obj = gwin->get_map()->create_ireg_object(shnum, 0);
				if (!av->add(obj.get(), true)) {
					std::cout << "[dev] no room for a spellbook" << std::endl;
					return 50;
				}
				book = obj.get();
			}
			int added = 0;
			for (int i = 0; i < 9 * 8; i++) {
				added += book->as_spellbook()->add_spell(i) ? 1 : 0;
			}
			std::cout << "[dev] spellbook (shape " << shnum << "): " << added << " spells added" << std::endl;
			return 50;
		} else if (cmd == "reagents") {    // reagents [n]: n of each reagent into the Avatar's pack (99).
			int n = 99;
			in >> n;
			Actor*    av       = gwin->get_main_actor();
			const int reagents = 842;    // (As in spellbook.cc.)
			for (int f = 0; f < 8; f++) {
				Game_object_shared obj = gwin->get_map()->create_ireg_object(reagents, f);
				obj->modify_quantity(n - 1);
				if (!av->add(obj.get(), true, true)) {
					std::cout << "[dev] no room for reagent " << f << std::endl;
				}
			}
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "spawn") {    // spawn <shape> [n]: hostile monsters a few tiles from the Avatar, fighting.
			int shape = 528;
			int n     = 1;
			in >> shape >> n;
			const Tile_coord av = gwin->get_main_actor()->get_tile();
			for (int i = 0; i < n; i++) {
				const Tile_coord at(av.tx + 5 + (i % 3) * 2, av.ty - 2 + (i / 3) * 2, av.tz);
				Monster_actor::create(shape, at, Schedule::combat, Actor::evil, true, true);
			}
			gwin->set_all_dirty();
			return 100;
		} else if (cmd == "clouds") {    // clouds <0-3>: as the weather has them, none, a few, many.
			in >> Light_frame::get().cloud_mode;
			return 50;
		} else if (cmd == "offview") {    // offview on|off|all|hard: shadows cast from off the screen.
			std::string state;
			in >> state;
			// (hard: trees as solid blocks, their leaves' gaps ignored, as before.)
			Light_frame::get().off_view_solids = state == "off" ? 0 : state == "all" ? 2 : state == "hard" ? 3 : 1;
			Light_frame::get().roof_map.clear();    // (Made again.)
			gwin->set_all_dirty();
			return 100;
		} else if (cmd == "terrain") {    // terrain [level] | <param> <v> | reload | at [x y] | check | dump <file> [r]
			std::string a;
			in >> a;
			Terrain&          terrain = Terrain::get();
			Terrain::Params&  p       = terrain.params();
			const Tile_coord  av      = gwin->get_main_actor()->get_tile();
			static const char* const levels[] = {"off", "subtle", "normal", "bold"};
			const std::pair<const char*, float*> tunings[] = {
					{"hills", &p.hills},       {"foothills", &p.foothills}, {"reach", &p.reach},
					{"clear", &p.clear},       {"ramp", &p.ramp},           {"lowlands", &p.lowlands},
					{"highlands", &p.highlands}, {"wavelength", &p.wavelength}, {"shading", &p.shading},
					{"dunes", &p.dunes},         {"dune_length", &p.dune_length}};
			bool remake = false;
			for (int i = 0; i < 4; i++) {
				if (a == levels[i] || a == std::to_string(i)) {
					Light_frame::get().terrain_level = i;
					a                                = "";
				}
			}
			for (const auto& [name, value] : tunings) {
				if (a == name) {
					in >> *value;
					remake = true;
					a      = "";
				}
			}
			if (a == "raise") {    // raise on|off: the land drawn raised too (stage 2), or only lit so.
				std::string v;
				in >> v;
				terrain.set_raise(v != "off");
			} else if (a == "reload") {
				remake = true;
			} else if (a == "at") {
				int x = av.tx;
				int y = av.ty;
				in >> x >> y;
				terrain.sync();
				std::cout << "[dev] terrain ";
				terrain.describe(x, y, std::cout);
				std::cout << std::endl;
				return 50;
			} else if (a == "check") {    // check [r]: round the view, or within r tiles of the Avatar.
				int r = 0;
				in >> r;
				terrain.sync();
				if (r > 0) {
					std::cout << "[dev] terrain check within " << r << " tiles:" << std::endl;
					terrain.check(av.tx - r, av.ty - r, 2 * r + 1, 2 * r + 1, std::cout);
				} else {
					std::cout << "[dev] terrain check round the view:" << std::endl;
					terrain.check(gwin->get_scrolltx() - 8, gwin->get_scrollty() - 8, gwin->get_width() / c_tilesize + 16,
								  gwin->get_height() / c_tilesize + 16, std::cout);
				}
				return 50;
			} else if (a == "sites") {    // sites [r]: what's built within r tiles, and its level.
				int r = 40;
				in >> r;
				terrain.sync();
				std::cout << "[dev] terrain sites within " << r << " tiles:" << std::endl;
				terrain.list_sites(av.tx - r, av.ty - r, 2 * r + 1, 2 * r + 1, std::cout);
				return 0;
			} else if (a == "dump" || a == "kinds") {
				std::string path;
				int         r = 128;
				in >> path >> r;
				terrain.sync();
				const bool ok = a == "dump" ? terrain.dump(av.tx - r, av.ty - r, 2 * r + 1, 2 * r + 1, path.c_str())
											: terrain.dump_kinds(av.tx - r, av.ty - r, 2 * r + 1, 2 * r + 1, path.c_str());
				std::cout << "[dev] terrain " << (ok ? "written to " : "NOT written to ") << path << " (" << 2 * r + 1
						  << " corners a side, the Avatar's in the middle; 4 grey levels a world unit)" << std::endl;
				return 50;
			}
			if (remake) {
				terrain.invalidate();
			}
			terrain.sync();
			std::cout << "[dev] terrain " << levels[std::clamp(Light_frame::get().terrain_level, 0, 3)]
					  << (terrain.active() ? "" : " (none shown: lighting off, or in a dungeon)")
					  << (terrain.raise_wanted() ? ", raised" : ", lit only") << ";";
			for (const auto& [name, value] : tunings) {
				std::cout << " " << name << " " << *value;
			}
			std::cout << "; " << terrain.made_corners() << " corners made in " << terrain.making_ms() << " ms, the ground's lie "
					  << terrain.painting_ms() << " ms a frame" << std::endl;
			gwin->set_all_dirty();
			return 100;
		} else if (cmd == "scroll") {    // scroll <dx> <dy>: move the view by tiles (not the Avatar).
			int dx = 0;
			int dy = 0;
			in >> dx >> dy;
			gwin->set_scrolls(gwin->get_scrolltx() + dx, gwin->get_scrollty() + dy);
			gwin->set_all_dirty();
			return 300;
		} else if (cmd == "sea") {    // sea on|off|reset, sea debug <n>, sea swell <a|auto>
			std::string a;
			in >> a;
			Light_frame& f = Light_frame::get();
			if (a == "debug") {
				in >> f.sea_debug;
			} else if (a == "swell") {
				std::string v;
				in >> v;
				f.sea_swell = v == "auto" ? -1.0f : std::stof(v);
			} else if (a == "reset") {
				f.sea_reset = true;
			} else if (a == "dump") {
				in >> f.sea_dump;
			} else {
				f.sea_sim = a != "off";
			}
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "wake") {    // wake <height> [<wavelength> [<speed>]] | wake off: ships' wakes (wake.frag).
			std::string a;
			in >> a;
			Light_frame& f = Light_frame::get();
			if (a == "off") {
				f.wake_amp = 0;
			} else if (!a.empty()) {
				f.wake_amp = std::stof(a);
				float v = 0;
				if (in >> v) {
					f.wake_lambda = v;
				}
				if (in >> v) {
					f.wake_speed = v;
				}
				if (in >> v) {
					f.wake_alpha = v;
				}
			}
			std::cout << "[dev]   wake height " << f.wake_amp << ", wavelength " << f.wake_lambda << " at " << f.wake_speed
					  << "/s, dispersion " << f.wake_alpha << "; " << f.wakes.size() << " points";
			if (!f.wakes.empty()) {
				std::cout << ", the newest " << f.wakes[0].age << " s old, moving at " << std::hypot(f.wakes[0].vx, f.wakes[0].vy)
						  << "/s, half length " << f.wakes[0].half_length;
			}
			std::cout << std::endl;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "view") {
			in >> Light_frame::get().view;
			gwin->set_all_dirty();
			return 50;
		} else if (cmd == "status") {
			const Game_clock* clock = gwin->get_clock();
			const Tile_coord  t     = gwin->get_main_actor()->get_tile();
			std::cout << "[dev] time " << clock->get_hour() << ":" << clock->get_minute() << ", avatar at " << t.tx << " "
					  << t.ty << " " << t.tz << ", " << Light_frame::get().lights.size() << " lights, dungeon "
					  << gwin->is_in_dungeon() << ", palette " << Light_frame::get().palette
					  << (Light_frame::get().classic() ? " (original look)" : "") << ", " << Light_frame::get().fountains.size()
					  << " fountains, "
					  << Light_frame::get().leaves.size() << " trees dropping leaves, skip lift " << gwin->get_render_skip_lift()
					  << std::endl;
			std::cout << "[dev]   " << Light_frame::get().drips.size() << " drips, " << Light_frame::get().trees << " trees"
					  << std::endl;
			const TileRect pr = gwin->get_paint_rect();
			std::cout << "[dev]   paint margin " << gwin->get_win()->get_paint_margin() << ", painted area " << pr.x << ","
					  << pr.y << " " << pr.w << "x" << pr.h << std::endl;
			for (const Sun_window& w : Light_frame::get().sun_windows) {
				std::cout << "[dev]   sun window at screen " << w.x - w.sill << "," << w.y - w.sill << " sill " << w.sill
						  << " size " << 2 * w.half_width << "x" << w.height << " out " << w.out_x << "," << w.out_y
						  << " strength " << w.strength << " centre RGB " << w.glass[1][0] << "," << w.glass[1][1] << ","
						  << w.glass[1][2] << std::endl;
			}
			for (const Opening& o : Light_frame::get().openings) {
				std::cout << "[dev]   " << (o.window ? "window" : "doorway") << " at screen " << int(o.x - o.z) << ","
						  << int(o.y - o.z) << " in " << o.in_x << "," << o.in_y << " half width " << o.half_width;
				if (o.window) {
					std::cout << " lets in " << o.let_in;
				}
				std::cout << std::endl;
			}
			std::cout << "[dev]   " << Light_frame::get().footprints.size() << " footprints";
			for (size_t i = 0; i < Light_frame::get().footprints.size() && i < 3; i++) {
				const Footprint& f = Light_frame::get().footprints[i];
				std::cout << " (" << int(f.x) << "," << int(f.y) << " age " << f.age << ")";
			}
			std::cout << std::endl;
			for (const Point_light& l : Light_frame::get().lights) {
				std::cout << "[dev]   light at screen " << int(l.x - l.z) << "," << int(l.y - l.z) << " z " << l.z << " radius "
						  << l.radius << " flicker " << l.flicker << " colour " << l.r << "," << l.g << "," << l.b << std::endl;
			}
			for (const Walker& w : Light_frame::get().walkers) {
				std::cout << "[dev]   walker at screen " << int(w.x - w.z) << "," << int(w.y - w.z) << " z " << w.z << " r "
						  << w.radius << " v " << w.vx << "," << w.vy << " ground " << int(w.ground) << std::endl;
			}
			for (const Smoke_source& m : Light_frame::get().smokes) {
				std::cout << "[dev]   smoke from screen " << int(m.x - m.z) << "," << int(m.y - m.z) << " z " << m.z
						  << " amount " << m.amount << std::endl;
			}
			for (const Wisp& w : Light_frame::get().wisps) {
				std::cout << "[dev]   wisp at screen " << int(w.x - w.z) << "," << int(w.y - w.z) << " alpha " << w.alpha << std::endl;
			}
			for (const Leaf_fall& f : Light_frame::get().leaves) {
				std::cout << "[dev]   leaves from screen " << int(f.x - f.z) << "," << int(f.y - f.z) << " r " << f.radius
						  << " height " << f.z - f.ground << " colour " << f.r << "," << f.g << "," << f.b << std::endl;
			}
			Actor* av = gwin->get_main_actor();
			std::cout << "[dev]   avatar shape " << av->get_shapenum() << " frame " << av->get_framenum() << " invisible "
					  << av->get_flag(Obj_flags::invisible) << " dont_render " << av->get_flag(Obj_flags::dont_render) << " bg_dont_render " << av->get_flag(Obj_flags::bg_dont_render)
					  << " skin " << av->get_skin_color() << std::endl;
			for (const Point_light& l : Light_frame::get().lights) {
				std::cout << "[dev]   light at screen " << int(l.x - l.z) << "," << int(l.y - l.z) << " z " << l.z
						  << " radius " << l.radius << std::endl;
			}
			return 0;
		} else if (cmd == "shapes") {
			// List shapes whose name contains the text.
			std::string text;
			std::getline(in >> std::ws, text);
			auto lower = [](std::string v) {
				std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
					return std::tolower(c);
				});
				return v;
			};
			text                    = lower(text);
			Shapes_vga_file& shapes = Shape_manager::get_instance()->get_shapes();
			for (int n = 0; n < shapes.get_num_shapes(); n++) {
				const char* name = get_item_name(n);
				if (!name || lower(name).find(text) == std::string::npos) {
					continue;
				}
				const Shape_info& info = shapes.get_info(n);
				std::cout << "[dev]   shape " << n << " '" << name << "' class " << info.get_shape_class() << " frames "
						  << shapes.get_num_frames(n) << " size " << info.get_3d_xtiles(0) << "x" << info.get_3d_ytiles(0)
						  << "x" << info.get_3d_height() << (info.is_light_source() ? " light" : "")
						  << (info.is_animated() ? " animated" : "") << (info.has_translucency() ? " translucent" : "")
						  << (info.is_water() ? " water" : "")
						  << std::endl;
			}
			return 0;
		} else if (cmd == "spritecount") {
			std::cout << "[dev]   " << Shape_manager::get_instance()->get_file(SF_SPRITES_VGA).get_num_shapes() << " sprites"
					  << std::endl;
			return 0;
		} else if (cmd == "colourscan") {
			// Shapes first..last that use palette colours lo..hi, and how much.
			int first = 0;
			int last  = 0;
			int lo    = 0;
			int hi    = 0;
			in >> first >> last >> lo >> hi;
			Shapes_vga_file& shapes = Shape_manager::get_instance()->get_shapes();
			for (int n = first; n <= last && n < shapes.get_num_shapes(); n++) {
				int count = 0;
				int total = 0;
				for (int f = 0; f < shapes.get_num_frames(n); f++) {
					Shape_frame* fr = shapes.get_shape(n, f);
					if (!fr || fr->get_width() <= 0) {
						continue;
					}
					Image_buffer8 ib(fr->get_width(), fr->get_height());
					ib.fill8(255);
					fr->paint(&ib, fr->get_xleft(), fr->get_yabove());
					for (int y = 0; y < fr->get_height(); y++) {
						for (int x = 0; x < fr->get_width(); x++) {
							const int c = ib.get_pixel8(x, y);
							total += c != 255;
							count += c >= lo && c <= hi;
						}
					}
				}
				if (count > 0) {
					const char* name = get_item_name(n);
					std::cout << "[dev]   shape " << n << " '" << (name ? name : "") << "' " << count << " of " << total
							  << std::endl;
				}
			}
			return 0;
		} else if (cmd == "shapebmp") {
			// Save all frames of a shape side by side, with frame numbers
			// marked by a dot every 10 frames along the bottom.
			int         shape = 0;
			std::string path;
			std::string which;
			in >> shape >> path >> which;
			Vga_file& shapes = which == "sprites" ? Shape_manager::get_instance()->get_file(SF_SPRITES_VGA)
												  : Shape_manager::get_instance()->get_shapes();
			if (shape < 0 || shape >= shapes.get_num_shapes()) {
				return 0;
			}
			const int frames = shapes.get_num_frames(shape);
			int              total  = 0;
			int              height = 0;
			for (int f = 0; f < frames; f++) {
				if (Shape_frame* fr = shapes.get_shape(shape, f)) {
					total += fr->get_width() + 4;
					height = std::max(height, fr->get_height());
				}
			}
			if (total == 0) {
				return 0;
			}
			Image_buffer8 ib(total, height + 4);
			ib.fill8(0);
			int x = 0;
			for (int f = 0; f < frames; f++) {
				if (Shape_frame* fr = shapes.get_shape(shape, f)) {
					fr->paint(&ib, x + fr->get_xleft(), fr->get_yabove());
					ib.fill8(f % 10 == 0 ? 15 : 8, 2, 2, x, height + 1);
					x += fr->get_width() + 4;
				}
			}
			const unsigned char* pal = gwin->get_win()->get_albedo_palette();
			SDL_Surface*         out = SDL_CreateSurface(total, height + 4, SDL_PIXELFORMAT_RGB24);
			for (int yy = 0; yy < height + 4 && pal; yy++) {
				auto* row = static_cast<unsigned char*>(out->pixels) + yy * out->pitch;
				for (int xx = 0; xx < total; xx++) {
					const int c = ib.get_pixel8(xx, yy);
					std::copy(pal + c * 3, pal + c * 3 + 3, row + xx * 3);
				}
			}
			SDL_SaveBMP(out, path.c_str());
			SDL_DestroySurface(out);
			return 0;
		} else if (cmd == "fps") {
			// Frames shown since the last 'fps'.
			static Uint64 since  = 0;
			static long   frames = 0;
			const Uint64  now    = SDL_GetTicks();
			if (since) {
				std::cout << "[dev] " << (gwin->blits - frames) * 1000.0 / double(now - since) << " fps" << std::endl;
			}
			since  = now;
			frames = gwin->blits;
			return 0;
		} else if (cmd == "birds") {    // birds: where the birds and other creatures drawn now are.
			::Dev_print_birds();
			return 0;
		} else if (cmd == "frogleap") {    // frogleap <tx> <ty>: the frog sitting nearest that tile leaps into the water.
			int tx = 0;
			int ty = 0;
			in >> tx >> ty;
			::Dev_frog_leap(tx, ty);
			return 0;
		} else if (cmd == "frogspots") {    // frogspots <r>: banks frogs live on within r tiles of the Avatar.
			int r = 200;
			in >> r;
			const Tile_coord t = gwin->get_main_actor()->get_tile();
			::Dev_frog_spots(t.tx, t.ty, r);
			return 0;
		} else if (cmd == "fishjump") {    // fishjump: a fish jumps near the Avatar (if there's water).
			::Dev_fish_jump();
			return 0;
		} else if (cmd == "join") {    // join <npc#>...: bring them beside the Avatar, in the party.
			int num;
			while (in >> num) {
				Actor* npc = gwin->get_npc(num);
				Actor* av  = gwin->get_main_actor();
				if (!npc || !av || npc == av) {
					continue;
				}
				// (A free spot near the Avatar, not in a wall or on another.)
				const Tile_coord t = Map_chunk::find_spot(av->get_tile(), 4, npc, 1);
				if (t.tx >= 0) {
					npc->move(t);
				} else {
					npc->move(av->get_tile());
				}
				gwin->get_party_man()->add_to_party(npc);
				npc->set_schedule_type(Schedule::follow_avatar);    // (As the game's own joining does.)
				npc->set_alignment(Actor::good);
				std::cout << "[dev]   " << num << " '" << npc->get_npc_name() << "' joins" << std::endl;
			}
			return 300;
		} else if (cmd == "pose") {    // pose <npc#>|nearest [frame]: inspect or set a pose for animation checks (0-15 keeps the facing).
			std::string who;
			int         number = -1, pose = -1;
			in >> who >> pose;
			Actor* npc = nullptr;
			if (who == "nearest") {    // The nearest actor not in the party (a monster).
				Actor*       av = gwin->get_main_actor();
				Actor_vector vec;
				av->find_nearby_actors(vec, c_any_shapenum, 24);
				int best = 1 << 30;
				for (Actor* a : vec) {
					if (a == av || a->is_in_party() || av->distance(a) >= best) {
						continue;
					}
					best = av->distance(a);
					npc  = a;
				}
			} else {
				number = std::atoi(who.c_str());
				npc    = gwin->get_npc(number);
			}
			if (npc) {
				if (pose >= 0 && pose <= 15) {
					npc->change_frame((npc->get_framenum() & 48) | pose);
				} else if (pose > 15 && pose <= 63) {    // (16 faces south, 32 east, 48 west.)
					npc->change_frame(pose);
				}
				const Tile_coord t = npc->get_tile();
				std::cout << "[pose] " << number << " shape " << npc->get_shapenum() << " frame " << npc->get_framenum()
				          << " pos " << t.tx << ' ' << t.ty << ' ' << t.tz << " hp " << npc->get_property(Actor::health) << std::endl;
			}
			return 0;
		} else if (cmd == "npc") {
			// Where are the townsfolk whose name contains the text?
			std::string text;
			std::getline(in >> std::ws, text);
			for (int i = 0; i < gwin->get_num_npcs(); i++) {
				Actor* npc = gwin->get_npc(i);
				if (!npc) {
					continue;
				}
				const std::string name = npc->get_npc_name();
				if (!name.empty() && name.find(text) != std::string::npos) {
					const Tile_coord t = npc->get_tile();
					std::cout << "[dev]   " << i << " '" << name << "' at " << t.tx << " " << t.ty << " " << t.tz << std::endl;
				}
			}
			return 0;
		} else if (cmd == "dungeons") {
			// List chunks with dungeon (cave) areas (loads the whole map).
			int max = 40;
			in >> max;
			Game_map* map   = gwin->get_map();
			int       found = 0;
			for (int cy = 0; cy < c_num_chunks && found < max; cy++) {
				for (int cx = 0; cx < c_num_chunks && found < max; cx++) {
					map->ensure_chunk_read(cx, cy);
					Map_chunk* chunk = map->get_chunk(cx, cy);
					if (!chunk->has_dungeon()) {
						continue;
					}
					for (int t = 0; t < c_tiles_per_chunk * c_tiles_per_chunk; t++) {
						const int tx = t % c_tiles_per_chunk;
						const int ty = t / c_tiles_per_chunk;
						if (chunk->is_dungeon(tx, ty)) {
							std::cout << "[dev]   dungeon at " << cx * c_tiles_per_chunk + tx << " "
									  << cy * c_tiles_per_chunk + ty << std::endl;
							found++;
							break;
						}
					}
				}
			}
			return 0;
		} else if (cmd == "names") {
			// Names of shapes first..last.
			int first = 0;
			int last  = 0;
			in >> first >> last;
			for (int n = first; n <= last; n++) {
				const char* name = get_item_name(n);
				std::cout << "[dev]   " << n << " '" << (name ? name : "") << "'" << std::endl;
			}
			return 0;
		} else if (cmd == "pick") {
			// What's at a window spot (in window pixels, like a screenshot):
			// the object there, and the ground tile.
			int wx = 0;
			int wy = 0;
			in >> wx >> wy;
			int gx;
			int gy;
			gwin->get_win()->screen_to_game(wx, wy, false, gx, gy);
			Game_object* obj = gwin->find_object(gx, gy);
			int gtx, gty;
			gwin->ground_tile_at(gx, gy, gtx, gty);
			gwin->world_pixel(gx, gy);
			const int    tx  = (gwin->get_scrolltx() + gx / c_tilesize) % c_num_tiles;
			const int    ty  = (gwin->get_scrollty() + gy / c_tilesize) % c_num_tiles;
			Map_chunk*   chunk = gwin->get_map()->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
			const ShapeID flat = chunk->get_flat(tx % c_tiles_per_chunk, ty % c_tiles_per_chunk);
			if (gtx != tx || gty != ty) {
				std::cout << "[dev]   (the ground drawn there, raised: tile " << gtx << " " << gty << ")" << std::endl;
			}
			std::cout << "[dev]   at game " << gx << "," << gy << " (tile " << tx << " " << ty << "): ";
			if (obj) {
				const char* name = get_item_name(obj->get_shapenum());
				const Tile_coord  ot   = obj->get_tile();
				const Shape_info& info = obj->get_info();
				std::cout << "shape " << obj->get_shapenum() << " frame " << obj->get_framenum() << " '" << (name ? name : "")
						  << "' at " << ot.tx << " " << ot.ty << " " << ot.tz << " size " << info.get_3d_xtiles(obj->get_framenum())
						  << "x" << info.get_3d_ytiles(obj->get_framenum()) << "x" << info.get_3d_height() << " water "
						  << info.is_water() << "; ";
			}
			std::cout << "ground shape " << flat.get_shapenum() << " frame " << flat.get_framenum() << " water "
					  << (!flat.is_invalid() && flat.get_info().is_water()) << std::endl;
			// The lighting's surface data there (gbuffer.h).
			Image_buffer8* ib = gwin->get_win()->get_ib8();
			if (ib && ib->get_gbuffer() && gx >= 0 && gy >= 0 && gx < gwin->get_width() && gy < gwin->get_height()) {
				const uint32 v = ib->get_gbuffer()[gy * int(ib->get_line_width()) + gx];
				// (The world tile of the surface point there, and what the
				// lighting has it as: 2 a room, 1 a wall round one.)
				const int          z   = int(v & 255);
				const int          stx = gwin->get_scrolltx() + (gx + z + gwin->get_scrolltx_lo()) / c_tilesize;
				const int          sty = gwin->get_scrollty() + (gy + z + gwin->get_scrollty_lo()) / c_tilesize;
				const Light_frame& f   = Light_frame::get();
				const int          mi  = (stx - f.roof_tx + c_num_tiles) % c_num_tiles;
				const int          mj  = (sty - f.roof_ty + c_num_tiles) % c_num_tiles;
				int                room = 0;
				if (mi < Light_frame::roof_map_w && mj < Light_frame::roof_map_h && !f.roof_map.empty()) {
					const int c = f.roof_map[size_t(Light_frame::roof_map_bytes * (mj * Light_frame::roof_map_w + mi) + 1)];
					room        = c < 255 ? c >> 6 : 0;
				}
				std::cout << "[dev]   surface z " << z << " back " << ((v >> 8) & 255) << " flags " << ((v >> 16) & 255)
						  << " material " << (v >> 24) << " on tile " << stx << " " << sty << " (room " << room << ")" << std::endl;
			}
			return 0;
		} else if (cmd == "use") {
			// Double-click a window spot (in window pixels, like a screenshot):
			// open a door, say.
			int wx = 0;
			int wy = 0;
			in >> wx >> wy;
			int gx;
			int gy;
			gwin->get_win()->screen_to_game(wx, wy, false, gx, gy);
			gwin->double_clicked(gx, gy);
			return 300;
		} else if (cmd == "roofmap") {
			// Map of roofed tiles around the Avatar ('#' roofed, '.' open, '@'
			// Avatar; while inside, the lighting's 'r' rooms and 'w' their walls).
			int radius = 12;
			in >> radius;
			const Tile_coord   av = gwin->get_main_actor()->get_tile();
			const Light_frame& f  = Light_frame::get();
			for (int dy = -radius; dy <= radius; dy++) {
				std::string row;
				for (int dx = -radius; dx <= radius; dx++) {
					const int  tx    = (av.tx + dx + c_num_tiles) % c_num_tiles;
					const int  ty    = (av.ty + dy + c_num_tiles) % c_num_tiles;
					Map_chunk* chunk = gwin->get_map()->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
					const int  roof  = chunk->is_roof(tx % c_tiles_per_chunk, ty % c_tiles_per_chunk, av.tz);
					const int  i     = (tx - f.roof_tx + c_num_tiles) % c_num_tiles;
					const int  j     = (ty - f.roof_ty + c_num_tiles) % c_num_tiles;
					int        room  = 0;
					if (i < Light_frame::roof_map_w && j < Light_frame::roof_map_h && !f.roof_map.empty()) {
						const int c = f.roof_map[size_t(Light_frame::roof_map_bytes * (j * Light_frame::roof_map_w + i) + 1)];
						room        = c < 255 ? c >> 6 : 0;
					}
					row += dx == 0 && dy == 0 ? '@' : room == 2 ? 'r' : room == 1 ? 'w' : roof < 31 ? '#' : '.';
				}
				std::cout << "[dev]   " << row << std::endl;
			}
			return 0;
		} else if (cmd == "solidmap") {
			// The lighting's map of solid things round the Avatar: the highest
			// solid lift on each tile, in hex ('.' none, '@' the Avatar).
			int radius = 12;
			in >> radius;
			const Light_frame& f  = Light_frame::get();
			const Tile_coord   av = gwin->get_main_actor()->get_tile();
			for (int dy = -radius; dy <= radius && !f.roof_map.empty(); dy++) {
				std::string row;
				for (int dx = -radius; dx <= radius; dx++) {
					const int i = (av.tx + dx - f.roof_tx + c_num_tiles) % c_num_tiles;
					const int j = (av.ty + dy - f.roof_ty + c_num_tiles) % c_num_tiles;
					int       top = -1;
					if (i < Light_frame::roof_map_w && j < Light_frame::roof_map_h) {
						const unsigned char* cell = &f.roof_map[size_t(Light_frame::roof_map_bytes * (j * Light_frame::roof_map_w + i))];
						const int            bits = cell[2] | (cell[3] << 8);
						for (int b = 15; b >= 0 && top < 0; b--) {
							top = (bits >> b) & 1 ? b : -1;
						}
					}
					row += dx == 0 && dy == 0 ? '@' : top < 0 ? '.' : "0123456789abcdef"[top];
				}
				std::cout << "[dev]   " << row << std::endl;
			}
			return 0;
		} else if (cmd == "ordercmp") {
			// ordercmp <path>: the view painted whole twice at the same
			// moment, sorted and painted as Exult did (no order between two
			// things side by side, circles cut where the painter comes into
			// them) and as now; tells how many pixels of the 8-bit image
			// differ and where, the two going to <path>.old.png and
			// <path>.new.png if any do.
			std::string path;
			in >> path;
			auto resort = [&]() {
				const int cx0 = gwin->get_scrolltx() / c_tiles_per_chunk - 2;
				const int cy0 = gwin->get_scrollty() / c_tiles_per_chunk - 2;
				const int cx1 = (gwin->get_scrolltx() + gwin->get_width() / c_tilesize) / c_tiles_per_chunk + 3;
				const int cy1 = (gwin->get_scrollty() + gwin->get_height() / c_tilesize) / c_tiles_per_chunk + 3;
				for (int cy = cy0; cy <= cy1; cy++) {
					for (int cx = cx0; cx <= cx1; cx++) {
						if (Map_chunk* chunk = gwin->get_map()->get_chunk_safely(cx, cy)) {
							chunk->sort_again();
						}
					}
				}
			};
			Image_buffer8* ib = gwin->get_win()->get_ib8();
			auto           grab = [&]() {
                const int                  w = ib->get_width();
                const int                  h = ib->get_height();
                std::vector<unsigned char> out(size_t(w) * h);
                for (int y = 0; y < h; y++) {
                    std::memcpy(&out[size_t(y) * w], ib->get_bits() + size_t(y) * ib->get_line_width(), w);
                }
                return out;
			};
			Game_object::order_beside = false;
			Game_render::plain_order  = true;
			resort();
			gwin->paint();
			const std::vector<unsigned char> before = grab();
			if (SDL_IOStream* dst = SDL_IOFromFile((path + ".old.png").c_str(), "wb")) {
				gwin->get_win()->raw_screenshot(dst);
			}
			Game_object::order_beside = true;
			Game_render::plain_order  = false;
			resort();
			gwin->paint();
			const std::vector<unsigned char> after = grab();
			const int                        w     = ib->get_width();
			int                              count = 0;
			int                              x0 = w, y0 = ib->get_height(), x1 = -1, y1 = -1;
			for (size_t i = 0; i < before.size() && i < after.size(); i++) {
				if (before[i] != after[i]) {
					count++;
					x0 = std::min(x0, int(i % w));
					x1 = std::max(x1, int(i % w));
					y0 = std::min(y0, int(i / w));
					y1 = std::max(y1, int(i / w));
				}
			}
			if (count) {
				if (SDL_IOStream* dst = SDL_IOFromFile((path + ".new.png").c_str(), "wb")) {
					gwin->get_win()->raw_screenshot(dst);
				}
			} else {
				std::remove((path + ".old.png").c_str());
			}
			const Tile_coord t = gwin->get_main_actor()->get_tile();
			std::cout << "[dev] ordercmp at " << t.tx << " " << t.ty << ": " << count << " pixels differ";
			if (count) {
				std::cout << ", within " << x0 << "," << y0 << " to " << x1 << "," << y1;
			}
			std::cout << std::endl;
			return 0;
		} else if (cmd == "order") {
			// order [rule on|off] [circles on|off]: for timing the painter's
			// order in parts: without the order between two side by side,
			// or with circles cut where the painter comes into them, as
			// Exult did.  (Sorted again as things come into view or move:
			// teleport after it.)
			std::string what;
			std::string to;
			while (in >> what >> to) {
				if (what == "rule") {
					Game_object::order_beside = to != "off";
				} else if (what == "circles") {
					Game_render::plain_order = to == "off";
				}
			}
			std::cout << "[dev] order: rule " << (Game_object::order_beside ? "on" : "off") << ", circles "
					  << (Game_render::plain_order ? "off" : "on") << std::endl;
			return 0;
		} else if (cmd == "sway") {
			// sway [off|on|check|hold|clock|<times>]: the trees drawn apart, swaying in
			// the wind (treelayer.h): off (painted the old way, still), on,
			// or how far they sway (1: as made; 0: drawn apart but still);
			// check: whether the picture with the trees put back equals
			// the picture painted the old way.  Alone: what's on their
			// sheet.
			std::string what;
			in >> what;
			if (what == "off" || what == "on") {
				Tree_layer::get().set_off(what == "off");
				gwin->set_all_dirty();
			} else if (what == "check") {
				// (Then everything's painted anew: the trees start afresh.)
				std::string dump;
				in >> dump;
				std::cout << "[dev]   sway check: ";
				Tree_layer::get().check(gwin, std::cout, dump);
				return 0;
			} else if (what == "hold") {
				// hold [dx]: every crown held that far aside (texels),
				// not swaying: a picture that stands still, to compare.
				Light_frame::Tree_sheet& sheet = Light_frame::get().tree_sheet;
				sheet.held = bool(in >> sheet.hold);
				return 0;
			} else if (what == "mesh") {
				// mesh <file>: the meshes the trees are next drawn as,
				// written out (each corner at rest, and how far it's moved).
				in >> Light_frame::get().tree_sheet.dump_mesh;
				gwin->set_all_dirty();
				return 200;
			} else if (what == "bend") {
				// bend: how far the tops of the trees in view are bent
				// just now (texels: least, mean, most), and how hard the
				// weather's tossing them.
				const Light_frame&        f    = Light_frame::get();
				const std::vector<float>& bent = f.tree_sheet.bent;
				float                     lo   = 0;
				float                     hi   = 0;
				float                     sum  = 0;
				for (size_t i = 0; i < bent.size(); i++) {
					lo = i == 0 ? bent[i] : std::min(lo, bent[i]);
					hi = i == 0 ? bent[i] : std::max(hi, bent[i]);
					sum += bent[i];
				}
				std::cout << "[dev]   sway bend: " << bent.size() << " trees " << lo << " " << (bent.empty() ? 0.0f : sum / float(bent.size()))
						  << " " << hi << " wind " << f.tree_wind << std::endl;
				return 0;
			} else if (what == "clock") {
				// clock [seconds]: the shaders' clock held there (alone:
				// runs again), so two pictures can be compared.
				float at = -1.0f;
				in >> at;
				Light_frame::get().tree_sheet.clock = at;
				return 0;
			} else if (!what.empty()) {
				Tree_layer::get().set_sway(float(std::atof(what.c_str())));
			}
			std::cout << "[dev]   ";
			Tree_layer::get().report(std::cout);
			return 0;
		} else if (cmd == "painttime") {
			// painttime [n]: the view painted whole n times (the CPU's part:
			// nothing presented), the average and the least it took; and
			// how many orderings (dependencies) the objects painted have.
			int n = 20;
			in >> n;
			n            = std::max(n, 1);
			double total = 0;
			double least = 1e9;
			for (int i = 0; i < n; i++) {
				const Uint64 t0 = SDL_GetPerformanceCounter();
				gwin->paint();
				const double ms = double(SDL_GetPerformanceCounter() - t0) * 1000.0 / double(SDL_GetPerformanceFrequency());
				total += ms;
				least = std::min(least, ms);
			}
			std::vector<Game_object*> log;
			Game_render::paint_log = &log;
			gwin->paint();
			Game_render::paint_log = nullptr;
			size_t deps = 0;
			size_t off  = 0;
			int    cx;
			int    cy;
			int    cw;
			int    ch;
			gwin->get_win()->get_ib8()->get_clip(cx, cy, cw, ch);
			// (All of the picture, with the margin round the view that the
			// lighting keeps.)
			Image_buffer8* ib8 = gwin->get_win()->get_ib8();
			const int      mx  = (ib8->get_line_width() - ib8->get_width()) / 2;
			const TileRect shown(cx - mx, cy - mx, cw + 2 * mx, ch + 2 * mx);
			for (Game_object* o : log) {
				deps += o->get_dependencies().size();
				off += !gwin->get_shape_rect(o).intersects(shown);
			}
			std::cout << "[dev] painttime: " << total / n << " ms a paint, the least " << least << "; " << log.size()
					  << " things painted, " << deps << " orderings between them; " << off << " of them wholly outside "
					  << shown.x << "," << shown.y << " " << shown.w << "x" << shown.h << std::endl;
			return 0;
		} else if (cmd == "lag") {
			// lag [n]: how far behind (tiles) a companion drawn trailing hurries
			// at a run's pace (a full run levels off a little short of it); 0:
			// they keep up.
			float n = Actor::walk_lag;
			if (in >> n) {
				Actor::walk_lag = std::max(n, 0.0f);
			}
			std::cout << "[dev] lag " << Actor::walk_lag << ": that many tiles back companions hurry at a run's pace (a full run leaves them a little short of it)"
					  << std::endl;
			return 0;
		} else if (cmd == "walksnap") {
			// walksnap on|off: companions drawn in step with the view as it
			// follows the Avatar (off: each rounded to the pixel for itself,
			// as before, for comparing).
			std::string a;
			if (in >> a) {
				Actor::walk_snap = a != "off";
			}
			std::cout << "[dev] walksnap " << (Actor::walk_snap ? "on" : "off") << std::endl;
			return 0;
		} else if (cmd == "walkers") {
			// walkers: the party's tiles, and how far from them each is
			// drawn now (smooth walking: on the way there).
			Actor* party[9];
			const int cnt = gwin->get_party(party, 1);
			std::cout << "[dev] walkers:";
			for (int i = 0; i < cnt; i++) {
				const Tile_coord t = party[i]->get_tile();
				int              dx;
				int              dy;
				party[i]->get_walk_offset(gwin->get_frame_ticks(), dx, dy);
				std::cout << " " << party[i]->get_shapenum() << " at " << t.tx << "," << t.ty << " drawn " << dx << "," << dy
						  << " px off, pace " << party[i]->get_frame_time() << ";";
			}
			std::cout << std::endl;
			return 0;
		} else if (cmd == "stack") {
			// stack [x y] [old]: what's painted over view pixel x, y (by
			// default the middle of the Avatar), in the order painted, and
			// what the sort says of each pair of them; 'old' as Exult
			// ordered them (see ordercmp).
			std::vector<std::string> args;
			for (std::string a; in >> a;) {
				args.push_back(a);
			}
			const bool as_old = !args.empty() && args.back() == "old";
			if (as_old) {
				args.pop_back();
			}
			const TileRect ar = gwin->get_shape_rect(gwin->get_main_actor());
			int            x  = ar.x + ar.w / 2;
			int            y  = ar.y + ar.h / 2;
			if (args.size() >= 2) {
				x = std::atoi(args[0].c_str());
				y = std::atoi(args[1].c_str());
			}
			auto resort = [&]() {
				const int cx0 = gwin->get_scrolltx() / c_tiles_per_chunk - 2;
				const int cy0 = gwin->get_scrollty() / c_tiles_per_chunk - 2;
				const int cx1 = (gwin->get_scrolltx() + gwin->get_width() / c_tilesize) / c_tiles_per_chunk + 3;
				const int cy1 = (gwin->get_scrollty() + gwin->get_height() / c_tilesize) / c_tiles_per_chunk + 3;
				for (int cy = cy0; cy <= cy1; cy++) {
					for (int cx = cx0; cx <= cx1; cx++) {
						if (Map_chunk* chunk = gwin->get_map()->get_chunk_safely(cx, cy)) {
							chunk->sort_again();
						}
					}
				}
			};
			if (as_old) {
				Game_object::order_beside = false;
				Game_render::plain_order  = true;
				resort();
			}
			std::vector<Game_object*> log;
			Game_render::paint_log = &log;
			gwin->paint();
			Game_render::paint_log = nullptr;
			std::vector<Game_object*> here;
			for (Game_object* obj : log) {
				if (gwin->get_shape_rect(obj).has_point(x, y)) {
					here.push_back(obj);
				}
			}
			std::cout << "[dev] stack at " << x << "," << y << (as_old ? " (old order)" : "") << ": " << here.size()
					  << " things, first painted first" << std::endl;
			for (size_t i = 0; i < here.size(); i++) {
				Game_object*      o = here[i];
				const Tile_coord  t = o->get_tile();
				const Shape_info& f = o->get_info();
				const TileRect    r = gwin->get_shape_rect(o);
				std::cout << "  " << i << ": " << o->get_shapenum() << ":" << o->get_framenum() << (o->as_actor() ? " (person)" : "")
						  << " at " << t.tx << "," << t.ty << "," << t.tz << " box " << f.get_3d_xtiles(o->get_framenum()) << "x"
						  << f.get_3d_ytiles(o->get_framenum()) << "x" << f.get_3d_height() << " rect " << r.x << "," << r.y << " "
						  << r.w << "x" << r.h << "; against those before:";
				Ordering_info ord(gwin, o);
				for (size_t j = 0; j < i; j++) {
					const int cmp = Game_object::compare(ord, here[j]);
					std::cout << " " << j << (cmp > 0 ? " after" : cmp < 0 ? " BEFORE" : " none")
							  << (o->get_dependencies().count(here[j]) ? "" : here[j]->get_dependencies().count(o) ? "(dep back)" : "(no dep)");
				}
				std::cout << std::endl;
			}
			if (as_old) {
				Game_object::order_beside = true;
				Game_render::plain_order  = false;
				resort();
			}
			return 0;
		} else if (cmd == "ordercheck") {
			// ordercheck [n]: paints the view whole, noting the order things
			// are painted in, and tells which pairs of things (not people)
			// drawn overlapping are painted the other way round than at the
			// last ordercheck: an order that changes as the view or the
			// people in it move shows as things swapping.  Lists the first n.
			int show = 8;
			in >> show;
			static std::map<Game_object*, int> last;
			std::vector<Game_object*>          log;
			Game_render::paint_log      = &log;
			Game_render::circles        = 0;
			Game_render::biggest_circle = 0;
			gwin->paint();
			Game_render::paint_log = nullptr;
			std::map<Game_object*, int> now;
			for (size_t i = 0; i < log.size(); i++) {
				now[log[i]] = int(i);
			}
			std::vector<Game_object*> objs;
			const TileRect            view(0, 0, gwin->get_width(), gwin->get_height());
			for (const auto& [obj, at] : now) {
				if (!obj->as_actor() && last.count(obj) && gwin->get_shape_rect(obj).intersects(view)) {
					objs.push_back(obj);
				}
			}
			auto name = [&](Game_object* o) {
				const Tile_coord   t = o->get_tile();
				const Shape_info&  f = o->get_info();
				std::ostringstream out;
				out << o->get_shapenum() << ":" << o->get_framenum() << " at " << t.tx << "," << t.ty << "," << t.tz << " ("
					<< f.get_3d_xtiles(o->get_framenum()) << "x" << f.get_3d_ytiles(o->get_framenum()) << "x" << f.get_3d_height()
					<< ")";
				return out.str();
			};
			int overlapping = 0;
			int swapped     = 0;
			for (size_t i = 0; i < objs.size(); i++) {
				const TileRect ri = gwin->get_shape_rect(objs[i]);
				Ordering_info  ord(gwin, objs[i]);
				for (size_t j = i + 1; j < objs.size(); j++) {
					if (!ri.intersects(gwin->get_shape_rect(objs[j]))) {
						continue;
					}
					overlapping++;
					const bool before_now  = now[objs[i]] < now[objs[j]];
					const bool before_last = last[objs[i]] < last[objs[j]];
					if (before_now == before_last) {
						continue;
					}
					if (swapped++ < show) {
						Game_object* first  = before_now ? objs[i] : objs[j];
						Game_object* second = before_now ? objs[j] : objs[i];
						const int    cmp    = Game_object::compare(ord, objs[j]);
						const bool   dep    = first->get_dependencies().count(second) || second->get_dependencies().count(first);
						std::cout << "  swapped: now " << name(first) << " before " << name(second) << "; the sort says "
								  << (cmp == 0 ? "nothing" : (cmp < 0) == (first == objs[i]) ? "so" : "the other way")
								  << (dep ? "" : ", no dependency between them") << std::endl;
					}
				}
			}
			std::cout << "[dev] ordercheck: " << log.size() << " things painted, " << overlapping << " pairs overlapping, " << swapped
					  << " swapped since the last check; " << Game_render::circles << " ordered round in a circle, the most "
					  << Game_render::biggest_circle << " things" << std::endl;
			last = std::move(now);
			return 0;
		} else if (cmd == "sortcheck") {
			// sortcheck [n]: every pair of objects in view drawn overlapping
			// that the painter's sort (Game_object::compare) would order, now,
			// against the order their dependencies (made when they were added
			// to the map) give: 'missing' (none either way), 'reversed'.  Lists
			// the first n of each.
			int show = 8;
			in >> show;
			Terrain&                  terrain = Terrain::get();
			std::vector<Game_object*> objs;
			const int                 cx0 = gwin->get_scrolltx() / c_tiles_per_chunk - 1;
			const int                 cy0 = gwin->get_scrollty() / c_tiles_per_chunk - 1;
			const int                 cx1 = (gwin->get_scrolltx() + gwin->get_width() / c_tilesize) / c_tiles_per_chunk + 2;
			const int                 cy1 = (gwin->get_scrollty() + gwin->get_height() / c_tilesize) / c_tiles_per_chunk + 2;
			const TileRect            view(0, 0, gwin->get_width(), gwin->get_height());
			for (int cy = cy0; cy <= cy1; cy++) {
				for (int cx = cx0; cx <= cx1; cx++) {
					Map_chunk* chunk = gwin->get_map()->get_chunk_safely(cx, cy);
					if (!chunk) {
						continue;
					}
					Nonflat_object_iterator next(chunk);
					Game_object*            obj;
					while ((obj = next.get_next()) != nullptr) {
						if (gwin->get_shape_rect(obj).intersects(view)) {
							objs.push_back(obj);
						}
					}
				}
			}
			// Is 'from' painted after 'to' (through its dependencies)?
			auto after = [](Game_object* from, Game_object* to) {
				std::vector<Game_object*> stack{from};
				std::set<Game_object*>    seen;
				while (!stack.empty() && seen.size() < 4000) {
					Game_object* o = stack.back();
					stack.pop_back();
					for (Game_object* d : o->get_dependencies()) {
						if (d == to) {
							return true;
						}
						if (seen.insert(d).second) {
							stack.push_back(d);
						}
					}
				}
				return false;
			};
			int  pairs    = 0;
			int  missing  = 0;
			int  reversed = 0;
			auto tell     = [&](const char* what, Game_object* a, Game_object* b) {
                const Tile_coord ta = a->get_tile();
                const Tile_coord tb = b->get_tile();
                std::cout << "  " << what << ": " << a->get_shapenum() << ":" << a->get_framenum() << " at " << ta.tx << ","
                          << ta.ty << "," << ta.tz << " land " << terrain.under_object(a) << " before "
                          << b->get_shapenum() << ":" << b->get_framenum() << " at " << tb.tx << "," << tb.ty << "," << tb.tz
                          << " land " << terrain.under_object(b);
                const TileRect ra = gwin->get_shape_rect(a);
                const TileRect rb = gwin->get_shape_rect(b);
                std::cout << "; drawn " << ra.x << "," << ra.y << " " << ra.w << "x" << ra.h << " and " << rb.x << "," << rb.y << " "
                          << rb.w << "x" << rb.h;
                // (Sorted by which tiles, and what the sort says each way round.)
                const Tile_coord sa = gwin->get_sort_tile(a);
                const Tile_coord sb = gwin->get_sort_tile(b);
                Ordering_info    oa(gwin, a);
                Ordering_info    ob(gwin, b);
                std::cout << "; sorted at " << sa.tx << "," << sa.ty << " and " << sb.tx << "," << sb.ty << ", compare "
                          << Game_object::compare(oa, b) << " and back " << Game_object::compare(ob, a) << ", straight dependency "
                          << (b->get_dependencies().count(a) ? "so" : a->get_dependencies().count(b) ? "the other way" : "none")
                          << std::endl;
			};
			std::vector<std::string> lines;
			for (size_t i = 0; i < objs.size(); i++) {
				Ordering_info ord(gwin, objs[i]);
				for (size_t j = i + 1; j < objs.size(); j++) {
					const int cmp = Game_object::compare(ord, objs[j]);
					if (!cmp) {
						continue;
					}
					pairs++;
					Game_object* first  = cmp < 0 ? objs[i] : objs[j];
					Game_object* second = cmp < 0 ? objs[j] : objs[i];
					if (after(second, first)) {
						continue;
					}
					if (after(first, second)) {
						if (reversed++ < show) {
							tell("reversed", first, second);
						}
					} else if (missing++ < show) {
						tell("missing", first, second);
					}
				}
			}
			std::cout << "[dev] sortcheck: " << objs.size() << " objects in view, " << pairs << " pairs ordered, " << missing
					  << " missing, " << reversed << " reversed" << std::endl;
			return 0;
		} else if (cmd == "groundcheck") {
			// groundcheck [r]: every tile within r of the Avatar, from where its
			// middle is drawn back to a tile (as a click on the ground is), on
			// raised land too; counts those that come back wrong, and those the
			// level reading (screen_tile_x/y) gets wrong.
			int radius = 12;
			in >> radius;
			const Tile_coord av    = gwin->get_main_actor()->get_tile();
			int              bad   = 0;
			int              level = 0;
			int              n     = 0;
			for (int dy = -radius; dy <= radius; dy++) {
				for (int dx = -radius; dx <= radius; dx++) {
					const Tile_coord t((av.tx + dx + c_num_tiles) % c_num_tiles, (av.ty + dy + c_num_tiles) % c_num_tiles, 0);
					// Where its middle is drawn (up and left by the land there).
					Terrain&    terrain = Terrain::get();
					const float cx      = (float(t.tx) + 0.5f) * c_tilesize;
					const float cy      = (float(t.ty) + 0.5f) * c_tilesize;
					const float h       = terrain.raised() ? terrain.at_px(cx, cy) : 0.0f;
					const int   x       = int(std::lround(cx - h)) - gwin->get_view_px();
					const int   y       = int(std::lround(cy - h)) - gwin->get_view_py();
					int tx;
					int ty;
					gwin->ground_tile_at(x, y, tx, ty);
					n++;
					if (tx != t.tx || ty != t.ty) {
						if (bad++ < 5) {
							std::cout << "[dev]   " << t.tx << "," << t.ty << " came back as " << tx << "," << ty << std::endl;
						}
					}
					if (gwin->screen_tile_x(x) != t.tx || gwin->screen_tile_y(y) != t.ty) {
						level++;
					}
				}
			}
			std::cout << "[dev] groundcheck: " << bad << " of " << n << " tiles wrong (taken as level: " << level << " wrong)"
					  << std::endl;
			return 0;
		} else if (cmd == "near") {
			// List the kinds of objects within some tiles of the Avatar.
			int radius = 10;
			in >> radius;
			const Tile_coord      av = gwin->get_main_actor()->get_tile();
			std::map<int, int>    counts;
			Game_map*             map = gwin->get_map();
			for (int cy = (av.ty - radius) / c_tiles_per_chunk; cy <= (av.ty + radius) / c_tiles_per_chunk; cy++) {
				for (int cx = (av.tx - radius) / c_tiles_per_chunk; cx <= (av.tx + radius) / c_tiles_per_chunk; cx++) {
					Object_iterator next(map->get_chunk(cx, cy)->get_objects());
					Game_object*    obj;
					while ((obj = next.get_next()) != nullptr) {
						if (obj->get_tile().distance(av) <= radius) {
							counts[obj->get_shapenum()]++;
						}
					}
				}
			}
			for (const auto& [shape, n] : counts) {
				const char* name = get_item_name(shape);
				std::cout << "[dev]   " << n << " x shape " << shape << " '" << (name ? name : "") << "'" << std::endl;
			}
			return 0;
		} else if (cmd == "over") {
			// over [x y]: the objects whose boxes cover a tile (the Avatar's),
			// with the lifts they fill: what the game takes for a roof there.
			const Tile_coord av = gwin->get_main_actor()->get_tile();
			int              tx = av.tx;
			int              ty = av.ty;
			in >> tx >> ty;
			Game_map* map = gwin->get_map();
			for (int cy = (ty - 8) / c_tiles_per_chunk; cy <= (ty + 8) / c_tiles_per_chunk; cy++) {
				for (int cx = (tx - 8) / c_tiles_per_chunk; cx <= (tx + 8) / c_tiles_per_chunk; cx++) {
					Object_iterator next(map->get_chunk(cx, cy)->get_objects());
					Game_object*    obj;
					while ((obj = next.get_next()) != nullptr) {
						const Tile_coord  t    = obj->get_tile();
						const Shape_info& info = obj->get_info();
						const int         fr   = obj->get_framenum();
						if (tx > t.tx || ty > t.ty || tx <= t.tx - info.get_3d_xtiles(fr) || ty <= t.ty - info.get_3d_ytiles(fr)) {
							continue;
						}
						const char* name = get_item_name(obj->get_shapenum());
						std::cout << "[dev]   shape " << obj->get_shapenum() << ":" << fr << " '" << (name ? name : "") << "' at "
								  << t.tx << "," << t.ty << "," << t.tz << " lifts " << t.tz << ".."
								  << t.tz + info.get_3d_height() - 1
								  << (dynamic_cast<const Ireg_game_object*>(obj) != nullptr ? " (movable)" : "") << std::endl;
					}
				}
			}
			std::cout << "[dev]   roof over it at lift " << av.tz << ": "
					  << map->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk)
								 ->is_roof(tx % c_tiles_per_chunk, ty % c_tiles_per_chunk, av.tz)
					  << std::endl;
			return 0;
		} else if (cmd == "find") {
			// Find a shape anywhere on the map (loads the whole map), nearest
			// to the Avatar first.
			int shape = 0;
			int max   = 20;
			in >> shape >> max;
			Game_map*        map = gwin->get_map();
			const Tile_coord av  = gwin->get_main_actor()->get_tile();
			struct Found {
				Tile_coord t;
				int        frame;
				int        dist;
				bool       dungeon;
			};
			std::vector<Found> found;
			for (int cy = 0; cy < c_num_chunks; cy++) {
				for (int cx = 0; cx < c_num_chunks; cx++) {
					map->ensure_chunk_read(cx, cy);
					Object_iterator next(map->get_chunk(cx, cy)->get_objects());
					Game_object*    obj;
					while ((obj = next.get_next()) != nullptr) {
						if (obj->get_shapenum() == shape) {
							const Tile_coord t       = obj->get_tile();
							Map_chunk*       chunk   = map->get_chunk(cx, cy);
							const bool       dungeon = chunk->has_dungeon() && chunk->is_dungeon(obj->get_tx(), obj->get_ty());
							found.push_back({t, obj->get_framenum(), t.distance(av), dungeon});
						}
					}
				}
			}
			std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
				return a.dist < b.dist;
			});
			std::cout << "[dev]   " << found.size() << " of shape " << shape << std::endl;
			for (size_t i = 0; i < found.size() && int(i) < max; i++) {
				std::cout << "[dev]   at " << found[i].t.tx << " " << found[i].t.ty << " " << found[i].t.tz << " frame "
						  << found[i].frame << (found[i].dungeon ? " (dungeon)" : "") << std::endl;
			}
			return 0;
		} else if (cmd == "dense") {
			// Where objects of these shapes are thickest: dense <count> <shape>...
			int max = 10;
			in >> max;
			std::vector<int> shapes;
			int              n;
			while (in >> n) {
				shapes.push_back(n);
			}
			Game_map* map = gwin->get_map();
			struct Patch {
				int cx, cy, count;
			};
			std::vector<Patch> patches;
			for (int cy = 0; cy < c_num_chunks; cy++) {
				for (int cx = 0; cx < c_num_chunks; cx++) {
					map->ensure_chunk_read(cx, cy);
					Map_chunk* chunk = map->get_chunk(cx, cy);
					if (chunk->has_dungeon()) {
						continue;
					}
					Object_iterator next(chunk->get_objects());
					Game_object*    obj;
					int             count = 0;
					while ((obj = next.get_next()) != nullptr) {
						count += std::find(shapes.begin(), shapes.end(), obj->get_shapenum()) != shapes.end();
					}
					if (count) {
						patches.push_back({cx, cy, count});
					}
				}
			}
			// Score each chunk with its neighbours, for big forests.
			std::map<std::pair<int, int>, int> at;
			for (const Patch& p : patches) {
				at[{p.cx, p.cy}] = p.count;
			}
			for (Patch& p : patches) {
				int sum = 0;
				for (int dy = -1; dy <= 1; dy++) {
					for (int dx = -1; dx <= 1; dx++) {
						auto f = at.find({p.cx + dx, p.cy + dy});
						sum += f != at.end() ? f->second : 0;
					}
				}
				p.count = sum;
			}
			std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b) {
				return a.count > b.count;
			});
			for (size_t i = 0; i < patches.size() && int(i) < max; i++) {
				std::cout << "[dev]   at " << patches[i].cx * c_tiles_per_chunk + 8 << " " << patches[i].cy * c_tiles_per_chunk + 8
						  << " (" << patches[i].count << " in 3x3 chunks)" << std::endl;
			}
			return 0;
		} else if (cmd == "findflat") {
			// Where the ground is of a shape: the chunks with most of it.
			int shape = 0;
			int max   = 10;
			in >> shape >> max;
			Game_map* map = gwin->get_map();
			struct Patch {
				int cx, cy, count;
			};
			std::vector<Patch> patches;
			for (int cy = 0; cy < c_num_chunks; cy++) {
				for (int cx = 0; cx < c_num_chunks; cx++) {
					map->ensure_chunk_read(cx, cy);
					Map_chunk* chunk = map->get_chunk(cx, cy);
					int        count = 0;
					for (int ty = 0; ty < c_tiles_per_chunk; ty++) {
						for (int tx = 0; tx < c_tiles_per_chunk; tx++) {
							count += chunk->get_flat(tx, ty).get_shapenum() == shape;
						}
					}
					if (count) {
						patches.push_back({cx, cy, count});
					}
				}
			}
			std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b) {
				return a.count > b.count;
			});
			std::cout << "[dev]   " << patches.size() << " chunks with ground shape " << shape << std::endl;
			for (size_t i = 0; i < patches.size() && int(i) < max; i++) {
				std::cout << "[dev]   at " << patches[i].cx * c_tiles_per_chunk + 8 << " " << patches[i].cy * c_tiles_per_chunk + 8
						  << " (" << patches[i].count << " tiles)" << std::endl;
			}
			return 0;
		} else if (cmd == "lampson") {
			// Light the lamp posts and candles near the screen, as townsfolk
			// do at dusk (Black Gate shapes).
			Game_map* map = gwin->get_map();
			const int cx0 = gwin->get_scrolltx() / c_tiles_per_chunk - 2;
			const int cy0 = gwin->get_scrollty() / c_tiles_per_chunk - 2;
			int       lit = 0;
			for (int j = 0; j < gwin->get_height() / c_chunksize + 5; j++) {
				for (int i = 0; i < gwin->get_width() / c_chunksize + 5; i++) {
					Map_chunk* chunk = map->get_chunk((cx0 + i + c_num_chunks) % c_num_chunks, (cy0 + j + c_num_chunks) % c_num_chunks);
					std::vector<Game_object*> unlit;
					{    // (Done with the list before changing it.)
						Object_iterator next(chunk->get_objects());
						Game_object*    obj;
						while ((obj = next.get_next()) != nullptr) {
							if (obj->get_shapenum() == 889 || obj->get_shapenum() == 336) {
								unlit.push_back(obj);
							}
						}
					}
					for (Game_object* lamp : unlit) {
						const Game_object_shared keep = lamp->shared_from_this();
						const bool               post = lamp->get_shapenum() == 889;
						chunk->remove(lamp);
						lamp->set_shape(post ? 526 : 338);
						chunk->add(lamp);
						// A lamp post's pool of light, as the game's usecode
						// lays it (shape 440, 3 tiles south-east of the post):
						// putting the lamp out looks for it there, and without
						// it the lamp couldn't be put out.
						if (post) {
							const Tile_coord t    = lamp->get_tile();
							const auto       pool = map->create_ireg_object(440, rand() % 8);
							pool->set_invalid();    // (Not in the world yet.)
							pool->set_flag(Obj_flags::okay_to_take);
							pool->move(t.tx + 3, t.ty + 3, t.tz);
						}
						lit++;
					}
				}
			}
			std::cout << "[dev]   lit " << lit << std::endl;
			gwin->paint();
			return 100;
		} else if (cmd == "palette" || cmd == "livepalette") {
			// Print palette entries first..last (day palette, or the one in
			// use: 0-255 RGB).
			int first = 0;
			int last  = 255;
			in >> first >> last;
			const unsigned char* pal = cmd == "palette" ? gwin->get_win()->get_albedo_palette()
														: gwin->get_win()->get_live_palette();
			for (int i = first; pal && i <= last && i < 256; i++) {
				std::cout << "[dev]   " << i << " " << int(pal[3 * i]) << " " << int(pal[3 * i + 1]) << " "
						  << int(pal[3 * i + 2]) << std::endl;
			}
			return 0;
		} else if (cmd == "log") {
			std::string rest;
			std::getline(in, rest);
			std::cout << "[dev]" << rest << std::endl;
			return 0;
		} else if (cmd == "quit") {
			std::cout << "[dev] quitting" << std::endl;
			std::_Exit(0);
		}
		std::cerr << "[dev] unknown command: " << line << std::endl;
		return 0;
	}
}    // namespace

bool Dev_script::active() {
	if (!loaded) {
		load();
	}
	check_inbox();
	return !commands.empty();
}

void Dev_script::tick() {
	static bool running = false;    // Commands can show frames themselves.
	if (track_frames > 0) {
		Game_window* gw = Game_window::get_instance();
		track_frames--;
		int ax = 0;
		int ay = 0;
		if (gw->get_main_actor()) {
			gw->get_shape_location(gw->get_main_actor(), ax, ay);
		}
		// Camera position in world pixels; the Avatar's spot on the screen.
		std::cout << "[track] " << SDL_GetTicks() << " cam " << gw->painted_cam_x << " " << gw->painted_cam_y << " av "
				  << gw->painted_av_x << " " << gw->painted_av_y << " us " << gw->prof_logic << " " << gw->prof_paint << " "
				  << gw->prof_lights << " " << gw->prof_present << " tile "
				  << (gw->get_main_actor() ? gw->get_main_actor()->get_tile().tx : 0) << " frame "
				  << (gw->get_main_actor() ? gw->get_main_actor()->get_framenum() : 0);
		// Where the Avatar and each companion is drawn (screen pixels, on its
		// way between tiles), and its frame: how evenly they walk.
		{
			auto drawn = [&](Actor* a) {
				int x = 0;
				int y = 0;
				gw->get_shape_location(a, x, y);
				std::cout << " " << x << " " << y << " " << a->get_framenum();
			};
			if (gw->get_main_actor()) {
				std::cout << " walk";
				drawn(gw->get_main_actor());
				Party_manager* pm = gw->get_party_man();
				for (int i = 0; i < pm->get_count(); i++) {
					if (Actor* n = gw->get_npc(pm->get_member(i))) {
						drawn(n);
					}
				}
			}
		}
		// What might have made the frame long: superchunks read in, the
		// hills' land made, chunks sorted again (since the last line; ms).
		static int    last_reads   = 0;
		static double last_read_ms = 0;
		static double last_land    = 0;
		static int    last_sorts   = 0;
		static double last_sort_ms = 0;
		const double  land         = Terrain::get().making_ms();
		std::cout << " reads " << Game_map::schunks_read - last_reads << " " << Game_map::schunk_ms - last_read_ms << " land "
				  << land - last_land << " resorts " << Map_chunk::resorts - last_sorts << " " << Map_chunk::resort_ms - last_sort_ms
				  << std::endl;
		last_reads   = Game_map::schunks_read;
		last_read_ms = Game_map::schunk_ms;
		last_land    = land;
		last_sorts   = Map_chunk::resorts;
		last_sort_ms = Map_chunk::resort_ms;
	}
	if (steering) {
		Game_window* gw = Game_window::get_instance();
		if (gw->get_main_actor() && (!gw->is_moving() || gw->get_step_tile_delta() == 1)) {
			gw->start_actor(steer_x, steer_y, steer_speed);
		}
	}
	if (running || !active() || !Game_window::get_instance()->get_main_actor()) {
		return;
	}
	running = true;
	while (!commands.empty() && SDL_GetTicks() >= resume) {
		const std::string cmd = commands.front();
		commands.pop_front();
		resume = SDL_GetTicks() + run(cmd);
	}
	running = false;
}
