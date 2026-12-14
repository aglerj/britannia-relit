/*
 *  terrain.h - Relief for the lighting: the open country rolls, and the
 *  land climbs to the feet of the mountains.
 *
 *  Copyright (C) 2026 Britannia Relit. Distributed under the GNU GPL, version 2
 *  or later, like Exult.
 *
 *  The game's world is flat but for what stands on it.  This gives every
 *  tile corner a height (world units: a tile is 8 wide, a lift 4 tall),
 *  made from the map itself: low rolling hills in the open, rising towards
 *  the mountains, and level ground round water, swamps and buildings, so
 *  that towns, shores and rivers are as they always were.  Only the
 *  lighting uses it (gamerend.cc): the ground is lit and shaded as sloping,
 *  hills cast shadows, and everything standing on the land is lit where
 *  the land puts it.  Nothing moves on the screen, and nothing the game
 *  itself knows (where things are, what blocks the way) changes.
 *
 *  Heights are made a chunk at a time when first needed, and kept: they
 *  only change when the level or the tuning does (or 'terrain reload').
 */

#ifndef TERRAIN_H
#define TERRAIN_H

#include "common_types.h"

#include <iosfwd>
#include <unordered_map>
#include <vector>

class Game_object;

class Terrain {
public:
	// The tuning (heights in world units, distances in tiles), at the
	// "normal" level; "subtle" and "bold" scale the heights.
	struct Params {
		float hills     = 32;      // How high the open country rolls.
		float foothills = 28;      // How much higher the land climbs at the mountains' feet...
		float reach     = 15;      // ...starting this far out from them.
		float clear     = 2;       // Level ground kept round water and buildings...
		float ramp      = 12;      // ...the land rising from it over this far.
		float lowlands  = 0.3f;    // The share of the country left flat (0-1)...
		float highlands = 0.8f;    // ...and where the hills reach their full height.
		float wavelength = 48;     // Across the broadest swells.
		// How much steeper the slopes are lit than they are (the light and
		// shade of the land, so its lie reads; its shadows are its own).
		float shading = 2;
		// Dunes in the desert (hd_lights.txt 'dunes'): how high, and how far
		// apart their crests.
		float dunes       = 8;
		float dune_length = 21;
	};

	static Terrain& get();

	// Once a frame, before painting: follow the level (Light_frame::
	// terrain_level: 0 off, 1 subtle, 2 normal, 3 bold), whether the true-
	// colour lighting is on, and dungeons (always flat).
	void sync();

	// Is there any relief at all?  (If not, every height is 0.)
	bool active() const {
		return on;
	}

	int level() const {
		return cur_level;
	}

	// The ground drawn raised too (stage 2), not only lit so: the land and
	// everything on it moved up the screen by its height.
	bool raised() const {
		return on && raise;
	}

	void set_raise(bool r) {
		if (raise != r) {
			changes++;
		}
		raise = r;
	}

	// Counts changes to how the land's drawn (made again, raised or not,
	// shown or not), so the view can keep up (gamewin.cc).
	int get_changes() const {
		return changes;
	}

	bool raise_wanted() const {
		return raise;
	}

	// Should map chunk cx, cy's objects be sorted again for painting
	// (Map_chunk::sort_again)?  Once whenever the land under them, or how
	// it's drawn, changed since they last were: raised, things are drawn
	// where the land puts them, and the painter's sort orders those that
	// overlap where they're drawn.  (Sorted when they were read in, the land
	// there wasn't always all made yet.)
	bool needs_sort(int cx, int cy);

	// The land under an object (world units): a person stands on it where
	// they are (with smooth walking, where they're drawn on the way between
	// tiles, so they glide up and down slopes), anything else on the average
	// of the corners under it.
	int under_object(const Game_object* obj);

	// The height at a tile corner (the north-west corner of tile tx, ty),
	// in quarter world units (0-255).
	int corner_q(int tx, int ty);

	float corner(int tx, int ty) {
		return 0.25f * float(corner_q(tx, ty));
	}

	// Heights, quarter units, of corners tx0..tx0+w-1 by ty0..ty0+h-1 into
	// 'out' (row by row, 'stride' apart). Optional desert coverage uses
	// the same layout, fading out towards other ground and the sea.
	void fill(int tx0, int ty0, int w, int h, uint8* out, int stride, uint8* desert = nullptr);

	// The height (world units) at world pixel wx, wy (at lift 0), between
	// the corners round it.
	float at_px(float wx, float wy);

	// The lowest corner (world units) round the world pixels [wx0, wx1) by
	// [wy0, wy1): what something standing there rests on.
	float lowest_px(int wx0, int wy0, int wx1, int wy1);

	// Is this one of a mountain range's pieces, its art laid on the raised
	// land a pixel at a time and not raised whole (gamerend.cc,
	// Paint_raised_range_object)?
	bool laid(const Game_object* obj) const;

	// The least and the most (world units) that what's drawn over the world
	// pixels [wx0, wx1) by [wy0, wy1) of level land is moved up the screen,
	// laid on the land so; and the corners (quarter units) it's worked out
	// from: those from tile tx0, ty0, 'gw' by 'gh' of them, into 'grid' if
	// given.
	void span_px(
			int wx0, int wy0, int wx1, int wy1, int& least, int& most, std::vector<uint8>* grid = nullptr, int* tx0 = nullptr,
			int* ty0 = nullptr, int* gw = nullptr, int* gh = nullptr);

	// The ground's slope at world pixel wx, wy: how much it rises per pixel
	// east and south.
	void slope_px(float wx, float wy, float& gx, float& gy);

	// Make the heights again (the tuning or the map changed).
	void invalidate();

	Params& params() {
		return tuning;
	}

	// For the dev script: what's at a tile corner, and how the heights
	// round the view keep their rules.
	void describe(int tx, int ty, std::ostream& out);
	int  check(int tx0, int ty0, int w, int h, std::ostream& out);
	// The sites built on there, and the levels the land's held at round them.
	void list_sites(int tx0, int ty0, int w, int h, std::ostream& out);
	// The heights round a tile as a greyscale PGM picture.
	bool dump(int tx0, int ty0, int w, int h, const char* path);
	// What each tile counts as, likewise (a byte each: 1 water, 2 built,
	// 4 mountain, added together).
	bool dump_kinds(int tx0, int ty0, int w, int h, const char* path);

	// What it costs (the dev script's 'terrain'): tile corners made since
	// the start and the time that took, and the time giving the ground its
	// lie each frame (ms, averaged).
	long made_corners() const {
		return made;
	}

	double making_ms() const {
		return making;
	}

	void note_paint(double ms) {
		painting += (ms - painting) * 0.05;
	}

	double painting_ms() const {
		return painting;
	}

private:
	struct Chunk_heights {
		uint8  q[16 * 16];    // Corner heights (quarter units), by row.
		bool   complete;      // Made with all its neighbours read in.
		uint64 seen;          // Which of the map was read in when made (reads()).
	};

	// The land as made (make()), before it's held level round buildings.
	struct Raw_heights {
		uint16 land[16 * 16];     // Corner heights (quarter units), held level only by water.
		uint8  desert[16 * 16];   // Coverage of inland dunes, 0-255.
		uint8  wkeep[16 * 16];    // How far water holds each corner down (255: not at all).
		uint8  built[16 * 16];    // Tiles built on (1), that the land's held level round.
		bool   complete;
		uint64 seen;    // Which of the chunks round it were read in when made (raw()).
	};

	// Only which tiles are built on (as in Raw_heights), for finding sites:
	// a sixth of the cost of making a chunk's land, and a site's search
	// reaches chunks well past those drawn.
	struct Built_tiles {
		uint8  built[16 * 16];
		bool   complete;
		uint64 seen;    // As Raw_heights's.
	};

	// Something built (tiles built on, no further apart than a few tiles),
	// and the height the land is held level at round it.
	struct Site {
		int              own;         // The land's height round it (quarter units).
		bool             fixed;       // Held at 0 (water near it, or a town).
		bool             complete;    // Found with all of it, and round it, read in.
		uint64           seen;
		std::vector<int> tiles;       // (Unless fixed.)
		// Its level, kept close to its neighbours' (site_level()).
		int    level    = 0;
		bool   leveled  = false;
		bool   lev_whole = false;
		uint64 lev_seen = 0;
	};

	Params tuning;
	// Map chunks sorted (needs_sort) as of which 'changes'.
	std::unordered_map<int, int> sorted;
	bool                         ever_raised = false;
	bool   on        = false;
	bool   raise     = true;
	int    changes   = 0;
	int    cur_level = 0;
	int    map_num   = 0;
	long   made      = 0;
	double making    = 0;    // ms, all told.
	double painting  = 0;    // ms a frame, averaged.
	std::unordered_map<uint64, Chunk_heights> chunks;     // As drawn (slopes capped).
	std::unordered_map<uint64, Chunk_heights> settles;    // Held level round buildings (settle()).
	std::unordered_map<uint64, Raw_heights>   raws;       // As made (make()).
	std::unordered_map<uint64, Built_tiles>   builts;     // Tiles built on (built_of()).
	std::unordered_map<int, int>              site_of;    // Tile (ty * c_num_tiles + tx) to sites.
	std::vector<Site>                         sites;
	uint64                                    read_count = 0;    // reads(), as of sync().
	// The last chunk looked up (corners are mostly asked for in runs).
	uint64               last_key   = ~uint64(0);
	const Chunk_heights* last_chunk = nullptr;

	uint64               key_of(int cx, int cy) const;
	const Chunk_heights& chunk(int cx, int cy);
	const Chunk_heights& settled(int cx, int cy);
	const Raw_heights&   raw(int cx, int cy);
	const Built_tiles&   built_of(int cx, int cy);
	// Which of the chunks a chunk's land is made from are read in (bits).
	uint64 local_reads(int cx, int cy) const;
	// Which superchunks are read in (a hash of them).
	uint64 reads() const;
	void make(int cx, int cy, Raw_heights& out);
	// The land held level round what's built, at the height of the land
	// round each site (Terrain::settle).
	void settle(int cx, int cy, Chunk_heights& out);
	// The site built tile tx, ty is part of (found if need be).
	int site(int tx, int ty);
	// The height (quarter units) the land's held level at round a site: its
	// own, kept within reach of the sites near it.  'whole': worked out with
	// all of them read in.
	int site_level(int id, bool& whole);
	// The heights as settled, with no slope rising towards the viewer steeper
	// than the view can show (Terrain::cap).
	void cap(int cx, int cy, Chunk_heights& out);
	// The kinds of tile (water, built, mountain) in the 3 x 3 chunks round
	// chunk cx, cy; false if some weren't read in yet.
	bool classify(int cx, int cy, uint8* kinds);
	float                scale() const;
};

#endif
