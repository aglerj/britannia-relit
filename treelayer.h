/*
 *  treelayer.h - Trees kept apart from the picture, so the wind can move them.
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

#ifndef INCL_TREELAYER
#define INCL_TREELAYER 1

#include "common_types.h"
#include "rect.h"

#include <functional>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

class Game_object;
class Game_window;
class Image_buffer8;
struct Gbuf_stamp;

/*
 *  The game paints one flat picture: a tree is painted over what's behind
 *  it, and that's gone.  For a tree to sway, what's behind it has to be
 *  there when it leans aside.  So with the lighting, trees aren't painted
 *  into the picture at all: each is painted once, whole, onto a sheet of
 *  its own (pixels and their surface data: gbuffer.h), and the lighting
 *  draws it from there every frame, as a mesh the wind bends
 *  (Light_frame::Tree_sheet, lightrender.cc).
 *
 *  What stands in front of a tree must still cover it, wherever the tree
 *  has swayed to.  The picture is painted back to front, so that is:
 *  whatever was painted after the tree.  Every pixel of the picture
 *  remembers which trees had been met when it was painted (a bit each,
 *  ibuf8.h: 'tree_front'); a tree is left out wherever its bit is set.
 *  Trees that could reach the same pixel have different bits, and a tree
 *  that finds none free is painted the old way, and stands still.
 *
 *  Only part of the picture is painted most frames (where someone moved,
 *  and the strips that scroll into view), so all of this keeps from one
 *  painting to the next: a tree stays on its sheet, with its bit, until it
 *  leaves the view or the whole picture is painted again.  Among
 *  themselves, trees are drawn in the order they were painted in.
 */
class Tree_layer {
public:
	static Tree_layer& get();

	// How far (pixels) a tree may be moved from where it stands.
	static constexpr int reach = 10;

	// Before painting what's changed: if trees are to be kept apart from
	// now on, or no longer, the whole picture is painted again.
	void sync(Game_window* gwin);
	// Painting the world within this rectangle (the clip) starts.
	void begin_pass(Game_window* gwin, int x, int y, int w, int h);
	// Paint a tree, drawn at (lx, ly) (its hot spot), with its surface
	// data.  False if it has to be painted the old way.
	bool paint(Game_window* gwin, Game_object* obj, int lx, int ly, const Gbuf_stamp& stamp);
	// The world's painted.
	void end_pass(Game_window* gwin);

	// Whether a rectangle of the screen is near a tree kept here.
	bool near_tree(const TileRect& r) const;

	// For the dev console: off (trees painted the old way), or how far
	// they sway (1: as made).
	void set_off(bool off) {
		dev_off = off;
	}

	// A small creature that sits in a tree (a rook in its top) goes onto
	// the sheet too, and is drawn from there after its tree, swaying as
	// the tree does: in the picture it stayed where it was while the crown
	// moved under it.  Once a frame, before painting: begin_riders(),
	// ride() for each of them, end_riders().  'key' names the creature
	// from frame to frame and 'art' how it's drawn now (each is painted
	// onto the sheet once); 'tree' is the tree's object (only compared);
	// 'r' is where it's drawn on the screen, and 'paint' draws it into the
	// buffer given just as it would into the picture.  False if the tree
	// isn't on the sheet: then it belongs in the picture, as ever.
	void begin_riders();
	bool ride(Game_window* gwin, uint64 key, int art, const Game_object* tree, const TileRect& r,
			  const std::function<void(Image_buffer8*)>& paint);
	void end_riders();
	// How far aside (pixels) a tree's crown was bent when last drawn.
	float lean_of(const Game_object* tree) const;

	void set_sway(float times);
	void report(std::ostream& out) const;
	// A test: the picture with the trees put back in where they stand
	// (as the lighting would, without wind) against the picture painted
	// the old way.  Writes what differs; the count of pixels that do.
	// (And a picture of where, if a file is named.)
	int check(Game_window* gwin, std::ostream& out, const std::string& dump = std::string());

private:
	struct Entry {
		const Game_object* obj = nullptr;    // (Only compared, but while painting.)
		int      shape = 0, frame = 0;
		int      wx = 0, wy = 0;    // Its top left in the world (pixels).
		int      w = 0, h = 0;
		int      ax = 0, ay = 0;    // On the sheet.
		int      bit = 0;
		double   rank = 0;          // Painted later: greater.
		float    foot_x = 0, foot_y = 0, z = 0, height = 0;
		float    limber = 1;        // How much of the sway it takes: a bare tree hardly any.
		float    green = 1, solid = 1;    // (What says so: how much of its art is green, how much has its own all round.)
		float    skirt = 0;         // Leaves down to the ground round its foot (1) or a bare trunk (0).
		// Where it stands, for the order of two trees that weren't painted
		// in the same pass: the tiles it takes up (as ordinfo.h) and the
		// size of the rectangle it's sorted by.
		int      xleft = 0, xright = 0, yfar = 0, ynear = 0, zbot = 0, ztop = 0, zs = 0;
		int      sort_w = 0, sort_h = 0;
		bool     occludes = false;
		bool     visited = false;
		bool     fresh   = false;    // Met for the first time in this pass.
		bool     dead    = false;
		TileRect rect;               // On the screen now.
	};

	struct Rider {
		uint64             key  = 0;
		int                art  = 0;
		const Game_object* tree = nullptr;
		int                ax = 0, ay = 0, w = 0, h = 0;    // On the sheet.
		int                dx = 0, dy = 0;                  // Its top left from its tree's.
		bool               on   = false;                    // Drawn now.
		bool               seen = false;
	};

	std::vector<Entry>             entries;
	std::vector<Rider>             riders;
	bool                           riders_changed = false;
	std::vector<unsigned char>     index;
	std::vector<uint32>            surface;
	std::vector<uint32>            normal;
	std::unique_ptr<Image_buffer8> sheet;
	// The sheet's filled in rows ("shelves"), left to right.
	int shelf_x = 0, shelf_y = 0, shelf_h = 0;

	TileRect         pass;
	bool             in_pass   = false;
	bool             full      = false;
	bool             want_full = false;    // Paint it all again next time.
	bool             dev_off   = false;
	std::vector<int> visits;    // The trees met in this pass, in order.

	bool wanted(Game_window* gwin) const;
	void reset();
	bool alloc(int w, int h, int& ax, int& ay);
	void clear_place(int ax, int ay, int w, int h);
	void drop(Game_window* gwin, Entry& e);
	static int before(const Entry& a, const Entry& b);
	void mark(Game_window* gwin, const Entry& e);
	void place(Game_window* gwin, Entry& e) const;
	void publish();
};

#endif
