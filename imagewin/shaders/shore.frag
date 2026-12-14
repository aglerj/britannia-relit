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
 *  shore.frag - Signed distance to the shoreline, at game resolution, for
 *  water.frag: R is the distance in texels, positive in the water and
 *  negative on land; GB the direction (unit, in texels) towards the
 *  shoreline.  Out to 128 texels (precisely near the shore, roughly far
 *  out); further is clamped.  A: for water, how wide it is across there
 *  (the shoreline, plus the far side in the opposite direction), up to 64:
 *  a river or a pond is narrow.  For land near water, how wide that water
 *  is.
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 1) uniform sampler2D u_mask;    // mask.frag.

#include "frame.glsl"

// 1 if water, 0 if land, -1 if unknown (off the game area, or effects).
int kind_at(ivec2 t) {
	vec4 m = texelFetch(u_mask, t, 0);
	return m.g > 0.25 || m.b > 0.5 ? -1 : m.r > 0.5 ? 1 : 0;
}

void main() {
	// No water in the padded scene. Fill a valid dry distance for the
	// puddle and reflection paths without searching 24 rings per pixel.
	if (sky_extra.y < 0.5) {
		o_color = vec4(-127.5, 0.0, 0.0, 64.0);
		return;
	}
	ivec2 size  = ivec2(tex_size.xy);
	ivec2 texel = ivec2(floor(v_uv * tex_size.xy));
	int   self  = kind_at(texel);
	bool  wet   = self == 1;
	// Look for the nearest texel of the other kind, on rings of growing
	// radius in 24 directions.
	float best = 128.0;
	vec2  dir  = vec2(0.0);
	for (int r = 0; r < 16 && float(r) * 1.5 + 1.0 < best; r++) {
		float radius = float(r) * 1.5 + 1.0;
		for (int k = 0; k < 24; k++) {
			float a = (float(k) + 0.5 * float(r & 1)) * 0.261799;
			vec2  d = vec2(cos(a), sin(a));
			ivec2 q = clamp(texel + ivec2(round(d * radius)), ivec2(0), size - 1);
			int   kq = kind_at(q);
			if (kq >= 0 && kq != self && radius < best) {
				best = radius;
				dir  = d;
			}
		}
	}
	// Further out, coarser rings.
	const float far[8] = float[8](28.0, 36.0, 46.0, 58.0, 72.0, 88.0, 106.0, 127.0);
	for (int r = 0; r < 8 && best >= 24.0 && far[r] < best; r++) {
		for (int k = 0; k < 16; k++) {
			float a = (float(k) + 0.5 * float(r & 1)) * 0.392699;
			vec2  d = vec2(cos(a), sin(a));
			ivec2 q = clamp(texel + ivec2(round(d * far[r])), ivec2(0), size - 1);
			int   kq = kind_at(q);
			if (kq >= 0 && kq != self && far[r] < best) {
				best = far[r];
				dir  = d;
			}
		}
	}
	// The boundary lies between the texels: about half a texel closer.
	float dist  = max(best - 0.5, 0.0);
	float width = 64.0;
	if (wet && best < 64.0) {    // Across, away from the shore.
		for (float r = 1.0; r < 64.0 - best; r += 1.5) {
			ivec2 q = clamp(texel - ivec2(round(dir * r)), ivec2(0), size - 1);
			if (kind_at(q) == 0) {
				width = best + r;
				break;
			}
		}
	} else if (!wet && best < 24.0) {    // The water beyond the shore.
		for (float r = 1.0; r < 64.0; r += 1.5) {
			ivec2 q = clamp(texel + ivec2(round(dir * (best + r))), ivec2(0), size - 1);
			if (kind_at(q) == 0) {
				width = r;
				break;
			}
		}
	}
	o_color = vec4(wet ? dist : -dist, dir, width);
}
