/*
 *  treelayer.cc - Trees kept apart from the picture, so the wind can move them.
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

#include "treelayer.h"
#include "hdlights.h"

#include "exult_constants.h"
#include "gamewin.h"
#include "imagewin/gbuffer.h"
#include "imagewin/ibuf8.h"
#include "imagewin/iwin8.h"
#include "imagewin/lightrender.h"
#include "objs/objs.h"
#include "shapes/shapeinf.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <vector>

static_assert(Tree_layer::reach == Light_frame::Tree_sheet::reach, "the trees' reach, in both places");

namespace {
	constexpr int    sheet_w = Light_frame::Tree_sheet::width;
	constexpr int    sheet_h = Light_frame::Tree_sheet::height;
	constexpr int    side    = Light_frame::Tree_sheet::side;    // Clear columns to each side of a tree on the sheet.
	constexpr uint32 no_tree = 0xffffffffu;    // (The surface plane where the sheet's empty.)
	constexpr int    world   = c_num_tiles * c_tilesize;

	// How far a is from b round the world, the short way.
	int wrapped(int a, int b) {
		int d = (a - b) % world;
		if (d < -world / 2) {
			d += world;
		} else if (d >= world / 2) {
			d -= world;
		}
		return d;
	}

	TileRect grown(TileRect r) {
		r.enlarge(Tree_layer::reach);
		return r;
	}
}    // namespace

Tree_layer& Tree_layer::get() {
	static Tree_layer layer;
	return layer;
}

bool Tree_layer::wanted(Game_window* gwin) const {
	const Light_frame& frame = Light_frame::get();
	return !dev_off && frame.enabled && frame.effect_on[Light_frame::Fx_wind] && gwin->get_win()
		   && gwin->get_win()->get_paint_margin() > 0;
}

void Tree_layer::reset() {
	entries.clear();
	riders.clear();
	riders_changed = false;
	visits.clear();
	shelf_x = shelf_y = shelf_h = 0;
	Light_frame::get().tree_sheet.fresh.clear();
}

void Tree_layer::set_sway(float times) {
	Light_frame::get().tree_sheet.sway = times;
}

void Tree_layer::sync(Game_window* gwin) {
	const bool want = wanted(gwin);
	if (want != gwin->get_win()->get_tree_tracking()) {
		// (Trees go onto the sheet, or back into the picture: all of it.)
		reset();
		gwin->get_win()->set_tree_tracking(want);
		publish();
		gwin->set_all_dirty();
	} else if (want_full) {
		gwin->set_all_dirty();
	}
	want_full = false;
}

void Tree_layer::begin_pass(Game_window* gwin, int x, int y, int w, int h) {
	in_pass = false;
	visits.clear();
	Image_window8* win = gwin->get_win();
	pass               = TileRect(x, y, w, h);
	const TileRect all = gwin->get_paint_rect();
	full               = pass.intersect(all) == all;
	if (wanted(gwin) != win->get_tree_tracking()) {
		if (!full) {    // (sync() sees to it; until then, as it was.)
			want_full = true;
			if (!win->get_tree_tracking()) {
				return;
			}
		} else {
			reset();
			win->set_tree_tracking(wanted(gwin));
			publish();
		}
	}
	uint32* seen = nullptr;
	int     pitch;
	int     x0;
	int     y0;
	int     x1;
	int     y1;
	uint32* front = win->get_tree_planes(seen, pitch, x0, y0, x1, y1);
	if (!win->get_ib8() || !win->get_ib8()->get_gbuffer()) {
		return;    // (Painting into something else than the picture.)
	}
	if (!front) {
		if (!entries.empty()) {
			reset();
			publish();
		}
		return;
	}
	if (!sheet) {
		index.assign(size_t(sheet_w) * sheet_h, 0);
		surface.assign(size_t(sheet_w) * sheet_h, no_tree);
		normal.assign(size_t(sheet_w) * sheet_h, Gbuf::up_normal);
		sheet = std::make_unique<Image_buffer8>(sheet_w, sheet_h, sheet_w, index.data(), 0);
	}
	if (full) {
		reset();
	}
	for (Entry& e : entries) {
		e.visited = false;
		e.fresh   = false;
		place(gwin, e);    // (The view may have moved since.)
	}
	// Within the rectangle no tree's been met yet.
	const TileRect area = pass.intersect(TileRect(x0, y0, x1 - x0, y1 - y0));
	for (int row = area.y; row < area.y + area.h; row++) {
		std::fill_n(seen + row * pitch + area.x, std::max(area.w, 0), 0u);
		std::fill_n(front + row * pitch + area.x, std::max(area.w, 0), 0u);
	}
	in_pass = true;
}

bool Tree_layer::alloc(int w, int h, int& ax, int& ay) {
	// (Clear all round: some pixels to each side, one above and below.  The
	// meshes are a texel wider than the tree to each side, shifted by part of
	// a texel, and tree.frag looks one texel further for the side an edge
	// came from: the third column out.)
	w += 2 * side;
	h += 2;
	if (w > sheet_w || h > sheet_h) {
		return false;
	}
	if (shelf_x + w > sheet_w) {    // The next shelf.
		shelf_y += shelf_h;
		shelf_x = 0;
		shelf_h = 0;
	}
	if (shelf_y + h > sheet_h) {
		return false;
	}
	ax = shelf_x + side;
	ay = shelf_y + 1;
	shelf_x += w;
	shelf_h = std::max(shelf_h, h);
	return true;
}

// Record that a tree's been met: whatever is painted from now on where it
// could come to is in front of it.
void Tree_layer::mark(Game_window* gwin, const Entry& e) {
	uint32* seen = nullptr;
	int     pitch;
	int     x0;
	int     y0;
	int     x1;
	int     y1;
	if (!gwin->get_win()->get_tree_planes(seen, pitch, x0, y0, x1, y1)) {
		return;
	}
	const TileRect area = grown(e.rect).intersect(pass).intersect(TileRect(x0, y0, x1 - x0, y1 - y0));
	const uint32   bit  = 1u << e.bit;
	for (int row = area.y; row < area.y + area.h; row++) {
		uint32* s = seen + row * pitch + area.x;
		for (int i = 0; i < area.w; i++) {
			s[i] |= bit;
		}
	}
}

// A tree's gone (or moved): nothing is in front of it any more, so its bit
// is free for another.
void Tree_layer::drop(Game_window* gwin, Entry& e) {
	e.dead       = true;
	uint32* seen = nullptr;
	int     pitch;
	int     x0;
	int     y0;
	int     x1;
	int     y1;
	uint32* front = gwin->get_win()->get_tree_planes(seen, pitch, x0, y0, x1, y1);
	if (!front) {
		return;
	}
	const TileRect area = grown(e.rect).intersect(TileRect(x0, y0, x1 - x0, y1 - y0));
	const uint32   keep = ~(1u << e.bit);
	for (int row = area.y; row < area.y + area.h; row++) {
		uint32* s = seen + row * pitch + area.x;
		uint32* f = front + row * pitch + area.x;
		for (int i = 0; i < area.w; i++) {
			s[i] &= keep;
			f[i] &= keep;
		}
	}
}

// Where a tree is on the screen now.
void Tree_layer::place(Game_window* gwin, Entry& e) const {
	e.rect = TileRect(wrapped(e.wx, gwin->get_view_px()), wrapped(e.wy, gwin->get_view_py()), e.w, e.h);
}

bool Tree_layer::paint(Game_window* gwin, Game_object* obj, int lx, int ly, const Gbuf_stamp& stamp) {
	if (!in_pass) {
		return false;
	}
	// What lies on the ground, ferns and creepers, stays in the picture:
	// it has no trunk to bend, so all of it slid over the ground; and its
	// art is a lattice a pixel wide, with the ground showing through,
	// which can't be drawn between the texels (what's behind a tree where
	// it has moved off a texel is only known a whole texel at a time).
	if (obj->get_info().get_3d_height() < 3 && Hd_object_table::get().finish(obj->get_shapenum()) != Hd_object_table::Brush) {
		return false;
	}
	const TileRect r = gwin->get_shape_rect(obj);
	if (r.w <= 0 || r.h <= 0) {
		return false;
	}
	const int wx    = ((r.x + gwin->get_view_px()) % world + world) % world;
	const int wy    = ((r.y + gwin->get_view_py()) % world + world) % world;
	int       found = -1;
	for (size_t i = 0; i < entries.size(); i++) {
		if (!entries[i].dead && entries[i].obj == obj) {
			found = int(i);
			break;
		}
	}
	if (found >= 0) {
		Entry& e = entries[found];
		if (e.shape != obj->get_shapenum() || e.frame != obj->get_framenum() || e.wx != wx || e.wy != wy || e.w != r.w
			|| e.h != r.h) {
			drop(gwin, e);    // (Not as it was: anew.)
			found = -1;
		} else if (e.visited) {
			return true;
		}
	}
	if (found < 0) {
		// Met for the first time: it can only be taken out of the picture
		// if all of it that's in the picture is being painted now (else
		// the rest of it would stay there, standing still).
		const TileRect shown = r.intersect(gwin->get_paint_rect());
		if (want_full || (!full && pass.intersect(shown) != shown)) {
			return false;
		}
		uint32 used = 0;
		for (const Entry& o : entries) {
			if (!o.dead && grown(o.rect).intersects(grown(r))) {
				used |= 1u << o.bit;
			}
		}
		if (used == 0xffffffffu) {
			return false;    // (Too many trees in one place: this one stands still.)
		}
		int bit = 0;
		while ((used >> bit) & 1u) {
			bit++;
		}
		int ax;
		int ay;
		if (!alloc(r.w, r.h, ax, ay)) {
			want_full = !full;    // (The sheet's full of trees long gone.)
			return false;
		}
		clear_place(ax, ay, r.w, r.h);
		sheet->place(index.data(), surface.data(), normal.data(), ax - r.x, ay - r.y);
		sheet->set_clip(r.x, r.y, r.w, r.h);
		sheet->set_gstamp(stamp);
		Image_buffer8* prev = gwin->push_render_target(sheet.get());
		obj->paint();
		gwin->pop_render_target(prev);
		// (As painting it into the picture would: it hides the glass
		// painted before it.)
		if (Image_buffer8* glass = gwin->get_win()->get_glass_buffer()) {
			for (int row = 0; row < r.h; row++) {
				const uint32* s = surface.data() + size_t(ay + row) * sheet_w + ax;
				for (int i = 0; i < r.w;) {
					if (s[i] == no_tree) {
						i++;
						continue;
					}
					int n = 1;
					while (i + n < r.w && s[i + n] != no_tree) {
						n++;
					}
					glass->fill8(255, n, 1, r.x + i, r.y + row);
					i += n;
				}
			}
		}
		Entry e;
		e.obj   = obj;
		e.shape = obj->get_shapenum();
		e.frame = obj->get_framenum();
		e.wx    = wx;
		e.wy    = wy;
		e.w     = r.w;
		e.h     = r.h;
		e.ax    = ax;
		e.ay    = ay;
		e.bit   = bit;
		e.fresh = true;
		e.rank  = std::numeric_limits<double>::quiet_NaN();
		// Its foot: the middle of the tiles it stands on.
		const Shape_info& info = obj->get_info();
		e.foot_x               = float(lx - 4 * info.get_3d_xtiles(e.frame) + 1 - r.x);
		e.foot_y               = float(ly - 4 * info.get_3d_ytiles(e.frame) + 1 - r.y);
		e.z                    = float(stamp.za);
		e.height               = float(std::max(4 * info.get_3d_height(), 8));
		// How much it sways: a tree in leaf (or needles) all the way, a
		// dead one, bare branches, hardly at all.  Told by its art: bare
		// if little of it is green, by day, and it's all thin (few of its
		// pixels have its own on all four sides: a crown in autumn colours
		// has most of them so).
		if (const unsigned char* day = gwin->get_win()->get_albedo_palette()) {
			const auto step = [](float a, float b, float x) {
				const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
				return t * t * (3.0f - 2.0f * t);
			};
			int        all = 0, green = 0, inner = 0;
			const auto tree = [&](int x, int y) {
				return x >= 0 && y >= 0 && x < r.w && y < r.h && surface[size_t(ay + y) * sheet_w + ax + x] != no_tree;
			};
			for (int row = 0; row < r.h; row++) {
				for (int i = 0; i < r.w; i++) {
					if (!tree(i, row)) {
						continue;
					}
					const unsigned char* c = day + 3 * index[size_t(ay + row) * sheet_w + ax + i];
					all++;
					green += c[1] * 100 > c[0] * 105 && c[1] * 100 > c[2] * 115;
					inner += tree(i - 1, row) && tree(i + 1, row) && tree(i, row - 1) && tree(i, row + 1);
				}
			}
			// Whether its leaves come down to the ground round its foot (a
			// fir, a bushy tree) or it stands on a bare trunk: how wide its
			// art is in the rows about its foot, of its widest row.
			int widest = 0, about = 0, rows = 0;
			for (int row = 0; row < r.h; row++) {
				int n = 0;
				for (int i = 0; i < r.w; i++) {
					n += tree(i, row);
				}
				widest = std::max(widest, n);
				if (std::abs(row - int(e.foot_y)) <= 3) {
					about += n;
					rows++;
				}
			}
			e.skirt  = widest && rows ? step(0.3f, 0.55f, float(about) / float(rows * widest)) : 0.0f;
			e.green  = all ? float(green) / float(all) : 1.0f;
			e.solid  = all ? float(inner) / float(all) : 1.0f;
			e.limber = 0.12f + 0.88f * std::max(step(0.05f, 0.25f, e.green), step(0.58f, 0.7f, e.solid));
		}
		e.rect                 = r;
		const Tile_coord at    = obj->get_tile();
		e.zs                   = info.get_3d_height();
		e.xright               = at.tx;
		e.xleft                = at.tx - info.get_3d_xtiles(e.frame) + 1;
		e.ynear                = at.ty;
		e.yfar                 = at.ty - info.get_3d_ytiles(e.frame) + 1;
		e.zbot                 = e.zs ? at.tz : at.tz - 1;
		e.ztop                 = at.tz + e.zs - 1;
		const TileRect sorted  = gwin->get_sort_rect(obj);
		e.sort_w               = sorted.w;
		e.sort_h               = sorted.h;
		e.occludes             = info.occludes();
		// (With the clear pixels round it: the meshes look that far, for
		// where a tree's edge laps over the texel beside it, and the
		// card's copy of the sheet starts out as anything.)
		Light_frame::get().tree_sheet.fresh.push_back({ax - side, ay - 1, r.w + 2 * side, r.h + 2});
		found = int(entries.size());
		entries.push_back(e);
	}
	Entry& e  = entries[found];
	e.visited = true;
	e.rect    = r;
	mark(gwin, e);
	visits.push_back(found);
	return true;
}

// A place on the sheet made empty, with the pixels round it, which must be
// clear: the sheet may have held other trees there before.
void Tree_layer::clear_place(int ax, int ay, int w, int h) {
	for (int row = -1; row <= h; row++) {
		const size_t at = size_t(ay + row) * sheet_w + ax - side;
		std::fill_n(index.begin() + at, w + 2 * side, static_cast<unsigned char>(0));
		std::fill_n(surface.begin() + at, w + 2 * side, no_tree);
		std::fill_n(normal.begin() + at, w + 2 * side, Gbuf::up_normal);
	}
}

void Tree_layer::begin_riders() {
	for (Rider& o : riders) {
		o.seen = false;
	}
}

bool Tree_layer::ride(
		Game_window* gwin, uint64 key, int art, const Game_object* tree, const TileRect& r,
		const std::function<void(Image_buffer8*)>& paint) {
	if (in_pass || !sheet || !tree || r.w <= 0 || r.h <= 0 || !gwin->get_win()->get_tree_tracking()) {
		return false;
	}
	const Entry* its = nullptr;
	for (const Entry& e : entries) {
		if (!e.dead && e.obj == tree) {
			its = &e;
			break;
		}
	}
	if (!its) {
		return false;
	}
	Rider* found = nullptr;
	for (Rider& o : riders) {
		if (o.key == key && o.art == art && o.w == r.w && o.h == r.h) {
			found = &o;
			break;
		}
	}
	if (!found) {
		int ax;
		int ay;
		if (!alloc(r.w, r.h, ax, ay)) {
			return false;    // (The sheet's full: in the picture till it's made anew.)
		}
		clear_place(ax, ay, r.w, r.h);
		sheet->place(index.data(), surface.data(), normal.data(), ax - r.x, ay - r.y);
		sheet->set_clip(r.x, r.y, r.w, r.h);
		paint(sheet.get());
		Light_frame::get().tree_sheet.fresh.push_back({ax - side, ay - 1, r.w + 2 * side, r.h + 2});
		Rider o;
		o.key = key;
		o.art = art;
		o.ax  = ax;
		o.ay  = ay;
		o.w   = r.w;
		o.h   = r.h;
		riders.push_back(o);
		found = &riders.back();
	}
	const int dx = r.x - wrapped(its->wx, gwin->get_view_px());
	const int dy = r.y - wrapped(its->wy, gwin->get_view_py());
	if (!found->on || found->tree != tree || found->dx != dx || found->dy != dy) {
		riders_changed = true;
	}
	found->tree = tree;
	found->dx   = dx;
	found->dy   = dy;
	found->on   = true;
	found->seen = true;
	return true;
}

void Tree_layer::end_riders() {
	for (Rider& o : riders) {
		if (o.on && !o.seen) {
			o.on           = false;
			riders_changed = true;
		}
	}
	if (riders_changed) {
		riders_changed = false;
		publish();
	}
}

float Tree_layer::lean_of(const Game_object* tree) const {
	const Light_frame::Tree_sheet& out = Light_frame::get().tree_sheet;
	for (const Entry& e : entries) {
		if (e.dead || e.obj != tree) {
			continue;
		}
		for (size_t i = 0; i < out.sprites.size() && i < out.bent.size(); i++) {
			if (out.sprites[i].ax == e.ax && out.sprites[i].ay == e.ay) {
				return out.bent[i];
			}
		}
		break;
	}
	return 0.0f;
}

/*
 *  Which of two trees is painted first: -1 if a, 1 if b, 0 if it's all one.
 *  As Game_object::compare() (objs.cc) orders two things that stand still,
 *  by the tiles they take up; for two trees that overlap but were never
 *  painted in the same pass, so that the order they were painted in can't
 *  tell.
 */
int Tree_layer::before(const Entry& a, const Entry& b) {
	auto ranges = [](int from1, int to1, int from2, int to2, int& cmp, bool& over) {
		over = to1 >= from2 && to2 >= from1;
		cmp  = to1 < from2 ? -1 : to2 < from1 ? 1 : from1 < from2 ? -1 : from1 > from2 ? 1 : to1 < to2 ? 1 : to1 > to2 ? -1 : 0;
	};
	int  xcmp;
	int  ycmp;
	int  zcmp;
	bool xover;
	bool yover;
	bool zover;
	ranges(a.xleft, a.xright, b.xleft, b.xright, xcmp, xover);
	ranges(a.yfar, a.ynear, b.yfar, b.ynear, ycmp, yover);
	ranges(a.zbot, a.ztop, b.zbot, b.ztop, zcmp, zover);
	if (!xcmp && !ycmp && !zcmp) {
		return a.sort_w < b.sort_w && a.sort_h < b.sort_h ? -1 : a.sort_w > b.sort_w && a.sort_h > b.sort_h ? 1 : 0;
	}
	if (xover && yover && zover) {
		if (!a.zs) {
			return !b.zs ? 0 : -1;
		} else if (!b.zs) {
			return 1;
		}
		if (a.zbot == b.zbot && a.zs - b.zs > 1) {
			return 1;
		}
	}
	if (xcmp >= 0 && ycmp >= 0 && zcmp >= 0) {
		return 1;
	}
	if (xcmp <= 0 && ycmp <= 0 && zcmp <= 0) {
		return -1;
	}
	if (yover) {
		if (xover) {
			return zcmp || !Game_object::order_beside ? zcmp : ycmp;
		} else if (zover || !zcmp || xcmp == zcmp) {
			return xcmp;
		} else if (a.ztop / 5 < b.zbot / 5 && b.occludes) {
			return -1;
		} else if (b.ztop / 5 < a.zbot / 5 && a.occludes) {
			return 1;
		}
		return 0;
	} else if (xover) {
		return zover || !zcmp || ycmp == zcmp ? ycmp : 0;
	} else if (xcmp == -1) {
		return ycmp == -1 && (zover || zcmp <= 0) ? -1 : 0;
	} else if (ycmp == 1) {
		return zover || zcmp >= 0 ? 1 : a.ztop / 5 < b.zbot / 5 ? -1 : 0;
	}
	return 0;
}

void Tree_layer::end_pass(Game_window* gwin) {
	if (!in_pass) {
		return;
	}
	in_pass = false;
	// Where each is now.  Those not met where they'd have been painted are
	// gone, and so are those that have left the picture.
	const TileRect shown = grown(gwin->get_paint_rect());
	for (Entry& e : entries) {
		if (e.dead) {
			continue;
		}
		place(gwin, e);
		if (!e.rect.intersects(shown) || (!e.visited && e.rect.intersects(pass))) {
			drop(gwin, e);
		}
	}
	entries.erase(
			std::remove_if(
					entries.begin(), entries.end(),
					[](const Entry& e) {
						return e.dead;
					}),
			entries.end());
	// The order they're drawn in, back to front: by where they stand, as
	// the game orders what it paints (before()); and where that doesn't
	// tell for two that overlap, the one further south in front, then the
	// one further east.  Not the order they were painted in: with nothing
	// to say which of two comes first, either may be painted first, in one
	// pass this one and in the next the other, as what else is painted
	// brings them up; and a palm that came in with a strip of the picture
	// was drawn over the one in front of it till all was painted anew.
	{
		const size_t     n = entries.size();
		std::vector<int> by(n);
		for (size_t i = 0; i < n; i++) {
			by[i] = int(i);
		}
		auto nearer = [this](int a, int b) {
			const Entry& x = entries[a];
			const Entry& y = entries[b];
			return std::tie(x.ynear, x.xright, x.wy, x.wx) < std::tie(y.ynear, y.xright, y.wy, y.wx);
		};
		std::sort(by.begin(), by.end(), nearer);
		// (after[i]: how many of those it overlaps must be drawn before it
		// and aren't yet.)
		std::vector<std::vector<int>> next(n);
		std::vector<int>              after(n, 0);
		for (size_t i = 0; i < n; i++) {
			for (size_t j = i + 1; j < n; j++) {
				const int a = by[i];
				const int b = by[j];
				if (!grown(entries[a].rect).intersects(grown(entries[b].rect))) {
					continue;
				}
				// If neither footprint wins, a tall canopy covers the
				// low brush beneath it. Otherwise retain the stable order.
				const int order = before(entries[a], entries[b]);
				const bool canopy = entries[a].zs >= 4 && entries[b].zs <= 2
									&& entries[a].rect.intersects(entries[b].rect);
				if (order < 0 || (order == 0 && !canopy)) {
					next[a].push_back(b);
					after[b]++;
				} else {
					next[b].push_back(a);
					after[a]++;
				}
			}
		}
		std::vector<bool> done(n, false);
		for (size_t k = 0; k < n; k++) {
			int pick = -1;
			for (size_t i = 0; i < n && pick < 0; i++) {
				if (!done[by[i]] && after[by[i]] == 0) {
					pick = by[i];
				}
			}
			// (Going round in a ring, as the game's order can: the one
			// furthest back.)
			for (size_t i = 0; i < n && pick < 0; i++) {
				if (!done[by[i]]) {
					pick = by[i];
				}
			}
			done[pick]         = true;
			entries[pick].rank = double(k);
			for (const int o : next[pick]) {
				after[o]--;
			}
		}
	}
	visits.clear();
	publish();
}

void Tree_layer::publish() {
	Light_frame::Tree_sheet& out = Light_frame::get().tree_sheet;
	out.index                    = index.empty() ? nullptr : index.data();
	out.surface                  = surface.empty() ? nullptr : surface.data();
	out.normal                   = normal.empty() ? nullptr : normal.data();
	std::vector<const Entry*> order;
	order.reserve(entries.size());
	for (const Entry& e : entries) {
		order.push_back(&e);
	}
	std::stable_sort(order.begin(), order.end(), [](const Entry* a, const Entry* b) {
		return a->rank < b->rank;
	});
	out.sprites.clear();
	for (const Entry* e : order) {
		Light_frame::Tree_sprite s;
		s.x      = e->rect.x;
		s.y      = e->rect.y;
		s.w      = e->w;
		s.h      = e->h;
		s.ax     = e->ax;
		s.ay     = e->ay;
		s.foot_x = e->foot_x;
		s.foot_y = e->foot_y;
		s.z      = e->z;
		s.height = e->height;
		// Where it bends from: its foot, on a trunk; with leaves to the
		// ground, the lowest of them (compose_scene).
		s.low    = e->skirt * std::max(float(e->h) - e->foot_y, 0.0f);
		s.top    = std::max(e->foot_y + s.low, 8.0f);
		s.skirt  = e->skirt;
		s.limber = e->limber;
		s.bit    = e->bit;
		out.sprites.push_back(s);
		// What sits in it, straight after it: a part of it, as far as the
		// wind goes (its foot is the tree's, so it's bent just the same),
		// and behind whatever is in front of the tree.
		for (const Rider& o : riders) {
			if (!o.on || o.tree != e->obj) {
				continue;
			}
			Light_frame::Tree_sprite t = s;
			t.x += o.dx;
			t.y += o.dy;
			t.w      = o.w;
			t.h      = o.h;
			t.ax     = o.ax;
			t.ay     = o.ay;
			t.foot_x = s.foot_x - float(o.dx);
			t.foot_y = s.foot_y - float(o.dy);
			out.sprites.push_back(t);
		}
	}
}

bool Tree_layer::near_tree(const TileRect& r) const {
	for (const Entry& e : entries) {
		if (grown(e.rect).intersects(r)) {
			return true;
		}
	}
	return false;
}

void Tree_layer::report(std::ostream& out) const {
	int riding = 0;
	for (const Rider& o : riders) {
		riding += o.on ? 1 : 0;
	}
	out << riding << " sitting in them; ";
	out << entries.size() << " trees on the sheet (" << (dev_off ? "off" : "on") << "), filled to row " << shelf_y + shelf_h << " of "
		<< sheet_h << ", sway x" << Light_frame::get().tree_sheet.sway << std::endl;
	for (const Entry& e : entries) {
		out << "  shape " << e.shape << ":" << e.frame << " at " << e.rect.x << "," << e.rect.y << " " << e.w << "x" << e.h
			<< " bit " << e.bit << " rank " << e.rank << " foot " << e.foot_x << "," << e.foot_y << " tall " << e.height << " limber " << e.limber << " (green " << e.green << ", solid " << e.solid << ") skirt " << e.skirt
			<< std::endl;
	}
}

int Tree_layer::check(Game_window* gwin, std::ostream& out, const std::string& dump) {
	Image_window8* win = gwin->get_win();
	uint32*        seen = nullptr;
	int            pitch;
	int            x0;
	int            y0;
	int            x1;
	int            y1;
	const uint32* front = win->get_tree_planes(seen, pitch, x0, y0, x1, y1);
	if (!front) {
		out << "trees aren't drawn apart now" << std::endl;
		return -1;
	}
	gwin->paint_dirty();    // (What's moved since the picture was last painted.)
	front                     = win->get_tree_planes(seen, pitch, x0, y0, x1, y1);
	const TileRect       area = gwin->get_paint_rect().intersect(TileRect(x0, y0, x1 - x0, y1 - y0));
	const unsigned char* bits = win->get_ib8()->get_bits();
	const int            lw   = int(win->get_ib8()->get_line_width());
	std::vector<unsigned char> made(size_t(area.w) * area.h);
	std::vector<int>           owner(size_t(area.w) * area.h, -1);    // (Which tree's each pixel is.)
	for (int y = 0; y < area.h; y++) {
		std::copy_n(bits + (area.y + y) * lw + area.x, area.w, made.begin() + size_t(y) * area.w);
	}
	// The trees, back to front, each pixel unless something's in front.
	std::vector<const Entry*> order;
	for (const Entry& e : entries) {
		order.push_back(&e);
	}
	std::stable_sort(order.begin(), order.end(), [](const Entry* a, const Entry* b) {
		return a->rank < b->rank;
	});
	for (const Entry* e : order) {
		for (int v = 0; v < e->h; v++) {
			for (int u = 0; u < e->w; u++) {
				const size_t at = size_t(e->ay + v) * sheet_w + e->ax + u;
				const int    sx = e->rect.x + u;
				const int    sy = e->rect.y + v;
				if (surface[at] == no_tree || !area.has_point(sx, sy) || ((front[sy * pitch + sx] >> e->bit) & 1u)) {
					continue;
				}
				made[size_t(sy - area.y) * area.w + (sx - area.x)]  = index[at];
				owner[size_t(sy - area.y) * area.w + (sx - area.x)] = int(e - entries.data());
			}
		}
	}
	const size_t             count = entries.size();
	const std::vector<Entry> were  = entries;    // (Painting the old way clears them.)
	struct Told {
		int shape, frame, x, y, bit;
		double rank;
		int wrong = 0;
		std::map<int, int> under;    // (What the old way has there instead: which tree, -1 none.)
		std::map<int, int> way;      // (before() of this tree and that.)
	};
	std::vector<Told> told;
	for (const Entry& e : were) {
		told.push_back({e.shape, e.frame, e.rect.x, e.rect.y, e.bit, e.rank});
	}
	int bare = 0;    // (Wrong where no tree is drawn.)
	// The old way.
	const bool was_off = dev_off;
	dev_off            = true;
	gwin->paint();
	bits = win->get_ib8()->get_bits();
	int wrong = 0;
	int bx0 = 1 << 20, by0 = 1 << 20, bx1 = -(1 << 20), by1 = -(1 << 20);
	for (int y = 0; y < area.h; y++) {
		for (int x = 0; x < area.w; x++) {
			if (made[size_t(y) * area.w + x] != bits[(area.y + y) * lw + area.x + x]) {
				wrong++;
				const int who = owner[size_t(y) * area.w + x];
				if (who >= 0) {
					told[who].wrong++;
					// (Which other tree has the old way's pixel there.)
					int other = -1;
					for (size_t n = 0; n < count && other < 0; n++) {
						const Entry& o = were[n];
						const int    u = area.x + x - o.rect.x;
						const int    v = area.y + y - o.rect.y;
						if (int(n) != who && u >= 0 && v >= 0 && u < o.w && v < o.h) {
							const size_t at = size_t(o.ay + v) * sheet_w + o.ax + u;
							if (surface[at] != no_tree && index[at] == bits[(area.y + y) * lw + area.x + x]) {
								other = int(n);
							}
						}
					}
					told[who].under[other]++;
					if (other >= 0) {
						told[who].way[other] = before(were[who], were[other]);
					}
				} else {
					bare++;
				}
				bx0 = std::min(bx0, area.x + x);
				by0 = std::min(by0, area.y + y);
				bx1 = std::max(bx1, area.x + x);
				by1 = std::max(by1, area.y + y);
			}
		}
	}
	if (wrong && !dump.empty()) {
		// (Grey: the same; white: only with the trees put back; black:
		// only the old way.)
		std::ofstream f(dump, std::ios::binary);
		f << "P5\n" << area.w << " " << area.h << "\n255\n";
		for (int y = 0; y < area.h; y++) {
			for (int x = 0; x < area.w; x++) {
				const unsigned char a = made[size_t(y) * area.w + x];
				const unsigned char b = bits[(area.y + y) * lw + area.x + x];
				f.put(char(a == b ? 90 + (a & 31) : b == 0 || a > b ? 255 : 0));
			}
		}
	}
	dev_off = was_off;
	gwin->paint();
	out << count << " trees; " << wrong << " pixels differ from the picture painted the old way";
	if (wrong) {
		out << ", within " << bx0 << "," << by0 << " to " << bx1 << "," << by1;
	}
	out << std::endl;
	// (Whose they are: the tree drawn there with the trees put back.)
	if (wrong) {
		if (bare) {
			out << "    " << bare << " where no tree is drawn" << std::endl;
		}
		for (const Told& t : told) {
			if (t.wrong) {
				out << "    " << t.wrong << " of shape " << t.shape << ":" << t.frame << " at " << t.x << "," << t.y << " bit " << t.bit
					<< " rank " << t.rank << std::endl;
				for (const auto& [n, c] : t.under) {
					if (n < 0) {
						out << "      " << c << " where the old way has no tree's pixel" << std::endl;
					} else {
						out << "      " << c << " where it has that of shape " << told[n].shape << ":" << told[n].frame << " at " << told[n].x
							<< "," << told[n].y << " bit " << told[n].bit << " rank " << told[n].rank << " (by where they stand: "
							<< t.way.at(n) << ")" << std::endl;
					}
				}
			}
		}
	}
	return wrong;
}
