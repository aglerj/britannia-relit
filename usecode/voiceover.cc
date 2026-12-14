/*
 *  voiceover.cc - Play recorded voice clips for conversation text.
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

#include "voiceover.h"

#include "Audio.h"
#include "Configuration.h"
#include "Midi.h"
#include "actors.h"
#include "chunks.h"
#include "climate.h"
#include "game.h"
#include "gameclk.h"
#include "gamemap.h"
#include "gamewin.h"
#include "hdlights.h"
#include "ignore_unused_variable_warning.h"
#include "imagewin/gbuffer.h"
#include "npcdollinf.h"
#include "objiter.h"
#include "shapeinf.h"
#include "utils.h"

#include <SDL3/SDL_timer.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <vector>

/*
 *  Is there a roof over the object (is it in a house)?
 */

static bool Is_indoors(const Game_object* obj) {
	const Tile_coord t     = obj->get_tile();
	Map_chunk*       chunk = Game_window::get_instance()->get_map()->get_chunk_safely(
            t.tx / c_tiles_per_chunk, t.ty / c_tiles_per_chunk);
	return chunk && chunk->is_roof(t.tx % c_tiles_per_chunk, t.ty % c_tiles_per_chunk, t.tz) < 31;
}

/*
 *  Turn an Ogg clip into a muffled WAV, as heard through a wall: decoded and
 *  low-passed (about 1.8 kHz).
 */

namespace {
	struct Mem_reader {
		const char* data;
		size_t      size;
		size_t      pos;
	};

	size_t Mem_read(void* ptr, size_t size, size_t nmemb, void* src) {
		auto*        m = static_cast<Mem_reader*>(src);
		const size_t n = std::min(size * nmemb, m->size - m->pos);
		std::memcpy(ptr, m->data + m->pos, n);
		m->pos += n;
		return size ? n / size : 0;
	}

	int Mem_seek(void* src, ogg_int64_t offset, int whence) {
		auto*       m    = static_cast<Mem_reader*>(src);
		ogg_int64_t base = whence == SEEK_CUR ? static_cast<ogg_int64_t>(m->pos)
						   : whence == SEEK_END ? static_cast<ogg_int64_t>(m->size)
												: 0;
		const ogg_int64_t to = base + offset;
		if (to < 0 || to > static_cast<ogg_int64_t>(m->size)) {
			return -1;
		}
		m->pos = static_cast<size_t>(to);
		return 0;
	}

	long Mem_tell(void* src) {
		return static_cast<long>(static_cast<Mem_reader*>(src)->pos);
	}

	void Put16(std::vector<char>& v, unsigned x) {
		v.push_back(static_cast<char>(x & 0xff));
		v.push_back(static_cast<char>((x >> 8) & 0xff));
	}

	void Put32(std::vector<char>& v, unsigned x) {
		Put16(v, x & 0xffff);
		Put16(v, x >> 16);
	}
}    // namespace

static void Muffle(std::vector<char>& data) {
	Mem_reader     mem{data.data(), data.size(), 0};
	OggVorbis_File vf;
	ov_callbacks   cb{Mem_read, Mem_seek, nullptr, Mem_tell};
	if (ov_open_callbacks(&mem, &vf, nullptr, 0, cb) != 0) {
		return;
	}
	const vorbis_info* info     = ov_info(&vf, -1);
	const int          channels = info->channels;
	const int          rate     = static_cast<int>(info->rate);
	std::vector<short> pcm;
	short              buf[4096];
	int                section = 0;
	for (;;) {
		const long n = ov_read(&vf, reinterpret_cast<char*>(buf), sizeof(buf), 0, 2, 1, &section);
		if (n <= 0) {
			break;
		}
		pcm.insert(pcm.end(), buf, buf + n / 2);
	}
	ov_clear(&vf);
	if (pcm.empty()) {
		return;
	}
	// Gentle: a one-pole low-pass, with a quarter of the dry sound kept so
	// the words stay clear.
	const double a = 1.0 - std::exp(-2.0 * 3.14159265 * 1800.0 / rate);
	for (int c = 0; c < channels; c++) {
		double y = 0;
		for (size_t i = c; i < pcm.size(); i += channels) {
			y += a * (pcm[i] - y);
			pcm[i] = static_cast<short>(std::max(-32768.0, std::min(32767.0, 0.75 * y + 0.25 * pcm[i])));
		}
	}
	const unsigned    bytes = static_cast<unsigned>(pcm.size() * 2);
	std::vector<char> wav;
	wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
	Put32(wav, 36 + bytes);
	wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
	Put32(wav, 16);
	Put16(wav, 1);    // PCM
	Put16(wav, static_cast<unsigned>(channels));
	Put32(wav, static_cast<unsigned>(rate));
	Put32(wav, static_cast<unsigned>(rate * channels * 2));
	Put16(wav, static_cast<unsigned>(channels * 2));
	Put16(wav, 16);
	wav.insert(wav.end(), {'d', 'a', 't', 'a'});
	Put32(wav, bytes);
	const char* p = reinterpret_cast<const char*>(pcm.data());
	wav.insert(wav.end(), p, p + bytes);
	data.swap(wav);
}

static Uint32 SDLCALL Fade_tick_cb(void* self, SDL_TimerID timer, Uint32 interval) {
	return Voice_over::fade_tick(self, timer, interval);
}

Voice_over& Voice_over::get() {
	static Voice_over instance;
	return instance;
}

void Voice_over::read_config() {
	configured = true;
	std::string s;
	config->value("config/audio/speech/voiceover", s, "yes");
	enabled = s != "no";
	// The pack named in the settings is Black Gate's (the setup screen's
	// "Voices" row).  Another game has its own, under its own settings or
	// in the data folder: its conversations share function numbers with
	// Black Gate's, so that pack's clips would be spoken over its lines.
	const std::string own = "<DATA>/voice/" + Game::get_gametitle();
	if (Game::get_game_type() == BLACK_GATE) {
		config->value("config/audio/speech/voiceover_path", s, own);
	} else {
		config->value("config/disk/game/" + Game::get_gametitle() + "/voiceover_path", s, own);
	}
	root = get_system_path(s);
	if (!root.empty() && root.back() != '/') {
		root += '/';
	}
	config->value("config/audio/speech/ambience", s, "yes");
	ambience = s != "no";
	config->value("config/audio/speech/ambience_volume", ambience_volume, ambience_volume);
	config->value("config/audio/speech/music_duck", music_duck, music_duck);
	log = std::getenv("EXULT_VOICE_LOG") != nullptr;
	if (log) {
		std::cout << "[voice] pack " << root << (enabled ? "" : " (disabled)") << std::endl;
	}
}

/*
 *  Hash of a page's text as the clips are named: '*' (an extra click) is a
 *  space, whitespace runs are one space, and the player's name is "Avatar".
 */

uint32 Voice_over::text_hash(const std::string& text, const std::string& avatar_name) {
	std::string t;
	for (size_t i = 0; i < text.size();) {
		if (!avatar_name.empty() && text.compare(i, avatar_name.size(), avatar_name) == 0) {
			t += "Avatar";
			i += avatar_name.size();
			continue;
		}
		const char c = text[i++];
		t += (c == '*' || c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
	}
	std::string norm;
	for (const char c : t) {
		if (c == ' ' && (norm.empty() || norm.back() == ' ')) {
			continue;
		}
		norm += c;
	}
	while (!norm.empty() && norm.back() == ' ') {
		norm.pop_back();
	}
	uint32 h = 2166136261u;
	for (const char c : norm) {
		h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
	}
	return h;
}

void Voice_over::page(int func, int offset, int seg, int face, const std::string& text) {
	if (!configured) {
		read_config();
	}
	stop();
	Audio* audio = Audio::get_ptr();
	if (!enabled || !audio || !audio->is_speech_enabled()) {
		return;
	}
	const Actor* avatar = Game_window::get_instance()->get_main_actor();
	const uint32 hash   = text_hash(text, avatar ? avatar->get_npc_name() : std::string());
	char         id[32];
	char         hashed[48];
	std::snprintf(id, sizeof(id), "%04x_%04x_%d", func & 0xffff, offset & 0xffff, seg);
	std::snprintf(hashed, sizeof(hashed), "%s_%08x", id, hash);
	const std::string at = "@" + std::to_string(face);
	// Most specific first: this wording by this speaker.
	const std::string names[] = {hashed + at, id + at, hashed, id};
	std::string       found;
	for (const auto& name : names) {
		const std::string path = root + name + ".ogg";
		if (U7exists(path)) {
			found = path;
			break;
		}
	}
	if (log) {
		std::cout << "[voice] " << hashed << " face " << face << " -> " << (found.empty() ? "missing" : found) << "  \""
				  << text.substr(0, 60) << "\"" << std::endl;
	}
	if (found.empty()) {
		return;
	}
	std::vector<char> data;
	if (!load(found, data)) {
		return;
	}
	clip_id = audio->copy_and_play_speech(reinterpret_cast<const uint8*>(data.data()), data.size(), false);
}

bool Voice_over::find_clip(const std::string& base, const std::string* voices, size_t n, std::string& found) const {
	for (size_t i = 0; i < n; i++) {
		const std::string path = root + base + voices[i] + ".ogg";
		if (U7exists(path)) {
			found = path;
			return true;
		}
	}
	return false;
}

bool Voice_over::load(const std::string& path, std::vector<char>& data) const {
	auto in = U7open_in(path.c_str());
	if (!in) {
		return false;
	}
	data.assign(std::istreambuf_iterator<char>(*in), std::istreambuf_iterator<char>());
	return !data.empty();
}

void Voice_over::bark(Game_object* obj, const char* text) {
	if (!configured) {
		read_config();
	}
	Audio*       audio  = Audio::get_ptr();
	Actor*       actor  = obj ? obj->as_actor() : nullptr;
	const Actor* avatar = Game_window::get_instance()->get_main_actor();
	if (!enabled || !audio || !audio->is_speech_enabled() || !actor || !avatar || !text || !*text || !actor->can_speak()) {
		return;
	}
	const int dist = actor->distance(avatar);
	if (dist > 25) {
		return;
	}
	int free_slot = -1;
	for (int i = 0; i < 2; i++) {
		if (!audio->is_playing(barks[i].id)) {
			barks[i] = {nullptr, -1};
		}
		if (barks[i].obj == obj) {
			return;    // Still saying the last one.
		}
		if (barks[i].id == -1 && free_slot < 0) {
			free_slot = i;
		}
	}
	if (free_slot < 0) {
		return;    // Two at once is enough.
	}
	char base[32];
	std::snprintf(base, sizeof(base), "bark_%08x@", text_hash(text, avatar->get_npc_name()));
	// BG's own sex flags are garbage (see actorio.cc); the body shape knows.
	const Paperdoll_npc* doll   = actor->get_info().get_npc_paperdoll();
	const bool           female = doll ? doll->is_npc_female() : actor->get_type_flag(Actor::tf_sex);
	const int         num     = actor->get_npc_num();
	const int         variant = (num >= 0 ? num : actor->get_shapenum()) % 2;
	const std::string voices[] = {num >= 0 ? std::to_string(num) : std::string("-"),
								  std::string(female ? "f" : "m") + std::to_string(variant)};
	std::string       found;
	const bool        have = find_clip(base, voices, 2, found);
	if (log) {
		std::cout << "[voice] " << SDL_GetTicks() << "ms " << base << voices[0] << "/" << voices[1] << " -> "
				  << (have ? found : "missing") << "  " << text << std::endl;
	}
	std::vector<char> data;
	if (!have || !load(found, data)) {
		return;
	}
	// Quieter with distance (half as loud each time it doubles), and from
	// the side of the screen it is on.  Through a wall (one of the two
	// indoors, the other out) it is quieter still, and muffled.
	const bool through_wall = Is_indoors(actor) != Is_indoors(avatar);
	if (through_wall) {
		Muffle(data);
	}
	const double near = 4.0;
	double       gain = near / std::max(near, static_cast<double>(dist));
	if (through_wall) {
		gain *= 0.5;
	}
	const int    vol  = static_cast<int>(255 * gain);
	const int    dx   = actor->get_tile().tx - avatar->get_tile().tx;
	const double pan  = std::max(-1.0, std::min(1.0, dx / 12.0));
	const int    lvol = static_cast<int>(vol * (1.0 - 0.6 * std::max(0.0, pan)));
	const int    rvol = static_cast<int>(vol * (1.0 + 0.6 * std::min(0.0, pan)));
	if (log) {
		std::cout << "[voice]   distance " << dist << (through_wall ? ", through a wall" : "") << ", volume " << vol << std::endl;
	}
	barks[free_slot]  = {obj, audio->copy_and_play_voice(reinterpret_cast<const uint8*>(data.data()), data.size(), lvol, rvol)};
}

/*
 *  The soundscape for where the Avatar is now.
 */

const char* Voice_over::ambience_name() const {
	Game_window* gw = Game_window::get_instance();
	if (gw->is_in_dungeon()) {
		return "dungeon";
	}
	float rain     = 0;
	float snow     = 0;
	float storm    = 0;
	float blizzard = 0;
	if (Climate::active()) {
		const Climate::Sky& sky = Climate::get().now();
		rain                    = sky.rain;
		snow                    = sky.snow;
		storm                   = sky.storm;
		blizzard                = sky.blizzard();
	}
	const bool inside = gw->is_main_actor_inside();
	if (storm > 0.5f) {
		return inside ? "storm_indoor" : "storm";
	}
	if (rain > 0.15f) {
		return inside ? "rain_indoor" : "rain";
	}
	if (inside) {
		return "indoor";
	}
	if (blizzard > 0.3f) {
		return "blizzard";
	}
	if (snow > 0.2f) {
		return "snow";
	}
	const int  hour  = gw->get_clock()->get_hour();
	const bool night = hour < 6 || hour >= 20;
	switch (surroundings()) {
	case Place::shore:
		return night ? "shore_night" : "shore";
	case Place::swamp:
		return "swamp";
	case Place::desert:
		return night ? "desert_night" : "desert";
	case Place::forest:
		return night ? "forest_night" : "forest";
	case Place::mountain:
		return "mountain";
	default:
		break;
	}
	return night ? "night" : "day";
}

/*
 *  What sort of country the Avatar is in, from the ground and what stands on
 *  it within a chunk and a half or so: the sea's edge, swamp, desert, forest,
 *  the mountains, or none of them (fields, a town).
 */
Voice_over::Place Voice_over::surroundings() const {
	Game_window*     gw     = Game_window::get_instance();
	Actor*           av     = gw->get_main_actor();
	Game_map*        map    = gw->get_map();
	Hd_object_table& table  = Hd_object_table::get();
	if (!av || !map) {
		return Place::open;
	}
	const Tile_coord at     = av->get_tile();
	constexpr int    radius = 20;
	// The ground, every other tile.
	int ground = 0;
	int water  = 0;
	int swamp  = 0;
	int dunes  = 0;
	for (int dy = -radius; dy <= radius; dy += 2) {
		for (int dx = -radius; dx <= radius; dx += 2) {
			const int tx = (at.tx + dx + c_num_tiles) % c_num_tiles;
			const int ty = (at.ty + dy + c_num_tiles) % c_num_tiles;
			Map_chunk* chunk = map->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
			if (!chunk) {
				continue;
			}
			const ShapeID flat = chunk->get_flat(tx % c_tiles_per_chunk, ty % c_tiles_per_chunk);
			if (flat.is_invalid()) {
				continue;
			}
			ground++;
			const Gbuf::Material m = table.material(flat.get_shapenum(), flat.get_framenum());
			if (m == Gbuf::Water || flat.get_info().is_water()) {
				water++;
			} else if (m == Gbuf::Swamp) {
				swamp++;
			} else if (m == Gbuf::Sand && table.is_dunes(flat.get_shapenum())) {
				dunes++;
			}
		}
	}
	// Trees, and mountainsides (tall rock).
	int trees = 0;
	int rock  = 0;
	for (int cy = (at.ty - radius) / c_tiles_per_chunk; cy <= (at.ty + radius) / c_tiles_per_chunk; cy++) {
		for (int cx = (at.tx - radius) / c_tiles_per_chunk; cx <= (at.tx + radius) / c_tiles_per_chunk; cx++) {
			Map_chunk* chunk = map->get_chunk((cx + c_num_chunks) % c_num_chunks, (cy + c_num_chunks) % c_num_chunks);
			if (!chunk) {
				continue;
			}
			Object_iterator next(chunk->get_objects());
			Game_object*    obj;
			while ((obj = next.get_next()) != nullptr) {
				if (obj->get_tile().distance(at) > radius) {
					continue;
				}
				const Gbuf::Material m = table.material(obj->get_shapenum(), obj->get_framenum());
				if (m == Gbuf::Forest) {
					trees++;
				} else if (m == Gbuf::Stone && obj->get_info().get_3d_height() >= 5) {
					rock++;
				}
			}
		}
	}
	if (ground == 0) {
		return Place::open;
	}
	const float fwater = float(water) / float(ground);
	const float fswamp = float(swamp) / float(ground);
	const float fdunes = float(dunes) / float(ground);
	if (log) {
		std::cout << "[voice] surroundings: water " << fwater << ", swamp " << fswamp << ", dunes " << fdunes
				  << ", trees " << trees << ", rock " << rock << std::endl;
	}
	if (fswamp > 0.25f) {
		return Place::swamp;
	}
	if (fwater > 0.12f) {
		return Place::shore;
	}
	if (fdunes > 0.35f) {
		return Place::desert;
	}
	if (trees >= 14) {
		return Place::forest;
	}
	if (rock >= 8) {
		return Place::mountain;
	}
	return Place::open;
}

void Voice_over::conversation_started() {
	if (!configured) {
		read_config();
	}
	Audio* audio = Audio::get_ptr();
	// The ambience plays without voices too (it ships with the game).
	if (!audio || (!enabled && !ambience)) {
		return;
	}
	const std::lock_guard<std::mutex> lock(ambient_mutex);
	// Fade in (the ambience up, the music down), or back up if the last
	// conversation is still fading out.
	ambient_target = 1;
	start_fade();
	if (!ambience || audio->is_playing(ambient_id)) {
		return;
	}
	// Plainer soundscapes to fall back on when one isn't in the pack.
	static const char* const fallbacks[][3] = {
			{"storm", "rain", nullptr},
			{"storm_indoor", "rain_indoor", "indoor"},
			{"rain_indoor", "indoor", nullptr},
			{"snow", "night", nullptr},
			{"blizzard", "snow", "night"},
			{"shore_night", "shore", "night"},
			{"shore", "day", nullptr},
			{"swamp", "night", nullptr},
			{"desert_night", "night", nullptr},
			{"desert", "day", nullptr},
			{"forest_night", "night", nullptr},
			{"forest", "day", nullptr},
			{"mountain", "day", nullptr},
	};
	const char*              want     = ambience_name();
	std::vector<std::string> names{want};
	for (const auto& f : fallbacks) {
		if (std::string(f[0]) == want) {
			for (int i = 1; i < 3 && f[i]; i++) {
				names.emplace_back(f[i]);
			}
		}
	}
	// The voice pack's own loop first, then the one that comes with the game.
	std::string found;
	for (const auto& name : names) {
		for (const std::string dir : {root + "ambient/", std::string("<DATA>/relit_sounds/ambient/")}) {
			if (U7exists(dir + name + ".ogg")) {
				found = dir + name + ".ogg";
				break;
			}
		}
		if (!found.empty()) {
			break;
		}
	}
	if (log) {
		std::cout << "[voice] ambience " << want << " -> " << (found.empty() ? "missing" : found) << std::endl;
	}
	std::vector<char> data;
	if (found.empty() || !load(found, data)) {
		return;
	}
	// At the fade's current level (silent if it's just starting).
	ambient_id = audio->copy_and_play_loop(reinterpret_cast<const uint8*>(data.data()), data.size(),
										   static_cast<int>(ambient_gain * ambient_gain * 255 * ambience_volume / 100));
}

void Voice_over::conversation_ended() {
	const std::lock_guard<std::mutex> lock(ambient_mutex);
	ambient_target = 0;
	start_fade();
}

void Voice_over::start_fade() {
	if (!ambient_timer) {
		ambient_timer = SDL_AddTimer(30, Fade_tick_cb, this);
	}
}

/*
 *  Every 30 ms while fading: about 1.5 s in, 2.5 s out.
 */

unsigned Voice_over::fade_tick(void* self, unsigned timer, unsigned interval) {
	ignore_unused_variable_warning(timer);
	auto*                             vo = static_cast<Voice_over*>(self);
	const std::lock_guard<std::mutex> lock(vo->ambient_mutex);
	Audio*                            audio = Audio::get_ptr();
	if (!audio) {
		vo->ambient_timer = 0;
		return 0;
	}
	if (vo->ambient_target > vo->ambient_gain) {
		vo->ambient_gain = std::min(vo->ambient_target, vo->ambient_gain + interval / 1500.0f);
	} else {
		vo->ambient_gain = std::max(vo->ambient_target, vo->ambient_gain - interval / 2500.0f);
	}
	// Equal steps in loudness, not in level.
	const float g = vo->ambient_gain * vo->ambient_gain;
	if (vo->ambient_id != -1) {
		audio->set_loop_volume(vo->ambient_id, static_cast<int>(g * 255 * vo->ambience_volume / 100));
	}
	if (MyMidiPlayer* midi = audio->get_midi()) {
		midi->SetOggMusicDuck(1.0f - (1.0f - vo->music_duck / 100.0f) * vo->ambient_gain);
	}
	if (vo->ambient_gain <= 0 && vo->ambient_target <= 0) {
		audio->stop_sample(vo->ambient_id);
		vo->ambient_id    = -1;
		vo->ambient_timer = 0;
		return 0;
	}
	if (vo->ambient_gain == vo->ambient_target) {
		vo->ambient_timer = 0;    // Steady: no need to tick.
		return 0;
	}
	return interval;
}

bool Voice_over::is_playing() const {
	Audio* audio = Audio::get_ptr();
	return clip_id != -1 && audio && audio->get_speech_id() == clip_id && audio->is_speech_playing();
}

void Voice_over::stop() {
	// Leave other speech (the Guardian's own recordings) alone.
	if (is_playing()) {
		Audio::get_ptr()->stop_speech();
	}
	clip_id = -1;
}
