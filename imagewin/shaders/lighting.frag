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
 *  lighting.frag - Lights the 8-bit game image in true colour.
 *
 *  Runs once per screen pixel.  Colours come from the palette index, the
 *  surface from the G-buffer planes, and shadows from the blurred occlusion
 *  passes (occlusion.frag, blur.frag), which are at game resolution and are
 *  upsampled here.
 *
 *  In the normal view it writes linear light (above 1 where bright) for
 *  post.frag to finish; the other views write straight to the screen.
 *
 *  Compile with scripts/build_shaders.sh after editing.
 */

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

// Slot 0 is the renderer's own texture (a placeholder of the same size).
layout(set = 2, binding = 1) uniform sampler2D u_index;      // R: palette index.
layout(set = 2, binding = 2) uniform sampler2D u_gbuf;       // Surface plane.
layout(set = 2, binding = 3) uniform sampler2D u_nbuf;       // Normal plane.
layout(set = 2, binding = 4) uniform sampler2D u_palette;    // Row 0: day colours, row 1: live palette.
layout(set = 2, binding = 5) uniform sampler2D u_occ0;       // Sun, contact shadow, lights 0-1.
layout(set = 2, binding = 6) uniform sampler2D u_occ1;       // Lights 2-5.
layout(set = 2, binding = 7) uniform sampler2D u_occ2;       // Lights 6-9.
layout(set = 2, binding = 8) uniform sampler2D u_occ3;       // Lights 10-13.
layout(set = 2, binding = 9) uniform sampler2D u_fx;         // Effects layer: palette index, 1 = none.
layout(set = 2, binding = 10) uniform sampler2D u_mask;      // Water (mask.frag).
layout(set = 2, binding = 11) uniform sampler2D u_glass;     // Glass layer: palette index, 1 = none.
layout(set = 2, binding = 12) uniform sampler2D u_ceil;      // Roofs hidden while inside (surface plane).
layout(set = 2, binding = 13) uniform sampler2D u_roof;      // Roof map (frame.glsl).
layout(set = 2, binding = 14) uniform sampler2D u_prints;    // Footprints in the snow, round the view (world, wrapped).
layout(set = 2, binding = 15) uniform sampler2D u_ao;        // Ambient occlusion over a few tiles (ao.frag), 1 = open.

#define HAS_ROOFS 1

#define HAS_CEILING 1
#include "frame.glsl"
#define HAS_NBUF 1    // (u_nbuf, for trace.glsl.)
#include "trace.glsl"




// Lights with shadows (the nearest the Avatar: gamerend.cc sorts them so),
// from the shadow passes: lights 0-1 in u_occ0's B and A, then four a
// texture (lightrender.cc runs the passes).  The rest shine through walls, so
// there are enough for a hall full of torches and candles: with fewer, one
// crossing the room would see them flip as torches dropped out of the set.
const int MAX_SHADOW_LIGHTS = 14;

// Light i's visibility at this texel, from the upsampled passes (occ) or
// straight from texel q; 1 past the budget.
float light_vis(int i, vec4 occ[4]) {
	return i < 2 ? occ[0][2 + i] : i < 6 ? occ[1][i - 2] : i < 10 ? occ[2][i - 6] : i < MAX_SHADOW_LIGHTS ? occ[3][i - 10] : 1.0;
}

float light_vis_at(int i, ivec2 q) {
	return i < 2 ? texelFetch(u_occ0, q, 0)[2 + i]
		   : i < 6 ? texelFetch(u_occ1, q, 0)[i - 2]
		   : i < 10 ? texelFetch(u_occ2, q, 0)[i - 6]
		   : i < MAX_SHADOW_LIGHTS ? texelFetch(u_occ3, q, 0)[i - 10]
								   : 1.0;
}

// Views.  0: lit; 1: original palette; debugging: 2: height, 3: normals,
// 4: light only, 5: sun shadow, 6: contact shadow, 7: glow, 8: light 0,
// 9: material, 10: ambient occlusion, 12: water in caves, 15: Felucca's shadow.
const int VIEW_LIT      = 0;
const int VIEW_ORIGINAL = 1;
const int VIEW_HEIGHT   = 2;
const int VIEW_NORMALS  = 3;
const int VIEW_LIGHT    = 4;
const int VIEW_SHADOW   = 5;
const int VIEW_CONTACT  = 6;
const int VIEW_GLOW     = 7;
const int VIEW_LIGHT0   = 8;    // How much of light 0 (the nearest) reaches each pixel.
const int VIEW_ICE      = 14;   // Walkways (green), frozen puddles on them (blue clear, white frosted).
const int VIEW_MATERIAL = 9;    // Each material its own colour (ground ones darker for being ground).
const int VIEW_AO       = 10;   // Ambient occlusion (ao.frag): 1 open, 0 enclosed.
const int VIEW_CAVE     = 12;   // Caves: pools (blue), the rock's wetness (green), crystals (white).
const int VIEW_MOON2    = 15;   // Felucca's shadow (ao.frag): 1 lit, 0 shadowed.
const int VIEW_GROUNDED = 17;   // How far each surface is above the land (terrain.h): green on it, red over it, blue under it.
const int VIEW_TERRAIN  = 16;   // The lie of the land (terrain.h): bands by height, a contour every lift.

/*
 *  Upsample the occlusion textures at 'pos' (texels), weighting the four
 *  nearest texels by distance and by how close their height is to 'z', so
 *  shadows keep crisp edges where one object stands in front of another.
 *  (The later passes only as far as there are lights in them.  And the
 *  ambient occlusion with them, when it's on, and Felucca's shadow, when it
 *  has one: both in ao.frag's texture.)
 */
void upsample(vec2 pos, float z, out vec4 occ[4], out float ao, out float moon2) {
	ivec2 size = ivec2(tex_size.xy);
	vec2  p    = pos - 0.5;
	ivec2 i0   = ivec2(floor(p));
	vec2  f    = p - vec2(i0);
	for (int k = 0; k < 4; k++) {
		occ[k] = vec4(0.0);
	}
	ao         = 0.0;
	moon2      = 0.0;
	bool  want_ao    = fx2.w > 0.0;
	bool  want_moon2 = moon2_color.w > 0.0;
	int   passes     = light_count() > 10 ? 4 : light_count() > 6 ? 3 : 2;
	float wsum = 0.0;
	for (int j = 0; j < 4; j++) {
		ivec2 o  = ivec2(j & 1, j >> 1);
		ivec2 q  = clamp(i0 + o, ivec2(0), size - 1);
		float wb = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
		float zq = texelFetch(u_gbuf, q, 0).r * 255.0;
		float w  = wb * exp(-0.5 * abs(zq - z)) + 1e-4;
		occ[0] += texelFetch(u_occ0, q, 0) * w;
		occ[1] += texelFetch(u_occ1, q, 0) * w;
		if (passes > 2) {
			occ[2] += texelFetch(u_occ2, q, 0) * w;
		}
		if (passes > 3) {
			occ[3] += texelFetch(u_occ3, q, 0) * w;
		}
		if (want_ao || want_moon2) {
			vec2 a = texelFetch(u_ao, q, 0).rg;
			ao += a.r * w;
			moon2 += a.g * w;
		}
		wsum += w;
	}
	for (int k = 0; k < 4; k++) {
		occ[k] /= wsum;
	}
	ao    = want_ao ? ao / wsum : 1.0;
	moon2 = want_moon2 ? moon2 / wsum : 1.0;
}

// How much a surface facing N receives from direction L.  Foliage and people
// wrap the light a little, as soft rounded things do.
float diffuse(vec3 N, vec3 L, float wrap) {
	return max((dot(N, L) + wrap) / (1.0 + wrap), 0.0);
}

// Rain bursting on a hard roof at world point P, 0-1: a quick spray of
// droplets thrown out and up, instead of ripples.
float rain_spray(vec3 P, float t, float amount) {
	vec2  cell = floor(P.xy / 6.0);
	float seed = hash12(cell + 0.37);
	if (seed > amount * 0.5) {
		return 0.0;
	}
	float phase = fract(t / 0.45 + seed * 5.0);
	if (phase > 0.4) {
		return 0.0;
	}
	float burst  = phase / 0.4;
	vec2  centre = (cell + vec2(hash12(cell + 1.9), hash12(cell + 4.3))) * 6.0;
	float sum    = 0.0;
	for (int k = 0; k < 3; k++) {
		float a       = seed * 6.283 + float(k) * 2.094;
		vec2  droplet = centre + vec2(cos(a), sin(a)) * burst * 2.2 - vec2(1.0) * burst * (1.0 - burst) * 2.5;
		sum += 1.0 - smoothstep(0.15, 0.55, length(P.xy - droplet));
	}
	return min(sum, 1.0) * (1.0 - burst);
}

// Finish a debug view's colour for the screen.
vec4 show(vec3 c) {
	return vec4(c, 1.0);
}

/*
 *  How high the surface at texel t stands among its neighbours, judging by
 *  its brightness (the joints between stones are dark, their tops light).
 */
float stone_height(ivec2 t) {
	ivec2 size = ivec2(tex_size.xy);
	float c    = dot(texelFetch(u_palette, ivec2(int(texelFetch(u_index, clamp(t, ivec2(0), size - 1), 0).r * 255.0 + 0.5), 0), 0).rgb, vec3(0.299, 0.587, 0.114));
	float avg  = 0.0;
	for (int k = 0; k < 4; k++) {
		ivec2 o = ivec2(k == 0 ? 2 : k == 1 ? -2 : 0, k == 2 ? 2 : k == 3 ? -2 : 0);
		avg += dot(texelFetch(u_palette, ivec2(int(texelFetch(u_index, clamp(t + o, ivec2(0), size - 1), 0).r * 255.0 + 0.5), 0), 0).rgb, vec3(0.299, 0.587, 0.114));
	}
	return c - avg * 0.25;
}

// How bright the art is at texel t (its "height", for relief).
float art_lum(ivec2 t) {
	ivec2 size = ivec2(tex_size.xy);
	return dot(texelFetch(u_palette, ivec2(int(texelFetch(u_index, clamp(t, ivec2(0), size - 1), 0).r * 255.0 + 0.5), 0), 0).rgb,
			   vec3(0.299, 0.587, 0.114));
}

/*
 *  Shadows of branches and leaves overhead (trees above, out of the
 *  picture) on the roads, in patches here and there: clumps of leaves
 *  with pinholes of light in them and the odd bough across, stirring in
 *  the wind.  Cast along the sun's way from a plane high up.  Pw: the
 *  world point; 'soft': softer (on snow); 'blur': blurred out by cloud
 *  coming over the sun, 0-1 (the light from more of the sky: the fine
 *  detail goes first, then the clumps' edges and the boughs spread).
 *  Returns how much of the sun they keep off, 0-1.
 */
float canopy_shade(vec3 Pw, vec3 L, float time, float soft, float blur) {
	vec2  q      = Pw.xy + L.xy * ((110.0 - Pw.z) / max(L.z, 0.25));
	float patch_ = smoothstep(0.45 - 0.05 * blur, 0.5 + 0.05 * blur, fbm(q * 0.0045 + 3.1));
	if (patch_ <= 0.0) {
		return 0.0;
	}
	// (Swaying: the leaves more than the boughs.)
	vec2  W     = wind();
	vec2  sway  = W * (0.5 * sin(time * 0.8 + q.x * 0.01) + 0.3 * sin(time * 2.1 + q.y * 0.013));
	vec2  qb    = q + sway * 0.6;
	vec2  ql    = q + sway * 1.4;
	// Leaves: clumps, ragged at the edges, with small gaps of light.
	float fine  = 1.0 - smoothstep(0.0, 0.6, blur);
	vec2  wq    = ql * 0.03 + vec2(noise(ql * 0.012), noise(ql * 0.012 + 5.2)) * 1.4;
	float rag   = 0.22 * noise(ql * 0.16) + 0.12 * noise(ql * 0.4 + 3.0);    // (Ragged with leaves.)
	float edge_ = fbm(wq) + mix(0.17, rag, fine);                             // (Blurred: their average.)
	// (Softer on snow, without the pinholes: soft shade, not a grey speckle.)
	float w     = 0.035 + 0.05 * soft + 0.14 * blur;
	float clump = smoothstep(0.565 - w, 0.565 + w, edge_);
	float gaps  = smoothstep(0.71, 0.79, noise(ql * 0.17 + 9.0)) * smoothstep(0.61, 0.68, edge_) * (1.0 - soft) * fine;
	float leaves = clump * (1.0 - gaps);
	// Boughs: winding lines, thicker where they meet the clumps (blurred,
	// broader and fainter).
	vec2  bq    = qb * 0.012 + vec2(noise(qb * 0.008 + 2.0), noise(qb * 0.008 + 7.7)) * 1.2;
	float ridge = 1.0 - abs(noise(bq) * 2.0 - 1.0);
	float bough = smoothstep(0.93 - 0.05 * clump - 0.2 * blur, 0.97, ridge) * smoothstep(0.2, 0.5, noise(qb * 0.006 + 4.0))
				  * (1.0 - 0.5 * blur);
	return clamp(max(leaves, bough), 0.0, 1.0) * patch_;
}

// How deep the footprints in the snow are at world pixel w, 0-1.
float print_at(vec2 w) {
	ivec2 t = ivec2(mod(floor(w), float(textureSize(u_prints, 0).x)));
	return texelFetch(u_prints, t, 0).r;
}

/*
 *  Is world point P (on a floor) under a roof hidden while the Avatar's
 *  inside?  Looks straight up for the roof's underside.
 */
bool under_roof(vec3 P) {
	return roof_above(P) > P.z + 2.0 && roof_over(P);
}

/*
 *  Does world point P rest on something solid on its tile, by the roof
 *  map's solid lifts (the top of a pillar, of a wall)?
 */
bool on_solid(vec3 P) {
	vec2  t    = floor((P.xy + env2.zw) / 8.0) - roofs.xy;
	ivec2 size = roof_size();
	if (any(lessThan(t, vec2(0.0))) || t.x >= float(size.x) || t.y >= float(size.y)) {
		return false;
	}
	vec4 v    = texelFetch(u_roof, ivec2(t), 0) * 255.0;
	int  lift = int(floor(P.z / 4.0 - 0.5));    // (The lift just under P.)
	int  bits = int(v.b + 0.5) | (int(v.a + 0.5) << 8);
	return lift >= 0 && lift < 16 && ((bits >> lift) & 1) != 0;
}

/*
 *  Caves: water seeping down the rock.  How wet a wall facing 'face' is at
 *  world point Pw, 0-1: in streaks running down it, wetter in places.  In
 *  'film', how the thin film of water running down it slopes (across the
 *  wall, and up it): ripples flowing down, so the light it catches runs
 *  down the rock.
 */
float seep(vec3 Pw, int face, float time, out vec2 film) {
	float across = face == FACE_EAST ? Pw.y : Pw.x;
	float u      = across + 2.5 * noise(vec2(across * 0.04, Pw.z * 0.06) + 5.0);    // (Wavering as they run down.)
	float streak = smoothstep(0.42, 0.72, noise(vec2(u * 0.3, Pw.z * 0.035 + 3.0)));
	float patch_ = smoothstep(0.3, 0.7, noise(vec2(across, Pw.z) * 0.025 + 9.0));
	vec2  q      = vec2(u * 0.6, Pw.z * 0.25 + time * (0.6 + 0.8 * streak));
	float n0     = noise(q);
	film         = vec2(noise(q + vec2(0.35, 0.0)) - n0, noise(q + vec2(0.0, 0.35)) - n0) / 0.35 * (0.3 + 0.7 * streak);
	return mix(0.3, 1.0, streak) * mix(0.7, 1.0, patch_);
}

/*
 *  Caves: crystals in the rock walls, one here and there and many along
 *  veins.  Is there one at texel q?  If so, its world point, the way the
 *  rock there faces, its colour (most clear, some veins violet or blue)
 *  and a random number for it.
 */
bool crystal_at(ivec2 q, out vec3 Pq, out vec3 Nq, out vec3 tint, out vec2 seed) {
	vec4 gq = texelFetch(u_gbuf, q, 0);
	int  f  = flags_of(gq);
	if (material_of(gq) != MAT_CAVE || (f & (UNLIT | ACTOR)) != 0 || (f & FACE_MASK) == FACE_TOP) {
		return false;
	}
	Pq = world_at(q, gq);
	if (Pq.z > env.w + 1.0) {    // (The rock above the cave.)
		return false;
	}
	bool  east = (f & FACE_MASK) == FACE_EAST;
	vec3  W    = floor(Pq + vec3(env2.zw, 0.0));    // (Fixed to the world.)
	vec2  wall = east ? W.yz : W.xz;                 // Across and up the wall.
	float vein = 1.0 - abs(noise(wall * vec2(0.03, 0.05) + vec2(0.02 * wall.y, 0.0) + 23.0) * 2.0 - 1.0);
	float rich = smoothstep(0.8, 0.95, vein) * smoothstep(0.35, 0.6, noise(wall * 0.012 + 41.0));
	seed       = wall + (east ? W.x : W.y) * vec2(0.173, 0.619);
	if (hash12(seed) > 0.01 + 0.2 * rich) {
		return false;
	}
	Nq      = normal_of(texelFetch(u_nbuf, q, 0));
	float k = noise(wall * 0.01 + 61.0);
	tint   = k < 0.36 ? vec3(0.8, 0.58, 1.0) : k > 0.66 ? vec3(0.6, 0.86, 1.0) : vec3(1.0);
	return true;
}

/*
 *  The light a crystal at world point Pq, in rock facing Nq, flashes into
 *  the eye from the torches and fires round about (texel q has the light's
 *  shadows).  It has a few facets, each tilted its own way, and flashes
 *  when one mirrors a light.  The flames dance, so the light they give
 *  comes from a point that wanders a little: crystals twinkle, and others
 *  catch it as the light's carried about.
 */
vec3 crystal_glint(ivec2 q, vec3 Pq, vec3 Nq, vec2 seed) {
	float t   = tex_size.z;
	vec3  Nf[3];
	for (int k = 0; k < 3; k++) {
		vec3 r = vec3(hash12(seed + 3.1 + 5.7 * float(k)), hash12(seed + 7.9 + 3.3 * float(k)), hash12(seed + 13.3 + 2.1 * float(k)));
		Nf[k]  = normalize(Nq + 0.8 * (r * 2.0 - 1.0));
	}
	vec3 sum = vec3(0.0);
	for (int i = 0; i < min(light_count(), MAX_SHADOW_LIGHTS); i++) {
		vec4  lp   = lights[3 * i];
		vec4  lc   = lights[3 * i + 1];
		vec3  d    = lp.xyz - Pq;
		float dist = length(d);
		if (dist >= lp.w) {
			continue;
		}
		float ls  = light_seed(lc) * 40.0;
		vec3  wob = (0.5 + light_flicker(lc)) * 3.5 * vec3(sin(t * 5.3 + ls * 1.7), sin(t * 4.1 + ls * 2.9), sin(t * 6.7 + ls * 0.6));
		vec3  H   = normalize(normalize(d + wob) + vec3(0.57735));
		float vis = light_vis_at(i, q);
		float s   = max(max(dot(Nf[0], H), dot(Nf[1], H)), dot(Nf[2], H));
		sum += lc.rgb * falloff(dist, lp.w) * vis * pow(max(s, 0.0), 70.0);
	}
	return sum;
}

/*
 *  Crystals flashing near screen point 'pos' (game texels): each a bright
 *  point with a little star of rays across and down the screen, longer
 *  the brighter it flashes.  Returns the light they add here.
 */
vec3 crystal_sparkles(vec2 pos) {
	ivec2 size = ivec2(tex_size.xy);
	ivec2 c    = ivec2(floor(pos));
	vec2  f    = pos - vec2(c) - 0.5;
	bool  row  = abs(f.y) < 0.3;    // (Rays are thin: only near the
	bool  col  = abs(f.x) < 0.3;    // middle lines of a texel.)
	vec3  sum  = vec3(0.0);
	for (int k = 0; k < 13; k++) {
		int   a = k == 0 ? 0 : (k - 1) / 6 + 1;    // 0 the middle, 1 across, 2 down.
		int   s = k == 0 ? 0 : (k - 1) % 6;
		int   o = s < 3 ? s + 1 : 2 - s;            // -3..3, not 0.
		ivec2 q = c + (a == 1 ? ivec2(o, 0) : a == 2 ? ivec2(0, o) : ivec2(0));
		if ((a == 1 && !row) || (a == 2 && !col) || any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) {
			continue;
		}
		vec3 Pq;
		vec3 Nq;
		vec3 tint;
		vec2 seed;
		if (!crystal_at(q, Pq, Nq, tint, seed)) {
			continue;
		}
		vec3  g   = crystal_glint(q, Pq, Nq, seed);
		float lum = dot(g, vec3(0.2126, 0.7152, 0.0722));
		if (lum < 0.01) {
			continue;
		}
		// (Coloured crystals tint the light they send back.)
		g *= mix(vec3(1.0), tint * 1.3, 0.6);
		vec2  rel    = pos - (vec2(q) + 0.5);
		float len    = 0.45 * clamp(0.6 + 1.6 * sqrt(lum), 0.6, 3.0);
		float core   = exp(-dot(rel, rel) / 0.1) * 3.5;
		float across = exp(-abs(rel.x) / len) * (1.0 - smoothstep(0.08, 0.3, abs(rel.y)));
		float down   = exp(-abs(rel.y) / len) * (1.0 - smoothstep(0.08, 0.3, abs(rel.x)));
		sum += g * (core + 1.2 * max(across, down));
	}
	return sum;
}

/*
 *  Gold (glow kind 11) at texel q: is it one of the parts of the art that
 *  glint (the pale highlights: a coin's face, a bar's edge), and one of
 *  those that catch the light?  Then where it is (Pq) and a seed fixed to
 *  it in the world.
 */
bool gold_glint_at(ivec2 q, out vec3 Pq, out vec2 seed) {
	if (int(texelFetch(u_nbuf, q, 0).a * 255.0 + 0.5) != 11) {
		return false;
	}
	vec4 gq = texelFetch(u_gbuf, q, 0);
	vec3 a  = texelFetch(u_palette, ivec2(int(texelFetch(u_index, q, 0).r * 255.0 + 0.5), 0), 0).rgb;
	if ((flags_of(gq) & UNLIT) != 0 || gold_of(a) < 0.5 || dot(a, vec3(0.2126, 0.7152, 0.0722)) < 0.7) {
		return false;
	}
	Pq   = world_at(q, gq);
	seed = floor(Pq.xy + env2.zw);
	return hash12(seed + 3.7) < 0.5;
}

/*
 *  Glints flashing off gold near screen point 'pos' (game texels): now and
 *  then a bright part of a coin or a bar catches the sun or a lamp, a
 *  white-gold point with a little star of rays across and down the screen
 *  (as the crystals in caves).  Each in its own time; none in the dark.
 */
vec3 gold_sparkles(vec2 pos) {
	ivec2 size = ivec2(tex_size.xy);
	ivec2 c    = ivec2(floor(pos));
	vec2  f    = pos - vec2(c) - 0.5;
	bool  row  = abs(f.y) < 0.3;
	bool  col  = abs(f.x) < 0.3;
	float t    = tex_size.z;
	vec3  sum  = vec3(0.0);
	for (int k = 0; k < 13; k++) {
		int   a = k == 0 ? 0 : (k - 1) / 6 + 1;    // 0 the middle, 1 across, 2 down.
		int   s = k == 0 ? 0 : (k - 1) % 6;
		int   o = s < 3 ? s + 1 : 2 - s;            // -3..3, not 0.
		ivec2 q = c + (a == 1 ? ivec2(o, 0) : a == 2 ? ivec2(0, o) : ivec2(0));
		if ((a == 1 && !row) || (a == 2 && !col) || any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) {
			continue;
		}
		vec3 Pq;
		vec2 seed;
		if (!gold_glint_at(q, Pq, seed)) {
			continue;
		}
		// A short flash every few seconds.
		float h     = hash12(seed + 41.3);
		float flash = pow(0.5 + 0.5 * sin(t * (1.6 + 2.6 * h) + h * 211.0), 48.0);
		if (flash < 0.004) {
			continue;
		}
		// The light falling on it there: the sun (not in a cave) and the
		// lamps round about, each with its shadows.
		vec3 L = vec3(0.0);
		if (env.x < 0.5) {
			L += sun_color.rgb * mix(1.0, texelFetch(u_occ0, q, 0).r, sun_color.w);
		}
		for (int i = 0; i < min(light_count(), MAX_SHADOW_LIGHTS); i++) {
			vec4  lp   = lights[3 * i];
			float dist = length(lp.xyz - Pq);
			if (dist < lp.w) {
				L += lights[3 * i + 1].rgb * falloff(dist, lp.w) * light_vis_at(i, q);
			}
		}
		vec3  g      = L * flash * vec3(1.0, 0.86, 0.6);
		float lum    = dot(g, vec3(0.2126, 0.7152, 0.0722));
		vec2  rel    = pos - (vec2(q) + 0.5);
		float len    = 0.6 * clamp(0.6 + 1.6 * sqrt(lum), 0.6, 3.0);
		float core   = exp(-dot(rel, rel) / 0.1) * 3.5;
		float across = exp(-abs(rel.x) / len) * (1.0 - smoothstep(0.08, 0.3, abs(rel.y)));
		float down   = exp(-abs(rel.y) / len) * (1.0 - smoothstep(0.08, 0.3, abs(rel.x)));
		sum += g * (core + 1.4 * max(across, down));
	}
	return sum;
}

void main() {
	vec2  size   = tex_size.xy;
	vec2  pos    = v_uv * size;
	ivec2 texel  = ivec2(floor(pos));
	int   index  = int(texelFetch(u_index, texel, 0).r * 255.0 + 0.5);
	vec3  albedo = texelFetch(u_palette, ivec2(index, 0), 0).rgb;

	int view = int(tex_size.w + 0.5);
	if (view == VIEW_ORIGINAL) {    // Glass and effects drawn over the world, as they were.
		int e   = int(texelFetch(u_fx, texel, 0).r * 255.0 + 0.5);
		int gl  = int(texelFetch(u_glass, texel, 0).r * 255.0 + 0.5);
		o_color = show(texelFetch(u_palette, ivec2(e != 255 ? e : gl != 255 ? gl : index, 1), 0).rgb);
		return;
	}
	vec4 g     = texelFetch(u_gbuf, texel, 0);
	vec4 nrm   = texelFetch(u_nbuf, texel, 0);
	int  flags = flags_of(g);
	bool unlit = (flags & UNLIT) != 0;
	vec3 N     = normal_of(nrm);
	vec3 glow  = emission(albedo, nrm, unlit, pos);
	if (view == VIEW_HEIGHT) {
		o_color = unlit ? show(vec3(0.3, 0.0, 0.3)) : show(vec3(g.r * 255.0 / 80.0));
		return;
	} else if (view == VIEW_NORMALS) {
		o_color = unlit ? show(vec3(0.3, 0.0, 0.3)) : show(vec3(0.5 + 0.5 * N.x, N.z, 0.5 + 0.5 * N.y));
		return;
	} else if (view == VIEW_GLOW) {
		o_color = show(to_srgb(tonemap(glow)));
		return;
	} else if (view == VIEW_GROUNDED) {
		float a = above_terrain(g, texel);
		o_color = show(abs(a) < 3.0 ? vec3(0.1, 0.8, 0.2) : a > 0.0 ? vec3(min(a / 40.0 + 0.3, 1.0), 0.1, 0.1) : vec3(0.1, 0.2, 1.0));
		return;
	} else if (view == VIEW_TERRAIN) {
		// Level ground grey; the land tinted green to ochre as it rises
		// (white over 8 lifts), with a darker line at every lift.
		float h    = land_under(g, texel);
		float l    = h / 4.0;
		float line = abs(fract(l - 0.5) - 0.5) / max(fwidth(l), 1e-3);
		vec3  grey = vec3(dot(albedo, vec3(0.3, 0.59, 0.11)));
		vec3  tint = mix(vec3(0.25, 0.55, 0.3), vec3(0.8, 0.62, 0.3), clamp(l / 4.0, 0.0, 1.0));
		tint       = mix(tint, vec3(0.95), clamp(l / 4.0 - 1.0, 0.0, 1.0));
		vec3 c     = h > 0.05 ? mix(grey, tint, 0.65) * (line < 1.0 ? 0.55 : 1.0) : grey * 0.75;
		o_color    = show(c);
		return;
	}
	if (unlit) {
		// Effects drawn into the world (weather) shine with their own light.
		o_color = view == VIEW_LIT ? vec4(to_linear(albedo) + glow, 1.0) : show(albedo);
		return;
	}
	// World position.  Light uses the exact sub-pixel position so its falloff
	// is smooth.
	float z = g.r * 255.0;
	vec3  P = vec3(pos.x + z, pos.y + z, z);
	// The land here (terrain.h), and how far above it this surface is: what
	// lies on the ground is told by that, not by its height in the world.
	float land = land_under(g, texel);
	float zl   = z - land;
	vec3  Pw = P + vec3(env2.zw, 0.0);    // In the world: for patterns.
	vec4  occ[4];
	float ao;
	float occ_moon2;
	upsample(pos, z, occ, ao, occ_moon2);
	float contact = occ[0].g;
	if (view == VIEW_SHADOW) {
		o_color = show(vec3(occ[0].r));
		return;
	} else if (view == VIEW_CONTACT) {
		o_color = show(vec3(contact));
		return;
	} else if (view == VIEW_AO) {
		o_color = show(vec3(ao));
		return;
	} else if (view == VIEW_MOON2) {
		o_color = show(vec3(occ_moon2));
		return;
	} else if (view == VIEW_LIGHT0) {
		o_color = show(vec3(occ[0].b, occ[0].b * 0.5, 0.0) + vec3(0.0, 0.0, 0.3) * float(light_count() == 0));
		return;
	}
	int   material = material_of(g);
	if (view == VIEW_MATERIAL) {
		const vec3 mc[13] = vec3[13](vec3(0.6), vec3(0.2, 0.8, 0.2), vec3(0.8, 0.3, 0.2), vec3(1.0, 0.8, 0.6),
				vec3(0.1, 0.3, 1.0), vec3(0.3, 0.4, 0.1), vec3(0.0, 0.5, 0.2), vec3(0.6, 1.0, 0.0),
				vec3(1.0, 0.9, 0.3), vec3(0.2, 0.0, 0.3), vec3(0.9, 0.2, 0.9), vec3(0.2, 0.8, 0.85), vec3(0.85, 0.5, 0.15));
		vec3 c = mc[clamp(material, 0, 12)] * ((flags & GROUND) != 0 ? 0.6 : 1.0);
		o_color = show(c * (0.6 + 0.4 * dot(albedo, vec3(0.33))));
		return;
	}
	if (material == MAT_VOID) {
		// The ether: nothing lights it; its stars shine by themselves.
		// (Only the stars: the dark between them is left to the nebula, so
		// tiles with stars don't show up as squares.)
		float star = smoothstep(0.3, 0.6, max(albedo.r, max(albedo.g, albedo.b)));
		o_color    = vec4(to_linear(albedo) * 0.35 * star + glow, 1.0);
		return;
	}
	float tossed   = 0.0;    // How much the wind's turning leaves over, 0-1.
	float meadow   = -1.0;   // On grass: lush (0) to dry (1).
	if (material == MAT_GRASS && above_terrain(g, texel) < 3.0) {
		// Grassland is lusher in some places and drier in others, so the
		// tiles' repeating pattern doesn't show.  (It also rose and dipped,
		// tilting the light: with the sun low, that laid broad dark bands
		// over the grass.)
		meadow = smoothstep(0.3, 0.72, fbm(Pw.xy * 0.008 + 7.3) * 0.75 + noise(Pw.xy * 0.05) * 0.35);
	}
	vec3 N_still = N;    // (Without the wind's tossing: where snow lies on the leaves.)
	if (material == MAT_FOREST && fx_wind()) {
		// Wind in the trees: gusts roll across the crowns, tossing the
		// leaves so their paler undersides show and they catch the light
		// differently, in bands that move through the trees; and the leaves
		// flutter.
		vec2  W       = wind();
		vec2  Wd      = normalize(W);
		float gust    = smoothstep(0.38, 0.62, fbm(Pw.xy * 0.02 - wind_travel() * 0.06));
		float wave    = sin(tex_size.z * 1.7 - dot(Pw.xy, Wd) * 0.09);    // Rolling over the crowns.
		float flutter = noise(Pw.xy * 0.7 + vec2(tex_size.z * 3.1, -tex_size.z * 2.3)) - 0.5;
		tossed        = (0.5 + 0.5 * wave) * (0.25 + 0.75 * gust);
		N.xy += (Wd * tossed * 0.5 + vec2(-Wd.y, Wd.x) * flutter * 0.6 * (0.3 + 0.7 * gust)) * (1.0 + 0.7 * winter.x);    // (Harder in a gale.)
		N = normalize(N);
	}
	// Relief, from the art: brighter is higher (the tops of stones, tiles,
	// planks), darker lower (the joints), so the light picks out each stone:
	// its edges towards the sun bright, the joints in shade.  Only between
	// texels of the same surface (not across outlines onto what's behind),
	// and not on people, grass or water.
	float relief = 0.0;    // How raised this texel is (for the sheen, below).
	if (fx_detail() && material != MAT_PERSON && material != MAT_GRASS && material != MAT_WATER && material != MAT_SWAMP
		&& material != MAT_VOID && (flags & ACTOR) == 0) {
		// (Over two texels each way, so the art's grain doesn't make it
		// noisy; gentler on paving, whose stones are small.)
		float h0 = art_lum(texel);
		float g[8];
		for (int k = 0; k < 8; k++) {
			int   r  = k < 4 ? 1 : 2;
			int   kk = k & 3;
			ivec2 q  = texel + ivec2(kk == 0 ? r : kk == 1 ? -r : 0, kk == 2 ? r : kk == 3 ? -r : 0);
			vec4  gq = texelFetch(u_gbuf, clamp(q, ivec2(0), ivec2(size) - 1), 0);
			bool  same = abs(gq.r * 255.0 - z) < 2.5 && material_of(gq) == material && (flags_of(gq) & UNLIT) == 0;
			g[k]       = same ? art_lum(q) : h0;
		}
		bool  paving = (flags & GROUND) != 0 && material == MAT_SOLID;
		float k_     = material == MAT_FOREST || rounded_mat(material) ? 1.2 : paving ? 1.4 : 2.4;
		vec2  grad   = vec2(g[0] - g[1] + 0.5 * (g[4] - g[5]), g[2] - g[3] + 0.5 * (g[6] - g[7])) * 0.5;
		grad         = clamp(grad * k_, vec2(-1.0), vec2(1.0));
		int   face = flags & FACE_MASK;
		if (face == FACE_TOP) {
			N.xy -= grad;
			N_still.xy -= grad;
		} else if (face == 1) {    // East face: across it the screen's y goes down the wall.
			N.y -= grad.x;
			N.z += grad.y;
			N_still.y -= grad.x;
			N_still.z += grad.y;
		} else {                   // South face.
			N.x -= grad.x;
			N.z += grad.y;
			N_still.x -= grad.x;
			N_still.z += grad.y;
		}
		N       = normalize(N);
		N_still = normalize(N_still);
		relief = clamp((h0 - 0.25 * (g[0] + g[1] + g[2] + g[3])) * 4.0, -1.0, 1.0);
	}
	float wrap     = (rounded_mat(material) || material == MAT_FOREST || material == MAT_PERSON) ? 0.35 : 0.0;
	float time     = tex_size.z;
	bool  water    = texelFetch(u_mask, texel, 0).r > 0.5;
	float sat_ = max(albedo.r, max(albedo.g, albedo.b)) - min(albedo.r, min(albedo.g, albedo.b));
	bool  low_  = g.r * 255.0 < 3.0 && sky_extra.y > 0.5;    // (Only with the new water.)
	if (((material == MAT_WATER && (water_twinkle(index, albedo) || sat_ < 0.1)) || (material == MAT_SWAMP && water_twinkle(index, albedo)))
		&& !water && low_) {
		// The surf art's twinkles and foam on the beach: the water draws
		// its own surf, so paint them over with the sand around.
		vec3  avg = vec3(0.0);
		float n   = 0.0;
		for (int k = 0; k < 8; k++) {
			for (int r = 1; r <= 3; r += 2) {
				ivec2 q = clamp(texel + ivec2(round(vec2(cos(float(k) * 0.785398), sin(float(k) * 0.785398)) * float(r))),
								ivec2(0), ivec2(size) - 1);
				int  e = int(texelFetch(u_index, q, 0).r * 255.0 + 0.5);
				vec3 c = texelFetch(u_palette, ivec2(e, 0), 0).rgb;
				if (!water_twinkle(e, c) && texelFetch(u_mask, q, 0).r < 0.5 && (flags_of(texelFetch(u_gbuf, q, 0)) & UNLIT) == 0) {
					avg += c;
					n += 1.0;
				}
			}
		}
		if (n > 0.0) {
			albedo = avg / n;
		}
	}
	if (material == MAT_WATER && !water && low_) {
		// Sand or rock in a coastal tile.  Its art is a different shade from
		// the land tiles next to it, which shows as a hard edge; match it to
		// the land nearby, keeping its texture.
		vec3  inland = vec3(0.0);
		vec3  local  = vec3(0.0);
		float ni     = 0.0;
		float nl     = 0.0;
		for (int k = 0; k < 8; k++) {
			vec2  d  = vec2(cos(float(k) * 0.785398), sin(float(k) * 0.785398));
			for (int r = 0; r < 2; r++) {
				ivec2 q  = clamp(texel + ivec2(round(d * (r == 0 ? 3.0 : 9.0))), ivec2(0), ivec2(size) - 1);
				vec4  gq = texelFetch(u_gbuf, q, 0);
				vec3  c  = texelFetch(u_palette, ivec2(int(texelFetch(u_index, q, 0).r * 255.0 + 0.5), 0), 0).rgb;
				if ((flags_of(gq) & UNLIT) != 0 || above_terrain(gq, q) > 3.0) {
					continue;
				}
				if (material_of(gq) == MAT_WATER) {
					if (!is_water(MAT_WATER, c)) {
						local += c;
						nl += 1.0;
					}
				} else {
					inland += c;
					ni += 1.0;
				}
			}
		}
		if (ni > 0.0 && nl > 0.0) {
			vec3 ratio = clamp((inland / ni) / max(local / nl, vec3(0.02)), vec3(0.7), vec3(1.5));
			albedo     = clamp(albedo * ratio, 0.0, 1.0);
		}
	}
	if (material == MAT_WATER && !water && g.r * 255.0 >= 3.0 && sky_extra.y > 0.5 && is_water(material, albedo)) {
		// Water pouring off something (a mill wheel): white water, rushing
		// down (down and to the right on this screen).
		vec2  q    = vec2(Pw.x - Pw.y, Pw.x + Pw.y);
		float rush = noise(vec2(q.x * 0.6, q.y * 0.15 - time * 6.0));
		albedo     = mix(vec3(0.45, 0.62, 0.66), vec3(0.92, 0.96, 0.97), 0.35 + 0.6 * rush);
	}
	if (water) {    // Open water: only the light falling on it is worked
					// out here; water.frag does the rest.
		N       = vec3(0.0, 0.0, 1.0);
		contact = mix(1.0, contact, 0.4);
		ao      = mix(1.0, ao, 0.4);
	}

	// Weather on surfaces.  Rain soaks into their colour before it pools
	// in hollows.  The persistent wetness dries away after the rain;
	// snow settles over it on what faces up.
	vec3  base    = to_linear(albedo);
	base          = mix(base, base * vec3(1.2, 1.28, 1.12) + vec3(0.008), tossed * 0.6);    // Undersides.
	if (meadow >= 0.0) {
		base *= mix(vec3(0.84, 0.92, 0.82), vec3(1.06, 1.02, 0.86), meadow);
	}
	// (The land's own slopes, lit steeper than they are, still hold snow and
	// rain as level ground does: terrain.h.)
	bool  on_land = (flags & GROUND) != 0 && zl < 3.0;
	float up      = on_land ? 1.0 : smoothstep(0.55, 0.95, N.z);
	bool  soft    = rounded_mat(material) || material == MAT_FOREST || material == MAT_PERSON;
	bool  roof    = material == MAT_ROOF;
	bool  ground  = !soft && !roof && up > 0.9;    // Ground, floors, flat tops.
	if (fx_detail() && ground && !water && zl < 3.0 && material == MAT_SOLID && !under_roof(P)) {
		// Paving out in the open, lived on: shades that change slowly over
		// a street, warmer and cooler, so its tiles don't repeat; grime
		// here and there; along the walls (where the sky's half hidden)
		// damp and darker, greening with moss, most in the joints; worn
		// smooth and paler where people walk, out in the open; and leaves
		// and straw blown into drifts against the walls.
		float lum = dot(base, vec3(0.2126, 0.7152, 0.0722));
		base *= mix(0.8, 1.12, smoothstep(0.2, 0.8, fbm(Pw.xy * 0.01)));
		base *= mix(vec3(1.08, 1.0, 0.86), vec3(0.92, 0.98, 1.08), smoothstep(0.25, 0.75, fbm(Pw.xy * 0.03 + 3.7)));
		base *= mix(vec3(1.0), vec3(1.0, 0.9, 0.7), 0.45 * smoothstep(0.5, 0.75, fbm(Pw.xy * 0.02 + 61.0)));    // Earth trodden in.
		base *= 1.0 - 0.2 * smoothstep(0.55, 0.8, fbm(Pw.xy * 0.06 + 17.0));
		float near   = 1.0 - smoothstep(0.6, 0.88, contact);
		float joint  = smoothstep(0.02, -0.12, stone_height(texel));
		float patch_ = smoothstep(0.35, 0.65, fbm(Pw.xy * 0.05 + 11.0));
		float damp_  = near * (0.6 + 0.4 * patch_);
		base *= 1.0 - 0.22 * damp_;
		float moss = clamp(damp_ * (0.45 + 0.55 * joint) * 1.3, 0.0, 1.0);
		base       = mix(base, vec3(lum) * vec3(0.5, 0.72, 0.3), 0.6 * moss);
		float worn = smoothstep(0.88, 1.0, contact) * smoothstep(0.35, 0.65, fbm(Pw.xy * 0.012 + 5.0)) * (1.0 - joint);
		base       = mix(base, mix(vec3(lum), base, 0.7) * 1.08, 0.45 * worn);
		vec2  cell  = floor(Pw.xy * 0.5);    // (Leaves two pixels across.)
		float drift = near * near * smoothstep(0.45, 0.7, fbm(Pw.xy * 0.08 + 51.0));
		if (hash12(cell) < 0.6 * drift && hash12(floor(Pw.xy) + 0.5) > 0.3) {    // (Ragged, not squares.)
			float h = hash12(cell + 7.1);
			vec3  c = h < 0.7 ? mix(vec3(0.42, 0.17, 0.04), vec3(0.66, 0.34, 0.08), hash12(cell + 3.3))    // Dry leaves.
			                  : vec3(0.6, 0.52, 0.26);    // Straw.
			base = to_linear(c) * mix(0.75, 1.05, hash12(cell + 9.9));
		}
	}
	if (fx_detail() && roof) {
		// Roofs weathered: shades that change slowly over a roof, and moss
		// in patches, most on the side away from the sun.
		float lum   = dot(base, vec3(0.2126, 0.7152, 0.0722));
		base *= mix(0.86, 1.08, fbm(Pw.xy * 0.008 + 21.0));
		float north = smoothstep(0.05, -0.45, N.y);
		float moss  = smoothstep(0.45, 0.72, fbm(Pw.xy * 0.03 + 31.0)) * (0.45 + 0.55 * north);
		base        = mix(base, vec3(lum) * vec3(0.55, 0.74, 0.36), 0.55 * moss);
	}
	// (In caves, damp rock: the walls, and the floor in patches.)
	float damp    = soft ? 0.0 : env.z * mix(1.0, 0.5 * smoothstep(0.55, 0.75, noise(Pw.xy * 0.15)), up);
	// A cave's rock walls run with water, in streaks.
	vec2  film    = vec2(0.0);    // (The water's ripples, as it runs down.)
	bool  seeping = env.x > 0.5 && material == MAT_CAVE && (flags & FACE_MASK) != FACE_TOP && fx_wet() && !water;
	if (seeping) {
		damp = seep(Pw, flags & FACE_MASK, time, film);
	}
	// Floors, furniture and walls under a roof stay dry.  Reuse the same
	// exposure for the absorbed colour and the reflective surface film.
	float rain_wet = water || !fx_wet() ? 0.0 : weather.z;
	if (rain_wet > 0.0 && sheltered(P)) {
		rain_wet = 0.0;
	}
	float wet     = water ? 0.0 : max(rain_wet * (soft ? 0.3 : roof ? 0.85 : mix(0.35, 1.0, up)), damp);
	// Leaves and wood can look soaked without acquiring a mirror finish;
	// vertical faces catch less rain, and clothing stays easy to read.
	float soaked  = rain_wet * (material == MAT_PERSON ? 0.3 : soft ? 0.82 : roof ? 0.9 : mix(0.55, 1.0, up));
	float puddle = 0.0;    // Rain standing in hollows.
	if (ground && !water) {
		float retention = smoothstep(0.35, 0.65, noise(Pw.xy * 0.06));
		wet *= mix(0.45, 1.0, retention);
		soaked *= mix(0.78, 1.0, retention);
		if (zl < 3.0 && (material == MAT_SOLID || material == MAT_POLISHED) && fx_wet()) {    // (Sand soaks it up.)
			// (In caves, pools: under the drips, and in hollows.)
			float level = env.x > 0.5 ? cave_pool_level(Pw.xy) : puddle_level(Pw.xy, wet);
			if (env.x > 0.5) {    // (The rock round them is wet too.)
				wet = max(wet, 0.7 * smoothstep(-0.3, 0.0, level));
			}
			puddle      = puddle_water(stone_height(texel), level);    // (water.frag mirrors the world in it.)
			// Shallow water softens the relief without erasing the paving
			// visible underneath it.
			N           = normalize(mix(N, vec3(0.0, 0.0, 1.0), puddle * 0.65));
			// Stones standing in water, or just above it, are soaked dark.
			base *= mix(1.0, 0.72, smoothstep(-0.2, 0.05, level));
		}
	}
	if (material == MAT_SWAMP && !water) {
		// Boggy ground: sodden, darker and a little duller, wetter in patches.
		base = mix(vec3(dot(base, vec3(0.2126, 0.7152, 0.0722))), base, 0.8) * vec3(0.95, 0.95, 0.82);
		wet  = max(wet, 0.45 + 0.35 * smoothstep(0.3, 0.7, noise(Pw.xy * 0.09)));
	}
	if (view == VIEW_CAVE) {
		vec3 Pc;
		vec3 Nc;
		vec3 tc;
		vec2 sc;
		vec3 c = vec3(0.0, wet, puddle) * 0.8 + albedo * 0.2;
		o_color = show(crystal_at(texel, Pc, Nc, tc, sc) ? vec3(1.0) : c);
		return;
	}
	// (Nor indoors, under a roof.)
	// (Where it faces up, still: snow on the leaves stays put as the wind
	// tosses them, not drifting about like mist.)
	float snowy   = (water || material == MAT_PERSON || (flags & BARE) != 0 || (weather.w > 0.0 && sheltered(P))) ? 0.0
					: (on_land ? 1.0 : smoothstep(0.55, 0.95, N_still.z)) * snow_on_ground(Pw.xy);
	if (laden_of(g) && weather.w > 0.0 && !water && (flags & BARE) == 0 && !sheltered(P)) {
		// Pines hold the snow: on every tier of their branches (the lighter
		// boughs in the art), most of the tree white, the dark gaps between
		// the tiers green; on the sides that face up the most.
		// (Over a few texels, so it lies in clumps on each bough, not a
		// speckle.)
		float lum   = 0.4 * art_lum(texel) + 0.15 * (art_lum(texel + ivec2(1, 0)) + art_lum(texel - ivec2(1, 0))
						 + art_lum(texel + ivec2(0, 1)) + art_lum(texel - ivec2(0, 1)));
		lum += 0.08 * (noise(Pw.xy * 0.3 + 4.0) - 0.5);
		float tiers = smoothstep(0.09, 0.16, lum);
		float faces = smoothstep(-0.1, 0.5, N_still.z);
		snowy       = max(snowy, 0.95 * tiers * faces * snow_on_ground(Pw.xy));
	}
	if (snowy > 0.0 && rounded_mat(material) && (flags & GROUND) == 0) {
		// Rocks, bushes: a cap of snow on top, its edge ragged (not the
		// shape of their box).
		float rag = noise(Pw.xy * 0.35 + 6.0) * 0.6 + noise(Pw.xy * 0.9) * 0.4;
		snowy *= smoothstep(0.62 + 0.25 * rag, 0.97, N_still.z);
	}
	if (snowy > 0.0 && dusted_of(g)) {
		// Weeds, stones, bones: only a dusting, in patches; they still show.
		snowy *= mix(0.12, 0.5, smoothstep(0.3, 0.7, noise(Pw.xy * 0.5 + 1.7)));
	}
	// Along the water's edge the snow's wet and thin: a band of dark slush,
	// so the shore shows.
	float slush = 0.0;
	if (snowy > 0.0 && (flags & FACE_MASK) == FACE_TOP && zl < 3.0 && !water) {
		float dw = 99.0;
		for (int k = 0; k < 8; k++) {
			vec2 d = vec2(cos(float(k) * 0.7854), sin(float(k) * 0.7854));
			for (int r = 1; r <= 4; r++) {
				float dist = float(r) * 2.0;
				if (dist >= dw) {
					break;
				}
				ivec2 q = clamp(texel + ivec2(round(d * dist)), ivec2(0), ivec2(size) - 1);
				if (texelFetch(u_mask, q, 0).r > 0.5) {
					dw = dist;
					break;
				}
			}
		}
		slush = 1.0 - smoothstep(2.0, 4.5 + 3.0 * noise(Pw.xy * 0.2 + 2.5), dw);
		snowy *= 1.0 - 0.7 * slush;
		wet = max(wet, 0.9 * slush);
	}
	// Snow banked against walls, buildings and trees: deeper on the ground
	// beside them (a drift, sloping away), and up the foot of the wall or
	// trunk itself, its top uneven.  (Outdoors; not against people.)
	float drift   = 0.0;
	vec2  drift_n = vec2(0.0);    // (The drift's slope, for the normal.)
	if (weather.w > 0.05 && !water && material != MAT_PERSON && (flags & (ACTOR | BARE)) == 0) {
		from_under_roof   = false;
		trace_from_person = false;
		int   face_ = flags & FACE_MASK;
		float deep  = smoothstep(0.05, 0.45, weather.w);    // (The wind piles it there first.)
		if (face_ == FACE_TOP && snowy > 0.0 && zl < 3.0) {
			float reach = mix(5.0, 12.0, noise(Pw.xy * 0.1 + 4.0));    // (Uneven.)
			float best  = 99.0;
			vec2  to    = vec2(0.0);
			for (int k = 0; k < 8; k++) {
				vec2 d = vec2(cos(float(k) * 0.7854), sin(float(k) * 0.7854));
				for (int r = 1; r <= 4; r++) {
					float dist = float(r) * 3.0;
					if (dist >= best) {
						break;
					}
					// (Against things standing up: walls, trunks, posts; not
					// low rocks, which would ring with a square halo.)
					if (solid_at(vec3(P.xy + d * dist, 9.0)) && !hit_person) {
						best = dist;
						to   = d;
						break;
					}
				}
			}
			drift   = (1.0 - smoothstep(reach * 0.35, reach, best)) * deep;
			snowy   = max(snowy, drift);
			drift_n = -to * 0.4 * drift * (1.0 - smoothstep(0.0, reach, best));
		} else if (face_ != FACE_TOP && P.z - land < 10.0 && (walling(material) || material == MAT_FOREST)
				   && !dusted_of(g)) {
			vec3  front = vec3(P.xy + (face_ == 1 ? vec2(3.0, 0.0) : vec2(0.0, 3.0)), 0.0);
			ivec2 ft    = clamp(ivec2(front.xy), ivec2(0), ivec2(size) - 1);
			if (!sheltered(front) && texelFetch(u_mask, ft, 0).r < 0.5) {
				float h    = (1.5 + 4.0 * noise(Pw.xy * 0.18 + 2.0) + 1.2 * noise(Pw.xy * 0.6)) * deep;
				float band = (1.0 - smoothstep(h - 1.0, h + 0.5, P.z - land)) * smoothstep(0.2, 0.6, snow_on_ground(front.xy + env2.zw) + deep * 0.4);
				snowy      = max(snowy, band);
				vec3 bank  = normalize(vec3(face_ == 1 ? 0.6 : 0.0, face_ == 1 ? 0.0 : 0.6, 1.0));
				N          = normalize(mix(N, bank, band));
			}
		}
	}
	// People standing in snow: their feet sunk in it, just a little.
	if (weather.w > 0.05 && (material == MAT_PERSON || (flags & ACTOR) != 0) && zl < 6.0 && !sheltered(P)) {
		// (A pixel or so up the boots; the snow's surface uneven, and
		// patchy, fixed in the world as they walk through it.)
		float h    = (1.2 + 1.4 * noise(Pw.xy * 0.45) + 0.8 * noise(Pw.xy * 1.3 + 5.0)) * smoothstep(0.05, 0.45, weather.w);
		float in_  = (1.0 - smoothstep(h - 0.6, h + 0.4, zl)) * smoothstep(0.2, 0.6, snow_on_ground(Pw.xy));
		float bits = mix(0.45, 1.0, smoothstep(0.3, 0.65, noise(Pw.xy * 0.9 + 3.0)));
		snowy      = 0.8 * in_ * bits;
	}
	// Frozen puddles on the walkways in a frost (frame.glsl ice_at): clear
	// ice over the stones, smooth as glass, dark with the stone under it;
	// the snow blown off it but for a powdering, and white where it's thin,
	// cracked or full of bubbles (that's lit as snow is).  water.frag
	// mirrors the world in the clear ice.  (A drift against a wall still
	// lies over it.)
	float iced  = 0.0;
	float frost = 0.0;
	if (winter.z > 0.0 && ground && !water && zl < 3.0 && walkway(g) && fx_wet() && env.x < 0.5 && !sheltered(P)) {
		iced = ice_at(Pw.xy, stone_height(texel), frost);
		if (iced > 0.0) {
			snowy = mix(snowy, max(frost, drift), iced);
			base  = mix(base, base * vec3(0.6, 0.66, 0.76), iced * (1.0 - frost));
			N     = normalize(mix(N, vec3(0.0, 0.0, 1.0), iced * 0.92));
			wet *= 1.0 - iced;
			soaked *= 1.0 - iced;
			puddle *= 1.0 - iced;
		}
	}
	if (view == VIEW_ICE) {
		vec3 c = walkway(g) ? mix(vec3(0.1, 0.3, 0.1), mix(vec3(0.0, 0.35, 1.0), vec3(1.0), frost), iced) : vec3(0.0);
		o_color = show(c + albedo * 0.25);
		return;
	}
	// The snow on a top's edge (a roof, a wall top, a crate): a lip curling
	// over it here and there, and a line of shade under it, so it reads as
	// snow lying on something.
	float lip_shade = 1.0;
	// (Built things, boxes: not trees and bushes, drawn bigger than their
	// box, whose edge would draw a line through the leaves.)
	if (weather.w > 0.3 && (flags & (ACTOR | BARE)) == 0 && (walling(material) || material == MAT_ROOF)
		&& (flags & FACE_MASK) != FACE_TOP && !water) {
		ivec2 step_ = (flags & FACE_MASK) == 1 ? ivec2(-1, 0) : ivec2(0, -1);    // (Towards the top's edge.)
		for (int k = 1; k <= 2; k++) {
			ivec2 q  = clamp(texel + step_ * k, ivec2(0), ivec2(size) - 1);
			vec4  gq = texelFetch(u_gbuf, q, 0);
			int   fq = flags_of(gq);
			float zq = gq.r * 255.0;
			if ((fq & FACE_MASK) != FACE_TOP) {
				continue;
			}
			vec3 Pq = vec3(vec2(q) + 0.5 + zq, zq);
			int mq = material_of(gq);
			if ((fq & (ACTOR | BARE | UNLIT)) == 0 && (walling(mq) || mq == MAT_ROOF) && zq >= z - 0.5 && zq - z < 4.0
				&& !sheltered(Pq)) {
				float s_ = snow_on_ground(Pq.xy + env2.zw) * smoothstep(0.3, 0.6, weather.w);
				if (k == 1 && noise(Pw.xy * 0.5 + 9.0) > 0.45) {
					snowy = max(snowy, s_);    // (Curling over.)
				} else {
					lip_shade = mix(1.0, k == 1 ? 0.7 : 0.8, s_);
				}
			}
			break;
		}
	}
	// Walls, wood and tree trunks outdoors are damp in the snow, darker,
	// so they stand out against it.
	float damp_ = 1.0;
	if (weather.w > 0.05 && (walling(material) || rounded_mat(material) || material == MAT_FOREST || material == MAT_ROOF)
		&& (flags & (ACTOR | BARE)) == 0 && !water && !sheltered(vec3(P.xy + N.xy * 4.0, P.z))) {
		damp_ = 1.0 - 0.22 * smoothstep(0.05, 0.45, weather.w) * (1.0 - up);
	}
	// A thin coating follows the art's joints and grain. Deep drifts hide
	// that detail; grass gets its own smooth snow surface below.
	float snow_detail = 1.0;
	if (snowy > 0.0 && fx_detail() && material != MAT_GRASS && material != MAT_PERSON) {
		float art = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
		float texture_ = mix(0.84, 1.0, smoothstep(0.08, 0.65, art));
		texture_ *= 1.0 + 0.10 * min(relief, 0.0);
		snow_detail = mix(texture_, 1.0, smoothstep(0.2, 0.85, drift));
	}
	// Wet pores scatter less pale light: deepen the existing pigment,
	// without shifting its hue or brightening already saturated foliage.
	// Neutral stone stays neutral and the original grain remains visible.
	float peak       = max(base.r, max(base.g, base.b));
	vec3  pigment    = base / max(peak, 0.001);
	float absorption = material == MAT_GRASS || sandy(material) ? 0.32 : soft ? 0.24 : 0.3;
	base *= mix(vec3(1.0), pigment, 0.22 * soaked);
	base *= 1.0 - max(0.35 * wet, absorption * soaked);
	// Snow covers the wet material; melting reveals the damp colour below.
	base          = mix(base * damp_, vec3(0.82, 0.85, 0.9) * 0.6, snowy);
	float pressed = 0.0;    // How deep a footprint in the snow is here.
	if (snowy > 0.0 && (material == MAT_GRASS || !fx_detail())) {
		// Over grass the snow has a surface of its own: fine ripples the
		// wind's left, so it isn't flat white.  (Streets, roofs and the
		// like keep the relief of their art, showing through the snow.)
		const float e  = 1.5;
		vec2        sp = Pw.xy * vec2(0.16, 0.24);
		float       h0 = fbm(sp);
		float       hx = fbm(sp + vec2(e * 0.16, 0.0));
		float       hy = fbm(sp + vec2(0.0, e * 0.24));
		vec3        Ns = normalize(vec3(-(hx - h0) / e * 2.2, -(hy - h0) / e * 2.2, 1.0));
		N              = normalize(mix(N, Ns, snowy * up));
	}
	if (drift > 0.0) {    // (Deep by a wall: smooth, sloping away from it.)
		N = normalize(mix(N, vec3(0.0, 0.0, 1.0), 0.6 * drift) + vec3(drift_n, 0.0));
	}
	// Footprints in the snow (from the map of them in the world): each a
	// shallow dip, shaded grey, its sides catching the light or not as
	// they face.
	if (snowy > 0.5 && ground && material != MAT_ROOF && zl < 3.0 && !water && fx_footsteps() && iced < 0.5) {
		pressed = print_at(Pw.xy);
		vec2 dp = vec2(print_at(Pw.xy + vec2(1.0, 0.0)) - print_at(Pw.xy - vec2(1.0, 0.0)),
					   print_at(Pw.xy + vec2(0.0, 1.0)) - print_at(Pw.xy - vec2(0.0, 1.0)));
		if (pressed > 0.0 || dot(dp, dp) > 0.0) {
			N    = normalize(N + vec3(dp * 0.45 * snowy, 0.0));
			base = mix(base, base * 0.88, pressed * snowy);
		}
	}
	wet *= 1.0 - snowy;
	const vec3 V  = vec3(0.57735);    // Towards the viewer.
	vec3  shine      = vec3(0.0);    // Light reflected by wet surfaces and water.
	const float spec_sun   = 60.0;
	float spec_light = env.x > 0.5 ? 90.0 : ground ? 160.0 : 40.0;    // (Flat wet ground: a tighter glare.)

	// Ambient: sky from above, bounced light from below and the sides, both
	// kept out of nooks and corners.
	if (snowy > 0.0) {    // (Snow: deeper in nooks and corners, for depth in all the white.)
		contact = mix(contact, contact * contact, snowy);
	}
	// Ambient occlusion over a wider reach (ao.frag): how enclosed the place
	// is, 0 out in the open, up to fx2.w (the setting) in a corner.  It keeps
	// out the open air's light, and a little of the direct light too, as
	// HD-2D games do: it gives the picture depth.
	// People take the openness of the spot they stand in (the floor at their
	// feet), not that of their own texels: drawn upright, a face is up at head
	// height, where the rays ran down into the ground in front and along any
	// wall beside it, and the blur mixed the wall's enclosure into it.
	if (material == MAT_PERSON && fx2.w > 0.0) {
		ivec2 feet = clamp(ivec2(floor(pos + vec2(z, z + 3.0))), ivec2(0), ivec2(tex_size.xy) - 1);
		ao         = texelFetch(u_ao, feet, 0).r;
	}
	float enclosed = clamp(fx2.w * (1.0 - ao), 0.0, 0.9);
	vec3 light = (sky.rgb * (0.65 + 0.35 * N.z) + bounce.rgb * (1.0 - 0.5 * N.z)) * contact * (1.0 - enclosed);
	// Shade on snow is lit only by the sky: cold and deep (and the sun on it
	// warm, below).
	light *= mix(vec3(1.0), vec3(0.48, 0.58, 0.9), snowy);
	// Under a roof the sky's light only gets in from open ground nearby
	// (through doorways, round the eaves): sampled in the roof map round
	// the point, out the way the surface faces (so the outside of a wall,
	// under the eaves, still sees the sky).
	if (env.x < 0.5 && roofs.z > 0.5) {    // (While inside, roofs hidden.)
		vec2  out_  = P.xy + N.xy * 6.0;
		float open_ = 0.0;
		float seen  = 0.0;
		for (int k = 0; k < 5; k++) {
			vec2 o = k == 0 ? vec2(0.0) : vec2(k == 1 ? 5.0 : k == 2 ? -5.0 : 0.0, k == 3 ? 5.0 : k == 4 ? -5.0 : 0.0);
			vec3  Q = vec3(out_ + o, P.z);
			float r = roof_above(Q);    // (1e4: no roof.)
			// (A roof under the point is what it stands on: from the ground
			// floor the game takes a pillar 4 lifts high for a roof.  That
			// tells nothing of the sky over its top, which went from the
			// open sky's light to a room's as the Avatar stepped up on a
			// dais, where the roof's found from higher up.)
			if (r < 1e3 && r <= P.z + 1.0 && on_solid(Q)) {
				continue;
			}
			seen += 1.0;
			open_ += r < 1e3 && r > P.z + 1.0 ? 0.0 : 1.0;
		}
		// (Indoors keeps the sky's light it had before the sky outside was
		// dimmed for deeper shadows: x1.2.)
		light *= mix(0.48, 1.2, smoothstep(0.0, 1.0, seen > 0.0 ? open_ / seen : 1.0));
	}
	// Direct light is darkened a little near contact too, which grounds
	// objects where they meet the floor.
	float direct_contact = mix(1.0, contact, 0.35) * (1.0 - 0.45 * enclosed);

	// The sun, or by night Trammel (sun_dir); and by night Felucca
	// (moon2_dir), lit the same way, each with its own shadows.
	// (On the streets; under snow, where street and grass look alike, over
	// all the open ground, so it doesn't stop at the street's edge.)
	float on_snow = smoothstep(0.3, 0.8, snowy);
	// As cloud comes over the sun they blur out, then fade away.
	float cover  = winter.w;
	float canopy = 1.0 - smoothstep(0.6, 1.0, cover);
	vec3  sun    = vec3(0.0);    // The sun's (or Trammel's), for the snow's glitter.
	vec3  sheen  = vec3(0.0);
	// Gold (glow kind 11) shines as a metal does: each texel of its art a
	// little facet tilted its own way, so the coins in a pile catch the
	// light each in turn, not all as one flat plate.
	float gold_k = int(nrm.a * 255.0 + 0.5) == 11 && fx_detail() ? gold_of(albedo) : 0.0;
	vec3  Ng     = N;
	vec3  gold_shine = vec3(0.0);    // A broad sheen, gold,
	vec3  gold_hot   = vec3(0.0);    // and the tight highlights, paler.
	if (gold_k > 0.0) {
		vec2 cell = floor(Pw.xy);
		Ng        = normalize(N + vec3(0.5 * (vec2(hash12(cell + 71.3), hash12(cell + 19.9)) * 2.0 - 1.0), 0.0));
	}
	for (int k = 0; k < 2; k++) {
		vec4 Ld = k == 0 ? sun_dir : moon2_dir;
		vec4 Lc = k == 0 ? sun_color : moon2_color;
		if (k == 1 && Lc.r + Lc.g + Lc.b <= 0.0) {
			break;
		}
		vec3  L   = normalize(Ld.xyz);
		float ndl = diffuse(N, L, wrap);
		vec3  s   = Lc.rgb * mix(1.0, k == 0 ? occ[0].r : occ_moon2, Lc.w) * direct_contact;
		if (sky_extra.x > 0.01 && env.x < 0.5) {
			// Clouds' shadows drifting over the land with the wind: broad and
			// soft-edged, cast along the sun's way from clouds high up (so they
			// run on over roofs and walls).  A few on a fair day (sky_extra.x
			// about 0.35), many when it's cloudy (1).
			vec2  drift = vec2(0.95, -0.3) * 9.0 * (time + breath_info.w);    // World pixels.
			vec2  q     = Pw.xy + L.xy * ((260.0 - Pw.z) / max(L.z, 0.25)) - drift;
			vec2  w     = q * 0.0032;
			w += vec2(fbm(w * 0.7 + 3.1), fbm(w * 0.7 + 8.3)) * 0.9;    // (Billowing shapes.)
			float c     = fbm(w) + 0.06 * noise(q * 0.03);              // (Ragged edges.)
			float lo    = mix(0.64, 0.4, sky_extra.x);
			float cloud = smoothstep(lo, lo + 0.1, c) * smoothstep(0.0, 0.2, sky_extra.x);
			s *= 1.0 - mix(0.62, 0.78, sky_extra.x) * cloud;
		}
		if (fx_detail() && env.x < 0.5 && L.z > 0.08 && canopy > 0.0 && ground && (material == MAT_SOLID || on_snow > 0.0)
			&& zl < 3.0 && !water && !under_roof(P)) {
			float reach = material == MAT_SOLID ? 1.0 : on_snow;
			s *= 1.0 - mix(0.62, 0.5, on_snow) * reach * canopy * canopy_shade(Pw, L, time, on_snow, smoothstep(0.0, 0.85, cover));
		}
		// Leave room for relief in sunlit snow before highlight compression.
		light += s * ndl * mix(vec3(1.0), vec3(1.04, 1.01, 0.95) * 0.78, snowy);
		float sun_h = max(dot(N, normalize(L + V)), 0.0);
		shine += s * pow(sun_h, spec_sun);
		// Dry stone, tiles and wood catch the sun too: a soft sheen on their
		// raised parts.
		if ((walling(material) || material == MAT_ROOF || material == MAT_POLISHED) && fx_detail()) {
			sheen += s * pow(sun_h, 10.0) * 0.3 * smoothstep(-0.1, 0.6, relief);
		}
		if (gold_k > 0.0) {
			float gh = max(dot(Ng, normalize(L + V)), 0.0);
			gold_shine += s * 0.5 * pow(gh, 8.0);
			gold_hot += s * pow(gh, 40.0);
		}
		if (k == 0) {
			sun = s;
		}
	}
	// Snow covers the glossy stone or tile beneath it.
	sheen *= 1.0 - snowy;
	// Snow glitters in the sun: here and there a crystal catches it, now
	// and then (a texel, fixed in the world; none in shade).
	vec3 glitter = vec3(0.0);
	if (snowy > 0.4 && pressed < 0.3 && material != MAT_PERSON) {
		vec2  cell = floor(Pw.xy);
		float h    = hash12(cell + 31.7);
		if (h > 0.992) {
			float tw = 0.5 + 0.5 * sin(time * (1.2 + 2.5 * hash12(cell + 7.3)) + h * 300.0);
			float day = smoothstep(0.6, 1.4, day_info.y);    // (Sunlight: not the moons.)
			glitter   = sun * pow(tw, 12.0) * 0.85 * smoothstep(0.4, 0.8, snowy) * day;
		}
	}
	// The snow on the mountains' heights (the white streaks in their art,
	// all the year) glitters too, where the sun's on it.
	float peak_snow = snowy < 0.4 ? peak_snow_of(material, flags, albedo) : 0.0;
	if (peak_snow > 0.0) {
		float day = smoothstep(0.6, 1.4, day_info.y);
		glitter += sun * peak_glint(floor(Pw.xy), time) * peak_snow * day * smoothstep(0.5, 0.85, N.z);
	}

	// Point lights: torches, candles, fires, magic.  (Not on the rock above a
	// cave: that's outside it.)
	int  count   = light_count();
	// (People and their shadows aren't rock: a tall figure reaches above
	// where the cave's ceiling is reckoned, and is still in the cave.)
	bool outside = P.z > env.w + 1.0 && (flags & ACTOR) == 0;
	if (outside) {
		count = 0;
		wet   = 0.0;
	}
	// The water running down a cave's walls catches the lights, its
	// ripples sending the glints sliding down the rock.
	// (A soft sheen over the wet rock, and sharp glints off its ripples.)
	vec3 film_shine = vec3(0.0);
	vec3 Nw         = N;
	vec3 Nr         = N;
	if (seeping) {
		vec3 across = (flags & FACE_MASK) == FACE_EAST ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
		vec3 tilt   = across * film.x + vec3(0.0, 0.0, film.y);
		Nw          = normalize(N + 0.3 * tilt);
		Nr          = normalize(N + 1.1 * tilt);
	}
	// A dragon (glow kind 9; a drake, 10): the light that reaches it, for
	// its scales' glimmer below.
	int  dkind     = int(nrm.a * 255.0 + 0.5);
	bool dragon    = material == MAT_PERSON && (dkind == 9 || dkind == 10);
	vec3 dragon_lit = vec3(0.0);
	for (int i = 0; i < count; i++) {
		vec4  lp   = lights[3 * i];
		vec4  lc   = lights[3 * i + 1];
		vec3  d    = lp.xyz - P;
		float dist = length(d);
		if (dist >= lp.w) {
			continue;
		}
		vec3  Ld  = d / max(dist, 0.001);
		float nd  = diffuse(N, Ld, wrap);
		if (material == MAT_PERSON) {
			// (People are drawn standing, taller than their box, so most
			// of a figure is its box's top: lit by a lamp or torch as an
			// upright, rounded figure facing it instead, the side towards it
			// lit, the far side in shade.)
			vec3 Nf = normalize(vec3(N.xy, 0.0) + vec3(0.0001, 0.0, 0.0));
			nd      = max(nd, 0.1 + 0.9 * max(dot(Nf, normalize(vec3(Ld.xy, 0.0) + vec3(0.0001, 0.0, 0.0))), 0.0));
		}
		float att = falloff(dist, lp.w);
		float ls  = light_seed(lc) * 40.0;
		float fl  = 1.0 - light_flicker(lc) * (0.10 * sin(time * 9.0 + ls * 1.7) + 0.06 * sin(time * 23.0 + ls * 4.1));
		float vis = light_vis(i, occ);
		vec3 lit = lc.rgb * (att * fl * vis * direct_contact);
		light += lit * nd;
		shine += lit * pow(max(dot(N, normalize(Ld + V)), 0.0), spec_light);
		if (dragon) {
			dragon_lit += lit;
		}
		if (gold_k > 0.0) {
			float gh = max(dot(Ng, normalize(Ld + V)), 0.0);
			gold_shine += lit * 0.5 * pow(gh, 8.0);
			gold_hot += lit * pow(gh, 40.0);
		}
		if (seeping) {
			vec3 H = normalize(Ld + V);
			film_shine += lit * (0.2 * pow(max(dot(Nw, H), 0.0), 20.0) + pow(max(dot(Nr, H), 0.0), 160.0));
		}
	}

	// A dragon's scales glimmer: the tips of them (the orange and light
	// red in the art; a drake's, the bright green) catch the light, each in
	// its own time as the beast moves and breathes, a flash now and then;
	// more as it's roused.
	if (dragon) {
		float tip = dkind == 10 ? smoothstep(0.6, 0.85, albedo.g) * (1.0 - smoothstep(0.3, 0.5, albedo.r))
								: smoothstep(0.55, 0.8, albedo.r) * (1.0 - smoothstep(0.35, 0.6, albedo.b)) * step(albedo.g, 0.75 * albedo.r);
		if (tip > 0.0) {
			int   di    = dragon_near(pos);
			float flare = di >= 0 ? dragons[2 * di].w : 0.0;
			// The art's texels, counted from the beast (or else fixed to the
			// world): each scale keeps its own time as it and the view move.
			vec2  cell  = di >= 0 ? floor(pos - (dragons[2 * di].xy - dragons[2 * di].z)) : floor(Pw.xy);
			float h     = hash12(cell * 1.7 + 11.0);
			float tw    = sin(time * (1.5 + 3.0 * h) + h * 60.0);
			// (Not every tip: only some scales lie at an angle to catch it.)
			float flash = pow(max(tw, 0.0), 14.0) * step(0.35, hash12(cell + 5.3));
			vec3  lc    = sun * 0.8 + dragon_lit * 1.2 + (sky.rgb + bounce.rgb) * 0.3;
			glitter += lc * flash * tip * 1.3 * (1.0 + 2.0 * flare);
		}
	}

	// Gold's sheen: the sun's and the lamps' highlights coloured by the
	// metal, and a little of the sky in it, most on the art's bright parts.
	// (The art's gold is bright already: more yellow only clipped, so the
	// facets facing the light go pale, as a metal's highlights do.)
	if (gold_k > 0.0) {
		float lum  = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
		vec3  tint = mix(vec3(1.0, 0.78, 0.36), to_linear(albedo) * 1.4, 0.4);
		vec3  hot  = mix(tint, vec3(1.0, 0.94, 0.8), 0.6);
		glitter += ((gold_shine + sky.rgb * 0.12) * tint + gold_hot * hot * 2.2) * gold_k * (0.25 + 0.75 * smoothstep(0.45, 0.9, lum));
	}

	// Daylight spilling in through doorways (open doors, archways) while
	// the Avatar's inside: the sky and the sunlit ground outside seen
	// through the opening light the floor and the walls facing it, most
	// near the threshold, fanning out into the room.  (Lambert both ends:
	// the opening as a glowing panel.)  Walls in the way stop it.
	if (extra.z > 0.5 && !outside && env.x < 0.5 && fx_indoor()) {
		vec3  Lout   = sky.rgb * 1.3 + key_light_up() * 0.27;    // (As before the sun got stronger.)
		float day    = daylight();
		float win_e  = 0.0;    // Open windows' light, summed (it saturates softly).
		float shut_e = 0.0;    // Shut windows' (closed shutters), as if open,
		float shut_t = 0.0;    // and how much of it gets through them.
		for (int i = 0; i < int(extra.z + 0.5); i++) {
			vec4  A    = openings[2 * i];
			vec4  B    = openings[2 * i + 1];
			vec3  in3  = vec3(B.xy, 0.0);
			bool  win  = B.w > 0.0;
			vec3  O    = vec3(A.xy, A.z + B.z * 0.5);    // The middle of the opening.
			vec3  d    = O - P;
			float dist = length(d);
			float reach = win ? mix(48.0, 160.0, day) : 64.0;    // (Windows: wider by day.)
			if (dist > reach || dot(P.xy - A.xy, B.xy) < -1.0) {
				continue;
			}
			vec3  toO   = d / max(dist, 0.001);
			float cos_s = max(dot(in3, -toO), 0.0);
			float cos_r = diffuse(N, toO, wrap);
			float E;
			if (win) {
				// Windows: a generous, soft glow round them (the light
				// scattered about the room), more than their glass alone
				// would give, fading out over several tiles.
				float k = 1.0 - smoothstep(0.0, reach, dist);
				E       = (0.5 + 0.5 * cos_s) * (0.5 + 0.5 * cos_r) * k * (0.7 + A.w * 0.03);
			} else {
				E = 2.0 * A.w * B.z * cos_s * cos_r / (3.14159 * (dist * dist + 24.0));
			}
			if (E < 0.005) {
				continue;
			}
			// (Walls and people in the way: a coarse look along the way, every
			// 6 units at most (walls are a tile thick), to three points across
			// the opening: it's a wide light, so what stands in it casts a soft
			// shadow.  The points and steps shift a little from texel to texel
			// (fixed to the world), so the three blend smoothly.  Off the
			// screen, by the roof map's solid tiles: a window there lights only
			// its own room.)
			vec3  P1   = P + N * 1.0;
			trace_from = P;
			vec2  lat  = vec2(-B.y, B.x);
			vec2  wcell = floor(P.xy + env2.zw);
			float jit  = fract(52.9829189 * fract(dot(wcell, vec2(0.06711056, 0.00583715)))) - 0.5;
			float jit2 = fract(52.9829189 * fract(dot(wcell + vec2(23.0, 61.0), vec2(0.00583715, 0.06711056))));
			int   n    = int(clamp(dist / 6.0, 2.0, 16.0));
			float vis  = 0.0;
			for (int t = 0; t < 3; t++) {
				vec3  Ot = O + vec3(lat * ((float(t) - 1.0 + jit) * 0.7 * A.w), (float(t) - 1.0) * 0.2 * B.z);
				vec3  O1 = Ot - normalize(Ot - P) * 3.0;
				float v  = 1.0;
				for (int k = 1; k < n; k++) {
					vec3  Q  = mix(P1, O1, (float(k) - jit2 + 0.5) / float(n));
					ivec2 qt = ivec2(floor(Q.xy - Q.z));
					bool  on = all(greaterThanEqual(qt, ivec2(0))) && all(lessThan(qt, ivec2(size)));
					if (on ? solid_in(texelFetch(u_gbuf, qt, 0), Q) : solid_off_view(Q)) {
						v = 0.0;
						break;
					}
				}
				vis += v;
			}
			vis /= 3.0;
			if (win && B.w < 0.999) {
				shut_e += E * vis;
				shut_t += E * vis * B.w;
			} else if (win) {
				win_e += E * vis;
			} else {
				light += Lout * E * vis * 3.5;
			}
		}
		// (Shut windows add their share of what they'd add open, so a room
		// with only shut ones gets just that share of the light.)
		float open_lit = 1.0 - exp(-win_e * 1.6);
		float all_lit  = 1.0 - exp(-(win_e + shut_e) * 1.6);
		light += Lout * 1.3 * (open_lit + (all_lit - open_lit) * shut_t / max(shut_e, 1e-4));
	}

	if (view == VIEW_LIGHT) {
		o_color = show(to_srgb(tonemap(0.5 * light)));
		return;
	}
	if (water) {
		o_color = vec4(light, 1.0);
		return;
	}
	// People never go quite black: a little light on them always (so
	// they read in the darkest cave or night).
	if (material == MAT_PERSON) {
		light = max(light, vec3(0.1, 0.095, 0.09));
	}
	vec3 col = base * light + glow + sheen * mix(vec3(1.0), base * 2.0, 0.5);
	if (snowy > 0.0) {
		// Sunlit snow rolls off below white (it was blown out at noon), so
		// its ripples, prints and glitter show, and the shade can go deep.
		float l_   = dot(col, vec3(0.2126, 0.7152, 0.0722));
		float over = max(l_ - 0.55, 0.0);
		float lc   = min(l_, 0.55) + 0.32 * over / (over + 0.32);
		col        = mix(col, col * (lc / max(l_, 1e-4)), snowy);
		// Keep the shallow texture readable even in the brightest light.
		col *= mix(1.0, snow_detail, snowy);
	}
	if (peak_snow > 0.0) {
		// The snow on the mountains rolls off below white too, as lying
		// snow's does (it was blown out at noon), so its glitter shows.
		float l_   = dot(col, vec3(0.2126, 0.7152, 0.0722));
		float over = max(l_ - 0.55, 0.0);
		float lc   = min(l_, 0.55) + 0.28 * over / (over + 0.28);
		col        = mix(col, col * (lc / max(l_, 1e-4)), peak_snow);
	}
	col = col * lip_shade + glitter;
	// Clear ice is glossy: the sun and the lamps shine off it sharply.
	col += shine * iced * (1.0 - frost) * 0.8;

	// Puddles: dark water over the ground, mirroring the sky and the lamps,
	// rippled by the rain.  Polished floors mirror lights faintly.
	if (puddle == 0.0 && ground && wet > 0.2 && zl < 3.0 && material != MAT_GRASS && fx_wet()) {
		// Wet stones mirror lamps in broken glints, on the stones' tops.
		float tops = smoothstep(0.42, 0.62, dot(albedo, vec3(0.2126, 0.7152, 0.0722)));
		col += mirrored_lights(pos, 0.5, vec2(0.0)) * 0.03 * tops * smoothstep(0.2, 0.8, wet);
	}

	// Rim light: the edges of a figure turned towards a fire or lamp
	// behind or beside them catch its light, picking them out.
	if (material == MAT_PERSON && fx_rim()) {
		vec3 rim = vec3(0.0);
		for (int i = 0; i < min(count, MAX_SHADOW_LIGHTS); i++) {
			vec4  lp   = lights[3 * i];
			vec4  lc   = lights[3 * i + 1];
			vec3  d    = lp.xyz - P;
			float dist = length(d);
			if (dist >= lp.w * 0.6 || dist < 1.0) {
				continue;
			}
			vec2  ls = (lp.xy - lp.z) - pos;    // Towards the light, on the screen.
			if (dot(ls, ls) < 1.0) {
				continue;
			}
			ivec2 q    = clamp(ivec2(floor(pos + normalize(ls) * 1.6)), ivec2(0), ivec2(size) - 1);
			vec4  gq   = texelFetch(u_gbuf, q, 0);
			// (Only the outline facing the light: outside is open, and
			// inside, away from it, is still the figure.)
			ivec2 qb   = clamp(ivec2(floor(pos - normalize(ls) * 2.0)), ivec2(0), ivec2(size) - 1);
			bool  edge = (flags_of(gq) & ACTOR) == 0 && (flags_of(texelFetch(u_gbuf, qb, 0)) & ACTOR) != 0;
			if (!edge) {
				continue;
			}
			// (Whether the light reaches just outside the figure.)
			float vis    = light_vis_at(i, q);
			vis          = max(vis, 0.5);    // (The floor there may be shadowed by the figure itself.)
			float behind = 0.5 - 0.5 * dot(d / dist, V);    // Brightest from behind.
			rim += lc.rgb * falloff(dist, lp.w) * vis * (0.4 + 1.2 * behind);
		}
		col += rim * 0.3;
	}

	// Glass in front (flasks, bottles): see-through.  It takes the light
	// falling on what's behind it.  Clear glass lets most through, tinting
	// it; the coloured contents less; dark outlines and the bright
	// highlights on the glass hardly any.
	int gi = int(texelFetch(u_glass, texel, 0).r * 255.0 + 0.5);
	if (gi != 255) {
		vec3  ga     = texelFetch(u_palette, ivec2(gi, 0), 0).rgb;
		float lum    = dot(ga, vec3(0.2126, 0.7152, 0.0722));
		float chroma = max(ga.r, max(ga.g, ga.b)) - min(ga.r, min(ga.g, ga.b));
		float alpha  = mix(0.35, 0.85, smoothstep(0.12, 0.35, chroma));    // Glass or contents.
		alpha        = max(alpha, 1.0 - smoothstep(0.08, 0.2, lum));        // Outlines.
		alpha        = max(alpha, smoothstep(0.8, 0.95, lum));              // Highlights.
		vec3  lin    = to_linear(ga);
		vec3  behind = col * mix(vec3(1.0), lin / max(lum, 0.05) * 0.7 + 0.3, 0.35 * (1.0 - alpha));
		// The contents: rich colour, a little brighter than paint (light
		// passes through them).
		vec3  glass  = lin * light * mix(1.1, 1.5, smoothstep(0.12, 0.35, chroma));
		col          = mix(behind, glass, alpha);
		// Highlights: glass reflects the room's brightest light.
		float spec   = smoothstep(0.75, 0.95, lum);
		col += spec * (sky.rgb + bounce.rgb + 0.8 * light) * 0.9;
	}
	// Wet sheen: the sky's light and highlights from the sun and lamps
	// (on stony ground, broken up over the stones' tops).
	float stone_tops = ground ? 0.25 + 0.75 * smoothstep(0.42, 0.62, dot(albedo, vec3(0.2126, 0.7152, 0.0722))) : 1.0;
	// (Not on foliage and people: their highlights read as blobs.)
	// Keep the directional glints, but avoid a milky sky veil undoing the
	// richer wet colour.  Standing water has its own reflections.
	col += (soft ? 0.0 : wet)
	       * (sky.rgb * 0.12 * mix(1.0, 0.35, rain_wet) * (0.4 + 0.6 * up) + shine * (ground ? 0.8 : 1.6) * stone_tops);
	col += film_shine * wet * 2.5;
	// Crystals in a cave's rock flashing in the torchlight.
	if (env.x > 0.5 && fx_detail() && count > 0) {
		col += crystal_sparkles(pos);
	}
	// Gold lying about: glints flashing off it.
	if (breath_info.z > 0.5 && fx_detail()) {
		col += gold_sparkles(pos);
	}
	// Rain splashing: ripples on the ground, spray off roofs, nothing on
	// foliage.  (Rain and snow in the air, fog and effects: air.frag.)
	if (weather.x > 0.0 && !sheltered(P)) {
		float splash = ground ? rain_ripples(Pw, time, weather.x) : roof ? rain_spray(Pw, time, weather.x) : 0.0;
		col += (sky.rgb + bounce.rgb + 0.4 * light) * 0.6 * splash * weather.x;
	}
	o_color = vec4(col, 1.0);
}
