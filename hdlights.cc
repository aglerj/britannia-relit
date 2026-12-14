/*
 *  hdlights.cc - What the lighting renderer knows about objects (from
 *  hd_lights.txt): light given off and kind of surface.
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

#include "hdlights.h"

#include "game.h"
#include "items.h"
#include "shapeid.h"
#include "utils.h"
#include "vgafile.h"

#include <cctype>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {
	std::string lower(std::string s) {
		for (char& c : s) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		return s;
	}

	// The words in an item name, lower case.
	std::vector<std::string> words_of(const char* name) {
		std::vector<std::string> words;
		std::string              word;
		for (const char* p = name;; p++) {
			if (*p && std::isalpha(static_cast<unsigned char>(*p))) {
				word += static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
			} else {
				if (!word.empty()) {
					words.push_back(word);
					word.clear();
				}
				if (!*p) {
					break;
				}
			}
		}
		return words;
	}

	// Drop a comment: '#' at the start of the line or followed by a space.
	// (Colours like #ffb060 also start with '#'.)
	std::string strip_comment(const std::string& line) {
		for (size_t i = 0; i < line.size(); i++) {
			if (line[i] == '#' && (line.find_first_not_of(" \t") == i || i + 1 == line.size() || std::isspace(static_cast<unsigned char>(line[i + 1])))) {
				return line.substr(0, i);
			}
		}
		return line;
	}

	float to_linear(unsigned long c) {
		return std::pow(float(c & 255) / 255.0f, 2.2f);
	}
}    // namespace

Hd_object_table& Hd_object_table::get() {
	static Hd_object_table table;
	return table;
}

const Hd_light& Hd_object_table::default_light() {
	static const Hd_light fire;
	return fire;
}

const std::vector<Hd_river>& Hd_object_table::river_paths() {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return rivers;
}

/*
 *  Read hd_lights.txt for the current game.
 */
void Hd_object_table::load() {
	loaded_game = Game::get_game_type();
	Shapes_vga_file& shapes = Shape_manager::get_instance()->get_shapes();
	const int        num    = shapes.get_num_shapes();
	lights.assign(num, {});
	materials.assign(num, Gbuf::Solid);
	frame_materials.clear();
	sprite_lights.clear();
	windows.clear();
	solid_shades.clear();
	daylight_frames.clear();
	hidden.assign(num, false);
	swarm.assign(num, false);
	sway.assign(num, false);
	dragon.assign(num, 0);
	sunlit.assign(num, false);
	fountain.assign(num, false);
	dusty.assign(num, false);
	bare.assign(num, false);
	joined.assign(num, false);
	flat.assign(num, false);
	dunes.assign(num, false);
	paved.assign(num, false);
	snowy.assign(num, false);
	patch.assign(num, false);
	snowcap.assign(num, false);
	patch_frames.clear();
	slopes.clear();
	lit_heights.assign(num, -1);
	surf.assign(num, false);
	rivers.clear();
	dusted.assign(num, false);
	laden.assign(num, false);
	glass.assign(num, false);
	gold.assign(num, false);
	finishes.assign(num, Plain);
	daylight.assign(num, false);
	shut.assign(num, false);
	smoke.assign(num, false);
	hearth.assign(num, false);
	open_fire.assign(num, false);
	spell_sprites.clear();
	magics.clear();

	const std::string path = get_data_file_path("hd_lights.txt");
	std::ifstream     in(path);
	if (!in) {
		std::cerr << "Lighting: can't read '" << path << "'; using default lights" << std::endl;
		return;
	}
	const std::string section = loaded_game == SERPENT_ISLE ? "[si]" : "[bg]";
	bool              ours    = false;
	std::vector<std::pair<std::string, Gbuf::Material>> name_words;
	std::vector<std::pair<int, Gbuf::Material>>         shape_materials;
	std::string                                         line;
	for (int lineno = 1; std::getline(in, line); lineno++) {
		std::istringstream ls(strip_comment(line));
		std::string        cmd;
		if (!(ls >> cmd)) {
			continue;
		}
		if (cmd.front() == '[') {
			ours = lower(cmd) == section;
			continue;
		}
		if (!ours) {
			continue;
		}
		bool ok = true;
		try {
			if (cmd == "river") {
				Hd_river river;
				ok = (ls >> river.map >> river.speed >> river.radius) && river.map >= 0
					 && river.speed > 0 && river.speed <= 12 && river.radius > 0 && river.radius <= 64;
				float x, y;
				while (ok && (ls >> x)) {
					ok = (ls >> y) && x >= 0 && x < 3072 && y >= 0 && y < 3072;
					if (ok) {
						river.points.emplace_back(x, y);
					}
				}
				ok = ok && river.points.size() >= 2;
				if (ok) {
					rivers.push_back(std::move(river));
				}
			} else if (cmd == "light") {
				int         shape = -1;
				std::string frame;
				std::string brightness;
				std::string colour;
				Hd_light    l;
				ok = (ls >> shape >> frame >> brightness >> colour >> l.flicker >> l.height) && shape >= 0 && shape < num
					 && colour.size() == 7 && colour[0] == '#';
				if (ok) {
					l.brightness            = brightness == "-" ? -1 : std::stoi(brightness);
					const unsigned long rgb = std::stoul(colour.substr(1), nullptr, 16);
					l.r                     = to_linear(rgb >> 16);
					l.g                     = to_linear(rgb >> 8);
					l.b                     = to_linear(rgb);
					lights[shape].push_back({frame == "*" ? -1 : std::stoi(frame), l});
				}
			} else if (cmd == "sprite") {
				int         sprite = -1;
				std::string brightness;
				std::string colour;
				std::string flicker;
				ok = (ls >> sprite >> brightness) && sprite >= 0;
				if (ok) {
					Hd_light l;
					l.brightness = brightness == "-" ? -1 : std::stoi(brightness);
					l.r          = -1;
					l.flicker    = -1;
					if (ls >> colour) {
						if (colour != "auto") {
							ok                      = colour.size() == 7 && colour[0] == '#';
							const unsigned long rgb = ok ? std::stoul(colour.substr(1), nullptr, 16) : 0;
							l.r                     = to_linear(rgb >> 16);
							l.g                     = to_linear(rgb >> 8);
							l.b                     = to_linear(rgb);
						}
						if (ls >> flicker && flicker != "-") {
							l.flicker = std::stof(flicker);
						}
					}
					sprite_lights.emplace_back(sprite, l);
				}
			} else if (cmd == "magic") {
				int         shape = -1;
				std::string colour;
				std::string style = "aura";
				Hd_magic    m;
				ok = (ls >> shape >> colour >> m.strength) && shape >= 0 && shape < num;
				ls >> style;
				if (ok) {
					m.own = colour == "own";
					if (!m.own) {
						ok                      = colour.size() == 7 && colour[0] == '#';
						const unsigned long rgb = ok ? std::stoul(colour.substr(1), nullptr, 16) : 0;
						m.r                     = ((rgb >> 16) & 255) / 255.0f;
						m.g                     = ((rgb >> 8) & 255) / 255.0f;
						m.b                     = (rgb & 255) / 255.0f;
					}
					m.strength = std::clamp(m.strength, 0, 3);    // (0: only a hint of it.)
					m.style    = style == "portal"   ? Hd_magic::Portal
								 : style == "energy" ? Hd_magic::Energy
								 : style == "poison" ? Hd_magic::Poison
								 : style == "sleep"  ? Hd_magic::Sleep
								 : style == "rift"   ? Hd_magic::Rift
													 : Hd_magic::Aura;
					magics.emplace_back(shape, m);
				}
			} else if (cmd == "spell") {
				int sprite;
				while (ls >> sprite) {
					spell_sprites.push_back(sprite);
				}
			} else if (cmd == "daylight" || cmd == "shut") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						(cmd == "daylight" ? daylight : shut)[shape] = true;
					}
				}
			} else if (cmd == "smoke" || cmd == "hearth" || cmd == "fire") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						(cmd == "smoke" ? smoke : cmd == "hearth" ? hearth : open_fire)[shape] = true;
					}
				}
			} else if (cmd == "glass") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						glass[shape] = true;
					}
				}
			} else if (cmd == "timber" || cmd == "masonry" || cmd == "wall" || cmd == "brush") {
				const Finish kind = cmd == "timber" ? Timber : cmd == "masonry" ? Masonry : cmd == "wall" ? Wall : Brush;
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						finishes[shape] = kind;
					}
				}
			} else if (cmd == "gold") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						gold[shape] = true;
					}
				}
			} else if (cmd == "dusty") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						dusty[shape] = true;
					}
				}
			} else if (
					cmd == "bare" || cmd == "joined" || cmd == "flat" || cmd == "surf" || cmd == "dunes" || cmd == "paved"
					|| cmd == "snow" || cmd == "patch" || cmd == "snowcap") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					// patch <shape>:<frame>: only that frame of it.
					if (int frame; ok && cmd == "patch" && ls.peek() == ':') {
						ls.get();
						ok = bool(ls >> frame) && frame >= 0;
						if (ok) {
							patch_frames.emplace(shape, frame);
						}
						continue;
					}
					if (ok) {
						(cmd == "bare"     ? bare
						 : cmd == "joined" ? joined
						 : cmd == "flat"   ? flat
						 : cmd == "dunes"  ? dunes
						 : cmd == "paved"  ? paved
						 : cmd == "snow"   ? snowy
						 : cmd == "patch"  ? patch
						 : cmd == "snowcap" ? snowcap
										   : surf)[shape] = true;
						if (cmd == "snow") {    // (Lit as snow too.)
							shape_materials.emplace_back(shape, Gbuf::Snow);
						}
					}
				}
			} else if (cmd == "slope") {
				// slope <way> <shape>:<frame> ...
				std::string way;
				ok          = bool(ls >> way);
				uint8 kind  = 0;
				if (ok && way.rfind("in-", 0) == 0) {
					kind = Gbuf_stamp::Ramp_inner;
					way  = way.substr(3);
				}
				for (const char c : way) {
					kind |= c == 'e'   ? Gbuf_stamp::Ramp_east
							: c == 'w' ? Gbuf_stamp::Ramp_west
							: c == 's' ? Gbuf_stamp::Ramp_south
							: c == 'n' ? Gbuf_stamp::Ramp_north
									   : 0;
					ok = ok && (c == 'e' || c == 'w' || c == 's' || c == 'n');
				}
				ok = ok && !way.empty() && way.size() <= 2
					 && (kind & (Gbuf_stamp::Ramp_east | Gbuf_stamp::Ramp_west)) != (Gbuf_stamp::Ramp_east | Gbuf_stamp::Ramp_west)
					 && (kind & (Gbuf_stamp::Ramp_south | Gbuf_stamp::Ramp_north))
								!= (Gbuf_stamp::Ramp_south | Gbuf_stamp::Ramp_north);
				int  shape;
				int  frame;
				char colon;
				int  count = 0;
				while (ok && ls >> shape) {
					ok = bool(ls >> colon >> frame) && colon == ':' && shape >= 0 && shape < num && frame >= 0;
					if (ok) {
						slopes[{shape, frame}] = kind;
						count++;
					}
				}
				ok = ok && count > 0;
			} else if (cmd == "height") {
				// height <shape> <lifts>
				int shape;
				int lifts;
				ok = bool(ls >> shape >> lifts) && shape >= 0 && shape < num && lifts >= 0;
				if (ok) {
					lit_heights[shape] = lifts;
				}
			} else if (cmd == "dusted") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						dusted[shape] = true;
					}
				}
			} else if (cmd == "laden") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						laden[shape] = true;
					}
				}
			} else if (cmd == "fountain") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						fountain[shape] = true;
					}
				}
			} else if (cmd == "sunlit") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						sunlit[shape] = true;
					}
				}
			} else if (cmd == "hide") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						hidden[shape] = true;
					}
				}
			} else if (cmd == "swarm" || cmd == "sway") {
				std::vector<bool>& list = cmd == "swarm" ? swarm : sway;
				int                shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						list[shape] = true;
					}
				}
			} else if (cmd == "dragon" || cmd == "drake") {
				int shape;
				while (ls >> shape) {
					ok = ok && shape >= 0 && shape < num;
					if (ok) {
						dragon[shape] = cmd == "dragon" ? 1 : 2;
					}
				}
			} else if (cmd == "daylight_frames") {
				int         shape = -1;
				std::string frames;
				ok = (ls >> shape >> frames) && shape >= 0 && shape < num;
				if (ok) {
					std::istringstream fs(frames);
					std::string        f;
					while (std::getline(fs, f, ',')) {
						daylight_frames.emplace_back(shape, std::stoi(f));
					}
				}
			} else if (cmd == "window" || cmd == "solid_shade") {
				auto&       list  = cmd == "window" ? windows : solid_shades;
				int         shape = -1;
				std::string frames;
				ok = (ls >> shape >> frames) && shape >= 0 && shape < num;
				if (ok && frames == "*") {
					list.emplace_back(shape, -1);
				} else if (ok) {
					std::istringstream fs(frames);
					std::string        f;
					while (std::getline(fs, f, ',')) {
						list.emplace_back(shape, std::stoi(f));
					}
				}
			} else if (cmd == "rounded" || cmd == "stony" || cmd == "roof") {
				std::string word;
				while (ls >> word) {
					name_words.emplace_back(lower(word), cmd == "roof" ? Gbuf::Roof : cmd == "stony" ? Gbuf::Stone : Gbuf::Organic);
				}
			} else if (cmd == "material") {
				// material <shape>[:<frame>] <kind>
				std::string which;
				std::string kind;
				ok = bool(ls >> which >> kind)
					 && (kind == "solid" || kind == "rounded" || kind == "stone" || kind == "roof" || kind == "water" || kind == "swamp" || kind == "forest"
						|| kind == "grass" || kind == "sand" || kind == "track" || kind == "void" || kind == "polished" || kind == "cave"
						|| kind == "snow" || kind == "lava");
				const size_t colon = which.find(':');
				int          shape = -1;
				int          frame = -1;
				if (ok) {
					shape = std::atoi(which.substr(0, colon).c_str());
					frame = colon == std::string::npos ? -1 : std::atoi(which.substr(colon + 1).c_str());
					ok    = shape >= 0 && shape < num && !which.empty() && std::isdigit(static_cast<unsigned char>(which[0]));
				}
				if (ok) {
					const Gbuf::Material m = kind == "roof"		 ? Gbuf::Roof
											 : kind == "rounded" ? Gbuf::Organic
											 : kind == "stone"	 ? Gbuf::Stone
											 : kind == "water"	 ? Gbuf::Water
											 : kind == "swamp"	 ? Gbuf::Swamp
											 : kind == "forest"	 ? Gbuf::Forest
											 : kind == "grass"	 ? Gbuf::Grass
											 : kind == "sand"	 ? Gbuf::Sand
											 : kind == "track"	 ? Gbuf::Track
											 : kind == "void"	 ? Gbuf::Void
											 : kind == "polished" ? Gbuf::Polished
											 : kind == "cave"	 ? Gbuf::Cave
											 : kind == "snow"	 ? Gbuf::Snow
											 : kind == "lava"	 ? Gbuf::Lava
																 : Gbuf::Solid;
					if (frame >= 0) {
						frame_materials[{shape, frame}] = m;
					} else {
						shape_materials.emplace_back(shape, m);
					}
				}
			} else {
				ok = false;
			}
		} catch (const std::exception&) {
			ok = false;
		}
		if (!ok) {
			std::cerr << path << ":" << lineno << ": can't understand '" << line << "'" << std::endl;
		}
	}
	// Surface kinds: by name, then any set directly.
	for (int n = 0; n < num; n++) {
		const char* name = get_item_name(n);
		if (!name) {
			continue;
		}
		for (const std::string& word : words_of(name)) {
			for (const auto& [match, material] : name_words) {
				if (word == match || word == match + "s") {
					materials[n] = material;
				}
			}
		}
	}
	for (const auto& [shape, material] : shape_materials) {
		materials[shape] = material;
	}
}

const Hd_light* Hd_object_table::light(int shape, int frame) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	if (shape < 0 || size_t(shape) >= lights.size()) {
		return nullptr;
	}
	frame &= 31;    // Ignore rotation.
	const Hd_light* any = nullptr;
	for (const Frame_light& fl : lights[shape]) {
		if (fl.frame == frame) {
			return &fl.light;
		}
		if (fl.frame < 0) {
			any = &fl.light;
		}
	}
	return any;
}

bool Hd_object_table::may_light(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < lights.size() && !lights[shape].empty();
}

const Hd_light* Hd_object_table::sprite_light(int sprite) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	for (const auto& [num, light] : sprite_lights) {
		if (num == sprite) {
			return &light;
		}
	}
	return nullptr;
}

const Hd_magic* Hd_object_table::magic(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	for (const auto& [s, m] : magics) {
		if (s == shape) {
			return &m;
		}
	}
	return nullptr;
}

bool Hd_object_table::is_spell_sprite(int sprite) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return std::find(spell_sprites.begin(), spell_sprites.end(), sprite) != spell_sprites.end();
}

bool Hd_object_table::is_smoke(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < smoke.size() && smoke[shape];
}

bool Hd_object_table::is_open_fire(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < open_fire.size() && open_fire[shape];
}

bool Hd_object_table::is_hearth(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < hearth.size() && hearth[shape];
}

bool Hd_object_table::is_daylight(int shape, int frame) {
	if (is_daylight(shape)) {
		return true;
	}
	frame &= 31;
	for (const auto& [s, f] : daylight_frames) {
		if (s == shape && f == frame) {
			return true;
		}
	}
	return false;
}

bool Hd_object_table::is_daylight(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < daylight.size() && daylight[shape];
}

bool Hd_object_table::is_shut(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < shut.size() && shut[shape];
}

bool Hd_object_table::is_glass(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < glass.size() && glass[shape];
}

Hd_object_table::Finish Hd_object_table::finish(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < finishes.size() ? finishes[shape] : Plain;
}

bool Hd_object_table::is_gold(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < gold.size() && gold[shape];
}

bool Hd_object_table::is_dusty(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < dusty.size() && dusty[shape];
}

bool Hd_object_table::is_dunes(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < dunes.size() && dunes[shape];
}

bool Hd_object_table::is_paved(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < paved.size() && paved[shape];
}

bool Hd_object_table::is_bare(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < bare.size() && bare[shape];
}

bool Hd_object_table::is_joined(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < joined.size() && joined[shape];
}

bool Hd_object_table::is_flat(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < flat.size() && flat[shape];
}

int Hd_object_table::lit_height(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < lit_heights.size() ? lit_heights[shape] : -1;
}

bool Hd_object_table::is_snow(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < snowy.size() && snowy[shape];
}

uint8 Hd_object_table::slope(int shape, int frame) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	if (slopes.empty()) {
		return 0;
	}
	const auto found = slopes.find({shape, frame});
	return found != slopes.end() ? found->second : 0;
}

bool Hd_object_table::has_slopes() {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return !slopes.empty();
}

bool Hd_object_table::is_snowcap(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < snowcap.size() && snowcap[shape];
}

bool Hd_object_table::is_patch(int shape, int frame) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < patch.size()
		   && (patch[shape] || (!patch_frames.empty() && patch_frames.count({shape, frame}) != 0));
}

bool Hd_object_table::is_surf(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < surf.size() && surf[shape];
}

bool Hd_object_table::is_dusted(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < dusted.size() && dusted[shape];
}

bool Hd_object_table::is_laden(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < laden.size() && laden[shape];
}

bool Hd_object_table::is_fountain(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < fountain.size() && fountain[shape];
}

bool Hd_object_table::is_sunlit(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < sunlit.size() && sunlit[shape];
}

bool Hd_object_table::is_hidden(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < hidden.size() && hidden[shape];
}

bool Hd_object_table::is_swarm(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < swarm.size() && swarm[shape];
}

bool Hd_object_table::sways(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < sway.size() && sway[shape];
}

bool Hd_object_table::is_dragon(int shape) {
	return dragon_kind(shape) != 0;
}

int Hd_object_table::dragon_kind(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < dragon.size() ? dragon[shape] : 0;
}

bool Hd_object_table::is_solid_shade(int shape, int frame) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	frame &= 31;
	for (const auto& [s, f] : solid_shades) {
		if (s == shape && (f < 0 || f == frame)) {
			return true;
		}
	}
	return false;
}

bool Hd_object_table::is_window(int shape, int frame) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	frame &= 31;
	for (const auto& [s, f] : windows) {
		if (s == shape && (f < 0 || f == frame)) {
			return true;
		}
	}
	return false;
}

Gbuf::Material Hd_object_table::material(int shape, int frame) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	const auto found = frame_materials.find({shape, frame});
	return found != frame_materials.end() ? Gbuf::Material(found->second) : material(shape);
}

Gbuf::Material Hd_object_table::material(int shape) {
	if (loaded_game != Game::get_game_type()) {
		load();
	}
	return shape >= 0 && size_t(shape) < materials.size() ? Gbuf::Material(materials[shape]) : Gbuf::Solid;
}
