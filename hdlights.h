/*
 *  hdlights.h - What the lighting renderer knows about objects (from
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

#ifndef HDLIGHTS_H
#define HDLIGHTS_H

#include "common_types.h"
#include "gbuffer.h"

#include <utility>
#include <map>
#include <set>
#include <vector>

/*
 *  How a magical object looks: its style, colour (or its own colours), and
 *  how strongly (1-3).
 */
struct Hd_magic {
	enum Style {
		Aura,      // An enchanted item: glows, lights its surroundings, motes rise.
		Portal,    // A moongate: a swirling, shimmering surface.
		Energy,    // Energy field: crackling arcs.
		Poison,    // Poison field: swirling green mist.
		Sleep,     // Sleep field: slow violet haze.
		Rift       // The Black Gate: veins of dark energy crawling through black.
	};
	Style style = Aura;
	bool  own   = false;    // Its own colours rather than r, g, b.
	float r = 0.5f, g = 0.7f, b = 1.0f;    // sRGB, 0-1.
	int   strength = 2;    // 0 (a hint: reagents) to 3.
};

/*
 *  How an object shines.
 */
struct Hd_light {
	int   brightness = -1;    // Game scale (candle 1, torch 5); < 0 = the game's.
	float r = 1, g = 0.58f, b = 0.28f;    // Linear colour.
	float flicker = 1;
	float height  = 0.8f;    // Within the object, 0 = bottom, 1 = top.
};

// River centreline, ordered downstream. Tile coordinates; radius in tiles,
// speed in world pixels/second. Kept separate from the animated water art.
struct Hd_river {
	int map = 0;
	float speed = 6, radius = 12;
	std::vector<std::pair<float, float>> points;
};

class Hd_object_table {
public:
	static Hd_object_table& get();

	// Light from a shape and frame listed in the table, or null.
	const Hd_light* light(int shape, int frame);
	// The default light for something the game says gives light.
	static const Hd_light& default_light();
	// Kind of surface a shape has.
	Gbuf::Material material(int shape);
	// ...or a frame of it, which may have one of its own (shape:frame).
	Gbuf::Material material(int shape, int frame);
	// Could the shape give light in any frame, per the table?
	bool may_light(int shape);
	// Does the lighting draw this shape itself (so it isn't painted)?
	bool is_hidden(int shape);
	// A swarm of insects (no shadow, no footprints)?
	bool is_swarm(int shape);
	// A lantern that sways in the wind (its light swinging, breathing)?
	bool sways(int shape);
	// A dragon: fire within it (its eyes and belly glow, its mouth
	// smoulders, its scales glimmer)?
	bool is_dragon(int shape);
	// Which kind: 0 none, 1 a red dragon (green eyes, gold belly), 2 a
	// drake (green; crimson eyes, a red belly).
	int dragon_kind(int shape);
	// How the shape looks if it's magical, or null.
	const Hd_magic* magic(int shape);
	// Is this effect sprite (sprites.vga) a spell's?  (Motes drift from it.)
	bool is_spell_sprite(int sprite);
	// Does smoke rise from the top of this shape (chimneys, open fires)?
	bool is_smoke(int shape);
	// Is this an open fire (campfires): smoke rises from it if it's outdoors?
	bool is_open_fire(int shape);
	// Does smoke rise from the roof above this shape (fireplaces, stoves)?
	bool is_hearth(int shape);
	// Does this shape let daylight into a room (windows, shutters, glass
	// walls), whatever its state?
	bool is_daylight(int shape);
	// Does this shape and frame let daylight in (open walls: lattices,
	// rails)?  (As well as the shapes above, in all their frames.)
	bool is_daylight(int shape, int frame);
	// Is this shape shut (closed shutters), letting only a little daylight in?
	bool is_shut(int shape);
	// Is this shape glass (flasks, bottles): drawn see-through?
	bool is_glass(int shape);
	// Is this shape gold (coins, nuggets, bars): it shines and sparkles?
	bool is_gold(int shape);
	// Non-emissive finishes use the free normal-plane tags (gbuffer.h).
	enum Finish : uint8 { Plain, Brush, Timber = 13, Masonry = 14, Wall = 15 };
	Finish finish(int shape);
	// Does this shape mark a dusty place (cobwebs, bones, coffins)?
	bool is_dusty(int shape);
	// Does nothing settle on this shape (flags, banners, signs: snow)?
	bool is_bare(int shape);
	// Is this a joined terrain piece, lit as a continuous top surface?
	bool is_joined(int shape);
	// Pieces that make one level thing (a bench): lit as one flat top.
	bool is_flat(int shape);
	// Desert ground: where the land has dunes (terrain.h).
	bool is_dunes(int shape);
	// Paved ground (streets, squares, docks): the land is kept level on it.
	bool is_paved(int shape);
	// Ground that is always snow or ice (Serpent Isle's north).
	bool is_snow(int shape);
	// A patch of the ground itself (a snowdrift), though the game gives it
	// a box: lit as the ground it lies in.
	bool is_patch(int shape, int frame);
	// Rock with snow lying on it (a mountain's snowy top): the snow in its
	// art is lit as snow, the rest as the rock it is.
	bool is_snowcap(int shape);
	// A piece of a range that's a slope from its box's top down to the
	// ground (Gbuf_stamp::ramp), or 0.
	uint8 slope(int shape, int frame);
	// Does this game have any such pieces?
	bool has_slopes();
	// How many lifts tall to light this shape as (its art lower and more
	// open than its box), or -1: as tall as its box.
	int lit_height(int shape);
	// Coastal surf whose boundary is animated by the water shader.
	bool is_surf(int shape);
	const std::vector<Hd_river>& river_paths();
	// Is this shape only dusted with snow (weeds, stones, small things)?
	bool is_dusted(int shape);
	// Does snow lie thick on this shape (pines)?
	bool is_laden(int shape);
	// Is this shape a fountain (with a jet of water in the middle)?
	bool is_fountain(int shape);
	// Does sunlight shine through this shape (a window) onto the floor?
	bool is_sunlit(int shape);
	// Is this shape and frame a window that glows when lit inside at night?
	bool is_window(int shape, int frame);
	// Does this shape and frame's shadow fall whole, not dappled through
	// gaps between its leaves (palms, cacti)?
	bool is_solid_shade(int shape, int frame);
	// Light for an effect sprite (sprites.vga) set in the table, or null.
	// In it, brightness < 0 and r < 0 mean "work it out from the sprite",
	// and flicker < 0 "flicker if it looks like fire".
	const Hd_light* sprite_light(int sprite);

private:
	struct Frame_light {
		int      frame;    // -1 = any.
		Hd_light light;
	};

	void                                  load();
	int                                   loaded_game = -1;    // Game type the table is for.
	std::vector<std::vector<Frame_light>> lights;              // By shape.
	std::vector<uint8>                    materials;           // By shape.
	std::map<std::pair<int, int>, uint8>  frame_materials;     // By shape and frame.
	std::vector<std::pair<int, Hd_light>> sprite_lights;       // (sprite, light).
	std::vector<std::pair<int, int>>      windows;             // (shape, frame or -1).
	std::vector<std::pair<int, int>>      solid_shades;        // (shape, frame or -1).
	std::vector<std::pair<int, int>>      daylight_frames;     // (shape, frame).
	std::vector<bool>                     hidden;              // By shape.
	std::vector<bool>                     swarm;               // By shape.
	std::vector<bool>                     sway;                // By shape.
	std::vector<uint8>                    dragon;              // By shape: the kind (0 none).
	std::vector<bool>                     sunlit;              // By shape.
	std::vector<bool>                     fountain;            // By shape.
	std::vector<bool>                     dusty;               // By shape.
	std::vector<bool>                     bare;                // By shape.
	std::vector<bool>                     joined;              // By shape.
	std::vector<bool>                     snowy;               // By shape.
	std::vector<bool>                     patch;               // By shape.
	std::vector<bool>                     snowcap;             // By shape.
	std::set<std::pair<int, int>>         patch_frames;        // By shape and frame.
	std::map<std::pair<int, int>, uint8>  slopes;              // By shape and frame.
	std::vector<bool>                     flat;                // By shape.
	std::vector<bool>                     dunes;               // By shape.
	std::vector<bool>                     paved;               // By shape.
	std::vector<int>                      lit_heights;         // By shape (-1: its box's).
	std::vector<bool>                     surf;                // By shape.
	std::vector<Hd_river>                 rivers;
	std::vector<bool>                     dusted;              // By shape.
	std::vector<bool>                     laden;               // By shape.
	std::vector<bool>                     glass;               // By shape.
	std::vector<Finish>                   finishes;
	std::vector<bool>                     gold;                // By shape.
	std::vector<bool>                     daylight;            // By shape.
	std::vector<bool>                     shut;                // By shape.
	std::vector<bool>                     smoke;               // By shape.
	std::vector<bool>                     hearth;              // By shape.
	std::vector<bool>                     open_fire;           // By shape.
	std::vector<int>                      spell_sprites;
	std::vector<std::pair<int, Hd_magic>> magics;              // (shape, look).
};

#endif
