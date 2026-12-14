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
 *  occlusion.frag - Shadows and contact shadows, one texel per game pixel.
 *
 *  With pass.x == 0 it writes: R sun visibility, G contact shadow (ambient
 *  occlusion, 1 = open), B and A visibility of lights 0 and 1.  Otherwise it
 *  writes the visibility of lights pass.x to pass.x + 3.  The results are
 *  blurred (blur.frag) and then used by lighting.frag.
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

float light_visibility(int i, vec3 P, vec2 disc) {
	if (i >= light_count()) {
		return 1.0;
	}
	vec4  lp   = lights[3 * i];
	vec4  own  = lights[3 * i + 2];
	if (!light_shadows(lights[3 * i + 1])) {
		return 1.0;
	}
	// (A flame or lamp a few units across; brighter ones bigger.)
	vec3  d    = lp.xyz + vec3(disc * clamp(lp.w * 0.06, 1.5, 4.0), 0.0) - P;
	float dist = length(d);
	if (dist >= lp.w || dist < 0.001) {
		return 1.0;
	}
	return trace(P, d / dist, dist, vec4(lp.xy, own.xy), own.zw);
}

/*
 *  How open the sky above P is: rays in 8 directions around the surface
 *  normal, each checked at a few distances.  Close hits darken more.
 */
float contact_shadow(vec3 P, vec3 N) {
	from_under_roof = roofs.z > 0.5 && roof_over(P) && roof_above(P) > P.z + 1.0;
	// (Not the ceiling for people: drawn upright, a figure's head is up
	// near it in a low room, and it darkened every face indoors.)
	if (trace_from_person) {
		from_under_roof = false;
	}
	trace_skip_ceiling = trace_from_person;
	vec3  T   = normalize(abs(N.z) < 0.9 ? cross(N, vec3(0.0, 0.0, 1.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
	vec3  B   = cross(N, T);
	float occ = 0.0;
	for (int k = 0; k < 8; k++) {
		float a = (float(k) + 0.5) * 0.7853982;
		vec3  d = normalize(T * cos(a) + B * sin(a) + N * 0.5);
		for (int s = 0; s < 4; s++) {
			float r = 2.0 + 2.0 * float(s * s);    // 2, 4, 10, 20 units.
			// (Not a person's own body: they'd be dark all over.)
			if (solid_at(P + d * r) && !(trace_from_person && hit_person)) {
				occ += 1.0 - 0.22 * float(s);
				break;
			}
		}
	}
	trace_skip_ceiling = false;
	return clamp(1.0 - occ / 8.0 * pass.y, 0.0, 1.0);
}

// Short, soft contact beneath each visible walker. Compare the receiver
// to the actual foot height so an upper floor cannot shadow the one below.
// Use the strongest contact where several people stand together.
float foot_shadow(vec3 floor_p) {
	float shade = 0.0;
	for (int i = 0; i < int(counts.z + 0.5); ++i) {
		vec4 foot = walkers[2 * i];
		vec2 d = (floor_p.xy - floor_p.z) - (foot.xy - foot.z);
		float r = clamp(foot.w * 2.7, 1.0, 12.0);
		if (abs(d.x - 0.7) > r || abs(d.y - 1.0) > r || abs(floor_p.z - foot.z) > 3.5) {
			continue;
		}
		vec4 body = walkers[2 * i + 1];
		if (body.z >= 3.5 || body.w <= 0.0) {    // Ships and splashes.
			continue;
		}
		// The boots extend just past the tile centre, along the projection.
		d = (d - vec2(0.7, 1.0)) / vec2(r, r * 0.64);
		float level = 1.0 - smoothstep(0.75, 3.5, abs(floor_p.z - foot.z));
		shade = max(shade, level * (1.0 - smoothstep(0.02, 1.0, dot(d, d))));
	}
	return 1.0 - 0.68 * shade;
}

void main() {
	ivec2 texel = ivec2(floor(v_uv * tex_size.xy));
	vec4  g     = texelFetch(u_gbuf, texel, 0);
	if ((flags_of(g) & UNLIT) != 0) {
		o_color = vec4(1.0);
		return;
	}
	vec3 N = normal_of(texelFetch(u_nbuf, texel, 0));
	// Start rays just off the surface so it doesn't shadow itself.
	vec3 P     = world_at(texel, g) + N * 1.0;
	// The raised land (terrain.h): from its true height there, between the
	// corners, not the surface data's whole units.  (A slope the low sun
	// grazes is in shadow or not by a fraction of a unit: rounded, the edge
	// of a hill's long evening shadow was saw-toothed, a tooth a contour.)
	if ((flags_of(g) & GROUND) != 0 && terrain_raised()) {
		P.z += land_under(g, texel) - g.r * 255.0;
	}
	int  first = int(pass.x + 0.5);
	// (A swaying tree's texels keep their own places in the pattern, and
	// the rays start from where the tree stands, between the texels.)
	ivec2 cell = sway_cell(u_index, texel, ivec2(floor(P.xy + env2.zw)));
	vec2  disc = disc_point(cell);
	sway_jitter = sway_spot(cell);
	P.xy += sway_of(u_index, texel);
	trace_from_person = (flags_of(g) & ACTOR) != 0;
	trace_from        = P;
	if (first == 0) {
		trace_from_land = at_mountain_foot(g);
		vec3  L   = normalize(sun_dir.xyz);
		// (The sun's a little soft at the edges too: long shadows at dawn
		// and dusk blur towards their ends.)
		vec3  Lj  = normalize(L + vec3(disc * 0.025, 0.0));
		float sun = (sun_color.w > 0.0 && dot(N, L) > -0.2) ? trace(P, Lj, sun_dir.w) : 1.0;
		// (Indoors the sky's light is dimmed in lighting.frag, by the roof
		// map, which knows roofs off the screen too.)
		float ambient = contact_shadow(P, N);
		trace_from_land = false;    // Local lights must still stop at the cliff.
		int mat = material_of(g);
		if (fx_detail() && !trace_from_person && (flags_of(g) & FACE_MASK) == FACE_TOP
			&& mat != MAT_WATER && mat != MAT_LAVA && mat != MAT_VOID
			&& ((flags_of(g) & GROUND) != 0 || mat == MAT_SOLID || mat == MAT_POLISHED)) {
			ambient *= foot_shadow(P - N);
		}
		o_color       = vec4(sun, ambient, light_visibility(0, P, disc), light_visibility(1, P, disc));
	} else {
		o_color = vec4(light_visibility(first, P, disc), light_visibility(first + 1, P, disc), light_visibility(first + 2, P, disc),
					   light_visibility(first + 3, P, disc));
	}
}
