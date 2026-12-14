/*
 *  gbuffer.h - Per-pixel surface data for the lighting renderer.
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

#ifndef INCL_GBUFFER
#define INCL_GBUFFER 1

#include "common_types.h"

#include <algorithm>
#include <cmath>

/*
 *  The world is drawn in an oblique projection: raising something one lift
 *  moves it 4 pixels up and 4 pixels left.  Using "world units" where a tile
 *  is 8 units wide and a lift is 4 units tall, a world point (X, Y, Z) lands on
 *  screen pixel (X - Z, Y - Z).  So every screen pixel (sx, sy) is the ray
 *  (sx + t, sy + t, t), and knowing t (= Z of the visible surface) is enough to
 *  recover the full world position of that pixel.
 *
 *  While the game paints an object, the 8-bit buffer also records, for every
 *  pixel it writes, where that pixel's ray enters and leaves the object's 3D
 *  box and which way the surface faces there.  The lighting shaders use this
 *  to light each pixel in 3D and to trace shadows through the screen.
 *
 *  There are two planes of little-endian uint32s, read by the GPU as RGBA8:
 *
 *  Surface plane:
 *    R: Z where the ray leaves the box (the visible surface).
 *    G: Z where the ray enters the box (lets shadow rays pass behind things).
 *    B: Flags (box face and kind of pixel).
 *    A: Material (Gbuf::Material).
 *
 *  Normal plane:
 *    R, G: Surface normal X and Y, signed: 1-255 for -1 to 1, 128 for 0.
 *          Boxes' faces only face up, east or south, but the lie of the land
 *          (terrain.h) slopes every way.  Z (>= 0) follows.
 *    B:    Glow: how strongly the bright parts of a light source (flames,
 *          lantern glass) shine by themselves, 32 = 1.
 *    A:    Glow kind: 0 = the pixel's own bright colours shine (light
 *          sources); 1 = lit window glass, shining warm lamplight; 2 = magic
 *          aura in the pixel's own colours; 3 = portal (moongate); 4 =
 *          energy; 5 = poison; 6 = sleep; 7 = rift (the Black Gate); 8 =
 *          starlight (twinkling stars); 9 = a dragon (the fire within:
 *          its eyes and belly plates glow, its scales glimmer); 10 = a
 *          drake (likewise, green: crimson eyes, a red belly); 11 = gold (no
 *          light of its own: a metal sheen, glints flashing); 12 =
 *          leaves whose shadow falls whole, not dappled (palms, cacti;
 *          no light of its own); 13 timber, 14 masonry, 15 walls with mixed
 *          materials (Hd_object_table::Finish, no emission); 16-255 =
 *          magic aura of hue (A - 16) / 240.
 */
namespace Gbuf {
	enum Flags : uint8 {
		Face_top   = 0,
		Face_east  = 1,
		Face_south = 2,
		Face_mask  = 3,
		Unlit      = 4,    // Draw at full brightness (effects, unknown pixels).
		Ground     = 8,    // Flat terrain.
		Actor      = 16,
		Floating   = 32,    // Part of a ship: it stands in the water, it isn't shore.
		Bare       = 64,    // Nothing settles on it (snow): flags, signs.
		Door       = 128    // A door (no grass grows up it).
	};

	enum Material : uint8 {
		Solid   = 0,    // Walls, furniture, most things.
		Organic = 1,    // Trees, bushes, rocks: rounded.
		Roof    = 2,
		Person  = 3,
		Water   = 4,
		Swamp   = 5,    // Boggy ground with pools of murky water.
		Forest  = 6,    // Trees: rounded, and mist gathers where they're dense.
		Grass   = 7,    // Grassy ground: blades of grass grow from it.
		Sand    = 8,    // Sand, dirt, mud: takes footprints, kicks up dust.
		Void    = 9,    // The starry void of the ether: stars shine by themselves.
		Polished = 10,  // Polished floors: lights are mirrored in them.
		Cave     = 11,  // A cave's rock walls: water seeps down them, crystals glint in them.
		Track    = 12,  // A road's ruts: as sand, and puddles freeze in them.
		Stone    = 13,  // Rocks, boulders, mountains: rounded, as Organic, but
						// solid: their shadows aren't dappled, as leaves' are.
		Snow     = 14,  // Ground that's snow or ice in its art (Serpent Isle's
						// north): takes footprints, glitters; no moss or puddles.
		Lava     = 15   // Molten surface. The upper four bits are flags.
	};

	constexpr uint32 pack(int zfront, int zback, uint8 flags, uint8 material) {
		return uint32(std::clamp(zfront, 0, 255)) | (uint32(std::clamp(zback, 0, 255)) << 8) | (uint32(flags) << 16)
			   | (uint32(material) << 24);
	}

	inline uint32 pack_normal(float nx, float ny, float nz) {
		const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
		if (len <= 0) {
			return 128u | (128u << 8);
		}
		return uint32(128 + std::lround(127 * nx / len)) | (uint32(128 + std::lround(127 * ny / len)) << 8);
	}

	constexpr uint32 unlit_pixel  = pack(0, 0, Unlit, 0);
	constexpr uint32 ground_pixel = pack(0, 0, Face_top | Ground, 0);
	// In the material byte: snow only dusts it (small things, stony ground).
	constexpr uint8 Dusted = 0x80;
	// In the material byte: snow lies thick on it (pines).
	constexpr uint8 Laden = 0x40;
	// On Person only, snow never settles. Reuse those two material bits
	// for the party and the separate sprite drawn in the hand.
	constexpr uint8 Party = 0x80;
	constexpr uint8 Held  = 0x40;
	// In the material byte: an authored coast (not a wide river or pond).
	constexpr uint8 Coastal = 0x20;
	// In the material byte: a thin thing held up well off the ground (a
	// lattice roof on posts, an awning): in the shadow trace it's solid only
	// through its own thickness, the air under it open (a top is otherwise
	// solid all the way down, as a thing standing on the ground is).
	constexpr uint8 Raised = 0x10;
	constexpr uint32 up_normal    = 128u | (128u << 8);
}    // namespace Gbuf

/*
 *  What painting into an Image_buffer8 records in its G-buffer.
 */
struct Gbuf_stamp {
	enum Mode : uint8 {
		Constant,    // Every pixel gets 'value' and 'normal'.
		Box          // Pixels are projected onto a 3D box.
	};

	Mode   mode   = Constant;
	uint32 value  = Gbuf::unlit_pixel;
	uint32 normal = Gbuf::up_normal;
	// Box mode: the box in screen-relative world units.  The box covers
	// X in [xa, xb), Y in [ya, yb) and Z in [za, zb].
	int   xa = 0, xb = 0, ya = 0, yb = 0, za = 0, zb = 0;
	uint8 flags    = 0;
	uint8 material = Gbuf::Solid;
	// How far (in world units) the box's edges are rounded off.  Large values
	// make the whole object a smooth, rounded volume.
	float bevel = 2;
	// Side-face pixels less than this far below the top are treated as top
	// (level with it, facing up).  Hides the thin strips where neighbouring
	// roof pieces meet.
	int snap_top = 0;
	// The surface runs on past the box's east (south) side into the next
	// piece (a floor laid in pieces): no face there, nor an edge to round.
	bool joined_east  = false;
	bool joined_south = false;
	// With snap_top: the east (south) side is still a slope, rounding over
	// from the level top down to the ground (a mountain range's outer
	// edge), only drawn at the top's height.
	bool shoulder_east  = false;
	bool shoulder_south = false;
	// The box holds a slope, not a block (a mountain's side, drawn as one):
	// from its top along one side down to the ground along the other, the
	// way(s) it falls.  With two ways it's a corner: an outer one (the lower
	// of the two slopes: a hip), or an inner one (the higher: a valley).
	enum Ramp : uint8 {
		Ramp_east  = 1,
		Ramp_west  = 2,
		Ramp_south = 4,
		Ramp_north = 8,
		Ramp_inner = 16
	};
	uint8 ramp = 0;
	// How far its art rises (world units): its top edge is drawn that much
	// up the screen.  (The box may be taller: level with the tops beside it.)
	int ramp_rise = 0;
	// Where in the world (pixels) the box's X and Y 0 are, so the line a
	// slope's foot and brow are lit along wanders the same way from one
	// piece to the next, not ruled straight along the pieces' edges.
	int ramp_ox = 0;
	int ramp_oy = 0;

	// Smooth noise over the world's pixels, 0-1, a lump about 20 across.
	static float ramp_noise(int wx, int wy) {
		constexpr int cell = 20;
		auto          at   = [](int i, int j) {
            uint32 v = uint32(i) * 0x9e3779b1u ^ uint32(j) * 0x85ebca77u;
            v ^= v >> 15;
            v *= 0x2c1b3c6du;
            v ^= v >> 12;
            return float(v & 0xffffu) / 65535.0f;
		};
		auto floor_div = [](int a, int b) {
			return a >= 0 ? a / b : -((-a + b - 1) / b);
		};
		const int   i = floor_div(wx, cell);
		const int   j = floor_div(wy, cell);
		float       u = float(wx - i * cell) / cell;
		float       v = float(wy - j * cell) / cell;
		u             = u * u * (3 - 2 * u);
		v             = v * v * (3 - 2 * v);
		const float a = at(i, j) + (at(i + 1, j) - at(i, j)) * u;
		const float b = at(i, j + 1) + (at(i + 1, j + 1) - at(i, j + 1)) * u;
		return a + (b - a) * v;
	}
	// Glow for the normal plane (see above).
	uint8 glow = 0;
	uint8 glow_kind = 0;    // (See above.)
	// Only pixels at least this far up and to the left of the box's
	// south-east corner (screen pixels across plus down) glow: the tip of a
	// tall, thin light (a candlestick's flame), not its brass.
	int glow_min_e = -(1 << 20);
	// Glow for see-through (translucent) pixels, such as window glass,
	// which otherwise keep the data of whatever is behind them.
	uint8 pane_glow = 0;
	uint8 pane_kind = 1;
	// A flying carpet's cloth rippling in the air: how steep its waves are
	// (0: it lies still), how far through they are where world X and Y are
	// 0, and how much they turn per unit along X and Y (so they roll across
	// it as it flies).
	float ripple       = 0;
	float ripple_phase = 0;
	float ripple_kx    = 0;
	float ripple_ky    = 0;

	// The top's normal at world (X, Y), rippled: one wave rolling along
	// (kx, ky) and a lesser one slanting across it.  (Only slopes facing
	// east or south show: the normal plane keeps no others.)
	uint32 ripple_normal(int X, int Y) const {
		const float a  = ripple_kx * X + ripple_ky * Y - ripple_phase;
		const float b  = 0.62f * (ripple_ky * X - ripple_kx * Y) - 0.45f * ripple_phase + 1.7f;
		const float ca = std::cos(a);
		const float cb = 0.4f * std::cos(b);
		const float k  = std::max(std::sqrt(ripple_kx * ripple_kx + ripple_ky * ripple_ky), 1e-4f);
		const float sx = ripple / k * (ca * ripple_kx + 0.62f * cb * ripple_ky);
		const float sy = ripple / k * (ca * ripple_ky - 0.62f * cb * ripple_kx);
		return Gbuf::pack_normal(std::max(-sx, 0.0f), std::max(-sy, 0.0f), 1.0f);
	}

	// Record pane_glow for 'n' see-through pixels at 'nrm'.
	void stamp_pane(uint32* nrm, int n) const {
		for (int i = 0; i < n; ++i) {
			nrm[i] = (nrm[i] & 0xffffu) | (uint32(pane_glow) << 16) | (uint32(pane_kind) << 24);
		}
	}

	static Gbuf_stamp constant(uint32 v, uint32 n = Gbuf::up_normal) {
		Gbuf_stamp s;
		s.value  = v;
		s.normal = n;
		return s;
	}

	// Box for an object painted with its hot spot at screen (hx, hy), standing
	// on lift 'lift' and xtiles x ytiles x ztiles (lifts) big; 'ground' world
	// units higher still where the land rises (terrain.h: it's lit where the
	// land puts it, drawn where it always was).
	static Gbuf_stamp object_box(int hx, int hy, int lift, int xtiles, int ytiles, int ztiles, uint8 flags, int ground = 0) {
		Gbuf_stamp s;
		s.mode  = Box;
		s.za    = 4 * lift + ground;
		s.zb    = 4 * (lift + ztiles) + ground;
		s.xb    = hx + 1 + s.za;
		s.yb    = hy + 1 + s.za;
		s.xa    = s.xb - 8 * xtiles;
		s.ya    = s.yb - 8 * ytiles;
		s.flags = flags;
		return s;
	}

	// Raise the box 'h' world units along the line of sight: as standing on
	// land that much higher (terrain.h), drawn in the same place.
	void raise(int h) {
		if (mode != Box || h == 0) {
			return;
		}
		za += h;
		zb += h;
		xa += h;
		xb += h;
		ya += h;
		yb += h;
		if (glow_min_e > -(1 << 19)) {    // (Measured from the south-east corner.)
			glow_min_e += 2 * h;
		}
	}

	// A slope's pixels (see 'ramp').  Each is where the line of sight meets
	// the slope: how far up it (0 at its foot, 1 at its top) follows from
	// where on the screen it is, along X for a slope falling east or west,
	// along Y for one falling south or north.  A corner takes the lower of
	// its two slopes (outer) or the higher (inner), rounded where they meet;
	// the slope rounds over into the level top and out onto the ground, so
	// neither shows as a crease.
	void stamp_ramp(uint32* g, uint32* nrm, int x, int y, int n) const {
		const float w    = float(xb - xa);
		const float d    = float(yb - ya);
		const float rise = float(std::clamp(ramp_rise > 0 ? ramp_rise : zb - za, 1, int(std::min(w, d)) - 1));
		const float h    = float(zb - za);
		// How far up the slope, by the screen: the art's foot is drawn on the
		// ground (za up the screen), its top edge 'rise' higher.
		const bool  has_x = (ramp & (Ramp_east | Ramp_west)) != 0;
		const bool  has_y = (ramp & (Ramp_south | Ramp_north)) != 0;
		const float sy    = float(y + za);
		float       fy    = 0;
		float       ny    = 0;
		if (ramp & Ramp_south) {
			fy = (float(yb) - sy) / (d + rise);
			ny = h / d;
		} else if (ramp & Ramp_north) {
			fy = (sy - float(ya)) / (d - rise);
			ny = -h / d;
		}
		const bool inner = (ramp & Ramp_inner) != 0;
		for (int i = 0; i < n; ++i) {
			const float sx = float(x + i + za);
			float       fx = 0;
			float       nx = 0;
			if (ramp & Ramp_east) {
				fx = (float(xb) - sx) / (w + rise);
				nx = h / w;
			} else if (ramp & Ramp_west) {
				fx = (sx - float(xa)) / (w - rise);
				nx = -h / w;
			}
			float f;
			float ax = 1;    // How much of each slope's lie is the surface's here.
			float ay = 1;
			if (!has_x) {
				f  = fy;
				ax = 0;
			} else if (!has_y) {
				f  = fx;
				ay = 0;
			} else {
				// (Rounded over a fifth of the slope where the two meet.)
				const float k = std::clamp(0.5f + (fy - fx) / 0.4f, 0.0f, 1.0f);    // 1: X's is the lower.
				const float s = k * k * (3 - 2 * k);
				ax            = inner ? 1 - s : s;
				ay            = 1 - ax;
				f             = inner ? std::max(fx, fy) : std::min(fx, fy);
			}
			f = std::clamp(f, 0.0f, 1.0f);
			// (Rounding over at the brow, out at the foot: steepest halfway
			// down.  Both lines wander a little.)
			const float wob = 0.3f * (ramp_noise(ramp_ox + int(sx), ramp_oy + int(sy)) - 0.5f);
			auto        ease = [](float v) {
                v = std::clamp(v, 0.0f, 1.0f);
                return v * v * (3 - 2 * v);
			};
			const float lie = ease((f + wob) / 0.5f) * ease((1 - f - wob) / 0.55f);
			const int   t   = za + int(std::lround(f * h));
			g[i]             = Gbuf::pack(t, za, (flags & ~Gbuf::Face_mask) | Gbuf::Face_top, material);
			nrm[i]           = Gbuf::pack_normal(lie * ax * nx, lie * ay * ny, 1.0f)
							   | ((xb - (x + i)) + (yb - y) >= glow_min_e ? (uint32(glow) << 16) | (uint32(glow_kind) << 24) : 0);
		}
	}

	// Record 'n' pixels starting at screen (x, y) into the surface plane 'g'
	// and normal plane 'nrm' (each pointing at the pixel for (x, y)).
	void stamp(uint32* g, uint32* nrm, int x, int y, int n) const {
		if (mode == Constant) {
			std::fill_n(g, n, value);
			std::fill_n(nrm, n, normal);
			return;
		}
		if (ramp != 0 && zb > za && xb > xa && yb > ya) {
			stamp_ramp(g, nrm, x, y, n);
			return;
		}
		const int   ts  = yb - y;    // Ray leaves through the south face.
		const int   tn  = ya - y;    // Ray enters through the north side.
		const float inv = 1.0f / std::max(bevel, 0.5f);
		for (int i = 0; i < n; ++i) {
			const int sx   = x + i;
			int       tf   = zb;    // Leaves through the top...
			uint8     face = Gbuf::Face_top;
			if (!joined_east && xb - sx < tf) {    // ...or the east face...
				tf   = xb - sx;
				face = Gbuf::Face_east;
			}
			if (!joined_south && ts < tf) {    // ...or the south face.
				tf   = ts;
				face = Gbuf::Face_south;
			}
			// Sprite art often reaches outside the box; keep it on the box.
			tf     = std::clamp(tf, za, zb);
			int tb = std::max({xa - sx, tn, za});
			tb     = std::clamp(tb, za, tf);
			const uint32 glow_bits
					= (xb - sx) + ts >= glow_min_e ? (uint32(glow) << 16) | (uint32(glow_kind) << 24) : 0;
			if (snap_top > 0 && (face == Gbuf::Face_top || zb - tf < snap_top)) {
				// (A roof: all its top, level, so where pieces meet there's no
				// groove, nor edges turned away, shaded at dusk.)
				uint32 n = ripple > 0 ? ripple_normal(sx + zb, y + zb) : Gbuf::up_normal;
				if (shoulder_east || shoulder_south) {
					// (Turning further away from the top the further down that
					// side it is.  By the depth on each side, not by the face
					// the ray leaves through: towards its corner a piece's
					// south side counts as east, and along the range's edge,
					// where the next piece goes on east, each piece came out
					// a wedge.)
					const float h = float(std::max(zb - za, 1));
					auto slope    = [h](bool on, int depth) {
                        return on ? std::tan(1.1f * std::sqrt(std::clamp(float(depth), 0.0f, h) / h)) : 0.0f;
					};
					const float ex = slope(shoulder_east, zb - (xb - sx));
					const float ey = slope(shoulder_south, zb - ts);
					if (ex > 0 || ey > 0) {
						n = Gbuf::pack_normal(ex, ey, 1.0f);
					}
				}
				g[i]   = Gbuf::pack(zb, tb, flags | Gbuf::Face_top, material);
				nrm[i] = n | glow_bits;
				continue;
			}
			if (ripple > 0 && face == Gbuf::Face_top) {
				g[i]   = Gbuf::pack(tf, tb, flags | face, material);
				nrm[i] = ripple_normal(sx + tf, y + tf) | glow_bits;
				continue;
			}
			g[i] = Gbuf::pack(tf, tb, flags | face, material);

			// Normal: blend the faces the surface point is near, so edges are
			// rounded off over 'bevel' units.
			float d_east  = joined_east ? bevel + 1 : float(xb - (sx + tf));
			float d_south = joined_south ? bevel + 1 : float(ts - tf);
			float d_top   = float(zb - tf);
			switch (face) {    // The face we see is at distance 0.
			case Gbuf::Face_top:
				d_top = 0;
				break;
			case Gbuf::Face_east:
				d_east = 0;
				break;
			default:
				d_south = 0;
				break;
			}
			auto weight = [inv](float d) {
				const float w = std::clamp(1.0f - d * inv, 0.0f, 1.0f);
				return w * w;
			};
			nrm[i] = Gbuf::pack_normal(weight(d_east), weight(d_south), weight(d_top)) | glow_bits;
		}
	}
};

#endif
