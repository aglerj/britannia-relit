/*
 *  relit_sounds.cc - Britannia Relit's own sounds.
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
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 */

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "relit_sounds.h"

#include "Audio.h"
#include "Configuration.h"
#include "actors.h"
#include "barge.h"
#include "chunks.h"
#include "climate.h"
#include "gameclk.h"
#include "gamemap.h"
#include "gamewin.h"
#include "hdlights.h"
#include "imagewin/gbuffer.h"
#include "shapeinf.h"
#include "utils.h"

#include <SDL3/SDL.h>

#include <iterator>
#include <map>
#include <random>
#include <unordered_map>
#include <vector>

namespace {
	struct Sound {
		std::vector<std::vector<char>> takes;
		int                            last = -1;      // The take played last.
		sint32                         loop = -1;      // Playing round and round.
	};

	std::map<std::string, Sound>& sounds() {
		static std::map<std::string, Sound> all;
		return all;
	}

	// A yes/no setting; 'def' when it isn't in the config.
	bool setting(const char* key, bool def = true) {
		std::string s;
		config->value(key, s, def ? "yes" : "no");
		return def ? s != "no" : s == "yes";
	}

	bool enabled() {
		static int on = -1;
		if (on < 0) {
			on = setting("config/audio/effects/relit_sounds") ? 1 : 0;
		}
		Audio* audio = Audio::get_ptr();
		return on == 1 && audio && audio->are_effects_enabled();
	}

	// Its takes, loaded the first time it's asked for.
	Sound& get(const std::string& name) {
		auto it = sounds().find(name);
		if (it != sounds().end()) {
			return it->second;
		}
		Sound& s = sounds()[name];
		for (int n = 0; n < 16; n++) {
			const std::string path = "<DATA>/relit_sounds/" + name + "_" + std::to_string(n) + ".ogg";
			if (!U7exists(path)) {
				break;
			}
			auto in = U7open_in(path.c_str());
			if (!in) {
				break;
			}
			std::vector<char> data((std::istreambuf_iterator<char>(*in)), std::istreambuf_iterator<char>());
			if (!data.empty()) {
				s.takes.push_back(std::move(data));
			}
		}
		return s;
	}

	int pick(Sound& s) {
		static std::minstd_rand rng(1234567);
		const int               n = int(s.takes.size());
		int                     k = int(rng() % unsigned(n));
		if (n > 1 && k == s.last) {
			k = (k + 1 + int(rng() % unsigned(n - 1))) % n;
		}
		s.last = k;
		return k;
	}
}    // namespace

bool Relit_sounds::have(const std::string& name) {
	return !get(name).takes.empty();
}

bool Relit_sounds::play(const std::string& name, int volume) {
	if (!enabled() || volume <= 0) {
		return false;
	}
	Sound& s = get(name);
	if (s.takes.empty()) {
		return false;
	}
	const std::vector<char>& d = s.takes[size_t(pick(s))];
	return Audio::get_ptr()->copy_and_play_sfx(reinterpret_cast<const uint8*>(d.data()), uint32(d.size()), false, volume) >= 0;
}

void Relit_sounds::loop(const std::string& name, int volume) {
	Audio* audio = Audio::get_ptr();
	Sound& s     = get(name);
	if (!enabled() || volume <= 0 || s.takes.empty()) {
		stop_loop(name);
		return;
	}
	if (s.loop != -1 && audio->is_playing(s.loop)) {
		audio->set_loop_volume(s.loop, volume);
		return;
	}
	const std::vector<char>& d = s.takes[size_t(pick(s))];
	s.loop = audio->copy_and_play_loop(reinterpret_cast<const uint8*>(d.data()), uint32(d.size()), volume);
}

void Relit_sounds::stop_loop(const std::string& name) {
	auto it = sounds().find(name);
	if (it == sounds().end() || it->second.loop == -1) {
		return;
	}
	if (Audio* audio = Audio::get_ptr()) {
		audio->stop_sample(it->second.loop);
	}
	it->second.loop = -1;
}

std::string Relit_sounds::footstep_name(const Actor* act) {
	Game_window*     gwin = Game_window::get_instance();
	const Tile_coord t    = act->get_tile();
	// Up on something (a floor upstairs, a deck, a bridge): wood.
	if (t.tz > 0) {
		return "step_wood";
	}
	Map_chunk* chunk = gwin->get_map()->get_chunk(t.tx / c_tiles_per_chunk, t.ty / c_tiles_per_chunk);
	if (!chunk) {
		return "";
	}
	const ShapeID flat = chunk->get_flat(t.tx % c_tiles_per_chunk, t.ty % c_tiles_per_chunk);
	if (flat.is_invalid()) {
		return gwin->is_in_dungeon() ? "step_cave" : "step_dirt";
	}
	Hd_object_table&     table  = Hd_object_table::get();
	const Gbuf::Material m      = table.material(flat.get_shapenum(), flat.get_framenum());
	const bool           inside = gwin->is_main_actor_inside();
	// Ground that is always snow or ice.
	if (!gwin->is_in_dungeon() && table.is_snow(flat.get_shapenum()) && !flat.get_info().is_water()) {
		return "step_snow";
	}
	// Snow lying on open ground.
	if (!inside && !gwin->is_in_dungeon() && Climate::active() && (m == Gbuf::Grass || m == Gbuf::Sand || m == Gbuf::Track)) {
		if (Climate::ground_at(t.tx, t.ty, double(gwin->get_clock()->get_total_minutes())).snow > 0.35f) {
			return "step_snow";
		}
	}
	switch (m) {
	case Gbuf::Grass:
	case Gbuf::Forest:
	case Gbuf::Organic:
		return "step_grass";
	case Gbuf::Sand:
		return table.is_dunes(flat.get_shapenum()) ? "step_sand" : "step_dirt";
	case Gbuf::Track:
		return "step_dirt";
	case Gbuf::Swamp:
	case Gbuf::Water:
		return "step_mud";
	case Gbuf::Cave:
		return "step_cave";
	case Gbuf::Stone:
	case Gbuf::Polished:
		return "step_stone";
	default:
		break;
	}
	if (flat.get_info().is_water()) {
		return "step_mud";
	}
	if (gwin->is_in_dungeon()) {
		return "step_cave";
	}
	// Streets are stone; floors indoors, wood.
	if (table.is_paved(flat.get_shapenum())) {
		return "step_stone";
	}
	return inside ? "step_wood" : "step_dirt";
}

void Relit_sounds::footstep(const Actor* act) {
	static int footsteps = -1;
	if (footsteps < 0) {
		footsteps = setting("config/audio/effects/footsteps", false) ? 1 : 0;
	}
	Game_window* gwin = Game_window::get_instance();
	if (!footsteps || !enabled() || !act || !act->is_in_party() || gwin->get_moving_barge() || act->is_dead()) {
		return;
	}
	// Every other tile: a pace.
	static std::unordered_map<const Actor*, int> paces;
	if (++paces[act] % 2) {
		return;
	}
	const std::string name = footstep_name(act);
	if (name.empty()) {
		return;
	}
	// The Avatar's own steps nearer than the party's.
	const bool avatar = act == gwin->get_main_actor();
	play(name, avatar ? 110 : 60);
}

void Relit_sounds::update() {
	static std::string playing;      // The loop on now, "" none.
	static uint32      last_seen = 0;
	const uint32       now       = SDL_GetTicks();
	Game_window*       gwin      = Game_window::get_instance();
	const Barge_object* b        = gwin->get_moving_barge();
	std::string        want;
	if (b && b->is_moving() && enabled()) {
		if (b->get_lift() > 0) {
			want = "carpet";
		} else if (b->is_boat()) {
			want = "ship";
		}
	}
	if (!want.empty()) {
		last_seen = now;
		if (want != playing) {
			if (!playing.empty()) {
				stop_loop(playing);
			}
			playing = want;
		}
		loop(playing, want == "carpet" ? 150 : 170);
	} else if (!playing.empty() && now - last_seen > 700) {
		// (A beat's grace: between steps it isn't moving for a frame or two.)
		stop_loop(playing);
		playing.clear();
	}
}
