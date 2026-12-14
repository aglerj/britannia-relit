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
 *  air.frag - What's in the air between the camera and the lit world, drawn
 *  over it (after the water): fog, rain, snow, and the effects layer
 *  (explosions, missiles, spells).
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 0) uniform sampler2D u_src;        // Lit world with water.
layout(set = 2, binding = 1) uniform sampler2D u_gbuf;       // Surface plane (game size).
layout(set = 2, binding = 2) uniform sampler2D u_fx;         // Effects layer: palette index, 1 = none.
layout(set = 2, binding = 3) uniform sampler2D u_palette;
layout(set = 2, binding = 4) uniform sampler2D u_occ0;    // Light visibility (lights 0-1 in B, A)...
layout(set = 2, binding = 5) uniform sampler2D u_occ1;    // ...lights 2-5,
layout(set = 2, binding = 6) uniform sampler2D u_occ2;    // 6-9
layout(set = 2, binding = 7) uniform sampler2D u_occ3;    // and 10-13.
layout(set = 2, binding = 8) uniform sampler2D u_index;   // Palette index (game size).
layout(set = 2, binding = 9) uniform sampler2D u_mask;    // Water (mask.frag).
layout(set = 2, binding = 10) uniform sampler2D u_roof;   // Roof map (frame.glsl).

#define HAS_ROOFS 1
#define HAS_SUN_WINDOWS 1
#include "frame.glsl"
#define HAS_SWAY 1    // (u_index: trees swaying are met where they stand.)
#include "trace.glsl"

/*
 *  The lit world at texel p (game texels).  The lit image only covers the
 *  view; past its edges (in the margin round it) the art is known but not
 *  its light, so there it's the art lit like the nearest texel in view.
 *  (Clamping to the edge would give the edge's colour, which changes as
 *  the view scrolls: things there flicker.)
 */
vec3 lit_at(ivec2 p) {
	ivec2 lo = ivec2(view_rect.xy);
	ivec2 hi = ivec2(view_rect.xy + view_rect.zw) - 1;
	ivec2 q  = clamp(p, lo, hi);
	vec3  lq = texture(u_src, (vec2(q) + 0.5 - view_rect.xy) / view_rect.zw).rgb;
	if (q == p) {
		return lq;
	}
	ivec2 size = ivec2(tex_size.xy);
	vec3  aq   = to_linear(texelFetch(u_palette, ivec2(int(texelFetch(u_index, q, 0).r * 255.0 + 0.5), 0), 0).rgb);
	vec3  ap   = to_linear(texelFetch(u_palette, ivec2(int(texelFetch(u_index, clamp(p, ivec2(0), size - 1), 0).r * 255.0 + 0.5), 0), 0).rgb);
	return ap * clamp(lq / max(aq, vec3(0.03)), vec3(0.0), vec3(4.0));    // (The light there, on the art here.)
}

// Cubic B-spline weight: a soft falloff two pixels wide.
float bspline(float x) {
	x = abs(x);
	return x < 1.0 ? (4.0 - 6.0 * x * x + 3.0 * x * x * x) / 6.0 : x < 2.0 ? (2.0 - x) * (2.0 - x) * (2.0 - x) / 6.0 : 0.0;
}

/*
 *  The effects layer (explosions, missiles, spells) at 'pos' (texels):
 *  rgb is its colour (linear) and a how much of it is there, with the edges
 *  feathered.  Inside, the colour is the nearest pixel's, so the art stays
 *  crisp; in the feathered fringe it's the blurred colour around.
 */
vec4 effect_at(vec2 pos, int palette_row) {
	ivec2 size   = ivec2(tex_size.xy);
	vec2  p      = pos - 0.5;
	ivec2 i0     = ivec2(floor(p));
	vec2  f      = p - vec2(i0);
	float cover  = 0.0;
	float wsum   = 0.0;
	vec3  sum    = vec3(0.0);
	for (int j = -1; j <= 2; j++) {
		for (int i = -1; i <= 2; i++) {
			float w = bspline(float(i) - f.x) * bspline(float(j) - f.y);
			ivec2 q = clamp(i0 + ivec2(i, j), ivec2(0), size - 1);
			int   e = int(texelFetch(u_fx, q, 0).r * 255.0 + 0.5);
			if (e != 255) {
				sum += to_linear(texelFetch(u_palette, ivec2(e, palette_row), 0).rgb) * w;
				cover += w;
			}
			wsum += w;
		}
	}
	if (cover <= 0.0) {
		return vec4(0.0);
	}
	int  centre = int(texelFetch(u_fx, ivec2(floor(pos)), 0).r * 255.0 + 0.5);
	vec3 colour = centre != 255 ? to_linear(texelFetch(u_palette, ivec2(centre, palette_row), 0).rgb) : sum / cover;
	return vec4(colour, clamp(cover / wsum * 1.6, 0.0, 1.0));
}

// Project gravity along the screen diagonal. Each layer has its own
// fall speed and takes a different amount of wind. Moving the sample
// point by accumulated wind keeps the drops continuous through gusts.
float rain_streaks(vec2 pos, float t, float amount) {
	float sum = 0.0;
	float pixel = view_rect.w / max(effects.w, 1.0);
	vec2 travel = wind_travel();
	for (int k = 0; k < 3; ++k) {
		float layer = float(k);
		float spacing = 3.8 + 1.2 * layer;
		float speed = 118.0 + 51.0 * layer;
		float drag = 3.0 + 5.0 * layer;
		vec2 fall = vec2(0.707107) * speed;
		vec2 dir = normalize(fall + drag * vec2(1.9, -0.6));
		vec2 q = pos - fall * t - drag * travel;
		vec2 uv = vec2(dot(q, vec2(dir.y, -dir.x)) / spacing, dot(q, dir) / 42.0);
		vec2 cell = floor(uv) + 71.0 * layer;
		float seed = hash12(cell + 1.3);
		float density = smoothstep(seed, seed + 0.12, amount * 0.73);
		if (density == 0.0) {
			continue;
		}
		vec2 centre = 0.26 + 0.48 * vec2(hash12(cell + 0.7), hash12(cell + 3.7));
		vec2 d = (fract(uv) - centre) * vec2(spacing, 42.0);
		float len = (2.4 + 1.9 * layer) * (0.7 + 0.6 * hash12(cell + 9.1));
		float width = max(pixel * 0.4, 0.16 + 0.055 * layer);
		float edge = 1.0 - smoothstep(max(width - 0.5 * pixel, 0.0), width + 0.5 * pixel, abs(d.x));
		float body = smoothstep(-len, 0.55 * len, d.y) * (1.0 - smoothstep(0.6 * len, len, d.y));
		sum += edge * body * density * (0.42 + 0.23 * layer);
	}
	return min(sum, 1.0);
}

// A falling drop catches a lamp's colour as it passes in front of it.
// Only evaluate lights for a visible streak. Walls between the lamp
// and the street attenuate it using the existing shadow maps.
vec3 rain_light(vec2 pos, float z) {
	vec3 sum = vec3(0.0);
	ivec2 q = ivec2(floor(pos));
	for (int i = 0; i < min(light_count(), 6); ++i) {
		vec4 l = lights[3 * i];
		vec2 d = pos - (l.xy - l.z);
		float r = min(32.0, l.w * 0.32);
		float dist = dot(d, d);
		if (dist >= r * r || z > l.z + 4.0) {
			continue;
		}
		float vis = i >= shadow_count() ? 1.0 : i < 2 ? texelFetch(u_occ0, q, 0)[2 + i] : texelFetch(u_occ1, q, 0)[i - 2];
		float fall = 1.0 - dist / (r * r);
		sum += lights[3 * i + 1].rgb * fall * fall * vis;
	}
	return min(sum * 0.65, vec3(1.6));
}

/*
 *  Snowflakes at 'pos' (texels), 0-1.  Each flake falls (down and to the
 *  right on this screen), tumbling from side to side and turning over as
 *  it goes, and shrinks as it drops away from the viewer towards the
 *  ground, where it fades.  Three layers: nearer ones are bigger and move
 *  faster across the screen.
 */
float snowflakes(vec2 pos, float t, float amount) {
	float sum = 0.0;
	for (int k = 0; k < 3; k++) {
		float scale = 1.0 + 0.8 * float(k);
		vec2  q     = vec2(pos.x - pos.y, pos.x + pos.y) * 0.7071 / scale;    // Across, along the fall.
		q.y -= t * (9.0 + 2.0 * float(k));
		vec2  cell  = floor(q / 10.0);
		float seed  = hash12(cell + 13.0 * float(k));
		if (seed > amount * 0.55) {
			continue;
		}
		// How far through its fall this flake is: 0 high up, 1 landing.
		float life = fract(t / (3.0 + 2.0 * seed) + seed * 3.7);
		float fade = smoothstep(0.0, 0.1, life) * (1.0 - smoothstep(0.85, 1.0, life));
		// Tumbling: swaying from side to side, bobbing, and spinning.
		vec2 centre = vec2(5.0) + (vec2(hash12(cell + 1.3), hash12(cell + 5.9)) - 0.5) * 3.0;
		centre += vec2(sin(t * 1.7 + seed * 6.3) * 2.0, sin(t * 2.3 + seed * 4.1) * 1.0);
		vec2  d      = fract(q / 10.0) * 10.0 - centre;
		float spin   = t * (2.0 + 3.0 * seed) + seed * 10.0;
		d            = mat2(cos(spin), sin(spin), -sin(spin), cos(spin)) * d;
		float flat_  = 0.35 + 0.65 * abs(cos(t * 2.6 + seed * 9.0));    // Turning edge-on.
		float radius = mix(1.2, 0.35, life);
		float r      = length(d / vec2(1.0, flat_));
		sum += (1.0 - smoothstep(radius * 0.45, radius, r)) * fade;
	}
	return min(sum, 1.0);
}

/*
 *  A blizzard: snow driven on the gale ('gale' 0-1), at 'pos' (texels in
 *  the world), 0-1.  The flakes race across with the wind (east and a
 *  little north: right and up the screen), falling as they go, each drawn
 *  out into a streak by its speed, and whirled about in eddies.  Four
 *  layers: the nearer, the bigger and faster.  (They're carried by the
 *  gale summed over time, winter.y, so a lull never runs them backwards.)
 */
const vec2 GALE_DIR = vec2(0.9535, -0.3011);

float driven_snow(vec2 pos, float t, float amount, float gale) {
	float sum = 0.0;
	for (int k = 0; k < 4; k++) {
		float scale = 1.0 + 0.6 * float(k);
		float speed = 26.0 + 12.0 * float(k);    // Texels a second, in a full gale.
		float fall  = 7.0 + 3.0 * float(k);
		vec2  p     = pos - GALE_DIR * winter.y * speed - vec2(t * fall);
		// Eddies: the stream of flakes swirls a little as it goes.
		p += 5.0 * scale * (vec2(noise(p * 0.025 + t * 0.35 + float(k) * 7.0), noise(p * 0.025 + 9.0 - t * 0.3)) - 0.5);
		float size  = 7.0 * scale;    // A flake to a cell this big.
		vec2  cell  = floor(p / size);
		float seed  = hash12(cell + 31.0 * float(k));
		if (seed > amount * 0.75) {
			continue;
		}
		vec2  c      = (vec2(0.5) + (vec2(hash12(cell + 2.1), hash12(cell + 7.3)) - 0.5) * 0.5) * size;
		vec2  d      = p - cell * size - c;
		vec2  v      = GALE_DIR * speed * gale + vec2(fall);
		float vl     = length(v);
		vec2  vd     = v / vl;
		float along  = dot(d, vd);
		float side   = dot(d, vec2(-vd.y, vd.x));
		float len    = 0.2 + vl * 0.009 * scale;    // Half the streak.
		float r      = 0.32 * scale * (0.7 + 0.6 * hash12(cell + 4.4));
		float dist   = length(vec2(max(abs(along) - len, 0.0), side));
		// (Brightest at its head.)
		float streak = (1.0 - smoothstep(r * 0.35, r, dist)) * mix(0.55, 1.0, smoothstep(-len, len, along));
		sum += streak * (0.55 + 0.15 * float(k));
	}
	return min(sum, 1.0);
}

/*
 *  A blizzard's sheets of blown snow at world texel wp: long along the
 *  wind, narrow across it, sweeping past and hiding the far side of the
 *  street now and then.  0-1.
 */
float snow_veil(vec2 wp, float t) {
	vec2  p = wp - GALE_DIR * winter.y * 34.0;
	vec2  q = vec2(dot(p, GALE_DIR), dot(p, vec2(-GALE_DIR.y, GALE_DIR.x)));
	float n = 0.75 * fbm(q * vec2(0.005, 0.016) + vec2(0.0, t * 0.04)) + 0.35 * noise(q * vec2(0.018, 0.06) + t * 0.15);
	return smoothstep(0.3, 0.75, n);
}

/*
 *  A blizzard's mist: fine snow blown low over the land, streaming in from
 *  upwind (the west) in long wisps that curl over as they come, thick near
 *  the ground and thinning a few tiles up (world point P; wp its world
 *  texel).  Two layers, the lower dragged slower by the ground.  0-1.
 */
float snow_mist(vec3 P, vec2 wp, float t) {
	float m = 0.0;
	for (int k = 0; k < 2; k++) {
		vec2 p = wp - GALE_DIR * winter.y * (k == 0 ? 20.0 : 36.0);
		vec2 q = vec2(dot(p, GALE_DIR), dot(p, vec2(-GALE_DIR.y, GALE_DIR.x)));
		q += 16.0 * vec2(noise(q * 0.012 + 3.0 + t * 0.12), noise(q * 0.012 + 11.0 - t * 0.1));    // (Curling.)
		float n = fbm(q * vec2(0.007, 0.028) + float(k) * 17.0);
		m += smoothstep(0.35, 0.78, n) * (k == 0 ? 0.6 : 0.4);
	}
	return m * exp(-P.z / 16.0);
}

/*
 *  In a gale, snow streams along the ground: thin, fast ribbons snaking
 *  over it, low down (world point P; wp its world texel).  0-1.
 */
float spindrift(vec3 P, vec2 wp, float t) {
	vec2  p      = wp - GALE_DIR * winter.y * 48.0;
	vec2  q      = vec2(dot(p, GALE_DIR), dot(p, vec2(-GALE_DIR.y, GALE_DIR.x)));
	float wave   = (noise(vec2(q.x * 0.015, q.y * 0.04) + t * 0.25) - 0.5) * 14.0;
	float ribbon = smoothstep(0.6, 0.85, noise(vec2(q.x * 0.025, (q.y + wave) * 0.3)));
	float patch_ = smoothstep(0.35, 0.65, noise(q * vec2(0.006, 0.02) + 51.0));
	return ribbon * patch_ * exp(-P.z / 3.0);
}

/*
 *  Twirls of snow on the gale: here and there the wind whirls the snow
 *  along the ground in a low spiral of thin, broken wisps round a clear
 *  eye, rolling on downwind as it turns, and dies away; then another
 *  somewhere else.  At world point P (wp its world
 *  texel).  0-1.
 */
float snow_twirls(vec3 P, vec2 wp, float t) {
	const float CELL  = 48.0;
	vec2        drift = GALE_DIR * winter.y * 20.0;    // (Rolling along slower than the snow flies.)
	float       sum   = 0.0;
	for (int s = 0; s < 3; s++) {    // (A little way up: it hugs the ground.)
		float h = float(s) * 1.5;
		// (A point h up shows at the screen spot of the ground h further
		// on; behind what's there if that's higher.)
		if (h < P.z - 0.5) {
			continue;
		}
		vec2 q  = wp - P.z + h - drift;
		vec2 c0 = floor(q / CELL);
		for (int j = 0; j < 9; j++) {
			vec2  cell = c0 + vec2(float(j % 3 - 1), float(j / 3 - 1));
			float seed = hash12(cell + 71.3);
			if (seed > 0.5) {
				continue;
			}
			float period = 3.5 + 3.0 * hash12(cell + 5.1);
			float ph     = t / period + seed * 13.0;
			float cyc    = floor(ph);
			float life   = fract(ph);
			if (hash12(cell + cyc * 3.7) > 0.6) {    // (Not every time.)
				continue;
			}
			vec2 centre = (cell + 0.25 + 0.5 * vec2(hash12(cell + cyc * 1.7), hash12(cell + cyc * 2.9 + 4.0))) * CELL;
			centre += GALE_DIR * h;    // (Leaning downwind as it rises.)
			float R = (7.0 + 7.0 * hash12(cell + cyc + 0.5)) * (0.6 + 0.4 * smoothstep(0.0, 0.5, life)) * (1.0 + 0.15 * float(s));
			vec2  d = q - centre;
			float r = length(d);
			if (r > R) {
				continue;
			}
			float turn = hash12(cell + 9.9) > 0.5 ? 1.0 : -1.0;
			float a    = atan(d.y, d.x) * turn;
			float spin = t * (4.0 + 3.0 * seed);
			// Two thin arms curling in, broken into wisps.
			float arms  = pow(0.5 + 0.5 * cos(2.0 * (a - spin) + r * 0.7), 4.0);
			float wisps = smoothstep(0.25, 0.6, noise(vec2(a * 2.0 + spin * 0.5, r * 0.6) + seed * 31.0));
			float ring  = smoothstep(0.12 * R, 0.4 * R, r) * (1.0 - smoothstep(0.6 * R, R, r));
			float fade  = smoothstep(0.0, 0.2, life) * (1.0 - smoothstep(0.6, 1.0, life)) * (s == 0 ? 1.0 : s == 1 ? 0.7 : 0.45);
			sum += arms * wisps * ring * fade;
		}
	}
	return min(sum, 1.0);
}

/*
 *  A fountain's jet and spray at screen spot 'pos' (game texels), whose
 *  visible surface is at height 'zs': colour and opacity.  A point at world
 *  (X, Y, Z) is drawn at (X - Z, Y - Z), so the jet rises up and to the left.
 *
 *  The jet is a column of clear water, shaded as a cylinder: lit on the
 *  sun's side with a bright streak, mostly see-through at its edges, with
 *  water streaming up it.  At the top it bursts into droplets that fall in
 *  arcs to the basin, with a little mist.
 */
vec4 fountain_spray(vec2 pos, float zs, float time, vec4 F) {
	const float H    = 17.0;    // Jet height.
	const float TAU_ = 6.2831853;
	vec2        base = F.xy - F.z;    // Foot of the jet on screen.
	vec2        rel  = pos - base;
	if (rel.x < -H - F.w - 4.0 || rel.y < -H - F.w - 4.0 || rel.x > F.w + 4.0 || rel.y > F.w + 4.0) {
		return vec4(0.0);
	}
	vec3  L     = key_dir();
	vec3  V     = vec3(0.57735);
	vec3  amb   = sky.rgb + bounce.rgb;
	vec3  rgb   = vec3(0.0);
	float alpha = 0.0;

	// The column.  'along' is the height of the nearest point on its axis,
	// 'n' where across it the pixel is (-1 to 1).
	float raw    = -(rel.x + rel.y) * 0.5;    // Height along the axis (unclamped).
	float along  = clamp(raw, 0.0, H);
	float across = dot(rel + vec2(along), vec2(0.70711, -0.70711));
	float radius = mix(1.05, 0.6, along / H) * (1.0 + 0.08 * sin(along * 0.9 - time * 20.0));
	float n      = across / radius;
	if (abs(n) < 1.0 && raw > -0.5 && raw < H && F.z + along >= zs - 0.5) {
		float facing = sqrt(1.0 - n * n);
		// The cylinder's normal: sideways across it, and towards the viewer.
		vec3  Nw     = normalize(vec3(0.70711, -0.70711, 0.0) * n + vec3(0.70711, 0.70711, 0.0) * facing);
		float diff   = max(dot(Nw, L) * 0.6 + 0.4, 0.0);
		float spec   = pow(max(dot(Nw, normalize(L + V)), 0.0), 30.0);
		float stream = noise(vec2(n * 2.0, along * 0.6 - time * 24.0)) * 0.6 + noise(vec2(n * 4.0, along * 1.5 - time * 30.0)) * 0.4;
		vec3  c      = amb * 0.9 + key_light() * diff * 0.55;
		c *= 0.75 + 0.5 * stream;
		c += key_light() * spec * 1.2;
		float a = (0.25 + 0.5 * (1.0 - facing) + 0.25 * stream) * (1.0 - smoothstep(H - 3.0, H, along));
		a *= 1.0 - smoothstep(0.8, 1.0, abs(n));
		rgb   = c;
		alpha = a;
	}

	// The water falling back: thin streams arcing out from the top to the
	// basin, flowing outward, breaking into drops as they fall.  Each
	// stream's curve is followed in 14 straight pieces.
	float land = F.w * 0.62;
	vec3  lit  = amb + key_light() * 0.55;
	for (int k = 0; k < 16; k++) {
		float ang   = TAU_ * (float(k) + 0.5 * hash11(float(k) * 1.3)) / 16.0 + time * 0.05;
		float reach = land * (0.85 + 0.25 * hash11(float(k) * 4.7));
		vec2  dir   = vec2(cos(ang), sin(ang));
		vec2  prev  = (F.xy - F.z) - vec2(H);
		float prevz = F.z + H;
		for (int i = 1; i <= 14; i++) {
			float u  = float(i) / 14.0;
			float h  = H + 8.0 * u * (1.0 - u) - H * u * u;
			vec3  p  = vec3(F.xy + dir * reach * u, F.z + h);
			vec2  sp = p.xy - p.z;
			vec2  ab = sp - prev;
			float t  = clamp(dot(pos - prev, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
			float dd = length(pos - (prev + ab * t));
			float uu = (float(i) - 1.0 + t) / 14.0;
			float zz = mix(prevz, p.z, t);
			if (dd < 0.9 && zz >= zs - 0.5) {
				float w      = mix(0.65, 0.4, uu);
				float flow   = 0.6 + 0.4 * sin(uu * 40.0 - time * 14.0 + float(k));
				// Towards the end the stream breaks up into drops.
				float breakup = smoothstep(0.55, 0.9, uu);
				float drops   = step(0.5, fract(uu * 22.0 - time * 7.0 + hash11(float(k) * 9.1)));
				float a       = (1.0 - smoothstep(w * 0.35, w + 0.3, dd)) * flow * mix(1.0, drops, breakup) * 0.85;
				a *= smoothstep(0.0, 0.06, uu);
				rgb   = mix(rgb, lit, a);
				alpha = max(alpha, a);
			}
			prev  = sp;
			prevz = p.z;
		}
	}
	// A few stray drops thrown further.
	for (int j = 0; j < 16; j++) {
		float seed  = hash11(float(j) * 7.13 + 1.7);
		float seed2 = hash11(float(j) * 3.71 + 9.2);
		float u     = fract(time / 1.1 + seed);
		vec2  dir   = vec2(cos(TAU_ * seed2), sin(TAU_ * seed2));
		float h     = H + 8.0 * u * (1.0 - u) - H * u * u;
		vec3  p     = vec3(F.xy + dir * land * 1.15 * u, F.z + h);
		float dd    = length(pos - (p.xy - p.z));
		if (dd < 0.7 && p.z >= zs - 0.5) {
			float a = (1.0 - smoothstep(0.15, 0.55, dd)) * 0.6 * (1.0 - smoothstep(0.9, 1.0, u));
			rgb     = mix(rgb, lit, a);
			alpha   = max(alpha, a);
		}
	}

	// Mist round the burst at the top and the foot.
	float mist = exp(-length(pos - (base - vec2(H))) * 0.28) * 0.4 + exp(-length(rel) * 0.45) * 0.18;
	mist *= 0.7 + 0.3 * noise((pos + env2.zw) * 0.5 + vec2(time * 0.6, -time * 0.4));
	rgb   = mix(rgb, amb + key_light() * 0.5, mist * (1.0 - alpha));
	alpha = max(alpha, mist);
	return vec4(rgb, clamp(alpha, 0.0, 0.9));
}

/*
 *  Light scattered towards the viewer by haze in the air around each light:
 *  the glow round torches and fires in a cave.  The view ray through 'pos'
 *  runs from the visible surface (height zs) up towards the viewer; for
 *  each light, the closest the ray passes decides how much glow.
 */
vec3 light_haze(vec2 pos, float zs, float time) {
	vec3 sum = vec3(0.0);
	if (zs > env.w + 1.0) {    // Rock above a cave: no cave air in front of it.
		return sum;
	}
	for (int i = 0; i < min(light_count(), 24); i++) {
		vec4  lp = lights[3 * i];
		vec4  lc = lights[3 * i + 1];
		// Ray: (pos + t, t).  Closest point to the light, at or above zs.
		float t  = clamp(dot(lp.xyz - vec3(pos, 0.0), vec3(1.0)) / 3.0, zs, max(zs, env.w));
		float d  = length(vec3(pos + t, t) - lp.xyz);
		float r  = lp.w;
		if (d >= 0.8 * r) {
			continue;
		}
		float fl = 1.0 - light_flicker(lc) * 0.12 * sin(time * 9.0 + light_seed(lc) * 68.0);
		// Only air the light reaches glows: going by whether it reaches
		// the surface behind (lights 0-13 have shadows; the rest glow less).
		// (Averaged over a few texels around, so its edges are soft.)
		// (Over a wide area: shadows cast by the rock follow its tiles,
		// and the glow shouldn't.)
		bool traced = i < min(shadow_count(), 14);
		float vis = traced ? 0.0 : (i < 14 ? 9.0 : 4.5);
		for (int k = 0; traced && k < 9; k++) {
			float a = float(k) * 2.39996;    // A spiral of samples.
			ivec2 o = ivec2(round(vec2(cos(a), sin(a)) * sqrt(float(k)) * 5.0));
			ivec2 q = clamp(ivec2(floor(pos)) + o, ivec2(0), ivec2(tex_size.xy) - 1);
			vis += i < 2  ? texelFetch(u_occ0, q, 0)[2 + i]
				 : i < 6  ? texelFetch(u_occ1, q, 0)[i - 2]
				 : i < 10 ? texelFetch(u_occ2, q, 0)[i - 6]
				 : i < 14 ? texelFetch(u_occ3, q, 0)[i - 10]
						  : 0.5;
		}
		vis = smoothstep(0.0, 1.0, vis / 9.0);
		// (Right by the light the glow shows anyway.)
		vis = max(vis, 1.0 - smoothstep(4.0, 14.0, d));
		fl *= vis;
		// A soft core and a wider faint glow.
		float g = 0.35 / (1.0 + d * d * 0.03) + 0.65 * exp(-d / (0.16 * r));
		sum += lc.rgb * g * fl * (1.0 - smoothstep(0.3 * r, 0.8 * r, d));
	}
	return sum * env.y * 0.035;
}

/*
 *  Embers and sparks from open fires (lights that flicker strongly).  Slow
 *  embers drift up, wavering, cooling and fading.  Big fires (flicker over
 *  1.1: campfires, firepits, hearths) also throw sparks: they shoot up
 *  fast, slow, curl away on the breeze and cool from white-gold to deep
 *  orange before winking out, drawn as short streaks; and every few
 *  seconds the fire crackles and pops a burst of them higher and wider.
 */
vec3 spark_heat(float k) {    // 0 = just thrown, 1 = cooled.
	return mix(mix(vec3(1.0, 0.95, 0.75), vec3(1.0, 0.62, 0.18), smoothstep(0.0, 0.45, k)), vec3(0.85, 0.22, 0.04), smoothstep(0.45, 1.0, k));
}

// A spark thrown from F (world) at speed v (units/s), t seconds ago.
vec3 spark_at(vec3 F, vec3 v, float t, vec2 W, float seed) {
	const float DRAG = 1.3;
	float g = (1.0 - exp(-DRAG * t)) / DRAG;    // Distance travelled per unit of initial speed.
	vec3  p = F + v * g;
	p.z -= 9.0 * t * t;                          // Light: they barely fall.
	p.xy += W * t * 1.8 + vec2(sin(t * 7.0 + seed * 30.0), cos(t * 6.0 + seed * 17.0)) * 1.2 * t;
	return p;
}

vec3 embers(vec2 pos, float zs, float time) {
	vec3 sum = vec3(0.0);
	if (zs > env.w + 1.0) {
		return sum;
	}
	vec2 W = wind() * (env.x > 0.5 ? 0.15 : 1.0);    // (Still air in caves.)
	for (int i = 0; i < min(light_count(), 12); i++) {
		vec4 lp = lights[3 * i];
		vec4 lc = lights[3 * i + 1];
		if (light_raw(lc) < 0.9) {
			continue;
		}
		float fire_id = light_seed(lc) * 64.0;
		bool big  = light_raw(lc) > 1.1;
		vec2 base = lp.xy - lp.z;    // Where the fire is drawn.
		vec2 rel  = pos - base;
		float reach = big ? 70.0 : 40.0;
		if (rel.x > 30.0 || rel.y > 30.0 || rel.x < -reach || rel.y < -reach) {
			continue;
		}
		// Slow embers.
		for (int j = 0; j < (big ? 8 : 6); j++) {
			float seed = hash11(float(j) * 3.7 + fire_id * 11.3);
			float life = fract(time / (1.6 + seed) + seed * 7.0);
			float h    = life * (22.0 + 12.0 * seed);    // Height above the fire.
			vec2  wav  = vec2(sin(time * 2.0 + seed * 20.0 + life * 6.0), cos(time * 1.7 + seed * 13.0)) * (1.0 + 2.5 * life);
			vec3  e    = vec3(lp.xy + (vec2(hash11(seed * 5.1), hash11(seed * 7.9)) - 0.5) * 6.0 + wav + W * life * 2.0, lp.z + h);
			float d    = length(pos - (e.xy - e.z));
			if (d < 1.0 && e.z >= zs) {
				sum += spark_heat(0.4 + 0.6 * life) * (1.0 - smoothstep(0.2, 0.7, d)) * (1.0 - life) * 2.5;
			}
		}
		if (!big) {
			continue;
		}
		// Sparks: a steady stream, and bursts when the fire pops.
		float pop_n   = floor(time / 2.3 + fire_id * 0.37);
		float pop_t   = time - (pop_n - fire_id * 0.37) * 2.3;    // Since this pop.
		bool  popping = hash11(pop_n * 1.7 + fire_id) < 0.6;
		for (int j = 0; j < 22; j++) {
			bool  burst = j >= 12;
			float seed  = hash11(float(j) * 5.13 + fire_id * 17.9 + (burst ? pop_n * 3.1 : 0.0));
			float life  = burst ? 0.7 + 0.6 * hash11(seed * 2.3) : 0.45 + 0.6 * seed;
			float t     = burst ? pop_t - 0.05 * hash11(seed * 9.1) : mod(time + seed * 13.0, life + 0.5 * hash11(seed * 4.4));
			if (t < 0.0 || t > life || (burst && !popping)) {
				continue;
			}
			float ang   = seed * 6.2832 * 7.0;
			float up    = burst ? 38.0 + 30.0 * hash11(seed * 3.9) : 24.0 + 22.0 * hash11(seed * 3.9);
			float side  = (burst ? 16.0 : 7.0) * hash11(seed * 6.1);
			vec3  v     = vec3(cos(ang) * side, sin(ang) * side, up);
			vec3  F     = vec3(lp.xy + (vec2(hash11(seed * 8.7), hash11(seed * 1.9)) - 0.5) * 4.0, lp.z + 1.0);
			vec3  p1    = spark_at(F, v, t, W, seed);
			if (p1.z < zs - 0.5) {
				continue;
			}
			vec3  p0 = spark_at(F, v, max(t - 0.045, 0.0), W, seed);    // A short streak (motion).
			vec2  a  = p0.xy - p0.z;
			vec2  b  = p1.xy - p1.z;
			vec2  ab = b - a;
			float u  = clamp(dot(pos - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
			float d  = length(pos - (a + ab * u));
			if (d > 3.0) {
				continue;
			}
			float k    = t / life;
			float wink = k > 0.75 ? step(0.35, fract(t * 23.0 + seed * 5.0)) : 1.0;    // Winking out.
			float core = (1.0 - smoothstep(0.25, 0.75, d)) * mix(0.55, 1.0, u);
			float halo = exp(-d * 1.4) * 0.35;
			sum += spark_heat(k) * (core * 3.2 + halo) * (1.0 - k * k) * wink;
		}
	}
	return sum;
}

/*
 *  Leaves falling from autumn trees: each a game pixel or two of the
 *  tree's colour, tumbling (catching the light as it turns), swaying as it
 *  falls and carried on the wind, fading where it lands.  Returns the
 *  colour and how much it covers.
 */
vec4 falling_leaves(vec2 pos, float zs, bool foliage, float time) {
	vec2 W    = wind();
	vec2 cell = floor(pos);    // Pixel-sized leaves.
	for (int i = 0; i < leaf_count(); i++) {
		vec4  T   = leaves[2 * i];
		vec4  C   = leaves[2 * i + 1];
		float H   = T.z - C.w;
		vec2  rel = pos - (T.xy - T.z);
		float far = T.w * 1.3 + 8.0 + length(W) * 12.0;
		if (rel.x < -far || rel.y < -far || rel.x > far + H || rel.y > far + H) {
			continue;
		}
		for (int j = 0; j < 16; j++) {
			float seed = hash11(float(j) * 7.31 + float(i) * 17.7);
			float fall = 6.0 + 5.0 * seed;    // Seconds to the ground...
			float cyc  = fall + 9.0;          // ...then it lies there a while.
			float t    = mod(time + seed * 50.0, cyc);
			float life = min(t / fall, 1.0);
			float tf   = min(t, fall);    // (Still once it's down.)
			// It leaves the crown somewhere on it as drawn (from the leaves
			// on its top half), and falls to the ground.
			float a    = seed * 40.0;
			float r0   = T.w * 1.2 * sqrt(hash11(seed * 3.9));
			float z0   = T.z - H * 0.45 * hash11(seed * 8.3);
			float z    = mix(z0, C.w, life);
			vec2  xy   = T.xy - T.z + z0 + vec2(cos(a), sin(a)) * r0
					   + vec2(sin(tf * 1.3 + seed * 20.0), cos(tf * 1.1 + seed * 9.0)) * 4.0 * min(life * 3.0, 1.0)
					   + vec2(1.9, -0.6) * life * fall * (0.7 + 0.6 * hash11(seed * 6.7));    // (The breeze, steady.)
			vec2  sp   = floor(xy - z);
			float spin = life < 1.0 ? sin(t * (3.0 + 3.0 * seed) + seed * 30.0) : 0.3;    // (Still once down.)
			bool  hit  = cell == sp || (abs(spin) > 0.5 && cell == sp + vec2(1.0, 0.0));
			// (Crowns are leafy, not solid: a leaf a little inside one still
			// shows through.)
			if (hit && z >= zs - (foliage ? 14.0 : 0.5)) {
				float alpha = smoothstep(0.0, 0.04, life) * (1.0 - smoothstep(fall + 2.5, cyc, t));
				vec3  light = sky.rgb * 0.8 + bounce.rgb * 0.5 + key_light_up() * (0.25 + 0.55 * abs(spin));
				return vec4(C.rgb * light * (0.75 + 0.35 * hash11(seed * 2.1)), alpha);
			}
		}
	}
	return vec4(0.0);
}

// The ring is on the ground, clipped by feet and nearby objects.
// Breaks and travelling highlights keep the centre of the sprite clear.
vec3 enchantment_ring(vec2 d, float radius, vec3 tint, float time) {
	float r = length(d);
	if (abs(r - radius) > 3.0) {
		return vec3(0.0);
	}
	vec2 p = d / max(r, 0.1);
	vec2 q = vec2(p.x*p.x - p.y*p.y, 2.0*p.x*p.y);
	vec2 four = vec2(q.x*q.x - q.y*q.y, 2.0*q.x*q.y);
	float sweep = dot(four, vec2(cos(time * 1.8), sin(time * 1.8)));
	float edge = 1.0 - smoothstep(0.15, 0.82, abs(r - radius));
	float dash = smoothstep(-0.45, 0.18, sweep);
	float glint = smoothstep(0.88, 1.0, sweep) * (1.0 - smoothstep(0.25, 1.7, abs(r - radius)));
	return tint * (0.075 * exp(-abs(r - radius)) + edge * dash * 0.49) + mix(tint, vec3(1.0), 0.25) * glint * 0.68;
}

// Sleep fields occupy a short column. Stretch along its projected
// vertical, fading at the sides and against foreground surfaces.
vec3 sleep_veil(vec2 rel, vec2 world, float radius, float time) {
	vec2 q = vec2(rel.x - rel.y, rel.x + rel.y) * 0.7071 / max(1.0, radius);
	float edge = 1.0 - smoothstep(0.51, 1.27, length(q * vec2(1.05, 0.64)));
	if (edge <= 0.0) {
		return vec3(0.0);
	}
	vec2 flow = world + time * vec2(-0.43, 0.85);
	float mist = fbm(flow * 0.11 + 0.45 * noise(world * 0.16 - time * 0.27));
	vec2 cell = floor(flow / 7.0);
	float seed = hash12(cell);
	vec2 d = mod(flow, 7.0) - 1.5 - 4.0 * vec2(seed, hash12(cell + 3.7));
	float twinkle = smoothstep(0.05, 1.0, sin(1.87 * time + seed * 32.0));
	float star = max(exp(-dot(d, d) * 2.4), exp(-3.2 * abs(d.x * d.y) - length(d) * 0.68));
	vec3 fog = mix(vec3(0.024, 0.009, 0.094), vec3(0.20, 0.045, 0.32), smoothstep(0.2, 0.85, mist));
	return edge * (fog + vec3(0.90, 0.65, 1.0) * star * twinkle);
}

vec3 magic_motes(vec2 pos, float zs, float time) {
	vec3 sum = vec3(0.0);
	for (int i = 0; i < int(env2.x + 0.5); i++) {
		vec4 M = motes[2*i];
		vec4 C = motes[2*i + 1];
		int style = int(C.w + 0.5);
		bool thin = style == MOTE_REAGENT;
		bool gate = style == MOTE_GATE_X || style == MOTE_GATE_Y;
		bool ward = style == MOTE_ENCHANTMENT;
		bool spell = style == MOTE_SPELL;
		vec2 rel = pos - (M.xy - M.z);
		float reach = M.w * 1.35 + (gate ? 33.0 : ward ? 30.0 : 20.0);
		if (max(abs(rel.x), abs(rel.y)) > reach) {
			continue;
		}
		if (style == MOTE_SLEEP) {
			if (zs < M.z + 7.0) {
				sum += sleep_veil(rel, pos + env2.zw, M.w, time) * (1.0 - smoothstep(M.z, M.z + 7.0, zs));
			}
			continue;
		}
		if (ward && zs <= M.z + 2.5) {
			sum += enchantment_ring(rel, M.w + 0.35 * sin(time * 2.0), C.rgb, time);
		}
		// Avoid reseeding the particles when another emitter enters the
		// view. Moving spells and actors carry their pattern with them.
		float salt = gate ? hash12(M.xy + env2.zw) : dot(C.rgb, vec3(0.3, 0.7, 0.9));
		int n = gate ? 19 : ward ? 12 : spell ? 11 : thin ? 2 : 6;
		for (int j = 0; j < n; ++j) {
			float seed = hash11(float(j) * 5.37 + salt * 13.1);
			float life = fract(time / (spell ? 0.84 + seed : 2.25 + 1.65 * seed) + seed * 9.0);
			float ang = seed * 6.2832 + time * (ward ? 1.5 : 0.46);
			float h = life * (ward ? 26.0 : thin ? 11.0 : 16.0);
			float rad = M.w * (0.42 + 0.8 * hash11(seed * 3.3));
			vec2 off = vec2(cos(ang), sin(ang)) * rad;
			if (gate) {
				// Sparks curl out from the two edges of the gate.
				float side = (j & 1) == 0 ? 1.0 : -1.0;
				h = mix(-0.6 * M.w, 1.6 * M.w, life);
				off = vec2(side * M.w * (1.0 - 0.37 * life) + 2.1 * cos(ang + life * 6.0), 3.4 * sin(ang + life * 6.0));
				if (style == MOTE_GATE_Y) {
					off = off.yx;
				}
			} else if (ward) {
				// Tighten the spiral above the head. Curses and poison
				// settle toward the feet, protection lifts upward.
				if (C.b > C.r || C.g > C.r) {
					h = 26.0 - h;
				}
				off = vec2(cos(ang), sin(ang)) * (M.w - 0.10 * h + 0.9 * sin(life * 7.0));
			} else if (spell) {
				off = vec2(cos(ang), sin(ang)) * M.w * (0.38 + life);
				h = 2.0 + 9.0 * life;
			}
			vec2 d = rel - (off - h);
			float r2 = dot(d, d);
			if (r2 < 5.0 && M.z + h >= zs - 0.5) {
				float fade = smoothstep(0.0, 0.16, life) * (1.0 - smoothstep(0.59, 1.0, life));
				float tw = 0.68 + 0.32 * sin(time * 5.0 + seed * 40.0);
				float core = 1.0 - smoothstep(0.05, thin ? 0.36 : 0.69, r2);
				float halo = 0.14 * max(0.0, 1.0 - r2 / 5.0);
				vec3 spark = mix(C.rgb, vec3(1.0), (gate || spell) ? 0.24 : 0.09);
				sum += (spark * core + C.rgb * halo) * fade * tw * (gate ? 2.0 : thin ? 0.64 : 1.55);
			}
		}
	}
	return sum;
}

/*
 *  How much of the ground around a spot is swamp, 0-1, smoothly: a
 *  weighted look round on three rings.
 */
float cover(vec2 pos, int material, float spacing) {
	float sum  = 0.0;
	float wsum = 0.0;
	ivec2 size = ivec2(tex_size.xy);
	// First a quick look: most places have no swamp near.
	bool near = false;
	for (int k = 0; k < 13 && !near; k++) {
		float a = float(k) * 0.785398;
		vec2  d = k == 12 ? vec2(0.0) : k < 8 ? vec2(cos(a), sin(a)) * 3.0 * spacing : vec2(cos(a * 2.0 + 0.785398), sin(a * 2.0 + 0.785398)) * 1.5 * spacing;
		near    = material_of(texelFetch(u_gbuf, clamp(ivec2(floor(pos + d)), ivec2(0), size - 1), 0)) == material;
	}
	if (!near) {
		return 0.0;
	}
	for (int r = 0; r < 3; r++) {
		float radius = float(r) * spacing * 1.4;
		int   n      = r == 0 ? 1 : 8 + 4 * r;
		float w      = exp(-float(r * r) * 0.25);
		for (int k = 0; k < n; k++) {
			float a = (float(k) + 0.5 * float(r & 1)) * 6.2831853 / float(n);
			// (Swaying trees where they stand, between the texels.  A
			// crown with gaps all through it, every other texel, counted
			// for more or for less each time it swayed on to the next
			// texel, and the mist of a whole wood flickered.  Not in the
			// quick look above: there it costs every pixel of every scene.)
			ivec2 q = clamp(ivec2(floor(swayed(u_index, pos + vec2(cos(a), sin(a)) * radius))), ivec2(0), size - 1);
			sum += w * float(material_of(texelFetch(u_gbuf, q, 0)) == material);
			wsum += w;
		}
	}
	return sum / wsum;
}

/*
 *  Mist among dense trees, and the sun (or moon) shining through the gaps
 *  in the canopy into it, in shafts.  The air in front of the surface at
 *  P, from it up towards the viewer, is sampled; each point is in the
 *  sun if the forest floor where its sunbeam lands is (and in the shade of
 *  the canopy if trees hide the floor there).  'amount' is the mist's
 *  thickness at the ground.
 */
vec3 forest_mist(vec3 col, vec3 P, float amount, float lum, float land) {
	vec3  L     = normalize(sun_dir.xyz);
	ivec2 size  = ivec2(tex_size.xy);
	float sunny = 0.0;
	float wsum  = 0.0;
	for (int i = 0; i < 8; i++) {
		float t = 2.0 + float(i) * 5.0;
		vec3  Q = P + vec3(t);    // Towards the viewer.
		float w = exp(-(Q.z - land) / 22.0);
		vec2  G = Q.xy - L.xy * (Q.z / max(L.z, 0.2));    // Where its sunbeam lands.
		ivec2 g = clamp(ivec2(floor(swayed(u_index, G))), ivec2(0), size - 1);    // (Swaying trees where they stand.)
		vec4  s = texelFetch(u_gbuf, g, 0);
		float v = (flags_of(s) & UNLIT) == 0 && above_terrain(s, g) < 3.0 ? texelFetch(u_occ0, g, 0).r : 0.1;
		sunny += v * w * texelFetch(u_mask, g, 0).a;
		wsum += w;
	}
	sunny /= wsum;
	float thick = amount * exp(-(P.z - land) / 16.0);    // Low, under the crowns (over the land: terrain.h).
	vec3  shade = (sky.rgb + bounce.rgb) * vec3(0.85, 0.92, 0.9) + vec3(0.08 * lum);
	vec3  lit   = sun_color.rgb * vec3(1.0, 0.97, 0.88) * sunny * smoothstep(0.05, 0.3, L.z);
	return mix(col, shade, clamp(thick, 0.0, 0.35)) + lit * thick * 0.7;
}

/*
 *  The light in mist over texel t (game texels), at world point M: the
 *  fog's own (the sky's, the sun's), and the lamps' and torches' that reach
 *  the surface round there.
 */
vec3 mist_light(vec3 M, ivec2 t) {
	vec4 o[4] = vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
	for (int k = 0; k < 5; k++) {    // (A few texels round: soft edges.)
		float a = float(k) * 2.39996;    // A spiral of samples.
		ivec2 q = clamp(t + ivec2(round(vec2(cos(a), sin(a)) * sqrt(float(k)) * 4.0)), ivec2(0), ivec2(tex_size.xy) - 1);
		o[0] += texelFetch(u_occ0, q, 0) * 0.2;
		if (shadow_count() > 2) {
			o[1] += texelFetch(u_occ1, q, 0) * 0.2;
		}
		if (shadow_count() > 6) {
			o[2] += texelFetch(u_occ2, q, 0) * 0.2;
		}
		if (shadow_count() > 10) {
			o[3] += texelFetch(u_occ3, q, 0) * 0.2;
		}
	}
	vec3 sum = haze.rgb * 1.15;
	for (int i = 0; i < min(light_count(), 24); i++) {
		vec4  lp = lights[3 * i];
		vec4  lc = lights[3 * i + 1];
		float d  = length(lp.xyz - M);
		if (d >= lp.w) {
			continue;
		}
		float vis = i >= 14 ? 0.5 : i >= shadow_count() ? 1.0 : i < 2 ? o[0][2 + i] : o[(i + 2) / 4][(i + 2) % 4];
		sum += lc.rgb * falloff(d, lp.w) * max(vis, 1.0 - smoothstep(4.0, 14.0, d)) * 0.45;
	}
	return sum;
}

/*
 *  Mist lying along the ground in a fog, in layers: a thick low layer
 *  hugging the ground in slow wisps, and a thin sheet a little higher in
 *  long streaks, carried faster, so the two slide over each other.  The
 *  view ray runs from the surface (P) up towards the viewer (P + t),
 *  crossing thin slabs of the mist, each at a point of its own: what stands
 *  in it has its foot in the mist and its top clear.  It's lit like the
 *  fog, and by the lamps and torches round it: grey by day, dusky by night,
 *  aglow round lamps.
 */
vec3 ground_mist(vec3 col, vec3 P, vec2 pos, float amount, float time, float land) {
	const int   SLABS = 8;
	const float STEP  = 3.0;    // (World units: it's 24 deep, 6 lifts.)
	// (It lies on the land, wherever the land lies: terrain.h.  Heights in
	// it are from there.)
	P.z -= land;
	if (P.z >= float(SLABS) * STEP) {
		return col;
	}
	vec2  w     = P.xy + env2.zw;    // (World pixels.)
	vec2  drift = wind_travel();
	vec2  along = normalize(vec2(0.95, -0.3));    // (The wind's way.)
	// (Churning: the wisps pushed about by a slower, bigger pattern.)
	vec2  q     = (w - drift * 0.2) * 0.012;
	vec2  warp  = vec2(fbm(q + vec2(1.7, 9.2) + time * 0.02), fbm(q + vec2(8.3, 2.8) - time * 0.017)) - 0.47;
	vec3  tint  = mist_light(P + vec3(0.0, 0.0, land) + max(4.0 - P.z, 0.0), ivec2(floor(pos)));
	for (int k = 0; k < SLABS; k++) {
		float lo   = float(k) * STEP;
		float part = clamp((lo + STEP - P.z) / STEP, 0.0, 1.0);    // (How much of it's above the surface.)
		if (part <= 0.0) {
			continue;
		}
		float h    = lo + 0.5 * STEP;
		vec2  m    = w + max(h - P.z, 0.0);    // Where the view ray crosses it.
		float dens = 0.0;
		float low  = exp(-h / 4.0);
		if (low > 0.02) {
			float n = fbm((m - drift * 0.4) * 0.035 + warp * 1.8 + float(k) * 0.07);
			dens += low * mix(0.2, 1.0, smoothstep(0.3, 0.72, n));
		}
		float sheet = exp(-(h - 15.0) * (h - 15.0) / 12.0);
		if (sheet > 0.02) {
			vec2  s = m - drift * 1.3;
			float n = fbm(vec2(dot(s, along) * 0.012, dot(s, vec2(-along.y, along.x)) * 0.05) + warp * 0.8);
			dens += sheet * 0.35 * smoothstep(0.35, 0.75, n);
		}
		col = mix(col, tint, 1.0 - exp(-dens * amount * part * STEP * 0.2));
	}
	return col;
}

/*
 *  Smoke rising from chimneys, fires and the roofs over hearths: a plume
 *  that rises fast, slows and bends over with the breeze, widening and
 *  breaking up into wisps as it goes, churning as it's carried along.  It's
 *  lit by the sky and the sun, shaded on the side away from the sun;
 *  bluish where it's thin, greyer where it's thick.  Returns the smoke's
 *  colour and how much it covers.
 */
const float SMOKE_T = 10.0;    // Seconds smoke lasts.

// Where smoke that left its source 'tau' seconds ago is, relative to it.
vec3 plume_at(float tau, vec2 W) {
	return vec3(W * tau * 2.6, 26.0 * (1.0 - exp(-tau / 1.6)) + 2.0 * tau);
}

vec2 plume_screen(float tau, vec2 W) {
	vec3 p = plume_at(tau, W);
	return p.xy - p.z;
}

vec4 smoke(vec2 pos, float zs, float time) {
	vec2  W      = wind();
	vec3  L      = key_dir();
	vec2  Ls     = L.xy - L.z;    // Towards the sun, on the screen.
	Ls           = length(Ls) > 0.01 ? normalize(Ls) : vec2(0.0, -1.0);
	vec2  endp   = plume_screen(SMOKE_T, W);
	float alpha  = 0.0;
	vec3  colour = vec3(0.0);
	for (int i = 0; i < int(counts.x + 0.5); i++) {
		vec4 S   = smokes[i];
		vec2 rel = pos - (S.xy - S.z);
		if (rel.x < min(0.0, endp.x) - 18.0 || rel.y < min(0.0, endp.y) - 18.0 || rel.x > max(0.0, endp.x) + 18.0
			|| rel.y > max(0.0, endp.y) + 18.0) {
			continue;
		}
		// The nearest point on the plume's middle: coarse, then finer.
		float bt   = 0.0;
		float best = 1e9;
		for (int k = 0; k <= 20; k++) {
			float tau = SMOKE_T * pow(float(k) / 20.0, 1.4);
			vec2  d   = rel - plume_screen(tau, W);
			if (dot(d, d) < best) {
				best = dot(d, d);
				bt   = tau;
			}
		}
		float stp = SMOKE_T * 0.06;
		for (int r = 0; r < 4; r++) {
			stp *= 0.5;
			vec2 d1 = rel - plume_screen(max(bt - stp, 0.0), W);
			vec2 d2 = rel - plume_screen(min(bt + stp, SMOKE_T), W);
			if (dot(d1, d1) < best) {
				best = dot(d1, d1);
				bt   = max(bt - stp, 0.0);
			}
			if (dot(d2, d2) < best) {
				best = dot(d2, d2);
				bt   = min(bt + stp, SMOKE_T);
			}
		}
		float Z = S.z + plume_at(bt, W).z;    // The smoke's height there.
		if (Z < zs - 2.0) {
			continue;    // Behind what's there.
		}
		vec2  tang   = normalize(plume_screen(bt + 0.05, W) - plume_screen(bt, W) + vec2(1e-4));
		vec2  perp   = vec2(-tang.y, tang.x);
		float across = dot(rel - plume_screen(bt, W), perp);
		float age    = bt / SMOKE_T;
		// (Over 1: a fire banked up for the cold, a fuller plume.)
		float fuller = clamp(S.w - 1.0, 0.0, 1.0);
		float r      = (1.6 + 15.0 * pow(age, 0.75)) * (1.0 + 0.7 * fuller);    // Its half width.
		// Churning: noise that travels with the smoke (it's laid out by when
		// the smoke left the chimney), changing shape as it ages.
		float seed = float(i) * 7.3;
		float e    = time - bt;
		vec2  q    = vec2(across / r * 1.1 + seed, e * 0.9);
		q += 1.1 * vec2(noise(q * 0.6 + bt * 0.35), noise(q * 0.6 + 5.2 - bt * 0.3)) * smoothstep(0.0, 0.3, age);
		// Rounded billows rolling up inside it, and finer churn.
		float lump = smoothstep(0.6, 0.05, worley(vec2(across / r * 1.5, e * 1.3) + seed * 3.1 + bt * 0.15));
		float n    = 0.7 * fbm(q + vec2(0.0, bt * 0.2)) + 0.4 * lump;
		// Billows: the edge of the plume bulges and pulls in.
		float edge = r * (0.75 + 0.5 * n);
		float prof = exp(-across * across / (edge * edge) * 2.0);
		float dens = prof * smoothstep(0.18 + 0.5 * age, 0.75, n + 0.25) * (3.2 / sqrt(r + 1.0)) * min(S.w, 1.0)
					 * (1.0 + 2.4 * fuller);    // (Thick and grey enough to show over snow.)
		dens *= smoothstep(0.0, 0.06, age) * (1.0 - smoothstep(0.6, 1.0, age));
		dens *= smoothstep(zs - 2.0, zs + 1.0, Z);
		float a = 1.0 - exp(-dens * 1.8);
		if (a <= 0.001) {
			continue;
		}
		// Light: the sky all round, the sun less where the smoke's between
		// it and this side of the plume.
		float toward = dot(Ls, perp);
		float shade  = exp(-2.2 * exp(-pow((across + toward * r * 0.8) / r, 2.0) * 2.0) * dens * 2.0);
		vec3  albedo = mix(vec3(0.6, 0.63, 0.7), vec3(0.42, 0.41, 0.41), clamp(dens * 1.2 + 0.6 * fuller, 0.0, 1.0));
		vec3  light  = sky.rgb * 0.85 + bounce.rgb * 0.5 + key_light_up() * mix(0.25, 1.0, shade);
		vec3  c      = albedo * light * mix(0.85, 1.12, lump * mix(0.5, 1.0, shade));    // Billows catch the light.
		colour       = colour * (1.0 - a) + c * a;
		alpha        = 1.0 - (1.0 - alpha) * (1.0 - a);
	}
	return vec4(alpha > 0.0 ? colour / alpha : vec3(0.0), alpha);
}

/*
 *  Fireflies at night over grass, swamps and woods: little yellow-green
 *  lights wandering slowly, glowing up and dimming.
 */
vec3 fireflies(vec2 pos, float time) {
	float night = 1.0 - daylight();
	if (night < 0.3 || env.x > 0.5 || weather.x > 0.2 || sky_extra.w < 0.5) {
		return vec3(0.0);
	}
	ivec2 size = ivec2(tex_size.xy);
	vec2  wp   = pos + env2.zw;    // In the world (at the ground).
	vec3  sum  = vec3(0.0);
	const float CELL = 22.0;
	vec2  c0   = floor((wp + 5.0) / CELL);    // (They float up to ~10 above it.)
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			vec2  cell = c0 + vec2(dx, dy);
			float seed = hash12(cell + 31.7);
			if (seed > 0.45) {
				continue;
			}
			vec2  f  = (cell + 0.2 + 0.6 * vec2(hash12(cell + 1.3), hash12(cell + 4.9))) * CELL
					 + vec2(sin(time * 0.31 + seed * 40.0), cos(time * 0.27 + seed * 23.0)) * 6.0;
			float z  = 3.0 + 6.0 * hash12(cell + 8.8) + 1.5 * sin(time * 0.8 + seed * 9.0);
			ivec2 gt = clamp(ivec2(floor(f - env2.zw)), ivec2(0), size - 1);    // The ground under it.
			int   m  = material_of(texelFetch(u_gbuf, gt, 0));
			if (m != MAT_GRASS && m != MAT_SWAMP && m != MAT_FOREST && m != MAT_ORGANIC) {
				continue;
			}
			float glow = smoothstep(0.2, 0.9, sin(time * (0.6 + 0.5 * seed) + seed * 50.0));
			float d    = length(pos - (f - env2.zw - z));
			sum += vec3(0.75, 1.0, 0.3) * glow * (1.6 * exp(-d * d * 2.5) + 0.45 * exp(-d * 0.5));
		}
	}
	return sum * night;
}

/*
 *  Butterflies over meadows on fine days: a pixel or two of colour,
 *  fluttering on a wandering path, wings beating, each with its little
 *  shadow below.  Returns colour and coverage.
 */
vec4 butterflies(vec2 pos, float zs, float time) {
	float day = daylight();
	if (day < 0.5 || env.x > 0.5 || weather.x > 0.0 || weather.y > 0.0 || sky_extra.w < 0.5) {
		return vec4(0.0);
	}
	ivec2 size = ivec2(tex_size.xy);
	vec2  cell_ = floor(pos);
	vec2  wp    = pos + env2.zw;
	const float CELL = 48.0;
	vec2  c0    = floor((wp + 4.0) / CELL);
	vec3  L     = normalize(sun_dir.xyz);
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			vec2  cell = c0 + vec2(dx, dy);
			float seed = hash12(cell + 71.3);
			if (seed > 0.3) {
				continue;
			}
			float t  = time * (0.8 + 0.3 * seed);
			vec2  f  = (cell + 0.5) * CELL + vec2(sin(t * 0.7 + seed * 30.0) * 14.0 + sin(t * 2.3) * 3.0,
												  cos(t * 0.6 + seed * 17.0) * 12.0 + cos(t * 2.9) * 3.0);
			float z  = 5.0 + 2.0 * sin(t * 1.7 + seed * 5.0) + abs(sin(t * 6.0)) * 1.5;
			ivec2 gt = clamp(ivec2(floor(f - env2.zw)), ivec2(0), size - 1);
			if (material_of(texelFetch(u_gbuf, gt, 0)) != MAT_GRASS) {
				continue;
			}
			vec2 sp   = floor(f - env2.zw - z);
			bool open = fract(time * 7.0 + seed * 3.0) < 0.5;
			if (z >= zs - 0.5 && (cell_ == sp || (open && (cell_ == sp + vec2(-1.0, 0.0) || cell_ == sp + vec2(1.0, 0.0))))) {
				float k      = hash12(cell + 2.2);
				vec3  colour = k < 0.35 ? vec3(0.95, 0.93, 0.85) : k < 0.65 ? vec3(0.98, 0.8, 0.2) : k < 0.85 ? vec3(0.95, 0.45, 0.1) : vec3(0.45, 0.6, 0.95);
				vec3  light  = sky.rgb * 0.8 + bounce.rgb * 0.5 + key_light_up() * 0.8;
				return vec4(to_linear(colour) * light, 1.0);
			}
			// Its shadow on the ground.
			vec2 sh = floor(f - L.xy * (z / max(L.z, 0.3)) - env2.zw);
			if (cell_ == sh && zs < 2.0) {
				return vec4(0.0, 0.0, 0.0, 0.3);
			}
		}
	}
	return vec4(0.0);
}

/*
 *  Dry leaves blown along the ground in gusts: each skitters a few tiles
 *  downwind, tumbling end over end and hopping, then lies still until
 *  it's gone (and another blows in somewhere else).  Only over open ground,
 *  outdoors.  Returns colour and coverage.
 */
vec4 skittering_leaves(vec2 pos, float zs, float time) {
	if (env.x > 0.5 || roofs.z > 0.5 || weather.y > 0.2 || zs > 3.0) {
		return vec4(0.0);
	}
	vec2  W  = wind();
	float ws = length(W);
	if (ws < 0.15) {
		return vec4(0.0);
	}
	vec2  Wd   = W / ws;
	vec2  wp   = pos + env2.zw;
	float gust = smoothstep(0.35, 0.65, fbm(wp * 0.02 - wind_travel() * 0.06));
	if (gust <= 0.0) {
		return vec4(0.0);
	}
	const float CELL  = 32.0;
	vec2        c0    = floor((wp - Wd * 40.0) / CELL);
	vec2        here  = floor(pos);
	vec3        light = sky.rgb * 0.8 + bounce.rgb * 0.5 + key_light_up() * 0.8;
	float       shade = 0.0;
	for (int dy = -1; dy <= 2; dy++) {
		for (int dx = -1; dx <= 2; dx++) {
			vec2  cell = c0 + vec2(dx, dy);
			float seed = hash12(cell + 13.7);
			if (seed > 0.45) {
				continue;
			}
			float period = 5.0 + 4.0 * hash12(cell + 1.1);
			float ph     = time / period + seed * 10.0;
			float cycle  = floor(ph);
			float t      = fract(ph) * period;
			vec2  start  = (cell + vec2(hash12(cell + cycle * 1.31), hash12(cell + cycle * 2.71 + 5.0))) * CELL;
			float run    = 1.6 + 1.4 * hash12(cell + cycle * 0.7);
			float tt     = min(t, run);
			float dist   = (14.0 + 26.0 * ws) * tt * (1.0 - 0.45 * tt / run);
			vec2  f      = start + Wd * dist + vec2(-Wd.y, Wd.x) * sin(tt * 3.0 + seed * 9.0) * 2.0;
			float hop    = abs(sin(tt * 8.0 + seed * 4.0)) * 1.6 * (1.0 - tt / run);
			float fade   = smoothstep(0.0, 0.25, t) * (1.0 - smoothstep(period - 1.2, period, t)) * gust;
			if (fade <= 0.05) {
				continue;
			}
			vec2 rel = here - floor(f - env2.zw - hop);
			if (abs(rel.x) > 1.0 || abs(rel.y) > 1.0) {
				if (hop > 0.6 && here == floor(f - env2.zw)) {
					shade = max(shade, 0.25 * fade);
				}
				continue;
			}
			// Only over open ground.
			ivec2 gt = clamp(ivec2(floor(f - env2.zw)), ivec2(0), ivec2(tex_size.xy) - 1);
			vec4  gg = texelFetch(u_gbuf, gt, 0);
			int   m  = material_of(gg);
			if ((flags_of(gg) & GROUND) == 0 || above_terrain(gg, gt) > 3.0 || !(m == MAT_SOLID || sandy(m) || m == MAT_GRASS)) {
				continue;
			}
			// Two pixels, end over end as it tumbles.
			vec2 o = t < run && fract(tt * 5.0 + seed) < 0.5 ? vec2(0.0, 1.0) : vec2(1.0, 0.0);
			if (rel == vec2(0.0) || rel == o) {
				float k = hash12(cell + cycle * 3.3);
				vec3  c = k < 0.4 ? vec3(0.62, 0.3, 0.07) : k < 0.75 ? vec3(0.48, 0.2, 0.05) : vec3(0.7, 0.55, 0.18);
				return vec4(to_linear(c) * light * (rel == o ? 0.8 : 1.0), fade);
			}
		}
	}
	return vec4(0.0, 0.0, 0.0, shade);
}

/*
 *  Shadows of birds flying high over sunlit country, gliding across now and
 *  then.  Returns how much shadow falls on the surface at P.
 */
float bird_shadow(vec3 P, float time) {
	if (env.x > 0.5 || daylight() < 0.55 || sun_color.w < 0.3) {
		return 0.0;
	}
	vec3  L   = normalize(sun_dir.xyz);
	vec2  wp  = P.xy + env2.zw;
	float sum = 0.0;
	for (int i = 0; i < 4; i++) {
		float seed = hash11(float(i) * 7.7 + 1.3);
		vec2  dir  = normalize(vec2(cos(seed * 6.28), sin(seed * 6.28)));
		const float D = 1100.0;
		vec2  b    = vec2(hash11(seed * 3.1), hash11(seed * 5.7)) * D + dir * time * (55.0 + 25.0 * seed);
		float alt  = 110.0;
		vec2  shadow_at = b - L.xy * ((alt - P.z) / max(L.z, 0.3));
		vec2  rel  = mod(wp - shadow_at + D * 0.5, D) - D * 0.5;    // Nearest copy of its path.
		// In the bird's frame: along its flight, and across (its wings).
		// (A big bird: a hawk or a raven.)
		float along  = dot(rel, dir) / 1.5;
		float across = dot(rel, vec2(-dir.y, dir.x)) / 1.5;
		// A gull: a slim body, and swept wings that beat now and then (it
		// glides between).  Crisp: it's high up, so there's little blur.
		float beat   = smoothstep(0.6, 0.9, sin(time * 0.7 + seed * 11.0));
		float flap   = sin(time * 9.0 + seed * 20.0) * beat;
		float wing   = abs(across);
		float span   = 6.5 - 1.5 * max(flap, 0.0);
		float body   = 1.0 - smoothstep(0.7, 1.2, length(vec2(along / 2.6, across / 0.8)));
		float sweep  = along + wing * (0.45 + 0.15 * flap) + wing * wing * 0.03;
		float wings  = (1.0 - smoothstep(0.55, 0.9, abs(sweep + 0.1) / (1.6 - 0.18 * wing))) * (1.0 - smoothstep(span - 0.5, span, wing));
		sum += max(body, wings);
	}
	return clamp(sum, 0.0, 1.0) * 0.55;
}

/*
 *  Will-o'-the-wisps: a pale glowing orb with a soft halo, dimmer behind
 *  the leaves.
 */
vec3 wisp_glow(vec2 pos, float zs, bool foliage, float time) {
	vec3 sum = vec3(0.0);
	for (int i = 0; i < int(counts.y + 0.5); i++) {
		vec4  w = wisps[i];
		float d = length(pos - (w.xy - w.z));
		if (d > 30.0) {
			continue;
		}
		float behind = zs > w.z + 1.0 ? (foliage ? 0.5 : 0.2) : 1.0;
		float pulse  = 0.85 + 0.15 * sin(time * 3.0 + float(i));
		// A bright heart, a soft glowing body that wavers, and a wide faint
		// halo.
		vec2  off    = pos - (w.xy - w.z);
		float waver  = 1.0 + 0.25 * sin(atan(off.y, off.x) * 3.0 + time * 2.0);
		sum += w.w * behind * pulse
			   * (vec3(0.85, 1.0, 0.95) * 2.4 * exp(-d * d * 0.6) + vec3(0.45, 1.0, 0.8) * 0.9 * exp(-d * d / (5.0 * waver))
				  + vec3(0.3, 0.9, 0.75) * 0.25 * exp(-d * 0.18));
	}
	return sum;
}

/*
 *  Where grass grows in tufts: for a spot on the ground (world), how close
 *  it is to the middle of its tuft (1 = middle, 0 = between tufts) and
 *  the way out from the middle.  Tufts are on staggered rows, each a little
 *  off its place and its own size.
 */
vec3 tuft_at(vec2 wp) {
	const float S = 4.0;
	float row  = floor(wp.y / S);
	vec2  q    = vec2(wp.x / S + 0.5 * mod(row, 2.0), wp.y / S);
	vec2  cell = floor(q);
	vec2  mid  = cell + 0.5 + (vec2(hash12(cell + 0.3), hash12(cell + 7.1)) - 0.5) * 0.45;
	vec2  d    = (q - mid) * S;
	float size = S * (0.45 + 0.3 * hash12(cell + 3.3));
	return vec3(1.0 - smoothstep(0.3 * size, size, length(d)), length(d) > 0.01 ? normalize(d) : vec2(0.0));
}

/*
 *  Heat rising off open fires: how far to shift where the image is read
 *  from (game texels), wavering upward in a column over the flames.
 */
vec2 heat_shimmer(vec2 pos, float time) {
	vec2 shift = vec2(0.0);
	for (int i = 0; i < min(light_count(), 12); i++) {
		vec4 lp = lights[3 * i];
		vec4 lc = lights[3 * i + 1];
		if (light_raw(lc) < 0.9) {
			continue;
		}
		vec2  rel    = pos - (lp.xy - lp.z);
		float h      = -(rel.x + rel.y) * 0.5;      // Up the screen from the flames.
		float across = (rel.x - rel.y) * 0.7071;
		// (A torch: a little shimmer just over the flame; a big fire, more.)
		float big    = smoothstep(1.05, 1.2, light_raw(lc));
		float H      = mix(9.0, 26.0, big);
		float Wd     = mix(2.0, 5.0, big);
		if (h < -3.0 || h > H || abs(across) > 2.5 * Wd) {
			continue;
		}
		float s = smoothstep(-3.0, 3.0, h) * (1.0 - smoothstep(0.4 * H, H, h)) * exp(-across * across / (Wd * Wd));
		vec2  q = vec2(across * 0.45, h * 0.28 - time * 3.2);
		vec2  w = vec2(noise(q + vec2(light_seed(lc) * 17.0, 0.0)), noise(q + vec2(5.7, light_seed(lc) * 31.0))) - 0.5;
		w += 0.5 * (vec2(noise(q * 2.1 + 3.3), noise(q * 2.1 + 9.1)) - 0.5);
		shift += w * s * mix(1.4, 2.6, big);    // Up to a game pixel or so.
	}
	return shift;
}

/*
 *  Water splashing from the feet of those wading.  Returns colour and
 *  coverage.
 */
vec4 footfalls(vec2 pos, float zs, float time) {
	vec4 sum = vec4(0.0);
	for (int i = 0; i < int(counts.z + 0.5); i++) {
		vec4  A      = walkers[2 * i];
		vec4  B      = walkers[2 * i + 1];
		int   ground = int(B.z + 0.5);
		float speed  = length(B.xy);
		float moving = smoothstep(2.0, 8.0, speed);
		vec2  rel    = pos - (A.xy - A.z);
		if (moving <= 0.0 || ground == 0 || dot(rel, rel) > 30.0 * 30.0) {
			continue;
		}
		vec2 dir = B.xy / max(speed, 0.01);
		if (ground == 1 || ground == 2) {    // Splashes (if it's water, not mud).
			ivec2 size = ivec2(tex_size.xy);
			float wet  = 0.0;
			for (int k = 0; k < 8; k++) {
				vec2 d = vec2(cos(float(k) * 0.785398), sin(float(k) * 0.785398)) * (A.w + 2.5);
				wet += texelFetch(u_mask, clamp(ivec2(floor(A.xy - A.z + d)), ivec2(0), size - 1), 0).r > 0.5 ? 1.0 : 0.0;
			}
			if (wet < 3.0) {
				continue;
			}
			vec2 cell = floor(pos);
			for (int j = 0; j < 8; j++) {
				float seed = hash11(float(j) * 5.1 + float(i) * 3.7);
				float life = fract(time * 2.3 + float(j) / 8.0 + seed * 0.3);
				float ang  = atan(dir.y, dir.x) + (seed - 0.5) * 3.0;
				vec2  xy   = A.xy + dir * A.w * 0.6 + vec2(cos(ang), sin(ang)) * (1.0 + 5.0 * life);
				float z    = A.z + 0.5 + 12.0 * life * (1.0 - life);
				if (z < zs - 0.5 || cell != floor(xy - z)) {
					continue;
				}
				float a     = (1.0 - life) * moving * 0.9;
				vec3  light = sky.rgb + bounce.rgb + key_light_up();
				vec3  c     = ground == 2 ? light * vec3(0.45, 0.44, 0.33) : light * vec3(0.8, 0.88, 0.92);
				sum.rgb     = sum.rgb * (1.0 - a) + c * a;
				sum.a       = 1.0 - (1.0 - sum.a) * (1.0 - a);
			}
		}
	}
	return vec4(sum.a > 0.0 ? sum.rgb / sum.a : vec3(0.0), sum.a);
}

/*
 *  Dust kicked up by each footstep on dry sand and dirt: a little cloud
 *  thrown back from the foot that billows out, rises a little, drifts off
 *  on the breeze and settles, over a couple of seconds.  It's the colour
 *  of the ground it came from, lit like smoke: brighter on the side
 *  towards the sun, shaded underneath.  Returns colour and coverage.
 */
vec4 dust(vec2 pos, float zs, float time) {
	float dry = (1.0 - smoothstep(0.1, 0.4, weather.z)) * (1.0 - smoothstep(0.1, 0.4, weather.w));
	if (dry <= 0.0) {
		return vec4(0.0);
	}
	ivec2 size   = ivec2(tex_size.xy);
	vec2  W      = wind();
	vec3  L      = key_dir();
	vec2  Ls     = L.xy - L.z;
	Ls           = length(Ls) > 0.01 ? normalize(Ls) : vec2(0.0, -1.0);
	vec3  colour = vec3(0.0);
	float alpha  = 0.0;
	for (int i = 0; i < int(counts.w + 0.5); i++) {
		vec4  F   = prints[i];
		float age = abs(F.w);
		const float LIFE = 2.6;
		if (age > LIFE) {
			break;    // The rest of the trail is older.
		}
		vec2 rel0 = pos - F.xy;
		if (dot(rel0, rel0) > 26.0 * 26.0) {
			continue;
		}
		ivec2 ft = clamp(ivec2(floor(F.xy)), ivec2(0), size - 1);    // (The ground there: z = 0.)
		if (!sandy(material_of(texelFetch(u_gbuf, ft, 0)))) {
			continue;
		}
		float seed = hash12(floor((F.xy + env2.zw) * 4.0));    // (In the world: the same as the view scrolls.)
		vec2  dir  = vec2(cos(F.z), sin(F.z));
		// Its middle: thrown back from the foot, drifting downwind, rising.
		float k   = 1.0 - exp(-age * 2.5);
		vec2  mid = F.xy - dir * 2.5 * k + W * age * 1.3 + vec2(-dir.y, dir.x) * sign(F.w) * 1.2 * k;
		float h   = 1.0 + 4.0 * k + 0.8 * age;
		float r   = 2.0 + 7.0 * sqrt(age / LIFE);
		if (h + r * 0.5 < zs - 1.0) {
			continue;    // Behind something.
		}
		vec2  d    = pos - (mid - h);
		float dl   = length(d);
		if (dl > r * 1.6) {
			continue;
		}
		// Billowing: noise that turns over as the cloud grows.
		vec2  q    = d / r * 1.7 + seed * 13.0;
		q += 0.6 * vec2(noise(q * 1.3 + age * 0.9), noise(q * 1.3 + 4.1 - age * 0.7));
		float n    = fbm(q * 1.2 + vec2(0.0, -age * 0.8));
		float edge = r * (0.65 + 0.55 * n);
		float dens = exp(-dl * dl / (edge * edge) * 1.6) * smoothstep(0.25, 0.75, n + 0.2 - 0.25 * age / LIFE);
		dens *= smoothstep(0.0, 0.12, age) * pow(1.0 - age / LIFE, 1.5) * dry;
		float a = 1.0 - exp(-dens * 2.2);
		if (a <= 0.003) {
			continue;
		}
		// The colour of the ground it came from, as it looks now (averaged
		// over a few pixels), a little paler: brighter on the sunward side,
		// shaded underneath.  (Never greyed.)
		// (Only the ground's own pixels, round the print: not the feet and
		// legs of whoever's standing on it.)
		vec3  ground = vec3(0.0);
		float gn     = 0.0;
		for (int k = 0; k < 12; k++) {
			float ang = float(k) * 0.5236 + seed * 6.283;
			vec2  o   = vec2(cos(ang), sin(ang)) * (k < 6 ? 3.0 : 6.0);
			ivec2 q   = clamp(ivec2(floor(F.xy + o)), ivec2(0), size - 1);
			vec4  gq  = texelFetch(u_gbuf, q, 0);
			int   fq  = flags_of(gq);
			if ((fq & GROUND) == 0 || (fq & (ACTOR | UNLIT)) != 0 || above_terrain(gq, q) > 3.0) {
				continue;
			}
			ground += lit_at(q);
			gn += 1.0;
		}
		// (None to be seen: a sandy brown in the light there is.)
		ground = gn > 0.0 ? ground / gn : vec3(0.45, 0.34, 0.2) * (sky.rgb + 0.6 * key_light()) * 0.8;
		float lit   = clamp(0.55 + 0.45 * dot(d / max(r, 0.01), Ls) * key_shows() + 0.3 * (n - 0.5), 0.0, 1.0);
		float under = smoothstep(-0.2, 0.9, dot(d, vec2(0.7071)) / r);    // Lower part, towards the viewer.
		vec3  c     = ground * mix(1.05, 1.75, lit) * mix(1.0, 0.85, under) + sky.rgb * 0.06;
		colour       = colour * (1.0 - a) + c * a;
		alpha        = 1.0 - (1.0 - alpha) * (1.0 - a);
	}
	return vec4(alpha > 0.0 ? colour / alpha : vec3(0.0), alpha);
}

/*
 *  Where blows land, light of its own: a flash, and sparks off armour,
 *  embers from fire, crackling sparks from lightning, motes from magic;
 *  more and further for a heavy blow, thrown mostly away from the one who
 *  struck it.  (Blood, chips and dust are in impact_spray().)
 */
vec3 sparks(vec2 pos, float zs, float time) {
	vec3 sum = vec3(0.0);
	for (int i = 0; i < impact_count(); i++) {
		vec4 M = impacts[i];
		if (M.w < 0.0) {
			continue;    // (A scorch.)
		}
		int   kind;
		bool  heavy;
		bool  aimed;
		vec2  dir;
		float age;
		impact_info(M, kind, heavy, dir, aimed, age);
		vec2 rel = pos - (M.xy - M.z);
		if (kind == IMPACT_THUD || age > 0.95 || dot(rel, rel) > 40.0 * 40.0) {
			continue;
		}
		vec3  flash      = vec3(1.0, 0.9, 0.7) * 0.6;
		float flash_life = 0.05;
		int   n          = 0;
		vec3  hot0       = vec3(1.0, 0.95, 0.75);
		vec3  hot1       = vec3(1.0, 0.45, 0.1);
		float speed      = 28.0;
		float rise       = 0.6;
		float grav       = 45.0;
		float life0      = 0.25;
		if (kind == IMPACT_GLANCE) {
			flash      = vec3(1.0, 0.9, 0.7) * 2.2;
			flash_life = 0.07;
			n          = 12;
		} else if (kind == IMPACT_FIRE) {    // Embers, drifting up.
			flash      = vec3(1.0, 0.55, 0.2) * 2.6;
			flash_life = 0.18;
			n          = 10;
			hot0       = vec3(1.0, 0.8, 0.35);
			hot1       = vec3(0.9, 0.2, 0.03);
			speed      = 14.0;
			rise       = 1.2;
			grav       = -8.0;
			life0      = 0.45;
		} else if (kind == IMPACT_SHOCK) {    // Quick blue-white sparks.
			flash      = vec3(0.6, 0.8, 1.0) * 3.2;
			flash_life = 0.1;
			n          = 9;
			hot0       = vec3(0.9, 0.95, 1.0);
			hot1       = vec3(0.35, 0.55, 1.0);
			speed      = 42.0;
			rise       = 0.4;
			grav       = 20.0;
			life0      = 0.16;
		} else if (kind == IMPACT_MAGIC) {    // Slow motes.
			flash      = vec3(0.8, 0.5, 1.0) * 2.4;
			flash_life = 0.2;
			n          = 9;
			hot0       = vec3(0.95, 0.8, 1.0);
			hot1       = vec3(0.45, 0.25, 1.0);
			speed      = 12.0;
			rise       = 1.0;
			grav       = -5.0;
			life0      = 0.5;
		} else if (kind == IMPACT_BONE) {
			flash = vec3(1.0, 0.9, 0.75) * 0.9;
		}
		float big = heavy ? 1.5 : 1.0;
		float d0  = length(rel) / big;
		if (kind == IMPACT_MAGIC && age < 0.48 && M.z + 3.0 >= zs) {
			// A short, broken wave spreads outward as the flash fades.
			float f = age / 0.48;
			float radius = 2.0 + 11.0 * (1.0 - (1.0 - f) * (1.0 - f));
			float arc = smoothstep(0.19, 0.64, noise(rel * 0.21 + M.xy + env2.zw));
			float ring = 1.0 - smoothstep(0.04, 0.89, abs(d0 - radius));
			sum += flash * ring * arc * (1.0 - f) * 0.62;
		}
		sum += flash * exp(-d0 * d0 * 0.35) * (1.0 - smoothstep(0.0, flash_life * big, age)) * big;
		if (heavy) {
			n += n / 2;
		}
		for (int j = 0; j < 18; j++) {
			if (j >= n) {
				break;
			}
			float seed = hash11(float(j) * 1.7 + float(i) * 9.3 + floor(M.x + env2.z) * 0.13);
			float life = life0 * (1.0 + 1.2 * seed);
			if (age > life) {
				continue;
			}
			float ang = seed * 6.2832 * 3.0;
			vec2  fl  = vec2(cos(ang), sin(ang));
			if (aimed && hash11(seed * 7.1) < 0.7) {
				fl = normalize(dir + 0.8 * fl);
			}
			vec3 v = vec3(fl, rise * (0.6 + 0.8 * hash11(seed * 5.3))) * speed * (1.0 + 0.8 * hash11(seed * 2.9)) * (heavy ? 1.3 : 1.0);
			// Its path: thrown out, falling (or, embers, drifting up).
			float t0 = max(age - 0.035, 0.0);
			vec3  p1 = M.xyz + v * age + vec3(0.0, 0.0, -grav * age * age);
			vec3  p0 = M.xyz + v * t0 + vec3(0.0, 0.0, -grav * t0 * t0);
			if (p1.z < zs - 1.0) {
				continue;
			}
			vec2  a  = p0.xy - p0.z;
			vec2  b  = p1.xy - p1.z;
			vec2  ab = b - a;
			float t  = clamp(dot(pos - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
			float d  = length(pos - (a + ab * t));
			float k  = age / life;
			vec3  hot = mix(hot0, hot1, k) * (kind == IMPACT_GLANCE ? 1.0 : 0.8);
			if (kind == IMPACT_FIRE || kind == IMPACT_MAGIC) {
				hot *= 0.7 + 0.3 * sin(time * 30.0 + seed * 40.0);    // (Flickering.)
			}
			sum += hot * (1.0 - smoothstep(0.3, 0.8, d)) * (1.0 - k) * 2.5;
		}
	}
	return sum;
}

/*
 *  What a blow throws out that has no light of its own: blood, in drops
 *  and a fine spray, flying away from the one who struck; chips and dust
 *  off bone or stone; and a body hitting the ground, dust thrown out low
 *  round it.  Lit by the light about.  Returns colour and coverage.
 */
vec4 impact_spray(vec2 pos, float zs, float time) {
	vec3  colour = vec3(0.0);
	float alpha  = 0.0;
	vec3  light  = min(sky.rgb + bounce.rgb + 0.75 * key_light(), vec3(1.3));    // (Not bleached at noon.)
	for (int i = 0; i < impact_count(); i++) {
		vec4 M = impacts[i];
		if (M.w < 0.0) {
			continue;
		}
		int   kind;
		bool  heavy;
		bool  aimed;
		vec2  dir;
		float age;
		impact_info(M, kind, heavy, dir, aimed, age);
		if (kind != IMPACT_BLOOD && kind != IMPACT_BONE && kind != IMPACT_THUD) {
			continue;
		}
		vec2 rel = pos - (M.xy - M.z);
		if (dot(rel, rel) > 40.0 * 40.0) {
			continue;
		}
		float seed0 = hash11(floor(M.x + env2.z) * 0.37 + floor(M.y + env2.w) * 0.11);
		if (kind == IMPACT_THUD) {
			// Puffs thrown out round it along the ground, rising a little,
			// thinning.
			if (age > 1.0) {
				continue;
			}
			float spread = (heavy ? 10.0 : 6.5) * (1.0 - exp(-age * 4.5)) + 1.0;
			float h      = 0.8 + 2.5 * age;
			float rl     = (heavy ? 3.4 : 2.4) * (0.6 + 0.9 * age);
			if (M.z + h + rl < zs - 1.0) {
				continue;    // (Behind something.)
			}
			float dens = 0.0;
			for (int k = 0; k < 7; k++) {
				float ang = float(k) * 0.8976 + seed0 * 6.283;
				vec2  c   = M.xy + vec2(cos(ang), sin(ang)) * spread * (0.75 + 0.35 * hash11(seed0 + float(k)));
				vec2  dd  = pos - (c - (M.z + h));
				dens += exp(-dot(dd, dd) / (rl * rl));
			}
			float a = clamp(dens, 0.0, 1.0) * 0.45 * pow(1.0 - age, 1.5) * smoothstep(0.0, 0.05, age);
			// (The ground's colour round it, as it looks now, paler.)
			vec3 ground = vec3(0.0);
			for (int k = 0; k < 4; k++) {
				vec2 q = M.xy - M.z + vec2(k < 2 ? -9.0 : 9.0, (k % 2) == 0 ? -6.0 : 6.0);
				ground += texture(u_src, (q - view_rect.xy) / view_rect.zw).rgb;
			}
			vec3 c = ground * 0.25 * 1.15 + vec3(0.04);
			colour  = colour * (1.0 - a) + c * a;
			alpha   = 1.0 - (1.0 - alpha) * (1.0 - a);
			continue;
		}
		bool blood = kind == IMPACT_BLOOD;
		// A fine spray right off the wound, for an instant.
		if (blood && age < 0.22) {
			vec2  off = rel - (aimed ? dir : vec2(0.0)) * age * 22.0;
			float r2  = (heavy ? 4.0 : 2.0) + age * 24.0;
			float a   = exp(-dot(off, off) / r2) * 0.6 * (1.0 - age / 0.22) * (heavy ? 1.0 : 0.7);
			vec3  c   = vec3(0.26, 0.01, 0.015) * light;
			colour    = colour * (1.0 - a) + c * a;
			alpha     = 1.0 - (1.0 - alpha) * (1.0 - a);
		}
		int n = blood ? (heavy ? 16 : 8) : (heavy ? 12 : 7);
		for (int j = 0; j < 16; j++) {
			if (j >= n) {
				break;
			}
			float seed = hash11(float(j) * 2.3 + float(i) * 7.7 + seed0 * 31.0);
			float life = 0.3 + 0.35 * seed;
			if (age > life) {
				continue;
			}
			float ang = seed * 6.2832 * 5.0;
			vec2  fl  = vec2(cos(ang), sin(ang));
			if (aimed && hash11(seed * 3.7) < 0.85) {
				fl = normalize(dir + 0.7 * fl);
			}
			float speed = (18.0 + 26.0 * hash11(seed * 1.9)) * (heavy ? 1.3 : 1.0);
			vec3  v     = vec3(fl * speed, 10.0 + 25.0 * hash11(seed * 4.1));
			float t0    = max(age - 0.025, 0.0);
			vec3  p1    = M.xyz + v * age + vec3(0.0, 0.0, -60.0 * age * age);
			vec3  p0    = M.xyz + v * t0 + vec3(0.0, 0.0, -60.0 * t0 * t0);
			if (p1.z < zs - 1.0) {
				continue;    // (Landed, or behind something.)
			}
			vec2  a  = p0.xy - p0.z;
			vec2  b  = p1.xy - p1.z;
			vec2  ab = b - a;
			float t  = clamp(dot(pos - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
			float d  = length(pos - (a + ab * t));
			float r  = 0.7 + 0.45 * hash11(seed * 6.1) + (heavy ? 0.2 : 0.0);
			float cov = (1.0 - smoothstep(r * 0.5, r, d)) * (1.0 - smoothstep(0.7, 1.0, age / life)) * 0.95;
			vec3  c   = blood ? mix(vec3(0.34, 0.015, 0.02), vec3(0.16, 0.0, 0.01), hash11(seed * 8.3)) * light
								: mix(vec3(0.6, 0.57, 0.5), vec3(0.32, 0.3, 0.27), hash11(seed * 8.3)) * light;
			colour = colour * (1.0 - cov) + c * cov;
			alpha  = 1.0 - (1.0 - alpha) * (1.0 - cov);
		}
	}
	return vec4(alpha > 0.0 ? colour / alpha : vec3(0.0), alpha);
}

/*
 *  The ground an explosion scorched: blackened, darkest in the middle,
 *  with a ragged edge; embers glowing in it for the first seconds; fading
 *  away over a few minutes.  (Only on the ground there, not on the people
 *  standing on it, nor on water.)
 */
vec3 scorched(vec3 col, vec2 pos, vec4 g, float zs, float time) {
	if ((flags_of(g) & ACTOR) != 0) {
		return col;
	}
	int mat = material_of(g);
	if (mat == MAT_WATER || mat == MAT_VOID) {
		return col;
	}
	for (int i = 0; i < impact_count(); i++) {
		vec4 M = impacts[i];
		if (M.w >= 0.0) {
			continue;
		}
		float age    = -M.w - 1.0;
		float radius = floor(M.z / 256.0);
		float gz     = M.z - 256.0 * radius;
		if (abs(zs - gz) > 2.5) {
			continue;
		}
		vec2  rel = pos + zs - M.xy;    // (The texel's world point.)
		float r   = length(rel) / radius;
		if (r > 1.5) {
			continue;
		}
		float seed  = hash11(floor(M.x + env2.z) * 0.29 + floor(M.y + env2.w) * 0.17);
		vec2  q     = (rel + seed * 37.0) * 0.22;
		float n     = fbm(q);
		// (A ragged edge, with streaks thrown out from the middle.)
		float ang   = atan(rel.y, rel.x);
		float rays  = noise(vec2(ang * 3.5 + seed * 20.0, seed * 7.0)) * 0.6 + noise(vec2(ang * 9.0, seed * 3.0 + 4.0)) * 0.4;
		float edge  = 0.72 + 0.5 * (rays - 0.45) + 0.2 * (n - 0.5);
		float burnt = 1.0 - smoothstep(edge - 0.18, edge, r);
		float fade  = 1.0 - smoothstep(60.0, 180.0, age);
		float soot  = burnt * (0.5 + 0.35 * (1.0 - smoothstep(0.0, 0.6, r)) + 0.15 * fbm(q * 3.1)) * fade;
		col *= 1.0 - 0.78 * clamp(soot, 0.0, 1.0);
		if (age < 8.0) {
			// Embers in the cracks, dying.
			float crack = smoothstep(0.6, 0.74, fbm(q * 2.4 + 5.0));
			float glow  = (1.0 - age / 8.0) * (1.0 - age / 8.0) * (0.65 + 0.35 * sin(time * 6.0 + n * 23.0));
			col += vec3(1.0, 0.33, 0.07) * crack * burnt * glow * 1.4;
		}
	}
	return col;
}

/*
 *  A falling drop of water: from world point F (its top), 'k' seconds into
 *  a fall of 'fall' seconds; drawn as a short bright streak with a splash
 *  where it lands.  'shine' is the light it catches.  Returns colour and
 *  coverage.
 */
vec4 drop_at(vec2 pos, float zs, vec3 F, float k, vec3 shine) {
	const float G = 90.0;    // Units per second per second.
	float fall = sqrt(2.0 * F.z / G);
	if (k < fall) {
		float z1 = F.z - 0.5 * G * k * k;
		float z0 = F.z - 0.5 * G * max(k - 0.05, 0.0) * max(k - 0.05, 0.0);
		if (z1 < zs - 0.5) {
			return vec4(0.0);
		}
		vec2  a  = F.xy - z0;
		vec2  b  = F.xy - z1;
		vec2  ab = b - a;
		float u  = clamp(dot(pos - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
		float d  = length(pos - (a + ab * u));
		return vec4(shine * mix(0.8, 1.6, u), (1.0 - smoothstep(0.35, 0.8, d)) * 0.95);
	}
	// The splash: a little ring spreading, and a couple of specks thrown up.
	float t = k - fall;
	if (t > 0.5 || zs > 2.0) {
		return vec4(0.0);
	}
	vec2  rel  = pos - F.xy;
	float r    = 0.8 + t * 9.0;
	float ring = exp(-pow((length(rel) - r) * 1.5, 2.0)) * (1.0 - t / 0.5);
	float spk  = 0.0;
	for (int j = 0; j < 3; j++) {
		vec2  dir = vec2(cos(float(j) * 2.1 + F.x), sin(float(j) * 2.1 + F.y));
		vec2  sp  = F.xy + dir * t * 12.0 - (8.0 * t - 34.0 * t * t);
		spk += (1.0 - smoothstep(0.3, 0.7, length(pos - sp))) * step(t, 0.3);
	}
	return vec4(shine, clamp(ring * 0.6 + spk * 0.85, 0.0, 0.9));
}

/*
 *  Water dripping off the eaves after rain, steadily, more while it's wet.
 */
vec4 eave_drips(vec2 pos, float zs, float time, vec3 shine) {
	vec4 sum = vec4(0.0);
	for (int i = 0; i < int(extra.y + 0.5); i++) {
		vec4 D   = drips[i];
		vec2 rel = pos - (D.xy - D.z);
		if (rel.x < -4.0 || rel.y < -4.0 || rel.x > D.z + 12.0 || rel.y > D.z + 12.0) {
			continue;
		}
		// (A steady beat for each eave, so the drops never run backwards;
		// as it dries, fewer of the beats bring a drop.)
		float period = 1.6 * (0.8 + 0.4 * D.w);
		float beat   = floor((time + D.w * 17.0) / period);
		if (hash11(beat * 1.37 + D.w * 91.0) > smoothstep(0.15, 0.9, weather.z)) {
			continue;
		}
		float k      = mod(time + D.w * 17.0, period);
		vec4  d      = drop_at(pos, zs, D.xyz, k, shine);
		// A bead swelling at the edge before it falls, catching the light.
		// (Hidden behind whatever's in front of the eave.)
		float swell = smoothstep(period - 0.8, period, k) * (1.0 - smoothstep(0.4, 0.9, length(pos - (D.xy - D.z)))) * step(zs - 0.5, D.z);
		d           = vec4(d.a > 0.0 ? d.rgb : shine * 1.4, max(d.a, swell * 0.85));
		// A dark wet spot where they land.
		if (zs < 2.0 && d.a < 0.05) {
			float spot = 1.0 - smoothstep(0.8, 2.2, length(pos - D.xy));
			d          = vec4(vec3(0.0), spot * 0.3 * smoothstep(0.2, 0.8, weather.z));
		}
		sum         = vec4(mix(sum.rgb, d.rgb, d.a), max(sum.a, d.a));
	}
	return sum;
}

/*
 *  Caves: water drips from the rock overhead here and there, into little
 *  wet spots on the floor.
 */
vec4 cave_drips(vec2 pos, float zs, float time, vec3 col) {
	vec4  sum  = vec4(0.0);
	ivec2 size = ivec2(tex_size.xy);
	float H    = cave_drip_height();
	vec2  wp   = pos + env2.zw;
	vec2  c0   = floor((wp + H * 0.5) / CAVE_DRIP_CELL);
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			vec2  site;
			float period;
			float seed;
			if (!cave_drip(c0 + vec2(dx, dy), site, period, seed)) {
				continue;
			}
			site -= env2.zw;    // (Texture coords.)
			ivec2 st   = ivec2(floor(site));
			if (any(lessThan(st, ivec2(0))) || any(greaterThanEqual(st, size))) {
				continue;
			}
			vec4 gs = texelFetch(u_gbuf, st, 0);
			if ((flags_of(gs) & GROUND) == 0 || above_terrain(gs, st) > 2.0) {
				continue;    // Only onto the floor.
			}
			float k      = cave_drip_beat(period, seed);
			// It catches the light round about (the floor below, lit).
			vec3  shine  = lit_at(ivec2(floor(site))) * 2.2 + vec3(0.004);
			vec4  d      = drop_at(pos, zs, vec3(site, H), k, shine);
			sum          = vec4(mix(sum.rgb, d.rgb, d.a), max(sum.a, d.a));
		}
	}
	return sum;
}

/*
 *  Dust motes hanging in lamplight: specks drifting slowly, lit by the
 *  nearest lamps and candles, unseen outside their light.
 */
vec3 lamp_motes(vec2 pos, float zs, float time) {
	// Only near lights.
	bool near = false;
	for (int i = 0; i < min(light_count(), 6) && !near; i++) {
		vec4 lp = lights[3 * i];
		near    = length(pos - (lp.xy - lp.z)) < 0.25 * lp.w;
	}
	if (!near || weather.x > 0.0) {
		return vec3(0.0);
	}
	vec3  sum = vec3(0.0);
	const float CELL = 7.0;
	vec2  wp  = pos + env2.zw;
	vec2  c0  = floor((wp + 9.0) / CELL);
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			vec2  cell = c0 + vec2(dx, dy);
			float seed = hash12(cell + 13.3);
			if (seed > 0.07) {
				continue;
			}
			float t  = time * (0.15 + 0.15 * seed);
			vec3  m  = vec3((cell + 0.5) * CELL + vec2(sin(t + seed * 40.0), cos(t * 0.8 + seed * 20.0)) * 3.0,
							3.0 + 14.0 * hash12(cell + 4.4) + 1.5 * sin(t * 1.3 + seed * 9.0));
			vec2  sp = m.xy - m.z - env2.zw;
			float d  = length(pos - sp);
			if (d > 1.2 || m.z < zs - 0.5) {
				continue;
			}
			vec3 M     = vec3(m.xy - env2.zw, m.z);
			vec3 light = vec3(0.0);
			for (int i = 0; i < min(light_count(), 6); i++) {
				vec4  lp = lights[3 * i];
				float dl = length(lp.xyz - M);
				if (dl < lp.w) {
					light += lights[3 * i + 1].rgb * falloff(dl, lp.w);
				}
			}
			float tw = 0.6 + 0.4 * sin(time * (1.0 + seed * 5.0) + seed * 50.0);
			sum += light * (1.0 - smoothstep(0.2, 1.0, d)) * tw * 0.12;
		}
	}
	return sum;
}

/*
 *  The daylight at world point M in the air: in a room the Avatar's in,
 *  from its windows and doorways (gathered near them); in a wood, the sun
 *  where it gets through the trees.
 */
vec3 dust_light(vec3 M, bool indoors, float woods, float day, vec3 L) {
	if (indoors) {
		if (!roof_over(M)) {
			return vec3(0.0);    // (In the room, not out in the street.)
		}
		// Only in the bright patch in front of a window (not doorways, not
		// the whole room: a small room is all near its windows), the
		// brightest one's.
		float e = 0.0;
		for (int i = 0; i < int(extra.z + 0.5); i++) {
			vec4 A = openings[2 * i];
			vec4 B = openings[2 * i + 1];
			if (B.w <= 0.0) {
				continue;    // (A doorway.)
			}
			vec3  to_o   = vec3(A.xy, A.z + B.z * 0.5) - M;
			float dist   = length(to_o);
			float reach  = mix(16.0, 32.0, day);    // (Two to four tiles.)
			float facing = dot(vec3(B.xy, 0.0), -to_o / max(dist, 0.001));
			if (dist > reach || facing < 0.4) {
				continue;
			}
			float k = 1.0 - smoothstep(0.0, reach, dist);
			e       = max(e, smoothstep(0.4, 0.9, facing) * k * k * B.w);    // (Shut: less.)
		}
		vec3 sunlit = sun_color.rgb * vec3(1.0, 0.9, 0.72) * max(L.z, 0.0) * 0.6 + sky.rgb * 0.7;
		if (window_info.x > 0.0) {
			ivec2 t = clamp(ivec2(M.xy - M.z), ivec2(0), ivec2(tex_size.xy) - 1);
			vec3 beam = window_sun(M, L, false) * texelFetch(u_mask, t, 0).a;
			return sunlit * e + beam * 1.15;
		}
		return sunlit * e;
	}
	// (In a shaft of sun between the trees: more of it in the glades.)
	float sunny = L.z > 0.05 ? trace(M, L, 64.0) : 0.0;
	ivec2 t = clamp(ivec2(floor(M.xy - M.z)), ivec2(0), ivec2(tex_size.xy) - 1);
	sunny *= texelFetch(u_mask, t, 0).a;
	return sun_color.rgb * vec3(1.0, 0.92, 0.75) * sunny * smoothstep(0.05, 0.3, L.z) * woods * 0.55;
}

/*
 *  Dust drifting in daylight, as in a sunlit room or a wood: soft glowing
 *  motes carried slowly on one current of air, rising and drifting; the
 *  nearer (higher) ones bigger and softer, the further ones small and
 *  sharp; each shimmering as it turns, now and then catching the light.
 *  They show only in the light (dust_light): unseen in the shade.
 */
vec3 sun_motes(vec2 pos, float zs, float time) {
	float day = daylight();
	if (day < 0.3 || env.x > 0.5 || weather.x > 0.0 || weather.y > 0.0) {
		return vec3(0.0);
	}
	// (Under a thick canopy the game counts the Avatar inside, and finds
	// "doorways" between the trunks: a wood, though, not a room.)
	float woods   = extra.w < 0.01 ? 0.0 : extra.w * smoothstep(0.25, 0.6, cover(pos, MAT_FOREST, 12.0));
	bool  indoors = fx_indoor() && roofs.z > 0.5 && (extra.z > 0.5 || window_info.x > 0.0) && woods < 0.05;
	if (indoors) {
		woods = 0.0;
	} else if (woods < 0.01) {
		return vec3(0.0);
	}
	vec3 L   = normalize(sun_dir.xyz);
	vec3 sum = vec3(0.0);
	// Two layers: near motes (high, big, soft, few) and far ones (low,
	// small, crisp, more of them).
	for (int layer = 0; layer < 2; layer++) {
		float near  = layer == 0 ? 1.0 : 0.0;
		float CELL  = mix(7.0, 11.0, near);
		float z_lo  = mix(2.0, 14.0, near);
		float z_hi  = mix(14.0, 30.0, near);
		// Keep the low layer above the actual floor, even upstairs.
		if (indoors) {
			z_lo += 4.0 * roofs.w;
			z_hi += 4.0 * roofs.w;
		}
		float often = indoors ? mix(0.32, 0.16, near) : mix(0.3, 0.2, near);
		// The air's slow current (world units): up and along, the near ones
		// a little quicker, with the breeze.
		vec2 drift = vec2(0.45, -0.25) * time * mix(1.0, 1.4, near) + wind_travel() * 0.12;
		vec2 wp    = pos + env2.zw + 0.5 * (z_lo + z_hi);    // (Back to the ground, about.)
		vec2 c0    = floor((wp - drift) / CELL);
		for (int dy = -1; dy <= 1; dy++) {
			for (int dx = -1; dx <= 1; dx++) {
				vec2  cell = c0 + vec2(dx, dy);
				float seed = hash12(cell + 71.7 + 19.3 * near);
				if (seed > often) {
					continue;
				}
				float r1 = hash12(cell + 3.1 + near);
				float r2 = hash12(cell + 8.7 + near);
				float r3 = hash12(cell + 5.3 + near);
				// Where it is: its place in the current, wandering a little.
				float w  = time * (0.25 + 0.2 * r3) + seed * 60.0;
				vec3  m  = vec3((cell + vec2(r1, r2)) * CELL + drift + 2.2 * vec2(sin(w), cos(w * 0.77)),
								mix(z_lo, z_hi, r3) + 1.6 * sin(w * 0.6 + 2.0));
				vec2  sp = m.xy - m.z - env2.zw;
				vec2  dd = pos - sp;
				float rad = mix(0.7, 0.9, r1) * mix(1.0, 2.6, near);    // (Nearer: bigger, softer.)
				float d2  = dot(dd, dd) / (rad * rad);
				if (d2 > 9.0 || m.z < zs - 0.5) {
					continue;
				}
				vec3 light = dust_light(vec3(m.xy - env2.zw, m.z), indoors, woods, day, L);
				if (dot(light, vec3(1.0)) < 0.01) {
					continue;
				}
				// A bright core and a soft halo; the near ones mostly halo.
				float halo = 0.2;
				float glow = mix(exp(-d2 * 1.6), 0.0, 0.6 * near) + halo * exp(-d2 * 0.4);
				// Shimmering as it turns, now and then a glint.
				float turn  = 0.55 + 0.45 * sin(time * (0.9 + 1.7 * r2) + seed * 40.0);
				float glint = pow(max(sin(time * (0.35 + 0.3 * r1) + r3 * 30.0), 0.0), 24.0) * 2.0;
				sum += light * glow * (turn + glint) * mix(0.8, 0.4, near) * (indoors ? 0.3 : 1.0);
			}
		}
	}
	return sum;
}

/*
 *  How someone walking through grass pushes a blade aside: for a blade
 *  rooted at texel c and someone's feet A (xyz, radius) moving at B.xy
 *  (units a second), which way and how hard its tip is pushed (xy, up to
 *  7), and how much (z, 0-1).  Out from their feet, and apart along the
 *  way they've just come, the blades springing back up a moment after
 *  they've passed.
 */
vec3 grass_push(vec2 c, vec4 A, vec4 B) {
	vec2  feet  = A.xy - A.z;
	float speed = length(B.xy);
	vec2  back  = speed > 1.0 ? -B.xy / speed : vec2(0.0);
	float len   = min(speed * 0.3, 10.0);    // (The path still parted behind.)
	vec2  rel   = c - feet;
	float t     = len > 0.0 ? clamp(dot(rel, back) / len, 0.0, 1.0) : 0.0;
	vec2  off   = rel - back * (len * t);
	float d     = length(off);
	float r     = A.w + 2.5;
	float s     = (1.0 - smoothstep(0.4 * r, r + 4.0, d)) * (1.0 - t * t);
	return vec3(d > 0.01 ? off / d * (7.0 * s) : vec2(0.0), s);
}

/*
 *  Blades of grass, rising from grassy ground a game pixel wide: standing
 *  up (so up and to the left on the screen, as height goes), in patches
 *  taller and shorter, and swaying in the breeze in rolling waves.  Each
 *  has the light of the ground it grows from, darker at the root and paler
 *  at the tip.  They hide the ground behind them and people's feet, but
 *  not things lying in the grass.
 */
vec3 grass_blades(vec3 col, vec2 pos, vec4 g, float time) {
	int   fl = flags_of(g);
	float zp = above_terrain(g, ivec2(floor(pos)));    // (Over the land there: terrain.h.)
	// (Over the grass, people in it, and the foot of walls, fences and
	// trunks standing in it: not doors.)
	bool upright = (fl & (GROUND | ACTOR | UNLIT | DOOR | BARE)) == 0 && zp < 8.0 && material_of(g) != MAT_WATER;
	if ((fl & UNLIT) != 0 || ((fl & GROUND) == 0 && (fl & ACTOR) == 0 && !upright)) {
		return col;
	}
	ivec2 size = ivec2(tex_size.xy);
	ivec2 t0   = ivec2(floor(pos));
	if ((fl & GROUND) != 0) {
		// (Not over flowers painted in the grass: red, pale or their dark
		// outlines.)
		vec3 here = texelFetch(u_palette, ivec2(int(texelFetch(u_index, t0, 0).r * 255.0 + 0.5), 0), 0).rgb;
		if (here.r > here.g * 1.5 || min(here.r, min(here.g, here.b)) > 0.55 || max(here.r, max(here.g, here.b)) < 0.1) {
			return col;
		}
	}
	vec2  W    = wind();
	vec2  Wd   = normalize(W);
	vec2  wp   = pos + env2.zw;
	// (Where the ground is in the world, as the lighting has it: so the
	// blades lean in step with the paler bands it shows, hills or not.)
	vec2  lp   = pos + g.r * 255.0;
	vec2  wpg  = lp + env2.zw;
	float land = terrain_held(lp);
	float wave = grass_wave(wpg, land, time);
	float gust = smoothstep(0.38, 0.62, fbm(wpg * 0.02 - wind_travel() * 0.06));
	float sway = fx_wind() ? (0.4 + 1.4 * wave) * (0.35 + 0.65 * gust) * (1.0 + 0.8 * winter.x) : 0.6;    // At the tip of a tall blade, texels.
	float tall = smoothstep(0.3, 0.72, fbm(wp * 0.028));       // Patches of long grass.
	// (On the hills, as the land lies: longer in the hollows and on the
	// slopes facing north, shorter on the dry crests.)
	float dry  = land_dryness(lp);
	tall       = clamp(mix(tall, 0.5 - 0.6 * dry, 0.55 * min(abs(dry) * 2.0, 1.0)), 0.0, 1.0);
	// Golden tips: with the sun low, the blades' tips catch its light (not
	// in shade, nor by the moons).
	float gold = fx_detail() && env.x < 0.5
					   ? (1.0 - smoothstep(0.1, 0.45, sun_dir.z)) * smoothstep(0.0, 0.04, sun_dir.z) * smoothstep(0.05, 0.4, day_info.y)
							 * texelFetch(u_occ0, t0, 0).r
					   : 0.0;
	// Those walking through it near here (the nearest two), pushing it aside.
	vec4 pa[2];
	vec4 pb[2];
	int  pn = 0;
	for (int i = 0; i < int(counts.z + 0.5) && pn < 2; i++) {
		vec4 A      = walkers[2 * i];
		vec4 B      = walkers[2 * i + 1];
		int  ground = int(B.z + 0.5);
		vec2 rel    = pos - (A.xy - A.z);
		float reach = A.w + 20.0;    // (Their path behind, and the blades' height.)
		if ((ground == 0 || ground == 3) && dot(rel, rel) < reach * reach) {    // (Not wading, ships or splashes.)
			pa[pn] = A;
			pb[pn] = B;
			pn++;
		}
	}
	for (int k = 6; k >= 1; k--) {    // Nearest the viewer first.
		// (Blades fan out from the middle of their tuft.)
		vec2  c0   = vec2(t0 + ivec2(k)) + env2.zw;
		vec3  tf0  = tuft_at(c0);
		float bend = float(k * k) / 36.0;
		float lean = min(float(k) / 2.5, 1.0) * 0.7;    // (Pushed over: short blades as well as tall.)
		vec3  push = vec3(0.0);
		if (pn > 0) {
			// (Where the blade's root is depends on how far it's pushed:
			// once more from where the first guess puts it.)
			vec2 c = vec2(t0 + ivec2(k)) + 0.5;
			for (int pass = 0; pass < 2; pass++) {
				vec3 p = vec3(0.0);
				for (int j = 0; j < pn; j++) {
					vec3 q = grass_push(c, pa[j], pb[j]);
					p.xy += q.xy;
					p.z = max(p.z, q.z);
				}
				push = p;
				c    = vec2(t0 + ivec2(k)) + 0.5 - push.xy * lean;
			}
		}
		ivec2 r = t0 + ivec2(k) - ivec2(round(Wd * sway * (1.0 - 0.7 * push.z) * bend + push.xy * lean + tf0.yz * float(k) * 0.3));
		if (any(lessThan(r, ivec2(0))) || any(greaterThanEqual(r, size))) {
			continue;
		}
		vec4 gr = texelFetch(u_gbuf, r, 0);
		// (A root hidden behind someone: the grass goes on there, so its
		// blade still shows past them, coloured like the ground it's drawn
		// over (which stays put as they move); but not over them, as it's
		// behind.)
		ivec2 rc_at  = r;
		bool  hidden = false;
		if ((flags_of(gr) & ACTOR) != 0) {
			// (Whether the grass goes on there: as the ground where the blade
			// is drawn is, which doesn't change as they move.)
			if ((fl & ACTOR) != 0) {
				continue;
			}
			gr     = g;
			rc_at  = t0;
			hidden = true;
		}
		if (material_of(gr) != MAT_GRASS || above_terrain(gr, rc_at) > 2.0 || (flags_of(gr) & UNLIT) != 0) {
			continue;
		}
		vec2  rw   = vec2(r) + env2.zw;    // In the world.
		vec3 tf = tuft_at(rw);
		if (hash12(rw) > mix(0.25, 0.95, tf.x)) {
			continue;    // A gap.
		}
		float H = mix(1.6, 6.0, tall) * (0.45 + 0.7 * hash12(rw + 3.7)) * mix(0.3, 1.2, tf.x);
		// (Snow lies over the grass: only the tips of the taller blades show,
		// snow on them.)
		float snowy = weather.w > 0.0 ? snow_on_ground(rw) : 0.0;
		H *= mix(1.0, 0.3, snowy);
		H *= 1.0 - 0.5 * push.z;    // (Trodden down.)
		if (float(k) > H || float(k) <= zp + 0.5) {
			continue;
		}
		vec3 a = texelFetch(u_palette, ivec2(int(texelFetch(u_index, rc_at, 0).r * 255.0 + 0.5), 0), 0).rgb;
		if (!(a.g > a.r * 1.02 && a.g > a.b * 1.15)) {
			continue;    // Only from the green.
		}
		// Ground cover from lighting.frag. Shorter, sparser tufts on
		// eroded soil and scree, fixed at the root as the blade sways.
		if (fx_detail() && env.x < 0.5 && weather.w < 0.7) {
			vec2 uv = (vec2(rc_at) + 0.5 - view_rect.xy) / view_rect.zw;
			float turf = textureLod(u_src, uv, 0.0).a;
			if (float(k) > H * mix(0.25, 1.0, turf) || hash12(rw + 5.3) > turf) {
				continue;
			}
		}
		// The blade's colour is the grass's at its root (from two pixels, so
		// a dark speck in the art doesn't make a black blade; only from green
		// beside it, not a flower's petal); its light is where it's drawn,
		// so shadows fall across blades as they do on the ground beneath
		// (smooth, as someone's shadow moves over the grass).
		vec3  ralb = to_linear(a);
		ivec2 rn   = rc_at + ivec2(1, 0);
		vec3  an   = texelFetch(u_palette, ivec2(int(texelFetch(u_index, rn, 0).r * 255.0 + 0.5), 0), 0).rgb;
		if (!hidden && an.g > an.r * 1.02 && an.g > an.b * 1.15 && (flags_of(texelFetch(u_gbuf, rn, 0)) & ACTOR) == 0) {
			ralb = 0.5 * (ralb + to_linear(an));
		}
		vec3 rc;
		if ((fl & GROUND) == 0) {    // (Over someone's feet, or a wall: the root's light.)
			rc = lit_at(rc_at);
		} else {
			vec3 halb = to_linear(texelFetch(u_palette, ivec2(int(texelFetch(u_index, t0, 0).r * 255.0 + 0.5), 0), 0).rgb);
			// A bright blade rooted beside a dark speck should not flash
			// as it leans across it. Keep the local shadow and meadow tint.
			vec3 here = lit_at(t0);
			rc = ralb * clamp(here / max(halb, vec3(0.03)), vec3(0.0), vec3(4.0));
			if (material_of(g) == MAT_GRASS) {
				rc = mix(here, rc, 0.48);
			}
		}
		float f     = float(k) / H;
		vec3  blade = rc * mix(0.79, 1.19 + 0.13 * tf.x, f) * mix(vec3(1.0), vec3(1.05, 1.07, 0.88), f) * (0.92 + 0.16 * hash12(rw + 9.1));
		blade *= mix(vec3(1.0), vec3(1.5, 1.22, 0.72), gold * f * f);
		return mix(blade, lit_at(rc_at) * mix(0.9, 1.05, f), snowy * 0.8);
	}
	// Between the blades, down among the stems, it's shadier.
	vec4 here = texelFetch(u_gbuf, t0, 0);
	// (Darkest in the gaps between tufts.)
	float gap = 1.0 - tuft_at(pos + env2.zw).x;
	float shade = mix(mix(0.72, 0.9, 1.0 - tall) * mix(1.0, 0.68, gap), 1.0, weather.w > 0.0 ? snow_on_ground(pos + env2.zw) : 0.0);
	return material_of(here) == MAT_GRASS && (fl & GROUND) != 0 ? col * shade : col;
}

/*
 *  Breath in the cold: little white puffs, each left in the air where it
 *  was breathed out, blown forward, rising and spreading out as it fades,
 *  carried a little by the wind.  Returns colour and coverage.
 */
vec4 breath_puffs(vec2 pos, float zs, float time) {
	int count = int(breath_info.x + 0.5);
	if (count == 0) {
		return vec4(0.0);
	}
	vec2  W      = wind();
	vec3  light  = sky.rgb * 0.9 + bounce.rgb * 0.6 + key_light_up() * 0.55;
	float alpha  = 0.0;
	vec3  colour = vec3(0.0);
	const float LIFE = 2.0;    // Seconds a puff shows.
	for (int i = 0; i < count; i++) {
		vec4  A   = breaths[2 * i];
		vec4  B   = breaths[2 * i + 1];
		float age = B.z;
		vec2  rel = pos - (A.xy - A.z);
		if (age > LIFE || abs(rel.x) > 24.0 || abs(rel.y) > 24.0) {
			continue;
		}
		vec3  off = vec3(B.xy * 7.0 * (1.0 - exp(-age * 2.2)) + W * 1.5 * age, 2.6 * age);
		float Z   = A.z + off.z;
		if (Z < zs - 2.0) {
			continue;    // Behind what's there.
		}
		float t    = age / LIFE;
		float r    = 1.3 + 4.0 * sqrt(t);
		vec2  d    = rel - (off.xy - off.z);
		float n    = noise(d * 0.7 + vec2(A.w * 3.1, age * 1.3));
		float dens = exp(-dot(d, d) / (r * r) * 1.6) * (0.65 + 0.7 * n);
		dens *= smoothstep(0.0, 0.1, age) * (1.0 - smoothstep(0.3, 1.0, t)) * B.w * 0.85;
		float a = clamp(dens, 0.0, 0.55);
		// (A touch brighter and cooler than the air, so it shows even
		// against snow, faintly.)
		colour  = colour * (1.0 - a) + (light * 1.1 + vec3(0.02, 0.025, 0.04)) * a;
		alpha   = 1.0 - (1.0 - alpha) * (1.0 - a);
	}
	return vec4(alpha > 0.0 ? colour / alpha : vec3(0.0), alpha);
}

/*
 *  A dragon's mouth smoulders: a deep ember glow in it, breathing; thin
 *  dark smoke curls up from its nostrils; and when it's roused (an attack,
 *  breathing fire) tongues of flame lick out of it.  Returns colour and
 *  coverage (the smoke and the flames); 'add' is the ember light, added.
 */
vec4 dragon_fire(vec2 pos, float zs, float time, out vec3 add) {
	add       = vec3(0.0);
	int count = dragon_count();
	if (count == 0) {
		return vec4(0.0);
	}
	vec2  W      = wind() * (env.x > 0.5 ? 0.15 : 1.0);    // (Still air in caves.)
	vec3  colour = vec3(0.0);
	float alpha  = 0.0;
	for (int i = 0; i < count; i++) {
		vec4 A     = dragons[2 * i];
		vec4 B     = dragons[2 * i + 1];
		vec2 mouth = A.xy - A.z;    // On the screen.
		vec2 rel   = pos - mouth;
		if (abs(rel.x) > 40.0 || abs(rel.y) > 40.0) {
			continue;
		}
		bool  asleep = B.z >= 1.0;
		float seed   = fract(B.z);
		float flare  = A.w;
		float phase  = B.w;
		vec2  snout  = B.xy;    // The way the mouth faces, on the screen.
		// The ember glow in the mouth, breathing, flickering a little.
		float breath = 0.5 + 0.5 * sin(phase);
		float fl     = 0.85 + 0.15 * sin(time * 11.0 + seed * 40.0) + 0.1 * sin(time * 27.0 + seed * 9.0);
		vec2  em     = rel - snout * 1.0;
		float ember  = exp(-dot(em, em) / 5.0) * (asleep ? 0.45 : 0.75 + 0.3 * breath) * fl;
		add += vec3(1.0, 0.35, 0.08) * ember * (0.35 + 0.7 * flare);
		// Flames licking out of it when it's roused: tongues along the
		// snout's way, curling up, bright gold at the root, red at the tips.
		if (flare > 0.0) {
			vec2  along = normalize(snout + vec2(1e-4, 0.0));
			vec2  perp  = vec2(-along.y, along.x);
			vec2  up    = vec2(-0.7071, -0.7071);    // Up the screen (and so up in the world).
			float len   = 4.0 + 6.0 * flare;
			// (The tongues curl upwards as they go out, licking.)
			float out_  = max(dot(rel, along), 0.0);
			vec2  r2    = rel - up * out_ * (0.6 + 0.3 * sin(time * 9.0 + seed * 20.0));
			float u     = dot(r2, along);
			float v     = dot(r2, perp);
			if (u > -2.0 && u < len + 3.0 && abs(v) < 6.0) {
				float k      = clamp(u / len, 0.0, 1.0);
				float width  = mix(1.7, 3.0, k);
				vec2  q      = vec2(v * 0.55, u * 0.4 - time * 8.0);
				float n      = fbm(q + seed * 9.0) + 0.35 * noise(q * 2.5 - time * 4.0);
				// (Broken into separate tongues, each flickering in and out.)
				float split  = 0.5 + 0.5 * sin(v * 2.2 + time * 13.0 + u * 0.8 + seed * 30.0);
				float tongue = (1.0 - smoothstep(0.1, 1.0, abs(v) / width + 0.8 * k)) * smoothstep(0.35, 0.8, n + 0.25 - 0.6 * k)
							   * (0.5 + 0.5 * split);
				tongue *= smoothstep(-2.0, 0.5, u);
				vec3  fc     = mix(vec3(1.0, 0.2, 0.02), vec3(1.0, 0.75, 0.3), smoothstep(0.4, 1.0, n) * (1.0 - k));
				float a      = clamp(tongue * flare * 1.3, 0.0, 1.0);
				colour       = colour * (1.0 - a) + fc * 1.5 * a;
				alpha        = 1.0 - (1.0 - alpha) * (1.0 - a);
			}
		}
		// Smoke from the nostrils: thin dark wisps curling up and away,
		// a few at a time, more when it's roused; slower asleep.
		if (fx_smoke()) {
			for (int j = 0; j < 4; j++) {
				float sj   = hash11(seed * 13.0 + float(j) * 3.3 + float(i) * 0.7);
				float life = 2.4 + 1.2 * sj;
				float age  = mod(time + sj * 17.0, life);
				float t    = age / life;
				float rise = (asleep ? 5.0 : 8.0) * age + 2.0 * age * age;    // World units up.
				float Z    = A.z + rise;
				if (Z < zs - 2.0) {
					continue;    // Behind what's there.
				}
				vec2  off = snout * (1.5 + 2.0 * t) + vec2(sin(age * 2.2 + sj * 20.0), cos(age * 1.7 + sj * 7.0)) * 1.6 * t
							+ W * 1.3 * age;
				vec2  p   = rel - (off - rise);    // (Rising: up and to the left on the screen.)
				float r   = 1.2 + 3.0 * t;
				float n   = noise(p * 0.8 + vec2(sj * 5.0, age * 1.5));
				float dens = exp(-dot(p, p) / (r * r) * 1.5) * (0.6 + 0.7 * n);
				dens *= smoothstep(0.0, 0.1, t) * (1.0 - smoothstep(0.35, 1.0, t)) * (asleep ? 0.6 : 0.85) * (1.0 + 1.2 * flare);
				float a   = clamp(dens, 0.0, 0.6);
				// (Dark: sooty, lit a little by the sky; the ember light
				// warms it near the mouth.)
				vec3  sc  = (sky.rgb + bounce.rgb) * 0.12 + vec3(0.004);
				sc += vec3(0.5, 0.15, 0.03) * (1.0 - t) * (1.0 - t) * 0.25 * (0.5 + flare);
				colour    = colour * (1.0 - a) + sc * a;
				alpha     = 1.0 - (1.0 - alpha) * (1.0 - a);
			}
		}
	}
	return vec4(alpha > 0.0 ? colour / alpha : vec3(0.0), alpha);
}

/*
 *  How far world point P is in the lee of a house the Avatar's in (0-1):
 *  the rain and snow keep a little way off its walls, fading in over a
 *  couple of tiles.  (Outside, they fall right up to the houses.)
 */
float house_lee(vec3 P) {
	if (roofs.z < 0.5) {
		return 0.0;
	}
	float z   = min(P.z, roofs.w * 4.0);    // (At the Avatar's floor: wall tops count.)
	float lee = 0.0;
	for (int i = 0; i < 8; i++) {
		vec2 d = vec2(cos(float(i) * 0.785398), sin(float(i) * 0.785398));
		for (int k = 1; k <= 3; k++) {
			vec3 Q = vec3(P.xy + d * 6.0 * float(k), z);
			if (roof_over(Q) && roof_above(Q) > Q.z + 2.0) {
				lee = max(lee, 1.0 - float(k - 1) / 3.0);
				break;
			}
		}
	}
	return lee;
}

const int VIEW_SHELTER = 11;    // Debug view: how much of the weather's (in fog, the fog's) kept off (green kept off, red not).
const int VIEW_GALE    = 13;    // Debug view: a gale's mist (blue), snow along the ground (green), twirls (red).

/*
 *  While the Avatar's inside (roofs lifted off): how much the weather's
 *  mist (and rain and snow) is kept off the surface at world point P, 0-1.
 *  The rooms are clear, and their walls (the tops, and the faces and
 *  windows into them); everything outside (the walls' outer faces too, and
 *  the trees, whatever they lean over) is in it.  It drifts a little way
 *  in through the doorways.
 */
float indoor_shelter(vec3 P, vec4 g) {
	if (material_of(g) == MAT_FOREST) {
		return 0.0;
	}
	int   face = flags_of(g) & FACE_MASK;
	vec2  into = face == FACE_EAST ? vec2(1.0, 0.0) : face == FACE_SOUTH ? vec2(0.0, 1.0) : vec2(0.0);
	// (A face is on its tile's edge: what it's part of is just behind it.)
	vec2  at   = P.xy - into * 2.0;
	int   kind = room_kind(at);
	if (kind == 0 && face == FACE_TOP && (flags_of(g) & GROUND) == 0) {
		// (A top's edge pixels can reach just past its tile.)
		for (int k = 0; k < 2 && kind == 0; k++) {
			at   = P.xy + (k == 0 ? 0.75 : -0.75);
			kind = room_kind(at);
		}
	}
	float roof = roof_above(vec3(at, roofs.w * 4.0));
	float s    = 0.0;
	if (kind == 2) {    // (Not up where the roof was: that's outside.)
		s = P.z < roof + 2.0 ? 1.0 : 0.0;
	} else if (kind == 1) {
		if (face == FACE_TOP && P.z > roof - 6.0) {    // (The top, up where the roof was.)
			s = 1.0;
		} else {
			// Its faces, sills and ledges: only its east and south sides
			// are seen, the room side if there's a room to the east or
			// south of it, else the outside.
			vec2 base = floor((at + env2.zw) / 8.0) + 0.5;
			for (int k = 0; k < 3 && s == 0.0; k++) {
				vec2 d = k == 0 ? vec2(1.0, 0.0) : k == 1 ? vec2(0.0, 1.0) : vec2(1.0);
				s      = room_kind((base + d) * 8.0 - env2.zw) == 2 ? 1.0 : 0.0;
			}
		}
	}
	if (s <= 0.0) {
		return 0.0;
	}
	if (kind == 2) {
		// It drifts a little way into a room where it's open to the outside
		// (a doorway, a window): by how far the nearest tile outside is, up
		// to two tiles off, unless there's a wall between.
		vec2  w = at + env2.zw;    // (World pixels.)
		vec2  c = floor(w / 8.0);
		int   near_[25];
		for (int k = 0; k < 25; k++) {
			near_[k] = room_kind((c + vec2(float(k % 5 - 2), float(k / 5 - 2)) + 0.5) * 8.0 - env2.zw);
		}
		float dist = 16.0;
		for (int k = 0; k < 25; k++) {
			ivec2 o = ivec2(k % 5 - 2, k / 5 - 2);
			if (near_[k] != 0 || o == ivec2(0)) {
				continue;
			}
			// (By way of the tiles between, one of them not a wall.)
			ivec2 sg = sign(o);
			ivec2 a  = max(abs(o), ivec2(1)) == ivec2(1) ? ivec2(sg.x, 0) : o - sg;
			ivec2 b  = max(abs(o), ivec2(1)) == ivec2(1) ? ivec2(0, sg.y) : sg;
			bool  ok = abs(o.x) + abs(o.y) == 1 || near_[(a.y + 2) * 5 + a.x + 2] != 1 || near_[(b.y + 2) * 5 + b.x + 2] != 1;
			if (ok) {
				vec2 lo = (c + vec2(o)) * 8.0;
				dist    = min(dist, length(max(max(lo - w, w - lo - 8.0), 0.0)));
			}
		}
		s *= smoothstep(0.0, 16.0, dist);
	}
	return s;
}

/*
 *  While the Avatar's inside: how far (pixels, up to 32) world pixel w is
 *  from the nearest tile of a house (a room or a wall round one), or, if
 *  raised, from the house as it's seen, its tiles raised to the roof (w then
 *  where the texel's seen at that height).
 */
float house_dist(vec2 w, bool raised) {
	ivec2 size = roof_size();
	ivec2 c    = ivec2(floor((w + (raised ? roofs.w * 4.0 + 18.0 : 0.0)) / 8.0) - roofs.xy);
	float dist = 32.0;
	for (int j = -4; j <= 4; j++) {
		for (int i = -4; i <= 4; i++) {
			ivec2 t = c + ivec2(i, j);
			if (any(lessThan(t, ivec2(0))) || any(greaterThanEqual(t, size))) {
				continue;
			}
			float v = floor(texelFetch(u_roof, t, 0).g * 255.0 + 0.5);
			if (v < 64.0 || v > 254.5) {
				continue;    // (Not a room or a wall: room_kind().)
			}
			vec2 lo = (vec2(t) + roofs.xy) * 8.0 - (raised ? mod(v, 64.0) * 4.0 : 0.0);
			dist    = min(dist, length(max(max(lo - w, w - lo - 8.0), 0.0)));
		}
	}
	return min(dist, 32.0);
}

/*
 *  While the Avatar's inside: how much of the fog's kept off the surface at
 *  world point P, 0-1, given indoor_shelter()'s shelter there.  It doesn't
 *  stop dead at the house's walls: it thins out over a few tiles round the
 *  house (on the screen, too: the ground seen just past the far walls' tops
 *  is well behind them), lying lower near it (so the walls' faces and what
 *  stands by them clear towards their tops), its edge drifting.  (In at a
 *  doorway it's as thin as it is at the walls.)
 */
float fog_shelter(vec3 P, vec4 g, float shelter, float time) {
	const float NEAR  = -6.0;    // From clear here (pixels out from the walls)
	const float FAR   = 26.0;    // to all the fog here.
	vec2        w     = P.xy + env2.zw;    // (World pixels.)
	float       drift = (fbm(w * 0.045 + vec2(time * 0.05, time * 0.02)) - 0.47) * 16.0;
	if (shelter > 0.0) {
		return 1.0 - (1.0 - shelter) * smoothstep(NEAR, FAR, drift);
	}
	float dist = house_dist(w, false);
	float up   = clamp(P.z - roofs.w * 4.0, 0.0, 24.0) * (1.0 - smoothstep(8.0, 32.0, dist));
	dist       = min(dist - 0.5 * up, house_dist(w - P.z, true));
	return 1.0 - smoothstep(NEAR, FAR, dist + drift);
}

// Dust devils cross a patch of open sand over several seconds. The
// projected centre stays in the same world cell as the camera scrolls.
// A narrow base kicks sand into two broken, widening spiral bands.
vec2 dust_devil(vec2 p, float time) {
	vec2 cell = floor(p / 160.0);
	float cycle = time / 27.0 + hash12(cell + 17.0);
	float age = fract(cycle);
	if (age > 0.39) {
		return vec2(0.0);
	}
	float seed = hash12(cell + floor(cycle) * vec2(5.2, 1.7));
	if (seed < 0.52) {
		return vec2(0.0);
	}
	float life = age / 0.39;
	vec2 centre = vec2(80.0, 94.0) + vec2(62.0, 83.0) * (vec2(hash12(cell + seed), hash12(cell - seed)) - 0.5);
	centre += normalize(wind()) * (life - 0.5) * 55.0;
	vec2 r = p - cell * 160.0 - centre;
	float h = 25.0 + 13.0 * seed;
	float y = clamp(-r.y / h, 0.0, 1.0);
	if (r.y < -h || r.y > 4.0 || abs(r.x) > 40.0) {
		return vec2(0.0);
	}
	// Project the rising column up and left, leaning with the wind.
	float x = r.x + 0.45 * h * y - (0.75 + 2.1 * y) * sin(7.5 * y - time * 1.9 + seed * 12.0);
	float width = 2.6 + 8.5 * y;
	float radius = abs(x) / width;
	float twist = 18.0 * y - time * 4.6;
	float curl = x / width - 0.76 * sin(twist);
	float back = x / width + 0.76 * sin(twist);
	float stream = exp(-8.0 * curl * curl) * (0.66 + 0.34 * cos(twist));
	stream += 0.52 * exp(-7.0 * back * back) * (0.66 - 0.34 * cos(twist));
	float plume = (0.68 * exp(-0.92 * radius * radius) + 0.74 * stream) * (1.0 - smoothstep(0.56, 1.0, y));
	float base = exp(-0.02 * r.x * r.x - 0.2 * r.y * r.y);
	float grain = noise(vec2(x * 0.36, r.y + time * 7.0) * 0.85);
	float fade = smoothstep(0.0, 0.2, life) * (1.0 - smoothstep(0.72, 1.0, life));
	float cloud = (plume + 0.65 * base) * (0.35 + grain);
	fade *= 1.0 - smoothstep(0.0, 3.5, r.y);
	// A diffuse shadow at the foot and on the far side of the funnel.
	float shade = 0.38 * base + 0.38 * plume * smoothstep(-0.32, 0.8, x / width);
	return vec2(cloud, shade) * fade;
}

// Thin streamers sweep downwind from the ridge line. Sample the land
// upwind, so veils linger on the lee side while the crest stays sharp.
float blowing_sand(vec2 p, vec2 w) {
	vec2 axis = normalize(wind());
	vec2 q = vec2(dot(w - 6.0 * wind_travel(), axis), dot(w, vec2(-axis.y, axis.x)));
	float gust = noise(q * vec2(0.017, 0.09) + 8.0);
	float force = smoothstep(1.0, 6.0, length(wind()));
	float sweep = smoothstep(0.52, 0.93, gust + force * 0.16);
	if (sweep < 0.01) {
		return 0.0;
	}
	float ridge = terrain_held(p - 9.0 * axis);
	float around = 0.5 * (terrain_held(p - 33.0 * axis) + terrain_held(p + 15.0 * axis));
	float crest = smoothstep(0.18, 1.48, ridge - around);
	float bend = noise(q * vec2(0.039, 0.12) + 11.0);
	float wisps = noise(q * vec2(0.061, 0.37) + gust * 1.7 + 1.3 * bend);
	float sand = 0.75 * smoothstep(0.18, 0.89, wisps) + 0.25 * noise(q * vec2(0.23, 1.2));
	return sweep * (0.1 + 0.9 * crest) * (0.065 + 0.25 * force) * sand;
}

// Seen from the south-east, a low patch of land at the far side of
// the view has more air in front of it than a crown or a ridge. Work
// in game texels, with continuous height, so climbing a lift won't
// change the colour of the whole landscape.
vec3 aerial_perspective(vec3 col, vec2 pos, ivec2 t, float z, float lum) {
	vec2 offset = (pos - view_rect.xy - 0.5 * view_rect.zw) / view_rect.w;
	float height = (z - depth_cue2.x) / view_rect.w;
	float distance_ = -dot(offset, vec2(0.39, 0.90)) - 1.65 * height;
	float far_land = smoothstep(0.0, 0.64, distance_);
	float horizon = abs(depth_cue2.w);
	float side = offset.x * sign(depth_cue2.w);
	float toward = smoothstep(-0.08, 0.72, side - 0.28 * offset.y);
	float glow = horizon * toward * smoothstep(0.02, 0.46, length(offset) - height);
	if (glow > 0.0) {
		// In the shadow of a ridge only the upper air catches the
		// sun. Ignore the moon's shadow map during the handoff.
		float sun = texelFetch(u_occ0, t, 0).r * texelFetch(u_mask, t, 0).a;
		float beam = smoothstep(0.05, 0.62, day_info.y);
		glow *= mix(0.56, 0.36 + 0.64 * sun, beam);
	}
	float amount = far_land * daylight() + glow;
	if (amount <= 0.0) {
		return col;
	}
	// The sky supplies the scattered light. In clear air it cools the
	// distant shadows. Low sunlight comes in from just one direction.
	vec3 cool = sky.rgb * vec3(0.60, 0.73, 0.88);
	vec3 warm = mix(vec3(0.65, 0.238, 0.081), vec3(0.55, 0.284, 0.169), step(0.0, depth_cue2.w));
	float veil = (1.0 - smoothstep(0.02, 0.27, haze.w)) * (1.0 - 0.8 * smoothstep(0.40, 1.12, lum));
	float scattering = min(0.17, 0.20 * depth_cue.y * amount) * veil;
	return mix(col, mix(cool, warm, glow / amount), scattering);
}

void main() {
	vec2  pos  = view_rect.xy + v_uv * view_rect.zw;    // Game texels.
	// (The scene's texel drawn here: a swaying tree's is a part of a texel off.)
	ivec2 t    = clamp(ivec2(floor(swayed(u_index, pos))), ivec2(0), ivec2(tex_size.xy) - 1);
	float time_ = tex_size.z;
	vec2  heat = fx_smoke() ? heat_shimmer(pos, time_) : vec2(0.0);
	vec4  g    = texelFetch(u_gbuf, t, 0);
	if (fx_smoke() && material_of(g) == MAT_LAVA && (flags_of(g) & UNLIT) == 0) {
		vec2 q = (pos + env2.zw) * vec2(0.12, 0.23) + time_ * 1.35;
		heat += vec2(noise(q), noise(q + 7.6)) - 0.5;
	}
	// Only disturb sunlit, distant sand. Leave the party, objects and
	// unlit overlays at their original coordinates.
	vec2 sand_pos = pos + g.r * 255.0;
	float dry_sand = 0.0;
	float hot = 0.0;
	if (fx_detail() && env.x < 0.5 && material_of(g) == MAT_SAND && (flags_of(g) & (GROUND | UNLIT | ACTOR)) == GROUND
		&& above_terrain(g, t) < 3.0 && !sheltered(vec3(sand_pos, g.r * 255.0))) {
		vec2 w = sand_pos + env2.zw;
		dry_sand = desert_cover(sand_pos) * (1.0 - smoothstep(0.02, 0.46, surface_wetness(w)))
				 * (1.0 - smoothstep(0.0, 0.28, weather.w)) * (1.0 - max(weather.y, rain_at(w)));
		hot = dry_sand * daylight() * smoothstep(0.26, 0.78, sun_dir.z) * texelFetch(u_occ0, t, 0).r * texelFetch(u_mask, t, 0).a;
		if (fx_smoke() && hot > 0.01 && v_uv.y < 0.47) {
			vec2 q = (pos + env2.zw) * vec2(0.053, 0.29) + vec2(-0.52, 1.64) * time_;
			float distance_ = 1.0 - smoothstep(0.06, 0.47, v_uv.y);
			vec2 shift = vec2(1.23, 0.47) * (vec2(noise(q), noise(q + 8.3)) - 0.5) * hot * distance_;
			ivec2 src = clamp(ivec2(floor(pos + shift)), ivec2(0), ivec2(tex_size.xy) - 1);
			vec4 neighbour = texelFetch(u_gbuf, src, 0);
			if (material_of(neighbour) == MAT_SAND && (flags_of(neighbour) & (GROUND | ACTOR | UNLIT)) == GROUND) {
				heat += shift;
			}
		}
	}
	vec3  col  = texture(u_src, v_uv + heat / view_rect.zw).rgb;
	if (fx_wind() && dry_sand > 0.01) {
		// Source the sand at ground height but carry it over the
		// projected scene so the wisps don't step at each height change.
		float veil = dry_sand * blowing_sand(sand_pos, pos + env2.zw);
		vec2 swirl = hot > 0.01 ? hot * dust_devil(pos + env2.zw, time_) : vec2(0.0);
		vec3 grains = (sky.rgb + bounce.rgb + key_light_up() * texelFetch(u_mask, t, 0).a) * vec3(0.86, 0.59, 0.31);
		col = mix(col, grains * 0.77, veil);
		col = mix(col, grains, min(0.68, 0.60 * swirl.x)) * (1.0 - swirl.y);
	}
	float time = tex_size.z;
	if ((flags_of(g) & UNLIT) == 0) {
		float z         = g.r * 255.0;
		float zl        = above_terrain(g, t);    // (Over the land: terrain.h.)
		vec3  P         = vec3(pos + z, z);
		float lum       = dot(col, vec3(0.2126, 0.7152, 0.0722));
		vec3  air_light = sky.rgb + bounce.rgb + vec3(0.25 * lum);
		if (fx_grass()) {
			col = grass_blades(col, pos, g, time);
		}
		// Before dust, sparks and weather. Keep the party, interiors
		// and the self-lit lava and ether out of the distance haze.
		int material = material_of(g);
		if (fx_mist() && depth_cue.y > 0.0 && env.x < 0.5 && roofs.z < 0.5 && tex_size.w == 0.0
			&& (flags_of(g) & ACTOR) == 0 && material != MAT_PERSON && material != MAT_LAVA && material != MAT_VOID) {
			col = aerial_perspective(col, pos, t, z, lum);
		}
		if (fx_smoke() && impact_count() > 0) {
			col = scorched(col, pos, g, z, time);
		}
		if (fx_wildlife()) {
			col *= 1.0 - bird_shadow(P, time) * texelFetch(u_occ0, t, 0).r;
			vec4 fly = butterflies(pos, zl, time);
			col      = mix(col, fly.rgb, fly.a);
		}
		if (fx_wind()) {
			vec4 skit = skittering_leaves(pos, zl, time);
			col       = mix(col, skit.rgb, skit.a);
		}
		// What feet kick up on sand and dirt: low to the ground, so in the
		// air below the fog and the weather, which veil it (drawn after
		// them, the dust stood clear on top of a fog).
		vec4 kick = footfalls(pos, z, time);
		col       = mix(col, kick.rgb, kick.a);
		vec4 cloud = dust(pos, z, time);
		col        = mix(col, cloud.rgb, cloud.a);
		// (The weather's mist, rain and snow are outside: while the Avatar's
		// inside, its roof lifted off, not in the rooms (indoor_shelter()).
		// With the roofs on, what shows under one is seen through a doorway,
		// a window or under the eaves, through the air outside, so it's in
		// the weather.)
		int   view    = int(tex_size.w + 0.5);
		float shelter = env.x < 0.5 && roofs.z > 0.5
								&& (haze.w > 0.0 || rain_nearby() || weather.y > 0.0 || winter.x > 0.1 || view == VIEW_SHELTER)
							? indoor_shelter(P, g)
							: 0.0;
		// (The fog, though, thins out round the house.)
		float fog_clear = haze.w > 0.0 && env.x < 0.5 && roofs.z > 0.5 ? fog_shelter(P, g, shelter, time) : shelter;
		// (In a fog, not the haze of rain, much of it lies low along the
		// ground, in layers: ground_mist().  Above, it's thinner.)
		float ground    = env.x < 0.5 && fx_mist() ? smoothstep(0.12 * weather.x, 0.35, haze.w) * (1.0 - fog_clear) : 0.0;
		col             = mix(col, haze.rgb, haze.w * (1.0 - fog_clear) * (1.0 - 0.35 * ground));
		// (And on a gale over the snow, it's blown along the ground.)
		bool  weathery = rain_nearby() || weather.y > 0.0 || (winter.x > 0.1 && weather.w > 0.2);
		float open_air = weathery ? (1.0 - shelter) * (1.0 - house_lee(P)) : 0.0;
		if (rain_nearby() && open_air > 0.0) {
			vec2 world = pos + env2.zw;
			// Mist can drift in through a doorway, falling drops
			// stop at the roof even over furniture near the window.
			float amount = roofs.z > 0.5 && room_kind(P.xy) == 2 && sheltered(P) ? 0.0 : rain_at(world + z);
			// A curtain of fine spray makes the approaching shower visible
			// even where individual drops disappear against the scenery.
			col = mix(col, air_light * vec3(0.64, 0.75, 0.87), 0.21 * amount * open_air);
			float streak = amount > 0.0 ? rain_streaks(world, time, amount) : 0.0;
			if (streak > 0.0) {
				vec3 tint = air_light * vec3(0.9, 0.98, 1.05) + rain_light(pos, z);
				col = mix(col, tint, streak * 0.55 * open_air);
			}
		}
		// Snow: falling, drifting with the wind; on a gale, a blizzard,
		// driven across, the air thick with it, and snow streaming along
		// the ground.
		float blizzard = weather.y * winter.x;
		if (weather.y > 0.0 && open_air > 0.0) {
			float calm = 1.0 - smoothstep(0.25, 0.65, winter.x);
			if (calm > 0.0) {
				vec2 drifted = pos + env2.zw - GALE_DIR * winter.y * 12.0;
				col          = mix(col, air_light * 1.1, snowflakes(drifted, time, weather.y) * 0.85 * open_air * calm);
			}
			if (blizzard > 0.02) {
				float veil = snow_veil(pos + env2.zw, time);
				col        = mix(col, air_light * 1.05, blizzard * (0.12 + 0.28 * veil) * open_air);
				float b    = smoothstep(0.1, 0.45, winter.x);
				col        = mix(col, air_light * 1.2, driven_snow(pos + env2.zw, time, weather.y, winter.x) * 0.8 * open_air * b);
			}
		}
		// The gale over the snow: mist streaming in low from upwind, snow
		// running along the ground, and twirling up in whirls.
		if (winter.x > 0.1 && max(weather.w, weather.y) > 0.2 && open_air > 0.0) {
			vec2  wp    = P.xy + env2.zw;
			float blow  = smoothstep(0.1, 0.6, winter.x) * smoothstep(0.2, 0.6, max(weather.w, weather.y)) * open_air;
			vec3  Pl    = vec3(P.xy, zl);    // (Heights over the land: terrain.h.)
			float mist  = snow_mist(Pl, wp, time);
			float low   = zl < 10.0 ? spindrift(Pl, wp, time) : 0.0;
			float twirl = snow_twirls(Pl, wp, time);
			col         = mix(col, air_light * 1.08, mist * 0.45 * blow);
			col         = mix(col, air_light * 1.35, clamp(low * 0.45 + twirl, 0.0, 0.85) * blow);
			if (view == VIEW_GALE) {
				col = mix(col * 0.4, vec3(twirl, low, mist) * blow, 0.8);
			}
		}
		// Fog drifts in banks and settles low.
		if (haze.w > 0.0 && fog_clear < 1.0) {
			float bank = fbm((P.xy + env2.zw) * 0.012 + vec2(time * 0.02, time * 0.008));
			float fog  = haze.w * (0.45 + 1.1 * bank) * exp(-zl / mix(45.0, 24.0, ground)) * (1.0 - fog_clear);    // (Settling on the land.)
			col        = mix(col, haze.rgb + vec3(0.1 * lum), clamp(fog, 0.0, 0.9));
		}
		if (ground > 0.0) {
			col = ground_mist(col, P, pos, ground, time, z - zl);
		}
		// The ether: faint clouds of deep blue and violet drift through the
		// dark between the stars, and countless faint far stars glimmer.
		if ((flags_of(g) & GROUND) != 0) {
			float ether = extra.x * float(material_of(g) == MAT_VOID) * (1.0 - smoothstep(0.05, 0.2, lum));
			if (ether > 0.0) {
				vec2  wp   = pos + env2.zw;
				float n1   = fbm(wp * 0.006 + vec2(time * 0.004, -time * 0.003));
				float n2   = fbm(wp * 0.013 - vec2(time * 0.006, time * 0.002) + 17.0);
				vec3  neb  = mix(vec3(0.05, 0.08, 0.35), vec3(0.32, 0.05, 0.4), smoothstep(0.35, 0.7, n2));
				vec3  add  = neb * smoothstep(0.38, 0.78, n1) * 0.12;
				float far_ = step(0.985, hash12(floor(wp)));
				add += vec3(0.5, 0.6, 1.0) * far_ * 0.25 * (0.5 + 0.5 * sin(time * 2.0 + hash12(floor(wp) + 3.0) * 30.0)) * smoothstep(0.3, 0.6, n1 + 0.2);
				col += add * ether;
			}
		}
		// A greenish haze hangs low over swamps, drifting; thicker at night.
		float swamp = env.x > 0.5 || !fx_mist() ? 0.0 : smoothstep(0.08, 0.6, cover(pos, MAT_SWAMP, 9.0));
		if (swamp > 0.0) {
			float day  = daylight();
			float wisp = fbm((P.xy + env2.zw) * 0.018 + vec2(time * 0.025, time * 0.01));
			float mist = swamp * (0.06 + 0.12 * smoothstep(0.3, 0.75, wisp)) * mix(1.15, 1.0, day) * exp(-P.z / 40.0);
			vec3  tint = (sky.rgb + bounce.rgb + 0.35 * key_light()) * vec3(0.5, 0.8, 0.34) + vec3(0.04 * lum);
			col        = mix(col, tint, clamp(mist, 0.0, 0.3));
		}
		// Mist hangs among dense trees, drifting, thicker when the sun's low.
		// (Only deep in a forest, not round the trees in a town.)
		float trees = env.x > 0.5 || extra.w < 0.01 || !fx_mist() ? 0.0 : smoothstep(0.3, 0.65, cover(pos, MAT_FOREST, 12.0)) * extra.w;
		if (trees > 0.0) {
			float wisp = fbm((P.xy + env2.zw) * 0.014 + vec2(time * 0.02, -time * 0.012));
			float low  = 1.0 - smoothstep(0.3, 0.8, day_info.z);
			col        = forest_mist(col, P, trees * (0.035 + 0.085 * smoothstep(0.25, 0.75, wisp)) * (1.0 + 1.1 * low), lum, z - zl);
		}
		// The glow of lights in the air.
		// (A tall figure reaching above where the cave's ceiling is reckoned
		// is still in the cave.)
		float zc = (flags_of(g) & ACTOR) != 0 ? min(z, env.w) : z;
		// (Indoors the rain outside doesn't thicken the air.)
		col += light_haze(pos, zc, time) * mix(1.0, min(env.y, 0.25) / max(env.y, 1e-3), shelter);
		if (fx_smoke()) {
			col += embers(pos, zc, time);
		}
		{
			vec3 dragon_add;
			vec4 dfire = dragon_fire(pos, z, time, dragon_add);
			col        = mix(col, dfire.rgb, dfire.a) + dragon_add;
		}
		col += magic_motes(pos, z, time);
		vec4 leaf = falling_leaves(pos, z, material_of(g) == MAT_FOREST, time);
		col       = mix(col, leaf.rgb, leaf.a);
		vec4 puff = smoke(pos, z, time);
		col       = mix(col, puff.rgb, puff.a);
		vec4 breath = breath_puffs(pos, z, time);
		col         = mix(col, breath.rgb, breath.a);
		if (fx_wildlife()) {
			col += fireflies(pos, time);
		}
		if (extra.y > 0.5) {
			vec4 dr = eave_drips(pos, z, time, air_light * 1.5 + key_light() * 0.3 + vec3(0.03));
			col     = mix(col, dr.rgb, dr.a);
		}
		if (env.x > 0.5) {
			// Low mist in caves, lying on the floor and drifting; it shows
			// where the light falls on it.
			// (Lit by what lights the floor there, and the cave's glow.)
			vec2  mq   = (P.xy + env2.zw) * 0.012 + vec2(time * 0.025, -time * 0.016);
			float mist = smoothstep(0.62, 0.88, fbm(mq) + 0.3 * noise(mq * 3.0 - time * 0.06)) * exp(-P.z / 10.0);
			// (Pale and a little blue: lit by the light on the floor, less
			// coloured by it.)
			vec3  ml   = texture(u_src, v_uv).rgb;
			ml         = mix(ml, vec3(dot(ml, vec3(0.2126, 0.7152, 0.0722))) * vec3(0.9, 0.97, 1.1), 0.5);
			// (Only over the cave's floor and what stands on it: not the
			// black rock.)
			bool floor_ = (flags_of(g) & GROUND) != 0 ? material_of(g) != MAT_VOID : z < 20.0;
			if (floor_ && max(ml.r, max(ml.g, ml.b)) > 0.004 && fx_mist()) {
				col = mix(col, ml * 1.7 + vec3(0.008, 0.009, 0.012), mist * 0.6);
			}
			if (fx_wet()) {
				vec4 cd = cave_drips(pos, z, time, col);
				col     = mix(col, cd.rgb, cd.a);
			}
		}
		if (fx_indoor()) {
			col += lamp_motes(pos, z, time);
		}
		if (fx_mist()) {
			col += sun_motes(pos, z, time);
		}
		if (fx_smoke()) {
			vec4 spray = impact_spray(pos, z, time);
			col        = mix(col, spray.rgb, spray.a);
			col += sparks(pos, z, time);
		}
		col += wisp_glow(pos, z, material_of(g) == MAT_FOREST, time);
		// Fountains' jets and spray.
		for (int i = 0; i < int(sky_extra.z + 0.5); i++) {
			vec4 spray = fountain_spray(pos, z, time, fountains[i]);
			col        = mix(col, spray.rgb, spray.a);
		}
		if (view == VIEW_SHELTER) {
			col = mix(col, mix(vec3(0.5, 0.03, 0.02), vec3(0.03, 0.5, 0.06), fog_clear), 0.6);
		}
	}
	// Effects over everything: mostly solid where bright (fire), more
	// see-through where dark (smoke), and adding light of their own.
	vec4 fx = effect_at(pos, 0);
	if (fx.a > 0.0) {
		float bright  = max(fx.r, max(fx.g, fx.b));
		float opacity = fx.a * mix(0.5, 0.85, clamp(bright * 1.5, 0.0, 1.0));
		// (Bright parts add light, like flames and magic.)
		col           = mix(col, fx.rgb, opacity) + fx.rgb * fx.a * 0.9 * smoothstep(0.3, 0.8, bright);
	}
	o_color = vec4(col, 1.0);
}
