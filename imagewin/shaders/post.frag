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
 *  post.frag - Finishes the lit image for the screen, in the style of HD-2D
 *  games: bloom, a tilt-shift blur towards the top and bottom of the screen,
 *  tone mapping, colour grading, a vignette and a look (a colour look-up
 *  table from a .cube file).
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 0) uniform sampler2D u_lit;       // Lit image (lighting.frag).
layout(set = 2, binding = 1) uniform sampler2D u_bloom1;    // Glow blurred at 1/2 size...
layout(set = 2, binding = 2) uniform sampler2D u_bloom2;    // ...and at 1/4 size.
layout(set = 2, binding = 3) uniform sampler2D u_gbuf;      // Surface plane (game size), for 3D.
layout(set = 2, binding = 4) uniform sampler3D u_lut;       // The look's table (look.x > 0).
layout(set = 2, binding = 5) uniform sampler2D u_roof;      // Roof map and the lie of the land (frame.glsl).
layout(set = 2, binding = 6) uniform sampler2D u_depth;     // Height and relief at game resolution.

#define HAS_ROOFS 1
#include "frame.glsl"
#include "land.glsl"

// Points on a disc, for the tilt-shift blur.
const vec2 disc[12] = vec2[12](
		vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696, 0.457), vec2(-0.203, 0.621),
		vec2(0.962, -0.195), vec2(0.473, -0.480), vec2(0.519, 0.767), vec2(0.185, -0.893),
		vec2(0.507, 0.064), vec2(0.896, 0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598));

float surface_z(ivec2 t) {
	return texelFetch(u_gbuf, t, 0).r * 255.0;
}

/*
 *  Depth cues for a flat screen: with red/cyan glasses the hills and dunes
 *  stand out, as every pixel's height is known.  Without, the cues a
 *  painter uses, from the same heights (depth.frag):
 *  - Depth unsharp masking (after Luft, Colditz and Deussen, 2006), on
 *    the land's height: where the ground stands higher than round about
 *    (a crest, a ridge) a little lighter, lower (a trough, the foot of a
 *    slope) a little darker and cooler; two blurs of the ground's height,
 *    a small and a wide one, compared.
 *  - Aerial perspective: seen from above, lower is further away, so land
 *    below the mean in view is hazed a little (less contrast, cooler), and
 *    land above it a touch warmer and crisper.
 */
vec3 depth_cues(vec3 col, vec2 guv) {
	vec2 terrain = textureLod(u_depth, guv, 0.0).rg;
	float near_z = terrain.r;
	float d      = terrain.g;    // Positive on crests.
	float lum    = dot(col, vec3(0.2126, 0.7152, 0.0722));

	if (depth_cue.x < 0.0) {    // (Dev: the relief itself, grey = level; and the land's height in blue.)
		return vec3(0.5 + 0.5 * tanh(d / 3.0)) * 0.25 + vec3(0.0, 0.0, fract(near_z / 16.0) * 0.1);
	}
	if (depth_cue.x > 0.0) {
		float k = tanh(d / 2.0) * depth_cue.x;
		if (k > 0.0) {
			col *= 1.0 + 0.3 * k;    // (Crests: lighter, a touch warm.)
			col *= mix(vec3(1.0), vec3(1.04, 1.01, 0.96), min(k, 1.0));
		} else {
			col *= mix(vec3(1.0), vec3(0.55, 0.62, 0.78), min(-k, 1.0));
		}
	}

	if (depth_cue.y > 0.0) {
		// Against the land's mean height in view (eased as the view moves,
		// lightrender.cc), not the Avatar's floor, which steps a whole lift
		// at a time: so walking up and down doesn't shift the colours.
		float z0   = depth_cue2.x;
		float down = smoothstep(0.0, depth_cue.w, z0 - near_z) * depth_cue.y;
		float up   = smoothstep(0.0, depth_cue.w, near_z - z0) * depth_cue.y;
		// Haze: towards a cool grey of the pixel's own brightness lifted a
		// little, the air's light between the eye and the ground.
		vec3 air = vec3(lum * 0.85 + 0.02) * vec3(0.86, 0.94, 1.12) + sky.rgb * 0.03;
		col      = mix(col, air, 0.55 * down);
		col *= mix(vec3(1.0), vec3(1.06, 1.03, 0.97), up);
	}
	return col;
}

/*
 *  Motion parallax: as if the view were seen from a camera hanging not so
 *  far above the land, higher land spreads out a little from the middle
 *  of the view, so as the view moves, hilltops slide by faster than the
 *  valleys.  (Seen as the view moves: the strongest cue to depth after two
 *  eyes.)  The land's own height, the terrain map's (smooth, so what stands
 *  on it moves with it, nothing tears), from sea level: a camera flying
 *  level, nothing in the reckoning changes but the land (a level that
 *  followed the view made the whole picture breathe as it moved), and land
 *  is never below it, so nothing's pulled in past the edge.  For a screen
 *  point, where in the picture to read: the radial spread undone, in a few
 *  steps.
 */
vec2 parallax_uv(vec2 uv) {
	float s = depth_cue2.y;
	if (s <= 0.0 || env.x > 0.5) {
		return uv;
	}
	vec2 t = view_rect.xy + uv * view_rect.zw;    // Game texels.
	// (Not what isn't lit: gumps, text, effects.)
	if ((flags_of(texelFetch(u_gbuf, ivec2(floor(t)), 0)) & UNLIT) != 0) {
		return uv;
	}
	vec2  c   = view_rect.xy + 0.5 * view_rect.zw;
	vec2 src = t;
	for (int i = 0; i < 3; i++) {
		src = c + (t - c) / (1.0 + s * land_height(land_point(src)));
	}
	return (src - view_rect.xy) / view_rect.zw;
}

/*
 *  The isometric camera, after Ultima Online (Light_frame::iso).  U7 looks
 *  straight down on square tiles, and draws what stands up leaning up and
 *  to the left, a pixel up and a pixel left for each pixel of height.  Turn
 *  the picture 45 degrees and squash it to half its height and the tiles
 *  become 2:1 diamonds while those leaning edges stand straight up: from
 *  the view's middle a game pixel east goes to (a, a/2) on the screen,
 *  south to (-a, a/2), up to (0, -a).  For a screen point, where in the
 *  game's picture to read: the inverse.  What isn't lit (gumps, text, the
 *  bars) stays where it's drawn; the world behind a gump isn't there to be
 *  read, so it's left dark, as is anything off the view.  'shade' is how
 *  much of the picture shows.  (Game_window::world_pixel undoes it for the
 *  mouse.)
 */
vec2 iso_uv(vec2 uv, out float shade) {
	shade = 1.0;
	if (iso.x < 0.5) {
		return uv;
	}
	vec2 t = view_rect.xy + uv * view_rect.zw;    // Game texels.
	if ((flags_of(texelFetch(u_gbuf, ivec2(floor(t)), 0)) & UNLIT) != 0) {
		return uv;
	}
	vec2  size = view_rect.zw;
	float a    = (0.5 * size.x + size.y) / max(min(size.x, size.y), 1.0) * iso.y;    // (Light_frame::iso_scale.)
	vec2  d    = t - (view_rect.xy + 0.5 * size);
	vec2  src  = vec2(0.5 * d.x + d.y, -0.5 * d.x + d.y) / a;
	vec2  suv  = src / size + 0.5;
	// Off the view: fade out over a few texels.
	vec2 over = max(abs(suv - 0.5) - 0.5, 0.0) * size;
	shade     = 1.0 - smoothstep(0.0, 3.0, max(over.x, over.y));
	suv       = clamp(suv, 0.0, 1.0);
	vec2 st   = view_rect.xy + suv * size;
	if ((flags_of(texelFetch(u_gbuf, ivec2(floor(st)), 0)) & UNLIT) != 0) {
		shade = 0.0;    // Under a gump.
	}
	return suv;
}

vec3 finish(vec2 uv) {
	vec2  screen_uv = uv;    // (For the vignette and the tilt-shift.)
	float shade;
	uv      = iso_uv(uv, shade);
	uv      = parallax_uv(uv);
	vec2 px = 1.0 / vec2(textureSize(u_lit, 0));

	// Tilt-shift: sharp across the middle, softer towards the top and bottom.
	float edge   = smoothstep(0.3, 1.0, abs(screen_uv.y - 0.5) * 2.0);
	float radius = effects.y * effects.w / 768.0 * edge * edge;
	vec3  col    = texture(u_lit, uv).rgb;
	if (radius > 0.3) {
		vec3 sum = col;
		for (int i = 0; i < 12; i++) {
			sum += texture(u_lit, uv + disc[i] * radius * px).rgb;
		}
		col = sum / 13.0;
	}

	// Bloom.  The glow textures cover the whole game texture, of which the
	// screen shows view_rect.
	vec2 guv = (view_rect.xy + uv * view_rect.zw) / tex_size.xy;
	vec3 bloom = (texture(u_bloom1, guv).rgb * 0.6 + texture(u_bloom2, guv).rgb * 0.9) * effects.x;
	// Keep the party's ink lines visible when a bright background (lava,
	// snow) spills over the sprite. Its own emission is already in col.
	if (fx_rim() && effects.x > 0.0) {
		ivec2 t = clamp(ivec2(floor(guv * tex_size.xy)), ivec2(0), ivec2(tex_size.xy) - 1);
		if (party_of(texelFetch(u_gbuf, t, 0))) {
			float peak = max(bloom.r, max(bloom.g, bloom.b));
			bloom *= 0.52 / (1.0 + 12.0 * peak);
		}
	}
	col += bloom;

	if (depth_cue.x != 0.0 || depth_cue.y > 0.0) {
		col = depth_cues(col, guv);
	}

	col = tonemap(col);

	// Grading: tint shadows and highlights, then saturation and contrast.
	float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
	col *= mix(grade_dark.rgb, grade_light.rgb, smoothstep(0.02, 0.6, lum));
	lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
	col = max(mix(vec3(lum), col, grade_dark.w), 0.0);
	col = to_srgb(col);
	col = (col - 0.5) * grade_light.w + 0.5;

	// Vignette.
	vec2 d = screen_uv - 0.5;
	col *= 1.0 - effects.z * smoothstep(0.15, 0.6, dot(d, d) * 1.6);

	// The look: a colour look-up table (Light_frame::lut) over the image as
	// the screen would show it, so a table made by grading a screenshot
	// gives back the grade.  Sampled at the texels' middles, so the table's
	// first and last points fall on black and white.
	if (look.x > 0.0) {
		vec3 c = clamp(col, 0.0, 1.0) * ((look.y - 1.0) / look.y) + 0.5 / look.y;
		col    = mix(col, texture(u_lut, c).rgb, look.x);
	}

	return clamp(col * sky.w * shade, 0.0, 1.0);
}

/*
 *  3D (red/cyan glasses).  Each pixel's surface height Z is known (gbuffer.h),
 *  and in this view nearer means higher, so an eye's picture shifts each
 *  pixel sideways by its height above the Avatar's: fx2.z texels per world
 *  unit, half to each side.  For a screen pixel, find the game texel whose
 *  shifted place it is; the front-most wins, and gaps behind tall things
 *  fill from the ground behind them.
 */

vec2 eye_uv(vec2 uv, float e) {
	vec2  t     = view_rect.xy + uv * view_rect.zw;    // Game texels.
	float k     = 0.5 * fx2.z * e;
	float z0    = roofs.w * 4.0;                     // The Avatar's height.
	int   reach = int(ceil(abs(k) * 64.0)) + 1;
	float best_z = -1.0, hole_z = 1e9, best_x = t.x, hole_x = t.x;
	float hole_d = 1e9;
	for (int i = -reach; i <= reach; i++) {
		float cx = floor(t.x) + float(i);
		float z  = texelFetch(u_gbuf, ivec2(int(cx), int(t.y)), 0).r * 255.0;
		float sx = cx + 0.5 + k * (z - z0);    // Where this texel lands.
		float d  = abs(sx - t.x);
		if (d <= 0.5 && z > best_z) {
			best_z = z;
			best_x = t.x - k * (z - z0);
		} else if (best_z < 0.0 && (d < hole_d - 0.25 || (abs(d - hole_d) <= 0.25 && z < hole_z))) {
			hole_d = d;
			hole_z = z;
			hole_x = t.x - k * (z - z0);
		}
	}
	float x = best_z >= 0.0 ? best_x : hole_x;
	return vec2((x - view_rect.x) / view_rect.z, uv.y);
}

void main() {
	if (fx2.z <= 0.0) {
		o_color = vec4(finish(v_uv), 1.0);
		return;
	}
	// Nearer (higher) things shift right for the left eye and left for the
	// right one, so they stand out in front of the screen.
	vec3 l = finish(eye_uv(v_uv, 1.0));
	vec3 r = finish(eye_uv(v_uv, -1.0));
	// Dubois' red/cyan matrices (least ghosting and rivalry on paper glasses).
	mat3 ml = mat3(0.4561, -0.0400822, -0.0152161, 0.500484, -0.0378246, -0.0205971, 0.176381, -0.0157589, -0.00546856);
	mat3 mr = mat3(-0.0434706, 0.378476, -0.0721527, -0.0879388, 0.73364, -0.112961, -0.00155529, -0.0184503, 1.2264);
	o_color = vec4(clamp(ml * l + mr * r, 0.0, 1.0), 1.0);
}
