#version 450
#extension GL_GOOGLE_include_directive : require

/*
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
 */
/*
 *  tree.frag - Puts the trees into the picture, swaying.
 *
 *  The game paints the world without its trees; each tree is on a sheet of
 *  its own (treelayer.h).  This makes one plane of the scene the other
 *  shaders read (pixels, surface or normals: run once for each): first the
 *  picture's plane is copied, then every tree is drawn over it from the
 *  sheet, back to front, as a mesh the wind has bent (lightrender.cc).
 *
 *  A tree's pixel is left out where the picture's pixel was painted after
 *  the tree, so is in front of it: u_front has a bit for each tree there.
 *
 *  Which plane it is, is told by pass.x: 0 the pixels, 1 the surface, 2 the
 *  normals.  At 4 the trees alone are drawn, for where each laps over the
 *  texel beside it (below); 3 is the pixels' plane again, copied from the
 *  one made at 0 with that put in.  What's drawn is told by the colour:
 *  white, it's the picture, copied; a tree's has no green, in red its
 *  bit + 1, in 64ths, and in blue its place in the order they're drawn in
 *  (from 1, in 255ths); v_uv is then its place on the sheet in texels.
 *
 *  The pixels' plane then holds, with the pixel in red, where each tree
 *  stands between the texels and what's in front of it: see swayed() in
 *  frame.glsl.
 */

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 1) uniform sampler2D u_plane;    // The picture's plane.
layout(set = 2, binding = 2) uniform sampler2D u_sheet;    // The sheet's, the same plane.  (At pass 3: where the trees lap over.)
layout(set = 2, binding = 3) uniform sampler2D u_cover;    // The sheet's surface plane: alpha 1 = no tree there.
layout(set = 2, binding = 4) uniform sampler2D u_front;    // The trees each pixel of the picture is in front of.

#include "frame.glsl"

// Is the picture's pixel at 'at' in front of the tree with this bit?
bool before(ivec2 at, int bit) {
	at          = clamp(at, ivec2(0), ivec2(tex_size.xy) - 1);
	ivec4 front = ivec4(texelFetch(u_front, at, 0) * 255.0 + 0.5);
	int   part  = bit < 8 ? front.r : bit < 16 ? front.g : bit < 24 ? front.b : front.a;
	return ((part >> (bit & 7)) & 1) != 0;
}

void main() {
	if (v_color.g > 0.5) {
		ivec2 here = ivec2(floor(v_uv * tex_size.xy));
		o_color    = texelFetch(u_plane, here, 0);
		if (pass.x > 2.5) {
			// The pixels' plane, once the trees are in it: where a tree
			// laps over the texel beside its own (found at pass 4, below)
			// that goes in blue, for swayed() of frame.glsl; if the tree's
			// still the one seen on its own texel there.
			int over = int(texelFetch(u_sheet, here, 0).r * 255.0 + 0.5);
			// (Till here blue was the tree's place in the order they're
			// drawn in: a tree's texel beside one of a tree in front of it
			// has that marked, as it has what the picture has in front.)
			int kind = int(o_color.g * 255.0 + 0.5);
			if (kind >= 128) {
				int rank = int(o_color.b * 255.0 + 0.5);
				int a    = int(o_color.a * 255.0 + 0.5);
				for (int side = -1; side <= 1; side += 2) {
					ivec2 q = clamp(here + ivec2(side, 0), ivec2(0), ivec2(tex_size.xy) - 1);
					vec4  n = texelFetch(u_plane, q, 0);
					if (int(n.g * 255.0 + 0.5) >= 128 && int(n.b * 255.0 + 0.5) > rank) {
						a |= side < 0 ? 16 : 32;
					}
				}
				o_color.a = float(a) / 255.0;
			}
			o_color.b = 0.0;
			if (over != 0) {
				ivec2 q   = clamp(here + ivec2(over > 64 ? -1 : 1, 0), ivec2(0), ivec2(tex_size.xy) - 1);
				int   its = int(texelFetch(u_plane, q, 0).g * 255.0 + 0.5);
				if (its >= 128 && abs((its & 127) - over) <= 1) {
					o_color.b = float(over) / 255.0;
				}
			}
		}
		return;
	}
	int   bit  = int(v_color.r * 64.0 + 0.5) - 1;
	ivec2 at   = ivec2(floor(v_uv));
	bool  own  = texelFetch(u_cover, at, 0).a <= 0.99;
	ivec2 here = ivec2(gl_FragCoord.xy);
	if (before(here, bit)) {
		discard;
	}
	if (pass.x > 3.5) {
		// Where the trees lap over: the tree stands a part of a texel off
		// its own texels, so its texel next to this one reaches over this
		// one by that part.  That's written here, as the trees are drawn,
		// back to front: how far off the tree stands (as green of the
		// pixels' plane has it), where it has no texel of its own but one
		// to the side it has come from; nothing, on its own texels, which
		// hide what the trees behind it lap over.  So a tree's edge moves
		// smoothly over the trees behind it too, not only over the open
		// ground: else, in a wood, where crown stands before crown, those
		// edges leapt a texel at a time, and what their rays met with
		// them.
		if (own) {
			o_color = vec4(0.0);
			return;
		}
		float off  = clamp(0.5 - fract(v_uv.x), -0.5, 0.5);
		int   code = clamp(int(64.0 + round(off * 126.0)), 1, 127);
		if (code == 64 || texelFetch(u_cover, at + ivec2(code > 64 ? -1 : 1, 0), 0).a > 0.99) {
			discard;
		}
		o_color = vec4(float(code) / 255.0, 0.0, 0.0, 1.0);
		return;
	}
	if (!own) {
		discard;
	}
	o_color = texelFetch(u_sheet, at, 0);
	if (pass.x < 0.5) {
		// The pixels' plane: with the pixel, how far the tree's texel
		// really is from this one (it lands between the picture's
		// texels), which of the tree's texels it is, and which of the
		// texels next to it are in front of the tree: as swayed() of
		// frame.glsl reads them.  lighting.frag draws the tree there, so
		// trees move smoothly, not a texel at a time.
		float off  = clamp(0.5 - fract(v_uv.x), -0.5, 0.5);
		int   c    = clamp(int(64.0 + round(off * 126.0)), 1, 127);
		int   near = (before(here + ivec2(-1, 0), bit) ? 1 : 0) | (before(here + ivec2(1, 0), bit) ? 2 : 0)
					 | (before(here + ivec2(0, -1), bit) ? 4 : 0) | (before(here + ivec2(0, 1), bit) ? 8 : 0);
		o_color.g  = float(128 + c) / 255.0;
		o_color.b  = v_color.b;    // (Its place in the order they're drawn in, till the plane's finished.)
		o_color.a  = float((at.x & 3) + 4 * (at.y & 3) + 16 * near) / 255.0;
	}
}
