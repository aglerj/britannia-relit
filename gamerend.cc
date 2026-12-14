/*
 *  gamerend.cc - Rendering methods.
 *
 *  Copyright (C) 1998-1999  Jeffrey S. Freedman
 *  Copyright (C) 2000-2025  The Exult Team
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

#include "gamerend.h"

#include "Gump.h"
#include "Gump_manager.h"
#include "actors.h"
#include "barge.h"
#include "cheat.h"
#include "chunks.h"
#include "climate.h"
#include "drag.h"
#include "effects.h"
#include "font.h"
#include "gameclk.h"
#include "gamemap.h"
#include "game.h"
#include "treelayer.h"
#include "gamewin.h"
#include "tactical.h"
#include "terrain.h"
#include "hdlights.h"
#include "ibuf8.h"
#include "ignore_unused_variable_warning.h"
#include "lightrender.h"
#include "objiter.h"
#include "palette.h"
#include "perf.h"
#include "monstinf.h"
#include "ready.h"
#include "schedule.h"
#include "sleeplapse.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <array>
#include <deque>
#include <iostream>
#include <map>
#include <tuple>
#include <utility>

/*
 *  Paint just the map with given top-left-corner tile.
 */

void Game_window::paint_map_at_tile(
		int x, int y, int w, int h,    // Clip to this area.
		int toptx, int topty,
		int skip_above    // Don't display above this lift.
) {
	const int savescrolltx = scrolltx;
	const int savescrollty = scrollty;
	const int saveskip     = skip_lift;
	scrolltx               = toptx;
	scrollty               = topty;
	skip_lift              = skip_above;
	map->read_map_data();    // Gather in all objs., etc.
	win->set_clip(x, y, w, h);
	render->paint_map(0, 0, get_width(), get_height());
	win->clear_clip();
	scrolltx  = savescrolltx;
	scrollty  = savescrollty;
	skip_lift = saveskip;
}

/*
 *  Figure offsets on screen.
 */

inline int Figure_screen_offset(
		int ch,       // Chunk #
		int scroll    // Top/left tile of screen.
) {
	// Watch for wrapping.
	int t = ch * c_tiles_per_chunk - scroll;
	if (t < -c_num_tiles / 2) {
		t += c_num_tiles;
	}
	t %= c_num_tiles;
	return t * c_tilesize;
}

/*
 *  Show the outline around a chunk.
 */

inline void Paint_chunk_outline(
		Game_window* gwin,
		int          pixel,    // Pixel value to use.
		int cx, int cy,        // Chunk coords.
		int tnum,              // Terrain #.
		int xoff, int yoff     // Where chunk was painted.
) {
	gwin->get_win()->fill8(pixel, c_chunksize, 1, xoff, yoff);
	gwin->get_win()->fill8(pixel, 1, c_chunksize, xoff, yoff);
	char text[40];    // Show chunk #.
	snprintf(text, sizeof(text), "(%d,%d)T%d", cx, cy, tnum);
	Shape_manager::get_instance()->paint_text(2, text, xoff + 2, yoff + 2);
}

/*
 *  Paint tile grid.
 */

static void Paint_grid(
		Game_window*   gwin,
		Xform_palette& xform    // For transparency.
) {
	Image_window8* win = gwin->get_win();
	// Paint grid at edit height.
	const int xtiles     = gwin->get_width() / c_tilesize;
	const int ytiles     = gwin->get_height() / c_tilesize;
	const int lift       = cheat.get_edit_lift();
	const int liftpixels = lift * (c_tilesize / 2) + 1;
	for (int y = 0; y < ytiles; y++) {
		win->fill_translucent8(0, xtiles * c_tilesize, 1, -liftpixels, y * c_tilesize - liftpixels, xform);
	}
	for (int x = 0; x < xtiles; x++) {
		win->fill_translucent8(0, 1, ytiles * c_tilesize, x * c_tilesize - liftpixels, -liftpixels, xform);
	}
}

/*
 *  Highlight selected chunks.
 */

static void Paint_selected_chunks(
		Game_window*   gwin,
		Xform_palette& xform,    // For transparency.
		int start_chunkx, int start_chunky, int stop_chunkx, int stop_chunky) {
	Game_map*      map = gwin->get_map();
	Image_window8* win = gwin->get_win();
	int            cx;
	int            cy;    // Chunk #'s.
	// Paint all the flat scenery.
	for (cy = start_chunky; cy != stop_chunky; cy = INCR_CHUNK(cy)) {
		const int yoff = Figure_screen_offset(cy, gwin->get_scrollty()) - gwin->get_scrollty_lo();
		for (cx = start_chunkx; cx != stop_chunkx; cx = INCR_CHUNK(cx)) {
			Map_chunk* chunk = map->get_chunk(cx, cy);
			if (!chunk->is_selected()) {
				continue;
			}
			const int xoff = Figure_screen_offset(cx, gwin->get_scrolltx()) - gwin->get_scrolltx_lo();
			win->fill_translucent8(0, c_chunksize, c_chunksize, xoff, yoff, xform);
		}
	}
}

/*
 *  What painting an object records in the lighting G-buffer: its 3D box,
 *  given the screen location of its hot spot.
 */

/*
 *  How bright a light an object gives, on the game's scale (candle 1, torch
 *  5), from hd_lights.txt or else the game's own data.  0 if none.
 */

static int Light_brightness(const Game_object* obj, const Hd_light** kind = nullptr) {
	const int       frame = obj->get_framenum();
	const Hd_light* k     = Hd_object_table::get().light(obj->get_shapenum(), frame);
	if (kind) {
		*kind = k;
	}
	if (k && k->brightness >= 0) {
		return k->brightness;
	}
	return std::max(obj->get_info().get_object_light(frame), 0);
}

/*
 *  Floors and carpets: thin building pieces, laid edge to edge.
 */
static bool Is_floor_piece(const Shape_info& info) {
	return info.get_shape_class() == Shape_info::building && info.get_3d_height() <= 1;
}

/*
 *  Where floor pieces have their tops on each tile of a chunk: a bit per
 *  lift (0-15).  Made again when a few seconds old.
 */
struct Chunk_floors {
	std::array<uint16, c_tiles_per_chunk * c_tiles_per_chunk> tops{};
	Uint64                                                    made = 0;
};

static const Chunk_floors& Floors_of(int cx, int cy, Uint64 now) {
	static std::map<int, Chunk_floors> cache;
	const int                          key = cy * c_num_chunks + cx;
	auto                               it  = cache.find(key);
	if (it != cache.end() && now - it->second.made < 3000) {
		return it->second;
	}
	if (cache.size() > 800) {
		cache.clear();
	}
	Chunk_floors& f = cache[key];
	f.tops.fill(0);
	f.made        = now;
	Game_map* map = Game_window::get_instance()->get_map();
	// (Pieces are kept in the chunk of their south-east tile and reach west
	// and north from it, so those in the chunks east and south, too.)
	for (int dy = 0; dy <= 1; dy++) {
		for (int dx = 0; dx <= 1; dx++) {
			Map_chunk* chunk = map->get_chunk((cx + dx) % c_num_chunks, (cy + dy) % c_num_chunks);
			if (!chunk) {
				continue;
			}
			Object_iterator next(chunk->get_objects());
			Game_object*    obj;
			while ((obj = next.get_next()) != nullptr) {
				const Shape_info& info = obj->get_info();
				const int         top  = obj->get_lift() + info.get_3d_height();
				if (obj->as_actor() || top > 15 || !Is_floor_piece(info)) {
					continue;
				}
				const int frame = obj->get_framenum();
				const int ex    = dx * c_tiles_per_chunk + obj->get_tx();
				const int ey    = dy * c_tiles_per_chunk + obj->get_ty();
				const int sx    = ex - info.get_3d_xtiles(frame) + 1;
				const int sy    = ey - info.get_3d_ytiles(frame) + 1;
				for (int ty = std::max(sy, 0); ty <= std::min(ey, c_tiles_per_chunk - 1); ty++) {
					for (int tx = std::max(sx, 0); tx <= std::min(ex, c_tiles_per_chunk - 1); tx++) {
						f.tops[size_t(ty * c_tiles_per_chunk + tx)] |= uint16(1u << top);
					}
				}
			}
		}
	}
	return f;
}

// Is a floor piece's top at lift 'top' on the tile (absolute)?
static bool Floor_top_at(int tx, int ty, int top, Uint64 now) {
	tx                    = (tx + c_num_tiles) % c_num_tiles;
	ty                    = (ty + c_num_tiles) % c_num_tiles;
	const Chunk_floors& f = Floors_of(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk, now);
	return f.tops[size_t((ty % c_tiles_per_chunk) * c_tiles_per_chunk + tx % c_tiles_per_chunk)] & (1u << top);
}

/*
 *  Where the pieces of mountain ranges ('joined' in hd_lights.txt) stand on
 *  each tile of a chunk: a bit per lift they fill (0-15).  Made again when
 *  a few seconds old.
 */
static const Chunk_floors& Ranges_of(int cx, int cy, Uint64 now) {
	static std::map<int, Chunk_floors> cache;
	const int                          key = cy * c_num_chunks + cx;
	auto                               it  = cache.find(key);
	if (it != cache.end() && now - it->second.made < 3000) {
		return it->second;
	}
	if (cache.size() > 800) {
		cache.clear();
	}
	Chunk_floors& f = cache[key];
	f.tops.fill(0);
	f.made                 = now;
	Game_map*        map   = Game_window::get_instance()->get_map();
	Hd_object_table& table = Hd_object_table::get();
	// (Pieces are kept in the chunk of their south-east tile and reach west
	// and north from it, so those in the chunks east and south, too.)
	for (int dy = 0; dy <= 1; dy++) {
		for (int dx = 0; dx <= 1; dx++) {
			Map_chunk* chunk = map->get_chunk((cx + dx) % c_num_chunks, (cy + dy) % c_num_chunks);
			if (!chunk) {
				continue;
			}
			Object_iterator next(chunk->get_objects());
			Game_object*    obj;
			while ((obj = next.get_next()) != nullptr) {
				const Shape_info& info = obj->get_info();
				const int         lift = obj->get_lift();
				const int         top  = std::min(lift + info.get_3d_height(), 16);
				if (obj->as_actor() || lift > 15 || top <= lift || !table.is_joined(obj->get_shapenum())) {
					continue;
				}
				// (A tall piece is drawn a lift higher, its top level with the
				// shallow caps beside it (Object_stamp): it fills that lift too.)
				const int  reach = std::min(info.get_3d_height() > 1 ? top + 1 : top, 16);
				const auto bits  = uint16(((1u << reach) - 1) & ~((1u << lift) - 1));
				const int  frame = obj->get_framenum();
				const int  ex    = dx * c_tiles_per_chunk + obj->get_tx();
				const int  ey    = dy * c_tiles_per_chunk + obj->get_ty();
				const int  sx    = ex - info.get_3d_xtiles(frame) + 1;
				const int  sy    = ey - info.get_3d_ytiles(frame) + 1;
				for (int ty = std::max(sy, 0); ty <= std::min(ey, c_tiles_per_chunk - 1); ty++) {
					for (int tx = std::max(sx, 0); tx <= std::min(ex, c_tiles_per_chunk - 1); tx++) {
						f.tops[size_t(ty * c_tiles_per_chunk + tx)] |= bits;
					}
				}
			}
		}
	}
	return f;
}

// Does a piece of a mountain range fill the tile (absolute) at 'lift'?
static bool Range_at(int tx, int ty, int lift, Uint64 now) {
	tx                    = (tx + c_num_tiles) % c_num_tiles;
	ty                    = (ty + c_num_tiles) % c_num_tiles;
	const Chunk_floors& f = Ranges_of(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk, now);
	return f.tops[size_t((ty % c_tiles_per_chunk) * c_tiles_per_chunk + tx % c_tiles_per_chunk)] & (1u << lift);
}

/*
 *  The lifts a mountain's slope ('slope' in hd_lights.txt) fills on a tile
 *  (absolute), a bit each, or 0: none stands there.  Kept by chunk, made
 *  again when a few seconds old.
 */
static uint16 Slope_at(int tx, int ty, Uint64 now) {
	Hd_object_table& table = Hd_object_table::get();
	if (!table.has_slopes()) {
		return 0;
	}
	tx = (tx + c_num_tiles) % c_num_tiles;
	ty = (ty + c_num_tiles) % c_num_tiles;
	static std::map<int, Chunk_floors> cache;
	const int                          cx  = tx / c_tiles_per_chunk;
	const int                          cy  = ty / c_tiles_per_chunk;
	const int                          key = cy * c_num_chunks + cx;
	auto                               it  = cache.find(key);
	if (it == cache.end() || now - it->second.made >= 3000) {
		if (cache.size() > 800) {
			cache.clear();
		}
		Chunk_floors& f = cache[key];
		f.tops.fill(0);
		f.made        = now;
		Game_map* map = Game_window::get_instance()->get_map();
		// (Kept in the chunk of their south-east tile: as Ranges_of.)
		for (int dy = 0; dy <= 1; dy++) {
			for (int dx = 0; dx <= 1; dx++) {
				Map_chunk* chunk = map->get_chunk((cx + dx) % c_num_chunks, (cy + dy) % c_num_chunks);
				if (!chunk) {
					continue;
				}
				Object_iterator next(chunk->get_objects());
				Game_object*    obj;
				while ((obj = next.get_next()) != nullptr) {
					const int frame = obj->get_framenum();
					const int lift  = obj->get_lift();
					if (obj->as_actor() || lift > 15 || table.slope(obj->get_shapenum(), frame) == 0) {
						continue;
					}
					const Shape_info& info = obj->get_info();
					const int         top  = std::min(lift + info.get_3d_height(), 16);
					const auto        bits = uint16(((1u << top) - 1) & ~((1u << lift) - 1));
					const int         ex   = dx * c_tiles_per_chunk + obj->get_tx();
					const int         ey   = dy * c_tiles_per_chunk + obj->get_ty();
					const int         sx   = ex - info.get_3d_xtiles(frame) + 1;
					const int         sy   = ey - info.get_3d_ytiles(frame) + 1;
					for (int y = std::max(sy, 0); y <= std::min(ey, c_tiles_per_chunk - 1); y++) {
						for (int x = std::max(sx, 0); x <= std::min(ex, c_tiles_per_chunk - 1); x++) {
							f.tops[size_t(y * c_tiles_per_chunk + x)] |= bits;
						}
					}
				}
			}
		}
		it = cache.find(key);
	}
	return it->second.tops[size_t((ty % c_tiles_per_chunk) * c_tiles_per_chunk + tx % c_tiles_per_chunk)];
}

/*
 *  The waves in a flying carpet's cloth: how far they've rolled (radians),
 *  and how much it's flying (0 hovering, 1 under way; eased, so they don't
 *  jump as it sets off or stops).  Slowly while it hovers, faster as it
 *  flies.
 */
static std::pair<float, float> Carpet_waves(const Barge_object* b) {
	static Uint64 last  = 0;
	static float  phase = 0;
	static float  pace  = 0;
	const Uint64  now   = SDL_GetTicks();
	if (now != last) {
		const float dt = last ? std::min(float(now - last) / 1000.0f, 0.1f) : 0.0f;
		pace += ((b->is_moving() ? 1.0f : 0.0f) - pace) * std::min(dt * 2.0f, 1.0f);
		// (A wave rolls back at 10 units a second hovering, 34 flying.)
		phase = std::fmod(phase + dt * (2.2f + 5.4f * pace), 6.2831853f * 1000.0f);
		last  = now;
	}
	return {phase, pace};
}

static Gbuf::Material Flat_kind(int tx, int ty);

// A flat piece of water (a swamp's bubbles, say) lying in a swamp: more of
// the ground round it is bog than water.  (Taken for water, it showed as a
// square of open water in the bog.)
static bool In_swamp(const Game_object* obj, int xtiles, int ytiles) {
	const Tile_coord t     = obj->get_tile();
	int              swamp = 0;
	int              water = 0;
	for (int ty = t.ty - ytiles; ty <= t.ty + 1; ty++) {
		for (int tx = t.tx - xtiles; tx <= t.tx + 1; tx++) {
			const Gbuf::Material m = Flat_kind(tx, ty);
			swamp += m == Gbuf::Swamp ? 1 : 0;
			water += m == Gbuf::Water ? 1 : 0;
		}
	}
	return swamp > water;
}

// 'on_land': lit as standing on the land there (terrain.h).  Not the flat
// pieces of ground painted with the flats: those slope with it, as they're
// given the land's lie a pixel at a time (Paint_terrain_relief).
static Gbuf_stamp Object_stamp(const Game_object* obj, int x, int y, bool on_land = true) {
	const Shape_info& info  = obj->get_info();
	const int         frame = obj->get_framenum();
	const bool        actor = obj->as_actor() != nullptr;
	// A patch of the ground (a snowdrift): the game gives it a box a lift
	// tall, but it's the ground there, no higher.  (As a box each stood out
	// as a square slab, with sides and a shadow.)
	const bool patch  = !actor && obj->get_lift() == 0 && Hd_object_table::get().is_patch(obj->get_shapenum(), obj->get_framenum());
	const int  height = patch ? 0 : info.get_3d_height();
	Gbuf_stamp s      = Gbuf_stamp::object_box(
            x, y, obj->get_lift(), info.get_3d_xtiles(frame), info.get_3d_ytiles(frame), height, actor ? Gbuf::Actor : 0);
	s.material = actor ? Gbuf::Person : Hd_object_table::get().material(obj->get_shapenum(), obj->get_framenum());
	// (Lit as lower than its box: its art is lower and more open.)
	if (const int lifts = actor ? -1 : Hd_object_table::get().lit_height(obj->get_shapenum()); lifts >= 0) {
		s.zb = std::min(s.zb, s.za + 4 * lifts);
	}
	// Flat water pieces (ships also have the water flag, but aren't flat).
	// (Unless they're pieces of swamp, or lie in one.)  Swamp pieces lie in
	// the ground, as the bog's flats do: not floating, as a ship's.
	const bool flat = !actor && height == 0;
	if (flat && info.is_water() && s.material != Gbuf::Swamp && In_swamp(obj, info.get_3d_xtiles(frame), info.get_3d_ytiles(frame))) {
		s.material = Gbuf::Swamp;
	}
	if (flat && info.is_water() && s.material != Gbuf::Swamp) {
		s.material = Gbuf::Water;
	} else if (flat && (s.material == Gbuf::Swamp || s.material == Gbuf::Snow)) {
		s.flags |= Gbuf::Ground;
	} else if (!actor && (info.is_water() || obj->as_barge() || Game_window::get_instance()->get_render()->is_ship_part(obj))) {
		s.flags |= Gbuf::Floating;    // A ship (they float).
	}
	if (!actor && Hd_object_table::get().is_bare(obj->get_shapenum())) {
		s.flags |= Gbuf::Bare;
	}
	if (!actor && info.is_door()) {
		s.flags |= Gbuf::Door;
	}
	switch (s.material) {
	case Gbuf::Lava:
	case Gbuf::Swamp:    // Lies flat in the ground.
		s.bevel = 0;
		break;
	case Gbuf::Water:    // Pieces of shore, ground: flat (a bevel creased the
	case Gbuf::Sand:     // ground along their edges).
	case Gbuf::Track:
	case Gbuf::Grass:
		s.bevel = info.get_3d_height() == 0 ? 0.0f : 2.5f;
		break;
	case Gbuf::Snow:    // Floes and drifts lie flat; snow mountains are rounded, as rock.
		if (height == 0) {
			s.bevel = 0;
			break;
		}
		[[fallthrough]];
	case Gbuf::Forest:
	case Gbuf::Organic:
	case Gbuf::Stone:
	case Gbuf::Person:    // Rounded all over.
		s.bevel = std::max(0.75f * std::max({s.xb - s.xa, s.yb - s.ya, s.zb - s.za}), 4.0f);
		// (Not the big flat pieces mountains are laid with: each a dome,
		// they showed as a grid of lumps; the art's relief shades them.)
		// (Level all over their top, as roofs are: where two meet, the thin
		// strip of one's side showed as a line.)
		// (But a mound of snow by itself is a low dome: flat-topped, it
		// was a slab lying on the snowfield.)
		if (!actor && !(s.material == Gbuf::Snow && !Hd_object_table::get().is_joined(obj->get_shapenum()))
			&& info.get_3d_xtiles(frame) >= 4 && info.get_3d_ytiles(frame) >= 4 && info.get_3d_height() <= 1) {
			s.bevel    = 0;
			s.snap_top = s.zb - s.za + 1;
		}
		break;
	case Gbuf::Roof:    // Roofs only show their tops; this hides the seams
						// where the pieces meet.
		s.bevel    = 3;
		s.snap_top = s.zb - s.za + 1;
		break;
	default:
		s.bevel = 2.5f;
		// Art that begins so far below where its box's top would be drawn
		// that none of that top shows is of a thing that much lower than the
		// box says (a bridge's rail along the span: the same shape as the
		// rail down its steps, drawn lower).  With the box, the art's own top
		// was all taken for the thing's side, and the rounded edge lit along
		// its far side, a bright line there.  Lit as that low: its top where
		// the art has it, the edge along the top's near side, as the others'.
		if (!actor && info.get_3d_height() > 1) {
			if (const Shape_frame* shape = obj->get_shape()) {
				const int top_rows = 8 * info.get_3d_ytiles(frame);
				const int short_by = top_rows + 4 * info.get_3d_height() - 1 - shape->get_yabove();
				if (short_by >= top_rows - 2) {
					s.zb = std::max(s.zb - short_by, s.za + 4);
				}
			}
		}
		break;
	}
	// Mountain ranges include tall, narrow pieces as well as flat ones.
	// Their box sides are joins, not exposed edges: let the art's relief
	// describe the rock without rounding each piece into a separate lump.
	if (!actor && Hd_object_table::get().is_joined(obj->get_shapenum())) {
		// The shallow cap sits on the tall edge's collision box and is
		// itself one lift thick. Align the edge with that visible cap;
		// otherwise contact shadows still draw a line along their join.
		if (info.get_3d_height() > 1) {
			s.zb += 4;
		}
		s.bevel    = 0;
		s.snap_top = s.zb - s.za + 1;
		// Where the range ends to the east or south, though, that side is
		// its rock face, drawn sloping down to the ground: lit level with
		// the top, it shone in full sun right up to the shadow it cast at
		// its foot.  (Hidden behind the next piece where the range goes on.)
		const Tile_coord t   = obj->get_tile();
		const int        top = std::min(obj->get_lift() + info.get_3d_height(), 16) - 1;
		const Uint64     now = SDL_GetTicks();
		// (Its side is the range's edge where most of it is open: a big
		// piece over a cave's mouth, open beside the doors for a couple of
		// its tiles, was rounded off its whole length, a dark line down the
		// rock.)
		if (top >= 0) {
			const int ys   = info.get_3d_ytiles(frame);
			const int xs   = info.get_3d_xtiles(frame);
			int       east = 0;
			int       south = 0;
			for (int i = 0; i < ys; i++) {
				east += Range_at(t.tx + 1, t.ty - i, top, now) ? 0 : 1;
			}
			for (int i = 0; i < xs; i++) {
				south += Range_at(t.tx - i, t.ty + 1, top, now) ? 0 : 1;
			}
			s.shoulder_east  = 2 * east > ys;
			s.shoulder_south = 2 * south > xs;
		}
	}
	// A piece that's a mountain's side, drawn sloping from the range's top
	// down to the ground (Serpent Isle's snow mountains): lit as that slope.
	// (As a block, level with the top, the range was a slab with a sheer
	// edge, and its shadow a block's.)
	if (const uint8 way = actor ? 0 : Hd_object_table::get().slope(obj->get_shapenum(), frame); way != 0) {
		s.ramp      = way;
		s.ramp_rise = 4 * info.get_3d_height();
		// (Its box's corner is its south-east tile's, on the ground.)
		const Tile_coord t = obj->get_tile();
		s.ramp_ox          = (t.tx + 1) * c_tilesize - s.xb + (s.za - 4 * obj->get_lift());
		s.ramp_oy          = (t.ty + 1) * c_tilesize - s.yb + (s.za - 4 * obj->get_lift());
	}
	if (actor && obj->as_actor()->is_in_party()) {
		s.material |= Gbuf::Party;
	}
	if (!actor && Hd_object_table::get().is_dusted(obj->get_shapenum())) {
		s.material |= Gbuf::Dusted;
	}
	if (!actor && Hd_object_table::get().is_laden(obj->get_shapenum())) {
		s.material |= Gbuf::Laden;
	}
	// A thin thing held up well off the ground (a lattice roof on posts, an
	// awning; not a house's roof, under which the walls are solid): the
	// shadow trace takes it as solid only through its own thickness.
	if (!actor && info.get_3d_height() <= 1 && s.za >= 12 && s.material != Gbuf::Roof) {
		s.material |= Gbuf::Raised;
	}
	// Pieces that make one level thing (a bench): their art runs on over
	// the next piece's box, so the box's side came out as a groove between
	// them; lit as one continuous top, as roofs are.
	if (!actor && Hd_object_table::get().is_flat(obj->get_shapenum())) {
		s.snap_top = s.zb - s.za + 1;
	}
	// A flying carpet's cloth, aloft: it ripples, the waves rolling back
	// from the way it flies (and gently while it hovers).
	if (const Barge_object* b = actor ? nullptr : Game_window::get_instance()->get_flying_carpet();
		b && obj->get_lift() == b->get_lift() && b->is_grouped_member(obj)) {
		static constexpr int ways[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};    // (Back from facing N, E, S, W.)
		constexpr float      k          = 6.2831853f / 28.0f;                  // (A wave every 3.5 tiles.)
		const int*           back       = ways[b->get_dir() & 3];
		const auto [phase, pace]        = Carpet_waves(b);
		int bx;
		int by;
		Game_window::get_instance()->get_shape_location(b, bx, by);
		// (Its south-east corner, so the waves go with it.)
		const float ox = float(bx + 1 + 4 * b->get_lift());
		const float oy = float(by + 1 + 4 * b->get_lift());
		s.ripple_kx    = k * float(back[0]);
		s.ripple_ky    = k * float(back[1]);
		s.ripple_phase = s.ripple_kx * ox + s.ripple_ky * oy + phase;
		s.ripple       = (0.25f + 0.2f * pace) * float(std::min(b->get_lift(), 4)) / 4.0f;
	}
	// Floors and carpets: where the next piece carries the floor on at the
	// same level, there's no edge to round off (the bevel showed as a line
	// at every join).  Ones with no thickness lie flush all round.
	if (!actor && Is_floor_piece(info)) {
		const int height = info.get_3d_height();
		const int top    = obj->get_lift() + height;
		if (height == 0) {
			s.joined_east = s.joined_south = true;
		} else if (top <= 15) {
			const Tile_coord t   = obj->get_tile();
			const Uint64     now = SDL_GetTicks();
			s.joined_east = s.joined_south = true;
			for (int i = 0; i < info.get_3d_ytiles(frame) && s.joined_east; i++) {
				s.joined_east = Floor_top_at(t.tx + 1, t.ty - i, top, now);
			}
			for (int i = 0; i < info.get_3d_xtiles(frame) && s.joined_south; i++) {
				s.joined_south = Floor_top_at(t.tx - i, t.ty + 1, top, now);
			}
		}
	}
	// Glow (32 = 1): even a candle flame shines, a lamp about twice as much.
	const int brightness = (s.material & 15) == Gbuf::Lava ? 0 : Light_brightness(obj);
	s.glow               = uint8(brightness > 0 ? std::min(24 + brightness * 3, 40) : 0);
	// (A tall, thin light: only its tip, the flame, glows.  On a lamp post
	// the tip is the whole lantern, its glass a good way down from the top
	// of its cap: the tip takes in two fifths of the art there.)
	if (brightness > 0 && info.get_3d_xtiles(frame) <= 1 && info.get_3d_ytiles(frame) <= 1) {
		if (const Shape_frame* fr = obj->get_shape(); fr && fr->get_yabove() + fr->get_ybelow() >= 14) {
			const int reach = fr->get_xleft() + fr->get_yabove();
			s.glow_min_e    = reach + 2 + 2 * s.za - std::max(10, reach * 2 / 5);
		}
	}
	if (Game_window::get_instance()->get_render()->is_window_lit(obj)) {
		s.glow_min_e = -(1 << 20);
		s.glow       = 20;    // Stained glass colours.
		s.pane_glow = 22;    // Clear panes.
	}
	// A dragon: the fire within shows through its art (its eyes, the gold
	// plates of its belly), and its scales glimmer (glow kind 9; a drake,
	// green with crimson eyes and a red belly, 10).
	if (const int kind = actor ? Hd_object_table::get().dragon_kind(obj->get_shapenum()) : 0) {
		s.glow_kind  = uint8(8 + kind);
		s.glow       = 32;
		s.glow_min_e = -(1 << 20);
	}
	// Gold: a metal sheen, and glints flashing off it (glow kind 11; it
	// gives off no light of its own).
	if (!actor && s.glow == 0 && Hd_object_table::get().is_gold(obj->get_shapenum())) {
		s.glow_kind = 11;
	}
	// Leaves whose shadow falls whole, not dappled (glow kind 12; no light
	// of its own): palms, cacti.
	if (!actor && s.glow == 0 && s.glow_kind == 0
		&& Hd_object_table::get().is_solid_shade(obj->get_shapenum(), obj->get_framenum())) {
		s.glow_kind = 12;
	}
	if (!actor && s.glow == 0 && s.glow_kind == 0 && (s.material & 15) == Gbuf::Solid) {
		const auto finish = Hd_object_table::get().finish(obj->get_shapenum());
		if (finish >= Hd_object_table::Timber) {
			s.glow_kind = uint8(finish);
		}
	}
	Game_render::apply_magic_glow(s, obj->get_shapenum());
	if (on_land) {
		s.raise(Terrain::get().under_object(obj));    // (As it's drawn, when the land's raised.)
	}
	return s;
}

bool Game_render::apply_magic_glow(Gbuf_stamp& s, int shape) {
	const Hd_magic* m = Hd_object_table::get().magic(shape);
	if (!m) {
		return false;
	}
	static constexpr uint8 kinds[] = {2, 3, 4, 5, 6, 7};    // By style (see gbuffer.h).
	uint8                  kind    = kinds[m->style];
	if (m->style == Hd_magic::Aura && !m->own) {
		// Hue, 16-255.
		const float mx = std::max({m->r, m->g, m->b});
		const float mn = std::min({m->r, m->g, m->b});
		float       h  = 0;
		if (mx > mn) {
			h = mx == m->r ? (m->g - m->b) / (mx - mn) : mx == m->g ? 2 + (m->b - m->r) / (mx - mn) : 4 + (m->r - m->g) / (mx - mn);
			h = std::fmod(h / 6 + 1, 1.0f);
		}
		kind = uint8(16 + std::lround(h * 239));
	}
	s.glow_kind = kind;
	s.glow_min_e = -(1 << 20);    // (All of it.)
	s.glow      = uint8(std::max<int>(s.glow, 10 + 10 * m->strength));
	// Fields are see-through: their pixels keep what's behind.
	s.pane_kind = kind;
	s.pane_glow = s.glow;
	return true;
}

void Game_render::apply_aura(Gbuf_stamp& s, float hue, int glow) {
	s.glow_kind = uint8(16 + std::lround(std::fmod(hue + 1, 1.0f) * 239));
	s.glow      = uint8(std::clamp(glow, 0, 255));
}

float Game_render::enchantment_hue(const Game_object* actor) {
	// In the order the game shows them.
	if (actor->get_flag(Obj_flags::charmed)) {
		return 0.92f;    // Pink.
	} else if (actor->get_flag(Obj_flags::paralyzed)) {
		return 0.58f;    // Pale blue.
	} else if (actor->get_flag(Obj_flags::protection)) {
		return 0.12f;    // Gold.
	} else if (actor->get_flag(Obj_flags::cursed)) {
		return 0.78f;    // Purple.
	} else if (actor->get_flag(Obj_flags::poisoned)) {
		return 0.33f;    // Green.
	}
	return -1;
}

/*
 *  Just paint terrain.  This is for terrain_editing mode.
 */

void Game_render::paint_terrain_only(int start_chunkx, int start_chunky, int stop_chunkx, int stop_chunky) {
	Game_window*   gwin = Game_window::get_instance();
	Game_map*      map  = gwin->map;
	Shape_manager* sman = Shape_manager::get_instance();
	int            cx;
	int            cy;    // Chunk #'s.
	// Paint all the flat scenery.
	for (int pass = 1; pass <= 3; pass++) {
		for (cy = start_chunky; cy != stop_chunky; cy = INCR_CHUNK(cy)) {
			const int yoff = Figure_screen_offset(cy, gwin->scrollty) - gwin->get_scrollty_lo();
			for (cx = start_chunkx; cx != stop_chunkx; cx = INCR_CHUNK(cx)) {
				const int xoff = Figure_screen_offset(cx, gwin->scrolltx) - gwin->get_scrolltx_lo();
				if (pass < 3) {
					Map_chunk* chunk = map->get_chunk(cx, cy);
					chunk->get_terrain()->render_all(cx, cy, pass);
				}
				if (cheat.in_map_editor() && pass == 3) {
					Paint_chunk_outline(gwin, sman->get_special_pixel(HIT_PIXEL), cx, cy, map->get_terrain_num(cx, cy), xoff, yoff);
				}
			}
		}
	}
	// Paint tile grid if desired.
	if (cheat.show_tile_grid()) {
		Paint_grid(gwin, sman->get_xform(16));
	}
}

/*
 *  Paint just the map and its objects (no gumps, effects).
 *  (The caller should set/clear clip area.)
 *
 *  Output: # light-sources found.
 */

/*
 *  Relief (terrain.h): the ground just painted (the flats, and flat pieces
 *  of ground at lift 0: still level, at 0, in the surface plane) given the
 *  height and slope of the land, a pixel at a time.  It stays where it's
 *  drawn: only how it's lit changes.  Heights between a tile's corners,
 *  and slopes between the corners' (each from the corners either side of
 *  it), so the land is shaded smoothly, not tile by tile.
 */
static void Paint_terrain_relief(Game_window* gwin, int x, int y, int w, int h) {
	Terrain&       terrain = Terrain::get();
	Image_buffer8* ib      = gwin->get_win()->get_ib8();
	uint32*        gbits   = ib->get_gbuffer();
	uint32*        nbits   = ib->get_gnormals();
	if (!terrain.active() || !gbits || !nbits) {
		return;
	}
	const Uint64 start = SDL_GetPerformanceCounter();
	int          cx;
	int          cy;
	int          cw;
	int          ch;
	ib->get_clip(cx, cy, cw, ch);
	const int x0 = std::max(x, cx);
	const int y0 = std::max(y, cy);
	const int x1 = std::min(x + w, cx + cw);
	const int y1 = std::min(y + h, cy + ch);
	if (x0 >= x1 || y0 >= y1) {
		return;
	}
	const int pitch = int(ib->get_line_width());
	const int wx    = gwin->get_view_px();
	const int wy    = gwin->get_view_py();
	auto      tile  = [](int px) {
        return px >= 0 ? px / c_tilesize : -((-px + c_tilesize - 1) / c_tilesize);
	};
	// The corners round the tiles, and one more each way (for the slopes).
	const int                 tx0 = tile(x0 + wx) - 1;
	const int                 ty0 = tile(y0 + wy) - 1;
	const int                 gw  = tile(x1 - 1 + wx) + 2 - tx0 + 1;
	const int                 gh  = tile(y1 - 1 + wy) + 2 - ty0 + 1;
	static std::vector<uint8> grid;
	grid.resize(size_t(gw) * gh);
	terrain.fill(tx0, ty0, gw, gh, grid.data(), gw);
	auto q = [&](int i, int j) {
		return float(grid[size_t(j) * gw + i]);
	};
	constexpr uint32 skip = uint32(Gbuf::Unlit | Gbuf::Actor) << 16;
	for (int tj = 1; tj < gh - 2; tj++) {
		for (int ti = 1; ti < gw - 2; ti++) {
			uint8 most = 0;
			for (int j = tj - 1; j <= tj + 2; j++) {
				for (int i = ti - 1; i <= ti + 2; i++) {
					most = std::max(most, grid[size_t(j) * gw + i]);
				}
			}
			if (most == 0) {    // (Level, at 0, all round: as it was.)
				continue;
			}
			// At the tile's corners: the height (world units), and how much
			// it rises per pixel east and south.
			float hz[2][2];
			float gx[2][2];
			float gy[2][2];
			for (int b = 0; b < 2; b++) {
				for (int a = 0; a < 2; a++) {
					const int i = ti + a;
					const int j = tj + b;
					hz[b][a]    = 0.25f * q(i, j);
					gx[b][a]    = (q(i + 1, j) - q(i - 1, j)) / (4.0f * 2 * c_tilesize);
					gy[b][a]    = (q(i, j + 1) - q(i, j - 1)) / (4.0f * 2 * c_tilesize);
				}
			}
			auto mix = [](const float v[2][2], float u, float t) {
				const float top    = v[0][0] + (v[0][1] - v[0][0]) * u;
				const float bottom = v[1][0] + (v[1][1] - v[1][0]) * u;
				return top + (bottom - top) * t;
			};
			const int sx0 = (tx0 + ti) * c_tilesize - wx;    // The tile on the screen.
			const int sy0 = (ty0 + tj) * c_tilesize - wy;
			for (int py = std::max(sy0, y0); py < std::min(sy0 + c_tilesize, y1); py++) {
				const float t = (float(py - sy0) + 0.5f) / c_tilesize;
				for (int px = std::max(sx0, x0); px < std::min(sx0 + c_tilesize, x1); px++) {
					uint32& g = gbits[py * pitch + px];
					if ((g & 0xffu) != 0 || (g & skip) != 0) {
						continue;    // (Not level ground: something standing, raised or unlit.)
					}
					const float u = (float(px - sx0) + 0.5f) / c_tilesize;
					g             = (g & ~0xffu) | uint32(std::clamp(int(std::lround(mix(hz, u, t))), 0, 255));
					uint32& n     = nbits[py * pitch + px];
					const float k = terrain.params().shading;
					n             = (n & 0xffff0000u) | Gbuf::pack_normal(-k * mix(gx, u, t), -k * mix(gy, u, t), 1.0f);
				}
			}
		}
	}
	terrain.note_paint(double(SDL_GetPerformanceCounter() - start) * 1000.0 / double(SDL_GetPerformanceFrequency()));
}

int Game_render::paint_map(
		int x, int y, int w, int h    // Rectangle to cover.
) {
	Game_window*   gwin = Game_window::get_instance();
	Game_map*      map  = gwin->map;
	Shape_manager* sman = gwin->shape_man;
	render_seq++;    // Increment sequence #.
	order_next = 0;
	order_stack.clear();
	gwin->painted = true;
	Terrain::get().sync();

	const int scrolltx      = gwin->scrolltx;
	const int scrollty      = gwin->scrollty;
	int       light_sources = 0;    // Count light sources found.
	// Get chunks to start with, starting
	//   1 tile left/above.
	int start_chunkx = (scrolltx + x / c_tilesize - 1) / c_tiles_per_chunk;
	// Wrap around.
	start_chunkx     = (start_chunkx + c_num_chunks) % c_num_chunks;
	int start_chunky = (scrollty + y / c_tilesize - 1) / c_tiles_per_chunk;
	start_chunky     = (start_chunky + c_num_chunks) % c_num_chunks;
	// End 8 tiles to right.
	// The chunk limits were increased by 1 to support the Smooth Scrolling.
	// The same increase had to be added into the Game_map::read_map_data
	//   which builds the chunk cache that the Edit Terrain mode relies on.
	int stop_chunkx = 2 + (scrolltx + (x + w + c_tilesize - 2) / c_tilesize + c_tiles_per_chunk / 2) / c_tiles_per_chunk;
	int stop_chunky = 2 + (scrollty + (y + h + c_tilesize - 2) / c_tilesize + c_tiles_per_chunk / 2) / c_tiles_per_chunk;
	// Wrap around the world:
	stop_chunkx = (stop_chunkx + c_num_chunks) % c_num_chunks;
	stop_chunky = (stop_chunky + c_num_chunks) % c_num_chunks;
	if (!gwin->skip_lift) {    // Special mode for editing?
		paint_terrain_only(start_chunkx, start_chunky, stop_chunkx, stop_chunky);
		return 10;    // Pretend there's lots of light!
	}
	int cx;
	int cy;    // Chunk #'s.
	// Paint all the flat scenery.
	for (cy = start_chunky; cy != stop_chunky; cy = INCR_CHUNK(cy)) {
		const int yoff = Figure_screen_offset(cy, scrollty) - gwin->get_scrollty_lo();
		for (cx = start_chunkx; cx != stop_chunkx; cx = INCR_CHUNK(cx)) {
			const int xoff = Figure_screen_offset(cx, scrolltx) - gwin->get_scrolltx_lo();
			paint_chunk_flats(cx, cy, xoff, yoff);
		}
	}
	// Now the flat RLE terrain.
	for (cy = start_chunky; cy != stop_chunky; cy = INCR_CHUNK(cy)) {
		const int yoff = Figure_screen_offset(cy, scrollty) - gwin->get_scrollty_lo();
		for (cx = start_chunkx; cx != stop_chunkx; cx = INCR_CHUNK(cx)) {
			const int xoff = Figure_screen_offset(cx, scrolltx) - gwin->get_scrolltx_lo();
			paint_chunk_flat_rles(cx, cy, xoff, yoff);
		}
	}
	// The lie of the land (terrain.h), for the lighting.  (Raised, the
	// flats were given it as they were painted.)
	if (!Terrain::get().raised()) {
		Paint_terrain_relief(gwin, x, y, w, h);
	}
	// Draw the chunk grid in Map editor cheat mode.
	if (cheat.in_map_editor()) {
		for (cy = start_chunky; cy != stop_chunky; cy = INCR_CHUNK(cy)) {
			const int yoff = Figure_screen_offset(cy, scrollty) - gwin->get_scrollty_lo();
			for (cx = start_chunkx; cx != stop_chunkx; cx = INCR_CHUNK(cx)) {
				const int xoff = Figure_screen_offset(cx, scrolltx) - gwin->get_scrolltx_lo();
				Paint_chunk_outline(gwin, sman->get_special_pixel(HIT_PIXEL), cx, cy, map->get_terrain_num(cx, cy), xoff, yoff);
			}
		}
	}
	// Draw the chunks' objects
	//   diagonally NE.
	const int tmp_stopy = DECR_CHUNK(start_chunky);
	for (cy = start_chunky; cy != stop_chunky; cy = INCR_CHUNK(cy)) {
		for (int dx = start_chunkx, dy = cy; dx != stop_chunkx && dy != tmp_stopy; dx = INCR_CHUNK(dx), dy = DECR_CHUNK(dy)) {
			light_sources += paint_chunk_objects(dx, dy);
		}
	}
	for (cx = (start_chunkx + 1) % c_num_chunks; cx != stop_chunkx; cx = INCR_CHUNK(cx)) {
		for (int dx = cx, dy = (stop_chunky - 1 + c_num_chunks) % c_num_chunks; dx != stop_chunkx && dy != tmp_stopy;
			 dx = INCR_CHUNK(dx), dy = DECR_CHUNK(dy)) {
			light_sources += paint_chunk_objects(dx, dy);
		}
	}
	/// Dungeon Blackness (but disable in map editor mode)
	if (static_cast<int>(gwin->in_dungeon) >= gwin->skip_above_actor && !cheat.in_map_editor()) {
		paint_blackness(start_chunkx, start_chunky, stop_chunkx, stop_chunky, gwin->ice_dungeon ? 73 : 0);
	}

	// Outline selected objects.
	const Game_object_shared_vector& sel         = cheat.get_selected();
	const int                        render_skip = gwin->get_render_skip_lift();
	for (const auto& it : sel) {
		Game_object* obj = it.get();
		if (!obj->get_owner() && obj->get_lift() < render_skip) {
			obj->paint_outline(HIT_PIXEL);
		}
	}

	// Paint tile grid if desired.
	if (cheat.in_map_editor()) {
		if (cheat.show_tile_grid()) {
			Paint_grid(gwin, sman->get_xform(16));
		}
		if (cheat.get_edit_mode() == Cheat::select_chunks) {
			Paint_selected_chunks(gwin, sman->get_xform(13), start_chunkx, start_chunky, stop_chunkx, stop_chunky);
		}
	}
	return light_sources;
}

static int Get_light_strength(const Game_object* obj, const Game_object* av, int brightness) {
	// Note: originals do not seem to use center tile.
	const Tile_coord t1 = obj->get_center_tile();
	const Tile_coord t2 = av->get_center_tile();
	// Note: originals do not care about distance in Z. Maybe we should?
	const int dx = std::abs(Tile_coord::delta(t1.tx, t2.tx));
	const int dy = std::abs(Tile_coord::delta(t1.ty, t2.ty));
	// This seems to match the originals as far as distance effects go.
	const int dist_decay_factor = std::max(0, 75 - 2 * dx - 3 * dy);
	// Finally, return how bright this light is.
	return dist_decay_factor * brightness;
}

int Game_render::get_light_strength(const Game_object* obj, const Game_object* av) const {
	const Shape_info& info = obj->get_info();
	return Get_light_strength(obj, av, info.get_object_light(obj->get_framenum()));
}

/*
 *  A light's reach and strength from its brightness on the game's scale: a
 *  torch (5) reaches about 13 tiles, a candle (1) 5.
 */

static Point_light Light_for(const Hd_light& kind, int brightness) {
	// Bigger fires are brighter and reach further: a torch (5) about 14
	// tiles, a campfire (7) about 19.
	const float intensity = 1.0f + 0.4f * brightness;
	Point_light l{};
	l.radius  = 24.0f + 18.0f * brightness + 1.5f * brightness * brightness;
	l.r       = kind.r * intensity;
	l.g       = kind.g * intensity;
	l.b       = kind.b * intensity;
	l.flicker = kind.flicker;
	return l;
}

/*
 *  The light an effect sprite's frame gives off, worked out from its bright
 *  pixels: how many there are and their average colour.  Cached.
 */

namespace {
	struct Sprite_glow {
		int   pixels = 0;    // Bright pixels.
		float r = 0, g = 0, b = 0;    // Their average colour, linear, max 1.
	};
}    // namespace

static const Sprite_glow& Glow_of(const ShapeID& sprite) {
	static std::map<std::pair<int, int>, Sprite_glow> cache;
	const auto key = std::make_pair(sprite.get_shapenum(), sprite.get_framenum());
	auto       it  = cache.find(key);
	if (it != cache.end()) {
		return it->second;
	}
	Sprite_glow          glow;
	Shape_frame*         frame = sprite.get_shape();
	const unsigned char* pal   = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (frame && pal && frame->get_width() > 0 && frame->get_height() > 0) {
		Image_buffer8 ib(frame->get_width(), frame->get_height());
		ib.fill8(255);
		frame->paint(&ib, frame->get_xleft(), frame->get_yabove());
		float sum[3] = {0, 0, 0};
		for (int y = 0; y < frame->get_height(); y++) {
			for (int x = 0; x < frame->get_width(); x++) {
				const int c = ib.get_pixel8(x, y);
				if (c == 255) {
					continue;
				}
				const unsigned char* rgb    = pal + 3 * c;
				const int            bright = std::max({rgb[0], rgb[1], rgb[2]});
				const int            chroma = bright - std::min({rgb[0], rgb[1], rgb[2]});
				if (bright > 140 && (chroma > 30 || bright > 215)) {
					glow.pixels++;
					for (int i = 0; i < 3; i++) {
						sum[i] += std::pow(rgb[i] / 255.0f, 2.2f);
					}
				}
			}
		}
		const float top = std::max({sum[0], sum[1], sum[2]});
		if (top > 0) {
			glow.r = sum[0] / top;
			glow.g = sum[1] / top;
			glow.b = sum[2] / top;
		}
	}
	return cache.emplace(key, glow).first->second;
}

/*
 *  A dragon's head in a frame of its art: its mouth, in screen pixels from
 *  the hot spot, and whether its eyes are open.  A red dragon's eyes are
 *  the only green in the art (shut when it lies asleep); the mouth is a
 *  little below and in front of them, by the way the frame faces.  Asleep,
 *  the mouth is found from its teeth: the leftmost white in the art (in
 *  its upper part, awake: the horns are white too).  A drake's (kind 2)
 *  is found from the white alone: its fangs facing north, its left eye
 *  facing south (the mouth below and to the right of it).  Found once per
 *  frame and kept.
 */
namespace {
	struct Dragon_head {
		bool found = false;
		bool eyes  = false;    // Open.
		int  mx    = 0;
		int  my    = 0;
	};
}    // namespace

static const Dragon_head& Dragon_head_of(const ShapeID& id, int kind) {
	static std::map<std::pair<int, int>, Dragon_head> cache;
	const auto key = std::make_pair(id.get_shapenum(), id.get_framenum());
	auto       it  = cache.find(key);
	if (it != cache.end()) {
		return it->second;
	}
	Dragon_head          h;
	Shape_frame*         frame = id.get_shape();
	const unsigned char* pal   = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (frame && pal && frame->get_width() > 0 && frame->get_height() > 0) {
		const int     w  = frame->get_width();
		const int     ht = frame->get_height();
		Image_buffer8 ib(w, ht);
		ib.fill8(255);
		frame->paint(&ib, frame->get_xleft(), frame->get_yabove());
		const bool south   = (id.get_framenum() & 16) != 0;
		const bool asleep  = (id.get_framenum() & 15) == Actor::sleep_frame;
		int        eye_x   = -1;
		int        eye_y   = 0;
		int        white_x = -1;
		int        white_y = 0;
		for (int y = 0; y < ht; y++) {
			for (int x = 0; x < w; x++) {
				const int c = ib.get_pixel8(x, y);
				if (c == 255) {
					continue;
				}
				const unsigned char* rgb = pal + 3 * c;
				if (kind == 1 && rgb[1] > 100 && rgb[1] > 2 * rgb[0] && rgb[1] > 2 * rgb[2]) {
					if (x > eye_x) {    // (The right eye, seen from the front.)
						eye_x = x;
						eye_y = y;
					}
				} else if (rgb[0] > 200 && rgb[1] > 200 && rgb[2] > 200 && (asleep || y < ht / 2)) {
					if (white_x < 0 || x < white_x) {
						white_x = x;
						white_y = y;
					}
				}
			}
		}
		if (eye_x >= 0) {
			h.found = h.eyes = true;
			h.mx             = eye_x - frame->get_xleft() + (south ? -3 : -10);
			h.my             = eye_y - frame->get_yabove() + (south ? 10 : 7);
		} else if (white_x >= 0) {
			h.found = true;
			h.eyes  = kind == 2 && !asleep;
			int ox  = 2;    // The fangs: the mouth's just there.
			int oy  = 1;
			if (kind == 1 && asleep && south) {    // (The whiskers' tips, hanging from the chin.)
				ox = 10;
				oy = -3;
			} else if (kind == 2 && south && !asleep) {    // (The left eye.)
				ox = 11;
				oy = 11;
			}
			h.mx = white_x - frame->get_xleft() + ox;
			h.my = white_y - frame->get_yabove() + oy;
		}
	}
	return cache.emplace(key, h).first->second;
}

/*
 *  A dragon's fire (Dragon_fire, hd_lights.txt 'dragon'): the ember light
 *  in its mouth, the furnace behind its belly plates swelling and ebbing
 *  with its breath, and the dragon itself for the shaders (its eyes and
 *  belly glow, flames and smoke at its mouth, its scales' glimmer).
 *  Roused to attack it flares, dying down over a second or two.
 */
namespace {
	struct Dragon_state {
		Uint64 flare_ms = 0;    // When it last struck (0: never).
		Uint64 seen_ms  = 0;
		float  seed     = 0;
		float  phase    = 0;    // Of its breath (radians).
	};
}    // namespace

static void Dragon_fire_of(const Actor* act, const Gbuf_stamp& box, int x, int y, std::vector<Point_light>& lights,
						   Light_frame& frame_out) {
	static std::map<const Actor*, Dragon_state> states;
	const Uint64                                now = SDL_GetTicks();
	if (states.size() > 16) {    // (Ones not seen for a while: gone, or far off.)
		for (auto it = states.begin(); it != states.end();) {
			it = now - it->second.seen_ms > 10000 ? states.erase(it) : std::next(it);
		}
	}
	Dragon_state& st = states[act];
	if (st.seen_ms == 0) {
		st.seed  = float((states.size() * 7919 + now) % 1000) / 1000.0f;
		st.phase = st.seed * 6.2832f;
	}
	const float dt = st.seen_ms ? std::min(float(now - st.seen_ms) / 1000.0f, 0.25f) : 0.0f;
	st.seen_ms     = now;
	const int  pose     = act->get_framenum() & 15;
	const bool asleep   = pose == Actor::sleep_frame;
	const bool striking = pose >= Actor::raise1_frame && pose <= Actor::strike2_frame;
	if (striking) {
		st.flare_ms = now;
	}
	// (A slow breath asleep.)
	st.phase = std::fmod(st.phase + dt * (asleep ? 0.6f : 1.1f), 6.2832f);
	float flare = striking ? 1.0f : st.flare_ms ? std::max(0.0f, 1.0f - float(now - st.flare_ms) / 1800.0f) : 0.0f;
	flare       = flare * flare * (3.0f - 2.0f * flare);
	const Dragon_head& head = Dragon_head_of(ShapeID(act->get_shapenum(), act->get_framenum(), act->get_shapefile()),
											 Hd_object_table::get().dragon_kind(act->get_shapenum()));
	// The mouth: over its own art (at the top of its box), so what rises
	// from it isn't hidden behind its head.
	const float z  = float(box.zb);
	const float wx = float(x + (head.found ? head.mx : -20)) + z;
	const float wy = float(y + (head.found ? head.my : -30)) + z;
	// The ember light in the mouth: a dull glow, a blaze when it's roused.
	// (Flicker 0.9 and over: embers drift up from it and the air over it
	// shimmers; over 1.1 it throws sparks.)
	Hd_light ember;
	ember.r       = 1.0f;
	ember.g       = 0.40f;
	ember.b       = 0.10f;
	ember.flicker = asleep ? 0.95f : 1.0f + 0.2f * flare;
	Point_light       l     = Light_for(ember, asleep ? 1 : 2);
	const Point_light blaze = Light_for(ember, 5);
	l.radius                = l.radius + (blaze.radius - l.radius) * flare;
	l.r                     = (l.r + (blaze.r - l.r) * flare) * 0.8f;
	l.g                     = (l.g + (blaze.g - l.g) * flare) * 0.8f;
	l.b                     = (l.b + (blaze.b - l.b) * flare) * 0.8f;
	l.x                     = wx;
	l.y                     = wy;
	l.z                     = z;
	// (Its own body, which doesn't shade it: the mouth's at a corner of it.)
	l.half_x = float(box.xb - box.xa) + 2.0f;
	l.half_y = float(box.yb - box.ya) + 2.0f;
	l.z_min  = box.za - 1.0f;
	l.z_max  = box.zb + 2.0f;
	lights.push_back(l);
	// The furnace behind the belly plates, swelling and ebbing with its
	// breath: a warm light under it, on the ground about.
	Hd_light furnace;
	furnace.r       = 1.0f;
	furnace.g       = 0.42f;
	furnace.b       = 0.10f;
	furnace.flicker = 0.2f;
	Point_light b   = Light_for(furnace, 2);
	const float breath = 0.5f + 0.5f * std::sin(st.phase);
	const float glow   = ((asleep ? 0.3f : 0.45f) + 0.45f * breath) * (1.0f + 1.5f * flare) * 0.6f;
	b.r *= glow;
	b.g *= glow;
	b.b *= glow;
	b.x      = (box.xa + box.xb) * 0.5f;
	b.y      = (box.ya + box.yb) * 0.5f;
	b.z      = box.za + 0.3f * (box.zb - box.za);
	b.half_x = 0.5f * (box.xb - box.xa) + 1.0f;
	b.half_y = 0.5f * (box.yb - box.ya) + 1.0f;
	b.z_min  = box.za - 1.0f;
	b.z_max  = box.zb + 2.0f;
	lights.push_back(b);
	// Which way the snout points on the screen: lying asleep, to the left;
	// facing south, down and to the left; else (north) to the left and a
	// little down.
	const bool south = (act->get_framenum() & 16) != 0;
	Dragon_fire d{wx, wy, z, flare, asleep ? -1.0f : south ? -0.6f : -0.95f, asleep ? 0.1f : south ? 0.8f : 0.3f,
				  asleep, st.seed, st.phase};
	frame_out.dragons.push_back(d);
}

/*
 *  The colours of a window's glass, in three parts along its length (linear
 *  RGB, average of its coloured pixels; white-ish for clear glass).  Cached.
 */

namespace {
	struct Glass_colours {
		float rgb[3][3];
		float panes[3][3];    // Transmitted colour of each pane in direct sun.
		bool  along_y;    // Long axis on screen: true = up/down.
	};
}    // namespace

static const Glass_colours& Glass_of(const Game_object* win) {
	static std::map<std::pair<int, int>, Glass_colours> cache;
	const auto key = std::make_pair(win->get_shapenum(), win->get_framenum());
	auto       it  = cache.find(key);
	if (it != cache.end()) {
		return it->second;
	}
	Glass_colours        g{};
	Shape_frame*         frame = win->get_shape();
	const unsigned char* pal   = Game_window::get_instance()->get_win()->get_albedo_palette();
	float                sum[3][4]{};
	// Translucent indices are colour transforms. Sample each on black:
	// reading the raw palette here turns cobalt and ruby into gold.
	auto*     shapes = Shape_manager::get_instance();
	const int first  = win->is_translucent() ? 255 - int(shapes->get_xforms_cnt()) : 255;
	int       counts[3][256]{};
	if (frame && pal && frame->get_width() > 0 && frame->get_height() > 0) {
		const int w = frame->get_width();
		const int h = frame->get_height();
		g.along_y   = h > w;
		Image_buffer8 ib(w, h);
		ib.fill8(255);
		frame->paint(&ib, frame->get_xleft(), frame->get_yabove());
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				const int c = ib.get_pixel8(x, y);
				if (c == 255) {
					continue;
				}
				const int part = std::min(2, (g.along_y ? y * 3 / h : x * 3 / w));
				if (c >= first) {
					++counts[part][c];
				}
				const unsigned char* rgb    = pal + 3 * c;
				const int            bright = std::max({rgb[0], rgb[1], rgb[2]});
				const int            chroma = bright - std::min({rgb[0], rgb[1], rgb[2]});
				if (bright < 90 || chroma < 60) {
					continue;
				}
				for (int i = 0; i < 3; i++) {
					sum[part][i] += std::pow(rgb[i] / 255.0f, 2.2f);
				}
				sum[part][3] += 1;
			}
		}
	}
	for (int p = 0; p < 3; p++) {
		// Preserve the dominant hue of each band. A repeated colour
		// yields to another where the two occur nearly as often.
		int   best  = -1;
		float score = 0.0f;
		for (int c = first; c < 255; ++c) {
			if (!counts[p][c]) {
				continue;
			}
			const auto* rgb = pal + 3 * shapes->get_xform(c - first).colors[0];
			const auto  mm  = std::minmax_element(rgb, rgb + 3);
			if (*mm.second < 44 || *mm.first * 2 > *mm.second) {
				continue;    // Leading, wood or clear glass.
			}
			const float weight = counts[p][c] * (1.0f - float(*mm.first) / *mm.second);
			if (weight > score) {
				score = weight;
				best  = c;
			}
		}
		if (best >= 0) {
			const auto* rgb = pal + 3 * shapes->get_xform(best - first).colors[0];
			const float peak = float(*std::max_element(rgb, rgb + 3));
			for (int i = 0; i < 3; ++i) {
				g.panes[p][i] = std::pow(rgb[i] / peak, 2.2f);
			}
			if (p < 2) {
				counts[p + 1][best] /= 2;
			}
		} else {
			std::fill_n(g.panes[p], 3, 1.0f);
		}
		const float n = sum[p][3];
		for (int i = 0; i < 3; i++) {
			// Clear glass (few coloured pixels): warm white sunlight.
			const float glass = n > 3 ? sum[p][i] / n : 0;
			const float top   = n > 3 ? std::max({sum[p][0], sum[p][1], sum[p][2]}) / n : 1;
			g.rgb[p][i]       = n > 3 ? glass / std::max(top, 0.01f) : (i == 0 ? 1.0f : i == 1 ? 0.95f : 0.85f);
		}
	}
	return cache.emplace(key, g).first->second;
}

/*
 *  Is there a roof over a spot (screen-relative world units, see gbuffer.h)
 *  above the given height?
 */

/*
 *  Where a shape frame's water is drawn: the middle of its blue pixels,
 *  relative to its hot spot, and its radius (pixels).  Cached.
 */

static const std::array<float, 3>& Water_of(Shape_frame* frame, int shape, int framenum) {
	static std::map<std::pair<int, int>, std::array<float, 3>> cache;
	const auto key = std::make_pair(shape, framenum);
	auto       it  = cache.find(key);
	if (it != cache.end()) {
		return it->second;
	}
	std::array<float, 3> w{0, 0, 0};
	const unsigned char* pal = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (frame && pal && frame->get_width() > 0) {
		Image_buffer8 ib(frame->get_width(), frame->get_height());
		ib.fill8(255);
		frame->paint(&ib, frame->get_xleft(), frame->get_yabove());
		float sx = 0;
		float sy = 0;
		float n  = 0;
		for (int y = 0; y < frame->get_height(); y++) {
			for (int x = 0; x < frame->get_width(); x++) {
				const int c = ib.get_pixel8(x, y);
				if (c == 255) {
					continue;
				}
				const unsigned char* rgb = pal + 3 * c;
				if (rgb[2] > rgb[0] * 1.1f && rgb[2] + 10 > rgb[1] * 0.85f) {
					sx += x;
					sy += y;
					n += 1;
				}
			}
		}
		if (n > 0) {
			w = {sx / n + 0.5f - frame->get_xleft(), sy / n + 0.5f - frame->get_yabove(), std::sqrt(n / 3.14159f)};
		}
	}
	return cache.emplace(key, w).first->second;
}

static float smoothstep_f(float e0, float e1, float x) {
	const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
	return t * t * (3 - 2 * t);
}

static const std::array<float, 4>& Autumn_of(Shape_frame* frame, int shape, int framenum);

/*
 *  What's solid on each tile of a chunk, for shadows cast from off the
 *  screen, as the lighting sees things on the screen: a bit per lift
 *  (0-15), from the 3D boxes of what stands there (not people, who move).
 *  Roofs are solid down to the ground (on the screen they're flat tops, and
 *  everything under a top is solid), unless they're hidden (the Avatar's
 *  inside); trees and bushes by their sprites.  Made again when a few
 *  seconds old, or when other roofs are hidden.
 */
struct Chunk_solids {
	std::array<Light_frame::Woodland, c_tiles_per_chunk * c_tiles_per_chunk> woodland{};
	std::array<uint16, c_tiles_per_chunk * c_tiles_per_chunk> lifts{};
	std::array<uint16, c_tiles_per_chunk * c_tiles_per_chunk> hard{};    // (Lifts with more than leaves.)
	Uint64                                                    made      = 0;
	int                                                       skip_lift = -1;
};

static std::map<int, Chunk_solids> chunk_solids;

/*
 *  Which 8x8 cells of a sprite (from its hot spot's cell) are mostly drawn:
 *  a canopy's shape, a tile at a time.  Kept for each shape and frame.
 */
struct Sprite_cells {
	int               x0 = 0, y0 = 0, w = 0, h = 0;    // Cells, rel. to the hot spot's.
	std::vector<bool> on;
};

static const Sprite_cells& Cells_of(Game_object* obj) {
	static std::map<int, Sprite_cells> cache;
	const int                          key = obj->get_shapenum() * 256 + obj->get_framenum();
	auto                               it  = cache.find(key);
	if (it != cache.end()) {
		return it->second;
	}
	Sprite_cells& c  = cache[key];
	Shape_frame*  sh = obj->get_shape();
	if (!sh) {
		return c;
	}
	auto floor8 = [](int v) {
		return v >= 0 ? v / 8 : -((-v + 7) / 8);
	};
	c.x0 = floor8(-sh->get_xleft());
	c.y0 = floor8(-sh->get_yabove());
	c.w  = floor8(sh->get_xright()) - c.x0 + 1;
	c.h  = floor8(sh->get_ybelow()) - c.y0 + 1;
	c.on.assign(size_t(c.w * c.h), false);
	for (int j = 0; j < c.h; j++) {
		for (int i = 0; i < c.w; i++) {
			int count = 0;
			for (int sy = 1; sy < 8; sy += 2) {
				for (int sx = 1; sx < 8; sx += 2) {
					count += sh->has_point((c.x0 + i) * 8 + sx, (c.y0 + j) * 8 + sy) ? 1 : 0;
				}
			}
			c.on[size_t(j * c.w + i)] = count >= 6;    // (Of 16.)
		}
	}
	return c;
}

static const Chunk_solids& Solids_of(Game_map* map, int cx, int cy, Uint64 now, int skip_lift) {
	const int key = cy * c_num_chunks + cx;
	auto      it  = chunk_solids.find(key);
	if (it != chunk_solids.end() && now - it->second.made < 3000 && it->second.skip_lift == skip_lift) {
		return it->second;
	}
	Chunk_solids& sol = chunk_solids[key];
	sol.lifts.fill(0);
	sol.hard.fill(0);
	sol.woodland.fill({});
	sol.made               = now;
	sol.skip_lift          = skip_lift;
	Hd_object_table& table = Hd_object_table::get();
	// What's in this chunk, and in the ones round it (things reach west and
	// north from the tile they stand on, and trees' tops back south-east).
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			Map_chunk* chunk = map->get_chunk((cx + dx + c_num_chunks) % c_num_chunks, (cy + dy + c_num_chunks) % c_num_chunks);
			if (!chunk) {
				continue;
			}
			Object_iterator next(chunk->get_objects());
			Game_object*    obj;
			while ((obj = next.get_next()) != nullptr) {
				const int lift = obj->get_lift();
				if (obj->as_actor() || lift > 15 || lift >= skip_lift) {
					continue;
				}
				const Shape_info& info   = obj->get_info();
				const int         frame  = obj->get_framenum();
				const int         height = info.get_3d_height();
				if (height <= 0 || info.is_water() || obj->as_barge()) {
					continue;
				}
				const Gbuf::Material m = table.material(obj->get_shapenum(), frame);
				if (m == Gbuf::Water || m == Gbuf::Swamp || m == Gbuf::Void) {
					continue;
				}
				const int  top  = std::min(lift + height, 16);
				const auto bits = uint16(((1u << top) - 1) & ~((m == Gbuf::Roof ? 1u : (1u << lift)) - 1));
				// Its footprint, in this chunk's tiles.
				const int ex = dx * c_tiles_per_chunk + obj->get_tx();
				const int ey = dy * c_tiles_per_chunk + obj->get_ty();
				if (m == Gbuf::Forest || m == Gbuf::Organic || m == Gbuf::Stone) {
					// Trees and bushes reach well past their trunks: as on the
					// screen, where their sprite's drawn is solid up to their
					// top, a lift at a time (each lift seen further south-east).
					// Each part of it only up to where the line of sight
					// through it meets the front of its box (as its surface
					// is on the screen, Gbuf_stamp::stamp): over that is air.
					// (Solid at every lift, a tree's trunk and lower leaves
					// stood in for a mass of leaves high up on its east side,
					// right where the rays from the ground there pass on the
					// way to an evening sun: just off the screen it threw a
					// broad shadow that shrank to its own as it came into
					// view, a dark band sliding along the edge.)
					// Sample at tile centres, including the influence of trees in
					// neighbouring chunks. The trunk stands at the footprint, not
					// at the centre of its projected sprite.
					if (m == Gbuf::Forest && lift == 0 && height >= 3 && obj->get_shape()) {
						const float x = ex + 1.0f - 0.5f * info.get_3d_xtiles(frame);
						const float y = ey + 1.0f - 0.5f * info.get_3d_ytiles(frame);
						const float radius = std::clamp(obj->get_shape()->get_width() / 16.0f, 2.5f, 6.0f);
						const auto& leaf = Autumn_of(obj->get_shape(), obj->get_shapenum(), frame);
						for (int j = std::max(0, int(y - radius)); j < c_tiles_per_chunk && j < y + radius; ++j) {
							for (int i = std::max(0, int(x - radius)); i < c_tiles_per_chunk && i < x + radius; ++i) {
								const float u = i + 0.5f - x, v = j + 0.5f - y;
								const float d2 = u * u + v * v;
								auto&       w = sol.woodland[size_t(j * c_tiles_per_chunk + i)];
								const float shade = std::max(0.0f, 1.0f - d2 / (radius * radius));
								w[1] = std::max(w[1], uint8(255 * shade));
								const float roots = std::max(0.0f, 1.0f - d2 / 6.25f);
								if (uint8(255 * roots) > w[0]) {
									w[0] = uint8(255 * roots);
									w[2] = uint8(w[0] * (leaf[3] > 0 ? leaf[0] : 0.38f));
									w[3] = uint8(w[0] * (leaf[3] > 0 ? leaf[1] : 0.19f));
								}
							}
						}
					}
					const Sprite_cells& cells = Cells_of(obj);
					const int           hx    = ex * 8 + 7 - 4 * lift;    // Hot spot (pixels in this chunk, at lift 0).
					const int           hy    = ey * 8 + 7 - 4 * lift;
					const int           za    = 4 * lift;
					const int           zb    = 4 * (lift + height);
					// (Mountain ranges and pieced things are lit level-topped,
					// their whole height: Object_stamp's snap_top.)
					const bool level = table.is_joined(obj->get_shapenum()) || table.is_flat(obj->get_shapenum());
					const bool solid_shade = table.is_solid_shade(obj->get_shapenum(), frame);
					for (int z = lift; z < std::min(lift + height, 16); z++) {
						const int shift = 4 * z + 2;
						for (int j = 0; j < cells.h; j++) {
							for (int i = 0; i < cells.w; i++) {
								if (!cells.on[size_t(j * cells.w + i)]) {
									continue;
								}
								const int sx    = hx + (cells.x0 + i) * 8 + 4;    // (On the screen, at lift 0.)
								const int sy    = hy + (cells.y0 + j) * 8 + 4;
								const int front = level ? zb : std::clamp(std::min({zb, (ex + 1) * 8 - sx, (ey + 1) * 8 - sy}), za, zb);
								if (shift > front) {
									continue;
								}
								const int px = hx + (cells.x0 + i) * 8 + 4 + shift;
								const int py = hy + (cells.y0 + j) * 8 + 4 + shift;
								if (px < 0 || py < 0 || px >= 8 * c_tiles_per_chunk || py >= 8 * c_tiles_per_chunk) {
									continue;
								}
								sol.lifts[size_t((py / 8) * c_tiles_per_chunk + px / 8)] |= uint16(1u << z);
								if (m == Gbuf::Stone || solid_shade) {    // (Rock, palms: solid, as on the screen.)
									sol.hard[size_t((py / 8) * c_tiles_per_chunk + px / 8)] |= uint16(1u << z);
								}
							}
						}
					}
					continue;
				}
				const int sx = ex - info.get_3d_xtiles(frame) + 1;
				const int sy = ey - info.get_3d_ytiles(frame) + 1;
				for (int ty = std::max(sy, 0); ty <= std::min(ey, c_tiles_per_chunk - 1); ty++) {
					for (int tx = std::max(sx, 0); tx <= std::min(ex, c_tiles_per_chunk - 1); tx++) {
						sol.lifts[size_t(ty * c_tiles_per_chunk + tx)] |= bits;
						sol.hard[size_t(ty * c_tiles_per_chunk + tx)] |= bits;
					}
				}
			}
		}
	}
	return sol;
}

/*
 *  The level (lift) of the roof over a spot (screen-relative world units,
 *  like lights: over the land there, terrain.h), or 255 if none.  (The
 *  game's lifts are over the land: its height is taken off.)
 */
static int Roof_lift(float x, float y, float z) {
	Game_window* gwin  = Game_window::get_instance();
	const int    tx    = gwin->screen_tile_x(int(std::floor(x)));
	const int    ty    = gwin->screen_tile_y(int(std::floor(y)));
	Map_chunk*   chunk = gwin->get_map()->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
	Terrain&     land  = Terrain::get();
	if (land.active()) {
		z -= land.at_px((float(tx) + 0.5f) * c_tilesize, (float(ty) + 0.5f) * c_tilesize);
	}
	return chunk->is_roof(tx % c_tiles_per_chunk, ty % c_tiles_per_chunk, std::max(0, int(z) / 4));
}

static bool Roofed(float x, float y, float z) {
	return Roof_lift(x, y, z) != 255;
}

/*
 *  The level (lift) of the ceiling over a tile, looking up from 'lift': the
 *  lowest thing in the way, or 255 if none.  (Roof_lift() looks from 4 lifts
 *  up, for the roof over someone standing there; this finds a low ceiling,
 *  the floor of the storey above, right over a sconce.)  For a thing set in
 *  a wall, from the wall's top.
 */
static int Ceiling_lift(const Tile_coord& t, int lift, bool in_wall) {
	Map_chunk* chunk = Game_window::get_instance()->get_map()->get_chunk(t.tx / c_tiles_per_chunk, t.ty / c_tiles_per_chunk);
	const int  ctx   = t.tx % c_tiles_per_chunk;
	const int  cty   = t.ty % c_tiles_per_chunk;
	if (in_wall) {
		while (lift < 16 && chunk->is_tile_occupied(ctx, cty, lift)) {
			lift++;
		}
	}
	const int r = lift >= 16 ? -1 : chunk->get_lowest_blocked(lift, ctx, cty);
	return r < 0 ? 255 : r;
}

// Is anything on the tile (absolute) at that lift?
static bool Tile_occupied(int tx, int ty, int tz) {
	tx               = (tx + c_num_tiles) % c_num_tiles;
	ty               = (ty + c_num_tiles) % c_num_tiles;
	Map_chunk* chunk = Game_window::get_instance()->get_map()->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
	return chunk->is_tile_occupied(tx % c_tiles_per_chunk, ty % c_tiles_per_chunk, tz);
}

// The height (world units) of the floor under a thing on a tile: the top of
// the highest thing below it there (below the wall it's set in, if it is), or
// the ground.
static float Floor_under(const Tile_coord& t) {
	Map_chunk* chunk = Game_window::get_instance()->get_map()->get_chunk(t.tx / c_tiles_per_chunk, t.ty / c_tiles_per_chunk);
	const int  ctx   = t.tx % c_tiles_per_chunk;
	const int  cty   = t.ty % c_tiles_per_chunk;
	int        lift  = t.tz;
	while (lift > 0 && chunk->is_tile_occupied(ctx, cty, lift - 1)) {
		lift--;
	}
	return 4.0f * float(chunk->get_highest_blocked(lift, ctx, cty) + 1)
		   + Terrain::get().lowest_px(t.tx * c_tilesize, t.ty * c_tilesize, (t.tx + 1) * c_tilesize, (t.ty + 1) * c_tilesize);
}

/*
 *  The colour (linear) of a tree frame's leaves if they're autumn ones (red,
 *  orange, yellow), else w < 0.  Cached.
 */
static const std::array<float, 4>& Autumn_of(Shape_frame* frame, int shape, int framenum) {
	static std::map<std::pair<int, int>, std::array<float, 4>> cache;
	const auto key = std::make_pair(shape, framenum);
	auto       it  = cache.find(key);
	if (it != cache.end()) {
		return it->second;
	}
	std::array<float, 4> a{0, 0, 0, -1};
	const unsigned char* pal = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (frame && pal && frame->get_width() > 0) {
		Image_buffer8 ib(frame->get_width(), frame->get_height());
		ib.fill8(255);
		frame->paint(&ib, frame->get_xleft(), frame->get_yabove());
		float warm[3] = {0, 0, 0};
		float nwarm   = 0;
		float ncolour = 0;
		for (int y = 0; y < frame->get_height(); y++) {
			for (int x = 0; x < frame->get_width(); x++) {
				const int c = ib.get_pixel8(x, y);
				if (c == 255) {
					continue;
				}
				const float r  = pal[3 * c] / 255.0f;
				const float g  = pal[3 * c + 1] / 255.0f;
				const float b  = pal[3 * c + 2] / 255.0f;
				const float mx = std::max({r, g, b});
				const float mn = std::min({r, g, b});
				if (mx - mn < 0.25f) {
					continue;    // Bark, shadows.
				}
				ncolour += 1;
				// Red to yellow, and bright (not bark).
				if (r == mx && r > 0.7f && b < 0.6f * r && g < 0.95f * r + 0.05f) {
					warm[0] += std::pow(r, 2.2f);
					warm[1] += std::pow(g, 2.2f);
					warm[2] += std::pow(b, 2.2f);
					nwarm += 1;
				}
			}
		}
		if (ncolour > 20 && nwarm > 0.4f * ncolour) {
			a = {warm[0] / nwarm, warm[1] / nwarm, warm[2] / nwarm, 1};
		}
	}
	return cache.emplace(key, a).first->second;
}

namespace {
	// Blows struck, in world pixels (not screen-relative), with when (a
	// body's fall can be due a little later).
	struct Impact_record {
		float        x, y, z;
		Uint64       when;
		Impact::Kind kind;
		bool         heavy;
		int          dir;
	};

	std::vector<Impact_record> impact_records;

	// Ground scorched by explosions: world pixels, height, radius, when.
	struct Scorch_record {
		float  x, y, z, radius;
		Uint64 when;
	};

	std::vector<Scorch_record> scorch_records;
	constexpr Uint64           scorch_life_ms = 180000;

	// Footsteps in world pixels. Sand and dirt hold an impression after
	// the dust settles. On paving we only need the short-lived ripple.
	struct Print_record {
		float  x, y, angle, side;
		Uint64 when;
		bool   paving;
	};

	std::deque<Print_record> print_records;

	/*
	 *  Footprints in the snow (Light_frame::print_map): pressed into a map
	 *  of the world round the view, wrapped, so the trail's as long as the
	 *  prints last.  ring_x, ring_y: the world pixel (unwrapped) at the
	 *  map's top left corner as it's placed now.
	 */
	struct Snow_prints {
		int    ring_x = 0, ring_y = 0;
		bool   placed = false;
		Uint64 faded  = 0;    // When they last faded a step.

		static int wrap(int v) {
			const int n = Light_frame::print_map_size;
			return ((v % n) + n) % n;
		}

		// Keep the map round the view: what goes out of it is cleared, to
		// make room for what comes in.
		void follow(std::vector<unsigned char>& map, int view_x, int view_y, int vw, int vh) {
			const int n     = Light_frame::print_map_size;
			const int world = c_num_tiles * c_tilesize;
			const int want_x = view_x + vw / 2 - n / 2;
			const int want_y = view_y + vh / 2 - n / 2;
			if (map.size() != size_t(n) * n) {
				map.assign(size_t(n) * n, 0);
				placed = false;
			}
			auto delta = [world](int d) {
				return ((d % world) + world + world / 2) % world - world / 2;
			};
			const int dx = delta(want_x - ring_x);
			const int dy = delta(want_y - ring_y);
			if (!placed || std::abs(dx) >= n || std::abs(dy) >= n) {
				std::fill(map.begin(), map.end(), 0);
			} else {
				// (The columns and rows of the world leaving the map are
				// where those coming in go.)
				for (int k = 0; k < std::abs(dx); k++) {
					const int col = wrap(dx > 0 ? ring_x + k : ring_x + dx + k);
					for (int y = 0; y < n; y++) {
						map[size_t(y) * n + col] = 0;
					}
				}
				for (int k = 0; k < std::abs(dy); k++) {
					const int row = wrap(dy > 0 ? ring_y + k : ring_y + dy + k);
					std::fill_n(map.begin() + long(row) * n, n, 0);
				}
			}
			ring_x = want_x;
			ring_y = want_y;
			placed = true;
		}

		// A footprint at world (x, y), going way 'angle', of the left (-1)
		// or right (1) foot: a toe and a heel, pressed in.
		static void press(std::vector<unsigned char>& map, float x, float y, float angle, float side) {
			const int n = Light_frame::print_map_size;
			if (map.size() != size_t(n) * n) {
				return;
			}
			const float dirx = std::cos(angle);
			const float diry = std::sin(angle);
			const float big  = 1.3f;    // (Boots sink into snow.)
			auto        len  = [](float a, float b) {
                return std::sqrt(a * a + b * b);
			};
			auto smooth = [](float e0, float e1, float v) {
				const float t = std::clamp((v - e0) / (e1 - e0), 0.0f, 1.0f);
				return t * t * (3 - 2 * t);
			};
			for (int j = -6; j <= 6; j++) {
				for (int i = -6; i <= 6; i++) {
					const int   px = int(std::floor(x)) + i;
					const int   py = int(std::floor(y)) + j;
					const float rx = px + 0.5f - x - (-diry) * side * 1.4f * big;
					const float ry = py + 0.5f - y - dirx * side * 1.4f * big;
					const float u  = (rx * dirx + ry * diry) / big;
					const float v  = (rx * -diry + ry * dirx) / big;
					const float toe  = 1 - smooth(0.55f, 1.05f, len((u - 0.9f) / 1.4f, v / 0.95f));
					const float heel = 1 - smooth(0.5f, 1.0f, len((u + 1.3f) / 1.0f, v / 0.85f));
					const float d    = std::max(toe, heel);
					if (d <= 0) {
						continue;
					}
					unsigned char& m = map[size_t(wrap(py)) * n + wrap(px)];
					m                = std::max(m, static_cast<unsigned char>(d * 255));
				}
			}
		}

		// They fill in over three minutes.
		void fade(std::vector<unsigned char>& map, Uint64 now) {
			if (now - faded < 700) {
				return;
			}
			faded = now;
			for (unsigned char& m : map) {
				m = m > 0 ? m - 1 : 0;
			}
		}
	};

	Snow_prints snow_prints;

	// How each person near the view has been moving.
	struct Walk_track {
		float  x = 0, y = 0;          // World pixels.
		float  vx = 0, vy = 0;        // Smoothed, per second.
		float  print_x = 0, print_y = 0;
		float  side = 1;
		Uint64 seen = 0;
		Uint64 next_breath = 0;    // When they next breathe out (in the cold).
	};

	std::map<const void*, Walk_track> walk_tracks;

	// Ships' wakes (wake.frag): a point along each ship's path every 100 ms
	// while it's under way: where its middle was (world pixels), how it was
	// moving, and half its length; kept 10 s.  The ship's tile moves in
	// jumps of two tiles while it's drawn gliding between them (and the
	// view glides after it), so the points glide the same way, from the
	// tile before to the tile now over a step's time, or the wake would
	// breathe against the hull ten times a second.
	struct Wake_record {
		float  x, y, vx, vy, half_length;
		Uint64 when;
	};
	struct Wake_track {
		float                   ax = 0, ay = 0;    // Its tile now, and the one before.
		float                   px = 0, py = 0;
		Uint64                  stepped  = 0;      // When it last moved on, and how long the step before took.
		float                   interval = 0.12f;
		float                   mx = 0, my = 0;    // Where it's gliding now (its middle)...
		float                   bx = 0, by = 0;    // ...and the bow from there.
		float                   vx = 0, vy = 0, half_length = 0;    // Its speed: the last step over the time it took...
		float                   smooth_speed = 0;    // ...smoothed, for the wave's height (each step differs a little).
		Uint64                  seen = 0, emitted = 0, live = 0;    // 'live': when it was last under way.
	};
	std::map<const void*, Wake_track> wake_tracks;
	std::deque<Wake_record>           wake_records;

	// Breath in the cold: each puff is left in the air where it was breathed
	// out (world pixels), and fades there while its breather walks on.
	struct Breath_puff {
		float  x, y, z;
		float  dx, dy;    // Which way they faced.
		float  amount, seed;
		Uint64 born;
	};

	std::deque<Breath_puff> breath_puffs;
	constexpr Uint64        breath_life_ms = 2000;

	uint32 Hash32(uint32 x) {
		x ^= x >> 16;
		x *= 0x7feb352du;
		x ^= x >> 15;
		x *= 0x846ca68bu;
		x ^= x >> 16;
		return x;
	}

	uint32 Hash_tile(int tx, int ty, uint32 salt) {
		return Hash32(uint32(tx) * 73856093u ^ uint32(ty) * 19349663u ^ salt);
	}

	// Birds' flocks, from frame to frame: sitting, flown off or landing.
	struct Flock_state {
		int    mode  = 0;
		Uint64 since = 0;    // When the mode started.
		Uint64 until = 0;    // When it ends (flown off; roof birds sitting).
		Uint64 seen  = 0;
		float  flee_x = 1, flee_y = 0;
		// Rooks: the tree each sits in (the top of its crown, world
		// pixels), once one's found near.
		bool  roosts = false;
		float roost_x = 0, roost_y = 0, roost_z = 0;
		const Game_object* roost_tree = nullptr;    // (Only compared: Tree_layer::ride.)
		bool  parrot = false;    // In a palm: a parrot, not a rook.
	};

	std::map<uint64_t, Flock_state> flock_states;
	// Whether a spot suits pigeons, as found when first seen (so people
	// standing about don't make them vanish).
	std::map<uint64_t, bool> pigeon_spots;
	// How far bats roosting over a spot in a cave can flit about (world
	// pixels: open floor all round; 0 if it isn't a spot for bats).
	std::map<uint64_t, int> bat_spots;
	// Which birds circle over a spot by the water, as found when first seen:
	// 2 gulls (the sea, a big lake), 5 rooks (a river, a pond, the fens,
	// deep in a forest; where the trees are palms, parrots), 0 neither.
	std::map<uint64_t, int> water_bird_spots;

	// A flock: where (world pixels), and what it's doing.
	struct Flock {
		float  x, y, z, radius;
		int    kind;    // 0 pigeons, 1 on a roof, 2 gulls, 3 bats in a cave,
						// 4 bats out at night, 5 rooks.
		int    mode;    // 0 sitting, 1 flown off, 2 landing.  (Bats: 0
						// roosting, 1 flitting about, 2 going back up; out
						// at night: 0 flitting about, 1 gone, 2 coming.)
		float  time;    // Seconds in that mode.
		uint32 seed;
		int    count;
		float  flee_x, flee_y;    // Which way they fly off.
		const Game_object* tree = nullptr;    // A rook's tree (only compared).
		bool   parrot = false;    // (A rook in a palm: a parrot.)
	};

	// Roofs a bird might sit on (from collect_lights): the middle of the
	// top, in world pixels, and the roof's tile.
	struct Perch {
		float x, y, z;
		int   tx, ty;
		const Game_object* obj = nullptr;    // (A rook's tree.)
		bool  palm = false;                  // (Which makes it a parrot.)
	};

	std::vector<Perch> perches;
	// Trees and big bushes rooks might settle in: the top of each.
	std::vector<Perch> roosts;

	// Things the other creatures keep to (from collect_lights): where (world
	// pixels: the middle of the thing's top), its tile, and what it is.
	struct Haunt {
		enum Kind {
			Roof,       // Bats flit round it at night.
			Tree,       // Likewise.
			Rubbish,    // Flies over it (and bodies, troughs).
			Coop,       // Hens about it (a coop, a haystack).
			Music,      // An instrument with someone at it.
			Door,       // A doorstep a cat lies by.
			Stores      // Mice about it at night (sacks, barrels, crates, scraps).
		};

		float x, y, z;
		int   tx, ty;
		Kind  kind;
		// Coops: the spot in front, where the hens potter about from.
		// Doors: the spot beside the doorway outside, where the cat lies (x,
		// y are the doorway's, where it goes in).  Stores: the spot beside
		// it the mice come out to.
		float spot_x = 0, spot_y = 0;
	};

	std::vector<Haunt> haunts;

	// Doorsteps found, by the door's tile: the doorway's outside, and the
	// spot beside it where a cat lies.  (Found with the door shut, and
	// kept: opened, it's another door, swung round out of the wall, a tile
	// or a few off.)
	struct Doorstep {
		int   tx, ty;    // The (shut) door's tile.
		float x, y, spot_x, spot_y;
	};

	std::map<uint64_t, Doorstep> doorsteps;

	// The doorstep found by a door at (tx, ty), shut or open; null if none.
	const Doorstep* Doorstep_by(int tx, int ty) {
		const auto it = doorsteps.find((uint64_t(uint32(tx)) << 24) | uint32(ty));
		if (it != doorsteps.end()) {
			return &it->second;
		}
		for (const auto& [key, step] : doorsteps) {
			if (std::abs(step.tx - tx) <= 4 && std::abs(step.ty - ty) <= 4) {
				return &step;
			}
		}
		return nullptr;
	}

	// Cats by doorsteps, hens round coops and mice by the stores, from
	// frame to frame.
	struct Critter {
		float  x = 0, y = 0;              // Where it is (world pixels).
		float  to_x = 0, to_y = 0;        // Where it's going.
		float  home_x = 0, home_y = 0;    // Its spot.
		float  in_x = 0, in_y = 0;        // Where it goes in (the rain; hens at night; mice by day).
		int    mode   = 0;                // 0 resting, 1 walking, 2 running off, 3 gone in.
		int    facing = 2;                // 0 north, 1 east, 2 south, 3 west.
		bool   going_in = false;
		bool   cat      = false;
		Uint64 until = 0, seen = 0, last = 0;
		uint32 seed  = 0;
	};

	std::map<uint64_t, Critter> critters;

	// Frogs on the banks of ponds, swamps and slow rivers, from frame to
	// frame: sitting, hopping along the bank, leaping in, under the water,
	// climbing back out.
	struct Frog {
		float  x = 0, y = 0;              // Where it is (world pixels).
		float  home_x = 0, home_y = 0;    // Its spot on the bank.
		float  pond_x = 0, pond_y = 0;    // Where it leaps in.
		float  from_x = 0, from_y = 0;    // A hop or a leap: from...
		float  to_x = 0, to_y = 0;        // ...to.
		int    mode   = 0;                // 0 sitting, 1 hopping, 2 leaping in, 3 under the water, 4 climbing out.
		int    facing = 2;                // 0 north, 1 east, 2 south, 3 west.
		bool   brown  = false;            // (A brown one, not green.)
		bool   bold   = false;            // (Sits out by day too.)
		Uint64 since = 0, until = 0, seen = 0;
		uint32 seed  = 0;
	};

	std::map<uint64_t, Frog> frogs;
	// The bank a frog lives on in each cell of a grid round the view (its
	// tile and the water's), as found when first seen: x < 0 if none.
	struct Frog_bank {
		int  tx = -1, ty = -1, wtx = 0, wty = 0;
		bool pool = false;    // (Only a swamp's bog round it, no open water: fewer frogs.)
	};

	std::map<uint64_t, Frog_bank> frog_banks;

	// A fish jumping: where it comes up (world pixels), which way it leaps
	// (0 north, 1 east, 2 south, 3 west), and when.
	struct Fish_jump {
		float  x, y;
		int    way;
		Uint64 born;
		bool   fallen = false;    // (Fallen back: its splash's rings started.)
	};

	std::vector<Fish_jump> fish_jumps;
	Uint64                 next_fish  = 0;
	bool                   force_fish = false;    // (Dev: one near the Avatar now.)

	// Where fish (or frogs) broke the water (world pixels) and when: rings
	// spread on the lighting's water from there.  'size' 1 for a fish.
	struct Splash_record {
		float  x, y;
		Uint64 when;
		float  size = 1.0f;
	};

	std::vector<Splash_record> splash_records;

	// Someone at an instrument: since when, and when last seen there.
	struct Player_state {
		Uint64 since = 0, seen = 0;
	};

	std::map<uint64_t, Player_state> players;

	// The creatures drawn this frame: the game's shape and frame, where it
	// is (world pixels, z its height).  Birds are the game's bird (shape
	// 716), gulls made white; bats the game's bat (493), at half size.
	struct Ambient_creature {
		int  x = 0, y = 0, z = 0, frame = 0;
		int  shape  = 716;
		bool gull   = false;    // Made white.
		bool rook   = false;    // Made black.
		bool parrot = false;    // A rook in a palm: made green instead.
		bool half   = false;    // Drawn half size.
		bool ground = false;    // Low down: hidden by what's in front of it.
		bool notes  = false;    // The music's notes (sprites.vga): lit by themselves.
		bool speck  = false;    // Too small to cast a shadow (flies): lit as what's under it.
	};

	std::vector<Ambient_creature> ambient_creatures;
	std::vector<Ambient_creature> riding_rooks;    // (Those drawn with their trees instead: for the dev list.)

	Ambient_creature Creature(int shape, float x, float y, float z, int frame) {
		Ambient_creature c;
		c.x     = int(x);
		c.y     = int(y);
		c.z     = int(z);
		c.frame = frame;
		c.shape = shape;
		return c;
	}

	// A frame's pixels (255 where there are none), painted a pixel at a
	// time; bats' made half the size.
	struct Creature_pixels {
		int                        w = 0, h = 0, xleft = 0, yabove = 0;
		std::vector<unsigned char> pix;
	};

	float view_world_x() {
		Game_window* gwin = Game_window::get_instance();
		return float(gwin->get_scrolltx() * c_tilesize + gwin->get_scrolltx_lo());
	}

	float view_world_y() {
		Game_window* gwin = Game_window::get_instance();
		return float(gwin->get_scrollty() * c_tilesize + gwin->get_scrollty_lo());
	}

	// The chunk a tile's in (wrapping round the world), and the tile in it.
	Map_chunk* Chunk_of(int tx, int ty, int& lx, int& ly) {
		tx = (tx + c_num_tiles) % c_num_tiles;
		ty = (ty + c_num_tiles) % c_num_tiles;
		lx = tx % c_tiles_per_chunk;
		ly = ty % c_tiles_per_chunk;
		return Game_window::get_instance()->get_map()->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
	}

	// Open water: no shore, nothing standing in it (a ship, rocks).
	bool Open_water(int tx, int ty) {
		int        lx;
		int        ly;
		Map_chunk* chunk = Chunk_of(tx, ty, lx, ly);
		if (!chunk || (chunk->has_dungeon() && chunk->is_dungeon(lx, ly)) || chunk->is_tile_occupied(lx, ly, 0)) {
			return false;
		}
		const ShapeID flat = chunk->get_flat(lx, ly);
		return !flat.is_invalid()
			   && (flat.get_info().is_water()
				   || Hd_object_table::get().material(flat.get_shapenum(), flat.get_framenum()) == Gbuf::Water);
	}

	// Open ground out of doors a cat or a hen can walk on: not water or
	// bog, not under a roof (or a tree), nothing standing on it.  (Mice:
	// indoors too.)
	bool Open_ground(int tx, int ty, bool indoors = false) {
		int        lx;
		int        ly;
		Map_chunk* chunk = Chunk_of(tx, ty, lx, ly);
		if (!chunk || (chunk->has_dungeon() && chunk->is_dungeon(lx, ly))) {
			return false;
		}
		const ShapeID flat = chunk->get_flat(lx, ly);
		if (flat.is_invalid() || flat.get_info().is_water()) {
			return false;
		}
		const Gbuf::Material m = Hd_object_table::get().material(flat.get_shapenum(), flat.get_framenum());
		return m != Gbuf::Water && m != Gbuf::Swamp && (indoors || chunk->is_roof(lx, ly, 0) == 255)
			   && !chunk->is_tile_occupied(lx, ly, 0) && !chunk->is_tile_occupied(lx, ly, 1);
	}

	// Open ground all the way from one spot to another (world pixels).
	bool Open_path(float x0, float y0, float x1, float y1, bool indoors = false) {
		const int n = 1 + int(std::hypot(x1 - x0, y1 - y0) / 4.0f);
		for (int i = 1; i <= n; i++) {
			const float t = float(i) / float(n);
			if (!Open_ground(
						int(std::floor((x0 + (x1 - x0) * t) / c_tilesize)), int(std::floor((y0 + (y1 - y0) * t) / c_tilesize)),
						indoors)) {
				return false;
			}
		}
		return true;
	}

	// Who's about (world pixels): to scare the birds, the cats, hens and mice.
	std::vector<std::pair<float, float>> People_about() {
		std::vector<std::pair<float, float>> people;
		Game_window*       gwin = Game_window::get_instance();
		const Light_frame& lf   = Light_frame::get();
		const float        wx   = float(gwin->get_view_px());
		const float        wy   = float(gwin->get_view_py());
		for (const Walker& w : lf.walkers) {
			if (w.ground != Walker::Splash) {
				people.emplace_back(w.x + wx, w.y + wy);
			}
		}
		Actor*    party[9];
		const int in_party = gwin->get_party(party, 1);
		for (int i = 0; i < in_party; i++) {
			const Tile_coord t = party[i]->get_tile();
			people.emplace_back(float(t.tx * c_tilesize + 4), float(t.ty * c_tilesize + 4));
		}
		return people;
	}

	// Whether anyone's within r of a spot; if so, which way is away.
	bool Near_someone(
			const std::vector<std::pair<float, float>>& people, float x, float y, float r, float& fx, float& fy) {
		for (const auto& [px, py] : people) {
			const float d = std::hypot(x - px, y - py);
			if (d < r) {
				fx = d > 0.1f ? (x - px) / d : 1.0f;
				fy = d > 0.1f ? (y - py) / d : 0.0f;
				return true;
			}
		}
		return false;
	}

	float Unit(uint32 h) {
		return float(h % 10000) / 10000.0f;
	}
}    // namespace

/*
 *  How much of the ground round the middle of the view is always snow or
 *  ice ('snow' in hd_lights.txt: Serpent Isle's north), 0-1.  Kept until
 *  the view has moved a few tiles.
 */

static float Frozen_ground(Game_window* gwin) {
	static int        last_tx = -1000;
	static int        last_ty = -1000;
	static int        last_map = -1;
	static Exult_Game last_game = NONE;
	static float      frozen  = 0;
	Game_map*         map     = gwin->get_map();
	const int         mid_tx  = gwin->get_scrolltx() + gwin->get_width() / (2 * c_tilesize);
	const int         mid_ty  = gwin->get_scrollty() + gwin->get_height() / (2 * c_tilesize);
	if (std::abs(mid_tx - last_tx) < 3 && std::abs(mid_ty - last_ty) < 3 && map->get_num() == last_map
		&& Game::get_game_type() == last_game) {
		return frozen;
	}
	last_tx   = mid_tx;
	last_ty   = mid_ty;
	last_map  = map->get_num();
	last_game = Game::get_game_type();
	Hd_object_table& table = Hd_object_table::get();
	int              count = 0;
	int              snowy = 0;
	for (int dy = -18; dy <= 18; dy += 3) {
		for (int dx = -24; dx <= 24; dx += 3) {
			const int  tx    = (mid_tx + dx + c_num_tiles) % c_num_tiles;
			const int  ty    = (mid_ty + dy + c_num_tiles) % c_num_tiles;
			Map_chunk* chunk = map->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
			if (!chunk) {
				continue;
			}
			const ShapeID flat = chunk->get_flat(tx % c_tiles_per_chunk, ty % c_tiles_per_chunk);
			if (flat.is_invalid()) {
				continue;
			}
			count++;
			snowy += table.is_snow(flat.get_shapenum());
		}
	}
	frozen = count ? float(snowy) / float(count) : 0.0f;
	return frozen;
}

bool Game_render::is_ship_part(const Game_object* obj) const {
	// Ships are barges whose pieces (hull, deck, rails, mast) are the ship
	// shapes.
	static const int ship_shapes[] = {791, 1017, 700, 680, 775, 199, 251, 405};
	const int        shape         = obj->get_shapenum();
	// (The same pieces in both games.)
	return (GAME_BG || GAME_SI) && std::find(std::begin(ship_shapes), std::end(ship_shapes), shape) != std::end(ship_shapes);
}

void Game_render::note_impact(const Game_object* actor, int kind, const Game_object* from, bool heavy, int delay_ms) {
	Game_window* gwin = Game_window::get_instance();
	int          x;
	int          y;
	gwin->get_shape_location(actor, x, y);
	const Gbuf_stamp box  = Object_stamp(actor, x, y);
	const auto       what = Impact::Kind(std::clamp(kind, 0, int(Impact::thud)));
	// (Where it's struck: a little over halfway up; a body lands on the
	// ground.)
	const float z   = what == Impact::thud ? box.za + 0.5f : box.za + 0.55f * (box.zb - box.za);
	int         dir = -1;
	if (from && from != actor) {
		// (Away from the one who struck it, in the world's ground plane.)
		const Tile_coord a = from->get_tile();
		const Tile_coord b = actor->get_tile();
		const int        dx = (b.tx - a.tx + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
		const int        dy = (b.ty - a.ty + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
		if (dx || dy) {
			const float ang = std::atan2(float(dy), float(dx));
			dir             = (int(std::lround(ang / (2.0f * 3.14159265f) * 16.0f)) + 16) % 16;
		}
	}
	impact_records.push_back(
			{(box.xa + box.xb) * 0.5f + view_world_x(), (box.ya + box.yb) * 0.5f + view_world_y(), z,
			 SDL_GetTicks() + Uint64(std::max(delay_ms, 0)), what, heavy, dir});
	if (impact_records.size() > 16) {
		impact_records.erase(impact_records.begin());
	}
}

void Game_render::note_scorch(const Tile_coord& t, float radius) {
	Game_window* gwin = Game_window::get_instance();
	int          x;
	int          y;
	gwin->get_shape_location(t, x, y);
	const Gbuf_stamp box = Gbuf_stamp::object_box(x, y, t.tz, 1, 1, 0, 0);
	// (Not over one still fresh in the same place.)
	const float cx = (box.xa + box.xb) * 0.5f + view_world_x();
	const float cy = (box.ya + box.yb) * 0.5f + view_world_y();
	const float r  = radius * c_tilesize;
	for (Scorch_record& old : scorch_records) {
		if (std::abs(old.x - cx) < r * 0.5f && std::abs(old.y - cy) < r * 0.5f) {
			old.when   = SDL_GetTicks();
			old.radius = std::max(old.radius, r);
			return;
		}
	}
	scorch_records.push_back({cx, cy, float(box.za), r, SDL_GetTicks()});
	if (scorch_records.size() > 8) {
		scorch_records.erase(scorch_records.begin());
	}
}

/*
 *  Birds about the place: pigeons on open paving out in the open, a bird
 *  or three on some roofs, gulls circling over the water near the shore.
 *  Where they are is fixed to the world (from a hash of a grid round the
 *  view, and of the roofs); whether they're sitting or have flown off is
 *  kept from frame to frame.  Pigeons fly off when someone comes near and
 *  come back once they've gone; birds on roofs fly off now and then.
 *  In caves, bats instead: colonies roosting up in the dark over open
 *  floor, which drop from the rock and flit about over it whenever
 *  someone comes near, and now and then anyway, day or night.  Out of
 *  doors, bats come out at dusk to flit round roofs and tree tops.
 */
/*
 *  How many trees stand within 'r' tiles of a tile (a forest's own trees,
 *  'Forest' in the lights table; not in a dungeon).
 */
static int Trees_near(int tx, int ty, int r) {
	Game_map*        map   = Game_window::get_instance()->get_map();
	Hd_object_table& table = Hd_object_table::get();
	int              n     = 0;
	const int        c0x   = (tx - r) >> 4;    // (Chunks of 16 tiles.)
	const int        c0y   = (ty - r) >> 4;
	for (int cy = c0y; cy <= (ty + r) >> 4; cy++) {
		for (int cx = c0x; cx <= (tx + r) >> 4; cx++) {
			Map_chunk* chunk = map->get_chunk((cx + c_num_chunks) % c_num_chunks, (cy + c_num_chunks) % c_num_chunks);
			if (!chunk || chunk->has_dungeon()) {
				continue;
			}
			Object_iterator next(chunk->get_objects());
			Game_object*    obj;
			while ((obj = next.get_next()) != nullptr) {
				const Tile_coord t  = obj->get_tile();
				const int        dx = (t.tx - tx + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
				const int        dy = (t.ty - ty + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
				if (dx * dx + dy * dy <= r * r && table.material(obj->get_shapenum(), obj->get_framenum()) == Gbuf::Forest) {
					n++;
				}
			}
		}
	}
	return n;
}

static std::vector<Flock> Find_flocks(bool dungeon, Uint64 now) {
	std::vector<Flock> flocks;
	const Light_frame& frame_out = Light_frame::get();
	const bool         day       = frame_out.hour > frame_out.sunrise() + 1.5f && frame_out.hour < frame_out.sunset() - 1.5f;
	if (!frame_out.on(Light_frame::Fx_wildlife)) {
		return flocks;
	}
	Game_window*     gwin  = Game_window::get_instance();
	Hd_object_table& table = Hd_object_table::get();
	const bool       fair  = frame_out.rain < 0.3f;
	const int        tx0   = gwin->get_scrolltx() - 6;
	const int        ty0   = gwin->get_scrollty() - 6;
	const int        tw    = gwin->get_width() / c_tilesize + 12;
	const int        th    = gwin->get_height() / c_tilesize + 12;
	// Who's about, to scare the pigeons.
	const std::vector<std::pair<float, float>> people = People_about();
	auto near_someone = [&](float x, float y, float r, float& fx, float& fy) {
		return Near_someone(people, x, y, r, fx, fy);
	};
	// Bats out of doors come out after sunset, each flock in its own time,
	// and go back before sunrise; not in the rain or the cold.
	auto bats_out = [&](uint32 h) {
		const float dusk  = frame_out.sunset() - 0.75f;
		const float night = frame_out.sunrise() + 0.25f + 24.0f - dusk;    // (Hours till they're all in.)
		const float since = std::fmod(frame_out.hour - dusk + 24.0f, 24.0f);
		return fair && frame_out.insects > 0.3f && since > 0.75f * Unit(h) && since < night - 0.75f * Unit(Hash32(h));
	};
	auto add = [&](uint64_t key, int kind, float x, float y, float z, float radius, int count, uint32 h,
				   const Perch* roost = nullptr) {
		if (flocks.size() >= 14) {
			return;
		}
		Flock_state& st    = flock_states[key];
		const bool   fresh = st.seen == 0 || now - st.seen > 10000;
		if (fresh) {    // (New, or back in view: sitting.)
			st       = Flock_state();
			st.since = now;
			st.until = now + 15000 + h % 40000;
			if (kind == 3) {    // (Bats: woken by the first to come near.)
				st.since = now - 60000;
				st.until = now + 3000 + h % 30000;
			}
		}
		st.seen  = now;
		if (kind == 5) {    // (A rook: in the top of its tree, or not about.)
			if (!st.roosts && roost) {
				st.roosts  = true;
				st.roost_x = roost->x;
				st.roost_y = roost->y;
				st.roost_z = roost->z;
				st.roost_tree = roost->obj;
				st.parrot     = roost->palm;
			}
			if (!st.roosts) {
				return;
			}
			if (fresh) {    // (Parrots don't sit still as long as rooks do.)
				st.until = now + (st.parrot ? 12000 + h % 30000 : 60000 + h % 120000);
			}
			x = st.roost_x;
			y = st.roost_y;
			z = st.roost_z - 1.0f;
		}
		auto fly = [&](float fx, float fy, Uint64 away) {
			const float a = std::atan2(fy, fx) + (float(Hash32(h + uint32(now)) % 1000) / 1000.0f - 0.5f);
			st.mode       = 1;
			st.since      = now;
			st.until      = now + away;
			st.flee_x     = std::cos(a);
			st.flee_y     = std::sin(a);
		};
		float fx;
		float fy;
		if (kind == 2) {    // (Gulls just circle.)
			st.mode = 0;
		} else if (kind == 4) {
			// Bats out at night: flitting about while their flock's out (as
			// they are when first seen), flying off when it goes back, and
			// coming when it comes out.
			const bool out = bats_out(h);
			const float a   = float(Hash32(h ^ uint32(now)) % 628) / 100.0f;
			if (fresh && !out) {
				fly(std::cos(a), std::sin(a), 0);
				st.since = now - 10000;    // (Long gone.)
			} else if (!out && st.mode != 1) {
				fly(std::cos(a), std::sin(a), 0);
			} else if (out && st.mode == 1) {
				st.mode  = 2;
				st.since = now;
			} else if (st.mode == 2 && now - st.since > 2500) {
				st.mode  = 0;
				st.since = now;
			}
		} else if (kind == 3) {
			// Bats: woken by someone coming near with a light (anyone in a
			// cave; not again straight after they've settled), or now and
			// then by themselves; they flit about a while, then go back up.
			if (st.mode == 0) {
				if ((near_someone(x, y, 88.0f, fx, fy) && now - st.since > 15000) || now > st.until) {
					st.mode  = 1;
					st.since = now;
					st.until = now + 9000 + h % 9000;
				}
			} else if (st.mode == 1) {
				if (now > st.until) {
					st.mode  = 2;
					st.since = now;
				}
			} else if (now - st.since > 3000) {
				st.mode  = 0;
				st.since = now;
				st.until = now + 25000 + Hash32(h + uint32(now)) % 40000;
			}
		} else if (st.mode == 0) {
			// (Rooks sit watching, wary: off well before anyone's close.)
			if ((kind == 0 && near_someone(x, y, 40.0f, fx, fy)) || (kind == 5 && near_someone(x, y, 56.0f, fx, fy))) {
				fly(fx, fy, kind == 5 ? 40000 + h % 30000 : 30000 + h % 15000);
			} else if ((kind == 1 || kind == 5) && now > st.until) {
				const float a = float(Hash32(h ^ uint32(now)) % 628) / 100.0f;
				fly(std::cos(a), std::sin(a), kind == 5 && st.parrot ? 9000 + h % 9000 : 20000 + h % 20000);
			}
		} else if (st.mode == 1) {
			if (now > st.until) {
				if ((kind == 0 && near_someone(x, y, 64.0f, fx, fy)) || (kind == 5 && near_someone(x, y, 80.0f, fx, fy))) {
					st.until = now + 5000;    // (Someone's still there.)
				} else {
					st.mode  = 2;
					st.since = now;
				}
			}
		} else if (now - st.since > 2500) {
			st.mode  = 0;
			st.since = now;
			st.until = now + (kind == 5 && !st.parrot ? 90000 + Hash32(h + uint32(now)) % 120000 : 20000 + Hash32(h + uint32(now)) % 40000);
		} else if ((kind == 0 && near_someone(x, y, 28.0f, fx, fy)) || (kind == 5 && near_someone(x, y, 48.0f, fx, fy))) {
			fly(fx, fy, 30000 + h % 15000);
		}
		flocks.push_back({x, y, z, radius, kind, st.mode, float(now - st.since) / 1000.0f, h, count, st.flee_x, st.flee_y,
						  kind == 5 ? st.roost_tree : nullptr, kind == 5 && st.parrot});
	};
	auto chunk_of = [](int tx, int ty, int& lx, int& ly) {
		return Chunk_of(tx, ty, lx, ly);
	};
	auto floor_div = [](int a, int b) {
		return a >= 0 ? a / b : -((-a + b - 1) / b);
	};
	// Pigeons: on paving out in the open, with room round them.
	auto open_paving = [&](int tx, int ty) {
		for (int dy = -2; dy <= 2; dy++) {
			for (int dx = -2; dx <= 2; dx++) {
				int        lx;
				int        ly;
				Map_chunk* chunk = chunk_of(tx + dx, ty + dy, lx, ly);
				if (!chunk || (chunk->has_dungeon() && chunk->is_dungeon(lx, ly))) {
					return false;
				}
				const ShapeID flat = chunk->get_flat(lx, ly);
				if (flat.is_invalid() || flat.get_info().is_water() || table.is_snow(flat.get_shapenum())
					|| table.material(flat.get_shapenum(), flat.get_framenum()) != Gbuf::Solid
					|| chunk->is_roof(lx, ly, 0) != 255 || chunk->is_tile_occupied(lx, ly, 0)
					|| chunk->is_tile_occupied(lx, ly, 1)) {
					return false;
				}
			}
		}
		return true;
	};
	// Bats: over open floor in a cave, with room all round (so they flit
	// about in its chambers, not in the tunnels between them, over the
	// rock or out of the cave).
	auto bat_room = [&](int tx, int ty) {
		for (const int r : {4, 3}) {
			bool open = true;
			for (int dy = -r; dy <= r && open; dy++) {
				for (int dx = -r; dx <= r && open; dx++) {
					if (dx * dx + dy * dy > r * r) {
						continue;
					}
					int        lx;
					int        ly;
					Map_chunk* chunk = chunk_of(tx + dx, ty + dy, lx, ly);
					open = chunk && chunk->has_dungeon() && chunk->is_dungeon(lx, ly) && !chunk->is_tile_occupied(lx, ly, 1)
						   && !chunk->is_tile_occupied(lx, ly, 3);
				}
			}
			if (open) {
				return r * c_tilesize;
			}
		}
		return 0;
	};
	if (dungeon) {
		constexpr int G = 14;
		for (int gy = floor_div(ty0, G); gy <= floor_div(ty0 + th, G); gy++) {
			for (int gx = floor_div(tx0, G); gx <= floor_div(tx0 + tw, G); gx++) {
				const uint32 h = Hash_tile(gx, gy, 0xba75u);
				if (h % 100 >= 50) {
					continue;
				}
				const int tx = gx * G + 2 + int((h >> 8) % (G - 4));
				const int ty = gy * G + 2 + int((h >> 16) % (G - 4));
				if (tx < tx0 || ty < ty0 || tx >= tx0 + tw || ty >= ty0 + th) {
					continue;
				}
				const uint64_t key  = (uint64_t(3) << 48) | (uint64_t(uint32(tx)) << 24) | uint32(ty);
				auto           spot = bat_spots.find(key);
				if (spot == bat_spots.end()) {
					spot = bat_spots.emplace(key, bat_room(tx, ty)).first;
				}
				if (spot->second > 0) {
					add(key, 3, float(tx * c_tilesize + 4), float(ty * c_tilesize + 4), 0.0f, float(spot->second), 2 + int(h % 4),
						h);
				}
			}
		}
	}
	// Bats out at night: round some roofs and tree tops (picked out by
	// collect_lights), a few flocks at a time.
	if (!dungeon && !day) {
		int n = 0;
		for (const Haunt& p : haunts) {
			if ((p.kind == Haunt::Roof || p.kind == Haunt::Tree) && n < 4) {
				const uint32 h = Hash_tile(p.tx, p.ty, 0xba7u);
				add((uint64_t(4) << 48) | (uint64_t(uint32(p.tx)) << 24) | uint32(p.ty), 4, p.x, p.y, p.z + 6.0f,
					16.0f + float(h % 14), 1 + int(h % 3), h);
				n++;
			}
		}
	}
	if (fair && day && !dungeon) {
		constexpr int G = 18;
		for (int gy = floor_div(ty0, G); gy <= floor_div(ty0 + th, G); gy++) {
			for (int gx = floor_div(tx0, G); gx <= floor_div(tx0 + tw, G); gx++) {
				const uint32 h = Hash_tile(gx, gy, 0x51u);
				if (h % 100 >= 60) {
					continue;
				}
				const int tx = gx * G + 3 + int((h >> 8) % (G - 6));
				const int ty = gy * G + 3 + int((h >> 16) % (G - 6));
				if (tx < tx0 || ty < ty0 || tx >= tx0 + tw || ty >= ty0 + th) {
					continue;
				}
				const uint64_t key  = (uint64_t(0) << 48) | (uint64_t(uint32(tx)) << 24) | uint32(ty);
				auto           spot = pigeon_spots.find(key);
				if (spot == pigeon_spots.end()) {
					spot = pigeon_spots.emplace(key, open_paving(tx, ty)).first;
				}
				if (!spot->second) {
					continue;
				}
				add(key, 0, float(tx * c_tilesize + 4),
					float(ty * c_tilesize + 4), 0.0f, 24.0f, 2 + int(h % 3), h);
			}
		}
		// Birds on a roof here and there, on its top.
		for (const Perch& p : perches) {
			const uint32 h = Hash_tile(p.tx, p.ty, 0x77u);
			add((uint64_t(1) << 48) | (uint64_t(uint32(p.tx)) << 24) | uint32(p.ty), 1, p.x, p.y, p.z, 4.0f, 1 + int(h % 2), h);
		}
	}
	// Gulls: over the sea near the shore (and big lakes).  Rooks instead
	// by rivers and ponds and in the fens (gulls there looked lost), and
	// deep in forests.
	if (frame_out.rain < 0.6f && day && !dungeon) {
		// (The ground's material there: water, swamp, or other.)
		auto flat_at = [&](int tx, int ty) {
			int        lx;
			int        ly;
			Map_chunk* chunk = chunk_of(tx, ty, lx, ly);
			if (!chunk) {
				return Gbuf::Solid;
			}
			const ShapeID flat = chunk->get_flat(lx, ly);
			if (flat.is_invalid()) {
				return Gbuf::Solid;
			}
			const Gbuf::Material m = table.material(flat.get_shapenum(), flat.get_framenum());
			return m == Gbuf::Swamp ? Gbuf::Swamp : flat.get_info().is_water() || m == Gbuf::Water ? Gbuf::Water : m;
		};
		auto water_at = [&](int tx, int ty) {
			return flat_at(tx, ty) == Gbuf::Water;
		};
		// Which birds over a spot: open water round it, as the sea or a big
		// lake has, in a wide arc (a river only along its course).
		auto birds_for = [&](int tx, int ty) {
			if (flat_at(tx, ty) == Gbuf::Swamp) {
				return 5;
			}
			if (!water_at(tx, ty)) {
				// (Deep in a forest: five trees or more round about; its
				// edges and scattered trees have three or four.)
				return Trees_near(tx, ty, 8) >= 5 ? 5 : 0;
			}
			bool shore = false;
			for (int k = 0; k < 8 && !shore; k++) {
				const int ddx = k == 0 || k == 1 || k == 7 ? 1 : k == 3 || k == 4 || k == 5 ? -1 : 0;
				const int ddy = k == 1 || k == 2 || k == 3 ? 1 : k == 5 || k == 6 || k == 7 ? -1 : 0;
				shore = !water_at(tx + 5 * ddx, ty + 5 * ddy) || !water_at(tx + 10 * ddx, ty + 10 * ddy);
			}
			if (!shore) {
				return 0;
			}
			int wet = 0;
			for (int k = 0; k < 16; k++) {
				const float a = float(k) * 0.3926991f;
				for (const float r : {16.0f, 28.0f}) {
					wet += water_at(tx + int(std::lround(r * std::cos(a))), ty + int(std::lround(r * std::sin(a)))) ? 1 : 0;
				}
			}
			return wet >= 12 ? 2 : 5;    // (Of 32.)
		};
		std::vector<std::pair<float, float>> rook_trees;    // (Taken this frame.)
		constexpr int G = 24;
		for (int gy = floor_div(ty0, G); gy <= floor_div(ty0 + th, G); gy++) {
			for (int gx = floor_div(tx0, G); gx <= floor_div(tx0 + tw, G); gx++) {
				const uint32 h  = Hash_tile(gx, gy, 0x93u);
				const int    tx = gx * G + 4 + int((h >> 8) % (G - 8));
				const int    ty = gy * G + 4 + int((h >> 16) % (G - 8));
				if (h % 100 >= 70) {
					continue;
				}
				const uint64_t key  = (uint64_t(uint32(tx)) << 24) | uint32(ty);
				auto           spot = water_bird_spots.find(key);
				if (spot == water_bird_spots.end()) {
					spot = water_bird_spots.emplace(key, birds_for(tx, ty)).first;
				}
				if (spot->second == 2) {
					add((uint64_t(2) << 48) | key, 2, float(tx * c_tilesize + 4), float(ty * c_tilesize + 4), 30.0f + float(h % 20),
						22.0f + float(h % 20), 2 + int(h % 3), h);
				} else if (spot->second == 5) {
					// Rooks, one or two about here, each in a tree of its own
					// (the nearest free one within 15 tiles, five tiles or more
					// from any other rook's).
					const float sx = float(tx * c_tilesize + 4);
					const float sy = float(ty * c_tilesize + 4);
					// (Parrots, where the trees are palms, go about two or
					// three together.)
					for (int i = 0; i < 2 + int(h % 2); i++) {
						const uint64_t rkey = (uint64_t(5) << 48) | (uint64_t(i) << 46) | key;
						const auto     have = flock_states.find(rkey);
						const Perch*   tree = nullptr;
						if (have == flock_states.end() || !have->second.roosts) {
							float best = 120.0f * 120.0f;
							for (const Perch& p : roosts) {
								const float d = (p.x - sx) * (p.x - sx) + (p.y - sy) * (p.y - sy);
								bool        free = d < best;
								for (size_t k = 0; k < rook_trees.size() && free; k++) {
									free = (p.x - rook_trees[k].first) * (p.x - rook_trees[k].first)
												   + (p.y - rook_trees[k].second) * (p.y - rook_trees[k].second)
										   >= 40.0f * 40.0f;
								}
								if (free) {
									best = d;
									tree = &p;
								}
							}
							if (!tree) {
								continue;
							}
						}
						const Flock_state* st = have != flock_states.end() && have->second.roosts ? &have->second : nullptr;
						if (i >= 1 + int(h % 2) && !(st ? st->parrot : tree->palm)) {
							continue;
						}
						rook_trees.emplace_back(st ? st->roost_x : tree->x, st ? st->roost_y : tree->y);
						add(rkey, 5, sx, sy, 0.0f, 0.0f, 1, h ^ (0x9e3779b9u * uint32(i + 1)), tree);
					}
				}
			}
		}
	}
	// (Forget flocks long out of sight.)
	for (auto it = flock_states.begin(); it != flock_states.end();) {
		it = now - it->second.seen > 120000 ? flock_states.erase(it) : std::next(it);
	}
	if (pigeon_spots.size() > 4000) {
		pigeon_spots.clear();
	}
	if (bat_spots.size() > 4000) {
		bat_spots.clear();
	}
	if (water_bird_spots.size() > 4000) {
		water_bird_spots.clear();
	}
	return flocks;
}

/*
 *  A bat's erratic loops round its flock's middle at time t: two circlings
 *  at different rates, one way or the other, and quick jinks.
 */
static void Bat_at(const Flock& f, float hj, float hk, float t, float& x, float& y) {
	const float w1 = (1.0f + 0.6f * hj) * (hk < 0.5f ? 1.0f : -1.0f);
	const float w2 = 2.7f + 1.4f * hk;
	x = f.x + f.radius * (0.7f * std::sin(w1 * t + 6.283f * hj) + 0.3f * std::sin(w2 * t + 6.283f * hk))
		+ 2.0f * std::sin(t * 7.3f + hj * 30.0f);
	y = f.y + f.radius * (0.7f * std::cos(w1 * 0.83f * t + 6.283f * hk) + 0.3f * std::cos(w2 * 1.17f * t + 9.0f * hj))
		+ 2.0f * std::cos(t * 6.1f + hk * 30.0f);
}

/*
 *  The bat's frame flying from (x, y) towards (nx, ny): the wings up, out,
 *  down, out, from behind (flying north) and from in front (south);
 *  reflected, flying east and west.
 */
static int Bat_frame(float x, float y, float nx, float ny, float time, float hj) {
	constexpr int beat[2][4] = {
			{ 4,  5,  2,  5},
            {20, 21, 18, 21}
    };
	const bool across = std::abs(nx - x) > std::abs(ny - y);
	const bool front  = across ? nx > x : ny > y;    // (East: the front frames, reflected.)
	const int  frame  = beat[front ? 1 : 0][int(time * 14.0f + hj * 4.0f) & 3];
	return across ? frame | 32 : frame;
}

/*
 *  A creature's frame going one of four ways (0 north, 1 east, 2 south, 3
 *  west), as people's are: from behind and from in front (frame + 16),
 *  reflected for west and east.
 */
static int Facing_frame(int facing, int frame) {
	const int set = facing == 1 || facing == 2 ? 16 : 0;
	return (set + frame) | (facing == 1 || facing == 3 ? 32 : 0);
}

static int Facing_of(float dx, float dy) {
	return std::abs(dx) > std::abs(dy) ? (dx > 0 ? 1 : 3) : (dy > 0 ? 2 : 0);
}

constexpr int                 Frog_shape = -2;    // (Ambient_creature::shape for a frog: Frog_pixels.)
static const Creature_pixels* Frog_pixels(int frame);

// Where a creature's drawn on the screen (its feet).
static void Creature_screen(const Ambient_creature& c, int view_px, int view_py, int& sx, int& sy) {
	const int lift = Terrain::get().raised() ? int(std::lround(Terrain::get().at_px(float(c.x), float(c.y)))) : 0;
	sx             = c.x - c.z - lift - view_px;
	sy             = c.y - c.z - lift - view_py;
}

static void Paint_creature(Image_buffer8* ib, const Ambient_creature& c, const Creature_pixels* px, int view_px, int view_py);

/*
 *  The pixels a creature's drawn with (once made, kept): its frame's, or
 *  made half the size (bats), each pixel of that the first of the four it
 *  covers that's drawn.
 */
static const Creature_pixels* Pixels_of(const Ambient_creature& c) {
	if (c.shape == Frog_shape) {
		return Frog_pixels(c.frame);
	}
	static std::map<uint64_t, Creature_pixels> made;
	const uint64_t key = (uint64_t(c.shape) << 20) | (uint64_t(c.frame) << 4) | (c.half ? 2u : 0u) | (c.notes ? 1u : 0u);
	auto           it  = made.find(key);
	if (it != made.end()) {
		return it->second.w > 0 ? &it->second : nullptr;
	}
	Creature_pixels& px = made[key];
	Shape_frame*     fr = ShapeID(c.shape, c.frame, c.notes ? SF_SPRITES_VGA : SF_SHAPES_VGA).get_shape();
	if (!fr || !fr->is_rle()) {
		return nullptr;
	}
	const int     w = fr->get_width();
	const int     h = fr->get_height();
	Image_buffer8 ib(w, h);
	ib.fill8(255);
	fr->paint_rle(&ib, fr->get_xleft(), fr->get_yabove());
	const unsigned char* bits  = ib.get_bits();
	const int            pitch = int(ib.get_line_width());
	const int            k     = c.half ? 2 : 1;
	px.w                       = (w + k - 1) / k;
	px.h                       = (h + k - 1) / k;
	px.xleft                   = fr->get_xleft() / k;
	px.yabove                  = fr->get_yabove() / k;
	px.pix.assign(size_t(px.w) * px.h, 255);
	for (int j = 0; j < h; j++) {
		for (int i = 0; i < w; i++) {
			unsigned char& p = px.pix[size_t(j / k) * px.w + i / k];
			if (p == 255) {
				p = bits[j * pitch + i];
			}
		}
	}
	return &px;
}

/*
 *  Fish jumping now and then where there's open water in view, when it's
 *  warm: one leaps out and falls back; rings spread on the water and it
 *  foams where it broke the surface, both times (collect_lights passes
 *  them to the lighting).
 */
static void Fish_poses(Uint64 now, bool dungeon) {
	Game_window*       gwin     = Game_window::get_instance();
	const Light_frame& lf       = Light_frame::get();
	static uint32      rng      = 0x2545f491u;
	auto               random01 = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (rng & 0xffffff) / float(0x1000000);
	};
	if (now >= next_fish || force_fish) {
		next_fish = now + 400;    // (Again soon, if there was no water.)
		if (!dungeon && lf.insects > 0.2f && lf.rain < 0.6f && fish_jumps.size() < 3) {
			// Somewhere in view (for the dev, near the Avatar), in open water
			// with more all round.
			const int        tx0 = gwin->get_scrolltx();
			const int        ty0 = gwin->get_scrollty();
			const int        tw  = gwin->get_width() / c_tilesize;
			const int        th  = gwin->get_height() / c_tilesize;
			const Tile_coord av  = gwin->get_main_actor()->get_tile();
			for (int k = 0; k < (force_fish ? 400 : 4); k++) {
				const int tx = force_fish ? av.tx - 10 + int(random01() * 21) : tx0 + 2 + int(random01() * (tw - 4));
				const int ty = force_fish ? av.ty - 10 + int(random01() * 21) : ty0 + 2 + int(random01() * (th - 4));
				if (!Open_water(tx, ty) || !Open_water(tx - 2, ty) || !Open_water(tx + 2, ty) || !Open_water(tx, ty - 2)
					|| !Open_water(tx, ty + 2)) {
					continue;
				}
				const float x = float(tx * c_tilesize) + 8.0f * random01();
				const float y = float(ty * c_tilesize) + 8.0f * random01();
				fish_jumps.push_back({x, y, int(random01() * 4.0f) & 3, now});
				splash_records.push_back({x, y, now});
				next_fish = now + 2500 + Uint64(6000.0f * random01());
				break;
			}
		}
		force_fish = false;
	}
	constexpr float way_x[4] = {0, 1, 0, -1};
	constexpr float way_y[4] = {-1, 0, 1, 0};
	// Only the leap is drawn with the game's fish (its frames of rings and
	// splashes are the old flat water's): the lighting's water rings and
	// foams where it breaks the surface.
	for (auto it = fish_jumps.begin(); it != fish_jumps.end();) {
		const float u      = float(now - it->born) / 500.0f;    // Out of the water and back in half a second.
		const float fall_x = it->x + 14.0f * way_x[it->way];    // Where it falls back.
		const float fall_y = it->y + 14.0f * way_y[it->way];
		if (u >= 0.92f && !it->fallen) {
			it->fallen = true;
			splash_records.push_back({fall_x, fall_y, now});
		}
		if (u >= 1.0f) {
			it = fish_jumps.erase(it);
			continue;
		}
		if (u > 0.08f && u < 0.92f) {    // (Not while it's still in the water.)
			Ambient_creature c = Creature(
					509, it->x + (fall_x - it->x) * u, it->y + (fall_y - it->y) * u, 9.0f * std::sin(3.1416f * u),
					Facing_frame(it->way, 5));
			c.ground = true;
			ambient_creatures.push_back(c);
		}
		++it;
	}
}

/*
 *  Frogs: the game has none, so they're drawn here, a few pixels each in
 *  the game's palette, as its own small creatures are: sitting (and with
 *  the throat puffed out, croaking) and leaping, going each of the four
 *  ways (west, east's reflection); green, or brown.  Frame = way * 3 +
 *  pose (0 sitting, 1 croaking, 2 leaping), + 12 for a brown one.
 */
static const Creature_pixels* Frog_pixels(int frame) {
	static Creature_pixels made[24];
	static bool            have = false;
	if (!have) {
		const unsigned char* pal = Game_window::get_instance()->get_win()->get_albedo_palette();
		if (!pal) {
			return nullptr;
		}
		// (Rows from the top; the feet on the bottom row, in the middle.)
		static const char* const art[4][3][8] = {
				{// North: from behind, the eyes on top.
				 {"..o...o..", ".oeo.oeo.", ".ogggggo.", "odglllgdo", "ogdgggdgo", "oogdgdgoo", "oo.....oo"},
				 {"..o...o..", ".oeo.oeo.", ".ogggggo.", "odglllgdo", "ogdgggdgo", "oogdgdgoo", "oo.....oo"},
				 {"..o...o..", ".oeo.oeo.", ".ogggggo.", "odglllgdo", "ogdgggdgo", "oogdgdgoo", ".o.....o.", "oo.....oo"}},
				{// East: from the side, the head to the right.
				 {"......oeo.", "....oogkeo", "..oddglllo", ".odgdgglyo", "oddgggllyo", "ogdgoolo..", "oo..oo.oo."},
				 {"......oeo.", "....oogkeo", "..oddglllo", ".odgdgglYo", "oddgggllYY", "ogdgoolYY.", "oo..oo.oo."},
				 {".........oeo.", ".......oogkeo", "....oddgglllo", "oo.odgdgggyyo", "ooodgdgoollo.", "o...........o"}},
				{// South: towards us, the throat pale (puffed out, croaking).
				 {"..o...o..", ".oeo.oeo.", ".okgggko.", "oglllllgo", "ogooooogo", "odgyyygdo", "oo.o.o.oo"},
				 {"..o...o..", ".oeo.oeo.", ".okgggko.", "oglllllgo", "ogooooogo", "odYYYYYdo", "oo.YYY.oo"},
				 {"oo.....oo", ".o.....o.", "..o...o..", ".oeo.oeo.", ".okgggko.", "oglllllgo", "ogooooogo", ".o.....o."}},
				{}};
		// Colours: outline, dark, body, light, throat, puffed throat, eye, pupil.
		const char* const keys        = "odglyYek";
		const int         green[8][3] = {{20, 40, 4},     {100, 118, 4},   {128, 156, 4},  {134, 206, 4},
										 {240, 226, 160}, {248, 240, 204}, {236, 208, 80}, {8, 8, 8}};
		const int         brown[8][3] = {{40, 28, 20},    {100, 60, 16},   {152, 112, 64}, {184, 152, 112},
										 {240, 226, 160}, {248, 240, 204}, {236, 208, 80}, {8, 8, 8}};
		auto nearest = [&](const int* rgb) {
			int best = 0;
			int bd   = 1 << 30;
			for (int k = 0; k < 0xe0; k++) {    // (Not the colours the game cycles, 0xe0 up: they'd blink.)
				const int dr = pal[3 * k] - rgb[0];
				const int dg = pal[3 * k + 1] - rgb[1];
				const int db = pal[3 * k + 2] - rgb[2];
				const int d  = 2 * dr * dr + 4 * dg * dg + db * db;
				if (d < bd) {
					bd   = d;
					best = k;
				}
			}
			return uint8(best);
		};
		uint8 index[2][8];
		for (int c = 0; c < 8; c++) {
			index[0][c] = nearest(green[c]);
			index[1][c] = nearest(brown[c]);
		}
		for (int tone = 0; tone < 2; tone++) {
			for (int way = 0; way < 4; way++) {
				for (int pose = 0; pose < 3; pose++) {
					const bool        mirror = way == 3;    // (West: east reflected.)
					const char* const* rows  = art[mirror ? 1 : way][pose];
					int                h     = 0;
					int                w     = 0;
					while (h < 8 && rows[h]) {
						w = std::max(w, int(std::strlen(rows[h])));
						h++;
					}
					Creature_pixels& px = made[tone * 12 + way * 3 + pose];
					px.w                = w;
					px.h                = h;
					px.xleft            = w / 2;
					px.yabove           = h - 1;
					px.pix.assign(size_t(w) * h, 255);
					for (int j = 0; j < h; j++) {
						const int n = int(std::strlen(rows[j]));
						for (int i = 0; i < n; i++) {
							const char* k = std::strchr(keys, rows[j][i]);
							if (rows[j][i] != '.' && k) {
								px.pix[size_t(j) * w + (mirror ? w - 1 - i : i)] = index[tone][k - keys];
							}
						}
					}
				}
			}
		}
		have = true;
	}
	return frame >= 0 && frame < 24 ? &made[frame] : nullptr;
}

/*
 *  The ground's material at a tile: water, swamp, or other (Solid where
 *  there's nothing, or in a dungeon).
 */
static Gbuf::Material Flat_kind(int tx, int ty) {
	int        lx;
	int        ly;
	Map_chunk* chunk = Chunk_of(tx, ty, lx, ly);
	if (!chunk || (chunk->has_dungeon() && chunk->is_dungeon(lx, ly))) {
		return Gbuf::Solid;
	}
	const ShapeID flat = chunk->get_flat(lx, ly);
	if (flat.is_invalid()) {
		return Gbuf::Solid;
	}
	const Gbuf::Material m = Hd_object_table::get().material(flat.get_shapenum(), flat.get_framenum());
	return m == Gbuf::Swamp ? Gbuf::Swamp : flat.get_info().is_water() || m == Gbuf::Water ? Gbuf::Water : m;
}

/*
 *  A frog's bank in the grid cell (cx, cy) (cells of 3 tiles): a tile of
 *  open ground (or a swamp's) right beside a pond, a slow river or a
 *  swamp's pools (not the sea: little open water round about), where it
 *  sits and the tile of water it leaps into.  Found once and kept.
 */
static const Frog_bank& Frog_bank_in(int cx, int cy) {
	const uint64_t key = (uint64_t(uint32(cx)) << 32) | uint32(cy);
	auto           it  = frog_banks.find(key);
	if (it != frog_banks.end()) {
		return it->second;
	}
	Frog_bank&   bank = frog_banks[key];
	const uint32 h    = Hash_tile(cx, cy, 0xf406u);
	for (int k = 0; k < 9; k++) {
		const int            tx   = cx * 3 + int((h + uint32(k) * 4u) % 3);
		const int            ty   = cy * 3 + int(((h >> 8) + uint32(k) * 5u) % 3);
		const Gbuf::Material here = Flat_kind(tx, ty);
		if (here == Gbuf::Water || (here != Gbuf::Swamp && !Open_ground(tx, ty))) {
			continue;
		}
		int wtx = 0;
		int wty = 0;
		int n   = 0;
		for (int d = 0; d < 8; d++) {
			const int            ddx = d == 0 || d == 1 || d == 7 ? 1 : d == 3 || d == 4 || d == 5 ? -1 : 0;
			const int            ddy = d == 1 || d == 2 || d == 3 ? 1 : d == 5 || d == 6 || d == 7 ? -1 : 0;
			const Gbuf::Material m   = Flat_kind(tx + ddx, ty + ddy);
			if (m == Gbuf::Water || (here == Gbuf::Swamp && m == Gbuf::Swamp && n == 0)) {
				wtx = tx + ddx;
				wty = ty + ddy;
				n++;
				if (m == Gbuf::Water) {
					break;
				}
			}
		}
		if (n == 0) {
			continue;
		}
		// (Not by the sea or a big lake: open water in a wide arc round.)
		int wet = 0;
		for (int a = 0; a < 16; a++) {
			for (const float r : {12.0f, 22.0f}) {
				wet += Flat_kind(wtx + int(std::lround(r * std::cos(a * 0.3927f))), wty + int(std::lround(r * std::sin(a * 0.3927f))))
									   == Gbuf::Water
							   ? 1
							   : 0;
			}
		}
		if (wet >= 12) {
			break;
		}
		// (Into open water, past the bank's own edge, where there's room.)
		if (Flat_kind(wtx + (wtx - tx), wty + (wty - ty)) == Gbuf::Water) {
			wtx += wtx - tx;
			wty += wty - ty;
		}
		bank.tx   = tx;
		bank.ty   = ty;
		bank.wtx  = wtx;
		bank.wty  = wty;
		bank.pool = Flat_kind(wtx, wty) != Gbuf::Water;
		break;
	}
	if (frog_banks.size() > 6000) {
		frog_banks.clear();
		return Frog_bank_in(cx, cy);
	}
	return bank;
}

/*
 *  Frogs on the banks of ponds, swamps and slow rivers when it's warm: most
 *  come out at dusk and sit through the night (and in the rain), a few
 *  bold ones by day too.  Each sits facing the water, croaking now and then
 *  after dark (the throat puffed out), and hops a little way along the bank
 *  now and then; when someone comes near it leaps in, plop (rings spread
 *  on the water from there), and climbs back out a while after they've
 *  gone.  By day the others stay under the water; when it's cold, all.
 */
static void Frog_poses(Uint64 now, bool dungeon) {
	const Light_frame& lf = Light_frame::get();
	if (dungeon || lf.insects < 0.2f) {
		return;
	}
	Game_window* gwin  = Game_window::get_instance();
	const float  time  = float(now) / 1000.0f;
	const bool   dusk  = lf.hour > lf.sunset() - 1.5f || lf.hour < lf.sunrise() + 1.0f;
	const bool   night = lf.hour > lf.sunset() || lf.hour < lf.sunrise();
	const bool   rainy = lf.rain > 0.2f;
	const std::vector<std::pair<float, float>> people = People_about();
	auto         floor_div = [](int a, int b) {
        return a >= 0 ? a / b : -((-a + b - 1) / b);
	};
	int          drawn = 0;    // (No more than 16 in view.)
	const int    tx0 = gwin->get_scrolltx() - 3;
	const int    ty0 = gwin->get_scrollty() - 3;
	const int    tw  = gwin->get_width() / c_tilesize + 6;
	const int    th  = gwin->get_height() / c_tilesize + 6;
	for (int cy = floor_div(ty0, 3); cy <= floor_div(ty0 + th, 3); cy++) {
		for (int cx = floor_div(tx0, 3); cx <= floor_div(tx0 + tw, 3); cx++) {
			const Frog_bank& bank = Frog_bank_in(cx, cy);
			const uint32     h    = Hash_tile(cx, cy, 0xf409u);
			if (bank.tx < 0 || Unit(h) > (bank.pool ? 0.1f : 0.5f) || drawn >= 16) {
				continue;
			}
			const uint64_t key = (uint64_t(uint32(cx)) << 32) | uint32(cy);
			Frog&          f   = frogs[key];
			const bool     out = dusk || rainy || f.bold;
			if (f.seen == 0 || now - f.seen > 10000) {    // (New, or back in view.)
				f        = Frog();
				f.seed   = Hash32(h);
				f.brown  = Unit(Hash32(f.seed)) < 0.3f;
				f.bold   = Unit(Hash32(f.seed + 1)) < 0.4f;
				f.pond_x = float(bank.wtx * c_tilesize + 4) + (Unit(Hash32(f.seed + 2)) - 0.5f) * 4.0f;
				f.pond_y = float(bank.wty * c_tilesize + 4) + (Unit(Hash32(f.seed + 3)) - 0.5f) * 4.0f;
				// (On the bank, near the water's edge.)
				const float bx = float(bank.tx * c_tilesize + 4);
				const float by = float(bank.ty * c_tilesize + 4);
				const float dx = f.pond_x - bx;
				const float dy = f.pond_y - by;
				const float d  = std::max(std::hypot(dx, dy), 0.1f);
				f.home_x       = bx + dx / d * 2.0f + (Unit(Hash32(f.seed + 4)) - 0.5f) * 3.0f;
				f.home_y       = by + dy / d * 2.0f + (Unit(Hash32(f.seed + 5)) - 0.5f) * 3.0f;
				f.x            = f.home_x;
				f.y            = f.home_y;
				f.facing       = Facing_of(dx, dy);
				f.mode         = out ? 0 : 3;
				f.since        = now;
				f.until        = now + 3000 + f.seed % 12000;
			}
			f.seen = now;
			float     fx;
			float     fy;
			const float u = float(now - f.since) / 1000.0f;
			auto      hop = [&](int mode, float tx, float ty) {
                f.mode   = mode;
                f.since  = now;
                f.from_x = f.x;
                f.from_y = f.y;
                f.to_x   = tx;
                f.to_y   = ty;
                if (std::hypot(tx - f.x, ty - f.y) > 0.5f) {
                    f.facing = Facing_of(tx - f.x, ty - f.y);
                }
			};
			switch (f.mode) {
			case 0:    // Sitting.
				if (Near_someone(people, f.x, f.y, 26.0f, fx, fy) || (!out && now > f.until)) {
					hop(2, f.pond_x, f.pond_y);    // (In it goes.)
				} else if (now > f.until) {
					// A little way along the bank, or back to its spot, now and then.
					const float a  = 6.2832f * Unit(Hash32(f.seed + uint32(now)));
					const float nx = f.home_x + std::cos(a) * 5.0f;
					const float ny = f.home_y + std::sin(a) * 5.0f;
					const int   ntx = int(std::floor(nx / c_tilesize));
					const int   nty = int(std::floor(ny / c_tilesize));
					const bool  ok  = Flat_kind(ntx, nty) == Gbuf::Swamp || Open_ground(ntx, nty);
					hop(1, ok ? nx : f.home_x, ok ? ny : f.home_y);
					f.until = now + 8000 + Hash32(f.seed + uint32(now)) % 20000;
				}
				break;
			case 1:    // Hopping along the bank...
			case 2:    // ...or leaping in.
			case 4: {    // Climbing back out.
				const float dur = f.mode == 1 ? 0.35f : f.mode == 2 ? 0.45f : 0.5f;
				if (u >= dur) {
					f.x     = f.to_x;
					f.y     = f.to_y;
					f.since = now;
					if (f.mode == 2) {    // Plop.
						splash_records.push_back({f.x, f.y, now, 0.5f});    // (A small one.)
						f.mode  = 3;
						f.until = now + 15000 + Hash32(f.seed + uint32(now)) % 25000;
					} else {
						f.mode   = 0;
						f.facing = Facing_of(f.pond_x - f.x, f.pond_y - f.y);
						if (f.mode == 0 && f.until < now) {
							f.until = now + 6000 + Hash32(f.seed + uint32(now)) % 15000;
						}
					}
				} else {
					const float t = u / dur;
					f.x           = f.from_x + (f.to_x - f.from_x) * t;
					f.y           = f.from_y + (f.to_y - f.from_y) * t;
				}
				break;
			}
			default:    // Under the water: out again a while after they've gone (when it's time to be out).
				if (out && now > f.until && !Near_someone(people, f.pond_x, f.pond_y, 44.0f, fx, fy)) {
					f.x = f.pond_x;
					f.y = f.pond_y;
					hop(4, f.home_x, f.home_y);
				}
				break;
			}
			if (f.mode == 3) {
				continue;
			}
			// Posed: sitting, the throat puffing out in bursts of croaks
			// after dark; in the air, leaping.
			const bool  air   = f.mode == 1 || f.mode == 2 || f.mode == 4;
			const float t     = air ? std::clamp(u / (f.mode == 1 ? 0.35f : f.mode == 2 ? 0.45f : 0.5f), 0.0f, 1.0f) : 0.0f;
			const float z     = air ? (f.mode == 1 ? 2.5f : 5.0f) * std::sin(3.1416f * t) : 0.0f;
			const float hs    = Unit(f.seed);
			const bool  croak = !air && night && std::fmod(time * 0.11f + hs * 7.0f, 1.0f) < 0.25f
							   && std::sin(time * 9.0f + hs * 40.0f) > 0.0f;
			const int   pose  = air ? 2 : croak ? 1 : 0;
			Ambient_creature c = Creature(Frog_shape, f.x, f.y, z, (f.brown ? 12 : 0) + f.facing * 3 + pose);
			c.ground           = true;
			ambient_creatures.push_back(c);
			drawn++;
		}
	}
	for (auto it = frogs.begin(); it != frogs.end();) {
		it = now - it->second.seen > 120000 ? frogs.erase(it) : std::next(it);
	}
}

/*
 *  Flies over rubbish, bodies and troughs (picked out by collect_lights),
 *  by day and when it's warm and dry: a little cloud of them buzzing about
 *  over each.
 */
static void Fly_poses(Uint64 now, bool dungeon) {
	const Light_frame& lf  = Light_frame::get();
	const bool         day = lf.hour > lf.sunrise() && lf.hour < lf.sunset() + 1.0f;
	if (lf.rain > 0.3f || (!dungeon && (!day || lf.insects < 0.3f))) {
		return;
	}
	const float time = float(now) / 1000.0f;
	for (const Haunt& p : haunts) {
		if (p.kind != Haunt::Rubbish) {
			continue;
		}
		for (int j = 0; j < 2; j++) {    // (Two clouds, each going its own way.)
			const uint32     h  = Hash_tile(p.tx, p.ty, 0xf1e5u + uint32(j));
			const float      hj = Unit(h);
			const float      hk = Unit(Hash32(h));
			Ambient_creature c  = Creature(
                    517, p.x + 3.0f * std::sin(time * (1.3f + hk) + hj * 20.0f), p.y + 2.5f * std::cos(time * (1.1f + hj) + hk * 20.0f),
                    p.z + 3.0f + 2.0f * std::sin(time * 2.1f + hj * 9.0f), (h & 1 ? 16 : 0) + int(time * 9.0f + hj * 3.0f) % 3);
			c.ground = true;
			c.speck  = true;
			ambient_creatures.push_back(c);
		}
	}
}

/*
 *  Hens round coops and haystacks, pottering about and pecking by day and
 *  going in for the night; cats by doorsteps, lying in the sun by day and
 *  prowling about at night.  Both go in out of the rain, run off from
 *  anyone coming near and come back once they've gone.  And mice by the
 *  stores (sacks, barrels, crates, scraps of food), indoors or out: they
 *  come out at dusk, sniff about and scurry here and there, and dart back
 *  in (under the sack, behind the barrel) from anyone coming near.
 */
static void Critter_poses(Uint64 now) {
	const Light_frame&                         lf     = Light_frame::get();
	const bool                                 day    = lf.hour > lf.sunrise() + 0.5f && lf.hour < lf.sunset() - 0.5f;
	const bool                                 wet    = lf.rain > 0.3f;
	const float                                time   = float(now) / 1000.0f;
	const std::vector<std::pair<float, float>> people = People_about();
	static uint32                              rng    = 0x68e31da4u;
	auto                                       random01 = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (rng & 0xffffff) / float(0x1000000);
	};
	auto open_at = [](float x, float y, bool indoors) {
		return Open_ground(int(std::floor(x / c_tilesize)), int(std::floor(y / c_tilesize)), indoors);
	};
	// Somewhere to go within 'reach' of (cx, cy), over open ground from
	// where it is.
	auto pick = [&](const Critter& c, float cx, float cy, float reach, bool indoors, float& tx, float& ty) {
		for (int k = 0; k < 6; k++) {
			const float a  = random01() * 6.2832f;
			const float r  = reach * (0.3f + 0.7f * random01());
			const float px = cx + std::cos(a) * r;
			const float py = cy + std::sin(a) * r;
			if (open_at(px, py, indoors) && Open_path(c.x, c.y, px, py, indoors)) {
				tx = px;
				ty = py;
				return true;
			}
		}
		return false;
	};
	auto go = [](Critter& c, float x, float y, int mode) {
		c.mode     = mode;
		c.to_x     = x;
		c.to_y     = y;
		c.going_in = false;
	};
	// Off to (x, y): straight there if it's open all the way, else to
	// somewhere it can get to on the way (round whatever's in the way).
	auto head_for = [&](Critter& c, float x, float y, bool indoors) {
		float tx;
		float ty;
		if (Open_path(c.x, c.y, x, y, indoors)) {
			go(c, x, y, 1);
		} else if (pick(c, x, y, 24.0f, indoors, tx, ty) || pick(c, c.x, c.y, 24.0f, indoors, tx, ty)) {
			go(c, tx, ty, 1);
		}
	};
	// (Mice come out at dusk and go in at dawn.)
	const bool night = lf.hour > lf.sunset() - 0.5f || lf.hour < lf.sunrise() + 0.5f;
	for (const Haunt& p : haunts) {
		if (p.kind != Haunt::Coop && p.kind != Haunt::Door && p.kind != Haunt::Stores) {
			continue;
		}
		const bool   cat   = p.kind == Haunt::Door;
		const bool   mouse = p.kind == Haunt::Stores;
		const uint32 hh    = Hash_tile(p.tx, p.ty, cat ? 0xca7u : mouse ? 0x305eu : 0xc1cu);
		const int    n     = cat ? 1 : mouse ? 1 + int(hh % 3 == 0) : 2 + int(hh % 3);
		const bool   out   = mouse ? night : !wet && (cat || day);
		for (int j = 0; j < n; j++) {
			const uint64_t key = (uint64_t(cat ? 7 : mouse ? 8 : 6) << 56) | (uint64_t(j) << 48) | (uint64_t(uint32(p.tx)) << 24)
								 | uint32(p.ty);
			Critter&       c   = critters[key];
			if (c.seen == 0 || now - c.seen > 10000) {    // (New, or back in view: about the spot, or in.)
				c        = Critter();
				c.cat    = cat;
				c.seed   = Hash32(hh + uint32(j) * 7919u);
				c.home_x = p.spot_x;
				c.home_y = p.spot_y;
				c.in_x   = p.x;
				c.in_y   = p.y;
				c.x      = c.home_x;
				c.y      = c.home_y;
				if (!cat) {    // (Hens, mice: here and there.)
					const float x = c.home_x + (Unit(c.seed) - 0.5f) * (mouse ? 24.0f : 48.0f);
					const float y = c.home_y + (Unit(Hash32(c.seed)) - 0.5f) * (mouse ? 24.0f : 48.0f);
					if (open_at(x, y, mouse) && Open_path(c.home_x, c.home_y, x, y, mouse)) {
						c.x = x;
						c.y = y;
					}
				}
				c.to_x   = c.x;
				c.to_y   = c.y;
				c.mode   = out ? 0 : 3;
				c.facing = int(c.seed % 4);
				c.until  = now + 2000 + c.seed % 8000;
				c.last   = now;
			}
			c.seen         = now;
			const float dt = std::min(float(now - c.last) / 1000.0f, 0.1f);
			c.last         = now;
			// Someone coming near: off it runs, away from them (mice back to
			// their spot and in under the sack, unless that's towards them or
			// round something; then away, and in where it stops).
			float       fx;
			float       fy;
			const float scare = cat ? (c.mode == 0 && day ? 18.0f : 26.0f) : mouse ? 30.0f : 20.0f;
			if (c.mode != 2 && c.mode != 3 && Near_someone(people, c.x, c.y, scare, fx, fy)) {
				if (mouse && (c.home_x - c.x) * fx + (c.home_y - c.y) * fy > -4.0f
					&& Open_path(c.x, c.y, c.home_x, c.home_y, true)) {
					go(c, c.home_x, c.home_y, 2);
				} else {
					const float a0 = std::atan2(fy, fx);
					const float r  = cat || mouse ? 40.0f : 28.0f;
					for (const float da : {0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 1.6f, -1.6f}) {
						const float px = c.x + std::cos(a0 + da) * r;
						const float py = c.y + std::sin(a0 + da) * r;
						if (open_at(px, py, mouse) && Open_path(c.x, c.y, px, py, mouse)) {
							go(c, px, py, 2);
							break;
						}
					}
				}
				if (mouse && c.mode == 2) {
					c.going_in = true;
				}
			}
			switch (c.mode) {
			case 0:    // Resting (pecking, lying, sitting).
				if (!out) {    // (In for the night, out of the rain: by way of its spot.)
					if (std::hypot(c.x - c.home_x, c.y - c.home_y) <= 6.0f) {
						go(c, c.in_x, c.in_y, 1);
						c.going_in = true;
					} else {
						head_for(c, c.home_x, c.home_y, mouse);
					}
				} else if (now > c.until) {
					float tx;
					float ty;
					if (!cat) {
						if (pick(c, c.home_x, c.home_y, mouse ? 28.0f : 40.0f, mouse, tx, ty)) {
							go(c, tx, ty, 1);
						}
					} else if (std::hypot(c.x - c.home_x, c.y - c.home_y) > 6.0f && !Near_someone(people, c.home_x, c.home_y, 40.0f, fx, fy)) {
						head_for(c, c.home_x, c.home_y, false);    // (Back to its spot.)
					} else if (!day && pick(c, c.home_x, c.home_y, 36.0f, false, tx, ty)) {
						go(c, tx, ty, 1);    // (Prowling.)
					}
					c.until = now + Hash32(c.seed + uint32(now)) % (mouse ? 3000 : 5000);
				}
				break;
			case 1:    // Walking...
			case 2: {    // ...running off.
				const float speed = c.mode == 2 ? (cat ? 42.0f : mouse ? 60.0f : 30.0f) : (cat ? 9.0f : mouse ? 26.0f : 10.0f);
				const float dx    = c.to_x - c.x;
				const float dy    = c.to_y - c.y;
				const float d     = std::hypot(dx, dy);
				if (d > 0.5f) {
					c.facing = Facing_of(dx, dy);
				}
				if (d > speed * dt) {
					c.x += dx / d * speed * dt;
					c.y += dy / d * speed * dt;
				} else if (c.going_in) {
					c.mode  = 3;
					c.until = now + (mouse ? 15000 + Hash32(c.seed + uint32(now)) % 25000 : 15000);
				} else {
					// There: a while pecking (hens), lying in the sun (cats by
					// day), sitting (cats at night, or after running off), or
					// sniffing about (mice).
					c.until = now + (mouse  ? 1000 + c.seed % 3000
									 : !cat ? 2000 + c.seed % 4000
									 : day && c.mode == 1 ? 20000 + c.seed % 30000
														  : 4000 + c.seed % 8000);
					c.mode  = 0;
					c.x     = c.to_x;
					c.y     = c.to_y;
				}
				break;
			}
			default:    // Gone in: out again in the morning, after the rain (mice: at night, once it's quiet).
				if (out && now > c.until && !Near_someone(people, c.in_x, c.in_y, 48.0f, fx, fy)) {
					c.x = c.in_x;
					c.y = c.in_y;
					go(c, c.home_x, c.home_y, 1);
				}
				break;
			}
			if (c.mode == 3) {
				continue;
			}
			// Hens peck, walk, and flap running off; cats lie down (or sit
			// at night), walk and run; mice sit up and crouch sniffing, and
			// scurry.
			const float hs    = Unit(c.seed);
			float       z     = 0.0f;
			int         frame = 0;
			if (mouse) {
				frame = c.mode == 0 ? (std::sin(time * 3.1f + hs * 20.0f) > 0.3f ? 3 : 0)
									: 1 + (int(time * (c.mode == 2 ? 18.0f : 12.0f) + hs * 2.0f) & 1);
			} else if (cat) {
				// (Lying in the sun on its spot; elsewhere, sitting.)
				const bool home = std::hypot(c.x - c.home_x, c.y - c.home_y) < 6.0f;
				frame = c.mode == 0 ? (day && home ? 13 : 0) : 1 + (int(time * (c.mode == 2 ? 12.0f : 5.0f) + hs * 2.0f) & 1);
			} else if (c.mode == 0) {
				frame = std::sin(time * 2.3f + hs * 20.0f) > 0.2f ? 13 : 0;
			} else if (c.mode == 2) {
				frame = (int(time * 10.0f) & 1) ? 7 : 3;
				z     = 2.0f * std::abs(std::sin(time * 10.0f));
			} else {
				frame = 1 + (int(time * 6.0f + hs * 2.0f) & 1);
			}
			Ambient_creature a = Creature(cat ? 495 : mouse ? 521 : 498, c.x, c.y, z, Facing_frame(c.facing, frame));
			a.ground           = true;
			ambient_creatures.push_back(a);
		}
	}
	for (auto it = critters.begin(); it != critters.end();) {
		it = now - it->second.seen > 120000 ? critters.erase(it) : std::next(it);
	}
}

/*
 *  Music: notes rising from an instrument while someone's at it (picked
 *  out by collect_lights), when they've sat down to it and they're playing
 *  (a tune now and then).
 */
static void Music_notes(Uint64 now) {
	const float     time = float(now) / 1000.0f;
	constexpr float gap  = 0.55f;    // Seconds between notes.
	for (const Haunt& p : haunts) {
		if (p.kind != Haunt::Music) {
			continue;
		}
		Player_state& st = players[(uint64_t(uint32(p.tx)) << 24) | uint32(p.ty)];
		if (st.seen == 0 || now - st.seen > 1500) {
			st.since = now;
		}
		st.seen            = now;
		const uint32 h     = Hash_tile(p.tx, p.ty, 0x5017u);
		const float  tune  = 20.0f + 10.0f * Unit(h);    // A tune and a rest, 13 s of it playing.
		const float  phase = 50.0f * Unit(Hash32(h));
		const float  start = float(st.since) / 1000.0f + 2.0f;
		for (int i = 0; i < 5; i++) {
			const float slot = std::floor(time / gap) - float(i);
			const float born = slot * gap;
			if (born < start || std::fmod(born + phase, tune) > 13.0f) {
				continue;
			}
			// (Rising straight up the screen: as far east as up.)
			const float      age  = time - born;
			const uint32     hs   = Hash32(uint32(int(slot)) ^ h);
			const float      rise = 9.0f * age;
			Ambient_creature c    = Creature(
                    24, p.x + (Unit(hs) - 0.5f) * 10.0f + 3.0f * std::sin(age * 2.2f + Unit(hs) * 6.0f) + rise,
                    p.y + (Unit(Hash32(hs)) - 0.5f) * 4.0f, p.z + 4.0f + rise, int(((hs >> 8) + uint32(age * 2.5f)) % 8));
			c.notes = true;
			ambient_creatures.push_back(c);
		}
	}
	for (auto it = players.begin(); it != players.end();) {
		it = now - it->second.seen > 60000 ? players.erase(it) : std::next(it);
	}
}

/*
 *  The creatures about the place (with the lighting's wildlife), drawn with
 *  the game's own: once a frame, before painting, where each one is and how
 *  it's posed.  Birds from their flocks (Find_flocks): pigeons potter about
 *  and turn round now and then; birds fly off a moment after each other,
 *  flapping, climbing away; gulls circle, gliding with a few beats of the
 *  wings now and then.  Bats flit about.  Then fish, flies, frogs, hens,
 *  cats, mice and music (above).  Where they were and where they are is repainted.
 */

void Game_window::update_wildlife(Uint32 now) {
	auto mark = [&]() {
		for (const Ambient_creature& c : ambient_creatures) {
			if (const Creature_pixels* px = Pixels_of(c)) {
				TileRect r(c.x - c.z - get_view_px() - px->xleft, c.y - c.z - get_view_py() - px->yabove, px->w, px->h);
				add_dirty(clip_to_paint(r.enlarge(2)));
			}
		}
	};
	mark();    // Where they were.
	ambient_creatures.clear();
	riding_rooks.clear();
	// (Rooks sitting in trees go onto the trees' sheet, to sway with them.)
	Tree_layer& trees = Tree_layer::get();
	trees.begin_riders();
	const Light_frame& lf = Light_frame::get();
	if (!main_actor || !lf.enabled || !lf.on(Light_frame::Fx_wildlife)) {
		fish_jumps.clear();
		trees.end_riders();
		return;
	}
	// The bird's frames: sitting (two ways round), and flying one way and
	// the other, the wings out (gliding), up, down.
	constexpr int sitting[2] = {1, 13};
	constexpr int flap[2][4] = {
			{7, 8, 9, 8},
            {16, 17, 18, 17}
    };
	constexpr int glide[2] = {0, 19};
	const float   time     = float(now) / 1000.0f;
	auto          bat      = [&](float x, float y, float z, int frame) {
        Ambient_creature c = Creature(493, x, y, z, frame);
        c.half             = true;
        ambient_creatures.push_back(c);
	};
	for (const Flock& f : Find_flocks(in_dungeon != 0, now)) {
		if (f.kind == 3) {
			if (f.mode == 0) {
				continue;    // (Roosting up in the dark.)
			}
			// They flit about a little way under the cave's roof.
			const float roof = lf.ceiling < 999.0f ? lf.ceiling : 48.0f;
			const float high = std::clamp(roof - 9.0f, 8.0f, 40.0f);
			for (int j = 0; j < f.count; j++) {
				const uint32 hb = Hash32(f.seed + uint32(j) * 7919u);
				const float  hj = Unit(hb);
				const float  hk = Unit(Hash32(hb ^ 0x9e3779b9u));
				// Dropping from the roof one after another, and going back
				// up, out of sight: 1 up there, 0 flitting about.
				const float u  = f.mode == 1 ? 1.0f - (f.time - hj * 1.2f) / 0.6f : (f.time - hj * 1.8f) / 0.7f;
				const float up = std::clamp(u, 0.0f, 1.0f);
				if (up >= 1.0f) {
					continue;
				}
				float bx;
				float by;
				float nx;
				float ny;
				Bat_at(f, hj, hk, time, bx, by);
				Bat_at(f, hj, hk, time + 0.05f, nx, ny);
				const float ease = up * up * (3.0f - 2.0f * up);
				const float bz   = high + 2.5f * std::sin(time * 1.9f + hj * 7.0f) + (roof - high) * ease;
				bat(bx, by, bz, Bat_frame(bx, by, nx, ny, time, hj));
			}
			continue;
		}
		if (f.mode == 1 && f.time > 6.0f) {
			continue;    // (Long gone.)
		}
		for (int j = 0; j < f.count; j++) {
			const uint32 hb = Hash32(f.seed + uint32(j) * 7919u);
			const float  hj = Unit(hb);
			const float  hk = Unit(Hash32(hb ^ 0x9e3779b9u));
			float        bx;
			float        by;
			float        bz;
			int          frame;
			bool         sits  = false;
			float        close = 0.0f;    // (1 on its perch; 0 well off it.)
			if (f.kind == 4) {
				// Bats out at night, flitting about over a roof or a tree;
				// flying off out along the way they go, climbing (or coming).
				float nx;
				float ny;
				Bat_at(f, hj, hk, time, bx, by);
				Bat_at(f, hj, hk, time + 0.05f, nx, ny);
				bz            = f.z + 4.0f * std::sin(time * 1.9f + hj * 7.0f);
				const float u = f.mode == 1 ? std::max(f.time - hj * 0.4f, 0.0f) : f.mode == 2 ? std::max(2.5f - f.time - hj * 0.4f, 0.0f) : 0.0f;
				if (u > 0.0f) {
					const float d = 14.0f * u + 7.0f * u * u;
					bx += f.flee_x * d;
					by += f.flee_y * d;
					bz += 16.0f * u + 8.0f * u * u;
					nx = bx + (f.mode == 1 ? f.flee_x : -f.flee_x);
					ny = by + (f.mode == 1 ? f.flee_y : -f.flee_y);
				}
				bat(bx, by, bz, Bat_frame(bx, by, nx, ny, time, hj));
				continue;
			}
			if (f.kind == 2) {
				const float dir  = hj < 0.5f ? -1.0f : 1.0f;
				const float ang  = time * (0.25f + 0.1f * hk) * dir + hj * 6.283f;
				const float r    = f.radius * (0.7f + 0.3f * std::sin(time * 0.13f + hj * 9.0f));
				bx               = f.x + std::cos(ang) * r;
				by               = f.y + std::sin(ang) * r;
				bz               = f.z + 5.0f * std::sin(time * 0.3f + hk * 7.0f);
				const int  way   = -std::sin(ang) * dir > 0.0f ? 0 : 1;
				const bool beats = std::sin(time * 0.6f + hj * 17.0f) > 0.8f;
				frame            = beats ? flap[way][int(time * 8.0f + hk * 4.0f) & 3] : glide[way];
			} else {
				float hx = f.x + (hj - 0.5f) * 2.0f * (f.kind == 0 ? f.radius : 4.0f);
				float hy = f.y + (hk - 0.5f) * 2.0f * (f.kind == 0 ? f.radius : 4.0f);
				if (f.kind == 0) {    // (Pottering about.)
					hx += 2.5f * std::sin(time * 0.21f + hj * 20.0f);
					hy += 2.5f * std::cos(time * 0.17f + hk * 20.0f);
				}
				const float u = f.mode == 1 ? std::max(f.time - hj * 0.4f, 0.0f) : f.mode == 2 ? std::max(2.5f - f.time, 0.0f) : 0.0f;
				sits          = u <= 0.0f;
				close         = std::clamp(1.0f - u / 0.7f, 0.0f, 1.0f);
				if (u <= 0.0f) {
					bx    = hx;
					by    = hy;
					bz    = f.z;
					frame = sitting[(hk < 0.5f) != (std::fmod(time * 0.07f + hj, 1.0f) < 0.5f)];    // (Turning round now and then.)
				} else {
					float wxd = f.flee_x + (hj - 0.5f) * 0.8f;
					float wyd = f.flee_y + (hk - 0.5f) * 0.8f;
					const float len = std::max(std::hypot(wxd, wyd), 0.01f);
					wxd /= len;
					wyd /= len;
					bx    = hx + wxd * (14.0f * u + 7.0f * u * u);
					by    = hy + wyd * (14.0f * u + 7.0f * u * u);
					bz    = f.z + 16.0f * u + 8.0f * u * u;
					frame = flap[wxd > 0.0f ? 0 : 1][int(time * 10.0f + hj * 4.0f) & 3];
				}
			}
			Ambient_creature c = Creature(716, bx, by, bz, frame);
			c.gull             = f.kind == 2;
			c.rook             = f.kind == 5;
			c.parrot           = f.parrot;
			if (c.rook && f.tree) {
				// In its tree's top: drawn with the tree, so the wind moves
				// them together.  (Flying up out of it, or coming down, it
				// leaves from where the crown is, and lands there.)
				const Creature_pixels* px = sits ? Pixels_of(c) : nullptr;
				if (px) {
					int sx;
					int sy;
					Creature_screen(c, get_view_px(), get_view_py(), sx, sy);
					// (With room for a parrot's black line.)
					const TileRect r(sx - px->xleft - 1, sy - px->yabove - 1, px->w + 2, px->h + 2);
					const bool     rides = trees.ride(
							this, (uint64(f.seed) << 8) | uint64(j & 255), c.frame, f.tree, r, [&](Image_buffer8* ib) {
								Paint_creature(ib, c, px, get_view_px(), get_view_py());
							});
					if (rides) {
						riding_rooks.push_back(c);
						continue;
					}
				} else if (close > 0.0f) {
					c.x += int(std::lround(trees.lean_of(f.tree) * close));
				}
			}
			ambient_creatures.push_back(c);
		}
	}
	trees.end_riders();
	if (GAME_BG || GAME_SI) {    // (The game's fish: the same in both.)
		Fish_poses(now, in_dungeon != 0);
	}
	Fly_poses(now, in_dungeon != 0);
	Frog_poses(now, in_dungeon != 0);
	Critter_poses(now);
	Music_notes(now);
	mark();    // Where they are.
}

// Dev: the creatures drawn now (tile, height, what, frame).
void Dev_print_birds() {
	for (const Ambient_creature& c : riding_rooks) {
		std::cout << "[dev]   " << (c.parrot ? "parrot" : "rook") << " at " << c.x / c_tilesize << " " << c.y / c_tilesize << " z " << c.z << " frame " << c.frame
				  << ", sitting in its tree (drawn with it)" << std::endl;
	}
	for (const Ambient_creature& c : ambient_creatures) {
		const char* what = c.notes          ? "notes"
						   : c.shape == Frog_shape ? "frog"
						   : c.shape == 493 ? "bat"
						   : c.shape == 509 ? "fish"
						   : c.shape == 517 ? "flies"
						   : c.shape == 498 ? "hen"
						   : c.shape == 495 ? "cat"
						   : c.shape == 521 ? "mouse"
						   : c.gull         ? "gull"
						   : c.parrot       ? "parrot"
						   : c.rook         ? "rook"
											: "bird";
		const Game_window* gw = Game_window::get_instance();
		std::cout << "[dev]   " << what << " at " << c.x / c_tilesize << " " << c.y / c_tilesize << " z " << c.z << " frame "
				  << c.frame << " screen " << c.x - c.z - gw->get_view_px() << " " << c.y - c.z - gw->get_view_py() << std::endl;
	}
	std::cout << "[dev]   " << roosts.size() << " trees and big bushes for rooks; trees within 8 tiles of the Avatar: ";
	if (const Actor* av = Game_window::get_instance()->get_main_actor()) {
		std::cout << Trees_near(av->get_tile().tx, av->get_tile().ty, 8);
	}
	std::cout << std::endl;
	for (const auto& [key, st] : flock_states) {
		if ((key >> 48) == 5) {
			std::cout << "[dev]   " << (st.parrot ? "parrot" : "rook") << " mode " << st.mode << (st.roosts ? " in a tree at " : " no tree")
					  << (st.roosts ? std::to_string(int(st.roost_x) / c_tilesize) + " " + std::to_string(int(st.roost_y) / c_tilesize) : "")
					  << std::endl;
		}
	}
	const Light_frame& lf = Light_frame::get();
	std::cout << "[dev]   hour " << lf.hour << " sunrise " << lf.sunrise() << " sunset " << lf.sunset() << " insects " << lf.insects
			  << " rain " << lf.rain << std::endl;
	static const char* const kinds[] = {"roof", "tree", "rubbish", "coop", "music", "door", "stores"};
	for (const Haunt& p : haunts) {
		std::cout << "[dev]   (" << kinds[p.kind] << " at " << p.tx << " " << p.ty << " z " << p.z;
		if (p.kind == Haunt::Coop || p.kind == Haunt::Door || p.kind == Haunt::Stores) {
			std::cout << ", spot " << int(p.spot_x) / c_tilesize << " " << int(p.spot_y) / c_tilesize;
		}
		std::cout << ")" << std::endl;
	}
}

// Dev: a fish jumps near the Avatar (if there's water there).
void Dev_fish_jump() {
	force_fish = true;
}

// Dev: banks frogs would live on, round tile (tx, ty) out to r tiles: open
// ground (not a swamp's bog) by a pond or a slow river, one per 24 tiles
// round, with how much open bank there is near it.
void Dev_frog_spots(int tx, int ty, int r) {
	int shown = 0;
	for (int gy = (ty - r) / 24; gy <= (ty + r) / 24 && shown < 60; gy++) {
		for (int gx = (tx - r) / 24; gx <= (tx + r) / 24 && shown < 60; gx++) {
			int best = 0;
			int bx   = 0;
			int by   = 0;
			for (int cy = gy * 8; cy < gy * 8 + 8; cy++) {
				for (int cx = gx * 8; cx < gx * 8 + 8; cx++) {
					const Frog_bank& b = Frog_bank_in(cx, cy);
					if (b.tx < 0 || b.pool) {
						continue;
					}
					int open = 0;    // (Open ground round it: a bank one can see.)
					for (int dy = -3; dy <= 3; dy++) {
						for (int dx = -3; dx <= 3; dx++) {
							open += Open_ground(b.tx + dx, b.ty + dy) ? 1 : 0;
						}
					}
					if (open > best) {
						best = open;
						bx   = b.tx;
						by   = b.ty;
					}
				}
			}
			if (best > 0) {
				std::cout << "[dev] frog bank at " << bx << " " << by << ", open " << best << "/49" << std::endl;
				shown++;
			}
		}
	}
	frog_banks.clear();
}

// Dev: the frog sitting nearest tile (tx, ty) leaps into the water now.
void Dev_frog_leap(int tx, int ty) {
	Frog*       best = nullptr;
	float       bd   = 1e9f;
	const float x    = float(tx * c_tilesize + 4);
	const float y    = float(ty * c_tilesize + 4);
	for (auto& [key, f] : frogs) {
		const float d = std::hypot(f.x - x, f.y - y);
		if (f.mode == 0 && d < bd) {
			bd   = d;
			best = &f;
		}
	}
	if (!best) {
		std::cout << "[dev] frogleap: no frog sitting" << std::endl;
		return;
	}
	best->mode   = 2;
	best->since  = SDL_GetTicks();
	best->from_x = best->x;
	best->from_y = best->y;
	best->to_x   = best->pond_x;
	best->to_y   = best->pond_y;
	best->facing = Facing_of(best->pond_x - best->x, best->pond_y - best->y);
	std::cout << "[dev] frogleap: frog at " << int(best->x) / c_tilesize << " " << int(best->y) / c_tilesize << " into "
			  << int(best->pond_x) / c_tilesize << " " << int(best->pond_y) / c_tilesize << std::endl;
}

/*
 *  Paint the creatures (as things in the world, recorded for the lighting
 *  as little boxes where they are, so they're lit and cast shadows; the
 *  music's notes as lit by themselves; flies not recorded, so they're lit
 *  as what's under them and cast no shadow).  Those on the ground are hidden
 *  behind what's in front of them: where the G-buffer has a surface further
 *  along the pixel's ray, towards the eye, than theirs.  (They're drawn
 *  upright, as people are: each pixel stands in a plane across their feet,
 *  as high above them as it's drawn; not at the feet, or a wall just
 *  behind would hide all but their feet.)
 */

// One of them, into the picture (or, a rook sitting in a tree, onto the
// trees' sheet: Tree_layer::ride).
static void Paint_creature(Image_buffer8* ib, const Ambient_creature& c, const Creature_pixels* px, int view_px, int view_py) {
	// Gulls: the bird made white and grey (by brightness), keeping its
	// outline.  Rooks: made black, a little blue in the sheen.  Fish: the
	// game's (bright green) made silver.
	static unsigned char gull[256];
	static unsigned char rook[256];
	static unsigned char parrot[256];
	static unsigned char silver[256];
	static bool          tints_made = false;
	if (!tints_made) {
		const unsigned char* pal  = Game_window::get_instance()->get_win()->get_albedo_palette();
		auto                 tint = [&](unsigned char* to, float base, float gain, float r, float g, float b) {
            for (int i = 0; i < 256; i++) {
                to[i] = uint8(i);
                if (!pal) {
                    continue;
                }
                const float lum = (0.2126f * pal[3 * i] + 0.7152f * pal[3 * i + 1] + 0.0722f * pal[3 * i + 2]) / 255.0f;
                if (lum < 0.12f) {
                    continue;
                }
                const float t    = std::min(1.0f, base + gain * lum);
                int         best = i;
                float       bd   = 1e9f;
                for (int k = 0; k < 0xe0; k++) {    // (Not the cycling colours, 0xe0 up.)
                    const float dr = pal[3 * k] / 255.0f - t * r;
                    const float dg = pal[3 * k + 1] / 255.0f - t * g;
                    const float db = pal[3 * k + 2] / 255.0f - t * b;
                    const float d  = dr * dr + dg * dg + db * db;
                    if (d < bd) {
                        bd   = d;
                        best = k;
                    }
                }
                to[i] = uint8(best);
            }
		};
		tint(gull, 0.5f, 0.6f, 1.0f, 1.0f, 0.98f);
		tint(rook, 0.04f, 0.22f, 0.86f, 0.9f, 1.0f);
		tint(silver, 0.2f, 0.7f, 0.76f, 0.84f, 0.93f);
		// Parrots: the bird's browns made the greens of the game's own
		// parrot (the one on a perch, among the desk things), dark to
		// bright as they were; the blue sheen of its feathers yellow, as
		// that one's head is; its beak left.  (And a black line drawn
		// round it, below, as that one has: green on the palms' green
		// it's hard enough to see.)
		for (int i = 0; i < 256; i++) {
			parrot[i] = uint8(i);
			if (!pal) {
				continue;
			}
			const float r   = pal[3 * i] / 255.0f;
			const float g   = pal[3 * i + 1] / 255.0f;
			const float b   = pal[3 * i + 2] / 255.0f;
			const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
			if (lum <= 0.05f || (r > 2.5f * b && lum > 0.4f)) {
				continue;
			}
			auto between = [](const float* from, const float* to, float t, float* out) {
				for (int k = 0; k < 3; k++) {
					out[k] = from[k] + (to[k] - from[k]) * t;
				}
			};
			constexpr float dark[3]   = {0.016f, 0.36f, 0.0f};
			constexpr float mid[3]    = {0.11f, 0.75f, 0.0f};
			constexpr float bright[3] = {0.22f, 0.99f, 0.0f};
			constexpr float lime[3]   = {0.6f, 0.8f, 0.0f};
			constexpr float yellow[3] = {0.95f, 0.9f, 0.05f};
			float           want[3];
			if (lum < 0.12f) {    // (Its own dark edge, inside the line.)
				want[0] = 0.0f;
				want[1] = 0.3f;
				want[2] = 0.0f;
			} else if (b > r + 0.15f) {
				between(lime, yellow, std::clamp((lum - 0.4f) / 0.4f, 0.0f, 1.0f), want);
			} else {
				const float t = std::clamp((lum - 0.15f) / 0.6f, 0.0f, 1.0f);
				if (t < 0.5f) {
					between(dark, mid, 2.0f * t, want);
				} else {
					between(mid, bright, 2.0f * t - 1.0f, want);
				}
			}
			int   best = i;
			float bd   = 1e9f;
			for (int k = 0; k < 0xe0; k++) {    // (Not the cycling colours.)
				const float dr = pal[3 * k] / 255.0f - want[0];
				const float dg = pal[3 * k + 1] / 255.0f - want[1];
				const float db = pal[3 * k + 2] / 255.0f - want[2];
				const float d  = dr * dr + dg * dg + db * db;
				if (d < bd) {
					bd   = d;
					best = k;
				}
			}
			parrot[i] = uint8(best);
		}
		tints_made = pal != nullptr;
	}
	const uint32*  gbits = ib->get_gbuffer();
	unsigned char* bits  = ib->get_bits();
	const int      pitch = int(ib->get_line_width());
	int            cx;
	int            cy;
	int            cw;
	int            ch;
	ib->get_clip(cx, cy, cw, ch);
	// (The land under it: terrain.h.  Lit that much higher; drawn so too
	// if the land's raised.)
	const int land = int(std::lround(Terrain::get().at_px(float(c.x), float(c.y))));
	int       sx;
	int       sy;
	Creature_screen(c, view_px, view_py, sx, sy);
	// (A creature, as people are: not solid down to the ground below it,
	// which in the air cast a long shadow; and no snow settles on it.)
	Gbuf_stamp s = Gbuf_stamp::object_box(sx, sy, c.z / 4, 1, 1, 1, Gbuf::Actor, land);
	s.material   = Gbuf::Person;
	s.bevel      = 2.0f;
	const Gbuf_stamp prev = ib->set_gstamp(c.notes ? Gbuf_stamp::constant(Gbuf::unlit_pixel) : s);
	// (A parrot's black line runs a pixel outside its art.)
	const int  edge = c.parrot ? 1 : 0;
	const auto art  = [&](int i, int j) -> unsigned char {
		return i < 0 || j < 0 || i >= px->w || j >= px->h ? 255 : px->pix[size_t(j) * px->w + i];
	};
	for (int j = -edge; j < px->h + edge; j++) {
		const int y = sy - px->yabove + j;
		if (y < cy || y >= cy + ch) {
			continue;
		}
		for (int i = -edge; i < px->w + edge; i++) {
			unsigned char v = art(i, j);
			const int     x = sx - px->xleft + i;
			if (x < cx || x >= cx + cw) {
				continue;
			}
			const bool line = v == 255 && edge
							  && (art(i - 1, j) != 255 || art(i + 1, j) != 255 || art(i, j - 1) != 255 || art(i, j + 1) != 255);
			if (v == 255 && !line) {
				continue;
			}
			if (c.ground && gbits && int(gbits[y * pitch + x] & 0xff) > c.z + land + std::max(sy - y, 0) + 1) {
				continue;
			}
			const unsigned char colour = line ? 0 : c.gull ? gull[v] : c.parrot ? parrot[v] : c.rook ? rook[v] : c.shape == 509 ? silver[v] : v;
			if (c.speck) {
				bits[y * pitch + x] = colour;
			} else {
				ib->put_pixel8(colour, x, y);
			}
		}
	}
	ib->set_gstamp(prev);
}

void Game_window::paint_wildlife() {
	Image_buffer8* ib = win->get_ib8();
	for (const Ambient_creature& c : ambient_creatures) {
		if (const Creature_pixels* px = Pixels_of(c)) {
			Paint_creature(ib, c, px, get_view_px(), get_view_py());
		}
	}
}

/*
 *  A lantern swaying in the wind (hd_lights.txt 'sway'): its light swings a
 *  little to and fro along the wind, each at its own pace, as the game's
 *  own pool of light under a lamp drifts; further in a gale, leaning
 *  downwind, and hardly at all under a roof.  And it breathes, brighter and
 *  dimmer, slowly and unevenly, a flame behind glass, fluttering a little
 *  in a gale.  ('fx wind off': no swinging.)
 */
static void Sway_light(Point_light& l, const Game_object* obj, const Light_frame& frame) {
	const Tile_coord t     = obj->get_tile();
	const uint32     h     = Hash_tile(t.tx, t.ty, 0x5a7au);
	const float      ph    = 6.2832f * Unit(h);
	const float      ph2   = 6.2832f * Unit(Hash32(h));
	const float      time  = float(SDL_GetTicks() % 3600000) / 1000.0f;
	const float      gale  = frame.gale;
	const float      gusts = 1.0f + 0.35f * std::sin(time * 0.07f) + 0.2f * std::sin(time * 0.23f + 1.3f);
	if (frame.on(Light_frame::Fx_wind)) {
		const float reach = Roofed(l.x, l.y, l.z) ? 0.4f : (1.2f + 3.0f * gale) * gusts;
		const float w     = 6.2832f / (2.6f + 1.2f * Unit(Hash32(h + 1)));    // (A swing in 2.6-3.8 s.)
		const float along = reach * (0.75f * std::sin(time * w + ph) + 0.25f * std::sin(time * w * 2.1f + 2.0f * ph) + 0.5f * gale);
		const float across = 0.3f * reach * std::sin(time * w * 0.63f + ph2);
		const float dx     = 0.953f * along + 0.301f * across;    // (The wind's way, as air.frag's.)
		const float dy     = -0.301f * along + 0.953f * across;
		l.x += dx;
		l.y += dy;
		// (Its own box goes with it, still taking in the whole lamp.)
		l.half_x += std::abs(dx);
		l.half_y += std::abs(dy);
	}
	const float breath = 1.0f + 0.04f * (0.6f * std::sin(time * 1.1f + ph) + 0.4f * std::sin(time * 2.9f + ph2))
						 + 0.05f * gale * gusts * std::sin(time * 9.3f + ph2);
	l.r *= breath;
	l.g *= breath;
	l.b *= breath;
}

void Game_render::collect_lights(std::vector<Point_light>& lights) {
	lights.clear();
	Light_frame& frame_out = Light_frame::get();
	frame_out.fountains.clear();
	frame_out.motes.clear();
	frame_out.leaves.clear();
	frame_out.smokes.clear();
	frame_out.breaths.clear();
	frame_out.wisps.clear();
	frame_out.walkers.clear();
	frame_out.wakes.clear();
	frame_out.dragons.clear();
	frame_out.footprints.clear();
	frame_out.impacts.clear();
	frame_out.carpets.clear();
	frame_out.gold = 0;
	Game_window* gwin = Game_window::get_instance();
	Main_actor*  av   = gwin->get_main_actor();
	if (!av) {
		return;
	}
	// 'forward' moves the light out in front of the object, towards the
	// viewer (a torch held out, lighting its carrier's front).
	auto add = [&](const Game_object* obj, int brightness, const Hd_light& kind, float height, bool forward = false) {
        int x;
        int y;
        gwin->get_shape_location(obj, x, y);
        const Gbuf_stamp box = Object_stamp(obj, x, y);
        Point_light      l   = Light_for(kind, brightness);
        l.x                  = (box.xa + box.xb) * 0.5f + (forward ? 0.6f * (box.xb - box.xa) : 0.0f);
        l.y                  = (box.ya + box.yb) * 0.5f + (forward ? 0.6f * (box.yb - box.ya) : 0.0f);
        l.z                  = box.za + height * (box.zb - box.za) + 1.0f;
        // A tall, thin light (a candlestick, a torch on a stand) is often
        // drawn much taller than the game's box for it: the light's at the
        // flame, at the tip of the sprite, up and to the left.
        if (box.glow_min_e > -(1 << 19)) {
            if (const Shape_frame* fr = obj->get_shape()) {
                l.z = std::max(l.z, box.za - 3.0f + 0.5f * float(fr->get_xleft() + fr->get_yabove()) - 2.0f);
            }
        }
        // A light on a wall (a sconce, a torch in a bracket): a small thing
        // off the floor with nothing under it, beside a wall; or set in the
        // wall's own tile (some are), the wall above and below it.
        const Tile_coord t        = obj->get_tile();
        const bool       small    = box.xb - box.xa <= c_tilesize && box.yb - box.ya <= c_tilesize;
        const int        land     = Terrain::get().under_object(obj);    // (The box is over the land: terrain.h.)
        const int        top_lift = (box.zb - land + 3) / 4;    // The first lift above it (the game's).
        const bool       held_up  = t.tz <= 0 || Tile_occupied(t.tx, t.ty, t.tz - 1);
        const bool       in_wall  = small && t.tz > 0 && held_up && Tile_occupied(t.tx, t.ty, top_lift);
        bool             on_wall  = false;
        if (small && !held_up) {
            for (int k = 0; k < 4 && !on_wall; k++) {
                on_wall = Tile_occupied(t.tx + (k == 0 ? 1 : k == 1 ? -1 : 0), t.ty + (k == 2 ? 1 : k == 3 ? -1 : 0), t.tz);
            }
        }
        // (Not up in the ceiling over it: a sconce up a wall reaches the
        // floor of the storey above, and a light in there lit nothing, every
        // shadow ray to it ending in the floor.  Kept 4 under it: the hidden
        // ceiling counts as solid a little below its underside, trace.glsl.)
        const int ceiling = Ceiling_lift(t, top_lift, in_wall);
        if (ceiling != 255) {
            l.z = std::max(std::min(l.z, 4.0f * ceiling - 4.0f + float(land)), box.za + 1.0f);
        }
        l.half_x             = 0.5f * (box.xb - box.xa) + 1.0f;
        l.half_y             = 0.5f * (box.yb - box.ya) + 1.0f;
        l.z_min              = box.za - 1.0f;
        l.z_max              = std::max(box.zb + 2.0f, l.z + 1.0f);
        // A light on a wall is drawn on the wall, and lights both sides of it
        // in the game, as it did without shadows: the wall's a tile thick,
        // and which side it's on is the map's business, not the player's.
        // So its own box, which its shadow rays pass through, takes in the
        // wall tiles beside it (or round it), down to the floor.
        if (on_wall || in_wall) {
            l.half_x += float(c_tilesize);
            l.half_y += float(c_tilesize);
            l.z_min = std::min(l.z_min, Floor_under(t) - 1.0f);
        }
        lights.push_back(l);
	};
	// A chunk past the screen on every side, so lights just off it still
	// reach onto it.
	const int  start_cx = (gwin->scrolltx / c_tiles_per_chunk - 1 + c_num_chunks) % c_num_chunks;
	const int  start_cy = (gwin->scrollty / c_tiles_per_chunk - 1 + c_num_chunks) % c_num_chunks;
	const int  ncx      = gwin->get_width() / c_chunksize + 3;
	const int  ncy      = gwin->get_height() / c_chunksize + 3;
	const bool dungeon  = gwin->is_in_dungeon() != 0;
	// Windows, and lights that mean someone's home (not street lamps or
	// campfires), for lighting windows at night.
	std::vector<const Game_object*> windows;
	std::vector<const Game_object*> daylight_objs;    // Let daylight into rooms.
	int                             tree_count = 0;    // Trees round the view.
	std::vector<const Game_object*> sunlit;
	std::vector<const Game_object*> magic_objs;
	std::vector<Actor*>             enchanted;    // Actors: magic weapons, enchantments.
	std::vector<const Barge_object*> ships;
	std::vector<const Game_object*>  roofs;    // For drips after rain.
	std::vector<const Game_object*>  roof_tops;    // For birds to sit on.
	std::vector<const Game_object*>  roost_objs;   // For rooks to settle in.
	std::vector<std::pair<const Game_object*, Haunt::Kind>> haunt_objs;    // For the other creatures.
	std::vector<std::pair<float, Leaf_fall>> leaf_trees;    // By distance from the middle.
	std::vector<std::pair<float, Smoke_source>> smokes;      // Likewise.
	std::vector<std::pair<float, Breath>>       breaths;     // Likewise.
	std::vector<std::array<float, 3>>           forest;      // Trees (crown's middle, ground).
	// The cold (Britannia's seasons; without them, only over snow): homes
	// are heated (chimneys smoke more, windows glow), and breath shows.
	// (Nor without them on ground that is always snow and ice, as Serpent
	// Isle's north: the more of it in view, the colder.)
	const bool  seasons = Climate::active();
	const float frozen  = seasons ? 0.0f : Frozen_ground(gwin);
	const float temp    = seasons ? Climate::get().now().temp
						  : frame_out.snow_cover > 0.3f ? -2.0f : 15.0f - 21.0f * std::clamp((frozen - 0.1f) / 0.4f, 0.0f, 1.0f);
	const float heating = seasons ? std::clamp((14.0f - temp) / 14.0f, 0.0f, 1.0f) : 0.0f;
	const float chill   = std::clamp((6.0f - temp) / 8.0f, 0.0f, 1.0f);
	const float mid_x = gwin->get_width() * 0.5f;
	const float mid_y = gwin->get_height() * 0.5f;
	// One pool of spill light per eight tiles across. Anchor the groups
	// to the world so scrolling never repositions them.
	struct Lava_pool {
		Point_light light{};
		int count = 0;
	};
	std::map<std::pair<int, int>, Lava_pool> lava;
	std::vector<Point_light>        home_lights;
	Hd_object_table&                table = Hd_object_table::get();
	for (int j = 0; j < ncy; j++) {
		for (int i = 0; i < ncx; i++) {
			Map_chunk*      chunk = gwin->map->get_chunk((start_cx + i) % c_num_chunks, (start_cy + j) % c_num_chunks);
			const bool      has_dungeon = chunk->has_dungeon();
			Object_iterator next(chunk->get_objects());
			Game_object*    obj;
			while ((obj = next.get_next()) != nullptr) {
				if (table.is_window(obj->get_shapenum(), obj->get_framenum())) {
					windows.push_back(obj);
				}
				if (!dungeon && table.is_daylight(obj->get_shapenum(), obj->get_framenum())) {
					daylight_objs.push_back(obj);
				}
				if (!dungeon && table.is_sunlit(obj->get_shapenum())) {
					sunlit.push_back(obj);
				}
				if (table.magic(obj->get_shapenum())) {
					magic_objs.push_back(obj);
				}
				if (table.is_gold(obj->get_shapenum())) {
					frame_out.gold++;
				}
				if (Actor* act = obj->as_actor()) {
					enchanted.push_back(act);
				}
				if (const Barge_object* barge = obj->as_barge()) {
					ships.push_back(barge);
				}
				if (!dungeon && !has_dungeon && table.material(obj->get_shapenum()) == Gbuf::Roof
					&& obj->get_lift() < gwin->get_render_skip_lift()) {
					if (frame_out.wetness > 0.15f) {
						roofs.push_back(obj);
					}
					roof_tops.push_back(obj);
					haunt_objs.emplace_back(obj, Haunt::Roof);
				}
				// Trees and big bushes (3 lifts or more) for rooks to settle in.
				if (!dungeon && !has_dungeon) {
					const Gbuf::Material m = table.material(obj->get_shapenum(), obj->get_framenum());
					if (m == Gbuf::Forest || (m == Gbuf::Organic && obj->get_info().get_3d_height() >= 3)) {
						roost_objs.push_back(obj);
					}
				}
				// Smoke from chimneys and fires, and from roofs over hearths.
				if (!dungeon && !has_dungeon
					&& (table.is_smoke(obj->get_shapenum()) || table.is_hearth(obj->get_shapenum())
						|| table.is_open_fire(obj->get_shapenum()))) {
					int x;
					int y;
					gwin->get_shape_location(obj, x, y);
					const Gbuf_stamp box = Object_stamp(obj, x, y);
					const float      cx  = (box.xa + box.xb) * 0.5f;
					const float      cy  = (box.ya + box.yb) * 0.5f;
					const int        top = gwin->get_render_skip_lift();
					Smoke_source     s{cx, cy, 0, 0};
					if (table.is_smoke(obj->get_shapenum()) || table.is_open_fire(obj->get_shapenum())) {
						// (Not one indoors, under a roof or a chimney hood with
						// roof round it: its smoke goes up the chimney.  The game's
						// roof test looks from 4 lifts above where it's given.)
						const bool fire   = table.is_open_fire(obj->get_shapenum());
						bool       roofed = false;
						for (int k = 0; k < 5; k++) {
							const float ox = k == 1 ? 10.0f : k == 2 ? -10.0f : 0.0f;
							const float oy = k == 3 ? 10.0f : k == 4 ? -10.0f : 0.0f;
							roofed         = roofed || Roofed(cx + ox, cy + oy, float(box.za));
						}
						if (obj->get_lift() < top && !roofed) {
							s.z      = float(box.zb);
							s.amount = fire ? 0.6f : 1.0f;    // (Fires: less.)
							if (!fire && seasons) {    // Chimneys: little in summer (cooking), a lot in winter.
								s.amount *= 0.3f + 1.15f * heating;
							}
						}
					} else {
						const int roof = Roof_lift(cx, cy, float(box.za));
						if (roof != 255 && roof < top) {
							s.z      = roof * 4.0f + 14.0f;    // Above the ridge.
							s.amount = 0.85f * (seasons ? 0.3f + 1.15f * heating : 1.0f);
						}
					}
					if (s.amount > 0) {
						const float sx = cx - s.z - mid_x;
						const float sy = cy - s.z - mid_y;
						smokes.push_back({sx * sx + sy * sy, s});
					}
				}
				// Autumn trees drop their leaves.
				if (!dungeon && !has_dungeon && table.material(obj->get_shapenum(), obj->get_framenum()) == Gbuf::Forest) {
					tree_count++;
					haunt_objs.emplace_back(obj, Haunt::Tree);
					{
						int x;
						int y;
						gwin->get_shape_location(obj, x, y);
						const Gbuf_stamp   box = Object_stamp(obj, x, y);
						const Shape_frame* fr  = obj->get_shape();
						const float        sx  = x - fr->get_xleft() + 0.5f * fr->get_width();
						const float        sy  = y - fr->get_yabove() + 0.5f * fr->get_height();
						// (Wisps appear where they'll be seen.)
						if (sx > 40 && sy > 40 && sx < gwin->get_width() - 40 && sy < gwin->get_height() - 40) {
							forest.push_back({sx + box.zb, sy + box.zb, float(box.za)});
						}
					}
					const std::array<float, 4>& leaf = Autumn_of(obj->get_shape(), obj->get_shapenum(), obj->get_framenum());
					if (leaf[3] > 0) {
						int x;
						int y;
						gwin->get_shape_location(obj, x, y);
						const Gbuf_stamp   box = Object_stamp(obj, x, y);
						const Shape_frame* fr  = obj->get_shape();
						// The crown as drawn: the middle of the sprite, at the
						// top of the tree.
						const float sx  = x - fr->get_xleft() + 0.5f * fr->get_width();
						const float sy  = y - fr->get_yabove() + 0.45f * fr->get_height();
						const float rad = 0.3f * std::min(fr->get_width(), fr->get_height());
						leaf_trees.push_back(
								{(sx - mid_x) * (sx - mid_x) + (sy - mid_y) * (sy - mid_y),
								 {sx + box.zb, sy + box.zb, float(box.zb), rad, leaf[0], leaf[1], leaf[2], float(box.za)}});
					}
				}
				// For the other creatures (Black Gate's things): scraps of food,
				// dung, bodies and troughs (flies), coops and haystacks (hens),
				// doors on the ground floor (a cat on the doorstep),
				// instruments (music), and stores on the ground floor: sacks,
				// barrels, crates, kegs, haystacks, scraps (mice).
				const bool ground_floor = !dungeon && !has_dungeon && obj->get_lift() == 0;
				// (The same shapes in Serpent Isle, but for three: its 1023 is
				// the Silver Tree, 677 stockings, 691 a goblin.  And it has
				// no mouse to draw, so no stores for mice to be after.)
				const bool bg     = GAME_BG;
				const int  hshape = obj->get_shapenum();
				if ((bg || GAME_SI) && (bg || (hshape != 1023 && hshape != 677 && hshape != 691))) {
					switch (hshape) {
					case 415: {    // Rubbish: the scraps flies are after (and mice).
						const int f = obj->get_framenum();
						if (f <= 3 || f == 8 || f == 9 || f == 10 || f == 19 || f == 20 || f == 28) {
							haunt_objs.emplace_back(obj, Haunt::Rubbish);
						}
						if (bg && ground_floor && (f <= 3 || f == 8 || f == 9 || f == 28)) {
							haunt_objs.emplace_back(obj, Haunt::Stores);
						}
						break;
					}
					case 400:
					case 414:
					case 762:
					case 778:
					case 892:    // Bodies.
					case 719:
					case 741:    // Troughs.
						haunt_objs.emplace_back(obj, Haunt::Rubbish);
						break;
					case 210:
					case 1023:    // Coops, haystacks.
						if (!dungeon && !has_dungeon) {
							haunt_objs.emplace_back(obj, Haunt::Coop);
						}
						if (bg && ground_floor && obj->get_shapenum() == 1023) {
							haunt_objs.emplace_back(obj, Haunt::Stores);
						}
						break;
					case 270:
					case 376:
					case 432:
					case 433:
						if (ground_floor) {
							haunt_objs.emplace_back(obj, Haunt::Door);
						}
						break;
					case 677:
					case 819:
					case 804:
					case 434:
					case 258:    // Sacks of wheat, barrels, crates, casks, kegs.
						if (bg && ground_floor) {
							haunt_objs.emplace_back(obj, Haunt::Stores);
						}
						break;
					case 689:
					case 690:
					case 691:
					case 692:
					case 745:    // Harpsichord, xylophone, lyre, lute, harp.
						haunt_objs.emplace_back(obj, Haunt::Music);
						break;
					default:
						break;
					}
				}
				if (table.is_fountain(obj->get_shapenum())) {
					int x;
					int y;
					gwin->get_shape_location(obj, x, y);
					const Gbuf_stamp            box = Object_stamp(obj, x, y);
					const std::array<float, 3>& w   = Water_of(obj->get_shape(), obj->get_shapenum(), obj->get_framenum());
					// The water surface is the top of the box (as the G-buffer
					// has it); screen spot + height = world position.
					const float z = float(box.zb);
					frame_out.fountains.push_back({x + w[0] + z, y + w[1] + z, z, w[2]});
				}
				const Hd_light* kind       = nullptr;
				const int       brightness = Light_brightness(obj, &kind);
				// Inside a dungeon only its own lights count, and outside
				// only those outside.
				if (brightness <= 0
					|| (has_dungeon && chunk->is_dungeon(obj->get_tx(), obj->get_ty()) != 0) != dungeon) {
					continue;
				}
				const Hd_light& k = kind ? *kind : Hd_object_table::default_light();
				if (table.material(obj->get_shapenum(), obj->get_framenum()) == Gbuf::Lava) {
					const Tile_coord t = obj->get_tile();
					auto& pool = lava[{t.tx / 8, t.ty / 8}];
					if (pool.count++ == 0) {
						pool.light = Light_for(k, brightness);
						// A broad emitter below the viewer, not a row of flames.
						pool.light.shadow = false;
						pool.light.radius += 24.0f;
					}
					int x, y;
					gwin->get_shape_location(obj, x, y);
					const auto box = Object_stamp(obj, x, y);
					pool.light.x += 0.5f * (box.xa + box.xb);
					pool.light.y += 0.5f * (box.ya + box.yb);
					pool.light.z += box.zb + 3.0f;
					continue;
				}
				add(obj, brightness, k, k.height);
				const int shape = obj->get_shapenum();
				if (table.sways(shape)) {
					Sway_light(lights.back(), obj, frame_out);
				}
				if (shape != 526 && shape != 739 && shape != 825) {
					home_lights.push_back(lights.back());
				}
			}
		}
	}
	// Windows a chunk further out too, while the Avatar's inside: by day a
	// window's light reaches 20 tiles into its room (lighting.frag), so one
	// well off the screen still lights the far end of a long hall on it.
	if (!dungeon && gwin->is_main_actor_inside() && frame_out.on(Light_frame::Fx_indoor)) {
		for (int j = -1; j <= ncy; j++) {
			for (int i = -1; i <= ncx; i++) {
				if (i >= 0 && j >= 0 && i < ncx && j < ncy) {
					continue;    // (Gone through above.)
				}
				Map_chunk* chunk = gwin->map->get_chunk(
						(start_cx + i + c_num_chunks) % c_num_chunks, (start_cy + j + c_num_chunks) % c_num_chunks);
				Object_iterator next(chunk->get_objects());
				Game_object*    obj;
				while ((obj = next.get_next()) != nullptr) {
					if (table.is_daylight(obj->get_shapenum(), obj->get_framenum())) {
						daylight_objs.push_back(obj);
					}
				}
			}
		}
	}
	// At night, a window glows when a light is lit near it, inside, and
	// spills a little warm light outside.
	static const bool            debug_windows = SDL_getenv("EXULT_DEBUG_WINDOWS") != nullptr;
	std::set<const Game_object*> now_lit;
	if (frame_out.hour >= frame_out.sunset() - 2.5f || frame_out.hour < frame_out.sunrise() + 1.0f) {
		for (const Game_object* win : windows) {
			int x;
			int y;
			gwin->get_shape_location(win, x, y);
			const Gbuf_stamp box = Object_stamp(win, x, y);
			const float      cx  = (box.xa + box.xb) * 0.5f;
			const float      cy  = (box.ya + box.yb) * 0.5f;
			bool             lit = std::any_of(home_lights.begin(), home_lights.end(), [&](const Point_light& l) {
                return std::hypot(l.x - cx, l.y - cy) < 56.0f && std::abs(l.z - (box.za + box.zb) * 0.5f) < 24.0f;
            });
			// On cold evenings and mornings most homes have their lamps
			// lit (the same windows each night; dark after bedtime), and
			// one with a fire going (its chimney smoking) always.
			if (!lit && heating > 0.3f && frame_out.hour >= 6.0f && frame_out.hour < 22.5f) {
				const Tile_coord wt = win->get_tile();
				const uint32     h  = (uint32(wt.tx) * 73856093u) ^ (uint32(wt.ty) * 19349663u) ^ (uint32(wt.tz) * 83492791u);
				lit = float(h % 1000) / 1000.0f < 0.8f * heating
					  || std::any_of(smokes.begin(), smokes.end(), [&](const auto& e) {
							 return std::hypot(e.second.x - cx, e.second.y - cy) < 80.0f;
						 });
			}
			if (!lit) {
				continue;
			}
			now_lit.insert(win);
			// Out on the side that's open to the sky (the street): not in the
			// room, where the walls and roof kept it in while the window was
			// on the screen, and off the screen (where what's solid is only
			// roughly known) it lit the roof.  If that can't be told, out
			// from the face we see: south for east-west walls, east for
			// north-south ones.  (Walls count as roof in the game's test, so
			// look a few tiles out from the wall on each side.)
			const bool  faces_south = box.yb - box.ya <= box.xb - box.xa;
			const float storey      = float(box.za - (box.za - Terrain::get().under_object(win)) % 20);    // (Over the land.)
			bool        open[2]     = {false, false};    // North (west), south (east).
			for (int k = 0; k < 2; k++) {
				const float side = k == 0 ? -1.0f : 1.0f;
				for (const float dist : {14.0f, 22.0f}) {
					open[k] = open[k]
							  || !Roofed(faces_south ? cx : cx + side * dist, faces_south ? cy + side * dist : cy, storey);
				}
			}
			const bool  back = open[0] && !open[1];    // Out to the north (west).
			Point_light l{};
			l.x       = faces_south ? cx : back ? box.xa - 5.0f : box.xb + 5.0f;
			l.y       = faces_south ? (back ? box.ya - 5.0f : box.yb + 5.0f) : cy;
			if (debug_windows) {
				const Tile_coord t = win->get_tile();
				std::cout << "[windows] glow of " << t.tx << " " << t.ty << (faces_south ? " (east-west wall)" : " (north-south wall)")
						  << " open " << (faces_south ? "north " : "west ") << open[0] << (faces_south ? " south " : " east ")
						  << open[1] << ": out to the " << (back ? (faces_south ? "north" : "west") : (faces_south ? "south" : "east"))
						  << std::endl;
			}
			l.z       = box.za + 0.5f * (box.zb - box.za);
			l.radius  = 52.0f + 14.0f * heating;    // (Warmer and further on cold nights.)
			l.r       = 1.0f * 1.3f * (1.0f + 0.35f * heating);
			l.g       = 0.6f * 1.3f * (1.0f + 0.3f * heating);
			l.b       = 0.28f * 1.3f;
			l.flicker = 0.15f;
			l.half_x  = 0.5f * (box.xb - box.xa) + 1.0f;
			l.half_y  = 0.5f * (box.yb - box.ya) + 1.0f;
			l.z_min   = box.za - 1.0f;
			l.z_max   = box.zb + 2.0f;
			l.shadow  = false;    // (The roof over the wall hid it, on the screen.)
			lights.push_back(l);
		}
	}
	frame_out.lit_windows = int(now_lit.size()) * 1000 + int(windows.size());
	if (debug_windows && now_lit != lit_windows) {
		for (const Game_object* win : windows) {
			const Tile_coord t = win->get_tile();
			std::cout << "[windows] " << win->get_shapenum() << ":" << win->get_framenum() << " at " << t.tx << " " << t.ty << " "
					  << t.tz << (now_lit.count(win) ? " lit" : "") << std::endl;
		}
	}
	if (now_lit != lit_windows) {    // Their glass needs repainting.
		lit_windows = std::move(now_lit);
		gwin->set_all_dirty();
	}

	// Doorways between a room and the open air (open doors, archways), while
	// the Avatar's inside: a walkable tile with walls on both sides, roof on
	// one side and open sky on the other.  Light from outside spills in
	// through them (lighting.frag), and by day the sun may shine in.
	// (The doorways, in world tiles, are found again when the view's moved a
	// few tiles or the Avatar's floor changes, and twice a second for doors
	// opening.)
	struct Doorway {
		float tx, ty;    // Middle, in tiles.
		int   ix, iy;
		int   count;
	};
	static std::vector<Doorway> doorways;
	static int                  door_key[3] = {-1, -1, -1};
	static Uint64               door_time   = 0;
	frame_out.openings.clear();
	frame_out.sun_windows.clear();
	const bool inside_now = !dungeon && gwin->is_main_actor_inside() && frame_out.on(Light_frame::Fx_indoor);
	const int  lift_now   = av->get_lift();
	if (inside_now
		&& (std::abs(door_key[0] - gwin->get_scrolltx()) >= 3 || std::abs(door_key[1] - gwin->get_scrollty()) >= 3
			|| door_key[2] != lift_now || SDL_GetTicks() > door_time + 500)) {
		door_key[0] = gwin->get_scrolltx();
		door_key[1] = gwin->get_scrollty();
		door_key[2] = lift_now;
		door_time   = SDL_GetTicks();
		doorways.clear();
		const int lift = lift_now;
		const int tx0  = gwin->get_scrolltx() - 4;
		const int ty0  = gwin->get_scrollty() - 4;
		const int tw   = gwin->get_width() / c_tilesize + 8;
		const int th   = gwin->get_height() / c_tilesize + 8;
		// What each tile round about is (computed once): walkable, roofed.
		const int         gw = tw + 8;
		const int         gh = th + 8;
		std::vector<signed char> grid(size_t(gw * gh), -1);
		auto              info = [&](int tx, int ty) -> int {
            const int i = tx - (tx0 - 4);
            const int j = ty - (ty0 - 4);
            if (i < 0 || j < 0 || i >= gw || j >= gh) {
                return 0;
            }
            signed char& v = grid[size_t(j * gw + i)];
            if (v < 0) {
                Map_chunk* c = gwin->get_map()->get_chunk(
                        ((tx + c_num_tiles) % c_num_tiles) / c_tiles_per_chunk,
                        ((ty + c_num_tiles) % c_num_tiles) / c_tiles_per_chunk);
                const int ctx = (tx + c_num_tiles) % c_tiles_per_chunk;
                const int cty = (ty + c_num_tiles) % c_tiles_per_chunk;
                const int b   = c->get_lowest_blocked(lift, ctx, cty);
                v             = (signed char)(((b < 0 || b >= lift + 4) ? 1 : 0) | (c->is_roof(ctx, cty, lift) != 255 ? 2 : 0));
            }
            return v;
		};
		auto passable = [&](int tx, int ty) {
			return (info(tx, ty) & 1) != 0;
		};
		auto roofed = [&](int tx, int ty) {
			return (info(tx, ty) & 2) != 0;
		};
		struct Cand {
			int tx, ty, ix, iy;
		};
		std::vector<Cand> cands;
		for (int j = 0; j < th; j++) {
			for (int i = 0; i < tw; i++) {
				const int tx = tx0 + i;
				const int ty = ty0 + j;
				if (!passable(tx, ty)) {
					continue;
				}
				for (int axis = 0; axis < 2; axis++) {
					const int ax = axis == 0 ? 1 : 0;    // Along the way through.
					const int ay = axis == 0 ? 0 : 1;
					const int px = ay;                   // Along the wall.
					const int py = ax;
					auto flank   = [&](int s) {
                        return !passable(tx + s * px, ty + s * py) || !passable(tx + 2 * s * px, ty + 2 * s * py);
					};
					if (!flank(1) || !flank(-1) || !passable(tx + ax, ty + ay) || !passable(tx - ax, ty - ay)) {
						continue;
					}
					int pos = 0;
					int neg = 0;
					for (int k = 1; k <= 3; k++) {
						pos += roofed(tx + k * ax, ty + k * ay);
						neg += roofed(tx - k * ax, ty - k * ay);
					}
					if (pos >= 2 && neg <= 1) {
						cands.push_back({tx, ty, ax, ay});
					} else if (neg >= 2 && pos <= 1) {
						cands.push_back({tx, ty, -ax, -ay});
					}
				}
			}
		}
		// Neighbouring tiles of the same doorway make one, wider.
		std::vector<bool> used(cands.size(), false);
		for (size_t a = 0; a < cands.size() && doorways.size() < 16; a++) {
			if (used[a]) {
				continue;
			}
			used[a]     = true;
			float sx    = cands[a].tx;
			float sy    = cands[a].ty;
			int   count = 1;
			for (size_t b = a + 1; b < cands.size(); b++) {
				if (!used[b] && cands[b].ix == cands[a].ix && cands[b].iy == cands[a].iy
					&& std::abs(cands[b].tx - cands[a].tx) + std::abs(cands[b].ty - cands[a].ty) <= 2) {
					used[b] = true;
					sx += cands[b].tx;
					sy += cands[b].ty;
					count++;
				}
			}
			doorways.push_back({sx / count, sy / count, cands[a].ix, cands[a].iy, count});
		}
	}
	if (!inside_now) {
		doorways.clear();
		door_key[0] = -1;
	}
	for (const Doorway& d : doorways) {
		Opening o;
		// Screen-relative world units, like lights: the tile's middle, at
		// the floor.
		o.x          = (d.tx - gwin->get_scrolltx() + 0.5f) * c_tilesize - gwin->get_scrolltx_lo() + lift_now * 4.0f;
		o.y          = (d.ty - gwin->get_scrollty() + 0.5f) * c_tilesize - gwin->get_scrollty_lo() + lift_now * 4.0f;
		// (Over the land there, as the lighting has heights: terrain.h.)
		o.z          = lift_now * 4.0f + Terrain::get().at_px((d.tx + 0.5f) * c_tilesize, (d.ty + 0.5f) * c_tilesize);
		o.in_x       = float(d.ix);
		o.in_y       = float(d.iy);
		o.half_width = 0.5f * c_tilesize * d.count;
		o.height     = 14.0f;
		frame_out.openings.push_back(o);
	}
	// Windows, too, let the daylight in (whatever their state; shut ones, a
	// little): each lights the room round it.  (Which side's inside: roofed
	// at the floor's level.)
	if (inside_now) {
		// (The floor as the lighting has it, over the land; the game's own
		// roof test without.)
		const float floor_z = 4.0f * lift_now + float(Terrain::get().under_object(av));
		// Those near enough the screen for their light to reach onto it (by
		// day 20 tiles, from up to a storey over the floor: lighting.frag),
		// the nearest first, as only so many openings are passed on.  (When
		// only those just off the screen were, a hall's far end went dark
		// as the window at its other end scrolled away.)
		struct Near_window {
			float              off;    // How far off the screen.
			const Game_object* win;
			Gbuf_stamp         box;
		};
		std::vector<Near_window> near_windows;
		for (const Game_object* win : daylight_objs) {
			int x;
			int y;
			gwin->get_shape_location(win, x, y);
			const Gbuf_stamp box = Object_stamp(win, x, y);
			if (box.zb < floor_z || box.za > floor_z + 24) {
				continue;    // Another storey.
			}
			const float sx  = (box.xa + box.xb) * 0.5f - box.za;
			const float sy  = (box.ya + box.yb) * 0.5f - box.za;
			const float off = std::hypot(
					std::max({0.0f, -sx, sx - gwin->get_width()}), std::max({0.0f, -sy, sy - gwin->get_height()}));
			if (off <= 160.0f + 24.0f) {
				near_windows.push_back({off, win, box});
			}
		}
		std::stable_sort(near_windows.begin(), near_windows.end(), [](const Near_window& a, const Near_window& b) {
			return a.off < b.off;
		});
		for (const Near_window& cand : near_windows) {
			if (frame_out.openings.size() >= 32) {
				break;
			}
			const Game_object* win = cand.win;
			const Gbuf_stamp&  box = cand.box;
			const bool         ew  = box.xb - box.xa >= box.yb - box.ya;
			const float        cx  = (box.xa + box.xb) * 0.5f;
			const float        cy  = (box.ya + box.yb) * 0.5f;
			// (Looking for a roof from the sill up, for a high window: one
			// over ground raised outside, as a terrace up to its sill, would
			// have it as a roof over the floor, and the window between rooms.
			// The game's roof test looks from 4 lifts up.)
			const float sill    = std::max(floor_z, float(box.za) - 16.0f);
			int         in_side = 0;
			for (const int side : {-1, 1}) {
				const float px = ew ? cx : cx + side * 14.0f;
				const float py = ew ? cy + side * 14.0f : cy;
				if (Roofed(px, py, sill)) {
					in_side += side;
				}
			}
			if (in_side == 0) {
				continue;    // Roofed (or open) on both sides: between rooms.
			}
			Opening o;
			o.in_x       = ew ? 0.0f : float(in_side);
			o.in_y       = ew ? float(in_side) : 0.0f;
			o.x          = ew ? cx : (in_side > 0 ? float(box.xb) : float(box.xa));
			o.y          = ew ? (in_side > 0 ? float(box.yb) : float(box.ya)) : cy;
			o.z          = float(box.za);
			o.half_width = 0.5f * (ew ? box.xb - box.xa : box.yb - box.ya);
			o.height     = std::max(4.0f, float(box.zb - box.za));
			o.window     = true;
			o.let_in     = table.is_shut(win->get_shapenum()) ? 0.3f : 1.0f;
			// (Shutters beside a window, a window in two pieces: once, and
			// shut if any piece is.)
			bool same = false;
			for (Opening& p : frame_out.openings) {
				if (p.window && p.in_x == o.in_x && p.in_y == o.in_y && std::abs(p.x - o.x) < 10.0f
					&& std::abs(p.y - o.y) < 10.0f && std::abs(p.z - o.z) < 8.0f) {
					p.let_in = std::min(p.let_in, o.let_in);
					same     = true;
				}
			}
			if (!same) {
				frame_out.openings.push_back(o);
			}
		}
	}
	// Project each sunlit window into the room while inside. Keep the
	// three coloured pools for moonlight and the view from outside.
	struct Beam {
		float dir[3];
		float rgb[3];    // Through clear glass.
		bool  project = false;
	};

	Beam               beams[3];
	int                num_beams = 0;
	const Light_frame& lf        = Light_frame::get();
	const float        clouds    = (1.0f - 0.8f * lf.overcast) * (lf.rain > 0.05f ? 0.3f : 1.0f);
	{
		Beam&       b = beams[num_beams];
		float       elevation;
		// In the room the GPU already knows the sun colour and cloud cover.
		const float sunshine = lf.sun_direction(b.dir, elevation) * (inside_now ? 1.0f : clouds);
		const float k = 2.4f * sunshine * smoothstep_f(0.2f, 0.3f, sunshine) * smoothstep_f(6.0f, 8.0f, elevation);
		if (k > 0.0f) {
			b.rgb[0] = b.rgb[1] = b.rgb[2] = k;
			b.project = inside_now;
			num_beams++;
		}
	}
	const Light_frame::Key_lights keys = lf.key_lights();
	for (int i = 0; i < 2 && lf.on(Light_frame::Fx_moons) && keys.night > 0; i++) {
		Beam&       b = beams[num_beams];
		float       elevation;
		lf.moon_direction(i, b.dir, elevation);
		lf.moon_light(i, b.rgb);
		const float bright = 0.2126f * b.rgb[0] + 0.7152f * b.rgb[1] + 0.0722f * b.rgb[2];
		// (About half lit and more; Felucca, the smaller, only near full.)
		const float k = 4.0f * keys.night * clouds * smoothstep_f(0.04f, 0.08f, bright) * smoothstep_f(8.0f, 14.0f, elevation);
		if (k > 0.0f) {
			for (float& c : b.rgb) {
				c *= k;
			}
			num_beams++;
		}
	}
	for (int bi = 0; bi < num_beams; bi++) {
		const float* sun = beams[bi].dir;
		for (const Game_object* win : sunlit) {
			int x;
			int y;
			gwin->get_shape_location(win, x, y);
			const Gbuf_stamp     box   = Object_stamp(win, x, y);
			const Glass_colours& glass = Glass_of(win);
			const bool           ew    = box.xb - box.xa >= box.yb - box.ya;    // Wall runs east-west.
			const float          len   = ew ? float(box.xb - box.xa) : float(box.yb - box.ya);
			const float          wz    = box.za + 0.55f * (box.zb - box.za);    // Middle of the glass.
			// The floor: the one the Avatar stands on if that's below the
			// window (the room the Avatar is in), else the window's storey.
			// (Heights over the land there: terrain.h.  A storey's 5 lifts over
			// the land the building stands on.)
			const int   land_w  = Terrain::get().under_object(win);
			const int   av_z    = 4 * av->get_lift() + Terrain::get().under_object(av);
			const float floor_z = av_z <= box.za ? float(av_z) : float(box.za - (box.za - land_w) % 20);
			// Which side of the wall is outside (open sky over the floor's
			// level) and which inside (roofed)?  The sun must be outside.
			const float cx      = (box.xa + box.xb) * 0.5f;
			const float cy      = (box.ya + box.yb) * 0.5f;
			const bool  ew_wall = box.xb - box.xa >= box.yb - box.ya;
			// (Walls count as roof in the game's test, so look a few tiles
			// out from the wall on each side.)
			// (From the sill up, as for the daylight above.)
			const float sill  = std::max(floor_z, float(box.za) - 16.0f);
			float       out_x = 0;
			float       out_y = 0;
			for (const float side : {-1.0f, 1.0f}) {
				bool open = false;
				for (const float dist : {14.0f, 22.0f}) {
					const float px = ew_wall ? cx : cx + side * dist;
					const float py = ew_wall ? cy + side * dist : cy;
					open           = open || !Roofed(px, py, sill);
				}
				if (open) {
					(ew_wall ? out_y : out_x) += side;
				}
			}
			const float sun_h  = std::hypot(sun[0], sun[1]);
			const float facing = (out_x * sun[0] + out_y * sun[1]) / std::max(sun_h, 0.01f);
			if ((out_x == 0 && out_y == 0) || facing < 0.2f) {
				if (SDL_getenv("EXULT_DEBUG_SUNBEAMS")) {
					std::cout << "window " << win->get_shapenum() << " at " << win->get_tile().tx << "," << win->get_tile().ty
							  << "," << win->get_tile().tz << (ew_wall ? " ew" : " ns") << ": outside " << out_x << "," << out_y
							  << " sun " << sun[0] << "," << sun[1] << std::endl;
				}
				continue;
			}
			if (beams[bi].project) {
				// Intersect the actual panes in the shaders. This also frees
				// three point-light slots per window for lamps and fires.
				Sun_window pane{};
				pane.x          = cx - out_x * 0.5f * (box.xb - box.xa);
				pane.y          = cy - out_y * 0.5f * (box.yb - box.ya);
				pane.sill       = float(box.za);
				pane.half_width = 0.5f * len;
				pane.out_x      = out_x;
				pane.out_y      = out_y;
				pane.height     = std::max(4.0f, float(box.zb - box.za));
				pane.strength   = smoothstep_f(0.20f, 0.50f, facing) * smoothstep_f(6.0f, 14.0f, keys.elevation);
				// Cull the projected extent from the head of the window down
				// to the floor, including the dust between them.
				const float top  = float(box.zb);
				const float fall = std::max(0.0f, top - floor_z) / std::max(sun[2], 0.1f);
				const float pad  = pane.half_width + 6.0f;
				const float x1   = pane.x - sun[0] * fall;
				const float y1   = pane.y - sun[1] * fall;
				if (std::max(pane.x, x1) - floor_z < -pad || std::min(pane.x, x1) - top > gwin->get_width() + pad
					|| std::max(pane.y, y1) - floor_z < -pad || std::min(pane.y, y1) - top > gwin->get_height() + pad) {
					continue;
				}
				// A shutter can be a separate object on the same tile.
				for (const Opening& o : frame_out.openings) {
					if (o.window && o.let_in < 1.0f && o.in_x == -out_x && o.in_y == -out_y
						&& std::abs(o.x - pane.x) < 10 && std::abs(o.y - pane.y) < 10 && std::abs(o.z - pane.sill) < 8) {
						pane.strength = 0.0f;
						break;
					}
				}
				if (pane.strength > 0.0f) {
					std::memcpy(pane.glass, glass.panes, sizeof(pane.glass));
					frame_out.sun_windows.push_back(pane);
				}
				continue;
			}
			// The pools fall on the window's room's floor, found under the sill
			// just inside it (not the Avatar's: up on a dais they jumped as it
			// stepped on and off).  (Down through what stands there, to the
			// ground or the storey's floor.)
			const Tile_coord in_tile(
					gwin->screen_tile_x(int(std::floor(cx - out_x * 6.0f))),
					gwin->screen_tile_y(int(std::floor(cy - out_y * 6.0f))), std::max(0, (box.za - land_w) / 4));
			const float room_floor = Floor_under(in_tile);
			const float pool_z     = room_floor <= box.za ? room_floor : floor_z;
			const float drop       = (wz - pool_z) / std::max(sun[2], 0.2f);
			for (int p = 0; p < 3; p++) {
				// Screen parts run left to right or top to bottom, which is
				// west to east or north to south.
				const float t  = (p + 0.5f) / 3.0f;
				const float wx = ew ? box.xa + t * len : (box.xa + box.xb) * 0.5f;
				const float wy = ew ? (box.ya + box.yb) * 0.5f : box.ya + t * len;
				Point_light l{};
				l.x       = wx - sun[0] * drop;
				l.y       = wy - sun[1] * drop;
				l.z       = pool_z + 9.0f;
				// (Only for windows in view: a pool off the screen is in a room
				// we can't see, and with no shadow, its light would come
				// through the walls of the rooms beside it.)
				const float psx = l.x - l.z;
				const float psy = l.y - l.z;
				if (psx < -4.0f || psy < -4.0f || psx > gwin->get_width() + 4.0f || psy > gwin->get_height() + 4.0f) {
					continue;
				}
				if (!Roofed(l.x, l.y, pool_z)) {
					if (SDL_getenv("EXULT_DEBUG_SUNBEAMS")) {
						std::cout << "window " << win->get_shapenum() << " at " << win->get_tx() << "," << win->get_ty()
								  << ": pool not under a roof" << std::endl;
					}
					continue;
				}
				l.radius  = len / 3.0f + 12.0f;
				// Coloured, with a little white so even dark glass shows.
				l.r       = (0.8f * glass.rgb[p][0] + 0.2f) * beams[bi].rgb[0];
				l.g       = (0.8f * glass.rgb[p][1] + 0.2f) * beams[bi].rgb[1];
				l.b       = (0.8f * glass.rgb[p][2] + 0.2f) * beams[bi].rgb[2];
				l.flicker = 0;
				l.half_x  = 3;
				l.half_y  = 3;
				l.z_min   = l.z - 3;
				l.z_max   = l.z + 3;
				l.shadow  = false;
				if (SDL_getenv("EXULT_DEBUG_SUNBEAMS")) {
					std::cout << "window " << win->get_shapenum() << " at " << win->get_tx() << "," << win->get_ty() << ": pool "
							  << p << " at screen " << psx << "," << psy << " from light " << bi << " colour " << l.r << ","
							  << l.g << "," << l.b << std::endl;
				}
				lights.push_back(l);
			}
		}
	}

	// Magical things: a little coloured light (more for moongates and
	// fields), and motes drifting up from enchanted items and moongates.
	for (const Game_object* obj : magic_objs) {
		const Hd_magic* m = table.magic(obj->get_shapenum());
		int             x;
		int             y;
		gwin->get_shape_location(obj, x, y);
		const Gbuf_stamp box = Object_stamp(obj, x, y);
		Hd_light         kind;
		if (m->own) {
			const Sprite_glow& own = Glow_of(ShapeID(obj->get_shapenum(), obj->get_framenum()));
			kind.r                 = own.pixels > 0 ? own.r : 0.6f;
			kind.g                 = own.pixels > 0 ? own.g : 0.7f;
			kind.b                 = own.pixels > 0 ? own.b : 1.0f;
		} else {
			kind.r = std::pow(m->r, 2.2f);
			kind.g = std::pow(m->g, 2.2f);
			kind.b = std::pow(m->b, 2.2f);
		}
		kind.flicker = m->style == Hd_magic::Energy ? 0.6f : 0.05f;
		const bool  item     = m->style == Hd_magic::Aura;
		const bool  portal   = m->style == Hd_magic::Portal || m->style == Hd_magic::Rift;
		const int   strength = item ? std::max(m->strength, 1) : m->strength + 1;
		const bool  hint     = item && m->strength == 0;    // (Reagents: a shop's shelves are full of them.)
		Point_light l        = Light_for(kind, strength);
		const float dim      = hint ? 0.12f : item ? 0.45f : portal ? 0.8f : 0.12f;
		l.r *= dim;
		l.g *= dim;
		l.b *= dim;
		l.x      = (box.xa + box.xb) * 0.5f;
		l.y      = (box.ya + box.yb) * 0.5f;
		l.z      = box.za + 0.5f * (box.zb - box.za) + 1.0f;
		l.half_x = 0.5f * (box.xb - box.xa) + 1.0f;
		l.half_y = 0.5f * (box.yb - box.ya) + 1.0f;
		l.z_min  = box.za - 1.0f;
		l.z_max  = box.zb + 2.0f;
		l.shadow = !hint;    // (Leaving the shadows to the lamps.)
		// The ordinary light pass already emitted the configured light
		// for a gate or energy field. Don't spend another shadow slot
		// on an identical box or let the current sprite frame retint it.
		const Hd_light* configured = nullptr;
		if (Light_brightness(obj, &configured) <= 0) {
			lights.push_back(l);
		}
		if (m->style == Hd_magic::Sleep) {
			// Its sprite consists of sparse points with empty space
			// between them. Hang the haze in that space, above the floor.
			const float spread = 0.5f * std::max(box.xb - box.xa, box.yb - box.ya);
			frame_out.motes.push_back({l.x, l.y, l.z, spread, kind.r, kind.g, kind.b, Magic_motes::Sleep});
		} else if (item) {
			frame_out.motes.push_back({l.x, l.y, float(box.zb), hint ? 1.0f : 3.0f, kind.r, kind.g, kind.b,
									   hint ? Magic_motes::Reagent : Magic_motes::Item});
		} else if (m->style == Hd_magic::Portal) {
			// Project the middle of the vertical plane. The shader undoes
			// the perspective shear along the long axis of its footprint.
			const bool along_x = box.xb - box.xa >= box.yb - box.ya;
			const float spread = 0.5f * std::max(box.xb - box.xa, box.yb - box.ya);
			const Hd_light& tint = configured && configured->r >= 0 ? *configured : kind;
			frame_out.motes.push_back({l.x, l.y, 0.5f * (box.za + box.zb), spread, tint.r, tint.g, tint.b,
									   along_x ? Magic_motes::Gate_x : Magic_motes::Gate_y});
		}
	}

	frame_out.trees = tree_count;
	// Deep woods: dozens of trees round about (a town has a handful).
	frame_out.woods += (smoothstep_f(35.0f, 70.0f, float(tree_count)) - frame_out.woods) * 0.04f;
	std::sort(leaf_trees.begin(), leaf_trees.end(), [](const auto& a, const auto& b) {
		return a.first < b.first;
	});
	for (size_t i = 0; i < leaf_trees.size() && i < 24 && frame_out.on(Light_frame::Fx_wind); i++) {
		frame_out.leaves.push_back(leaf_trees[i].second);
	}
	// Smoke: nearest the middle first, one source per house.
	std::sort(smokes.begin(), smokes.end(), [](const auto& a, const auto& b) {
		return a.first < b.first;
	});
	for (const auto& [d, s] : smokes) {
		bool near = false;
		for (const Smoke_source& o : frame_out.smokes) {
			near = near || (std::abs(o.x - s.x) < 20 && std::abs(o.y - s.y) < 20);
		}
		if (!near && frame_out.smokes.size() < 16 && frame_out.on(Light_frame::Fx_smoke)) {
			frame_out.smokes.push_back(s);
		}
	}

	// A will-o'-the-wisp now and then in the woods: it fades in among the
	// trees, drifts and bobs for a while, lighting the leaves round it,
	// then fades away.  More often at night.
	struct Wisp_state {
		bool   alive = false;
		float  x = 0, y = 0, ground = 0;    // World pixels (not screen-relative).
		float  seed = 0;
		Uint64 born = 0, next = 0;
		float  life = 0;
	};
	static Wisp_state ws;
	static uint32     rng      = 0x9e3779b9u;
	auto              random01 = [&]() {
		rng ^= rng << 13;
		rng ^= rng >> 17;
		rng ^= rng << 5;
		return (rng & 0xffffff) / float(0x1000000);
	};
	const Uint64 now     = SDL_GetTicks();
	const float  world_x = float(gwin->get_scrolltx() * c_tilesize + gwin->get_scrolltx_lo());
	const float  world_y = float(gwin->get_scrollty() * c_tilesize + gwin->get_scrollty_lo());
	const bool   night   = frame_out.hour < frame_out.sunrise() + 1.5f || frame_out.hour > frame_out.sunset() - 2.0f;
	if (!frame_out.on(Light_frame::Fx_wildlife)) {
		ws.alive = false;
	}
	if (!ws.alive && now >= ws.next && forest.size() >= 10 && !dungeon && frame_out.on(Light_frame::Fx_wildlife)) {
		const auto& t = forest[size_t(random01() * forest.size()) % forest.size()];
		const float a = random01() * 6.2832f;
		ws            = {true, t[0] + std::cos(a) * 12 + world_x, t[1] + std::sin(a) * 12 + world_y, t[2], random01(), now, 0,
						 9.0f + 5.0f * random01()};
	}
	if (ws.alive) {
		const float t = (now - ws.born) / 1000.0f;
		if (t > ws.life) {
			ws.alive = false;
			ws.next  = now + Uint64(1000 * (night ? 6 + 10 * random01() : 25 + 30 * random01()));
		} else {
			const float s     = ws.seed * 40;
			const float alpha = std::min(t / 1.5f, 1.0f) * std::min((ws.life - t) / 2.5f, 1.0f)
								* (0.85f + 0.15f * std::sin(t * 7.0f + s));
			Wisp w;
			w.x     = ws.x - world_x + std::sin(t * 0.45f + s) * 10 + t * 1.2f;
			w.y     = ws.y - world_y + std::cos(t * 0.33f + s) * 8;
			// It rises out of the ground as it appears, and drifts up a little
			// as it goes.
			const float rise = 1.0f - std::exp(-t / 1.2f);
			w.z = ws.ground + 2.0f + 9.0f * rise + 2.5f * std::sin(t * 0.9f + s) * rise + 1.0f * std::sin(t * 2.3f)
				  + std::max(0.0f, t - (ws.life - 2.5f)) * 2.0f;
			w.alpha = std::max(alpha, 0.0f);
			frame_out.wisps.push_back(w);
			Hd_light kind;
			kind.r          = 0.35f;
			kind.g          = 0.85f;
			kind.b          = 0.7f;
			kind.flicker    = 0.1f;
			Point_light l   = Light_for(kind, 4);
			const float dim = w.alpha * (night ? 1.0f : 0.5f);
			l.r *= dim;
			l.g *= dim;
			l.b *= dim;
			l.x      = w.x;
			l.y      = w.y;
			l.z      = w.z;
			l.half_x = 0;
			l.half_y = 0;
			l.z_min  = w.z;
			l.z_max  = w.z;
			lights.push_back(l);
			frame_out.motes.push_back({w.x, w.y, w.z - 2.0f, 4.0f, 0.3f * w.alpha, 0.8f * w.alpha, 0.65f * w.alpha});
		}
	}

	// People: how they're moving and what they're standing in (for wading,
	// dust and footprints).
	{
		const Uint64 now_ms = SDL_GetTicks();
		const float  wx     = view_world_x();
		const float  wy     = view_world_y();
		// The snow's footprints: round the view, filling in; gone when the
		// snow thaws.
		if ((frame_out.snow_cover > 0.3f || Frozen_ground(gwin) > 0.02f) && !dungeon && frame_out.on(Light_frame::Fx_footsteps)) {
			snow_prints.follow(frame_out.print_map, int(wx), int(wy), gwin->get_width(), gwin->get_height());
			snow_prints.fade(frame_out.print_map, now_ms);
		} else if (!frame_out.print_map.empty()) {
			frame_out.print_map.clear();
			snow_prints.placed = false;
		}
		std::sort(enchanted.begin(), enchanted.end());
		enchanted.erase(std::unique(enchanted.begin(), enchanted.end()), enchanted.end());
		// (Everyone is listed, for their shadows; with the footsteps effects off,
		// as standing still on dry ground, so there is no wading or dust.)
		const bool steps = frame_out.on(Light_frame::Fx_footsteps);
		for (Actor* act : enchanted) {
			// (Not a swarm of insects: a cloud of specks cast a figure's
			// shadow, as tall as the sprite is drawn.)
			if (act->get_flag(Obj_flags::invisible) || act->is_dead() || table.is_swarm(act->get_shapenum())) {
				continue;
			}
			int x;
			int y;
			gwin->get_shape_location(act, x, y);
			const Gbuf_stamp box = Object_stamp(act, x, y);
			Walker           w;
			w.x      = (box.xa + box.xb) * 0.5f;
			w.y      = (box.ya + box.yb) * 0.5f;
			w.z      = float(box.za);
			w.radius = std::max(2.5f, 0.3f * std::max(box.xb - box.xa, box.yb - box.ya));
			// How tall they are drawn (for their shadows): the sprite above the feet.
			const Shape_frame* fr = act->get_shape();
			w.height = fr ? float(std::max(fr->get_yabove() - 3, 0)) : float(box.zb - box.za);
			// What they're standing in.
			w.ground          = Walker::Dry;
			bool snow_ground = false;    // (Snow in the ground's own art.)
			bool paving = false;
			if (steps && act->get_lift() == 0) {
				const Tile_coord t     = act->get_tile();
				Map_chunk*       chunk = gwin->get_map()->get_chunk(t.tx / c_tiles_per_chunk, t.ty / c_tiles_per_chunk);
				const ShapeID    flat  = chunk->get_flat(t.tx % c_tiles_per_chunk, t.ty % c_tiles_per_chunk);
				if (!flat.is_invalid()) {
					const Gbuf::Material m = table.material(flat.get_shapenum(), flat.get_framenum());
					w.ground = m == Gbuf::Swamp ? Walker::Swamp
							   : (m == Gbuf::Water || flat.get_info().is_water()) ? Walker::Water
							   : m == Gbuf::Sand || m == Gbuf::Track ? Walker::Dusty
												 : Walker::Dry;
					snow_ground = m == Gbuf::Snow;
					paving = m == Gbuf::Solid || m == Gbuf::Polished;
				}
			}
			// How they're moving, smoothed (they step from tile to tile).
			Walk_track& tr   = walk_tracks[act];
			const float ax   = w.x + wx;
			const float ay   = w.y + wy;
			// A teleport or a map wrap is not a stride at the destination.
			if (tr.seen == 0 || now_ms - tr.seen > 500 || std::abs(ax - tr.x) > 3 * c_tilesize
				|| std::abs(ay - tr.y) > 3 * c_tilesize) {
				tr = {ax, ay, 0, 0, ax, ay, 1, now_ms};
			}
			const float dt = std::max((now_ms - tr.seen) / 1000.0f, 0.001f);
			if (now_ms > tr.seen) {
				const float k = std::min(dt * 6.0f, 1.0f);
				tr.vx += (std::clamp((ax - tr.x) / dt, -60.0f, 60.0f) - tr.vx) * k;
				tr.vy += (std::clamp((ay - tr.y) / dt, -60.0f, 60.0f) - tr.vy) * k;
			}
			tr.x    = ax;
			tr.y    = ay;
			tr.seen = now_ms;
			w.vx    = steps ? tr.vx : 0;
			w.vy    = steps ? tr.vy : 0;
			frame_out.walkers.push_back(w);
			// Their breath in the cold, outdoors (not the undead and such):
			// a puff every few seconds, quicker running, not quite even.
			const Monster_info* minf = act->get_info().get_monster_info();
			if (steps && chill > 0 && !dungeon && !(minf && minf->cant_bleed())) {
				const uint32 h = Hash32(uint32(now_ms) ^ uint32(reinterpret_cast<uintptr_t>(act) >> 4));
				if (tr.next_breath == 0) {    // (Just come into view: not all at once.)
					tr.next_breath = now_ms + h % 3000;
				} else if (now_ms >= tr.next_breath) {
					const float sp     = std::hypot(tr.vx, tr.vy);
					const float period = sp < 5 ? 3.2f : std::max(1.3f, 2.6f - sp * 0.02f);
					tr.next_breath     = now_ms + Uint64(1000 * period * (0.85f + 0.3f * float(h % 1000) / 1000.0f));
					if (!Roofed(w.x, w.y, float(box.za))) {
						static const float dirs[8][2]
								= {{0, -1}, {0.7f, -0.7f}, {1, 0}, {0.7f, 0.7f}, {0, 1}, {-0.7f, 0.7f}, {-1, 0}, {-0.7f, -0.7f}};
						const int   dir = act->get_dir_facing() & 7;
						Breath_puff p;
						p.dx     = dirs[dir][0];
						p.dy     = dirs[dir][1];
						p.x      = ax + p.dx * w.radius * 0.6f;
						p.y      = ay + p.dy * w.radius * 0.6f;
						p.z      = box.za + 0.82f * (box.zb - box.za);
						p.amount = chill * (sp > 45 ? 1.15f : 1.0f);
						p.seed   = float(h % 997);
						p.born   = now_ms;
						breath_puffs.push_back(p);
					}
				}
			}
			// Footsteps in sand and dirt, a stride apart (they kick up dust),
			// and in snow, a pace apart (they leave prints).
			const bool snowy = steps && (frame_out.snow_cover > 0.3f || snow_ground) && !dungeon && act->get_lift() == 0
							   && (w.ground == Walker::Dry || w.ground == Walker::Dusty);
			// Only send steps on paving while puddles can form. The shader
			// checks the hollow under the foot and masks the wave to water.
			const bool wet_street = paving && w.ground == Walker::Dry && !dungeon && frame_out.wetness > 0.4f
									&& frame_out.on(Light_frame::Fx_wet);
			const bool leave_step = w.ground == Walker::Dusty || snowy || wet_street;
			const float dx   = ax - tr.print_x;
			const float dy   = ay - tr.print_y;
			const float pace = snowy ? 9.0f : 6.5f;
			if (leave_step && dx * dx + dy * dy > pace * pace) {
				const float sp = std::sqrt(tr.vx * tr.vx + tr.vy * tr.vy);
				const float a  = sp > 1 ? std::atan2(tr.vy, tr.vx) : std::atan2(dy, dx);
				if (snowy) {
					Snow_prints::press(frame_out.print_map, ax, ay, a, tr.side);
				} else if (!wet_street || !Roofed(w.x, w.y, w.z)) {
					print_records.push_back({ax, ay, a, tr.side, now_ms, wet_street});
				}
				tr.side    = -tr.side;
				tr.print_x = ax;
				tr.print_y = ay;
				if (print_records.size() > 400) {
					print_records.pop_front();
				}
			} else if (!leave_step) {
				tr.print_x = ax;
				tr.print_y = ay;
			}
		}
		// Breath: the puffs still in the air, those nearest the middle.
		while (!breath_puffs.empty() && now_ms - breath_puffs.front().born > breath_life_ms) {
			breath_puffs.pop_front();
		}
		for (const Breath_puff& p : breath_puffs) {
			Breath b;
			b.x      = p.x - wx;
			b.y      = p.y - wy;
			b.z      = p.z;
			b.seed   = p.seed;
			b.dx     = p.dx;
			b.dy     = p.dy;
			b.age    = float(now_ms - p.born) / 1000.0f;
			b.amount = p.amount;
			breaths.push_back({(b.x - b.z - mid_x) * (b.x - b.z - mid_x) + (b.y - b.z - mid_y) * (b.y - b.z - mid_y), b});
		}
		std::sort(breaths.begin(), breaths.end(), [](const auto& a, const auto& b) {
			return a.first < b.first;
		});
		for (const auto& [d, b] : breaths) {
			if (frame_out.breaths.size() < 24) {
				frame_out.breaths.push_back(b);
			}
		}
		// A flying carpet aloft: its shadow, soft by how high it flies
		// (trace.glsl), and motes of magic drifting up round its edges, what
		// holds it up.  (Where they show: under its north and west edges
		// they're behind it.)
		if (const Barge_object* b = gwin->get_flying_carpet()) {
			int hx;
			int hy;
			gwin->get_shape_location(b, hx, hy);
			hy += gwin->get_hover_bob();    // (Its shadow stays put as it bobs.)
			Gbuf_stamp box = Gbuf_stamp::object_box(hx, hy, b->get_lift(), b->get_xtiles(), b->get_ytiles(), 1, 0);
			box.raise(Terrain::get().under_object(b));    // Same height as the cloth and its riders.
			Carpet c;
			c.x      = (box.xa + box.xb) * 0.5f;
			c.y      = (box.ya + box.yb) * 0.5f;
			c.z      = float(box.za);
			c.half_x = (box.xb - box.xa) * 0.5f;
			c.half_y = (box.yb - box.ya) * 0.5f;
			c.thick  = float(box.zb - box.za);
			frame_out.carpets.push_back(c);
			const float z = c.z - 14.0f;    // (They rise 16 units.)
			for (const auto& [mx, my] : std::initializer_list<std::pair<float, float>>{
						 {box.xa + 8.0f, box.yb - 4.0f},
						 {c.x, box.yb - 4.0f},
						 {box.xb - 4.0f, box.yb - 4.0f},
						 {box.xb - 4.0f, c.y},
						 {box.xb - 4.0f, box.ya + 8.0f}}) {
				frame_out.motes.push_back({mx, my, z, 10.0f, 0.9f, 0.68f, 0.32f});
			}
		}
		// Ships under way (barges on water): their wake.
		for (const Barge_object* b : ships) {
			const Tile_coord t    = b->get_tile();    // (Its south-east corner.)
			const bool       side = b->get_dir() & 1;    // Lying east-west.
			// (Its tiles are those it covers as it lies now: they're swapped as
			// it turns.)
			const int w      = b->get_xtiles();
			const int h      = b->get_ytiles();
			const int beam_t = side ? h : w;    // Across the hull...
			const int len_t  = side ? w : h;    // ...and along it.
			const int facing = b->get_dir() & 3;    // 0 N, 1 E, 2 S, 3 W.
			const float axis_x = facing == 1 ? 1.0f : facing == 3 ? -1.0f : 0.0f;
			const float axis_y = facing == 0 ? -1.0f : facing == 2 ? 1.0f : 0.0f;
			Map_chunk*       c = gwin->get_map()->get_chunk(
                    ((t.tx - w / 2 + c_num_tiles) % c_num_tiles) / c_tiles_per_chunk,
                    ((t.ty - h / 2 + c_num_tiles) % c_num_tiles) / c_tiles_per_chunk);
			const ShapeID mid = c->get_flat((t.tx - w / 2 + c_num_tiles) % c_tiles_per_chunk, (t.ty - h / 2 + c_num_tiles) % c_tiles_per_chunk);
			static const bool debug_ships = SDL_getenv("EXULT_DEBUG_SHIPS") != nullptr;
			if (debug_ships) {
				std::cout << "[ships] barge at " << t.tx << "," << t.ty << " " << w << "x" << h << " mid flat "
						  << mid.get_shapenum() << ":" << mid.get_framenum() << " water "
						  << (!mid.is_invalid() && mid.get_info().is_water()) << " moving " << b->is_moving() << std::endl;
			}
			if (mid.is_invalid() || !mid.get_info().is_water()) {
				continue;    // A cart, or a ship on land.
			}
			if (b->get_lift() > 0) {
				continue;    // A flying carpet over the water: it doesn't touch it.
			}
			// Its middle, in screen-relative world units (like lights).
			const float mx = (t.tx + 1 - w * 0.5f) * c_tilesize - gwin->get_scrolltx() * c_tilesize - gwin->get_scrolltx_lo()
							 + t.tz * 4.0f;
			const float my = (t.ty + 1 - h * 0.5f) * c_tilesize - gwin->get_scrollty() * c_tilesize - gwin->get_scrollty_lo()
							 + t.tz * 4.0f;
			Walk_track& tr = walk_tracks[b];
			const float ax = mx + wx;
			const float ay = my + wy;
			if (tr.seen == 0 || now_ms - tr.seen > 1500) {
				tr = {ax, ay, 0, 0, ax, ay, 1, now_ms};
			}
			const float dt = std::max((now_ms - tr.seen) / 1000.0f, 0.001f);
			if (now_ms > tr.seen) {
				const float k = std::min(dt * 2.5f, 1.0f);    // (It moves in jumps.)
				tr.vx += (std::clamp((ax - tr.x) / dt, -80.0f, 80.0f) - tr.vx) * k;
				tr.vy += (std::clamp((ay - tr.y) / dt, -80.0f, 80.0f) - tr.vy) * k;
			}
			tr.x    = ax;
			tr.y    = ay;
			tr.seen = now_ms;
			const float speed = std::sqrt(tr.vx * tr.vx + tr.vy * tr.vy);
			static const bool no_wakes = SDL_getenv("EXULT_NO_WAKES") != nullptr;    // (For comparing.)
			// Its wake's path (wake.frag): where it's gliding to now, with
			// its speed from its last step; a point every 100 ms.
			if (t.tz == 0 && !no_wakes) {
				Wake_track& wk = wake_tracks[b];
				if (wk.seen == 0 || now_ms - wk.seen > 1500) {
					wk         = Wake_track{};
					wk.ax      = wk.px = ax;
					wk.ay      = wk.py = ay;
					wk.stepped = now_ms;
				}
				if (ax != wk.ax || ay != wk.ay) {    // It stepped on.
					wk.px       = wk.ax;
					wk.py       = wk.ay;
					wk.ax       = ax;
					wk.ay       = ay;
					wk.interval = std::clamp((now_ms - wk.stepped) / 1000.0f, 0.06f, 0.25f);
					wk.stepped  = now_ms;
					wk.vx       = (wk.ax - wk.px) / wk.interval;
					wk.vy       = (wk.ay - wk.py) / wk.interval;
				} else if (now_ms - wk.stepped > Uint64(wk.interval * 1800.0f)) {
					// No step for a while: it's stopped, and its wave eases off.
					const float ease = std::exp(-std::max((now_ms - wk.seen) / 1000.0f, 0.0f) / 0.4f);
					wk.vx *= ease;
					wk.vy *= ease;
				}
				const float wdt = std::max((now_ms - wk.seen) / 1000.0f, 0.0f);
				wk.smooth_speed += (std::hypot(wk.vx, wk.vy) - wk.smooth_speed) * std::min(wdt / 0.4f, 1.0f);
				const float glide = std::min((now_ms - wk.stepped) / 1000.0f / wk.interval, 1.0f);
				wk.mx   = wk.px + (wk.ax - wk.px) * glide;
				wk.my   = wk.py + (wk.ay - wk.py) * glide;
				wk.seen = now_ms;
				if (std::hypot(wk.vx, wk.vy) >= 4.0f) {
					wk.half_length    = 0.5f * c_tilesize * len_t;
					// The waves come from the bow: the end of the hull leading the
					// way (from the middle when it's crabbing sideways).
					const float on    = (wk.vx * axis_x + wk.vy * axis_y) / std::hypot(wk.vx, wk.vy);
					const float lead  = on > 0.5f ? 1.0f : on < -0.5f ? -1.0f : 0.0f;
					wk.bx             = axis_x * lead * wk.half_length * 0.7f;
					wk.by             = axis_y * lead * wk.half_length * 0.7f;
					wk.live           = now_ms;    // (Its path is carried on to here every frame: wake.frag.)
					if (now_ms - wk.emitted >= 100) {
						wk.emitted = now_ms;
						const float ws = wk.smooth_speed / std::max(std::hypot(wk.vx, wk.vy), 0.001f);
						wake_records.push_back({wk.mx + wk.bx, wk.my + wk.by, wk.vx * ws, wk.vy * ws, wk.half_length, now_ms});
						if (debug_ships) {
							std::cout << "[wake] point " << wake_records.size() << " at " << wk.mx << "," << wk.my << " moving " << wk.vx << ","
									  << wk.vy << " (ship at " << ax << "," << ay << ")" << std::endl;
						}
					}
				}
			}
			if (speed < 2.0f || no_wakes) {
				continue;
			}
			Walker      s;
			s.x      = mx;
			s.y      = my;
			s.z      = float(t.tz * 4);
			s.vx     = tr.vx;
			s.vy     = tr.vy;
			s.radius = 0.5f * c_tilesize * beam_t;                           // Half its beam...
			s.length = 0.5f * c_tilesize * len_t + 1000.0f * float(facing);    // ...and length, with which way it faces.
			s.ground = Walker::Ship;
			frame_out.walkers.insert(frame_out.walkers.begin(), s);
		}
		// Forget those not seen for a while.
		for (auto it = walk_tracks.begin(); it != walk_tracks.end();) {
			it = now_ms - it->second.seen > 5000 ? walk_tracks.erase(it) : std::next(it);
		}
		for (auto it = wake_tracks.begin(); it != wake_tracks.end();) {
			it = now_ms - it->second.seen > 5000 ? wake_tracks.erase(it) : std::next(it);
		}
		// The ships' wakes: the points along their paths of the last 10 s,
		// newest first (the ship may have sailed out of view: its wake stays),
		// after where each ship under way is right now, so that its path
		// reaches it (else the fan breathes as the ship draws away from the
		// last point and a new one comes).
		while (!wake_records.empty() && now_ms - wake_records.front().when > 10000) {
			wake_records.pop_front();
		}
		for (const auto& [ship, wk] : wake_tracks) {
			if (wk.live == now_ms && frame_out.wakes.size() < 96) {
				const float ws = wk.smooth_speed / std::max(std::hypot(wk.vx, wk.vy), 0.001f);
				frame_out.wakes.push_back({wk.mx + wk.bx - wx, wk.my + wk.by - wy, 0.0f, wk.vx * ws, wk.vy * ws, wk.half_length});
			}
		}
		for (auto it = wake_records.rbegin(); it != wake_records.rend() && frame_out.wakes.size() < 96; ++it) {
			frame_out.wakes.push_back({it->x - wx, it->y - wy, (now_ms - it->when) / 1000.0f, it->vx, it->vy, it->half_length});
		}
		// Keep the newest steps in view first. The shaders can stop
		// looking as soon as the age exceeds each effect's lifetime.
		if (!steps) {
			print_records.clear();
		}
		while (!print_records.empty() && now_ms - print_records.front().when > 6000) {
			print_records.pop_front();
		}
		const float vw = float(gwin->get_width());
		const float vh = float(gwin->get_height());
		for (auto it = print_records.rbegin();
			 it != print_records.rend() && frame_out.footprints.size() < 64; ++it) {
			if (it->paving && (now_ms - it->when > 1150 || frame_out.wetness <= 0.4f || !frame_out.on(Light_frame::Fx_wet))) {
				continue;
			}
			const float sx = it->x - wx;
			const float sy = it->y - wy;
			if (sx < -16 || sy < -16 || sx > vw + 16 || sy > vh + 16) {
				continue;
			}
			frame_out.footprints.push_back({sx, sy, it->angle, it->side, (now_ms - it->when) / 1000.0f});
		}
		// Trees and big bushes rooks might settle in: the top of each.
		roosts.clear();
		for (const Game_object* tree : roost_objs) {
			const Tile_coord t = tree->get_tile();
			int              x;
			int              y;
			gwin->get_shape_location(tree, x, y);
			const Gbuf_stamp box = Object_stamp(tree, x, y);
			// (The game's palms: the last three frames of its tree.)
			const bool palm = (GAME_BG || GAME_SI) && tree->get_shapenum() == 453 && tree->get_framenum() >= 6;
			roosts.push_back({(box.xa + box.xb) * 0.5f + wx, (box.ya + box.yb) * 0.5f + wy, float(box.zb), t.tx, t.ty, tree, palm});
		}
		// (And the other trees and bushes among palms, within a dozen
		// tiles of one: the jungle's birds are all parrots, not rooks in
		// the bushes between.)
		std::vector<std::pair<float, float>> palms;
		for (const Perch& p : roosts) {
			if (p.palm) {
				palms.emplace_back(p.x, p.y);
			}
		}
		for (Perch& p : roosts) {
			for (size_t k = 0; k < palms.size() && !p.palm; k++) {
				p.palm = std::hypot(p.x - palms[k].first, p.y - palms[k].second) < 12.0f * c_tilesize;
			}
		}
		// Roofs birds might sit on (Game_window::update_birds): some of them.
		perches.clear();
		for (const Game_object* roof : roof_tops) {
			const Tile_coord t = roof->get_tile();
			if (Hash_tile(t.tx, t.ty, 0x77u) % 100 >= 6) {
				continue;
			}
			int x;
			int y;
			gwin->get_shape_location(roof, x, y);
			const Gbuf_stamp box = Object_stamp(roof, x, y);
			perches.push_back({(box.xa + box.xb) * 0.5f + wx, (box.ya + box.yb) * 0.5f + wy, float(box.zb), t.tx, t.ty});
		}
		// What the other creatures keep to (Game_window::update_wildlife):
		// a few roofs and trees for bats at night; rubbish with flies over
		// it, the nearest the middle; coops with hens; doorsteps a cat lies
		// by (some, the nearest); instruments someone's at; stores with
		// mice about them (some, the nearest).
		haunts.clear();
		std::vector<std::pair<float, Haunt>> nearest[3];    // Rubbish, doors, stores.
		auto centre = [](float tx, float ty) {
			return std::pair<float, float>(tx * c_tilesize + 4.0f, ty * c_tilesize + 4.0f);
		};
		for (const auto& [obj, kind] : haunt_objs) {
			const Tile_coord t = obj->get_tile();
			const uint32     h = Hash_tile(t.tx, t.ty, 0xba7u + uint32(kind));
			// (A door with its doorstep found already, shut or open.)
			const Doorstep* step = kind == Haunt::Door ? Doorstep_by(t.tx, t.ty) : nullptr;
			// (Some of each; flies over every body.)
			const int  shape = obj->get_shapenum();
			const bool some  = kind == Haunt::Roof ? h % 100 < 4
							   : kind == Haunt::Tree ? h % 100 < 2
							   : kind == Haunt::Door ? step || h % 100 < 25
							   : kind == Haunt::Stores ? h % 100 < 40
							   : kind == Haunt::Rubbish && (shape == 415 || shape == 719 || shape == 741) ? h % 100 < 50
							   : kind == Haunt::Coop && shape == 1023 ? h % 100 < 50
																	  : true;
			if (!some) {
				continue;
			}
			int x;
			int y;
			gwin->get_shape_location(obj, x, y);
			const Gbuf_stamp box = Object_stamp(obj, x, y);
			Haunt            p{(box.xa + box.xb) * 0.5f + wx, (box.ya + box.yb) * 0.5f + wy, float(box.zb), t.tx, t.ty, kind};
			const int        xt = obj->get_info().get_3d_xtiles(obj->get_framenum());
			const int        yt = obj->get_info().get_3d_ytiles(obj->get_framenum());
			if (kind == Haunt::Coop || kind == Haunt::Stores) {
				// The hens potter about from beside it: in front (south) or
				// east if there's room, where they're seen, else west or
				// behind.  (Mice likewise, indoors too.  Only right beside it,
				// so not over a wall or a fence from it.)
				const int mx           = t.tx - (xt - 1) / 2;
				const int my           = t.ty - (yt - 1) / 2;
				const int beside[4][2] = {
						{mx, t.ty + 1},
                        {t.tx + 1, my},
                        {t.tx - xt, my},
                        {mx, t.ty - yt}
                };
				bool found = false;
				for (int k = 0; k < 4 && !found; k++) {
					if (Open_ground(beside[k][0], beside[k][1], kind == Haunt::Stores)) {
						std::tie(p.spot_x, p.spot_y) = centre(beside[k][0], beside[k][1]);
						found                        = true;
					}
				}
				if (!found) {
					continue;
				}
			} else if (kind == Haunt::Door) {
				// Out of the door: open ground on one side of the wall, a roof
				// over the other.  The cat lies beside the doorway outside.
				const bool ew   = xt >= yt;    // (In a wall running east-west.)
				const int  mx   = t.tx - (xt - 1) / 2;
				const int  my   = t.ty - (yt - 1) / 2;
				bool       done = step != nullptr;
				if (done) {    // (As the shut door's, so its cat stays put.)
					p.tx     = step->tx;
					p.ty     = step->ty;
					p.x      = step->x;
					p.y      = step->y;
					p.spot_x = step->spot_x;
					p.spot_y = step->spot_y;
				}
				for (int side = -1; side <= 1 && !done; side += 2) {
					const int  ox = ew ? mx : side < 0 ? t.tx - xt : t.tx + 1;
					const int  oy = ew ? (side < 0 ? t.ty - yt : t.ty + 1) : my;
					const int  ix = ew ? mx : side < 0 ? t.tx + 1 : t.tx - xt;
					const int  iy = ew ? (side < 0 ? t.ty + 1 : t.ty - yt) : my;
					int        lx;
					int        ly;
					Map_chunk* in = Chunk_of(ix, iy, lx, ly);
					if (!Open_ground(ox, oy) || !in || in->is_roof(lx, ly, 0) == 255) {
						continue;
					}
					for (int k = 0; k < 2 && !done; k++) {
						const bool after = ((h >> 8) & 1) != uint32(k);
						const int  cx    = ew ? (after ? t.tx + 1 : t.tx - xt) : ox;
						const int  cy    = ew ? oy : (after ? t.ty + 1 : t.ty - yt);
						if (Open_ground(cx, cy)) {
							std::tie(p.x, p.y)           = centre(ox, oy);
							std::tie(p.spot_x, p.spot_y) = centre(cx, cy);
							done                         = true;
							if (doorsteps.size() > 4000) {
								doorsteps.clear();
							}
							doorsteps[(uint64_t(uint32(t.tx)) << 24) | uint32(t.ty)] = {t.tx, t.ty, p.x, p.y, p.spot_x, p.spot_y};
						}
					}
				}
				if (!done) {
					continue;
				}
			} else if (kind == Haunt::Music) {
				// Someone beside it (not the party, nor asleep) is playing it.
				bool played = false;
				for (const Actor* act : enchanted) {
					const Tile_coord a = act->get_tile();
					played = played
							 || (!act->is_in_party() && !act->is_dead() && act->get_npc_num() > 0
								 && act->get_schedule_type() != Schedule::sleep && a.tx >= t.tx - xt && a.tx <= t.tx + 1
								 && a.ty >= t.ty - yt && a.ty <= t.ty + 1 && std::abs(a.tz - t.tz) <= 4);
				}
				if (!played) {
					continue;
				}
			}
			if (kind == Haunt::Rubbish || kind == Haunt::Door || kind == Haunt::Stores) {
				const float sx = p.x - wx - p.z - mid_x;
				const float sy = p.y - wy - p.z - mid_y;
				nearest[kind == Haunt::Rubbish ? 0 : kind == Haunt::Door ? 1 : 2].push_back({sx * sx + sy * sy, p});
			} else {
				haunts.push_back(p);
			}
		}
		constexpr size_t most[3] = {10, 3, 5};
		for (int k = 0; k < 3; k++) {
			std::sort(nearest[k].begin(), nearest[k].end(), [](const auto& a, const auto& b) {
				return a.first < b.first;
			});
			for (size_t i = 0; i < nearest[k].size() && i < most[k]; i++) {
				haunts.push_back(nearest[k][i].second);
			}
		}
		// Rings on the water where fish came up and fell back.
		splash_records.erase(
				std::remove_if(
						splash_records.begin(), splash_records.end(),
						[&](const Splash_record& r) {
							return now_ms - r.when > 2500;
						}),
				splash_records.end());
		for (const Splash_record& r : splash_records) {
			Walker s;
			s.x      = r.x - wx;
			s.y      = r.y - wy;
			s.z      = 0;
			s.vx     = 0;
			s.vy     = 0;
			s.radius = 2.0f * r.size;
			s.ground = Walker::Splash;
			s.length = (now_ms - r.when) / 1000.0f;
			frame_out.walkers.push_back(s);
		}
		// Blows struck in the last second: sparks, blood, and a flash of
		// light.  (A body's fall may be due a moment later.)
		auto since = [&](Uint64 when) {
			return Sint64(now_ms) - Sint64(when);
		};
		impact_records.erase(
				std::remove_if(
						impact_records.begin(), impact_records.end(),
						[&](const Impact_record& r) {
							return since(r.when) > 1000;
						}),
				impact_records.end());
		scorch_records.erase(
				std::remove_if(
						scorch_records.begin(), scorch_records.end(),
						[&](const Scorch_record& r) {
							return since(r.when) > Sint64(scorch_life_ms);
						}),
				scorch_records.end());
		if (frame_out.on(Light_frame::Fx_smoke)) {    // (Sparks and flashes are with smoke and fire.)
			// (The newest first, so a burst of blows keeps the latest.)
			int shown = 0;
			for (auto it = impact_records.rbegin(); it != impact_records.rend() && shown < 8; ++it) {
				const Impact_record& r = *it;
				if (since(r.when) < 0) {
					continue;    // Not yet.
				}
				Impact m;
				m.x     = r.x - wx;
				m.y     = r.y - wy;
				m.z     = r.z;
				m.age   = since(r.when) / 1000.0f;
				m.kind  = r.kind;
				m.heavy = r.heavy;
				m.dir   = r.dir;
				frame_out.impacts.push_back(m);
				shown++;
				// The flash: bright off armour, from fire, lightning and
				// magic; dull where it wounds.
				struct Flash {
					float r, g, b, strength, life;
				};
				static const Flash flashes[] = {
						{1.0f, 0.85f, 0.55f, 1.2f, 0.25f},    // glance
						{1.0f, 0.6f, 0.35f, 0.35f, 0.18f},    // blood
						{1.0f, 0.9f, 0.7f, 0.5f, 0.2f},       // bone
						{1.0f, 0.5f, 0.15f, 1.8f, 0.45f},     // fire
						{0.55f, 0.75f, 1.0f, 2.2f, 0.22f},    // shock
						{0.75f, 0.45f, 1.0f, 1.6f, 0.4f},     // magic
						{0, 0, 0, 0, 0},                      // thud
				};
				const Flash& f = flashes[r.kind < Impact::scorch ? r.kind : 0];
				if (f.strength <= 0 || m.age >= f.life) {
					continue;
				}
				Hd_light kind;
				kind.r          = f.r;
				kind.g          = f.g;
				kind.b          = f.b;
				kind.flicker    = 0;
				Point_light l   = Light_for(kind, r.heavy ? 4 : 3);
				const float dim = (1.0f - m.age / f.life) * f.strength * (r.heavy ? 1.5f : 1.0f);
				l.r *= dim;
				l.g *= dim;
				l.b *= dim;
				l.x      = m.x + 3.0f;
				l.y      = m.y + 3.0f;
				l.z      = m.z;
				l.half_x = 0;
				l.half_y = 0;
				l.z_min  = m.z;
				l.z_max  = m.z;
				lights.insert(lights.begin(), l);    // (Shadowed: it's close.)
			}
			// Scorched ground, the newest first; a glow in it while it's
			// fresh.
			for (auto it = scorch_records.rbegin(); it != scorch_records.rend(); ++it) {
				const Scorch_record& r = *it;
				Impact               m;
				m.x      = r.x - wx;
				m.y      = r.y - wy;
				m.z      = r.z;
				m.age    = since(r.when) / 1000.0f;
				m.kind   = Impact::scorch;
				m.radius = r.radius;
				if (std::abs(m.x - gwin->get_width() * 0.5f) > gwin->get_width() + 2 * r.radius
					|| std::abs(m.y - gwin->get_height() * 0.5f) > gwin->get_height() + 2 * r.radius) {
					continue;    // (Far off the view.)
				}
				frame_out.impacts.push_back(m);
				if (m.age < 6.0f) {
					Hd_light kind;
					kind.r          = 1.0f;
					kind.g          = 0.42f;
					kind.b          = 0.12f;
					kind.flicker    = 0.5f;
					Point_light l   = Light_for(kind, 2);
					const float dim = 0.5f * (1.0f - m.age / 6.0f) * (1.0f - m.age / 6.0f);
					l.r *= dim;
					l.g *= dim;
					l.b *= dim;
					l.x      = m.x + 3.0f;
					l.y      = m.y + 3.0f;
					l.z      = m.z + 2.0f;
					l.half_x = 0;
					l.half_y = 0;
					l.z_min  = m.z;
					l.z_max  = m.z + 2.0f;
					lights.push_back(l);
				}
			}
		}
	}

	// Water dripping off the eaves after rain: from points along the
	// lower edges (south and east) of roofs, nearest the middle first.
	frame_out.drips.clear();
	{
		std::vector<std::pair<float, Drip>> drips;
		for (const Game_object* roof : roofs) {
			int x;
			int y;
			gwin->get_shape_location(roof, x, y);
			const Gbuf_stamp box = Object_stamp(roof, x, y);
			const Tile_coord t   = roof->get_tile();
			for (int k = 0; k < 1; k++) {
				const uint32 h  = uint32(t.tx * 73856093) ^ uint32(t.ty * 19349663) ^ uint32(k * 83492791);
				const float  u  = (h % 1000) / 1000.0f;
				const bool   se = (h >> 10) & 1;    // South edge or east edge.
				Drip         d;
				d.x     = se ? box.xa + u * (box.xb - box.xa) : float(box.xb) + 0.5f;
				d.y     = se ? float(box.yb) + 0.5f : box.ya + u * (box.yb - box.ya);
				d.z     = float(box.za);
				d.phase = ((h >> 12) % 1000) / 1000.0f;
				if (d.z < 6 || Roofed(d.x + 2, d.y + 2, 0)) {
					continue;    // Too low, or it'd fall onto another roof.
				}
				const float sx = d.x - d.z - mid_x;
				const float sy = d.y - d.z - mid_y;
				drips.push_back({sx * sx + sy * sy, d});
			}
		}
		std::sort(drips.begin(), drips.end(), [](const auto& a, const auto& b) {
			return a.first < b.first;
		});
		for (size_t i = 0; i < drips.size() && i < 32 && frame_out.on(Light_frame::Fx_wet); i++) {
			frame_out.drips.push_back(drips[i].second);
		}
	}

	// In caves by day, daylight comes down through cracks in the rock here
	// and there, lighting a patch of floor.
	const float crack_from = frame_out.sunrise() + 2.0f;
	const float crack_to   = frame_out.sunset() - 2.5f;
	if (dungeon && frame_out.hour > crack_from && frame_out.hour < crack_to) {
		const float day = std::min({1.0f, (frame_out.hour - crack_from) / 1.5f, (crack_to - frame_out.hour) / 1.5f});
		for (int j = 0; j < ncy; j++) {
			for (int i = 0; i < ncx; i++) {
				const int  ccx   = (start_cx + i) % c_num_chunks;
				const int  ccy   = (start_cy + j) % c_num_chunks;
				Map_chunk* chunk = gwin->map->get_chunk(ccx, ccy);
				const uint32 h   = uint32(ccx * 2654435761u) ^ uint32(ccy * 40503u + 0x9e37u);
				if (!chunk->has_dungeon() || h % 100 > 22) {
					continue;
				}
				const int tx = int((h >> 8) % c_tiles_per_chunk);
				const int ty = int((h >> 12) % c_tiles_per_chunk);
				if (!chunk->is_dungeon(tx, ty)) {
					continue;
				}
				const ShapeID flat = chunk->get_flat(tx, ty);
				if (flat.is_invalid() || flat.get_shapenum() == 48 || flat.get_shapenum() == 12) {
					continue;    // Solid rock (black).
				}
				// Screen-relative world position of the tile's middle.
				const float wx = ((ccx * c_tiles_per_chunk + tx - gwin->get_scrolltx() + c_num_tiles) % c_num_tiles) * float(c_tilesize)
								 - gwin->get_scrolltx_lo() + 4.0f;
				const float wy = ((ccy * c_tiles_per_chunk + ty - gwin->get_scrollty() + c_num_tiles) % c_num_tiles) * float(c_tilesize)
								 - gwin->get_scrollty_lo() + 4.0f;
				Hd_light kind;
				kind.r       = 1.0f;
				kind.g       = 0.92f;
				kind.b       = 0.78f;
				kind.flicker = 0;
				Point_light l = Light_for(kind, 2);
				l.r *= 0.9f * day;
				l.g *= 0.9f * day;
				l.b *= 0.9f * day;
				l.x      = wx;
				l.y      = wy;
				l.z      = 10.0f;
				l.half_x = 0;
				l.half_y = 0;
				l.z_min  = 10.0f;
				l.z_max  = 10.0f;
				lights.push_back(l);
			}
		}
	}

	// Actors wielding magic weapons: the weapon's light, at hand height,
	// and motes.  Actors under an enchantment: motes of its colour.
	for (Actor* act : enchanted) {
		int x;
		int y;
		gwin->get_shape_location(act, x, y);
		const Gbuf_stamp box  = Object_stamp(act, x, y);
		const float      cx   = (box.xa + box.xb) * 0.5f;
		const float      cy   = (box.ya + box.yb) * 0.5f;
		// (Only what's in hand; get_effective_weapon_shape() needs a weapon.)
		const Game_object* held = act->get_readied(lhand);
		const int          wpn  = held && act->get_casting_mode() != Actor::show_casting_frames ? held->get_shapenum() : -1;
		const Hd_magic*  m    = wpn > 0 ? table.magic(wpn) : nullptr;
		if (m && m->style == Hd_magic::Aura && act->get_flag(Obj_flags::invisible) == 0) {
			Hd_light kind;
			kind.r          = std::pow(m->own ? 0.7f : m->r, 2.2f);
			kind.g          = std::pow(m->own ? 0.8f : m->g, 2.2f);
			kind.b          = std::pow(m->own ? 1.0f : m->b, 2.2f);
			kind.flicker    = 0.05f;
			Point_light l   = Light_for(kind, m->strength);
			l.r *= 0.4f;
			l.g *= 0.4f;
			l.b *= 0.4f;
			l.x      = cx + 4.0f;
			l.y      = cy + 4.0f;
			l.z      = box.za + 0.55f * (box.zb - box.za);
			l.half_x = 0.5f * (box.xb - box.xa) + 1.0f;
			l.half_y = 0.5f * (box.yb - box.ya) + 1.0f;
			l.z_min  = box.za - 1.0f;
			l.z_max  = box.zb + 2.0f;
			lights.push_back(l);
			frame_out.motes.push_back({l.x, l.y, l.z, 3.0f, kind.r, kind.g, kind.b});
		}
		if (table.is_dragon(act->get_shapenum()) && !act->is_dead() && act->get_flag(Obj_flags::invisible) == 0) {
			Dragon_fire_of(act, box, x, y, lights, frame_out);
		}
		const float hue = enchantment_hue(act);
		if (hue >= 0 && !act->get_flag(Obj_flags::invisible)) {
			// The colour hue_colour() in the shaders gives.
			float rgb[3];
			for (int i = 0; i < 3; i++) {
				const float c = std::clamp(std::abs(std::fmod(hue + (i == 0 ? 0.0f : i == 1 ? 2.0f / 3 : 1.0f / 3), 1.0f) * 6 - 3) - 1, 0.0f, 1.0f);
				rgb[i]        = std::pow(0.4f + 0.6f * c, 2.2f);
			}
			frame_out.motes.push_back({cx, cy, float(box.za), 8.5f, rgb[0], rgb[1], rgb[2], Magic_motes::Enchantment});
		}
	}

	// Effects: explosions, fireballs, spells.
	gwin->get_effects()->for_each_effect([&](const Special_effect& effect) {
		ShapeID sprite;
		int     x;
		int     y;
		int     lift;
		if (!effect.get_sprite_location(sprite, x, y, lift)) {
			return;
		}
		const Hd_light*    set  = Hd_object_table::get().sprite_light(sprite.get_shapenum());
		const Sprite_glow& glow = Glow_of(sprite);
		float brightness = set && set->brightness >= 0 ? set->brightness : std::min(8.0f, std::sqrt(float(glow.pixels)) / 4);
		if (brightness < 0.75f || (!set && glow.pixels == 0)) {
			return;
		}
		Hd_light kind;
		kind.r       = set && set->r >= 0 ? set->r : glow.r;
		kind.g       = set && set->r >= 0 ? set->g : glow.g;
		kind.b       = set && set->r >= 0 ? set->b : glow.b;
		kind.flicker = set && set->flicker >= 0 ? set->flicker : (kind.r > 1.3f * kind.b ? 0.5f : 0.0f);
		Point_light l = Light_for(kind, int(brightness + 0.5f));
		// Effects are brief and fierce.
		l.r *= 1.5f;
		l.g *= 1.5f;
		l.b *= 1.5f;
		// Effect sprites are drawn flat over their spot, not raised by their
		// height, so put the light above the frame's middle as seen on
		// screen, as high as the frame is half tall: its pool of light then
		// centres under the fire, and it lights walls from up in the fire.
		const Shape_frame* frame = sprite.get_shape();
		const float        cx    = x + (frame ? (frame->get_xright() - frame->get_xleft()) * 0.5f : 0);
		const float        cy    = y + (frame ? (frame->get_ybelow() - frame->get_yabove()) * 0.5f : 0);
		// (On the land there: terrain.h.)
		const float        base  = 4.0f * lift
							 + Terrain::get().at_px(cx + 4.0f * lift + float(gwin->get_view_px()), cy + 4.0f * lift + float(gwin->get_view_py()));
		l.z                      = base + std::max(8.0f, frame ? frame->get_height() * 0.5f : 0);
		l.x                      = cx + base;
		l.y                      = cy + base;
		lights.push_back(l);
		// Spells give off motes of their colour.
		if (Hd_object_table::get().is_spell_sprite(sprite.get_shapenum())) {
			const float spread = frame ? 0.3f * std::max(frame->get_width(), frame->get_height()) : 6.0f;
			frame_out.motes.push_back({l.x, l.y, base, spread, kind.r, kind.g, kind.b, Magic_motes::Spell});
		}
	});
	// Lights carried by the party shine from about hand height, and a
	// little more strongly: a torch in hand lights the way.
	Actor*    party[9];
	const int cnt = gwin->get_party(party, 1);
	for (int i = 0; i < cnt; i++) {
		if (party[i]->get_light_source() > 0) {
			add(party[i], party[i]->get_light_source() + 1, Hd_object_table::default_light(), 0.7f, true);
		}
	}
	for (auto& entry : lava) {
		auto& pool = entry.second;
		Point_light& l = pool.light;
		const float area = std::min(1.0f, std::sqrt(pool.count / 8.0f));
		l.x /= pool.count;
		l.y /= pool.count;
		l.z /= pool.count;
		l.r *= area;
		l.g *= area;
		l.b *= area;
		lights.push_back(l);
	}
	// The screen projection is (x-z,y-z), so a sphere of radius r
	// projects at most sqrt(2)*r along either axis. Keep a margin for
	// reflections, the air around a lamp and soft shadow sampling.
	lights.erase(std::remove_if(lights.begin(), lights.end(), [&](const Point_light& l) {
		const float reach = 1.415f * l.radius + 32.0f;
		const float x = l.x - l.z, y = l.y - l.z;
		return x < -reach || y < -reach || x > gwin->get_width() + reach || y > gwin->get_height() + reach;
	}), lights.end());
	// Nearest first: those cast shadows, and the renderer may drop the rest.
	// (Those that cast none come after the rest, so the lamps and fires
	// keep their shadows: a fire indoors without its shadow lights up the
	// roof and the street.)
	int ax;
	int ay;
	gwin->get_shape_location(av, ax, ay);
	auto dist2 = [ax, ay](const Point_light& l) {
		const float dx = l.x - l.z - ax;
		const float dy = l.y - l.z - ay;
		return dx * dx + dy * dy;
	};
	std::sort(lights.begin(), lights.end(), [&](const Point_light& a, const Point_light& b) {
		return a.shadow != b.shadow ? a.shadow : dist2(a) < dist2(b);
	});
}

namespace {
	// Rasterise the authored downstream paths once per camera region. This
	// stays independent of sprites, bridges and the visible shoreline, so
	// currents don't change direction when an actor or the camera moves.
	void Update_river_flow(Light_frame& frame, int map_num, int scroll_x, int scroll_y) {
		constexpr int W = Light_frame::river_map_size;
		const int tx = (scroll_x / 16) * 16 - 24;
		const int ty = (scroll_y / 16) * 16 - 24;
		const int game = Game::get_game_type();
		if (frame.river_tx == tx && frame.river_ty == ty
			&& frame.river_map_num == map_num && frame.river_game == game) {
			return;
		}
		frame.river_tx = tx;
		frame.river_ty = ty;
		frame.river_map_num = map_num;
		frame.river_game = game;
		frame.river_map.assign(W * W * 4, 0);
		std::vector<float> nearest(W * W, 1.0f);
		bool flowing = false;
		auto unit = [](float x, float y) {
			const float len = std::max(std::hypot(x, y), 0.001f);
			return std::pair<float, float>{x / len, y / len};
		};
		for (const Hd_river& river : Hd_object_table::get().river_paths()) {
			if (river.map != map_num) {
				continue;
			}
			const auto& p = river.points;
			for (size_t k = 1; k < p.size(); ++k) {
				const auto a = p[k - 1], b = p[k];
				const float dx = b.first - a.first, dy = b.second - a.second;
				const float len2 = dx * dx + dy * dy;
				if (len2 < 0.01f) {
					continue;
				}
				const auto dir = unit(dx, dy);
				const auto prev = k > 1 ? unit(a.first - p[k - 2].first, a.second - p[k - 2].second) : dir;
				const auto next = k + 1 < p.size() ? unit(p[k + 1].first - b.first, p[k + 1].second - b.second) : dir;
				const auto da = unit(prev.first + dir.first, prev.second + dir.second);
				const auto db = unit(next.first + dir.first, next.second + dir.second);
				const float radius = river.radius;
				const int x0 = std::max(0, int(std::floor((std::min(a.first, b.first) - radius - tx) / 2)));
				const int y0 = std::max(0, int(std::floor((std::min(a.second, b.second) - radius - ty) / 2)));
				const int x1 = std::min(W, int(std::ceil((std::max(a.first, b.first) + radius - tx) / 2)));
				const int y1 = std::min(W, int(std::ceil((std::max(a.second, b.second) + radius - ty) / 2)));
				for (int y = y0; y < y1; ++y) {
					for (int x = x0; x < x1; ++x) {
						const float px = tx + x * 2 + 1 - a.first, py = ty + y * 2 + 1 - a.second;
						const float t = std::clamp((px * dx + py * dy) / len2, 0.0f, 1.0f);
						const float ex = px - t * dx, ey = py - t * dy;
						const float d2 = (ex * ex + ey * ey) / (radius * radius);
						const int i = y * W + x;
						if (d2 >= nearest[i]) {
							continue;
						}
						nearest[i] = d2;
						const auto v = unit(da.first * (1 - t) + db.first * t, da.second * (1 - t) + db.second * t);
						const float fade = std::clamp((std::sqrt(d2) - 0.65f) / 0.35f, 0.0f, 1.0f);
						float cover = 1 - fade * fade * (3 - 2 * fade);
						if (k == 1) {
							cover *= std::clamp(t * std::sqrt(len2) / 4, 0.0f, 1.0f);
						}
						if (k + 1 == p.size()) {
							cover *= std::clamp((1 - t) * std::sqrt(len2) / 8, 0.0f, 1.0f);
						}
						frame.river_map[i * 4] = uint8(std::clamp(128 + v.first * 127, 0.0f, 255.0f));
						frame.river_map[i * 4 + 1] = uint8(std::clamp(128 + v.second * 127, 0.0f, 255.0f));
						frame.river_map[i * 4 + 2] = uint8(cover * 255);
						flowing = flowing || frame.river_map[i * 4 + 2] != 0;
						frame.river_map[i * 4 + 3] = uint8(river.speed / 12 * 255);
					}
				}
			}
		}
		if (!flowing) {
			frame.river_map.clear();    // No river sampler work in ocean-only views.
		}
	}
}    // namespace

/*
 *  Tell the lighting renderer about this frame.
 */

void Game_window::update_lighting() {
	Light_frame& frame = Light_frame::get();
	frame.enabled      = win->has_hd_lighting() && main_actor != nullptr;
	frame.original     = !hd_lighting;
	if (!frame.enabled) {
		return;
	}
	// (With the ticks, so the sun moves on smoothly: by whole minutes, the
	// shadows it casts from high up, like the trees' overhead, jump.)
	frame.hour        = clock->get_hour() + (clock->get_minute() + clock->get_ticks() / float(ticks_per_minute)) / 60.0f;
	frame.cloud_time  = Sleep_lapse::cloud_time();    // (They race by while the party sleeps.)
	// Short winter days and long summer ones, with Britannia's seasons.
	if (Climate::active()) {
		Climate::sun_for(clock->get_total_minutes(), frame.day_length, frame.sun_peak);
	} else {
		frame.day_length = 16;
		frame.sun_peak   = 62;
	}
	// Trammel and Felucca, each in its phase (with the ticks, so they move
	// on smoothly too).
	Climate::moons_for(clock->get_total_minutes() + clock->get_ticks() / double(ticks_per_minute), frame.moon_phase,
					   frame.lunar_day_held);
	// Keep the last frame's shadow casters in world coordinates before
	// updating the camera. The shadow maps hold 2 + 3 * 4 lights.
	constexpr size_t shadow_slots = 14;
	std::array<std::array<float, 3>, shadow_slots> previous;
	size_t nprevious = 0;
	for (const auto& l : frame.lights) {
		if (!l.shadow || nprevious == shadow_slots) {
			break;
		}
		previous[nprevious++] = {l.x + frame.world_x, l.y + frame.world_y, l.z};
	}
	frame.world_x     = float(scrolltx * c_tilesize + get_scrolltx_lo());
	frame.world_y     = float(scrollty * c_tilesize + get_scrollty_lo());
	if (frame.hd_water && !in_dungeon) {
		Update_river_flow(frame, map->get_num(), scrolltx, scrollty);
	}
	// The roof map round the view: moved with the view (filling in what comes
	// into it), rebuilt when the Avatar's floor changes, and a few rows each
	// frame redone for doors and the like.
	{
		constexpr int margin = 24;
		const int     W      = Light_frame::roof_map_w;
		const int     H      = Light_frame::roof_map_h;
		const int     ox     = scrolltx - margin;
		const int     oy     = scrollty - margin;
		const int     lift   = main_actor->get_lift();
		constexpr int B      = Light_frame::roof_map_bytes;
		const Uint64  now    = SDL_GetTicks();
		const int     skip_lift = get_render_skip_lift();
		static int    next_row  = 0;
		if (chunk_solids.size() > 800) {
			chunk_solids.clear();
		}
		// The map's objects a little way past the view, too: the game reads
		// them (a superchunk at a time) only once they're in view, and till
		// then what's just off the screen has no roofs or walls, so a big
		// house half in view is half open to the sky.  (Newly read: all
		// filled in again now.)
		bool newly_read = false;
		for (const int ty : {scrollty - margin, scrollty + get_height() / c_tilesize + 32}) {
			for (const int tx : {scrolltx - margin, scrolltx + get_width() / c_tilesize + 32}) {
				const int cx = ((tx + c_num_tiles) % c_num_tiles) / c_tiles_per_chunk;
				const int cy = ((ty + c_num_tiles) % c_num_tiles) / c_tiles_per_chunk;
				if (!map->is_chunk_read(cx, cy)) {
					map->ensure_chunk_read(cx, cy);
					newly_read = true;
				}
			}
		}
		const bool inside_now = is_main_actor_inside();
		auto fill_rect = [&](int i0, int j0, int i1, int j1) {    // (Map cells, in the new origin.)
			const Chunk_solids* sol     = nullptr;
			int                 sol_key = -1;
			for (int j = std::max(j0, 0); j < std::min(j1, H); j++) {
				for (int i = std::max(i0, 0); i < std::min(i1, W); i++) {
					const int  tx    = (ox + i + c_num_tiles) % c_num_tiles;
					const int  ty    = (oy + j + c_num_tiles) % c_num_tiles;
					const int  cx    = tx / c_tiles_per_chunk;
					const int  cy    = ty / c_tiles_per_chunk;
					const int  ix    = tx % c_tiles_per_chunk;
					const int  iy    = ty % c_tiles_per_chunk;
					Map_chunk* chunk = map->get_chunk(cx, cy);
					int        r0    = 255;
					int        r1    = 255;
					// (Caves have their own ceiling.)
					if (chunk && !(chunk->has_dungeon() && chunk->is_dungeon(ix, iy))) {
						r0 = std::min(chunk->is_roof(ix, iy, 0), 255);
						// (The roof over the Avatar's own floor: asked for only
						// while it's inside, upstairs, where the floor it stands
						// on would be taken for the roof.  Outside, on a bridge's
						// steps say, what it found four lifts up was the body of
						// the rail beside them, so the rail counted as sheltered
						// from the rain, and dried and wetted again as the Avatar
						// went up.)
						r1 = lift > 0 && inside_now ? std::min(chunk->is_roof(ix, iy, lift), 255) : r0;
						// (A mountain's slope is no roof over its own ground:
						// the game's test finds its body, four lifts up.  With
						// the range's top hidden, the Avatar in a cave's mouth,
						// the slopes round the opening were lit as indoors, a
						// grey band along them.  Only what's above it counts.)
						if (r0 != 255 || r1 != 255) {
							if (const uint16 body = Slope_at(tx, ty, now); body != 0) {
								int top = 0;
								while (top < 16 && (body >> top) != 0) {
									top++;
								}
								const int above = std::min(chunk->is_roof(ix, iy, std::max(top - 4, 0)), 255);
								r0              = r0 < top ? above : r0;
								r1              = r1 < top ? above : r1;
							}
						}
						// (Over raised land, the roof's raised with what it's on:
						// lifts above the land there, as what's drawn is.)
						if (Terrain& terrain = Terrain::get(); terrain.active() && (r0 != 255 || r1 != 255)) {
							const int up = int(std::lround(
									terrain.at_px((float(tx) + 0.5f) * c_tilesize, (float(ty) + 0.5f) * c_tilesize) / 4.0f));
							r0 = r0 == 255 ? r0 : std::min(r0 + up, 254);
							r1 = r1 == 255 ? r1 : std::min(r1 + up, 63);
						}
					}
					if (cy * c_num_chunks + cx != sol_key) {
						sol_key = cy * c_num_chunks + cx;
						sol     = &Solids_of(map, cx, cy, now, skip_lift);
					}
					const uint16 bits = frame.off_view_solids == 2 ? 0xffff
										: frame.off_view_solids ? sol->lifts[size_t(iy * c_tiles_per_chunk + ix)]
																: 0;
					uint8*       cell = &frame.roof_map[size_t(B * (j * W + i))];
					cell[0]           = uint8(r0);
					cell[1]           = uint8(r1);
					cell[2]           = uint8(bits & 0xff);
					cell[3]           = uint8(bits >> 8);
					frame.woodland[size_t(j * W + i)] = sol->woodland[size_t(iy * c_tiles_per_chunk + ix)];
					frame.leaf_map[size_t(j * W + i)] =
							frame.off_view_solids == 1 ? uint16(bits & ~sol->hard[size_t(iy * c_tiles_per_chunk + ix)]) : 0;
				}
			}
		};
		int dx = ox - frame.roof_tx;
		int dy = oy - frame.roof_ty;
		dx     = (dx + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
		dy     = (dy + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
		if (frame.roof_map.empty() || frame.leaf_map.size() != size_t(W * H) || lift != frame.avatar_lift || inside_now != frame.inside || std::abs(dx) >= W / 2 || std::abs(dy) >= H / 2
			|| newly_read) {
			frame.roof_map.assign(size_t(B * W * H), 255);
			frame.leaf_map.assign(size_t(W * H), 0);
			frame.woodland.resize(size_t(W * H));
			fill_rect(0, 0, W, H);
		} else {
			if (dx != 0 || dy != 0) {
				// Move what's still in the maps, row by row (in the right order).
				auto shift = [&](auto* m, int per) {    // ('per' entries a tile.)
					for (int k = 0; k < H; k++) {
						const int j  = dy > 0 ? k : H - 1 - k;    // New row.
						const int sj = j + dy;                    // Old row.
						if (sj < 0 || sj >= H) {
							continue;
						}
						const int i0 = std::max(0, -dx);
						const int i1 = std::min(W, W - dx);
						if (i1 > i0) {
							std::memmove(
									&m[size_t(per * (j * W + i0))], &m[size_t(per * (sj * W + i0 + dx))],
									sizeof(*m) * size_t(per * (i1 - i0)));
						}
					}
				};
				shift(frame.roof_map.data(), B);
				shift(frame.leaf_map.data(), 1);
				shift(frame.woodland.data(), 1);
				// Fill what's come in.
				if (dy > 0) {
					fill_rect(0, H - dy, W, H);
				} else if (dy < 0) {
					fill_rect(0, 0, W, -dy);
				}
				if (dx > 0) {
					fill_rect(W - dx, 0, W, H);
				} else if (dx < 0) {
					fill_rect(0, 0, -dx, H);
				}
			}
			// A few rows redone, so in a second or so it's all fresh.
			const int rows = 6;
			fill_rect(0, next_row, W, next_row + rows);
			next_row = (next_row + rows) % H;
		}
		frame.roof_tx     = ox;
		frame.roof_ty     = oy;
		frame.avatar_lift = lift;
		// (Its floor, as the lighting sees heights: over the land.)
		frame.avatar_floor = lift
							 + (Terrain::get().active() ? int(std::lround(Terrain::get().under_object(main_actor) / 4.0f)) : 0);
		// The lie of the land at the map's tile corners (terrain.h).
		frame.terrain_raised = Terrain::get().raised();
		if (Terrain& terrain = Terrain::get(); terrain.active()) {
			frame.terrain_map.resize(size_t(W) * H);
			frame.desert_map.resize(size_t(W) * H);
			terrain.fill(ox, oy, W, H, frame.terrain_map.data(), W, frame.desert_map.data());
		} else {
			frame.terrain_map.clear();
			frame.desert_map.clear();
		}
		frame.inside = is_main_actor_inside();

		// While the Avatar's inside: which tiles round the view are rooms
		// (roofed and walled in, at the Avatar's floor) and which the walls
		// round them, so the weather's mist stays out of the rooms
		// (air.frag).  Marked in the top bits of the second byte (the roof
		// over the Avatar's floor, a lift): 128 a room, 64 a wall of one.
		// (Found again when the view's moved or the floor's changed, and a
		// few times a second for doors opening and closing.)
		static std::vector<uint8> rooms;    // A tile at a time, from world tile room_tx, room_ty.
		static int                room_tx = 0, room_ty = 0, room_w = 0, room_h = 0, room_lift = -1;
		static Uint64             room_time = 0;
		// (Tall things in view stand on tiles below and right of it.)
		const int rx0 = scrolltx - 2;
		const int ry0 = scrollty - 2;
		const int rw  = get_width() / c_tilesize + 16;
		const int rh  = get_height() / c_tilesize + 16;
		if (!frame.inside || in_dungeon || lift + 3 >= 16) {
			rooms.clear();
		} else if (rooms.empty() || rx0 != room_tx || ry0 != room_ty || rw != room_w || rh != room_h || lift != room_lift
				   || now > room_time + 300 || newly_read) {
			room_tx   = rx0;
			room_ty   = ry0;
			room_w    = rw;
			room_h    = rh;
			room_lift = lift;
			room_time = now;
			// Each tile out as far as a room's walls are looked for: 1
			// roofed, 2 a wall (blocked from just over the floor to well
			// up, as the game has it: a tree only where its trunk is).
			constexpr int reach = 14;
			const int     gx0   = rx0 - reach - 1;
			const int     gy0   = ry0 - reach - 1;
			const int     gw    = rw + 2 * reach + 2;
			const int     gh    = rh + 2 * reach + 2;
			std::vector<uint8> kind(size_t(gw * gh), 0);
			for (int j = 0; j < gh; j++) {
				for (int i = 0; i < gw; i++) {
					const int mi = (gx0 + i - ox + c_num_tiles) % c_num_tiles;
					const int mj = (gy0 + j - oy + c_num_tiles) % c_num_tiles;
					if (mi >= W || mj >= H) {
						continue;
					}
					const int  tx     = (gx0 + i + c_num_tiles) % c_num_tiles;
					const int  ty     = (gy0 + j + c_num_tiles) % c_num_tiles;
					Map_chunk* chunk  = map->get_chunk(tx / c_tiles_per_chunk, ty / c_tiles_per_chunk);
					const int  ix     = tx % c_tiles_per_chunk;
					const int  iy     = ty % c_tiles_per_chunk;
					const bool roofed = frame.roof_map[size_t(B * (mj * W + mi) + 1)] != 255;
					const bool wall   = chunk && chunk->get_lowest_blocked(lift + 1, ix, iy) == lift + 1
									  && chunk->get_lowest_blocked(lift + 3, ix, iy) == lift + 3;
					kind[size_t(j * gw + i)] = uint8((roofed ? 1 : 0) | (wall ? 2 : 0));
				}
			}
			auto at = [&](int i, int j) -> int {
				return i < 0 || j < 0 || i >= gw || j >= gh ? 0 : kind[size_t(j * gw + i)];
			};
			// How walled in a roofed floor tile is: looking out eight ways,
			// in how many a wall's met before the open sky.  (Under a roof as
			// far as it looks: a hall.)  -1: not a roofed floor.
			auto walled_in = [&](int i, int j) {
				if (at(i, j) != 1) {
					return -1;
				}
				static constexpr int dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
				int                  shut       = 0;
				for (const auto& d : dirs) {
					int s = 1;
					for (; s <= reach; s++) {
						const int q = at(i + s * d[0], j + s * d[1]);
						if ((q & 2) != 0 || (q & 1) == 0) {
							break;
						}
					}
					shut += s > reach || (at(i + s * d[0], j + s * d[1]) & 2) != 0;
				}
				return shut;
			};
			// The rooms, with a tile more all round for the walls at the edge:
			// where it's walled in all but two ways (a doorway), and from there
			// on through the roofed floor that's walled in at least half way
			// round (by open doors and windows, where the sky's seen more).
			const int         qw = rw + 2;
			const int         qh = rh + 2;
			std::vector<int>  shut(size_t(qw * qh));
			std::vector<bool> room(size_t(qw * qh));
			std::vector<int>  todo;
			for (int j = 0; j < qh; j++) {
				for (int i = 0; i < qw; i++) {
					const int k = j * qw + i;
					shut[size_t(k)] = walled_in(i + reach, j + reach);
					if (shut[size_t(k)] >= 6) {
						room[size_t(k)] = true;
						todo.push_back(k);
					}
				}
			}
			while (!todo.empty()) {
				const int k = todo.back();
				todo.pop_back();
				for (const int n : {k - 1, k + 1, k - qw, k + qw}) {
					if (n >= 0 && n < qw * qh && std::abs(n % qw - k % qw) <= 1 && !room[size_t(n)] && shut[size_t(n)] >= 4) {
						room[size_t(n)] = true;
						todo.push_back(n);
					}
				}
			}
			rooms.assign(size_t(rw * rh), 0);
			for (int j = 0; j < rh; j++) {
				for (int i = 0; i < rw; i++) {
					uint8& r = rooms[size_t(j * rw + i)];
					if (room[size_t((j + 1) * (rw + 2) + i + 1)]) {
						r = 128;
					} else if ((at(i + reach + 1, j + reach + 1) & 3) == 3) {    // A roofed wall: round a room?
						for (int k = 0; k < 9 && r == 0; k++) {
							r = room[size_t((j + k / 3) * (rw + 2) + i + k % 3)] ? 64 : 0;
						}
					}
				}
			}
		}
		for (size_t k = 1; k < frame.roof_map.size(); k += B) {
			if (frame.roof_map[k] != 255) {
				frame.roof_map[k] &= 63;
			}
		}
		for (int j = 0; j < room_h && !rooms.empty(); j++) {
			for (int i = 0; i < room_w; i++) {
				const uint8 r = rooms[size_t(j * room_w + i)];
				if (r == 0) {
					continue;
				}
				const int mi = (room_tx + i - ox + c_num_tiles) % c_num_tiles;
				const int mj = (room_ty + j - oy + c_num_tiles) % c_num_tiles;
				if (mi < W && mj < H) {
					uint8& c = frame.roof_map[size_t(B * (mj * W + mi) + 1)];
					if (c < 64) {
						c |= r;
					}
				}
			}
		}
	}
	// The starry void: are there stars (the void's frames 0-3) in view?
	{
		int       stars = 0;
		const int cx0   = scrolltx / c_tiles_per_chunk;
		const int cy0   = scrollty / c_tiles_per_chunk;
		for (int j = 0; j <= get_height() / c_chunksize + 1 && !in_dungeon; j++) {
			for (int i = 0; i <= get_width() / c_chunksize + 1; i++) {
				Map_chunk* chunk = map->get_chunk((cx0 + i) % c_num_chunks, (cy0 + j) % c_num_chunks);
				for (int t = 0; t < c_tiles_per_chunk * c_tiles_per_chunk; t += 3) {
					const ShapeID f = chunk->get_flat(t % c_tiles_per_chunk, t / c_tiles_per_chunk);
					stars += f.get_shapenum() == 48 && f.get_framenum() < 4;
				}
			}
		}
		frame.ether += (std::min(stars / 12.0f, 1.0f) - frame.ether) * 0.1f;
	}
	frame.dungeon     = in_dungeon != 0;
	// A cave's ceiling is where the rock hidden above the Avatar starts.
	const int skip    = get_render_skip_lift();
	frame.ceiling     = frame.dungeon && skip < 31 ? 4.0f * skip : 1000.0f;
	// (Eased, so clouds coming over and clearing don't switch at once.)
	static Uint64 cloud_ticks = SDL_GetTicks();
	const float   cloud_dt    = std::min(float(SDL_GetTicks() - cloud_ticks) / 1000.0f, 0.5f);
	cloud_ticks               = SDL_GetTicks();
	const float   ease        = 1.0f - std::exp(-cloud_dt / 6.0f);
	// Britannia's own weather and seasons (climate.h), where the Avatar is.
	Climate&   climate = Climate::get();
	const bool seasons = Climate::active() && main_actor;
	if (seasons) {
		const Tile_coord at = main_actor->get_tile();
		climate.update(at.tx, at.ty, clock->get_total_minutes() + clock->get_ticks() / double(ticks_per_minute));
	}
	const Climate::Sky& sky   = climate.now();
	const float         grey  = seasons ? std::clamp((sky.cloud - 0.55f) / 0.35f, 0.0f, 1.0f) : 0.0f;
	frame.overcast += (std::max(clock->is_overcast() ? 1.0f : 0.0f, grey * grey * (3 - 2 * grey)) - frame.overcast) * ease;
	if (frame.overcast_held >= 0) {
		frame.overcast = frame.overcast_held;
	}
	frame.light_spell = is_special_light() || in_infravision();
	frame.flash       = frame.palette == PALETTE_LIGHTNING ? 1.0f : 0.0f;
	render->collect_lights(frame.lights);
	// Avoid trading a shadow back and forth every step past two equally
	// distant lamps. Within half a tile either side of the cutoff, keep
	// the previous casters first. Closer lights always take priority.
	auto& lights = frame.lights;
	if (nprevious && lights.size() > shadow_slots && lights[shadow_slots].shadow) {
		int ax, ay;
		get_shape_location(main_actor, ax, ay);
		auto distance = [ax, ay](const Point_light& l) {
			return std::hypot(l.x - l.z - ax, l.y - l.z - ay);
		};
		const float cutoff = distance(lights[shadow_slots - 1]);
		auto first = lights.begin() + shadow_slots - 1;
		while (first != lights.begin() && distance(*(first - 1)) >= cutoff - 4.0f) {
			--first;
		}
		auto last = lights.begin() + shadow_slots;
		while (last != lights.end() && last->shadow && distance(*last) <= cutoff + 4.0f) {
			++last;
		}
		if (last != lights.begin() + shadow_slots) {
			std::stable_partition(first, last, [&](const Point_light& l) {
				return std::any_of(previous.begin(), previous.begin() + nprevious, [&](const auto& p) {
					const float dx = l.x + frame.world_x - p[0];
					const float dy = l.y + frame.world_y - p[1];
					const float dz = l.z - p[2];
					return dx * dx + dy * dy + dz * dz < 9.0f;
				});
			});
		}
	}

	// Rain and snow, if out in them.
	float rain   = 0;
	float snow   = 0;
	float gale    = 0;
	bool  clouds  = false;
	bool  fog     = false;
	bool  thunder = false;
	effects->for_each_effect([&](const Special_effect& effect) {
		clouds  = clouds || effect.is_clouds();
		fog     = fog || effect.is_fog();
		thunder = thunder || effect.is_thunder();
		gale    = std::max(gale, effect.gale());
		float      amount;
		const int  kind = effect.precipitation(amount);
		float&     dest = kind == 1 ? rain : snow;
		if (kind != 0) {
			dest = std::max(dest, amount);
		}
	});
	if (!frame.hd_weather) {    // The original sprites show instead.
		rain = snow = 0;
	}
	// The ground outside goes on getting wet or snowed on while the Avatar
	// is indoors or underground; only the falling rain and snow are hidden.
	const float fall_rain = rain;
	const float fall_snow = snow;
	if (seasons) {
		rain = std::max(rain, sky.rain);
		snow = std::max(snow, sky.snow);
	}
	// (Indoors it still rains outside, round the house: the shaders keep
	// it off the rooms under the roof.  Not underground.)
	if (in_dungeon) {
		rain = snow = 0;
	}
	frame.rain = frame.hd_weather ? rain : 0;
	frame.snow = frame.hd_weather ? snow : 0;

	// Sample neighbouring weather even on a dry tile. Fix the sample
	// grid to the world so the shower stays put as the party walks.
	auto& showers = frame.showers;
	if (in_dungeon || !frame.hd_weather || !main_actor) {
		showers = {};
	} else {
		const Tile_coord at = main_actor->get_tile();
		constexpr int stride = 32;
		const int ox = (at.tx / stride - 1) * stride;
		const int oy = (at.ty / stride - 1) * stride;
		const int minute = clock->get_total_minutes();
		if (!seasons || climate.quiet) {
			showers.peak = showers.spacing = 0;
		} else if (!showers.spacing || showers.minute != minute || showers.x != ox * c_tilesize || showers.y != oy * c_tilesize) {
			showers.minute  = minute;
			showers.x       = float(ox * c_tilesize);
			showers.y       = float(oy * c_tilesize);
			showers.spacing = float(stride * c_tilesize);
			showers.peak    = 0;
			for (int y = 0; y < 4; ++y) {
				for (int x = 0; x < 4; ++x) {
					const int tx = (ox + x * stride + c_num_tiles) % c_num_tiles;
					const int ty = (oy + y * stride + c_num_tiles) % c_num_tiles;
					float& value = showers.grid[y][x];
					value = Climate::sample(tx, ty, minute).rain;
					showers.peak = std::max(showers.peak, value);
				}
			}
		}
		// Scripted rain has no position. Start its leading edge upwind
		// once, then let it pass the Avatar independently of the camera.
		const float x = float(at.tx * c_tilesize + c_tilesize / 2);
		const float y = float(at.ty * c_tilesize + c_tilesize / 2);
		if (fall_rain > 0 && showers.amount == 0) {
			showers.front_x = x;
			showers.front_y = y;
			showers.age = 0;
			showers.initial_wetness = frame.wetness;
		} else if (fall_rain > 0) {
			showers.age = std::min(16.0f, showers.age + cloud_dt);
			if (std::abs(x - showers.front_x) + std::abs(y - showers.front_y) > 512) {
				showers.age = 16.0f;    // Teleported into an ongoing storm.
			}
		}
		showers.amount = fall_rain;
	}
	// (The game itself has no fog at night; the lighting keeps it.)
	const float fog_amount = std::max((fog || clock->is_foggy()) ? 1.0f : 0.0f, seasons ? sky.fog : 0.0f);
	frame.fog              = !in_dungeon && frame.hd_weather ? fog_amount : 0.0f;
	// Clouds' shadows: many when it's cloudy, a few on a fair day, or as
	// set; eased in and out.
	float cloud_target = clouds ? 1.0f : seasons ? 0.1f + 0.9f * sky.cloud : 0.35f;
	// Fireflies and butterflies keep to warm days and nights, not over snow.
	// (Without seasons: not on ground that is always snow and ice.)
	frame.insects = seasons ? std::clamp((sky.temp - 6.0f) / 4.0f, 0.0f, 1.0f) * (frame.snow_cover < 0.15f ? 1.0f : 0.0f)
							: frame.snow_cover < 0.15f && Frozen_ground(Game_window::get_instance()) < 0.15f ? 1.0f : 0.0f;
	switch (frame.cloud_mode) {
	case 1:
		cloud_target = 0;
		break;
	case 2:
		cloud_target = 0.35f;
		break;
	case 3:
		cloud_target = 1.0f;
		break;
	default:
		break;
	}
	if (in_dungeon || !frame.hd_weather) {
		cloud_target = 0;
	}
	frame.clouds += (cloud_target - frame.clouds) * ease;
	// Surfaces get wet in the rain and dry off slowly afterwards; snow
	// settles and melts (real-time seconds).
	static Uint64 last_ticks = SDL_GetTicks();
	const Uint64  now        = SDL_GetTicks();
	const float   dt         = std::min(float(now - last_ticks) / 1000.0f, 0.5f);
	last_ticks               = now;
	if (!frame.ground_held) {
		frame.fx_wetness    = std::clamp(frame.fx_wetness + dt * (fall_rain > 0.05f ? 0.25f * fall_rain : -0.01f), 0.0f, 1.0f);
		frame.fx_snow_cover = std::clamp(frame.fx_snow_cover + dt * (fall_snow > 0.05f ? 0.03f * fall_snow : -0.006f), 0.0f, 1.0f);
		const float k = 1.0f - std::exp(-dt / 1.5f);
		if (seasons) {    // The ground as the days' weather has left it; eased, for going somewhere else.
			frame.wetness += (std::max(frame.fx_wetness, climate.ground().wet) - frame.wetness) * k;
			frame.snow_cover += (std::max(frame.fx_snow_cover, climate.ground().snow) - frame.snow_cover) * k;
		} else {
			frame.wetness    = frame.fx_wetness;
			frame.snow_cover = frame.fx_snow_cover;
		}
		// Puddles frozen over: only with the seasons, which know the frosts.
		frame.ice += ((seasons ? climate.ground().ice : 0.0f) - frame.ice) * k;
	}
	// The wind: a gale as the weather has it (or a blizzard the game's
	// scripts or the test window started), or as set by hand.  Eased (it
	// gets up and dies down over some seconds), and summed for what it
	// blows along.  (None underground.)
	if (seasons) {
		gale = std::max(gale, sky.gale);
	}
	if (!frame.hd_weather || in_dungeon) {
		gale = 0;
	}
	if (frame.gale_held >= 0) {
		gale = frame.gale_held;
	}
	frame.gale += (gale - frame.gale) * (1.0f - std::exp(-dt / 4.0f));
	frame.gale_drift += frame.gale * dt;
	// The trees: rain comes on a wind that tosses them, a thunderstorm on
	// one that's nearly a gale.  (Theirs alone: what else goes by the wind
	// keeps to the breeze and the gale.)
	float blow = gale;
	if (frame.hd_weather && !in_dungeon) {
		const float storm = std::max(thunder && rain > 0.05f ? 1.0f : 0.0f, seasons ? sky.storm : 0.0f);
		blow              = std::max({blow, 0.9f * storm, 0.5f * std::clamp(rain / 0.3f, 0.0f, 1.0f), 0.25f * std::clamp(snow / 0.3f, 0.0f, 1.0f)});
	}
	frame.tree_wind += (blow - frame.tree_wind) * (1.0f - std::exp(-dt / 4.0f));
}

void Game_render::increment_bbox_index() {
	int  bbox_indices[] = {15, 0, 22, 38, 5, 64, 80, 94, -1};
	auto start          = bbox_indices;
	auto end            = bbox_indices + std::size(bbox_indices);

	size_t found = std::find(start, end, bbox_palindex) - start;

	if (found < std::size(bbox_indices)) {
		bbox_palindex = bbox_indices[(found + 1) % std::size(bbox_indices)];
	}
	Game_window::get_instance()->set_all_dirty();
}

/*
 *  Paint a rectangle in the window by pulling in vga chunks.
 */

void Game_window::paint(
		int x, int y, int w, int h    // Rectangle to cover.
) {
	auto perftimer = PerformanceTimer::GetScopedPerfTimer(__func__);

	if (!win->ready()) {
		return;
	}
	// This will adjust and clip the rectangle as appropriate, it may end up
	// bigger or smaller.  (With the lighting, the world's also painted into
	// a margin round the window that isn't shown, for shadows cast from just
	// off the screen.)
	const int margin = win->get_paint_margin();
	if (margin) {
		win->BeginPaintMargin(x, y, w, h);
	} else {
		win->BeginPaintIntoGuardBand(&x, &y, &w, &h);
	}
	int gx = x;
	int gy = y;
	int gw = w;
	int gh = h;
	if (!margin) {    // (With the margin, the rectangle's already fitted.)
		if (gx < 0) {
			gw += x;
			gx = 0;
		}
		if ((gx + gw) > get_width()) {
			gw = get_width() - gx;
		}
		if (gy < 0) {
			gh += gy;
			gy = 0;
		}
		if ((gy + gh) > get_height()) {
			gh = get_height() - gy;
		}
	}
	win->set_clip(gx, gy, gw, gh);    // Clip to this area.

	int light_sources = 0;

	// With the lighting, roofs hidden while inside go on the ceiling layer,
	// cleared here like the area being repainted.
	if (Image_buffer8* ceil = win->get_ceiling_buffer()) {
		ceil->set_clip(gx, gy, gw, gh);
		ceil->set_gstamp(Gbuf_stamp::constant(Gbuf::unlit_pixel));
		ceil->fill8(0, gw, gh, gx, gy);
	}
	// Glass things go on the glass layer; clear it like the area repainted.
	if (Image_buffer8* glass = win->get_glass_buffer()) {
		glass->set_clip(gx, gy, gw, gh);
		glass->fill8(255, gw, gh, gx, gy);
	}
	if (main_actor) {
		Tree_layer::get().begin_pass(this, gx, gy, gw, gh);
		light_sources = render->paint_map(gx, gy, gw, gh);
		paint_wildlife();
		Tree_layer::get().end_pass(this);
	} else {
		win->fill8(0);
	}

	// Draw sprites.  With the lighting, explosions and spells go on its
	// effects layer, cleared here like the area being repainted.
	Image_buffer8* fx = win->get_fx_buffer();
	if (fx) {
		fx->set_clip(gx, gy, gw, gh);
		fx->fill8(255, gw, gh, gx, gy);
	}
	effects->paint(fx);
	// (The margin's only for the world: the rest is painted in the window.)
	win->EndPaintMargin();

	win->set_clip(x, y, w, h);    // Clip to this area.
	// Fill black into unpainted regions.  (With the lighting's margin the
	// world's painted there, so it scrolls whole; the borders are covered on
	// the screen instead.)
	if (!margin) {
		const TileRect full = TileRect(x, y, w, h);
		auto           fill = [&](int fx, int fy, int fw, int fh) {
            const TileRect r = TileRect(fx, fy, fw, fh).intersect(full);
            if (r.w > 0 && r.h > 0) {
                win->fill8(pal->get_border_index(), r.w, r.h, r.x, r.y);
            }
		};
		if (y < 0) {
			fill(x, y, w, -y);    // Region above window
		}
		if (x < 0) {
			fill(x, 0, -x, get_height());    // Region left of window
		}
		if ((x + w) > get_width()) {
			fill(get_width(), 0, (x + w) - get_width(), get_height());    // Region right of window
		}
		if ((y + h) > get_height()) {
			fill(x, get_height(), w, (y + h) - get_height());    // below window
		}
	}

	Tactical::paint();
	gump_man->paint(false);
	if (dragging) {
		dragging->paint();    // Paint what user is dragging.
	}
	effects->paint_text();
	gump_man->paint(true);

	// Complete repaint?
	if (gx <= 0 && gy <= 0 && gx + gw >= get_width() && gy + gh >= get_height() && main_actor) {
		// Look for lights.
		Actor*    party[9];    // Get party, including Avatar.
		const int cnt           = get_party(party, 1);
		int       carried_light = 0;
		for (int i = 0; i < cnt; i++) {
			carried_light += Get_light_strength(party[i], main_actor, party[i]->get_light_source());
		}
		// Also check light spell.
		if (special_light && clock->get_total_minutes() > special_light) {
			// Just expired.
			special_light = 0;
			clock->set_palette();
		}
		// Set palette for lights.
		clock->set_light_source(carried_light + light_sources, in_dungeon);
	}

	win->EndPaintIntoGuardBand();
	win->EndPaintMargin();
	win->clear_clip();
}

/*
 *  Paint whole window.
 */
bool Game_window::paint_combat_overlay() { return Tactical::paint_overlay(); }

void Game_window::paint() {
	if (main_actor != nullptr) {
		map->read_map_data();    // Gather in all objs., etc.
	}
	set_all_dirty();
	paint_dirty();
}

void Game_window::lerp_reset() {
	scrolltx_lp = scrolltx_l;
	scrollty_lp = scrollty_l;
	scrolltx_l  = scrolltx;
	scrollty_l  = scrollty;
}

void Game_window::paint_lerped(int factor) {
	if (factor < 0) {
		factor = 0;
	}
	if (factor > 0x10000) {
		factor = 0x10000;
	}

	const int saved_scrolltx = scrolltx;
	const int saved_scrollty = scrollty;

	scrolltx = scrolltx_l;
	scrollty = scrollty_l;

	int dx = (scrolltx_lp - scrolltx);
	int dy = (scrollty_lp - scrollty);

	// wrap around fixing...
	while (dx < -c_num_tiles / 2) {
		dx += c_num_tiles;
	}
	while (dx > c_num_tiles / 2) {
		dx -= c_num_tiles;
	}
	while (dy < -c_num_tiles / 2) {
		dy += c_num_tiles;
	}
	while (dy > c_num_tiles / 2) {
		dy -= c_num_tiles;
	}

	// Only allow lerping to occur within say a 4 tile limit
	if (dx > -4 && dx < 4 && dy > -4 && dy < 4) {
		dx *= c_tilesize;
		dy *= c_tilesize;
		scrolltx *= c_tilesize;
		scrollty *= c_tilesize;

		scrolltx = scrolltx + (dx * (0x10000 - factor)) / 0x10000;
		scrollty = scrollty + (dy * (0x10000 - factor)) / 0x10000;

		dx = scrolltx % c_tilesize;
		dy = scrollty % c_tilesize;

		avposx_ld = scrolltx - saved_scrolltx * c_tilesize;
		avposy_ld = scrollty - saved_scrollty * c_tilesize;

		while (avposx_ld < -c_num_tiles * c_tilesize / 2) {
			avposx_ld += c_num_tiles * c_tilesize;
		}
		while (avposx_ld > c_num_tiles * c_tilesize / 2) {
			avposx_ld -= c_num_tiles * c_tilesize;
		}
		while (avposy_ld < -c_num_tiles * c_tilesize / 2) {
			avposy_ld += c_num_tiles * c_tilesize;
		}
		while (avposy_ld > c_num_tiles * c_tilesize / 2) {
			avposy_ld -= c_num_tiles * c_tilesize;
		}

		scrolltx = ((scrolltx / c_tilesize) + c_num_tiles) % c_num_tiles;
		scrollty = ((scrollty / c_tilesize) + c_num_tiles) % c_num_tiles;

		// printf ("f %05x %i-%i %i.%i\n", factor, scrolltx_lp, scrolltx_l,
		// scrolltx, dx);
	} else {
		dx = 0;
		dy = 0;
	}

	// Set pixel offset needed for lerping
	scrolltx_lo = dx;
	scrollty_lo = dy;

	paint();

	scrolltx    = saved_scrolltx;
	scrollty    = saved_scrollty;
	scrolltx_lo = scrollty_lo = 0;
	avposx_ld = avposy_ld = 0;
}

/*
 *  Sand- and earth-coloured palette entries (tan, orange, brown).  In a
 *  piece of ground that's water (a shore) or grass (its edge), those pixels
 *  are sand: so a shore's sand isn't flat like the water, nor the grass's
 *  edge shaded as grass, each tile a square.
 */

static const bool* Sandy_colours() {
	static bool                 sandy[256] = {};
	static const unsigned char* made_from  = nullptr;
	const unsigned char*        pal        = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (pal && pal != made_from) {
		for (int i = 0; i < 255; i++) {
			const int r = pal[3 * i];
			const int g = pal[3 * i + 1];
			const int b = pal[3 * i + 2];
			sandy[i]    = r >= g + 20 && g >= b + 15 && r >= 40;
		}
		made_from = pal;
	}
	return sandy;
}

/*
 *  Green palette entries.  In a piece of ground that's water (a river
 *  bank, a river's delta laid over the land), those pixels are grass: so
 *  the grass on it grows and is shaded as the grass round it, not cut off
 *  in a straight line where the piece begins.  (Not the sea's blues and
 *  teals.)
 */

static const bool* Grassy_colours() {
	static bool                 grassy[256] = {};
	static const unsigned char* made_from   = nullptr;
	const unsigned char*        pal         = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (pal && pal != made_from) {
		for (int i = 0; i < 255; i++) {
			const int r = pal[3 * i];
			const int g = pal[3 * i + 1];
			const int b = pal[3 * i + 2];
			grassy[i]   = g >= r + 12 && g >= b + 12;
		}
		made_from = pal;
	}
	return grassy;
}

/*
 *  The sea's palette entries (its deep blues, and the colours that cycle
 *  as its waves).  In a piece of snow or ice (a floe, an iceberg's foot),
 *  those pixels are the sea round it, painted into its art: they're water.
 *  (Not the snow's own blue shadows: those are paler.)
 */

static const bool* Sea_colours() {
	static bool                 sea[256]  = {};
	static const unsigned char* made_from = nullptr;
	const unsigned char*        pal       = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (pal && pal != made_from) {
		for (int i = 0; i < 255; i++) {
			const int r = pal[3 * i];
			const int g = pal[3 * i + 1];
			const int b = pal[3 * i + 2];
			// (Not the one pure blue: the snow's art has it too, in dots
			// and lines of deep shade, which came out as specks of water.)
			sea[i]      = (i >= 224 && i <= 231) || (b >= 150 && b <= 240 && r <= 40 && g <= 120 && b >= g + 60);
		}
		made_from = pal;
	}
	return sea;
}

/*
 *  The colours of the snow in Serpent Isle's art (its lilac ramp, and the
 *  white of its sparkles), by palette index: the snow lying on a
 *  mountain's rock (Hd_object_table::is_snowcap).
 */
static const bool* Snow_colours() {
	static bool                 snow[256] = {};
	static const unsigned char* made_from = nullptr;
	const unsigned char*        pal       = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (pal && pal != made_from) {
		for (int i = 0; i < 255; i++) {
			const int r = pal[3 * i];
			const int g = pal[3 * i + 1];
			const int b = pal[3 * i + 2];
			// (The rock's own greys go up to near white: not those.)
			snow[i]     = r == g && b >= 250 && r >= 50;
		}
		made_from = pal;
	}
	return snow;
}

/*
 *  Is there sea painted into this piece of snow or ice (a floe, the ice's
 *  edge), a good part of it?  A drift or a snowfield has the odd pixel of
 *  those blues too, as deep shade: alone, they aren't water (each came out
 *  as a blue-green speck in the snow).
 */
static bool Art_has_sea(int shapenum, int framenum, Shape_frame* frame) {
	static std::map<int, bool>  cache;
	static const bool*          made_from = nullptr;
	const bool*                 sea       = Sea_colours();
	static const unsigned char* made_pal  = nullptr;
	const unsigned char*        pal       = Game_window::get_instance()->get_win()->get_albedo_palette();
	if (sea != made_from || pal != made_pal) {
		cache.clear();
		made_from = sea;
		made_pal  = pal;
	}
	if (!frame) {
		return false;
	}
	const int key   = shapenum * 256 + framenum;
	const auto found = cache.find(key);
	if (found != cache.end()) {
		return found->second;
	}
	int count = 0;
	int all   = 0;
	if (!frame->is_rle()) {
		const unsigned char* data = frame->get_data();
		all                       = c_tilesize * c_tilesize;
		for (int i = 0; data && i < all; i++) {
			count += sea[data[i]] ? 1 : 0;
		}
	} else {
		const int     w = frame->get_width();
		const int     h = frame->get_height();
		Image_buffer8 a(w, h);
		Image_buffer8 b(w, h);
		a.fill8(0);
		b.fill8(255);
		frame->paint_rle(&a, frame->get_xleft(), frame->get_yabove());
		frame->paint_rle(&b, frame->get_xleft(), frame->get_yabove());
		const unsigned char* pa = a.get_bits();
		const unsigned char* pb = b.get_bits();
		const int            lw = int(a.get_line_width());
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				const unsigned char v = pa[size_t(y) * lw + x];
				if (v == pb[size_t(y) * lw + x]) {
					all++;
					count += sea[v] ? 1 : 0;
				}
			}
		}
	}
	const bool has = all > 0 && count * 16 >= all;
	cache[key]     = has;
	return has;
}

/*
 *  The flats of a chunk with the land raised (terrain.h, stage 2): a pixel
 *  at a time, each moved up the screen (up and to the left) by the land's
 *  height there.  That moves it along its diagonal of the screen, so each
 *  diagonal is drawn by itself, from the far end (north-west) to the near
 *  (south-east), the nearer over the farther; where the land falls away
 *  towards the viewer, a pixel is drawn down to where the next one starts,
 *  so the slope shows whole.  (The chunks sharing a diagonal are those to
 *  the east and south, painted after this one, as they're nearer.)  The
 *  surface data has the land's height and slope at each pixel.  Returns
 *  false if the chunk lies level at 0 (painted as ever).
 */
/*
 *  A raised chunk's flats as drawn (colour, surface and normal a pixel), in
 *  the chunk's own pixels from -top on (raised, the land moves them up and
 *  left by up to its height there): made once and copied out each time the
 *  chunk is painted, until the land, the flats' art (animated water), the
 *  shading or the palette changes.  (Made afresh for every dirty rectangle
 *  over the chunk, it took most of a frame while walking.)
 */
struct Raised_flats {
	static constexpr int G = c_tiles_per_chunk + 3;
	int                       cx = -1;
	int                       cy = -1;
	std::array<uint8, G * G>  grid{};
	std::vector<uint8>        art;    // The flats' rendered art, c_chunksize a row.
	float                     shade   = 0;
	const unsigned char*      palette = nullptr;
	int                       top     = 0;    // How far it reaches up and left of the chunk.
	int                       size    = 0;    // Its rows and columns (c_chunksize + top).
	std::vector<unsigned char> pix;
	std::vector<uint32>        surface;
	std::vector<uint32>        normal;
	std::vector<uint8>         drawn;
	uint64                     used = 0;
};

static bool Paint_raised_flats(
		Game_window* gwin, Map_chunk* olist, Image_buffer8* cflats, int cx, int cy, int xoff, int yoff) {
	constexpr int N = c_tiles_per_chunk;
	constexpr int C = c_chunksize;
	constexpr int G = N + 3;    // Corners -1..17 of the chunk's tiles.
	constexpr int W = C + 2;    // Pixels 0..129: the chunk's, and the next ones east and south.
	Terrain&      terrain = Terrain::get();
	std::array<uint8, G * G> grid;
	terrain.fill(cx * N - 1, cy * N - 1, G, G, grid.data(), G);
	if (std::all_of(grid.begin(), grid.end(), [](uint8 v) {
			return v == 0;
		})) {
		return false;
	}
	Image_buffer8*       ib      = gwin->get_win()->get_ib8();
	const unsigned char* src     = cflats->get_bits();
	const int            spitch  = int(cflats->get_line_width());
	const float          shade   = terrain.params().shading;
	const unsigned char* palette = gwin->get_win()->get_albedo_palette();
	// Copied out where it's to be painted (the clip).
	auto paint_out = [&](const Raised_flats& r) {
		int clx;
		int cly;
		int clw;
		int clh;
		ib->get_clip(clx, cly, clw, clh);
		const int x0 = std::max(0, clx - (xoff - r.top));
		const int y0 = std::max(0, cly - (yoff - r.top));
		const int x1 = std::min(r.size, clx + clw - (xoff - r.top));
		const int y1 = std::min(r.size, cly + clh - (yoff - r.top));
		for (int y = y0; y < y1; y++) {
			const size_t row = size_t(y) * r.size;
			for (int x = x0; x < x1; x++) {
				if (r.drawn[row + x]) {
					ib->put_ground8(
							r.pix[row + x], xoff - r.top + x, yoff - r.top + y, r.surface[row + x], r.normal[row + x]);
				}
			}
		}
	};
	static std::vector<Raised_flats> cache(48);
	static uint64                    uses = 0;
	Raised_flats*                    slot = nullptr;
	for (Raised_flats& r : cache) {
		if (r.cx == cx && r.cy == cy) {
			slot = &r;
			break;
		}
	}
	auto same_art = [&](const Raised_flats& r) {
		for (int y = 0; y < C; y++) {
			if (std::memcmp(&r.art[size_t(y) * C], src + size_t(y) * spitch, C) != 0) {
				return false;
			}
		}
		return true;
	};
	if (slot && slot->grid == grid && slot->shade == shade && slot->palette == palette && same_art(*slot)) {
		slot->used = ++uses;
		paint_out(*slot);
		return true;
	}
	if (!slot) {    // (The one used longest ago.)
		slot = &*std::min_element(cache.begin(), cache.end(), [](const Raised_flats& a, const Raised_flats& b) {
			return a.used < b.used;
		});
	}
	Raised_flats& out = *slot;
	out.cx            = cx;
	out.cy            = cy;
	out.grid          = grid;
	out.shade         = shade;
	out.palette       = palette;
	out.used          = ++uses;
	out.art.resize(size_t(C) * C);
	for (int y = 0; y < C; y++) {
		std::memcpy(&out.art[size_t(y) * C], src + size_t(y) * spitch, C);
	}
	out.top  = (*std::max_element(grid.begin(), grid.end()) + 3) / 4 + 1;
	out.size = C + out.top;
	const size_t cells = size_t(out.size) * out.size;
	out.pix.assign(cells, 0);
	out.surface.assign(cells, 0);
	out.normal.assign(cells, 0);
	out.drawn.assign(cells, 0);
	auto q = [&](int i, int j) {    // Quarter units, corner i, j of the chunk (-1..17).
		i = std::clamp(i, -1, N + 1);
		j = std::clamp(j, -1, N + 1);
		return float(grid[size_t((j + 1) * G + i + 1)]);
	};
	// The land at each pixel: height (world units) and slope (rise a pixel
	// east and south), between the corners round it.
	static std::vector<float> hz;
	static std::vector<float> sx;
	static std::vector<float> sy;
	hz.resize(size_t(W) * W);
	sx.resize(size_t(W) * W);
	sy.resize(size_t(W) * W);
	for (int py = 0; py < W; py++) {
		const int   j = std::min(py / c_tilesize, N);
		const float t = (float(py - j * c_tilesize) + 0.5f) / c_tilesize;
		for (int px = 0; px < W; px++) {
			const int   i = std::min(px / c_tilesize, N);
			const float u = (float(px - i * c_tilesize) + 0.5f) / c_tilesize;
			auto        mix = [u, t](float a, float b, float c, float d) {
                const float top    = a + (b - a) * u;
                const float bottom = c + (d - c) * u;
                return top + (bottom - top) * t;
			};
			auto gx = [&](int ci, int cj) {
				return (q(ci + 1, cj) - q(ci - 1, cj)) / (4.0f * 2 * c_tilesize);
			};
			auto gy = [&](int ci, int cj) {
				return (q(ci, cj + 1) - q(ci, cj - 1)) / (4.0f * 2 * c_tilesize);
			};
			const size_t k = size_t(py) * W + px;
			hz[k]          = 0.25f * mix(q(i, j), q(i + 1, j), q(i, j + 1), q(i + 1, j + 1));
			sx[k]          = mix(gx(i, j), gx(i + 1, j), gx(i, j + 1), gx(i + 1, j + 1));
			sy[k]          = mix(gy(i, j), gy(i + 1, j), gy(i, j + 1), gy(i + 1, j + 1));
		}
	}
	// What each tile is (as paint_chunk_flats marks it).
	Hd_object_table& table = Hd_object_table::get();
	uint32           value[N * N];
	uint32           glow[N * N];
	uint8            kind[N * N];    // 0 ground, 1 water, 2 grass, 3 snow.
	int              shape[N * N];
	for (int ty = 0; ty < N; ty++) {
		for (int tx = 0; tx < N; tx++) {
			const size_t  k    = size_t(ty * N + tx);
			const ShapeID flat = olist->get_flat(tx, ty);
			value[k]           = Gbuf::ground_pixel;
			glow[k]            = 0;
			kind[k]            = 0;
			shape[k]           = -1;
			if (flat.is_invalid()) {
				continue;
			}
			shape[k] = flat.get_shapenum();
			const Gbuf::Material m = table.material(flat.get_shapenum(), flat.get_framenum());
			if (m == Gbuf::Swamp || m == Gbuf::Water || flat.get_info().is_water()) {
				value[k] = Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, m == Gbuf::Swamp ? Gbuf::Swamp : Gbuf::Water);
				kind[k]  = m == Gbuf::Swamp ? 0 : 1;
			} else if (m == Gbuf::Grass || m == Gbuf::Sand || m == Gbuf::Track || m == Gbuf::Polished || m == Gbuf::Snow) {
				value[k] = Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, m);
				kind[k]  = m == Gbuf::Grass ? 2
						   : m == Gbuf::Snow && Art_has_sea(flat.get_shapenum(), flat.get_framenum(), flat.get_shape()) ? 3
																														 : 0;
			} else if (m == Gbuf::Void) {
				value[k] = Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Void);
				glow[k]  = (28u << 16) | (8u << 24);
			} else if (table.is_dusted(flat.get_shapenum())) {
				value[k] = Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Solid | Gbuf::Dusted);
			}
		}
	}
	const bool* sandy         = Sandy_colours();
	const bool* grassy        = Grassy_colours();
	const bool* sea           = Sea_colours();
	auto        with_material = [](uint32 v, uint8 m) {
		return (v & 0x00ffffffu) | (uint32(m) << 24);
	};
	for (int d = -(C - 1); d < C; d++) {    // Each diagonal (px - py = d), far end first.
		int px = std::max(d, 0);
		int py = px - d;
		for (; px < C && py < C; px++, py++) {
			const size_t k    = size_t(py) * W + px;
			const int    h    = int(std::lround(hz[k]));
			const int    next = int(std::lround(hz[k + W + 1]));
			const int    run  = std::max(1, 1 + h - next);    // (Down to where the next one starts.)
			const size_t tile = size_t((py / c_tilesize) * N + px / c_tilesize);
			const uint32 n    = Gbuf::pack_normal(-shade * sx[k], -shade * sy[k], 1.0f) | glow[tile];
			const unsigned char own = src[size_t(py) * spitch + px];
			for (int r = 0; r < run; r++) {
				// Drawn further down to fill the slope, grass and sand aren't
				// repeated (the ground looked combed towards the viewer: every
				// speck of the grass a streak) but take the grass or sand
				// beside them, across the slope, on one side or the other:
				// more of the same.  (Not a pebble or a flower in it, nor
				// from one: those stay whole.)
				int qx = px;
				int qy = py;
				if (r > 0 && (grassy[own] || sandy[own])) {
					uint32 v = uint32(cx * C + px) * 0x9E3779B1u ^ uint32(cy * C + py) * 0x85EBCA77u ^ uint32(r) * 0xC2B2AE3Du;
					v ^= v >> 15;
					const int side = (v & 1) ? r : -r;
					for (const int s : {side, -side}) {
						const int ax = px + s;
						const int ay = py - s;
						if (ax < 0 || ay < 0 || ax >= C || ay >= C
							|| shape[size_t((ay / c_tilesize) * N + ax / c_tilesize)] != shape[tile]) {
							continue;
						}
						const unsigned char beside = src[size_t(ay) * spitch + ax];
						if (grassy[own] ? grassy[beside] : sandy[beside]) {
							qx = ax;
							qy = ay;
							break;
						}
					}
				}
				const size_t        from = size_t((qy / c_tilesize) * N + qx / c_tilesize);
				const unsigned char pix  = src[size_t(qy) * spitch + qx];
				uint32              g    = value[from];
				if (kind[from] == 1) {    // (A shore's sand and grass.)
					g = sandy[pix] ? with_material(g, Gbuf::Sand) : grassy[pix] ? with_material(g, Gbuf::Grass) : g;
				} else if (kind[from] == 2 && sandy[pix]) {
					g = with_material(g, Gbuf::Sand);
				} else if (kind[from] == 3 && sea[pix]) {    // (The sea at the ice's edge.)
					g = with_material(g, Gbuf::Water);
				}
				const int z = std::clamp(h - r, 0, 255);
				const int x = out.top + px - h + r;
				const int y = out.top + py - h + r;
				if (x >= 0 && y >= 0 && x < out.size && y < out.size) {
					const size_t c = size_t(y) * out.size + x;
					out.pix[c]     = pix;
					out.surface[c] = (g & ~0xffu) | uint32(z);
					out.normal[c]  = n;
					out.drawn[c]   = 1;
				}
			}
		}
	}
	paint_out(out);
	return true;
}

/*
 *  A flat piece of ground drawn as an object (a patch of dirt, a big flat
 *  rock, a road's edge) with the land raised (terrain.h, stage 2): laid on
 *  the land a pixel at a time, as the flats are, not raised whole by the
 *  land under its middle.  (Raised whole, a big piece lay level across a
 *  slope: half buried, lit as in the land's shadow, and the pieces nearer
 *  the viewer, higher up the slope, were drawn over it.)  'x', 'y': where
 *  it's drawn raised whole.  Returns false if the land's level under it.
 */
static bool Paint_raised_flat_object(Game_window* gwin, Game_object* obj, int x, int y, const Gbuf_stamp& box) {
	Shape_frame* frame = obj->get_shape();
	if (!frame || !frame->is_rle()) {
		return false;
	}
	Terrain&  terrain = Terrain::get();
	const int raised  = terrain.under_object(obj);
	const int ux      = x + raised;    // Where it would be drawn on level land.
	const int uy      = y + raised;
	const int fw      = frame->get_xleft() + frame->get_xright() + 1;
	const int fh      = frame->get_yabove() + frame->get_ybelow() + 1;
	const int left    = ux - frame->get_xleft();    // Its top left on the screen, level.
	const int top     = uy - frame->get_yabove();
	const int wx      = gwin->get_view_px();
	const int wy      = gwin->get_view_py();
	// The land under it: the corners round it (and one more, for slopes).
	auto      tile    = [](int px) {
        return px >= 0 ? px / c_tilesize : -((-px + c_tilesize - 1) / c_tilesize);
	};
	const int                 tx0 = tile(left + wx) - 1;
	const int                 ty0 = tile(top + wy) - 1;
	const int                 gw  = tile(left + fw + wx) + 3 - tx0;
	const int                 gh  = tile(top + fh + wy) + 3 - ty0;
	static std::vector<uint8> grid;
	grid.resize(size_t(gw) * gh);
	terrain.fill(tx0, ty0, gw, gh, grid.data(), gw);
	if (std::all_of(grid.begin(), grid.end(), [](uint8 v) {
			return v == 0;
		})) {
		return false;
	}
	auto q = [&](int i, int j) {
		i = std::clamp(i, 0, gw - 1);
		j = std::clamp(j, 0, gh - 1);
		return float(grid[size_t(j) * gw + i]);
	};
	// Height (world units) and slope at screen pixel px, py of level land.
	auto land = [&](int px, int py, float& sx, float& sy) {
		const int   gx = px + wx;
		const int   gy = py + wy;
		const int   i  = tile(gx) - tx0;
		const int   j  = tile(gy) - ty0;
		const float u  = (float(gx - tile(gx) * c_tilesize) + 0.5f) / c_tilesize;
		const float t  = (float(gy - tile(gy) * c_tilesize) + 0.5f) / c_tilesize;
		auto        mix = [u, t](float a, float b, float c, float d) {
            const float upper = a + (b - a) * u;
            const float lower = c + (d - c) * u;
            return upper + (lower - upper) * t;
		};
		auto gxs = [&](int ci, int cj) {
			return (q(ci + 1, cj) - q(ci - 1, cj)) / (4.0f * 2 * c_tilesize);
		};
		auto gys = [&](int ci, int cj) {
			return (q(ci, cj + 1) - q(ci, cj - 1)) / (4.0f * 2 * c_tilesize);
		};
		sx = mix(gxs(i, j), gxs(i + 1, j), gxs(i, j + 1), gxs(i + 1, j + 1));
		sy = mix(gys(i, j), gys(i + 1, j), gys(i, j + 1), gys(i + 1, j + 1));
		return 0.25f * mix(q(i, j), q(i + 1, j), q(i, j + 1), q(i + 1, j + 1));
	};
	// Its art, twice over different backgrounds: where they differ, it's clear.
	static std::unique_ptr<Image_buffer8> art[2];
	static int                            art_w = 0;
	static int                            art_h = 0;
	if (fw > art_w || fh > art_h) {
		art_w = std::max(fw, art_w);
		art_h = std::max(fh, art_h);
		for (auto& a : art) {
			a = std::make_unique<Image_buffer8>(art_w, art_h);
		}
	}
	for (int k = 0; k < 2; k++) {
		art[k]->fill8(k == 0 ? 0 : 255);
		frame->paint_rle(art[k].get(), frame->get_xleft(), frame->get_yabove());
	}
	const unsigned char* a0    = art[0]->get_bits();
	const unsigned char* a1    = art[1]->get_bits();
	const int            apw   = int(art[0]->get_line_width());
	Image_buffer8*       ib    = gwin->get_win()->get_ib8();
	const float          shade = terrain.params().shading;
	// (Ground, now lying on the land as the flats do: snow settles on its
	// slopes as on theirs.)
	// (Not rocks and the like: they stay what they are on level land, not
	// ground; in the material view they turned to ground on the slopes.)
	const uint8 kind   = box.material & 15;
	const bool  ground = kind == Gbuf::Sand || kind == Gbuf::Grass || kind == Gbuf::Track || kind == Gbuf::Swamp
						|| kind == Gbuf::Water || kind == Gbuf::Snow;
	const uint32 value = Gbuf::pack(
			0, 0, uint8((box.flags & ~Gbuf::Face_mask) | Gbuf::Face_top | (ground ? Gbuf::Ground : 0)), box.material);
	// (A floe: the sea in its art is water.)
	const bool*  sea       = kind == Gbuf::Snow && Art_has_sea(obj->get_shapenum(), obj->get_framenum(), frame) ? Sea_colours()
																												   : nullptr;
	const uint32 sea_value = Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Water);
	// The two scratch images hold raw RLE values. On translucent shapes
	// the high indices are transforms of the ground, not palette colours
	// (Black Gate's blood uses 251, which otherwise cycles yellow).
	auto*      shapes = Shape_manager::get_instance();
	const bool translucent = obj->is_translucent() && !obj->get_palette_transform();
	const int  first = translucent ? 255 - int(shapes->get_xforms_cnt()) : 255;
	for (int d = -(fh - 1); d < fw; d++) {
		const int start = std::max(d, 0);
		const int end   = std::min(fw, fh + d);
		// On a rising slope several pixels can project to one spot.
		// For translucency visit the nearest first and tint it only once.
		int limit = fw;
		for (int k = start; k < end; k++) {
			const int i = translucent ? end - 1 - (k - start) : k;
			const int j = i - d;
			const unsigned char p0 = a0[size_t(j) * apw + i];
			if (p0 != a1[size_t(j) * apw + i]) {
				continue;    // Clear.
			}
			float     sx;
			float     sy;
			float     nx;
			float     ny;
			const int h    = int(std::lround(land(left + i, top + j, sx, sy)));
			const int next = int(std::lround(land(left + i + 1, top + j + 1, nx, ny)));
			int run = std::max(1, 1 + h - next);
			if (translucent) {
				run   = std::min(run, limit - (i - h));
				limit = std::min(limit, i - h);
			}
			const uint32 n = Gbuf::pack_normal(-shade * sx, -shade * sy, 1.0f);
			for (int r = 0; r < run; r++) {
				const int dx = left + i - h + r;
				const int dy = top + j - h + r;
				if (p0 >= first && p0 < 255) {
					// As in paint_rle_translucent, keep the surface underneath.
					ib->fill_hline_translucent8(p0, 1, dx, dy, shapes->get_xform(p0 - first));
					continue;
				}
				const int z = std::clamp(h - r, 0, 255);
				ib->put_ground8(
						p0, dx, dy,
						((sea && sea[p0] ? sea_value : value) & ~0xffffu) | uint32(z) | (uint32(z) << 8), n);
			}
		}
	}
	return true;
}

/*
 *  A piece of a mountain range with the land raised (terrain.h, stage 2),
 *  where the land it's drawn over isn't level (water or a town near the
 *  range holds it down there; the foothills fall away behind it): its art
 *  laid on the land a pixel at a time, as the ground is, each pixel moved
 *  up the screen by the land's height where it's drawn, as the ground
 *  under it is.  So the range, its pieces and the ground round it move as
 *  one picture, whatever the land does.  Raised whole, by the land's
 *  average under it, a piece near water stood lower than the next one
 *  further in: an open seam between them and another along its foot, the
 *  black ground kept under a range showing through.  (Nor by the land
 *  under the point of the rock each pixel shows, by the piece's box: the
 *  art doesn't keep to its box, one piece's reaching over the next one's
 *  ground, and where the land was steep they still came apart.)  'x', 'y':
 *  where it's drawn raised whole.  Returns false if the land's level where
 *  it's drawn (drawn whole, as ever).
 */
static bool Paint_raised_range_object(Game_window* gwin, Game_object* obj, int x, int y) {
	Terrain& terrain = Terrain::get();
	if (!terrain.laid(obj)) {
		return false;
	}
	Shape_frame* frame  = obj->get_shape();
	const int    raised = terrain.under_object(obj);
	const int    ux     = x + raised;    // Where it would be drawn on level land.
	const int    uy     = y + raised;
	const int    fw     = frame->get_width();
	const int    fh     = frame->get_height();
	const int    left   = ux - frame->get_xleft();    // Its top left on the screen, level.
	const int    top    = uy - frame->get_yabove();
	const int    wx     = gwin->get_view_px();
	const int    wy     = gwin->get_view_py();
	// The land it's drawn over: the corners round its art.  (As
	// Game_window::get_shape_rect has it, for where it's drawn.)
	auto tile = [](int px) {
		return px >= 0 ? px / c_tilesize : -((-px + c_tilesize - 1) / c_tilesize);
	};
	static std::vector<uint8> grid;
	int                       tx0;
	int                       ty0;
	int                       gw;
	int                       gh;
	int                       least;
	int                       most;
	terrain.span_px(left + wx, top + wy, left + fw + wx, top + fh + wy, least, most, &grid, &tx0, &ty0, &gw, &gh);
	if (least == most && raised == least
		&& *std::min_element(grid.begin(), grid.end()) == *std::max_element(grid.begin(), grid.end())) {
		return false;
	}
	// Height (world units) of the land at screen pixel px, py of level land
	// (between the corners round it, as the raised ground has it).
	auto land = [&](int px, int py) {
		const int    gx    = px + wx;
		const int    gy    = py + wy;
		const int    i     = std::clamp(tile(gx) - tx0, 0, gw - 2);
		const int    j     = std::clamp(tile(gy) - ty0, 0, gh - 2);
		const float  u     = (float(gx - tile(gx) * c_tilesize) + 0.5f) / c_tilesize;
		const float  v     = (float(gy - tile(gy) * c_tilesize) + 0.5f) / c_tilesize;
		const uint8* q     = &grid[size_t(j) * gw + i];
		const float  upper = float(q[0]) + (float(q[1]) - float(q[0])) * u;
		const float  lower = float(q[gw]) + (float(q[gw + 1]) - float(q[gw])) * u;
		return int(std::lround(0.25f * (upper + (lower - upper) * v)));
	};
	// Its art, twice over different backgrounds: where they differ, it's clear.
	static std::unique_ptr<Image_buffer8> art[2];
	static int                            art_w = 0;
	static int                            art_h = 0;
	if (fw > art_w || fh > art_h) {
		art_w = std::max(fw, art_w);
		art_h = std::max(fh, art_h);
		for (auto& a : art) {
			a = std::make_unique<Image_buffer8>(art_w, art_h);
		}
	}
	for (int k = 0; k < 2; k++) {
		art[k]->fill8(k == 0 ? 0 : 255);
		frame->paint_rle(art[k].get(), frame->get_xleft(), frame->get_yabove());
	}
	const unsigned char* a0  = art[0]->get_bits();
	const unsigned char* a1  = art[1]->get_bits();
	const int            apw = int(art[0]->get_line_width());
	Image_buffer8*       ib  = gwin->get_win()->get_ib8();
	// Lit as it is on level land (its box, there), that much higher.
	const Gbuf_stamp box = Object_stamp(obj, ux, uy, false);
	// (Only what can land in what's being painted: a pixel's moved by no
	// more than the land's highest there.)
	int clx;
	int cly;
	int clw;
	int clh;
	ib->get_clip(clx, cly, clw, clh);
	for (int d = -(fh - 1); d < fw; d++) {    // Each diagonal, far end first (as Paint_raised_flats).
		int  i     = std::max(d, 0);
		int  j     = i - d;
		int  ahead = 0;        // The land at this pixel, if the last one looked ahead.
		bool known = false;
		for (; i < fw && j < fh; i++, j++) {
			const int sx = left + i;
			const int sy = top + j;
			if (sx < clx || sy < cly || sx - most >= clx + clw || sy - most >= cly + clh) {
				known = false;
				continue;
			}
			const unsigned char p0 = a0[size_t(j) * apw + i];
			if (p0 != a1[size_t(j) * apw + i]) {
				known = false;
				continue;    // Clear.
			}
			const int h    = known ? ahead : land(sx, sy);
			const int next = land(sx + 1, sy + 1);
			ahead          = next;
			known          = true;
			const int run  = std::max(1, 1 + h - next);    // (Down to where the next one starts.)
			uint32    g;
			uint32    n;
			box.stamp(&g, &n, sx, sy, 1);
			for (int r = 0; r < run; r++) {
				const uint32 front = uint32(std::clamp(int(g & 0xff) + h - r, 0, 255));
				const uint32 back  = uint32(std::clamp(int((g >> 8) & 0xff) + h - r, 0, 255));
				ib->put_ground8(p0, sx - h + r, sy - h + r, (g & ~0xffffu) | front | (back << 8), n);
			}
		}
	}
	return true;
}

/*
 *  Paint the flat (non-rle) shapes in a chunk.
 */

void Game_render::paint_chunk_flats(
		int cx, int cy,       // Chunk coords (0 - 12*16).
		int xoff, int yoff    // Pixel offset of top-of-screen.
) {
	Game_window* gwin  = Game_window::get_instance();
	Map_chunk*   olist = gwin->map->get_chunk(cx, cy);
	// Paint flat tiles.
	Image_buffer8* cflats = olist->get_rendered_flats();
	if (cflats && Terrain::get().raised() && gwin->win->get_ib8()->get_gbuffer()
		&& Paint_raised_flats(gwin, olist, cflats, cx, cy, xoff, yoff)) {    // (The land raised: terrain.h.)
		return;
	}
	if (cflats) {
		Image_buffer8*   ib   = gwin->win->get_ib8();
		const Gbuf_stamp prev = ib->set_gstamp(Gbuf_stamp::constant(Gbuf::ground_pixel));
		gwin->win->copy8(cflats->get_bits(), c_chunksize, c_chunksize, xoff, yoff);
		if (ib->get_gbuffer()) {    // Mark the water and swamp tiles.
			const Gbuf_stamp water = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Water));
			const Gbuf_stamp swamp = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Swamp));
			const Gbuf_stamp grass = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Grass));
			// The starry void: stars shine by themselves, twinkling (glow kind 8).
			const Gbuf_stamp space = Gbuf_stamp::constant(
					Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Void), Gbuf::up_normal | (28u << 16) | (8u << 24));
			const Gbuf_stamp sand  = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Sand));
			const Gbuf_stamp track = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Track));
			const Gbuf_stamp shiny = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Polished));
			const Gbuf_stamp dusty = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Solid | Gbuf::Dusted));
			const Gbuf_stamp snow  = Gbuf_stamp::constant(Gbuf::pack(0, 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Snow));
			const bool* sandy  = Sandy_colours();
			const bool* grassy = Grassy_colours();
			for (int ty = 0; ty < c_tiles_per_chunk; ty++) {
				for (int tx = 0; tx < c_tiles_per_chunk; tx++) {
					const ShapeID flat = olist->get_flat(tx, ty);
					if (flat.is_invalid()) {
						continue;
					}
					const Gbuf::Material m = Hd_object_table::get().material(flat.get_shapenum(), flat.get_framenum());
					const int px = xoff + tx * c_tilesize;
					const int py = yoff + ty * c_tilesize;
					if (m == Gbuf::Swamp || m == Gbuf::Water || flat.get_info().is_water()) {
						ib->set_gstamp(m == Gbuf::Swamp ? swamp : water);
						ib->gstamp_rect(px, py, c_tilesize, c_tilesize);
						if (m != Gbuf::Swamp) {
							ib->gmaterial_where(px, py, c_tilesize, c_tilesize, sandy, Gbuf::Water, Gbuf::Sand);
							ib->gmaterial_where(px, py, c_tilesize, c_tilesize, grassy, Gbuf::Water, Gbuf::Grass);
						}
					} else if (m == Gbuf::Grass || m == Gbuf::Sand || m == Gbuf::Track || m == Gbuf::Void || m == Gbuf::Polished) {
						ib->set_gstamp(m == Gbuf::Grass   ? grass
									   : m == Gbuf::Sand  ? sand
									   : m == Gbuf::Track ? track
									   : m == Gbuf::Void  ? space
														  : shiny);
						ib->gstamp_rect(px, py, c_tilesize, c_tilesize);
						if (m == Gbuf::Grass) {
							ib->gmaterial_where(px, py, c_tilesize, c_tilesize, sandy, Gbuf::Grass, Gbuf::Sand);
						}
					} else if (m == Gbuf::Snow) {    // (And the sea at the ice's edge.)
						ib->set_gstamp(snow);
						ib->gstamp_rect(px, py, c_tilesize, c_tilesize);
						if (Art_has_sea(flat.get_shapenum(), flat.get_framenum(), flat.get_shape())) {
							ib->gmaterial_where(px, py, c_tilesize, c_tilesize, Sea_colours(), Gbuf::Snow, Gbuf::Water);
						}
					} else if (Hd_object_table::get().is_dusted(flat.get_shapenum())) {
						ib->set_gstamp(dusty);
						ib->gstamp_rect(px, py, c_tilesize, c_tilesize);
					}
				}
			}
		}
		ib->set_gstamp(prev);
	}
}

/*
 *  Paint the flat RLE (terrain) shapes in a chunk.
 */

// Original surf frames move the coastline on their own clock. In HD water
// use a stable boundary, so the shader's incoming wave controls the wash.
// Do not change the object's frame or animation state: classic water still
// uses it, and saving the game must not record a rendering choice.  But keep
// its animator running, as paint() would: it plays the surf's splashing.
static bool Paint_hd_surf(Game_object* obj, int x, int y) {
	Game_window* gwin = Game_window::get_instance();
	Image_buffer8* ib = gwin->get_win()->get_ib8();
	if (!gwin->is_hd_lighting_on() || Light_frame::get().classic() || !Light_frame::get().hd_water || !ib->get_gbuffer()
		|| !Hd_object_table::get().is_surf(obj->get_shapenum())) {
		return false;
	}
	ShapeID coast(obj->get_shapenum(), obj->get_framenum() & 32, SF_SHAPES_VGA);
	const Shape_frame* frame = coast.get_shape();
	if (!frame) {
		return false;
	}
	obj->keep_animating();
	Gbuf_stamp coast_stamp = ib->get_gstamp();
	coast_stamp.material |= Gbuf::Coastal;
	const Gbuf_stamp previous = ib->set_gstamp(coast_stamp);
	coast.paint_shape(x, y);
	const TileRect r = gwin->get_shape_rect(frame, x, y);
	ib->gmaterial_where(r.x, r.y, r.w, r.h, Sandy_colours(), Gbuf::Water, Gbuf::Sand, Gbuf::Ground);
	ib->gmaterial_where(r.x, r.y, r.w, r.h, Grassy_colours(), Gbuf::Water, Gbuf::Grass, Gbuf::Ground);
	ib->set_gstamp(previous);
	return true;
}

// Serpent Isle's lava edges include a strip of rock (palette 118-129).
// Keep the painted bank solid, including where two edge pieces overlap.
static void Lava_bank(Image_buffer8* ib, const TileRect& r) {
	static const auto bank = [] {
		std::array<bool, 256> ramp{};
		std::fill_n(ramp.begin() + 118, 12, true);
		return ramp;
	}();
	ib->gmaterial_where(r.x, r.y, r.w, r.h, bank.data(), Gbuf::Lava, Gbuf::Solid, 0, 0xf0);
}

void Game_render::paint_chunk_flat_rles(
		int cx, int cy,       // Chunk coords (0 - 12*16).
		int xoff, int yoff    // Pixel offset of top-of-screen.
) {
	ignore_unused_variable_warning(xoff, yoff);
	Game_window*         gwin  = Game_window::get_instance();
	Map_chunk*           olist = gwin->map->get_chunk(cx, cy);
	Flat_object_iterator next(olist);    // Do flat RLE objects.
	Game_object*         obj;
	Image_buffer8*       ib = gwin->win->get_ib8();
	const bool hd_look = gwin->shows_hd_weather();
	while ((obj = next.get_next()) != nullptr) {
		if (hd_look && Hd_object_table::get().is_hidden(obj->get_shapenum())) {
			obj->keep_animating();
			continue;
		}
		int x;
		int y;
		gwin->get_shape_location(obj, x, y);
		const Gbuf_stamp prev = ib->set_gstamp(Object_stamp(obj, x, y, obj->get_lift() != 0 || Terrain::get().raised()));
		if (Paint_hd_surf(obj, x, y)) {
			ib->set_gstamp(prev);
			continue;
		}
		// (Laid on the raised land a pixel at a time: terrain.h.)
		if (Terrain::get().raised() && obj->get_lift() == 0 && ib->get_gbuffer()
			&& Paint_raised_flat_object(gwin, obj, x, y, ib->get_gstamp())) {
			obj->keep_animating();
			ib->set_gstamp(prev);
			continue;
		}
		obj->paint();
		if (ib->get_gstamp().material == Gbuf::Water && ib->get_gbuffer()) {    // (A shore: its sand and grass.)
			const TileRect r = gwin->get_shape_rect(obj);
			ib->gmaterial_where(r.x, r.y, r.w, r.h, Sandy_colours(), Gbuf::Water, Gbuf::Sand, Gbuf::Ground);
			ib->gmaterial_where(r.x, r.y, r.w, r.h, Grassy_colours(), Gbuf::Water, Gbuf::Grass, Gbuf::Ground);
		} else if (ib->get_gbuffer() && (ib->get_gstamp().material & 0x0f) == Gbuf::Lava) {
			Lava_bank(ib, gwin->get_shape_rect(obj));
		} else if (ib->get_gstamp().material == Gbuf::Snow && ib->get_gbuffer()
				   && Art_has_sea(obj->get_shapenum(), obj->get_framenum(), obj->get_shape())) {    // (A floe: the sea in its art.)
			const TileRect r = gwin->get_shape_rect(obj);
			ib->gmaterial_where(r.x, r.y, r.w, r.h, Sea_colours(), Gbuf::Snow, Gbuf::Water);
		}
		ib->set_gstamp(prev);
	}
}

/*
 *  Paint a chunk's objects, left-to-right, top-to-bottom.
 *
 *  Output: # light sources found.
 */

int Game_render::paint_chunk_objects(
		int cx, int cy    // Chunk coords (0 - 12*16).
) {
	Game_object*      obj;
	Game_window*      gwin          = Game_window::get_instance();
	Map_chunk*        olist         = gwin->map->get_chunk(cx, cy);
	int               light_sources = 0;    // Also check for light sources.
	Main_actor* const main_actor    = gwin->get_main_actor();
	if (main_actor != nullptr) {
		const auto& lights = gwin->is_in_dungeon() ? olist->get_dungeon_lights() : olist->get_non_dungeon_lights();
		for (const auto& light_obj : lights) {
			const Shape_info& info = light_obj->get_info();
			if (info.get_object_light(light_obj->get_framenum()) > 0) {
				// Count light sources.
				light_sources += get_light_strength(light_obj, main_actor);
			}
		}
	}
	if (Terrain::get().needs_sort(cx, cy)) {
		olist->sort_again();    // (The land under it moved.)
	}
	skip = gwin->get_render_skip_lift();
	Nonflat_object_iterator next(olist);

	while ((obj = next.get_next()) != nullptr) {
		if (obj->render_seq != render_seq) {
			paint_object(obj);
		}
	}

	skip = 255;    // Back to a safe #.
	return light_sources;
}

std::vector<Game_object*>* Game_render::paint_log      = nullptr;
int                        Game_render::circles        = 0;
int                        Game_render::biggest_circle = 0;
bool                       Game_render::plain_order    = false;

namespace {
	// (Game_object::order_index of one that's been painted.)
	constexpr uint32 order_done = 0xffffffffu;
}    // namespace

/*
 *  Render an object after first rendering any that it depends on.
 *
 *  What's to be painted before what (each object's dependencies: the
 *  painter's sort, Game_object::compare) isn't always an order: A before B
 *  before C before A happens, most where art reaches past its box (trees).
 *  Going down the dependencies and painting each object once all of its own
 *  are painted, as Exult did, such a circle was cut wherever it was come
 *  into first, and that changed with what else was in view (someone walking
 *  by is ordered against one of them, and leads the painter to it first):
 *  the same three plants painted in a different order from one step to the
 *  next, swapping places.  So the circles are found (the objects that are
 *  each to be painted before another of them, round and round: Tarjan's
 *  strongly connected components, which come out dependencies first, as
 *  wanted) and each painted in an order of its own that only depends on
 *  what's in it (paint_group).
 */

void Game_render::paint_object(Game_object* obj) {
	const int lift = obj->get_lift();
	if (lift >= skip) {
		// Hidden (a roof over the Avatar's head): the lighting still needs
		// to know it's there.
		Game_window*   gwin = Game_window::get_instance();
		Image_buffer8* ceil = gwin->get_win()->get_ceiling_buffer();
		obj->order_index    = order_done;    // (Nothing waits for it.)
		if (ceil && obj->render_seq != render_seq) {
			obj->render_seq = render_seq;
			int x;
			int y;
			gwin->get_shape_location(obj, x, y);
			int cx;
			int cy;
			int cw;
			int ch;
			gwin->get_win()->get_ib8()->get_clip(cx, cy, cw, ch);
			ceil->set_clip(cx, cy, cw, ch);
			ceil->set_gstamp(Object_stamp(obj, x, y));
			Image_buffer8* prev = gwin->push_render_target(ceil);
			obj->paint();
			gwin->pop_render_target(prev);
		}
		return;
	}
	if (plain_order) {
		obj->render_seq  = render_seq;
		obj->order_index = order_done;
		for (auto* dep : obj->get_dependencies()) {
			if (dep && dep->render_seq != render_seq) {
				paint_object(dep);
			}
		}
		paint_one(obj);
		return;
	}
	obj->render_seq  = render_seq;
	obj->order_index = order_next++;
	obj->order_low   = obj->order_index;    // The earliest come to that it's (round about) to be painted after.
	order_stack.push_back(obj);
	const Game_object::Game_object_set& deps = obj->get_dependencies();
	for (auto* dep : deps) {
		if (!dep) {
			continue;
		}
		if (dep->render_seq != render_seq) {
			paint_object(dep);
			if (dep->order_index != order_done) {
				obj->order_low = std::min(obj->order_low, dep->order_low);
			}
		} else if (dep->order_index != order_done) {    // (Still waiting: a circle.)
			obj->order_low = std::min(obj->order_low, dep->order_index);
		}
	}
	if (obj->order_low != obj->order_index) {
		return;    // Part of a circle begun earlier: painted with it.
	}
	// Everything come to since is in a circle with this one.
	size_t first = order_stack.size() - 1;
	while (order_stack[first] != obj) {
		first--;
	}
	if (first + 1 == order_stack.size()) {    // By itself, as nearly all are.
		order_stack.pop_back();
		obj->order_index = order_done;
		paint_one(obj);
		return;
	}
	paint_group(first);
	const std::vector<Game_object*> group(order_stack.begin() + first, order_stack.end());
	order_stack.resize(first);
	for (Game_object* each : group) {
		each->order_index = order_done;
	}
	for (Game_object* each : group) {
		paint_one(each);
	}
}

namespace {
	// One of a circle of objects to be put in order (paint_group).
	struct Order_member {
		Game_object* obj;
		int          x0, x1, y0, y1, ztop;    // Its box (tiles, lifts), as Ordering_info has it.
		int          tz, shape, frame;
		bool         person;    // (Moves about: an actor.)
		int          waits;     // How many to be painted before it aren't yet.
		bool         out;

		// The lowest first, then the one furthest north (as two side by
		// side are ordered).
		auto key() const {
			return std::make_tuple(ztop, y1, x1, tz, shape, frame);
		}
	};

	// Side by side across the view, one to the north-east of the other, and
	// ordered only as such (Game_object::compare: its last rule, and two as
	// tall on the same level with their boxes overlapping)?
	inline bool Order_beside(const Order_member& a, const Order_member& b) {
		if ((a.x1 < b.x0 && a.y0 > b.y1) || (a.x0 > b.x1 && a.y1 < b.y0)) {
			return true;
		}
		if (a.tz != b.tz || a.ztop != b.ztop || a.ztop < a.tz || a.x1 < b.x0 || b.x1 < a.x0 || a.y1 < b.y0 || b.y1 < a.y0) {
			return false;
		}
		// (As Compare_ranges has which is 'less'.)
		auto less = [](int from1, int to1, int from2, int to2) {
			return from1 != from2 ? (from1 < from2 ? -1 : 1) : to1 < to2 ? 1 : to1 > to2 ? -1 : 0;
		};
		return less(a.x0, a.x1, b.x0, b.x1) * less(a.y0, a.y1, b.y0, b.y1) < 0;
	}

	// Is b to be painted before a?
	inline bool Order_after(const Order_member& a, const Order_member& b) {
		return a.obj->get_dependencies().count(b.obj) != 0;
	}

	/*
	 *  Put a circle of objects (each to be painted before another of them)
	 *  in the order to paint them.  Not all of what the sort wants can be
	 *  had, so which is given up is chosen, the same way whatever the
	 *  painter came to first:
	 *    - two side by side across the view (the taller second: its top, a
	 *      tree's crown, over the other) give way to the rest (what's
	 *      nearer the viewer second: a bush in front of a trunk);
	 *    - of those free to be painted next, the lowest goes first, then
	 *      the one furthest north (as two side by side are ordered);
	 *    - where the rest are themselves a circle, the lowest of them.
	 */
	void Order_circle(std::vector<Order_member>& group) {
		const size_t count = group.size();
		std::stable_sort(group.begin(), group.end(), [](const Order_member& a, const Order_member& b) {
			return a.key() < b.key();
		});
		constexpr size_t most = 256;    // (Past that, as sorted: the rest costs the square of it.)
		if (count < 2 || count > most) {
			return;
		}
		// Is b to be painted before a, and not only as two side by side?
		auto after = [](const Order_member& a, const Order_member& b) {
			return !Order_beside(a, b) && Order_after(a, b);
		};
		for (size_t i = 0; i < count; i++) {
			group[i].waits = 0;
			group[i].out   = false;
			for (size_t j = 0; j < count; j++) {
				if (i != j && after(group[i], group[j])) {
					group[i].waits++;
				}
			}
		}
		std::vector<Order_member> sorted;
		sorted.reserve(count);
		while (sorted.size() < count) {
			size_t pick = count;
			for (size_t i = 0; i < count; i++) {
				if (!group[i].out && (group[i].waits == 0 || pick == count)) {
					pick = i;
					if (group[i].waits == 0) {
						break;
					}
				}
			}
			group[pick].out = true;
			sorted.push_back(group[pick]);
			for (size_t i = 0; i < count; i++) {
				if (!group[i].out && after(group[i], group[pick])) {
					group[i].waits--;
				}
			}
		}
		group.swap(sorted);
	}
}    // namespace

/*
 *  The objects on order_stack from 'first' on are a circle (each is to be
 *  painted before another of them): put them in the order to paint them
 *  (Order_circle).
 *
 *  With people among them, the scenery keeps the order it has without them:
 *  someone walking through a ring of plants is to be painted after one and
 *  before another, which joins plants in a circle that weren't, or widens
 *  theirs, and put in order all together two ferns swapped as he passed.
 *  So what of the scenery is a circle by itself is ordered by itself, as
 *  when nobody's there, the rest of it as the sort has it, and the people
 *  are fitted in: giving up first being painted before or after what's
 *  only beside them, then what's in front of or behind them.
 */

void Game_render::paint_group(size_t first) {
	static std::vector<Order_member> group;
	group.clear();
	const size_t count  = order_stack.size() - first;
	size_t       people = 0;
	for (size_t i = first; i < order_stack.size(); i++) {
		Game_object*      obj   = order_stack[i];
		const Tile_coord  t     = Game_window::get_instance()->get_sort_tile(obj);    // (As Ordering_info has it.)
		const Shape_info& info  = obj->get_info();
		const int         frame = obj->get_framenum();
		const bool        who   = obj->as_actor() != nullptr;
		people += who;
		group.push_back({obj, t.tx - info.get_3d_xtiles(frame) + 1, t.tx, t.ty - info.get_3d_ytiles(frame) + 1, t.ty,
						 t.tz + info.get_3d_height() - 1, t.tz, obj->get_shapenum(), frame, who, 0, false});
	}
	circles++;
	biggest_circle = std::max(biggest_circle, int(count));
	constexpr size_t most = 64;    // (Scenery and people apart: no more than this.)
	if (!people || count > most) {
		Order_circle(group);
		for (size_t i = 0; i < count; i++) {
			order_stack[first + i] = group[i].obj;
		}
		return;
	}
	// What of the scenery is to be painted before what (bit j of 'before[i]':
	// j before i), straight and then by way of others.
	uint64 before[most] = {};
	for (size_t i = 0; i < count; i++) {
		for (size_t j = 0; j < count; j++) {
			if (i != j && !group[i].person && !group[j].person && Order_after(group[i], group[j])) {
				before[i] |= uint64(1) << j;
			}
		}
	}
	for (size_t k = 0; k < count; k++) {
		for (size_t i = 0; i < count; i++) {
			if (before[i] >> k & 1) {
				before[i] |= before[k];
			}
		}
	}
	// The units to order: each person, and the scenery by circles of its
	// own (mostly of one).
	int unit_of[most];
	std::vector<std::vector<Order_member>> units;
	for (size_t i = 0; i < count; i++) {
		unit_of[i] = -1;
		if (!group[i].person) {
			for (size_t j = 0; j < i; j++) {
				if (!group[j].person && (before[i] >> j & 1) && (before[j] >> i & 1)) {
					unit_of[i] = unit_of[j];
					break;
				}
			}
		}
		if (unit_of[i] < 0) {
			unit_of[i] = int(units.size());
			units.emplace_back();
		}
		units[unit_of[i]].push_back(group[i]);
	}
	const size_t nunits = units.size();
	// How one unit waits for another: 3 scenery for scenery (as the sort has
	// it: always), 2 with a person, in front or behind, 1 a person and
	// what's beside them.
	std::vector<unsigned char> waits(nunits * nunits, 0);
	for (size_t i = 0; i < count; i++) {
		for (size_t j = 0; j < count; j++) {
			if (unit_of[i] == unit_of[j] || !Order_after(group[i], group[j])) {
				continue;
			}
			const unsigned char kind = !group[i].person && !group[j].person ? 3 : Order_beside(group[i], group[j]) ? 1 : 2;
			unsigned char&      w    = waits[unit_of[i] * nunits + unit_of[j]];
			w                        = std::max(w, kind);
		}
	}
	// Each unit in its own order, and the units by their lowest.
	std::vector<size_t> by_key(nunits);
	for (size_t u = 0; u < nunits; u++) {
		Order_circle(units[u]);
		by_key[u] = u;
	}
	auto lowest = [&](size_t u) {
		auto low = units[u][0].key();
		for (const Order_member& m : units[u]) {
			low = std::min(low, m.key());
		}
		return low;
	};
	std::stable_sort(by_key.begin(), by_key.end(), [&](size_t a, size_t b) {
		return lowest(a) < lowest(b);
	});
	std::vector<bool> out(nunits, false);
	size_t            at = 0;
	for (size_t done = 0; done < nunits; done++) {
		// The first that waits for nothing; failing that for nothing but
		// what's beside a person; then only for people; then any.
		size_t pick = nunits;
		for (int least = 1; least <= 4 && pick == nunits; least++) {
			for (const size_t u : by_key) {
				if (out[u]) {
					continue;
				}
				bool free = true;
				for (size_t v = 0; v < nunits && free; v++) {
					free = out[v] || waits[u * nunits + v] < least;
				}
				if (free) {
					pick = u;
					break;
				}
			}
		}
		out[pick] = true;
		for (const Order_member& m : units[pick]) {
			order_stack[first + at++] = m.obj;
		}
	}
}

/*
 *  Paint an object, by itself.
 */

void Game_render::paint_one(Game_object* obj) {
	if (paint_log) {
		paint_log->push_back(obj);
	}
	int bbox_x, bbox_y;
	Game_window::get_instance()->get_shape_location(obj, bbox_x, bbox_y);

	// paint bbox back
	if (bbox_palindex != -1) {
		obj->get_info().paint_bbox(
				bbox_x, bbox_y, obj->get_framenum(), Game_window::get_instance()->get_win()->get_ib8(), bbox_palindex, 2);
	}
	// Finally, paint this one, recording its box for the lighting.  (Unless
	// the lighting draws it in its own way.)
	if (Game_window::get_instance()->shows_hd_weather() && Hd_object_table::get().is_hidden(obj->get_shapenum())) {
		obj->keep_animating();
		return;
	}
	// Glass goes on the glass layer, leaving what's behind it in view.
	if (Image_buffer8* glass = Game_window::get_instance()->get_win()->get_glass_buffer();
		glass && Light_frame::get().enabled && Hd_object_table::get().is_glass(obj->get_shapenum())) {
		Game_window* gwin = Game_window::get_instance();
		int          cx;
		int          cy;
		int          cw;
		int          ch;
		gwin->get_win()->get_ib8()->get_clip(cx, cy, cw, ch);
		glass->set_clip(cx, cy, cw, ch);
		Image_buffer8* prev = gwin->push_render_target(glass);
		obj->paint();
		gwin->pop_render_target(prev);
		return;
	}
	Image_buffer8*   ib    = Game_window::get_instance()->get_win()->get_ib8();
	const Gbuf_stamp stamp = Object_stamp(obj, bbox_x, bbox_y);
	// Trees go onto a sheet of their own, for the lighting to draw swaying
	// (treelayer.h), leaving what's behind them in the picture.
	if (stamp.mode == Gbuf_stamp::Box && (stamp.flags & Gbuf::Actor) == 0
		&& ((stamp.material & 15) == Gbuf::Forest || Hd_object_table::get().finish(obj->get_shapenum()) == Hd_object_table::Brush)
		&& Tree_layer::get().paint(Game_window::get_instance(), obj, bbox_x, bbox_y, stamp)) {
		obj->keep_animating();
		if (bbox_palindex != -1) {
			obj->get_info().paint_bbox(bbox_x, bbox_y, obj->get_framenum(), ib, bbox_palindex, 1);
		}
		return;
	}
	const Gbuf_stamp prev = ib->set_gstamp(stamp);
	if (Paint_hd_surf(obj, bbox_x, bbox_y)) {
		// (Drawn.)
	} else if (ib->get_gbuffer()
			   && Paint_raised_range_object(Game_window::get_instance(), obj, bbox_x, bbox_y)) {
		obj->keep_animating();    // (A range's piece, laid on the raised land: terrain.h.)
	} else if (ib->get_gbuffer() && Terrain::get().raised() && obj->get_lift() == 0 && !obj->as_actor()
			   && Hd_object_table::get().is_patch(obj->get_shapenum(), obj->get_framenum())
			   && Paint_raised_flat_object(Game_window::get_instance(), obj, bbox_x, bbox_y, stamp)) {
		obj->keep_animating();    // (A patch of the ground: laid on it a pixel at a time, as the flat pieces are.)
	} else {
		obj->paint();
	}
	// (A mountain's top with snow on it: the snow in its art is snow.)
	if (ib->get_gbuffer() && (stamp.material & 0x0f) == Gbuf::Stone && Hd_object_table::get().is_snowcap(obj->get_shapenum())) {
		const TileRect r = Game_window::get_instance()->get_shape_rect(obj);
		ib->gmaterial_where(r.x, r.y, r.w, r.h, Snow_colours(), Gbuf::Stone, Gbuf::Snow, 0, 0xf0);
	} else if (ib->get_gbuffer() && (stamp.material & 0x0f) == Gbuf::Lava) {
		Lava_bank(ib, Game_window::get_instance()->get_shape_rect(obj));
	}
	ib->set_gstamp(prev);
	// paint bbox front
	if (bbox_palindex != -1) {
		obj->get_info().paint_bbox(
				bbox_x, bbox_y, obj->get_framenum(), Game_window::get_instance()->get_win()->get_ib8(), bbox_palindex, 1);
	}
}

/*
 *  Paint 'dirty' rectangle.
 */

void Game_window::paint_dirty() {
	// (Where the camera and the Avatar were when last painted, for timing
	// measurements: world pixels and screen pixels.)
	painted_cam_x = scrolltx * c_tilesize + scrolltx_lo;
	painted_cam_y = scrollty * c_tilesize + scrollty_lo;
	if (main_actor) {
		get_shape_location(main_actor, painted_av_x, painted_av_y);
	}
	effects->update_dirty_text();

	const Uint64 t0 = SDL_GetPerformanceCounter();
	Tree_layer::get().sync(this);
	std::vector<TileRect> rects;
	rects.swap(dirty_rects);    // (Painting could add new ones.)
	for (TileRect r : rects) {
		// (A swaying tree comes a little way out of its place: what's
		// painted next to one is told it's there.)
		if (win->get_tree_tracking()) {
			r.enlarge(Tree_layer::reach);
		}
		TileRect box = clip_to_paint(r);
		if (box.w > 0 && box.h > 0) {
			paint(box);
		}
	}
	clear_dirty();
	prof_paint = int((SDL_GetPerformanceCounter() - t0) * 1000000 / SDL_GetPerformanceFrequency());
}

/*
 *  Dungeon Blacking
 *
 *  This is really simple. If there is a dungeon roof over our head we
 *  black out every tile on screen that doens't have a roof at the height
 *  of the roof that is directly over our head. The tiles are blacked out
 *  at the height of the the roof.
 *
 *  I've done some simple optimizations. Generally all the blackness will
 *  cover entire chunks. So, instead of drawing each tile individually, I
 *  work out home many tiles in a row that need to be blacked out, and then
 *  black them all out at the same time.
 */

void Game_render::paint_blackness(int start_chunkx, int start_chunky, int stop_chunkx, int stop_chunky, int index) {
	Game_window* gwin = Game_window::get_instance();
	// Calculate the offset due to the lift (4x the lift).
	const int off = gwin->in_dungeon << 2;
	// Round an ice cave (Serpent Isle) it's the pale colour of ice, not
	// black: the snow and ice the cave lies in.  Lit as that, at the height
	// of the cave's roof; left as a flat colour it glared, the brightest
	// thing in view beside the dark cave.
	Image_buffer8*   ib   = gwin->get_win()->get_ib8();
	const bool       ice  = index != 0 && ib->get_gbuffer();
	const Gbuf_stamp prev = ib->get_gstamp();
	if (ice) {
		ib->set_gstamp(Gbuf_stamp::constant(Gbuf::pack(std::min(off, 255), 0, Gbuf::Face_top | Gbuf::Ground, Gbuf::Snow)));
	}
	auto fill = [&](int w, int h, int x, int y) {
		gwin->win->fill8(index, w, h, x, y);
		if (ice) {
			ib->gstamp_rect(x, y, w, h);
		}
	};

	// For each chunk that might be renderable
	for (int cy = start_chunky; cy != stop_chunky; cy = INCR_CHUNK(cy)) {
		for (int cx = start_chunkx; cx != stop_chunkx; cx = INCR_CHUNK(cx)) {
			// Coord of the left edge
			const int xoff = Figure_screen_offset(cx, gwin->scrolltx) - off - gwin->get_scrolltx_lo();
			// Coord of the top edge
			int y = Figure_screen_offset(cy, gwin->scrollty) - off - gwin->get_scrollty_lo();

			// Need the chunk cache (needs to be setup!)
			Map_chunk* mc = gwin->map->get_chunk(cx, cy);
			if (!mc->has_dungeon()) {
				fill(c_tilesize * c_tiles_per_chunk, c_tilesize * c_tiles_per_chunk, xoff, y);
				continue;
			}
			// For each line in the chunk
			for (int tiley = 0; tiley < c_tiles_per_chunk; tiley++) {
				// Start and width of the area to black out
				int x = xoff;
				int w = 0;

				// For each tile in the line
				for (int tilex = 0; tilex < c_tiles_per_chunk; tilex++) {
					// If the tile is blocked by 'roof'
					if (!mc->is_dungeon(tilex, tiley)) {
						// Add to the width of the area
						w += c_tilesize;
					}
					// If not blocked and have area,
					else if (w) {
						// Draw blackness
						fill(w, c_tilesize, x, y);

						// Set the start of the area to the next tile
						x += w + c_tilesize;

						// Clear the width
						w = 0;
					}
					// Not blocked, and no area
					else {
						// Increment the start of the area to the next tile
						x += c_tilesize;
					}
				}

				// If we have an area, paint it.
				if (w) {
					fill(w, c_tilesize, x, y);
				}

				// Increment the y coord for the next line
				y += c_tilesize;
			}
		}
	}
	ib->set_gstamp(prev);
}
