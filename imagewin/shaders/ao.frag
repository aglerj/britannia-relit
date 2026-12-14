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
 *  ao.frag - Ambient occlusion, one texel per game pixel: how open the air
 *  is round each surface over a few tiles, well beyond the contact shadows'
 *  reach (occlusion.frag).  Points on a hemisphere about the surface are
 *  tested for lying inside something, so the ground along walls and under
 *  trees, the foot of walls and the corners of rooms come out enclosed.
 *  R: 1 = open, 0 = enclosed; G: Felucca's shadow by night (1 = lit).
 *  Blurred by blur.frag; lighting.frag then keeps the sky's light (and a
 *  little of the direct light) out of the enclosed places, which gives the
 *  picture depth and contrast.
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 1) uniform sampler2D u_gbuf;
layout(set = 2, binding = 2) uniform sampler2D u_nbuf;
layout(set = 2, binding = 3) uniform sampler2D u_ceil;    // Hidden roofs.
layout(set = 2, binding = 4) uniform sampler2D u_roof;    // Roof map (frame.glsl).
layout(set = 2, binding = 5) uniform sampler2D u_index;   // Pixels: how far off its texel a swaying tree is.

#define HAS_CEILING 1
#define HAS_SWAY 1
#define HAS_ROOFS 1

#include "frame.glsl"
#define HAS_NBUF 1    // (u_nbuf, for trace.glsl.)
#include "trace.glsl"

const int   SAMPLES = 16;
const float REACH   = 48.0;    // World units: six tiles.

void main() {
	ivec2 texel = ivec2(floor(v_uv * tex_size.xy));
	vec4  g     = texelFetch(u_gbuf, texel, 0);
	int   flags = flags_of(g);
	if ((flags & UNLIT) != 0) {
		o_color = vec4(1.0);
		return;
	}
	vec3 N = normal_of(texelFetch(u_nbuf, texel, 0));
	// Start just off the surface so it doesn't enclose itself.
	vec3 P = world_at(texel, g) + N * 1.0;
	// (The raised land: from its true height, as occlusion.frag.)
	if ((flags & GROUND) != 0 && terrain_raised()) {
		P.z += land_under(g, texel) - g.r * 255.0;
	}
	// The points are turned from texel to texel (a 4x4 ordered pattern,
	// fixed to the world, which the blur after averages out evenly).
	ivec2     w         = sway_cell(u_index, texel, ivec2(floor(P.xy + env2.zw)));    // (A swaying tree's keep their own.)
	const int bayer[16] = int[](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
	float     turn      = float(bayer[w.y * 4 + w.x]) / 16.0;
	sway_jitter         = sway_spot(w);
	// (A swaying tree's texel: from where it stands, between the texels.)
	P.xy += sway_of(u_index, texel);
	vec3 T = normalize(abs(N.z) < 0.9 ? cross(N, vec3(0.0, 0.0, 1.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
	vec3 B = cross(N, T);
	trace_from_person  = (flags & ACTOR) != 0;
	trace_from_land    = at_mountain_foot(g);
	trace_from         = P;
	trace_off_view     = true;    // Off the screen, what the roof map knows is solid counts.
	// Roofs hidden while the Avatar's inside don't: they'd enclose every
	// floor alike (lighting.frag dims rooms by the roof map instead).
	trace_skip_ceiling = true;
	from_under_roof    = false;
	float occ  = 0.0;
	float wsum = 0.0;
	// (None when it's off: only Felucca's shadow.  Nor for people's own
	// texels: they take the floor's at their feet, lighting.frag.)
	for (int k = 0; k < (fx2.w > 0.0 && !trace_from_person ? SAMPLES : 0); k++) {
		// Directions spread evenly over the hemisphere (as many low as
		// high: walls round about count as much as what's overhead),
		// reaching out to different distances, most of them near.
		float s   = (float(k) + 0.5) / float(SAMPLES);
		float cz  = 1.0 - 0.95 * s;
		float sz  = sqrt(1.0 - cz * cz);
		float phi = (float(k) + turn) * 2.3999632;    // Golden angle.
		vec3  d   = T * (cos(phi) * sz) + B * (sin(phi) * sz) + N * cz;
		float t   = fract(float(k) * 0.618034 + turn);
		float r   = REACH * mix(0.1, 1.0, t * t);
		float wt  = 1.0 - 0.5 * t;    // What's near encloses more.
		wsum += wt;
		if (solid_at(P + d * r)) {
			// (Not people: the contact shadows ground them, and they'd
			// carry a dark patch about with them.  Leaves let light in.)
			if (hit_person) {
				continue;
			}
			occ += wt * (hit_foliage ? 0.7 : 1.0);
		}
	}
	float open = wsum > 0.0 ? clamp(1.0 - occ / wsum, 0.0, 1.0) : 1.0;
	// Felucca's shadow by night, traced as occlusion.frag traces the sun's
	// (and Trammel's).  Hidden roofs count again: rooms are in its shadow.
	float moon2 = 1.0;
	if (moon2_color.w > 0.0) {
		vec3 L             = normalize(moon2_dir.xyz);
		trace_skip_ceiling = false;
		if (dot(N, L) > -0.2) {
			moon2 = trace(P, normalize(L + vec3(disc_point(w) * 0.025, 0.0)), moon2_dir.w);
		}
	}
	o_color = vec4(open, moon2, 1.0, 1.0);
}
