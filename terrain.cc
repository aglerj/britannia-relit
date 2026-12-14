/*
 *  terrain.cc - Relief for the lighting (see terrain.h).
 *
 *  Copyright (C) 2026 Britannia Relit. Distributed under the GNU GPL, version 2
 *  or later, like Exult.
 */

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "terrain.h"

#include "actors.h"
#include "barge.h"
#include "chunks.h"
#include "exult_constants.h"
#include "gamemap.h"
#include "gamewin.h"
#include "hdlights.h"
#include "iregobjs.h"
#include "lightrender.h"
#include "objiter.h"
#include "objs.h"
#include "shapeinf.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <unordered_set>
#include <string>
#include <vector>

namespace {
	constexpr int N = c_tiles_per_chunk;    // Tiles (and corners) per chunk side.
	// The window a chunk's heights are made from: it and the chunks round
	// it, so anything up to a chunk away is taken into account.
	constexpr int Win     = 3 * N;      // Tiles.
	constexpr int Corners = Win + 1;    // Corners.
	// How far (tiles) distances are looked for: the window reaches a chunk
	// beyond every corner of the middle one, so nearer than this is found
	// from every chunk alike (and their edges agree).
	constexpr float Far = 15.5f;

	enum Tile_kind : uint8 {
		Open     = 0,
		Water    = 1,    // Water, swamp, the void: kept level.
		Built    = 2,    // Buildings, walls, roofs, paved ground: kept level round them.
		Mountain = 4,    // The land climbs to them.
		Desert   = 8,    // Desert ground (hd_lights.txt 'dunes'): dunes deep in it.
		Roofed   = 16,   // A house footprint, even where it meets a cliff.
		RockEdge = 32    // Temporary, until all the neighbours of the rock are known.
	};

	int Wrap(int t) {
		return (t % c_num_tiles + c_num_tiles) % c_num_tiles;
	}

	int Wrap_chunk(int c) {
		return (c % c_num_chunks + c_num_chunks) % c_num_chunks;
	}

	float Smoothstep(float a, float b, float x) {
		if (b <= a) {
			return x < a ? 0.0f : 1.0f;
		}
		const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	float Smootherstep(float a, float b, float x) {
		if (b <= a) {
			return x < a ? 0.0f : 1.0f;
		}
		const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
		return t * t * t * (t * (6.0f * t - 15.0f) + 10.0f);
	}

	// 0-1, the same for the same lattice point, octave and map.
	float Lattice(int ix, int iy, int octave, int map) {
		uint32 h = uint32(ix) * 0x8da6b343u ^ uint32(iy) * 0xd8163841u ^ uint32(octave) * 0xcb1ab31fu
				   ^ uint32(map + 1) * 0x9e3779b9u;
		h ^= h >> 15;
		h *= 0x2c1b3c6du;
		h ^= h >> 12;
		h *= 0x297a2d39u;
		h ^= h >> 15;
		return float(h & 0xffffff) / float(0xffffff);
	}

	// Smooth noise, 0-1, at corner x, y, with lattice points 'cell' tiles
	// apart (dividing the world's width, so it wraps round as the world does).
	float Value_noise(float x, float y, int cell, int octave, int map) {
		const int   period = std::max(c_num_tiles / cell, 1);
		const float fx     = x / float(cell);
		const float fy     = y / float(cell);
		const int   ix     = int(std::floor(fx));
		const int   iy     = int(std::floor(fy));
		const float ux     = Smootherstep(0.0f, 1.0f, fx - float(ix));
		const float uy     = Smootherstep(0.0f, 1.0f, fy - float(iy));
		auto        at     = [&](int i, int j) {
            return Lattice(((ix + i) % period + period) % period, ((iy + j) % period + period) % period, octave, map);
		};
		const float a = at(0, 0) + (at(1, 0) - at(0, 0)) * ux;
		const float b = at(0, 1) + (at(1, 1) - at(0, 1)) * ux;
		return a + (b - a) * uy;
	}

	// Distance (corners) from each corner of a Corners x Corners grid to the
	// nearest one marked (0 there, 1e10 elsewhere), squared: Felzenszwalb
	// and Huttenlocher's exact transform, a row and then a column at a time.
	void Distances_1d(const double* f, double* d, int n) {
		constexpr double         inf = 1e20;
		std::array<int, Corners>        v;
		std::array<double, Corners + 1> z;
		int                             k = 0;
		v[0]                              = 0;
		z[0]                              = -inf;
		z[1]                              = inf;
		auto cross                        = [&](int q, int p) {
            return ((f[q] + double(q) * q) - (f[p] + double(p) * p)) / double(2 * q - 2 * p);
		};
		for (int q = 1; q < n; q++) {
			double s = cross(q, v[size_t(k)]);
			while (s <= z[size_t(k)]) {
				k--;
				s = cross(q, v[size_t(k)]);
			}
			k++;
			v[size_t(k)]     = q;
			z[size_t(k)]     = s;
			z[size_t(k + 1)] = inf;
		}
		k = 0;
		for (int q = 0; q < n; q++) {
			while (z[size_t(k + 1)] < double(q)) {
				k++;
			}
			const int p = v[size_t(k)];
			d[q]        = double(q - p) * (q - p) + f[p];
		}
	}

	void Distances(std::vector<double>& d) {
		std::array<double, Corners> f;
		std::array<double, Corners> out;
		for (int y = 0; y < Corners; y++) {
			for (int x = 0; x < Corners; x++) {
				f[size_t(x)] = d[size_t(y * Corners + x)];
			}
			Distances_1d(f.data(), out.data(), Corners);
			for (int x = 0; x < Corners; x++) {
				d[size_t(y * Corners + x)] = out[size_t(x)];
			}
		}
		for (int x = 0; x < Corners; x++) {
			for (int y = 0; y < Corners; y++) {
				f[size_t(y)] = d[size_t(y * Corners + x)];
			}
			Distances_1d(f.data(), out.data(), Corners);
			for (int y = 0; y < Corners; y++) {
				d[size_t(y * Corners + x)] = out[size_t(y)];
			}
		}
	}

	// What kind of ground a static object makes the tiles under it.
	uint8 Kind_of(const Game_object* obj, Hd_object_table& table) {
		const Shape_info&    info  = obj->get_info();
		const int            shape = obj->get_shapenum();
		const Gbuf::Material m     = table.material(shape, obj->get_framenum());
		// (Mountain ranges: 'joined' in hd_lights.txt for Black Gate; in
		// both games built pieces that are stone.)
		if (table.is_joined(shape) || (info.get_shape_class() == Shape_info::building && m == Gbuf::Stone)) {
			return Mountain;
		}
		if ((info.is_water() && info.get_3d_height() == 0) || m == Gbuf::Water || m == Gbuf::Swamp || m == Gbuf::Void) {
			return info.get_3d_height() == 0 ? Water : Open;
		}
		// (Trees, bushes, rocks and pieces of ground are never buildings.)
		if (m == Gbuf::Forest || m == Gbuf::Organic || m == Gbuf::Stone || m == Gbuf::Grass || m == Gbuf::Sand
			|| m == Gbuf::Track) {
			return Open;
		}
		if (m == Gbuf::Roof) {
			return Built | Roofed;
		}
		if (m == Gbuf::Cave || info.get_shape_class() == Shape_info::building) {
			return Built;
		}
		// Walls, gates, fences, wells: tall solid things (not trees, bushes
		// or rocks).
		if (info.get_3d_height() >= 2 && m == Gbuf::Solid) {
			return Built;
		}
		return Open;
	}
}    // namespace


namespace {
	// The middle chunk's tiles built on (1), from the kinds of tile in the
	// window round it (Terrain::classify): roofs, plus built tiles away from mountains
	// (what's built right at one is a dungeon's walls in the rock, or a cave
	// mouth's, not a building; held level, every range and its foothills were
	// flattened): no corner of it within 1.5 tiles of a corner touching the
	// rock.
	void Built_from(const uint8* kinds, uint8* out) {
		auto rock = [kinds](int x, int y) {    // Does corner x, y touch a mountain tile?
			for (int dy = -1; dy <= 0; dy++) {
				for (int dx = -1; dx <= 0; dx++) {
					const int tx = x + dx;
					const int ty = y + dy;
					if (tx >= 0 && ty >= 0 && tx < Win && ty < Win && (kinds[size_t(ty * Win + tx)] & Mountain)) {
						return true;
					}
				}
			}
			return false;
		};
		// (Corners N-1 to 2N+1 of the window, those near the middle chunk's.)
		constexpr int                  M = N + 3;
		std::array<bool, size_t(M * M)> by_rock{};
		for (int y = 0; y < M; y++) {
			for (int x = 0; x < M; x++) {
				by_rock[size_t(y * M + x)] = rock(N - 1 + x, N - 1 + y);
			}
		}
		for (int y = 0; y < N; y++) {
			for (int x = 0; x < N; x++) {
				const uint8 kind = kinds[size_t((N + y) * Win + N + x)];
				// A roof identifies a real building even beside a cave mouth.
				// Keep its whole floor on one terrace (the House of Games).
				if (kind & Roofed) {
					out[size_t(y * N + x)] = 1;
					continue;
				}
				bool built = (kind & Built) != 0;
				// (Its corners are x..x+1, y..y+1; those within 1.5 of one,
				// x-1..x+2, y-1..y+2: in 'by_rock', +1.)
				for (int cy = y; cy <= y + 3 && built; cy++) {
					for (int cx = x; cx <= x + 3 && built; cx++) {
						built = !by_rock[size_t(cy * M + cx)];
					}
				}
				out[size_t(y * N + x)] = built ? 1 : 0;
			}
		}
	}
}

Terrain& Terrain::get() {
	static Terrain terrain;
	return terrain;
}

float Terrain::scale() const {
	constexpr float scales[4] = {0.0f, 0.5f, 1.0f, 1.5f};
	return scales[std::clamp(cur_level, 0, 3)];
}

void Terrain::sync() {
	Game_window* gwin  = Game_window::get_instance();
	const int    level = std::clamp(Light_frame::get().terrain_level, 0, 3);
	const int    num   = gwin->get_map() ? gwin->get_map()->get_num() : 0;
	if (level != cur_level || num != map_num) {
		cur_level = level;
		map_num   = num;
		invalidate();
	}
	read_count     = reads();
	const bool was = on;
	on = level > 0 && gwin->is_hd_lighting_on() && gwin->get_win()->has_hd_lighting() && !gwin->is_in_dungeon()
		 && gwin->get_map() != nullptr;
	if (on != was) {
		changes++;
	}
}

void Terrain::invalidate() {
	changes++;
	chunks.clear();
	settles.clear();
	raws.clear();
	builts.clear();
	site_of.clear();
	sites.clear();
	last_key   = ~uint64(0);
	last_chunk = nullptr;
}

uint64 Terrain::key_of(int cx, int cy) const {
	return (uint64(uint32(map_num)) << 32) | uint64(Wrap_chunk(cy) * c_num_chunks + Wrap_chunk(cx));
}

const Terrain::Chunk_heights& Terrain::chunk(int cx, int cy) {
	cx               = Wrap_chunk(cx);
	cy               = Wrap_chunk(cy);
	const uint64 key = key_of(cx, cy);
	if (key == last_key && last_chunk && last_chunk->complete) {
		return *last_chunk;
	}
	auto it = chunks.find(key);
	// (Made before the map round it was read in: made again whenever more of
	// it is, till it's whole.  Made from wrong heights, as if what's in the
	// missing chunks weren't there, it could stand a chunk's height above or
	// below the next for a second or two after a jump.  Made again every
	// second instead, those at the edge of what's read in cost a few ms a
	// second for nothing.)  This one is capped from its own and the chunks
	// west, north and north-west of it, each settled from the land round it.
	if (it == chunks.end() || (!it->second.complete && read_count != it->second.seen)) {
		if (chunks.size() > 4096) {
			chunks.clear();
		}
		Chunk_heights c;
		const uint64  start = SDL_GetPerformanceCounter();
		cap(cx, cy, c);
		making += double(SDL_GetPerformanceCounter() - start) * 1000.0 / double(SDL_GetPerformanceFrequency());
		c.seen = read_count;
		if (it != chunks.end() && std::memcmp(c.q, it->second.q, sizeof(c.q)) != 0) {
			// Moved: what stands on it and next to it (which can read its
			// corners) is to be sorted again.
			for (int j = -1; j <= 1; j++) {
				for (int i = -1; i <= 1; i++) {
					sorted.erase(Wrap_chunk(cy + j) * c_num_chunks + Wrap_chunk(cx + i));
				}
			}
		}
		chunks[key] = c;
		it          = chunks.find(key);
	}
	last_key   = key;
	last_chunk = &it->second;
	return it->second;
}

const Terrain::Chunk_heights& Terrain::settled(int cx, int cy) {
	const uint64 key = key_of(cx, cy);
	auto         it  = settles.find(key);
	// (As in chunk().)
	if (it == settles.end() || (!it->second.complete && read_count != it->second.seen)) {
		if (settles.size() > 4096) {
			settles.clear();
		}
		Chunk_heights c;
		settle(Wrap_chunk(cx), Wrap_chunk(cy), c);
		c.seen       = read_count;
		settles[key] = c;
		it           = settles.find(key);
	}
	return it->second;
}

const Terrain::Raw_heights& Terrain::raw(int cx, int cy) {
	const uint64 key = key_of(cx, cy);
	auto         it  = raws.find(key);
	// (As in chunk(), but made again only when more of the map it's made
	// from is read in: the chunks round it, which classify() reads.  Made
	// again whenever any of the map was, the chunks at the edge of what's
	// read in were made again a few times after a jump, most of the cost.)
	if (it != raws.end() && it->second.complete) {
		return it->second;
	}
	const uint64 local = local_reads(cx, cy);
	if (it == raws.end() || local != it->second.seen) {
		if (raws.size() > 4096) {
			raws.clear();
		}
		Raw_heights& c = raws[key];
		make(Wrap_chunk(cx), Wrap_chunk(cy), c);
		c.seen = local;
		it     = raws.find(key);
	}
	return it->second;
}

const Terrain::Built_tiles& Terrain::built_of(int cx, int cy) {
	const uint64 key = key_of(cx, cy);
	auto         it  = builts.find(key);
	// (As in raw().)
	if (it != builts.end() && it->second.complete) {
		return it->second;
	}
	const uint64 local = local_reads(cx, cy);
	if (it == builts.end() || local != it->second.seen) {
		if (builts.size() > 8192) {
			builts.clear();
		}
		Built_tiles& b = builts[key];
		// (As its land was made with, if that's been: mostly it has, the
		// search for a site starting from land being made.)
		if (auto r = raws.find(key); r != raws.end() && r->second.seen == local) {
			std::copy_n(r->second.built, N * N, b.built);
			b.complete = r->second.complete;
		} else {
			std::array<uint8, Win * Win> kinds;
			b.complete = classify(Wrap_chunk(cx), Wrap_chunk(cy), kinds.data());
			Built_from(kinds.data(), b.built);
		}
		b.seen = local;
		it     = builts.find(key);
	}
	return it->second;
}

uint64 Terrain::local_reads(int cx, int cy) const {
	// (The chunks classify() reads.)
	Game_map* map   = Game_window::get_instance()->get_map();
	uint64    local = 0;
	for (int j = -1; j <= 2; j++) {
		for (int i = -1; i <= 2; i++) {
			local = (local << 1) | (map->is_chunk_read(Wrap_chunk(cx + i), Wrap_chunk(cy + j)) ? 1 : 0);
		}
	}
	return local;
}

bool Terrain::needs_sort(int cx, int cy) {
	if (raised()) {
		ever_raised = true;
	} else if (!ever_raised) {
		return false;    // (As read in: never drawn anywhere else.)
	}
	auto [it, added] = sorted.try_emplace(cy * c_num_chunks + cx, changes);
	if (!added && it->second == changes) {
		return false;
	}
	it->second = changes;
	return true;
}

uint64 Terrain::reads() const {
	Game_map* map = Game_window::get_instance()->get_map();
	uint64    h   = 1469598103934665603ull;
	if (!map) {
		return 0;
	}
	for (int sy = 0; sy < c_num_schunks; sy++) {
		for (int sx = 0; sx < c_num_schunks; sx++) {
			h = (h ^ (map->is_chunk_read(sx * c_chunks_per_schunk, sy * c_chunks_per_schunk) ? 2 : 1)) * 1099511628211ull;
		}
	}
	return h;
}

/*
 *  Raised, the land is drawn up the screen by its height: where it rises
 *  towards the viewer (east and south together) by a tile's width a tile,
 *  45 degrees along the line of sight, it faces away and hides what lies
 *  on it.  So no corner is let rise more than 'diag' above the one to its
 *  north-west, nor more than 'side' above the one to its west or north:
 *  the land is only ever lowered, from where it climbs too steeply towards
 *  the viewer on.  (The bold level made such slopes in places; normal
 *  hardly any.)  Worked out over this chunk and the chunks west and north
 *  of it, as made, so every chunk comes to the same heights at its edges:
 *  how far a cap reaches is the highest the land goes over the smallest
 *  rise, under a chunk.
 */

void Terrain::cap(int cx, int cy, Chunk_heights& out) {
	constexpr int diag = 6 * 4;    // Quarter units: three quarters of a tile's width a tile.
	constexpr int side = 7 * 4;
	static_assert(255 / std::min(diag, side) < N, "A cap reaching further than a chunk.");
	constexpr int W = 2 * N;    // The chunks north-west, north, west and this, by corner.
	std::array<int, W * W> h;
	out.complete = true;
	for (int j = 0; j < 2; j++) {
		for (int i = 0; i < 2; i++) {
			const Chunk_heights& r    = settled(cx - 1 + i, cy - 1 + j);
			const bool           self = i == 1 && j == 1;
			out.complete              = out.complete && r.complete;
			for (int y = 0; y < N; y++) {
				for (int x = 0; x < N; x++) {
					// (A neighbour made before its own neighbours were read in
					// can be far too low, its mountains missing: capped by it,
					// this chunk was pulled down, a step at its east and south
					// edges till all were made again.  So none is taken from it
					// meanwhile.)
					h[size_t((j * N + y) * W + i * N + x)] = self || r.complete ? r.q[size_t(y * N + x)] : 1 << 12;
				}
			}
		}
	}
	for (int y = 1; y < W; y++) {
		for (int x = 1; x < W; x++) {
			int& v = h[size_t(y * W + x)];
			v      = std::min({v, h[size_t((y - 1) * W + x - 1)] + diag, h[size_t(y * W + x - 1)] + side,
								h[size_t((y - 1) * W + x)] + side});
		}
	}
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			out.q[size_t(y * N + x)] = uint8(h[size_t((N + y) * W + N + x)]);
		}
	}
}

bool Terrain::classify(int cx, int cy, uint8* kinds) {
	Game_window*     gwin     = Game_window::get_instance();
	Game_map*        map      = gwin->get_map();
	Hd_object_table& table    = Hd_object_table::get();
	bool             complete = true;
	std::fill_n(kinds, Win * Win, uint8(Open));
	// Marks a box of tiles (in the window) as of a kind.
	auto Mark = [kinds](int sx, int sy, int ex, int ey, uint8 kind) {
		for (int ty = std::max(sy, 0); ty <= std::min(ey, Win - 1); ty++) {
			for (int tx = std::max(sx, 0); tx <= std::min(ex, Win - 1); tx++) {
				kinds[size_t(ty * Win + tx)] |= kind;
			}
		}
	};
	struct Box {
		int sx, sy, ex, ey;
	};
	std::vector<Box> built;
	for (int j = -1; j <= 1; j++) {
		for (int i = -1; i <= 1; i++) {
			const int  ccx   = Wrap_chunk(cx + i);
			const int  ccy   = Wrap_chunk(cy + j);
			Map_chunk* chunk = map->get_chunk(ccx, ccy);
			for (int ty = 0; ty < N; ty++) {
				for (int tx = 0; tx < N; tx++) {
					const ShapeID flat = chunk->get_flat(tx, ty);
					if (flat.is_invalid()) {
						continue;
					}
					const Gbuf::Material m = table.material(flat.get_shapenum(), flat.get_framenum());
					if (m == Gbuf::Water || m == Gbuf::Swamp || m == Gbuf::Void || flat.get_info().is_water()) {
						kinds[size_t(((j + 1) * N + ty) * Win + (i + 1) * N + tx)] |= Water;
					} else if (table.is_paved(flat.get_shapenum())) {    // (Streets: as level as the houses.)
						kinds[size_t(((j + 1) * N + ty) * Win + (i + 1) * N + tx)] |= Built;
					} else if (table.is_dunes(flat.get_shapenum())) {
						kinds[size_t(((j + 1) * N + ty) * Win + (i + 1) * N + tx)] |= Desert;
					}
				}
			}
		}
	}
	// What stands on them: kept in the chunk of their south-east tile, they
	// reach west and north from it, so also those in the chunks east and
	// south of the window.  Only what's fixed in the map (not what can be
	// moved, nor people), so the land never changes under it.
	for (int j = -1; j <= 2; j++) {
		for (int i = -1; i <= 2; i++) {
			const int  ccx   = Wrap_chunk(cx + i);
			const int  ccy   = Wrap_chunk(cy + j);
			complete         = complete && map->is_chunk_read(ccx, ccy);
			Map_chunk* chunk = map->get_chunk(ccx, ccy);
			Object_iterator next(chunk->get_objects());
			Game_object*    obj;
			while ((obj = next.get_next()) != nullptr) {
				if (obj->as_actor() || dynamic_cast<const Ireg_game_object*>(obj) != nullptr) {
					continue;
				}
				const uint8 kind = Kind_of(obj, table);
				if (kind == Open) {
					continue;
				}
				const int frame = obj->get_framenum();
				const int ex    = (i + 1) * N + obj->get_tx();    // Its south-east tile, in the window.
				const int ey    = (j + 1) * N + obj->get_ty();
				const int sx    = ex - obj->get_info().get_3d_xtiles(frame) + 1;
				const int sy    = ey - obj->get_info().get_3d_ytiles(frame) + 1;
				if (kind == Built) {    // Only unroofed pieces need the rock test below.
					built.push_back({sx, sy, ex, ey});
					continue;
				}
				Mark(sx, sy, ex, ey, kind);
			}
		}
	}
	// Something built against a mountain on its own (a cave's doors, set in
	// the rock and standing out from it) is part of the range: it rises with
	// the rock.  (Taken as built, it held the land level round it, into the
	// mountain: the range's pieces then stood at different heights, open
	// seams between them.)  Only test against the original rock. Marking
	// each neighbour as Mountain immediately propagated through adjoining
	// walls in object order, even across a whole building.
	for (const auto& [sx, sy, ex, ey] : built) {
		bool rock = false;
		for (int ty = std::max(sy - 1, 0); ty <= std::min(ey + 1, Win - 1) && !rock; ty++) {
			for (int tx = std::max(sx - 1, 0); tx <= std::min(ex + 1, Win - 1) && !rock; tx++) {
				rock = (kinds[size_t(ty * Win + tx)] & Mountain) != 0;
			}
		}
		Mark(sx, sy, ex, ey, rock ? RockEdge : Built);
	}
	// Under a mountain range the ground is often the void, or water: never
	// seen, and not to keep the land level there.  (It held some pieces of a
	// range down at 0 and let the others rise: steps, and open seams.)
	for (int k = 0; k < Win * Win; k++) {
		uint8& kind = kinds[size_t(k)];
		if (kind & RockEdge) {
			kind &= uint8(~RockEdge);
			if (!(kind & Roofed)) {
				kind |= Mountain;
			}
		}
		if (kind & Mountain) {
			kind &= uint8(~Water);
		}
	}
	return complete;
}

void Terrain::make(int cx, int cy, Raw_heights& out) {
	made += N * N;
	// The kinds of tile in the window: this chunk and those round it.
	std::array<uint8, Win * Win> kinds;
	const int                    wx0 = (cx - 1) * N;    // The window's first tile (may be < 0).
	const int                    wy0 = (cy - 1) * N;
	out.complete                     = classify(cx, cy, kinds.data());
	// Built on, and the land held level round it.
	Built_from(kinds.data(), out.built);
	// How far each corner is from each kind: a corner touching one of its
	// tiles is at 0.
	// (Built tiles: kept for settle(), which holds the land level round
	// them.)
	constexpr uint8    kind_of[3] = {Water, Built, Mountain};
	std::vector<double> dist[3];
	for (const int k : {2, 0}) {
		dist[k].assign(size_t(Corners * Corners), 1e10);
		bool any = false;
		for (int y = 0; y < Corners; y++) {
			for (int x = 0; x < Corners; x++) {
				bool touches = false;
				for (int dy = -1; dy <= 0 && !touches; dy++) {
					for (int dx = -1; dx <= 0 && !touches; dx++) {
						const int tx = x + dx;
						const int ty = y + dy;
						touches = tx >= 0 && ty >= 0 && tx < Win && ty < Win && (kinds[size_t(ty * Win + tx)] & kind_of[k]);
					}
				}
				if (touches) {
					dist[k][size_t(y * Corners + x)] = 0;
					any                              = true;
				}
			}
		}
		// (None of it in the window, as in most of the open country:
		// every corner's far from it as it is.  A quarter less to make,
		// over a few jumps round the map.)
		if (any) {
			Distances(dist[k]);
		}
	}
	// How deep in the desert each corner is: how far from ground that isn't.
	std::vector<double> desert(size_t(Corners * Corners), 1e10);
	int                 edges = 0;
	for (int y = 0; y < Corners; y++) {
		for (int x = 0; x < Corners; x++) {
			bool edge = false;
			for (int dy = -1; dy <= 0 && !edge; dy++) {
				for (int dx = -1; dx <= 0 && !edge; dx++) {
					const int tx = x + dx;
					const int ty = y + dy;
					edge = tx >= 0 && ty >= 0 && tx < Win && ty < Win && !(kinds[size_t(ty * Win + tx)] & Desert);
				}
			}
			if (edge) {
				desert[size_t(y * Corners + x)] = 0;
				edges++;
			}
		}
	}
	// (No desert in the window, or nothing else: all at 0, or all far.)
	if (edges > 0 && edges < Corners * Corners) {
		Distances(desert);
	}
	// Long dune faces across the prevailing wind (frame.glsl). Bend the
	// crests in world space. Where a ridge tails off a shorter one grows
	// at an angle to it, breaking up the rows without a seam at a chunk.
	const float spacing = std::max(tuning.dune_length, 4.0f);
	auto ridge = [](float phase) {
		const float t = phase - std::floor(phase);
		return t < 0.69f ? Smoothstep(0.0f, 0.69f, t) : 1.0f - Smoothstep(0.69f, 1.0f, t);
	};
	auto dune_at = [&](float X, float Y) {
		const float along  = 0.95f * X - 0.30f * Y;
		const float across = 0.30f * X + 0.95f * Y;
		const float bend   = 14.0f * (Value_noise(across, along, 32, 7, map_num) - 0.5f)
							 + 3.5f * (Value_noise(across, along, 12, 8, map_num) - 0.5f);
		const float bank   = Smoothstep(0.18f, 0.80f, Value_noise(X, Y, 28, 9, map_num));
		const float wide   = ridge((along + bend) / spacing);
		const float spur   = ridge((along + 0.32f * across + 0.5f * bend) / (0.72f * spacing));
		return tuning.dunes * (wide * (0.42f + 0.58f * bank) + spur * (0.48f - 0.40f * bank));
	};
	// The heights of the middle chunk's corners.
	const float k_scale   = scale();
	const float reach     = std::clamp(tuning.reach, 1.0f, Far - 0.5f);
	const float clear     = std::clamp(tuning.clear, 0.0f, Far - 1.0f);
	const float ramp      = std::clamp(tuning.ramp, 0.5f, Far - clear);
	const int   cell0     = std::clamp(int(std::lround(tuning.wavelength)), 4, 512);
	constexpr float weights[3] = {0.55f, 0.3f, 0.15f};
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			const size_t w      = size_t((N + y) * Corners + N + x);
			const float  water  = std::min(float(std::sqrt(dist[0][w])), Far);
			const float  rocks  = std::min(float(std::sqrt(dist[2][w])), Far);
			const float  X      = float(Wrap(wx0 + N + x));
			const float  Y      = float(Wrap(wy0 + N + y));
			float        n      = 0;
			for (int o = 0; o < 3; o++) {
				n += weights[o] * Value_noise(X, Y, std::max(cell0 >> o, 2), o, map_num);
			}
			const float hills = tuning.hills * Smootherstep(tuning.lowlands, tuning.highlands, n);
			const float foot  = tuning.foothills * std::pow(std::max(0.0f, 1.0f - rocks / reach), 2.0f);
			const float keep  = Smoothstep(clear, clear + ramp, water);
			const float deep  = Smoothstep(2.0f, 7.0f, std::min(float(std::sqrt(desert[w])), Far));
			out.desert[size_t(y * N + x)] = uint8(std::lround(255.0f * deep * keep));
			const float dunes = deep > 0.0f ? deep * dune_at(X, Y) : 0.0f;
			// (Under a mountain range and right by it, only the foothills: its
			// pieces are raised whole, each by the land under it, so with the
			// hills rolling under them they stood at different heights, open
			// seams between them.  And the hills come back only gradually,
			// over the foothills' reach: back in full a few tiles out, on top
			// of the foothills, the land rose higher than the range's foot,
			// steeply towards the viewer, and was drawn over the foot of the
			// rock and into cave mouths.)
			const float under = Smoothstep(0.0f, reach, rocks);
			const float h     = ((hills + dunes) * under + foot) * k_scale;
			out.land[size_t(y * N + x)]  = uint16(std::clamp(int(std::lround(h * 4.0f)), 0, 65535));
			out.wkeep[size_t(y * N + x)] = uint8(std::lround(keep * 255.0f));
		}
	}
}

/*
 *  Something built is held level, and the land round it eases from that
 *  level back into the hills over the ramp ('clear' tiles round it level,
 *  then 'ramp' tiles).  A site is what's built no more than a few tiles
 *  apart (so their level grounds join), found across chunks; it's held at
 *  the height of the land round it (the median of the corners 3 tiles out),
 *  so a house out in the hills stands on a terrace at their height instead
 *  of in a hollow cut down to the sea's.  At 0, as before: a site with
 *  water near it (the docks, a town on the shore: water is level at 0),
 *  and a big one (a town, a road: more than 64 tiles across), which stays
 *  as level as it's always been.
 */

int Terrain::site(int tx, int ty) {
	const int key = ty * c_num_tiles + tx;
	if (auto it = site_of.find(key); it != site_of.end()) {
		const Site& found = sites[size_t(it->second)];
		if (found.complete || found.seen == read_count) {
			return it->second;
		}
	}
	// What's needed of each chunk, copied (raw() and built_of() can clear
	// their caches): which tiles are built on, to find the site, and the
	// land, only round a site small enough to have its own level.
	struct Copy {
		std::array<uint8, N * N>  built;
		std::array<uint16, N * N> land;
		std::array<uint8, N * N>  wkeep;
		bool                      complete;
		bool                      has_land = false;
	};
	std::unordered_map<int, Copy> copies;
	int                           last_c    = -1;
	Copy*                         last_copy = nullptr;
	Site                          found{0, true, true, read_count, {}};
	auto                          get = [&](int t, bool land = false) -> const Copy& {
        const int c = (t / c_num_tiles / N) * c_num_chunks + (t % c_num_tiles) / N;
        if (c != last_c) {
            auto [it, added] = copies.try_emplace(c);
            if (added) {
                const Built_tiles& b = built_of(c % c_num_chunks, c / c_num_chunks);
                std::copy_n(b.built, N * N, it->second.built.begin());
                it->second.complete = b.complete;
            }
            last_c    = c;
            last_copy = &it->second;
            found.complete = found.complete && last_copy->complete;
        }
        if (land && !last_copy->has_land) {
            const Raw_heights& r = raw(c % c_num_chunks, c / c_num_chunks);
            std::copy_n(r.land, N * N, last_copy->land.begin());
            std::copy_n(r.wkeep, N * N, last_copy->wkeep.begin());
            last_copy->has_land = true;
            found.complete      = found.complete && r.complete;
        }
        return *last_copy;
	};
	auto in_chunk = [](int t) {
		return size_t(((t / c_num_tiles) % N) * N + (t % c_num_tiles) % N);
	};
	auto offset = [](int t, int dx, int dy) {
		return Wrap(t / c_num_tiles + dy) * c_num_tiles + Wrap(t % c_num_tiles + dx);
	};
	// The site: built tiles no further than 'gap' apart (their level grounds
	// meet), and no more than 'big' tiles across either way: a town, or a
	// road (streets count as built), is bigger, held at 0 and looked no
	// further into.  (Counting its tiles instead, the search for one went
	// along the roads for a hundred chunks, all made for it: 2000 after a
	// jump near Britain, 50 ms in a frame.)
	const int               gap = 2 * int(std::ceil(std::clamp(tuning.clear, 0.0f, Far - 1.0f))) + 2;
	constexpr int           big = 64;
	std::vector<int>        tiles{key};
	std::unordered_set<int> in{key};
	int                     x0 = 0, x1 = 0, y0 = 0, y1 = 0;    // Its extent, from tx, ty.
	bool                    too_big = false;
	auto                    from    = [](int a, int b) {    // b - a, the short way round the world.
        return (b - a + c_num_tiles + c_num_tiles / 2) % c_num_tiles - c_num_tiles / 2;
	};
	for (size_t i = 0; i < tiles.size() && !too_big; i++) {
		for (int dy = -gap; dy <= gap && !too_big; dy++) {
			for (int dx = -gap; dx <= gap && !too_big; dx++) {
				const int t = offset(tiles[i], dx, dy);
				if (!in.count(t) && get(t).built[in_chunk(t)]) {
					in.insert(t);
					tiles.push_back(t);
					const int rx = from(tx, t % c_num_tiles);
					const int ry = from(ty, t / c_num_tiles);
					x0           = std::min(x0, rx);
					x1           = std::max(x1, rx);
					y0           = std::min(y0, ry);
					y1           = std::max(y1, ry);
					too_big      = x1 - x0 >= big || y1 - y0 >= big;
				}
			}
		}
	}
	if (too_big) {
		found.complete = true;    // (Only ever bigger.)
	} else {
		found.fixed = false;
		// The land 3 tiles out from it.
		std::unordered_set<int> inside;
		for (const int t : tiles) {
			for (int dy = -2; dy <= 2; dy++) {
				for (int dx = -2; dx <= 2; dx++) {
					inside.insert(offset(t, dx, dy));
				}
			}
		}
		std::unordered_set<int> ring;
		std::vector<int>        heights;
		bool                    wet = false;
		for (const int t : tiles) {
			for (int dy = -3; dy <= 3; dy++) {
				for (int dx = -3; dx <= 3; dx++) {
					const int r = offset(t, dx, dy);
					if ((std::abs(dx) == 3 || std::abs(dy) == 3) && !inside.count(r) && ring.insert(r).second) {
						const Copy& c = get(r, true);
						wet           = wet || c.wkeep[in_chunk(r)] < 255;
						heights.push_back(c.land[in_chunk(r)]);
					}
				}
			}
		}
		if (wet || heights.empty()) {
			found.fixed = true;
		} else {
			std::nth_element(heights.begin(), heights.begin() + std::ptrdiff_t(heights.size() / 2), heights.end());
			found.own   = std::min(heights[heights.size() / 2], 255);
			found.tiles = tiles;
		}
	}
	const int id = int(sites.size());
	sites.push_back(std::move(found));
	for (const int t : tiles) {
		site_of[t] = id;
	}
	return id;
}

/*
 *  Two sites near each other held at very different heights (a house out
 *  of town raised to the hills', a few tiles from the town's level ground)
 *  made a steep bank between them, which the cap then cut into.  So a site
 *  is kept within 'rise' a tile of the ground between them of each site as
 *  near as the ramp reaches (those held at 0, and their own heights for
 *  the others: so any two end up no further apart than that).
 */

int Terrain::site_level(int id, bool& whole) {
	{
		const Site& st = sites[size_t(id)];
		if (st.fixed) {
			whole = st.complete;
			return 0;
		}
		if (st.leveled && (st.lev_whole || st.lev_seen == read_count)) {
			whole = st.complete && st.lev_whole;
			return st.level;
		}
	}
	constexpr int rise  = 3 * 4;    // Quarter units a tile.
	const float   clear = std::clamp(tuning.clear, 0.0f, Far - 1.0f);
	const int     reach = int(std::ceil(clear + std::clamp(tuning.ramp, 0.5f, Far - clear))) + 1;
	// The tiles round it, as far as it reaches, and how far each is from it
	// (tiles, roughly as the crow flies).
	const std::vector<int> tiles = sites[size_t(id)].tiles;
	int                    x0    = std::numeric_limits<int>::max();
	int                    y0    = std::numeric_limits<int>::max();
	int                    x1    = std::numeric_limits<int>::min();
	int                    y1    = std::numeric_limits<int>::min();
	const int              ax    = tiles[0] % c_num_tiles;    // (Unwrapped round the first.)
	const int              ay    = tiles[0] / c_num_tiles;
	auto unwrap = [](int v, int a) {
		return a + ((v - a + c_num_tiles + c_num_tiles / 2) % c_num_tiles) - c_num_tiles / 2;
	};
	for (const int t : tiles) {
		const int x = unwrap(t % c_num_tiles, ax);
		const int y = unwrap(t / c_num_tiles, ay);
		x0          = std::min(x0, x - reach);
		y0          = std::min(y0, y - reach);
		x1          = std::max(x1, x + reach);
		y1          = std::max(y1, y + reach);
	}
	const int          w = x1 - x0 + 1;
	const int          h = y1 - y0 + 1;
	std::vector<float> dist(size_t(w * h), 1e9f);
	for (const int t : tiles) {
		dist[size_t((unwrap(t / c_num_tiles, ay) - y0) * w + unwrap(t % c_num_tiles, ax) - x0)] = 0;
	}
	constexpr float diag = 1.41421356f;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			float& d = dist[size_t(y * w + x)];
			if (x > 0) {
				d = std::min(d, dist[size_t(y * w + x - 1)] + 1);
			}
			if (y > 0) {
				d = std::min(d, dist[size_t((y - 1) * w + x)] + 1);
				if (x > 0) {
					d = std::min(d, dist[size_t((y - 1) * w + x - 1)] + diag);
				}
				if (x < w - 1) {
					d = std::min(d, dist[size_t((y - 1) * w + x + 1)] + diag);
				}
			}
		}
	}
	for (int y = h - 1; y >= 0; y--) {
		for (int x = w - 1; x >= 0; x--) {
			float& d = dist[size_t(y * w + x)];
			if (x < w - 1) {
				d = std::min(d, dist[size_t(y * w + x + 1)] + 1);
			}
			if (y < h - 1) {
				d = std::min(d, dist[size_t((y + 1) * w + x)] + 1);
				if (x < w - 1) {
					d = std::min(d, dist[size_t((y + 1) * w + x + 1)] + diag);
				}
				if (x > 0) {
					d = std::min(d, dist[size_t((y + 1) * w + x - 1)] + diag);
				}
			}
		}
	}
	// The other sites built on there, and how near each comes.
	std::unordered_map<int, float> nearby;
	bool                           all = true;
	for (int y = 0; y < h; y++) {
		const int ty = Wrap(y0 + y);
		for (int x = 0; x < w;) {
			const int          tx   = Wrap(x0 + x);
			const int          run  = std::min(N - tx % N, w - x);
			const Built_tiles& r    = built_of(tx / N, ty / N);
			all                     = all && r.complete;
			std::array<uint8, N> row;
			std::copy_n(&r.built[size_t((ty % N) * N + tx % N)], run, row.begin());
			for (int i = 0; i < run; i++) {
				const float d = dist[size_t(y * w + x + i)];
				if (row[size_t(i)] && d > 0 && d <= float(reach)) {
					const int other = site(tx + i, ty);
					if (other != id) {
						auto [it, added] = nearby.try_emplace(other, d);
						it->second       = std::min(it->second, d);
					}
				}
			}
			x += run;
		}
	}
	int lo = std::numeric_limits<int>::min();
	int hi = std::numeric_limits<int>::max();
	for (const auto& [other, d] : nearby) {
		const Site& o     = sites[size_t(other)];
		const int   level = o.fixed ? 0 : o.own;
		const int   m     = int(float(rise) * std::max(d - 1.0f - 2.0f * clear, 0.0f));
		lo                = std::max(lo, level - m);
		hi                = std::min(hi, level + m);
		all               = all && o.complete;
	}
	Site& st     = sites[size_t(id)];
	st.level     = lo <= hi ? std::clamp(st.own, lo, hi) : (lo + hi) / 2;
	st.leveled   = true;
	st.lev_whole = all;
	st.lev_seen  = read_count;
	whole        = st.complete && all;
	return st.level;
}

void Terrain::settle(int cx, int cy, Chunk_heights& out) {
	// The built tiles in the window (this chunk and those round it), and
	// this chunk's land.
	std::array<uint8, Win * Win> built;
	std::array<uint16, N * N>    land;
	std::array<uint8, N * N>     wkeep;
	out.complete = true;
	for (int j = 0; j < 3; j++) {
		for (int i = 0; i < 3; i++) {
			const Raw_heights& r = raw(cx - 1 + i, cy - 1 + j);
			out.complete         = out.complete && r.complete;
			for (int y = 0; y < N; y++) {
				std::copy_n(&r.built[size_t(y * N)], N, &built[size_t((j * N + y) * Win + i * N)]);
			}
			if (i == 1 && j == 1) {
				std::copy_n(r.land, N * N, land.begin());
				std::copy_n(r.wkeep, N * N, wkeep.begin());
			}
		}
	}
	// How far each corner is from what's built, by the level it's held at.
	const int                           wx0 = (cx - 1) * N;
	const int                           wy0 = (cy - 1) * N;
	std::map<int, std::vector<double>> by_level;
	for (int ty = 0; ty < Win; ty++) {
		for (int tx = 0; tx < Win; tx++) {
			if (!built[size_t(ty * Win + tx)]) {
				continue;
			}
			bool      whole = true;
			const int level = site_level(site(Wrap(wx0 + tx), Wrap(wy0 + ty)), whole);
			out.complete    = out.complete && whole;
			auto& d         = by_level[level];
			if (d.empty()) {
				d.assign(size_t(Corners * Corners), 1e10);
			}
			for (int dy = 0; dy <= 1; dy++) {
				for (int dx = 0; dx <= 1; dx++) {
					d[size_t((ty + dy) * Corners + tx + dx)] = 0;
				}
			}
		}
	}
	for (auto& [level, d] : by_level) {
		Distances(d);
	}
	const float clear = std::clamp(tuning.clear, 0.0f, Far - 1.0f);
	const float ramp  = std::clamp(tuning.ramp, 0.5f, Far - clear);
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			const size_t w     = size_t((N + y) * Corners + N + x);
			float        dmin  = Far;
			float        exact = -1;    // The level, within 'clear' of a site.
			float        dex   = Far;
			float        sum   = 0;
			float        sum_l = 0;
			for (const auto& [level, d] : by_level) {
				const float dist = std::min(float(std::sqrt(d[w])), Far);
				dmin             = std::min(dmin, dist);
				if (dist <= clear) {
					if (dist < dex || (dist == dex && float(level) < exact)) {
						exact = float(level);
						dex   = dist;
					}
				} else if (const float k = Smoothstep(clear, clear + ramp, dist); k < 1.0f) {
					// (Nearer sites count for more, and none from as far as the
					// ramp reaches: so every chunk agrees.)
					const float weight = (1.0f - k) / ((dist - clear) * (dist - clear));
					sum += weight;
					sum_l += weight * float(level);
				}
			}
			const float held  = 1.0f - Smoothstep(clear, clear + ramp, dmin);
			const float level = exact >= 0 ? exact : sum > 0 ? sum_l / sum : 0.0f;
			const size_t i    = size_t(y * N + x);
			const float  h    = (float(land[i]) * (1.0f - held) + level * held) * (float(wkeep[i]) / 255.0f);
			out.q[i]          = uint8(std::clamp(int(std::lround(h)), 0, 255));
		}
	}
}

int Terrain::corner_q(int tx, int ty) {
	if (!on) {
		return 0;
	}
	tx = Wrap(tx);
	ty = Wrap(ty);
	return chunk(tx / N, ty / N).q[size_t((ty % N) * N + tx % N)];
}

void Terrain::fill(int tx0, int ty0, int w, int h, uint8* out, int stride, uint8* desert) {
	if (!on) {
		for (int j = 0; j < h; j++) {
			std::fill_n(out + size_t(j) * stride, w, uint8(0));
			if (desert) {
				std::fill_n(desert + size_t(j) * stride, w, uint8(0));
			}
		}
		return;
	}
	// A chunk at a time.
	for (int j = 0; j < h;) {
		const int ty   = Wrap(ty0 + j);
		const int rows = std::min(N - ty % N, h - j);
		for (int i = 0; i < w;) {
			const int            tx   = Wrap(tx0 + i);
			const int            cols = std::min(N - tx % N, w - i);
			const Chunk_heights& c    = chunk(tx / N, ty / N);
			const uint8* sand = desert ? raw(tx / N, ty / N).desert : nullptr;
			for (int r = 0; r < rows; r++) {
				const size_t from = size_t((ty % N + r) * N + tx % N);
				const size_t to   = size_t(j + r) * stride + i;
				std::copy_n(c.q + from, cols, out + to);
				if (sand) {
					std::copy_n(sand + from, cols, desert + to);
				}
			}
			i += cols;
		}
		j += rows;
	}
}

float Terrain::at_px(float wx, float wy) {
	if (!on) {
		return 0;
	}
	const float fx = wx / float(c_tilesize);
	const float fy = wy / float(c_tilesize);
	const int   tx = int(std::floor(fx));
	const int   ty = int(std::floor(fy));
	const float u  = fx - float(tx);
	const float v  = fy - float(ty);
	const float a  = float(corner_q(tx, ty)) + float(corner_q(tx + 1, ty) - corner_q(tx, ty)) * u;
	const float b  = float(corner_q(tx, ty + 1)) + float(corner_q(tx + 1, ty + 1) - corner_q(tx, ty + 1)) * u;
	return 0.25f * (a + (b - a) * v);
}

float Terrain::lowest_px(int wx0, int wy0, int wx1, int wy1) {
	if (!on) {
		return 0;
	}
	const int tx0 = int(std::floor(float(wx0) / float(c_tilesize)));
	const int ty0 = int(std::floor(float(wy0) / float(c_tilesize)));
	const int tx1 = int(std::ceil(float(wx1) / float(c_tilesize)));
	const int ty1 = int(std::ceil(float(wy1) / float(c_tilesize)));
	int       low = 255;
	for (int ty = ty0; ty <= std::max(ty1, ty0); ty++) {
		for (int tx = tx0; tx <= std::max(tx1, tx0); tx++) {
			low = std::min(low, corner_q(tx, ty));
		}
	}
	return 0.25f * float(low);
}

bool Terrain::laid(const Game_object* obj) const {
	if (!raised() || obj->as_actor() || !Hd_object_table::get().is_joined(obj->get_shapenum())) {
		return false;
	}
	const Shape_frame* frame = obj->get_shape();
	return frame && frame->is_rle() && !obj->get_info().has_translucency();
}

void Terrain::span_px(
		int wx0, int wy0, int wx1, int wy1, int& least, int& most, std::vector<uint8>* grid, int* gtx0, int* gty0, int* ggw,
		int* ggh) {
	auto tile = [](int px) {
		return px >= 0 ? px / c_tilesize : -((-px + c_tilesize - 1) / c_tilesize);
	};
	// (The corners round each pixel, and round the one after the last: a
	// pixel's drawn down to where the next one along its diagonal starts.)
	const int                 tx0 = tile(wx0);
	const int                 ty0 = tile(wy0);
	const int                 gw  = tile(wx1) + 2 - tx0;
	const int                 gh  = tile(wy1) + 2 - ty0;
	static std::vector<uint8> own;
	std::vector<uint8>&       q = grid ? *grid : own;
	q.resize(size_t(gw) * gh);
	fill(tx0, ty0, gw, gh, q.data(), gw);
	const auto [lo, hi] = std::minmax_element(q.begin(), q.end());
	least               = (*lo + 2) / 4;    // (Rounded as the land between the corners is.)
	most                = (*hi + 2) / 4;
	if (gtx0) {
		*gtx0 = tx0;
	}
	if (gty0) {
		*gty0 = ty0;
	}
	if (ggw) {
		*ggw = gw;
	}
	if (ggh) {
		*ggh = gh;
	}
}

void Terrain::slope_px(float wx, float wy, float& gx, float& gy) {
	constexpr float d = c_tilesize;
	gx                = (at_px(wx + d, wy) - at_px(wx - d, wy)) / (2.0f * d);
	gy                = (at_px(wx, wy + d) - at_px(wx, wy - d)) / (2.0f * d);
}

void Terrain::describe(int tx, int ty, std::ostream& out) {
	out << "corner " << tx << "," << ty << ": " << corner(tx, ty) << " units (" << corner(tx, ty) / 4.0f << " lifts); round it "
		<< corner(tx - 1, ty) << " W, " << corner(tx + 1, ty) << " E, " << corner(tx, ty - 1) << " N, " << corner(tx, ty + 1)
		<< " S";
	if (on) {
		const int          wx = Wrap(tx), wy = Wrap(ty);
		const size_t       i  = size_t((wy % N) * N + wx % N);
		const Raw_heights& r  = raw(wx / N, wy / N);
		out << "; made " << r.land[i] * 0.25f << " (water hold " << int(r.wkeep[i]) << ", built " << int(r.built[i])
			<< (r.complete ? "" : ", partial") << "), settled " << settled(wx / N, wy / N).q[i] * 0.25f;
		if (r.built[i]) {
			bool        whole = true;
			const int   id    = site(wx, wy);
			const int   level = site_level(id, whole);
			const Site& st    = sites[size_t(id)];
			out << ", site level " << level * 0.25f << " (its land's " << st.own * 0.25f << (st.fixed ? ", held at 0" : "")
				<< (whole ? "" : ", partial") << ")";
		}
	}
}

int Terrain::check(int tx0, int ty0, int w, int h, std::ostream& out) {
	if (!on) {
		out << "terrain off" << std::endl;
		return 0;
	}
	Game_map*        map      = Game_window::get_instance()->get_map();
	Hd_object_table& table    = Hd_object_table::get();
	int              problems = 0;
	float            steepest = 0;
	int              hidden   = 0;    // Corners where the land faces away from the viewer.
	int              highest  = 0;
	for (int j = 0; j < h; j++) {
		for (int i = 0; i < w; i++) {
			const int tx = Wrap(tx0 + i);
			const int ty = Wrap(ty0 + j);
			const int q  = corner_q(tx, ty);
			highest      = std::max(highest, q);
			steepest     = std::max({steepest, std::abs(corner_q(tx + 1, ty) - q) * 0.25f, std::abs(corner_q(tx, ty + 1) - q) * 0.25f});
			// (Raised, the land is drawn up the screen by its height: where it
			// rises towards the viewer by more than a tile's width a tile, east
			// and south together, it faces away and hides what lies on it.)
			const float towards = 0.125f * float(corner_q(tx + 1, ty) - corner_q(tx - 1, ty) + corner_q(tx, ty + 1) - corner_q(tx, ty - 1));
			hidden += towards > float(c_tilesize);
			// Water lies level: its corners at 0.
			Map_chunk*    chunk = map->get_chunk(tx / N, ty / N);
			const ShapeID flat  = chunk->get_flat(tx % N, ty % N);
			if (!flat.is_invalid()) {
				const Gbuf::Material m = table.material(flat.get_shapenum(), flat.get_framenum());
				const bool water = m == Gbuf::Water || m == Gbuf::Swamp || flat.get_info().is_water();
				if (water && (q != 0 || corner_q(tx + 1, ty + 1) != 0)) {
					if (problems++ < 10) {
						out << "  water raised at tile " << tx << "," << ty << ": " << q * 0.25f << std::endl;
					}
				}
			}
		}
	}
	// (The steepest step counts those across chunk edges, where heights made
	// from different windows meet: a seam would show up as a steep one.)
	out << "  highest " << highest * 0.25f << " units, steepest " << steepest << " units a tile, " << hidden
		<< " corners facing away from the viewer (hidden when raised), " << problems << " problems" << std::endl;
	return problems;
}

void Terrain::list_sites(int tx0, int ty0, int w, int h, std::ostream& out) {
	if (!on) {
		out << "terrain off" << std::endl;
		return;
	}
	std::map<int, std::pair<int, int>> found;    // Site, and a tile of it.
	for (int j = 0; j < h; j++) {
		for (int i = 0; i < w; i++) {
			const int tx = Wrap(tx0 + i);
			const int ty = Wrap(ty0 + j);
			if (raw(tx / N, ty / N).built[size_t((ty % N) * N + tx % N)]) {
				found.try_emplace(site(tx, ty), tx, ty);
			}
		}
	}
	for (const auto& [id, at] : found) {
		bool        whole = true;
		const int   level = site_level(id, whole);
		const Site& st    = sites[size_t(id)];
		out << "  site at " << at.first << "," << at.second << ": " << (st.fixed ? "held at 0" : "")
			<< (st.fixed ? "" : std::to_string(st.tiles.size()) + " tiles, its land " + std::to_string(st.own * 0.25f).substr(0, 5))
			<< ", level " << level * 0.25f << (whole ? "" : " (partial)") << std::endl;
	}
}

bool Terrain::dump(int tx0, int ty0, int w, int h, const char* path) {
	FILE* f = std::fopen(path, "wb");
	if (!f) {
		return false;
	}
	std::fprintf(f, "P5\n%d %d\n255\n", w, h);
	std::vector<uint8> row(static_cast<size_t>(w), 0);
	for (int j = 0; j < h; j++) {
		fill(tx0, ty0 + j, w, 1, row.data(), w);
		std::fwrite(row.data(), 1, row.size(), f);
	}
	std::fclose(f);
	return true;
}

bool Terrain::dump_kinds(int tx0, int ty0, int w, int h, const char* path) {
	std::vector<uint8>           out(size_t(w) * h, 0);
	std::array<uint8, Win * Win> kinds;
	// (A chunk at a time: each is classified once.)
	for (int cj = (ty0 - (Wrap(ty0) % N)); cj < ty0 + h; cj += N) {
		for (int ci = (tx0 - (Wrap(tx0) % N)); ci < tx0 + w; ci += N) {
			classify(Wrap(ci) / N, Wrap(cj) / N, kinds.data());
			for (int y = 0; y < N; y++) {
				for (int x = 0; x < N; x++) {
					const int i = ci + x - tx0;
					const int j = cj + y - ty0;
					if (i >= 0 && j >= 0 && i < w && j < h) {
						// Keep the diagnostic map's existing flags. Roofs count as built.
						out[size_t(j) * w + i] = kinds[size_t((N + y) * Win + N + x)] & ~Roofed;
					}
				}
			}
		}
	}
	FILE* f = std::fopen(path, "wb");
	if (!f) {
		return false;
	}
	std::fprintf(f, "P5\n%d %d\n255\n", w, h);
	std::fwrite(out.data(), 1, out.size(), f);
	std::fclose(f);
	return true;
}

int Terrain::under_object(const Game_object* obj) {
	if (!on) {
		return 0;
	}
	// A flying carpet, its passengers and cargo share one plane. At
	// cruising lift there is no ground lookup, even for the camera.
	if (const auto* b = Game_window::get_instance()->get_flying_carpet();
		b && obj->get_lift() >= b->get_lift() - 1 && b->is_grouped_member(obj)) {
		constexpr int cruise    = 10;    // Ucscript::rise stops here.
		constexpr int clearance = 6;     // Lifts above the hills, even on Bold.
		const float   high      = std::min(64.0f, std::max(tuning.hills, tuning.foothills) * scale());
		const int     base      = std::max(0, int(std::ceil(high)) - (cruise - clearance) * 4);
		if (b->get_lift() >= cruise) {
			return base;
		}
		// Blend to one point under the carpet during takeoff and landing.
		const Tile_coord c = b->get_center();
		const float ground = at_px((float(c.tx) + 0.5f) * c_tilesize, (float(c.ty) + 0.5f) * c_tilesize);
		return int(std::lround(ground + (float(base) - ground) * float(b->get_lift()) / cruise));
	}
	const Tile_coord t = obj->get_tile();
	if (const Actor* actor = obj->as_actor()) {
		int                dx   = 0;
		int                dy   = 0;
		const Game_window* gwin = Game_window::get_instance();
		if (gwin->is_smooth_walk()) {
			actor->get_walk_offset(gwin->get_frame_ticks(), dx, dy);
		}
		return int(std::lround(at_px((float(t.tx) + 0.5f) * c_tilesize + float(dx), (float(t.ty) + 0.5f) * c_tilesize + float(dy))));
	}
	const Shape_info& info  = obj->get_info();
	const int         frame = obj->get_framenum();
	const int         xs    = std::max(info.get_3d_xtiles(frame), 1);
	const int         ys    = std::max(info.get_3d_ytiles(frame), 1);
	// (The corners' average: on the lowest, a big thing on a steep slope sank
	// into it, its top in the land's shadow; a little of its downhill side
	// is clear of the ground instead.)
	int sum   = 0;
	int count = 0;
	for (int ty = t.ty - ys + 1; ty <= t.ty + 1; ty++) {
		for (int tx = t.tx - xs + 1; tx <= t.tx + 1; tx++) {
			sum += corner_q(tx, ty);
			count++;
		}
	}
	return (sum + 2 * count) / (4 * count);
}
