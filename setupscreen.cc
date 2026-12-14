/*
 *  setupscreen.cc - The first-start setup: where the games, the music and
 *  the voices are, and a few basic choices.
 *
 *  Copyright (C) 2026 Britannia Relit.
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
 *  The screen is drawn at the display's own resolution with the bundled
 *  Liberation fonts (hdtext), so it works before any game is known: the
 *  game's gumps and fonts are what it helps to find.  Folders come from the
 *  system's folder picker (SDL), from a folder dropped on the window, or
 *  typed into the box.  Whatever is chosen is checked at once, and a
 *  folder holding both games (as GOG installs them) fills both rows.
 */

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "setupscreen.h"

#include "Audio.h"
#include "Configuration.h"
#include "Midi.h"
#include "exceptions.h"
#include "exult.h"
#include "gamewin.h"
#include "hdtext.h"
#include "ibuf8.h"
#include "imagewin.h"
#include "iwin8.h"
#include "modmgr.h"
#include "mouse.h"
#include "screenframe.h"
#include "utils.h"
#include "voiceover.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

std::string get_game_identity(const char* savename, const std::string& title);

namespace {
namespace fs = std::filesystem;

const char* const setup_done_key = "config/disk/setup_done";
const char* const audio_pack_url = "https://exult.info/download.html";

// --------------------------------------------------------------------------
// Looking at folders.

fs::path to_path(const std::string& s) {
	return fs::u8path(s);
}

std::string from_path(const fs::path& p) {
	return p.u8string();
}

std::string lower(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
		return char(std::tolower(c));
	});
	return s;
}

bool is_dir(const std::string& path) {
	std::error_code ec;
	return !path.empty() && fs::is_directory(to_path(path), ec);
}

// Child folders, sorted by name; hidden ones left out.
std::vector<std::string> subdirs(const std::string& dir) {
	std::vector<std::string> out;
	std::error_code          ec;
	fs::directory_iterator   it(to_path(dir), fs::directory_options::skip_permission_denied, ec);
	for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
		std::error_code e2;
		if (!it->is_directory(e2)) {
			continue;
		}
		const std::string name = from_path(it->path().filename());
		if (name.empty() || name[0] == '.' || name[0] == '$') {
			continue;
		}
		out.push_back(from_path(it->path()));
	}
	std::sort(out.begin(), out.end());
	return out;
}

// The lower-cased names of the files in a folder.
std::vector<std::string> file_names(const std::string& dir) {
	std::vector<std::string> out;
	std::error_code          ec;
	fs::directory_iterator   it(to_path(dir), fs::directory_options::skip_permission_denied, ec);
	for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
		std::error_code e2;
		if (it->is_regular_file(e2)) {
			out.push_back(lower(from_path(it->path().filename())));
		}
	}
	return out;
}

std::string parent_of(const std::string& path) {
	return from_path(to_path(path).parent_path());
}

// A game folder is one with STATIC/INITGAME.DAT (any case); its IDENTITY
// names the game.
std::string identity_of(const std::string& dir) {
	const std::string init = dir + "/static/initgame.dat";
	try {
		if (!U7exists(init)) {
			return "";
		}
		std::string id = get_game_identity(init.c_str(), "");
		while (!id.empty() && std::isspace(static_cast<unsigned char>(id.back()))) {
			id.pop_back();
		}
		return id;
	} catch (std::exception&) {
		return "";
	}
}

struct Found_game {
	std::string dir;
	std::string identity;    // ULTIMA7, FORGE, SERPENT ISLE or SILVER SEED.
};

bool is_bg(const std::string& id) {
	return id == "ULTIMA7" || id == "FORGE";
}

bool is_si(const std::string& id) {
	return id == "SERPENT ISLE" || id == "SILVER SEED";
}

// Games in 'root' or below it (a few levels down; a game's own folder isn't
// searched further).
void find_games(const std::string& root, int depth, std::vector<Found_game>& out, int& budget) {
	if (--budget < 0) {
		return;
	}
	const std::string id = identity_of(root);
	if (is_bg(id) || is_si(id)) {
		out.push_back({root, id});
		return;
	}
	if (depth <= 0) {
		return;
	}
	for (const auto& sub : subdirs(root)) {
		find_games(sub, depth - 1, out, budget);
		if (budget < 0) {
			return;
		}
	}
}

std::vector<Found_game> find_games(const std::string& root) {
	std::vector<Found_game> out;
	int                     budget = 3000;
	if (is_dir(root)) {
		find_games(root, 4, out, budget);
	}
	return out;
}

// The best of one game's finds: with its expansion if there is one.
const Found_game* best_of(const std::vector<Found_game>& games, bool bg) {
	const Found_game* best = nullptr;
	for (const auto& g : games) {
		if (bg ? !is_bg(g.identity) : !is_si(g.identity)) {
			continue;
		}
		const bool expansion = g.identity == "FORGE" || g.identity == "SILVER SEED";
		if (!best || (expansion && best->identity != "FORGE" && best->identity != "SILVER SEED")) {
			best = &g;
		}
	}
	return best;
}

std::string game_name(const std::string& id) {
	if (id == "ULTIMA7") {
		return "The Black Gate";
	}
	if (id == "FORGE") {
		return "The Black Gate with The Forge of Virtue";
	}
	if (id == "SERPENT ISLE") {
		return "Serpent Isle";
	}
	if (id == "SILVER SEED") {
		return "Serpent Isle with The Silver Seed";
	}
	return id;
}

// Folders where games are often installed, to fill the rows in on the
// first start.  Only children that look like Ultima are searched.
std::vector<Found_game> scan_usual_places() {
	std::vector<std::string> roots;
	if (const char* base = SDL_GetBasePath()) {
		roots.emplace_back(base);
	}
	std::string home;
	if (const char* h = SDL_GetUserFolder(SDL_FOLDER_HOME)) {
		home = h;
		roots.push_back(home);
		roots.push_back(home + "/GOG Games");
		roots.push_back(home + "/Games");
		roots.push_back(home + "/Documents");
		roots.push_back(home + "/Applications");
	}
	if (is_system_path_defined("<GAMEHOME>")) {
		roots.push_back(get_system_path("<GAMEHOME>"));
	}
#ifdef _WIN32
	for (const char* r :
		 {"C:/GOG Games", "C:/Program Files (x86)/GOG Galaxy/Games", "C:/Program Files/GOG Galaxy/Games", "C:/Program Files (x86)/GOG.com",
		  "C:/Games", "D:/GOG Games", "D:/Games"}) {
		roots.emplace_back(r);
	}
#elif defined(MACOSX)
	roots.emplace_back("/Applications");
#endif
	std::vector<Found_game> out;
	int                     budget = 6000;
	for (const auto& root : roots) {
		if (!is_dir(root)) {
			continue;
		}
		for (const auto& sub : subdirs(root)) {
			const std::string name = lower(from_path(to_path(sub).filename()));
			const bool        looks
					= name.find("ultima") != std::string::npos || name.find("serpent") != std::string::npos
					  || name.find("black") != std::string::npos || name.find("forge") != std::string::npos || name == "u7"
					  || name.rfind("u7", 0) == 0 || name.find("exult") != std::string::npos;
			if (looks) {
				find_games(sub, 5, out, budget);
			}
		}
	}
	return out;
}

bool is_music_file(const std::string& n) {
	// 00bg.ogg .. 99bg.ogg and si01.ogg .. si99.ogg, as in Exult's audio pack.
	if (n.size() != 8 || n.compare(4, 4, ".ogg") != 0) {
		return false;
	}
	return (std::isdigit(static_cast<unsigned char>(n[0])) && std::isdigit(static_cast<unsigned char>(n[1])) && n.compare(2, 2, "bg") == 0)
		   || (n.compare(0, 2, "si") == 0 && std::isdigit(static_cast<unsigned char>(n[2]))
			   && std::isdigit(static_cast<unsigned char>(n[3])));
}

struct Audio_find {
	std::string music_dir, sfx_dir;
	int         bg_tracks = 0, si_tracks = 0;
	bool        sfx_bg = false, sfx_si = false;
};

void count_music(const std::string& dir, int& bg, int& si) {
	bg = si = 0;
	for (const auto& n : file_names(dir)) {
		if (is_music_file(n)) {
			(n[0] == 's' ? si : bg)++;
		}
	}
}

void check_sfx(const std::string& dir, bool& bg, bool& si) {
	bg = si = false;
	for (const auto& n : file_names(dir)) {
		bg = bg || n == "jmsfx.flx" || n == "sqsfxbg.flx";
		si = si || n == "jmsisfx.flx" || n == "sqsfxsi.flx";
	}
}

// The music and the sound effects from Exult's audio pack: the .ogg tracks
// in the folder itself or in a 'music' folder in it (or one level further
// down), the .flx effects beside them or a level up.
Audio_find find_audio(const std::string& root) {
	Audio_find best;
	if (!is_dir(root)) {
		return best;
	}
	std::vector<std::string> candidates{root};
	for (const auto& sub : subdirs(root)) {
		candidates.push_back(sub);
		for (const auto& sub2 : subdirs(sub)) {
			if (lower(from_path(to_path(sub2).filename())) == "music") {
				candidates.push_back(sub2);
			}
		}
	}
	for (const auto& dir : candidates) {
		int bg;
		int si;
		count_music(dir, bg, si);
		if (bg + si > best.bg_tracks + best.si_tracks) {
			best.music_dir = dir;
			best.bg_tracks = bg;
			best.si_tracks = si;
		}
	}
	std::vector<std::string> sfx_places{root};
	if (!best.music_dir.empty()) {
		sfx_places.push_back(best.music_dir);
		sfx_places.push_back(parent_of(best.music_dir));
	}
	for (const auto& sub : subdirs(root)) {
		sfx_places.push_back(sub);
	}
	for (const auto& dir : sfx_places) {
		bool bg;
		bool si;
		check_sfx(dir, bg, si);
		if (int(bg) + int(si) > int(best.sfx_bg) + int(best.sfx_si)) {
			best.sfx_dir = dir;
			best.sfx_bg  = bg;
			best.sfx_si  = si;
		}
	}
	return best;
}

bool is_hex(const std::string& s, size_t from, size_t count) {
	if (s.size() < from + count) {
		return false;
	}
	for (size_t i = from; i < from + count; ++i) {
		if (!std::isxdigit(static_cast<unsigned char>(s[i]))) {
			return false;
		}
	}
	return true;
}

// The voice pack's clips are named after the usecode function and offset
// (009a_0241_0.ogg) or are barks (bark_HHHHHHHH....ogg).
int count_clips(const std::string& dir) {
	int count = 0;
	for (const auto& n : file_names(dir)) {
		if (n.size() > 4 && n.compare(n.size() - 4, 4, ".ogg") == 0
			&& ((is_hex(n, 0, 4) && n[4] == '_' && is_hex(n, 5, 4)) || n.rfind("bark_", 0) == 0)) {
			++count;
		}
	}
	return count;
}

struct Voice_find {
	std::string dir;
	int         clips    = 0;
	bool        ambience = false;
};

Voice_find find_voices(const std::string& root) {
	Voice_find best;
	if (!is_dir(root)) {
		return best;
	}
	std::vector<std::string> candidates{root};
	for (const auto& sub : subdirs(root)) {
		candidates.push_back(sub);
	}
	for (const auto& dir : candidates) {
		const int clips = count_clips(dir);
		if (clips > best.clips) {
			best.dir   = dir;
			best.clips = clips;
		}
	}
	if (!best.dir.empty()) {
		best.ambience = is_dir(best.dir + "/ambient");
	}
	return best;
}

// A long path with its middle left out, so both ends show (a little more
// of the end, where the folder's own name is).
std::string fit_middle(const std::string& text, int size, int room) {
	if (Hd_text::width(text, size) <= room) {
		return text;
	}
	auto lead = [&](size_t i) {    // Back to the start of a UTF-8 character.
		while (i > 0 && i < text.size() && (static_cast<unsigned char>(text[i]) & 0xc0) == 0x80) {
			--i;
		}
		return i;
	};
	for (size_t keep = text.size(); keep > 4; --keep) {
		const size_t      head = lead(keep * 2 / 5);
		const size_t      tail = lead(text.size() - (keep - keep * 2 / 5));
		const std::string s    = text.substr(0, head) + "..." + text.substr(tail);
		if (Hd_text::width(s, size) <= room) {
			return s;
		}
	}
	return Hd_text::fit(text, size, room);
}

std::string with_commas(int n) {
	std::string s = std::to_string(n);
	for (int i = int(s.size()) - 3; i > 0; i -= 3) {
		s.insert(size_t(i), ",");
	}
	return s;
}

// --------------------------------------------------------------------------
// The folder picker answers on its own time (and maybe its own thread).

struct Picker {
	std::mutex  lock;
	bool        open  = false;
	bool        ready = false;
	bool        failed = false;
	int         row   = -1;
	std::string path;
};

Picker picker;

void SDLCALL picker_done(void* userdata, const char* const* filelist, int filter) {
	(void)userdata;
	(void)filter;
	std::lock_guard<std::mutex> hold(picker.lock);
	picker.ready  = true;
	picker.failed = filelist == nullptr;
	picker.path   = filelist && filelist[0] ? filelist[0] : "";
}

// --------------------------------------------------------------------------
// The screen.

enum Row_kind { Row_bg, Row_si, Row_audio, Row_voices, Num_rows };

enum State { Unset, Good, Problem };

struct Row {
	std::string path;     // As shown in the box.
	State       state = Unset;
	std::string status;
	bool        touched = false;    // Changed by the player.
};

enum Option { Opt_display, Opt_voices, Opt_music, Opt_lighting, Num_options };

// Widget ids.
enum {
	Id_none   = 0,
	Id_quit   = 1,
	Id_next   = 2,
	Id_back   = 3,
	Id_start  = 4,
	Id_box    = 100,    // + row
	Id_choose = 200,    // + row
	Id_clear  = 300,    // + row
	Id_link   = 400,    // + row
	Id_option = 500     // + option * 2 + choice
};

const uint32 c_back_top    = 0xff161c27;
const uint32 c_back_bottom = 0xff0a0c10;
const uint32 c_panel       = 0xf01a202b;
const uint32 c_panel_edge  = 0xff2c3646;
const uint32 c_ivory       = 0xffefe7d6;
const uint32 c_muted       = 0xff9b9586;
const uint32 c_faint       = 0xff626a76;
const uint32 c_gold        = 0xffd9b25f;
const uint32 c_good        = 0xff79cc84;
const uint32 c_problem     = 0xffe3a14c;
const uint32 c_field       = 0xff0f141b;
const uint32 c_field_edge  = 0xff38445a;
const uint32 c_button      = 0xff2a3445;
const uint32 c_button_hot  = 0xff36435a;
const uint32 c_primary     = 0xffc69a41;
const uint32 c_primary_hot = 0xffdcb259;
const uint32 c_dark_text   = 0xff1b1508;
const uint32 c_disabled    = 0xff212833;

struct Hit {
	int  id;
	int  x, y, w, h;
	bool enabled;
};

class Setup {
public:
	Setup(Game_window* gw, bool first) : gwin(gw), first_run(first) {}

	bool run();

private:
	Game_window* gwin;
	bool         first_run;
	int          page = 0;
	Row          rows[Num_rows];
	// What the rows found.
	std::string bg_key = "blackgate", si_key = "serpentisle";
	Found_game  bg, si;
	Audio_find  audio;
	Voice_find  voices;
	// Basics: the choice made (0 = first segment) per option.
	int  choice[Num_options] = {0, 0, 0, 0};
	bool lighting_at_start   = true;
	// Interaction.
	std::vector<Hit> hits;
	int              hover = Id_none, pressed = Id_none, focus = Id_none;
	int              editing = -1;
	std::string      edit_text;
	bool             dirty   = true;
	bool             caret   = true;
	Uint64           blink   = 0;
	bool             done    = false;
	bool             saved   = false;
	// The overlay.
	int   layer = -1, layer_w = 0, layer_h = 0;
	float ratio_x = 1, ratio_y = 1;
	float scale   = 1;

	int px(float v) const {
		return int(std::lround(v * scale));
	}

	void load();
	void check_game(int r, const std::string& path, bool fill_other);
	void check_audio(const std::string& path);
	void check_voices(const std::string& path);
	void check_row(int r, const std::string& path);
	void take_folder(const std::string& path, int row);
	void choose(int r);
	void begin_edit(int r);
	void end_edit(bool keep);
	void activate(int id);
	void save();
	bool any_game() const {
		return rows[Row_bg].state == Good || rows[Row_si].state == Good;
	}
	bool option_enabled(int o) const {
		if (o == Opt_voices) {
			return rows[Row_voices].state == Good;
		}
		if (o == Opt_music) {
			return rows[Row_audio].state == Good && audio.bg_tracks + audio.si_tracks > 0;
		}
		return true;
	}

	void handle(const SDL_Event& event);
	void key(const SDL_KeyboardEvent& k);
	void move_focus(int step);
	int  hit_at(int x, int y) const;
	bool paint();
	void draw(Hd_text::Canvas& c, uint32* pixels);
	int  draw_page(Hd_text::Canvas& c, int which, int x, int y, int w);
	int  draw_folders(Hd_text::Canvas& c, int x, int y, int w);
	int  draw_basics(Hd_text::Canvas& c, int x, int y, int w);
	void button(Hd_text::Canvas& c, int id, const std::string& label, int x, int y, int w, int h, bool primary, bool enabled);
	int  button_width(const std::string& label, bool small) const;
	int  wrap(Hd_text::Canvas& c, const std::string& text, int x, int y, int w, int size, uint32 colour, Hd_text::Face face);
	void ring(Hd_text::Canvas& c, int x, int y, int w, int h, int radius);
};

// ---- State.

void Setup::load() {
	// The games: the folders the config names, or where Exult looks by default.
	auto from_config = [](const char* const* keys, std::string& bound, Found_game& found) {
		for (int i = 0; keys[i]; ++i) {
			std::string path;
			config->value(std::string("config/disk/game/") + keys[i] + "/path", path, "");
			if (path.empty() && is_system_path_defined("<GAMEHOME>")) {
				path = get_system_path("<GAMEHOME>") + "/" + keys[i];
			}
			const std::string id = identity_of(path);
			if (!id.empty()) {
				bound = keys[i];
				found = {path, id};
				return true;
			}
		}
		return false;
	};
	const char* const bg_keys[] = {"blackgate", "forgeofvirtue", nullptr};
	const char* const si_keys[] = {"serpentisle", "silverseed", nullptr};
	const bool        have_bg   = from_config(bg_keys, bg_key, bg);
	const bool        have_si   = from_config(si_keys, si_key, si);
	if (have_bg) {
		check_game(Row_bg, bg.dir, false);
	}
	if (have_si) {
		check_game(Row_si, si.dir, false);
	}
	if (!have_bg || !have_si) {
		const auto found = scan_usual_places();
		if (const Found_game* g = have_bg ? nullptr : best_of(found, true)) {
			check_game(Row_bg, g->dir, false);
			rows[Row_bg].touched = true;
		}
		if (const Found_game* g = have_si ? nullptr : best_of(found, false)) {
			check_game(Row_si, g->dir, false);
			rows[Row_si].touched = true;
		}
	}
	if (rows[Row_bg].state == Unset) {
		check_game(Row_bg, "", false);
	}
	if (rows[Row_si].state == Unset) {
		check_game(Row_si, "", false);
	}

	// Music and sound effects.
	std::string music;
	config->value("config/disk/music_path", music, "");
	if (music.empty()) {
		music = get_system_path("<DATA>/music");
	}
	check_audio(is_dir(music) ? music : "");
	if (rows[Row_audio].state == Good && lower(from_path(to_path(audio.music_dir).filename())) == "music") {
		// Show the pack's folder, not its music folder.
		const std::string up = parent_of(audio.music_dir);
		const Audio_find  a  = find_audio(up);
		if (a.bg_tracks + a.si_tracks == audio.bg_tracks + audio.si_tracks && int(a.sfx_bg) + int(a.sfx_si) >= int(audio.sfx_bg) + int(audio.sfx_si)) {
			check_audio(up);
		}
	}

	// Voices.
	std::string voice;
	config->value("config/audio/speech/voiceover_path", voice, "");
	if (voice.empty()) {
		voice = get_system_path("<DATA>/voice/blackgate");
	} else {
		voice = get_system_path(voice);
	}
	check_voices(is_dir(voice) ? voice : "");

	// Basics.
	std::string s;
	choice[Opt_display] = gwin->get_win()->is_fullscreen() ? 1 : 0;
	config->value("config/audio/speech/voiceover", s, "yes");
	choice[Opt_voices] = s == "no" ? 1 : 0;
	config->value("config/audio/midi/use_oggs", s, "no");
	// On a first start with music to play, play it.
	choice[Opt_music] = (s == "yes" || (first_run && option_enabled(Opt_music))) ? 0 : 1;
	config->value("config/video/hd_lighting", s, "yes");
	lighting_at_start     = s == "yes" || s == "1";
	choice[Opt_lighting]  = lighting_at_start ? 0 : 1;
}

void Setup::check_game(int r, const std::string& path, bool fill_other) {
	Row&       row  = rows[r];
	const bool want = r == Row_bg;
	row.path        = path;
	if (path.empty()) {
		row.state  = Unset;
		row.status = want ? "Not set. Needed to play The Black Gate." : "Not set. Needed to play Serpent Isle.";
		(want ? bg : si) = {};
		return;
	}
	const auto        games = find_games(path);
	const Found_game* mine  = best_of(games, want);
	const Found_game* other = best_of(games, !want);
	const int         o     = want ? Row_si : Row_bg;
	if (other && fill_other && rows[o].state != Good) {
		check_game(o, other->dir, false);
		rows[o].touched = true;
	}
	if (mine) {
		(want ? bg : si) = *mine;
		row.path         = mine->dir;
		row.state        = Good;
		row.status       = "Found " + game_name(mine->identity) + ".";
		return;
	}
	(want ? bg : si) = {};
	row.state        = Problem;
	if (other) {
		row.status = std::string("This folder has ") + (want ? "Serpent Isle" : "The Black Gate") + ", not " + (want ? "The Black Gate" : "Serpent Isle") + ".";
	} else if (!is_dir(path)) {
		row.status = "There is no folder here.";
	} else {
		row.status = "No Ultima VII files here. Choose the game's folder (the one with STATIC in it) or a folder above it.";
	}
}

void Setup::check_audio(const std::string& path) {
	Row& row = rows[Row_audio];
	row.path = path;
	audio    = {};
	if (path.empty()) {
		row.state  = Unset;
		row.status = "Not set. The games' own MIDI music and sounds will play.";
		return;
	}
	audio = find_audio(path);
	if (audio.bg_tracks + audio.si_tracks == 0 && !audio.sfx_bg && !audio.sfx_si) {
		row.state  = Problem;
		row.status = is_dir(path) ? "No music or sound effects here. Exult's audio pack has .ogg tracks and .flx sound effects."
								  : "There is no folder here.";
		return;
	}
	row.state = Good;
	std::string s;
	if (audio.bg_tracks + audio.si_tracks) {
		s = "Music: ";
		if (audio.bg_tracks) {
			s += std::to_string(audio.bg_tracks) + " tracks for The Black Gate";
		}
		if (audio.si_tracks) {
			s += std::string(audio.bg_tracks ? ", " : "") + std::to_string(audio.si_tracks) + " for Serpent Isle";
		}
		s += ".";
	} else {
		s = "No music tracks.";
	}
	if (audio.sfx_bg || audio.sfx_si) {
		s += audio.sfx_bg && audio.sfx_si ? " Sound effects for both games." : audio.sfx_bg ? " Sound effects for The Black Gate." : " Sound effects for Serpent Isle.";
	}
	row.status = s;
}

void Setup::check_voices(const std::string& path) {
	Row& row = rows[Row_voices];
	row.path = path;
	voices   = {};
	if (path.empty()) {
		row.state  = Unset;
		row.status = "Not set (optional). The voice tool makes these from your own copy of the game.";
		return;
	}
	voices = find_voices(path);
	if (!voices.clips) {
		row.state  = Problem;
		row.status = is_dir(path) ? "No voice clips here. Choose the folder the voice tool made (files like 009a_0241_0.ogg)."
								  : "There is no folder here.";
		return;
	}
	row.path   = voices.dir;
	row.state  = Good;
	row.status = with_commas(voices.clips) + " spoken lines" + (voices.ambience ? ", with ambience." : ".");
}

void Setup::check_row(int r, const std::string& path) {
	rows[r].touched = true;
	switch (r) {
	case Row_bg:
	case Row_si:
		check_game(r, path, true);
		break;
	case Row_audio:
		check_audio(path);
		if (rows[Row_audio].state == Good && audio.bg_tracks + audio.si_tracks) {
			choice[Opt_music] = 0;
		}
		break;
	case Row_voices:
		check_voices(path);
		break;
	}
	dirty = true;
}

// A folder from the picker (for 'row') or dropped on the window (row -1:
// whatever it holds decides where it goes).
void Setup::take_folder(const std::string& given, int row) {
	std::string path = given;
	while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) {
		path.pop_back();
	}
	std::error_code ec;
	if (!path.empty() && fs::is_regular_file(to_path(path), ec)) {
		path = parent_of(path);    // A file (dropped, say): its folder.
	}
	if (row >= 0) {
		check_row(row, path);
		return;
	}
	const auto games = find_games(path);
	if (best_of(games, true)) {
		check_row(Row_bg, path);
	} else if (best_of(games, false)) {
		check_row(Row_si, path);
	} else if (find_voices(path).clips) {
		check_row(Row_voices, path);
	} else {
		const Audio_find a = find_audio(path);
		if (a.bg_tracks + a.si_tracks || a.sfx_bg || a.sfx_si) {
			check_row(Row_audio, path);
		}
	}
	page = 0;
	dirty = true;
}

void Setup::choose(int r) {
	{
		std::lock_guard<std::mutex> hold(picker.lock);
		if (picker.open) {
			return;
		}
		picker.open  = true;
		picker.ready = false;
		picker.row   = r;
	}
	std::string start = rows[r].path;
	if (!is_dir(start)) {
		const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME);
		start            = home ? home : "";
	}
	SDL_ShowOpenFolderDialog(picker_done, nullptr, gwin->get_win()->get_screen_window(), start.empty() ? nullptr : start.c_str(), false);
}

void Setup::begin_edit(int r) {
	if (editing >= 0) {
		end_edit(true);
	}
	editing   = r;
	edit_text = rows[r].path;
	focus     = Id_box + r;
	caret     = true;
	blink     = SDL_GetTicks();
	SDL_StartTextInput(gwin->get_win()->get_screen_window());
	dirty = true;
}

void Setup::end_edit(bool keep) {
	if (editing < 0) {
		return;
	}
	const int r = editing;
	editing     = -1;
	SDL_StopTextInput(gwin->get_win()->get_screen_window());
	if (keep && edit_text != rows[r].path) {
		take_folder(edit_text, r);
	}
	dirty = true;
}

void Setup::activate(int id) {
	if (id >= Id_box && id < Id_box + Num_rows) {
		begin_edit(id - Id_box);
	} else if (id >= Id_choose && id < Id_choose + Num_rows) {
		end_edit(true);
		choose(id - Id_choose);
	} else if (id >= Id_clear && id < Id_clear + Num_rows) {
		end_edit(false);
		check_row(id - Id_clear, "");
	} else if (id >= Id_link && id < Id_link + Num_rows) {
		SDL_OpenURL(audio_pack_url);
	} else if (id >= Id_option && id < Id_option + 2 * Num_options) {
		const int o = (id - Id_option) / 2;
		const int c = (id - Id_option) % 2;
		if (!option_enabled(o) || choice[o] == c) {
			return;
		}
		choice[o] = c;
		if (o == Opt_display && c != (gwin->get_win()->is_fullscreen() ? 1 : 0)) {
			setup_video(c == 1, TOGGLE_FULLSCREEN);
			config->set("config/video/fullscreen", c == 1 ? "yes" : "no", false);
		}
	} else if (id == Id_quit) {
		if (first_run) {
			throw quit_exception();
		}
		done = true;
	} else if (id == Id_next) {
		end_edit(true);
		if (any_game()) {
			page  = 1;
			focus = Id_none;
		}
	} else if (id == Id_back) {
		page  = 0;
		focus = Id_none;
	} else if (id == Id_start) {
		save();
		saved = true;
		done  = true;
	}
	dirty = true;
}

// The same folder (however it's spelled)?
bool same_dir(const std::string& a, const std::string& b) {
	std::error_code ec;
	return !a.empty() && !b.empty() && fs::equivalent(to_path(a), to_path(b), ec);
}

// Set a folder, or leave the setting out when the folder is Exult's own
// default: that is inside the install, which can move (an AppImage is
// mounted somewhere new on each start).
void set_dir(const std::string& key, const std::string& dir, const std::string& default_dir) {
	if (same_dir(dir, default_dir)) {
		config->remove(key, false);
	} else {
		config->set(key, dir, false);
	}
}

void Setup::save() {
	auto set_game = [](const std::string& key, const Row& row, const Found_game& found) {
		const std::string base = "config/disk/game/" + key;
		if (row.state == Good) {
			std::string old;
			config->value(base + "/path", old, "");
			const std::string home = is_system_path_defined("<GAMEHOME>") ? get_system_path("<GAMEHOME>") + "/" + key : "";
			if (old != found.dir && !(old.empty() && same_dir(found.dir, home))) {
				config->set(base + "/path", found.dir, false);
			}
		} else if (row.state == Unset && row.touched) {
			config->remove(base + "/path", false);
		}
	};
	set_game(bg_key, rows[Row_bg], bg);
	set_game(si_key, rows[Row_si], si);

	if (rows[Row_audio].touched || first_run) {
		if (rows[Row_audio].state == Good) {
			if (audio.bg_tracks + audio.si_tracks) {
				set_dir("config/disk/music_path", audio.music_dir, get_system_path("<DATA>/music"));
			}
			if (audio.sfx_bg || audio.sfx_si) {
				set_dir("config/disk/sfx_path", audio.sfx_dir, get_system_path("<DATA>"));
			}
		} else if (rows[Row_audio].state == Unset && rows[Row_audio].touched) {
			config->remove("config/disk/music_path", false);
			config->remove("config/disk/sfx_path", false);
		}
	}
	if (rows[Row_voices].state == Good) {
		set_dir("config/audio/speech/voiceover_path", voices.dir, get_system_path("<DATA>/voice/blackgate"));
	} else if (rows[Row_voices].state == Unset && rows[Row_voices].touched) {
		config->remove("config/audio/speech/voiceover_path", false);
	}

	if (option_enabled(Opt_voices)) {
		config->set("config/audio/speech/voiceover", choice[Opt_voices] == 0 ? "yes" : "no", false);
	}
	if (option_enabled(Opt_music)) {
		const bool on = choice[Opt_music] == 0;
		Audio*     a  = Audio::get_ptr();
		if (MyMidiPlayer* midi = a ? a->get_midi() : nullptr) {
			std::string driver;
			config->value("config/audio/midi/driver", driver, "default");
			midi->set_midi_driver(driver, on);
		}
		config->set("config/audio/midi/use_oggs", on ? "yes" : "no", false);
	}
	config->set("config/video/hd_lighting", choice[Opt_lighting] == 0 ? "yes" : "no", false);
	config->set(setup_done_key, "yes", false);
	config->write_back();

	// Use the new places now.
	std::string path;
	config->value("config/disk/music_path", path, get_system_path("<DATA>/music").c_str());
	add_system_path("<MUSIC>", path);
	config->value("config/disk/sfx_path", path, "");
	if (!path.empty()) {
		add_system_path("<SFX>", path);
	}
	Voice_over::get().reload_config();
	delete gamemanager;
	gamemanager = new GameManager();
}

// ---- Input.

int Setup::hit_at(int x, int y) const {
	for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
		if (x >= it->x && y >= it->y && x < it->x + it->w && y < it->y + it->h) {
			return it->enabled ? it->id : Id_none;
		}
	}
	return Id_none;
}

void Setup::move_focus(int step) {
	std::vector<int> ids;
	for (const auto& h : hits) {
		if (h.enabled && (h.id < Id_option || (h.id - Id_option) % 2 == choice[(h.id - Id_option) / 2])) {
			ids.push_back(h.id);
		}
	}
	if (ids.empty()) {
		return;
	}
	auto it = std::find(ids.begin(), ids.end(), focus);
	int  i  = it == ids.end() ? (step > 0 ? -1 : 0) : int(it - ids.begin());
	i       = (i + step + int(ids.size())) % int(ids.size());
	focus   = ids[size_t(i)];
	dirty   = true;
}

void Setup::key(const SDL_KeyboardEvent& k) {
	const bool command = (k.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
	if ((k.key == SDLK_Q || k.key == SDLK_X) && (k.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI))) {
		throw quit_exception();
	}
	if (editing >= 0) {
		switch (k.key) {
		case SDLK_RETURN:
		case SDLK_KP_ENTER:
			end_edit(true);
			focus = Id_none;    // So the next Enter goes on.
			break;
		case SDLK_TAB:
			end_edit(true);
			move_focus((k.mod & SDL_KMOD_SHIFT) ? -1 : 1);
			break;
		case SDLK_ESCAPE:
			end_edit(false);
			break;
		case SDLK_BACKSPACE:
			while (!edit_text.empty() && (static_cast<unsigned char>(edit_text.back()) & 0xc0) == 0x80) {
				edit_text.pop_back();
			}
			if (!edit_text.empty()) {
				edit_text.pop_back();
			}
			break;
		case SDLK_V:
			if (command) {
				if (char* clip = SDL_GetClipboardText()) {
					std::string add = clip;
					SDL_free(clip);
					add.erase(std::remove_if(add.begin(), add.end(), [](char c) { return c == '\n' || c == '\r'; }), add.end());
					edit_text += add;
				}
			}
			break;
		case SDLK_U:
			if (command) {
				edit_text.clear();
			}
			break;
		default:
			break;
		}
		caret = true;
		blink = SDL_GetTicks();
		dirty = true;
		return;
	}
	switch (k.key) {
	case SDLK_TAB:
		move_focus((k.mod & SDL_KMOD_SHIFT) ? -1 : 1);
		break;
	case SDLK_RETURN:
	case SDLK_KP_ENTER:
	case SDLK_SPACE:
		if (focus != Id_none) {
			activate(focus);
		} else if (k.key != SDLK_SPACE) {
			activate(page == 0 ? Id_next : Id_start);
		}
		break;
	case SDLK_LEFT:
	case SDLK_RIGHT:
		if (focus >= Id_option) {
			const int o = (focus - Id_option) / 2;
			const int c = k.key == SDLK_LEFT ? 0 : 1;
			activate(Id_option + o * 2 + c);
			focus = Id_option + o * 2 + choice[o];
		}
		break;
	case SDLK_ESCAPE:
		if (page == 1) {
			activate(Id_back);
		} else if (!first_run) {
			done = true;
		}
		break;
	default:
		break;
	}
	dirty = true;
}

void Setup::handle(const SDL_Event& event) {
	switch (event.type) {
	case SDL_EVENT_QUIT:
		throw quit_exception();
	case SDL_EVENT_MOUSE_MOTION: {
		const int h = hit_at(int(event.motion.x * ratio_x), int(event.motion.y * ratio_y));
		if (h != hover) {
			hover = h;
			dirty = true;
		}
		break;
	}
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
		if (event.button.button == SDL_BUTTON_LEFT) {
			pressed = hit_at(int(event.button.x * ratio_x), int(event.button.y * ratio_y));
			if (editing >= 0 && pressed != Id_box + editing) {
				end_edit(true);
			}
			dirty = true;
		}
		break;
	case SDL_EVENT_MOUSE_BUTTON_UP:
		if (event.button.button == SDL_BUTTON_LEFT) {
			const int h = hit_at(int(event.button.x * ratio_x), int(event.button.y * ratio_y));
			const int p = pressed;
			pressed     = Id_none;
			if (h != Id_none && h == p) {
				focus = h;
				activate(h);
			}
			dirty = true;
		}
		break;
	case SDL_EVENT_KEY_DOWN:
		key(event.key);
		break;
	case SDL_EVENT_TEXT_INPUT:
		if (editing >= 0) {
			edit_text += event.text.text;
			caret = true;
			blink = SDL_GetTicks();
			dirty = true;
		}
		break;
	case SDL_EVENT_DROP_FILE:
		if (event.drop.data) {
			end_edit(false);
			take_folder(event.drop.data, -1);
		}
		break;
	default:
		if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) {
			dirty = true;
		}
		break;
	}
}

// ---- Drawing.

int Setup::wrap(Hd_text::Canvas& c, const std::string& text, int x, int y, int w, int size, uint32 colour, Hd_text::Face face) {
	const int   line_h = int(size * 1.35f);
	std::string line;
	size_t      i = 0;
	auto        flush = [&]() {
        c.text(line, x, y, size, colour, face);
        y += line_h;
        line.clear();
	};
	while (i < text.size()) {
		size_t      j    = text.find(' ', i);
		std::string word = text.substr(i, j == std::string::npos ? std::string::npos : j - i);
		i                = j == std::string::npos ? text.size() : j + 1;
		const std::string tryline = line.empty() ? word : line + " " + word;
		if (!line.empty() && Hd_text::width(tryline, size, face) > w) {
			flush();
			line = word;
		} else {
			line = tryline;
		}
	}
	if (!line.empty()) {
		flush();
	}
	return y;
}

void Setup::ring(Hd_text::Canvas& c, int x, int y, int w, int h, int radius) {
	const int t = std::max(2, px(2));
	c.rect(x - t, y - t, w + 2 * t, h + 2 * t, c_gold, radius + t);
}

int Setup::button_width(const std::string& label, bool small) const {
	return Hd_text::width(label, px(small ? 15 : 17), Hd_text::bold) + px(small ? 26 : 40);
}

void Setup::button(Hd_text::Canvas& c, int id, const std::string& label, int x, int y, int w, int h, bool primary, bool enabled) {
	const int  radius = px(7);
	const bool hot    = enabled && (hover == id || pressed == id);
	if (enabled && focus == id) {
		ring(c, x, y, w, h, radius);
	}
	const uint32 fill = !enabled ? c_disabled : primary ? (hot ? c_primary_hot : c_primary) : (hot ? c_button_hot : c_button);
	c.rect(x, y, w, h, fill, radius);
	const int    size = std::max(8, int(h * 0.42f));
	const uint32 ink  = !enabled ? c_faint : primary ? c_dark_text : c_ivory;
	const int    tw   = Hd_text::width(label, size, Hd_text::bold);
	c.text(label, x + (w - tw) / 2, y + (h - int(size * 1.15f)) / 2, size, ink, Hd_text::bold);
	hits.push_back({id, x, y, w, h, enabled});
}

int Setup::draw_folders(Hd_text::Canvas& c, int x, int y, int w) {
	static const char* const labels[Num_rows] = {
			"Ultima VII: The Black Gate", "Ultima VII Part Two: Serpent Isle", "Music and sound effects (Exult audio pack)", "Voices"};
	const int label_size = px(18);
	const int box_h      = px(36);
	const int text_size  = px(15);
	const int gap        = px(10);
	for (int r = 0; r < Num_rows; ++r) {
		const Row& row = rows[r];
		c.text(labels[r], x, y, label_size, c_ivory, Hd_text::bold);
		if (r == Row_bg) {
			const int lw = Hd_text::width(labels[r], label_size, Hd_text::bold);
			c.text("   (one of the two games is needed)", x + lw, y + px(3), px(14), c_faint, Hd_text::body);
		} else if (r == Row_audio || r == Row_voices) {
			const int lw = Hd_text::width(labels[r], label_size, Hd_text::bold);
			c.text("   (optional)", x + lw, y + px(3), px(14), c_faint, Hd_text::body);
		}
		y += int(label_size * 1.45f);

		// Buttons on the right of the box (drawn right to left; the hits
		// are put back in reading order for Tab below).
		const size_t first_hit = hits.size();
		const std::string choose_label = "Choose...";
		const std::string clear_label  = "Clear";
		const std::string link_label   = "Download page";
		const bool        has_link     = r == Row_audio;
		int               bx           = x + w;
		const int         clear_w      = button_width(clear_label, true);
		bx -= clear_w;
		button(c, Id_clear + r, clear_label, bx, y, clear_w, box_h, false, !row.path.empty() || editing == r);
		const int choose_w = button_width(choose_label, true);
		bx -= choose_w + gap;
		button(c, Id_choose + r, choose_label, bx, y, choose_w, box_h, false, true);
		if (has_link) {
			const int link_w = button_width(link_label, true);
			bx -= link_w + gap;
			button(c, Id_link + r, link_label, bx, y, link_w, box_h, false, true);
		}
		const int box_w  = bx - gap - x;
		const int radius = px(6);
		const int box_id = Id_box + r;
		if (editing == r || focus == box_id) {
			ring(c, x, y, box_w, box_h, radius);
		}
		c.rect(x, y, box_w, box_h, (hover == box_id && editing != r) ? c_field_edge : c_panel_edge, radius);
		const int edge = std::max(1, px(1));
		c.rect(x + edge, y + edge, box_w - 2 * edge, box_h - 2 * edge, c_field, std::max(0, radius - edge));
		const int   tx    = x + px(12);
		const int   ty    = y + (box_h - int(text_size * 1.15f)) / 2;
		const int   room  = box_w - px(24);
		if (editing == r) {
			// Show the end of a long path while typing.
			std::string shown = edit_text;
			while (!shown.empty() && Hd_text::width(shown, text_size) > room - px(4)) {
				size_t cut = 1;
				while (cut < shown.size() && (static_cast<unsigned char>(shown[cut]) & 0xc0) == 0x80) {
					++cut;
				}
				shown.erase(0, cut);
			}
			c.text(shown, tx, ty, text_size, c_ivory);
			if (caret) {
				const int cx = tx + Hd_text::width(shown, text_size) + px(1);
				c.rect(cx, y + px(8), std::max(1, px(2)), box_h - px(16), c_gold);
			}
		} else if (row.path.empty()) {
			c.text("Click to type a folder, or choose one", tx, ty, text_size, c_faint);
		} else {
			c.text(fit_middle(row.path, text_size, room), tx, ty, text_size, c_ivory);
		}
		hits.push_back({box_id, x, y, box_w, box_h, true});
		std::stable_sort(hits.begin() + long(first_hit), hits.end(), [](const Hit& a, const Hit& b) {
			return a.x < b.x;
		});
		y += box_h + px(8);

		// The status line.
		const int    dot    = px(10);
		const uint32 colour = row.state == Good ? c_good : row.state == Problem ? c_problem : c_faint;
		c.rect(x + px(2), y + px(5), dot, dot, colour, dot / 2);
		y = wrap(c, row.status, x + dot + px(12), y, w - dot - px(12), px(14), row.state == Unset ? c_muted : colour, Hd_text::body);
		y += px(14);
	}
	return y;
}

int Setup::draw_basics(Hd_text::Canvas& c, int x, int y, int w) {
	struct Option_text {
		const char* label;
		const char* first;
		const char* second;
		const char* note;
	};
	const Option_text options[Num_options] = {
			{"Display", "Window", "Fullscreen", "Alt+Enter switches at any time."},
			{"Voices", "On", "Off", "Spoken dialogue from your voice pack."},
			{"Digital music", "On", "Off", "The recorded soundtrack from the audio pack instead of MIDI."},
			{"HD lighting", "On", "Off", "Sun, lamp and torch light with shadows. Turn it off on very old graphics cards."},
	};
	const int seg_w = px(150);
	const int seg_h = px(38);
	for (int o = 0; o < Num_options; ++o) {
		const bool  enabled = option_enabled(o);
		std::string note    = options[o].note;
		if (o == Opt_voices && !enabled) {
			note = "No voice pack chosen (step 1).";
		} else if (o == Opt_music && !enabled) {
			note = "No music tracks chosen (step 1).";
		} else if (o == Opt_lighting && (choice[o] == 0) != lighting_at_start) {
			note += " This takes effect the next time you start.";
		}
		const int top = y;
		c.text(options[o].label, x, y, px(18), enabled ? c_ivory : c_faint, Hd_text::bold);
		y = wrap(c, note, x, y + int(px(18) * 1.45f), w - 2 * seg_w - px(30), px(14), enabled ? c_muted : c_faint, Hd_text::body);
		// Two segments on the right.
		const int sx = x + w - 2 * seg_w;
		const int sy = top + px(2);
		const int r  = px(7);
		if (enabled && (focus == Id_option + o * 2 || focus == Id_option + o * 2 + 1)) {
			ring(c, sx, sy, 2 * seg_w, seg_h, r);
		}
		c.rect(sx, sy, 2 * seg_w, seg_h, c_field, r);
		for (int s = 0; s < 2; ++s) {
			const int  id    = Id_option + o * 2 + s;
			const int  bx    = sx + s * seg_w;
			const bool on    = choice[o] == s;
			const bool hot   = enabled && !on && hover == id;
			if (on) {
				c.rect(bx, sy, seg_w, seg_h, enabled ? c_primary : c_disabled, r);
			} else if (hot) {
				c.rect(bx, sy, seg_w, seg_h, c_button, r);
			}
			const char*  label = s == 0 ? options[o].first : options[o].second;
			const int    size  = px(16);
			const uint32 ink   = !enabled ? c_faint : on ? c_dark_text : c_ivory;
			const int    tw    = Hd_text::width(label, size, Hd_text::bold);
			c.text(label, bx + (seg_w - tw) / 2, sy + (seg_h - int(size * 1.15f)) / 2, size, ink, Hd_text::bold);
			hits.push_back({id, bx, sy, seg_w, seg_h, enabled});
		}
		y = std::max(y, sy + seg_h) + px(24);
	}
	return y;
}

// A page's text and rows from 'y' down; returns where they end.
int Setup::draw_page(Hd_text::Canvas& c, int which, int x, int y, int w) {
	if (which == 0) {
		y = wrap(c,
				 "Britannia Relit plays your own copy of Ultima VII. Show it where the games are: for the GOG release, the folder it "
				 "was installed in will do, and both games are found inside it. You can also drop a folder onto this window.",
				 x, y, w, px(15), c_muted, Hd_text::body);
		return draw_folders(c, x, y + px(18), w);
	}
	y = wrap(c, "You can change these, and much more, later under Setup in the menu.", x, y, w, px(15), c_muted, Hd_text::body);
	return draw_basics(c, x, y + px(22), w);
}

void Setup::draw(Hd_text::Canvas& c, uint32* pixels) {
	hits.clear();
	// A dark ground, a little lighter at the top.
	for (int y = 0; y < layer_h; ++y) {
		const float  t   = float(y) / float(std::max(1, layer_h - 1));
		auto         mix = [t](uint32 a, uint32 b, int shift) {
            return uint32(std::lround(((a >> shift) & 255) * (1 - t) + ((b >> shift) & 255) * t)) << shift;
		};
		const uint32 col = 0xff000000u | mix(c_back_top, c_back_bottom, 16) | mix(c_back_top, c_back_bottom, 8) | mix(c_back_top, c_back_bottom, 0);
		std::fill_n(pixels + size_t(y) * layer_w, layer_w, col);
	}

	const int panel_w = std::min(layer_w - px(40), px(1000));
	const int pad     = px(40);
	const int x0      = (layer_w - panel_w) / 2;
	const int inner_x = x0 + pad;
	const int inner_w = panel_w - 2 * pad;
	const int header  = px(96);
	const int bh      = px(46);
	const int below   = px(26) + bh;
	// The panel is as tall as the taller page (measured by drawing off the
	// canvas), so the buttons stay put; all of it centred in the window.
	int panel_h;
	{
		uint32          spare = 0;
		Hd_text::Canvas measure(&spare, 1, 1);
		const auto      keep = hits;
		panel_h = std::max(draw_page(measure, 0, inner_x, 0, inner_w), draw_page(measure, 1, inner_x, 0, inner_w)) + px(38);
		hits    = keep;
	}
	int y   = std::max(px(24), (layer_h - header - panel_h - below) / 2);
	panel_h = std::min(panel_h, layer_h - y - header - below - px(10));

	// Heading.
	c.text("Britannia Relit", x0 + pad, y, px(40), c_gold, Hd_text::title);
	const std::string step = page == 0 ? "Setup, step 1 of 2: where your files are" : "Setup, step 2 of 2: a few basics";
	c.text(step, x0 + pad, y + px(54), px(17), c_muted, Hd_text::body);
	y += px(96);

	const int panel_y = y;
	c.rect(x0, panel_y, panel_w, panel_h, c_panel_edge, px(14));
	const int edge = std::max(1, px(1));
	c.rect(x0 + edge, panel_y + edge, panel_w - 2 * edge, panel_h - 2 * edge, c_panel, px(14) - edge);

	draw_page(c, page, inner_x, panel_y + px(26), inner_w);

	// The buttons along the bottom.
	const int by = panel_y + panel_h + px(26);
	if (page == 0) {
		const std::string left = first_run ? "Quit" : "Cancel";
		button(c, Id_quit, left, x0, by, button_width(left, false), bh, false, true);
		const std::string next = "Next";
		const int         nw   = std::max(px(160), button_width(next, false));
		button(c, Id_next, next, x0 + panel_w - nw, by, nw, bh, true, any_game());
		if (!any_game()) {
			const std::string why = "Choose The Black Gate or Serpent Isle to go on.";
			const int         ww  = Hd_text::width(why, px(14));
			c.text(why, x0 + panel_w - nw - px(20) - ww, by + (bh - int(px(14) * 1.15f)) / 2, px(14), c_problem);
		}
	} else {
		const std::string back = "Back";
		button(c, Id_back, back, x0, by, button_width(back, false), bh, false, true);
		const std::string start = first_run ? "Start" : "Save";
		const int         sw    = std::max(px(160), button_width(start, false));
		button(c, Id_start, start, x0 + panel_w - sw, by, sw, bh, true, true);
	}
}

// Draw when something changed.  Returns true if the overlay was redrawn.
bool Setup::paint() {
	Image_window8* win = gwin->get_win();
	const int      lw  = win->get_display_width();
	const int      lh  = win->get_display_height();
	SDL_FRect      present{};
	SDL_GetRenderLogicalPresentationRect(SDL_GetRenderer(win->get_screen_window()), &present);
	Screen_frame::get().picture_rect(present);    // (Framed full screen: the picture is smaller than the screen.)
	const int w = present.w > 0 ? int(std::lround(present.w)) : lw;
	const int h = present.h > 0 ? int(std::lround(present.h)) : lh;
	if (w <= 0 || h <= 0) {
		return false;
	}
	if (layer >= 0 && (w != layer_w || h != layer_h)) {
		gwin->destroy_layer(layer);
		layer = -1;
	}
	if (layer < 0) {
		layer = gwin->create_layer("Setup", w, h, 255, 1, (1 << 19));
		if (layer < 0) {
			return false;
		}
		gwin->layer_set_ui_kind(layer, Image_window::UiLayerTextEffects);
		layer_w = w;
		layer_h = h;
		dirty   = true;
	}
	gwin->layer_set_dest(layer, 0, 0, lw, lh);
	ratio_x = w / float(std::max(1, lw));
	ratio_y = h / float(std::max(1, lh));
	scale   = std::clamp(std::min(w / 1180.0f, h / 860.0f), 0.55f, 3.0f);
	if (!dirty) {
		return false;
	}
	dirty           = false;
	uint32* pixels  = win->layer_argb_buffer(layer);
	if (!pixels) {
		return false;
	}
	Hd_text::Canvas canvas(pixels, w, h);
	draw(canvas, pixels);
	gwin->layer_set_dirty(layer);
	return true;
}

bool Setup::run() {
	load();
	if (Mouse::mouse()) {
		Mouse::mouse()->hide();
	}
	SDL_ShowCursor();
	gwin->clear_screen(false);
	SDL_Renderer* renderer = SDL_GetRenderer(gwin->get_win()->get_screen_window());
	try {
		while (!done) {
			if (paint()) {
				gwin->show(true);
			}
			SDL_Event event;
			if (SDL_WaitEventTimeout(&event, 40)) {
				do {
					SDL_ConvertEventToRenderCoordinates(renderer, &event);
					handle(event);
				} while (!done && SDL_PollEvent(&event));
			}
			bool        answered = false;
			bool        failed   = false;
			int         row      = -1;
			std::string path;
			{
				std::lock_guard<std::mutex> hold(picker.lock);
				if (picker.open && picker.ready) {
					picker.open  = false;
					picker.ready = false;
					answered     = true;
					failed       = picker.failed;
					row          = picker.row;
					path         = picker.path;
				}
			}
			if (answered && row >= 0) {
				if (failed) {
					// No folder picker on this system: type it instead.
					begin_edit(row);
					rows[row].status = "This system has no folder picker. Type or paste the folder and press Enter.";
					rows[row].state  = Problem;
				} else if (!path.empty()) {
					take_folder(path, row);
				}
				dirty = true;
			}
			if (editing >= 0 && SDL_GetTicks() - blink > 530) {
				caret = !caret;
				blink = SDL_GetTicks();
				dirty = true;
			}
		}
	} catch (...) {
		if (editing >= 0) {
			SDL_StopTextInput(gwin->get_win()->get_screen_window());
		}
		if (layer >= 0) {
			gwin->destroy_layer(layer);
		}
		SDL_HideCursor();
		throw;
	}
	if (layer >= 0) {
		gwin->destroy_layer(layer);
		layer = -1;
	}
	SDL_HideCursor();
	gwin->clear_screen(true);
	return saved;
}
}    // namespace

namespace Setup_screen {
bool available() {
	return Hd_text::available();
}

bool wanted() {
	std::string done;
	config->value(setup_done_key, done, "no");
	return done != "yes";
}

bool run(Game_window* gwin, bool first_run) {
	Setup setup(gwin, first_run);
	return setup.run();
}
}    // namespace Setup_screen
