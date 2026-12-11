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
 *  frame.glsl - The per-frame uniforms and helpers shared by the lighting
 *  shaders.
 *
 *  World units and the G-buffer planes are described in gbuffer.h: a texel
 *  (u, v) whose surface is at height z is the world point (u + z, v + z, z).
 */

const int MAX_LIGHTS    = 64;
const int MAX_FOUNTAINS = 8;
const int MAX_MOTES     = 16;
const int MAX_LEAVES    = 24;
const int MAX_SMOKES    = 16;
const int MAX_WISPS     = 4;
const int MAX_WALKERS   = 24;
const int MAX_PRINTS    = 64;
const int MAX_IMPACTS   = 16;
const int MAX_DRIPS     = 32;
const int MAX_OPENINGS  = 32;
const int MAX_BREATHS   = 24;
const int MAX_CARPETS   = 2;
const int MAX_DRAGONS   = 4;
const int MAX_WAKES     = 96;

layout(set = 3, binding = 0, std140) uniform Frame {
	vec4 tex_size;     // xy: texture size, z: time in seconds, w: view (lighting.frag).
	vec4 sun_dir;      // xyz: towards the sun (or moon), w: shadow ray length.
	vec4 sun_color;    // rgb: linear colour, w: shadow strength.
	vec4 sky;          // rgb: ambient light from above, w: fade (0 = black).
	vec4 bounce;       // rgb: ambient light from below/sides, w: light count.
	vec4 haze;         // rgb: fog colour, w: amount.
	vec4 pass;         // x: first light this occlusion pass shadows, y: contact shadow strength,
					   // zw: blur step (bloom.frag).
	vec4 view_rect;    // The game area within the textures, in texels: x, y, w, h.
	vec4 effects;      // x: bloom strength, y: tilt-shift blur (pixels at 768 high),
					   // z: vignette, w: output height in pixels.
	vec4 grade_dark;   // rgb: colour tint of shadows, w: saturation.
	vec4 grade_light;  // rgb: colour tint of highlights, w: contrast.
	vec4 weather;      // x: rain, y: snow, z: wetness of surfaces, w: snow cover (all 0-1).
	vec4 sky_extra;    // x: cloud shadows (0-1), y: 1 = draw water the new way,
					   // z: fountain count, w: insects about (0-1: none in the cold).
	vec4 env;          // x: 1 in a dungeon or cave, y: haze in the air (lights glow in it),
					   // z: dampness of rock (dungeons), w: height of a cave's ceiling
					   // (surfaces above it are outside the cave).
	vec4 env2;         // x: number of mote sources, y: of trees dropping leaves, zw: added to a texel's position
					   // gives its world position (for patterns that stay put).
	vec4 counts;       // Number of: x smoke sources, y wisps, z walkers, w footprints.
	vec4 extra;        // x: the starry void is in view (0-1), y: number of drips,
					   // z: number of doorways, w: deep in a forest (0-1).
	vec4 roofs;        // Roof map (u_roof): xy world tile of its [0, 0], z 1 if the
					   // Avatar's inside (roofs hidden), w the Avatar's lift (over the land).
	vec4 fx0;          // Effects on: x grass, y wind, z mist, w wildlife;
	vec4 fx1;          // x smoke and fire, y footsteps, z wet, w indoor daylight;
	vec4 fx2;          // x rim light.
					   // (Impacts: env2.y / 1000; trees dropping leaves: env2.y % 1000.)
	// Motes of magic: [2i] middle (xyz), spread; [2i+1] colour, 1 = portal.
	vec4 motes[MAX_MOTES * 2];
	vec4 smokes[MAX_SMOKES];    // Where smoke rises (xyz), how much.
	vec4 wisps[MAX_WISPS];      // Will-o'-the-wisps (xyz), how much shows.
	// Blows struck: middle of who was hit (xyz), age in seconds (< 0 if it
	// glanced off armour).
	vec4 impacts[MAX_IMPACTS];
	vec4 fountains[MAX_FOUNTAINS];    // Middle of the water (xyz), radius.
	vec4 breath_info;                 // x: how many puffs of breath, y: how many dragons,
									  // z: how many piles of gold in view, w: seconds the
									  // clouds' drift is ahead of the time (a sleep's time-lapse).
	// Breath in the cold: [2i] where breathed out (xyz), seed; [2i+1] which
	// way the breather faced (xy), age in seconds, how much shows.
	vec4 breaths[MAX_BREATHS * 2];
	vec4 river_info;    // xy: world tile origin, z: width in tiles, w: enabled.
	vec4 winter;        // x: the wind, 0 a breeze to 1 a gale (with snow: a blizzard),
						// y: the gale summed over time (seconds of a full gale),
						// z: puddles frozen over (0-1), w: cloud cover (0-1).
	// By night Trammel's light is the sun's (sun_dir, sun_color) and
	// Felucca's is this: towards it (xyz), shadow ray length; its colour
	// (linear), shadow strength (ao.frag traces it).
	vec4 moon2_dir;
	vec4 moon2_color;
	// The moons on the water (0 Trammel, 1 Felucca): the middle of each
	// (from the middle of the view, in view heights), its radius (of the
	// view's height), and the way to its lit side (radians, screen axes);
	// its colour there (0: not seen), and how far through its cycle it is
	// (0 new, 0.5 full).
	vec4 moon_disc[2];
	vec4 moon_tint[2];
	// x: how much like day it is (luminance of the sky and the sun, not the
	// moons), y: the sun's light (luminance), z: how high the sun is (by
	// night, the height of the one moon of old).
	vec4 day_info;
	// The sea's simulation (sea.glsl): how far its grid moved since the
	// last step (xy, texels), the step's length (0: start afresh), 1 to
	// copy (sea_foam.frag); whether it's on, the swell's height (< 0: as
	// the weather makes it), the debug view (water.frag).
	vec4 sea;
	vec4 sea_info;
	// A colour look-up table over the finished image (post.frag, u_lut):
	// x how much of it shows (0: none), y its size (texels along an axis).
	vec4 look;
	// Ships' wakes (wake.frag): x how many points of their paths ('wakes'),
	// y their height (0: none), z the length of the waves straight behind a
	// ship sailing at w (texels), w that speed (texels per second).
	vec4 wake_info;
	// The CRT (crt.frag): x on, y mask kind, z curvature, w mask strength;
	// crt2: x scanlines, y and z the narrowest and widest beam (rows), w
	// halation; crt3: x brightness, y softness along the line, z the
	// mask's triad width (screen pixels), w the corners' rounding.
	vec4 crt;
	vec4 crt2;
	vec4 crt3;
	vec4 crt4;    // The game's picture within the window (0-1): x, y, w, h.
	// Depth cues without 3D glasses (post.frag, depth_cues): x how much a
	// surface is lightened or shaded by how far it stands above or sinks
	// below what's round it, y how much ground below the Avatar is hazed
	// (lower is further from the eye), z the radius round it (world units),
	// w the height over which the haze comes in (world units).
	vec4 depth_cue;
	vec4 depth_cue2;    // x: the land's mean height in view (world units).
};

// (SDL's Vulkan backend lets a shader see only the first 4 KiB of a
// uniform block, so the rest are in blocks of their own.)
layout(set = 3, binding = 1, std140) uniform Lights {
	// Per light: [3i] position, radius; [3i+1] colour, flicker (-1 - flicker
	// if it casts no shadows) plus 8 times its seed: light_flicker(),
	// light_shadows(), light_raw(), light_seed();
	// [3i+2] the light's own object, which doesn't block it: half width,
	// half depth, bottom, top.
	vec4 lights[MAX_LIGHTS * 3];
};

layout(set = 3, binding = 2, std140) uniform Scene {
	// Trees dropping leaves: [2i] top of the crown (xyz), its radius;
	// [2i+1] the leaves' colour, the ground's height.
	vec4 leaves[MAX_LEAVES * 2];
	// People: [2i] feet (xyz), radius; [2i+1] velocity (xy, units/second),
	// what they stand in (0 dry, 1 water, 2 swamp, 3 dusty ground, 4 a
	// ship, 5 a fish's splash), and how tall they're drawn (a ship: half its
	// length + 1000 x which way it faces, hull_axis(); a splash: how long
	// ago, seconds).
	vec4 walkers[MAX_WALKERS * 2];
	vec4 drips[MAX_DRIPS];    // Drips off the eaves: where from (xyz), phase.
	// Flying carpets aloft: [2i] the middle of the underside (xyz); [2i+1]
	// half its width and depth, how thick it is (0: no carpet).
	vec4 carpets[MAX_CARPETS * 2];
	// Dragons: [2i] the mouth (xyz), how far its fire is flaring (0-1: an
	// attack); [2i+1] which way the snout points on the screen (xy), 1 +
	// its seed if asleep (the seed alone awake), how far through a breath
	// it is (radians).
	vec4 dragons[MAX_DRAGONS * 2];
	// Along ships' paths, newest first: where the ship's middle was (xy),
	// how long ago (seconds) + 100 x half its length, and 8 x its speed
	// (whole texels per second) + its heading (radians, 0 - 2 pi).
	vec4 wakes[MAX_WAKES];
};

layout(set = 3, binding = 3, std140) uniform Prints {
	// Footprints: xy, angle the foot points, side (sign: + left) x age (s).
	vec4 prints[MAX_PRINTS];
	// Doorways and windows into rooms: [2i] middle of the threshold (xyz,
	// at the floor; for windows, at the sill), half width; [2i+1] the way
	// in (xy), height, and for a window how much of the daylight it lets in
	// (1 open, less shut; 0: a doorway).
	vec4 openings[MAX_OPENINGS * 2];
};

// Surface plane flags.
const int FACE_MASK = 3;
const int FACE_TOP  = 0;
const int FACE_EAST = 1;
const int FACE_SOUTH = 2;
const int UNLIT     = 4;
const int GROUND    = 8;
const int ACTOR     = 16;
const int FLOATING  = 32;    // Part of a ship.
const int BARE      = 64;    // Nothing settles on it (snow): flags, signs.
const int DOOR      = 128;   // A door.

// Materials.
const int MAT_SOLID   = 0;
const int MAT_ORGANIC = 1;
const int MAT_ROOF    = 2;
const int MAT_PERSON  = 3;
const int MAT_WATER   = 4;
const int MAT_SWAMP   = 5;    // Boggy ground with pools of murky water.
const int MAT_FOREST  = 6;    // Trees (rounded, like MAT_ORGANIC).
const int MAT_GRASS   = 7;    // Grassy ground.
const int MAT_SAND    = 8;    // Sand, dirt, mud.
const int MAT_VOID    = 9;    // The starry void of the ether.
const int MAT_POLISHED = 10;  // Polished floors.
const int MAT_CAVE    = 11;   // A cave's rock walls.
const int MAT_TRACK   = 12;   // A road's ruts: sand that puddles freeze in.
const int MAT_STONE   = 13;   // Rocks, mountains: as MAT_ORGANIC, but solid (not leaves).

// Shaded as rounded volumes: bushes and the like, and rocks.
bool rounded_mat(int material) {
	return material == MAT_ORGANIC || material == MAT_STONE;
}

// Walls and the like, built or the rock of a cave.
bool walling(int material) {
	return material == MAT_SOLID || material == MAT_CAVE;
}

// Sand, dirt, mud, a road's ruts.
bool sandy(int material) {
	return material == MAT_SAND || material == MAT_TRACK;
}

int flags_of(vec4 g) {
	return int(g.b * 255.0 + 0.5);
}

int material_of(vec4 g) {
	return int(g.a * 255.0 + 0.5) & 15;
}
// A thin thing held up well off the ground (a lattice roof on posts): solid
// only through its own thickness.
bool raised_of(vec4 g) {
	return (int(g.a * 255.0 + 0.5) & 16) != 0;
}

bool coastal_of(vec4 g) {
	return (int(g.a * 255.0 + 0.5) & 32) != 0;
}

// Snow lies thick on it (pines).
bool laden_of(vec4 g) {
	return (int(g.a * 255.0 + 0.5) & 64) != 0;
}

// Snow only dusts it (small things on the ground, stony ground).
bool dusted_of(vec4 g) {
	return (int(g.a * 255.0 + 0.5) & 128) != 0;
}

// (X and Y kept signed: 128 is 0, so slopes of the land can face north and
// west too; see gbuffer.h.)
vec3 normal_of(vec4 n) {
	vec2 xy = clamp((n.rg * 255.0 - 128.0) / 127.0, -1.0, 1.0);
	return vec3(xy, sqrt(max(0.0, 1.0 - dot(xy, xy))));
}

// World position of the centre of a texel.
vec3 world_at(ivec2 texel, vec4 g) {
	float z = g.r * 255.0;
	return vec3(float(texel.x) + 0.5 + z, float(texel.y) + 0.5 + z, z);
}

// A ship's hull (walkers[2i+1].w): which way it lies, and half its length.
vec2 hull_axis(float packed) {
	int f = int(packed / 1000.0);
	return f == 0 ? vec2(0.0, -1.0) : f == 1 ? vec2(1.0, 0.0) : f == 2 ? vec2(0.0, 1.0) : vec2(-1.0, 0.0);
}
float hull_half_length(float packed) { return mod(packed, 1000.0); }
// The way a ship moves, snapped to its hull where it goes ahead or astern
// (its foam lies along the hull); crabbing sideways, the way it goes.
vec2 hull_way(vec2 dir, float packed) {
	vec2  axis = hull_axis(packed);
	float on   = dot(dir, axis);
	return abs(on) > 0.5 ? sign(on) * axis : dir;
}

bool fx_grass() { return fx0.x > 0.5; }
bool fx_wind() { return fx0.y > 0.5; }
bool fx_mist() { return fx0.z > 0.5; }
bool fx_wildlife() { return fx0.w > 0.5; }
bool fx_smoke() { return fx1.x > 0.5; }
bool fx_footsteps() { return fx1.y > 0.5; }
bool fx_wet() { return fx1.z > 0.5; }
bool fx_indoor() { return fx1.w > 0.5; }
bool fx_rim() { return fx2.x > 0.5; }
bool fx_detail() { return fx2.y > 0.5; }

// How much like day it is, 0-1 (moonlight doesn't count).
float daylight() {
	return smoothstep(0.2, 1.2, day_info.x);
}

// The light from the sky: the sun's, or by night the two moons' together,
// for what's lit as a whole, without shadows (mist, motes, foam).  And the
// way it comes from (by night, the brighter moon's the more).
vec3 key_light() {
	return sun_color.rgb + moon2_color.rgb;
}

vec3 key_dir() {
	float a = dot(sun_color.rgb, vec3(0.2126, 0.7152, 0.0722));
	float b = dot(moon2_color.rgb, vec3(0.2126, 0.7152, 0.0722));
	return b > 0.0 ? normalize(sun_dir.xyz * a + moon2_dir.xyz * b + vec3(0.0, 0.0, 1e-4)) : normalize(sun_dir.xyz);
}

// How much the way the light from the sky comes from shows (0 when it's
// too dim to tell: as the sun goes and the moons come out).
float key_shows() {
	return smoothstep(0.01, 0.12, dot(key_light(), vec3(0.2126, 0.7152, 0.0722)));
}

// The light from the sky times how high it comes from (on what faces up).
vec3 key_light_up() {
	return sun_color.rgb * max(sun_dir.z, 0.0) + moon2_color.rgb * max(moon2_dir.z, 0.0);
}

// A light's colour's w holds its flicker (0 steady, 1 a flame, more a big
// fire), as -1 - flicker if it casts no shadows (light_raw(): that value),
// and on top 8 times a seed of its own, kept from frame to frame
// (light_seed(): 0 to 1, for its flicker's and its glints' timing; not its
// place in the list, which changes as the Avatar walks).
float light_raw(vec4 lc) {
	return lc.w - 8.0 * floor((lc.w + 4.0) / 8.0);
}

float light_seed(vec4 lc) {
	return fract(floor((lc.w + 4.0) / 8.0) * 0.618034);
}

float light_flicker(vec4 lc) {
	float w = light_raw(lc);
	return w < 0.0 ? -1.0 - w : w;
}

bool light_shadows(vec4 lc) {
	return light_raw(lc) >= 0.0;
}

int light_count() {
	return int(bounce.w + 0.5);
}

int leaf_count() {
	return int(mod(env2.y + 0.5, 1000.0));
}

int dragon_count() {
	return int(breath_info.y + 0.5);
}

// The dragon whose mouth is nearest a screen position (within a sprite's
// reach of it), or -1.
int dragon_near(vec2 pos) {
	int   best = -1;
	float bd   = 80.0 * 80.0;
	for (int i = 0; i < dragon_count(); i++) {
		vec2  d  = (dragons[2 * i].xy - dragons[2 * i].z) - pos;
		float dd = dot(d, d);
		if (dd < bd) {
			bd   = dd;
			best = i;
		}
	}
	return best;
}

int impact_count() {
	return int(env2.y / 1000.0 + 0.001);
}

// Kinds of impact (lightrender.h, Impact::Kind).
const int IMPACT_GLANCE = 0;    // Off armour: sparks.
const int IMPACT_BLOOD  = 1;
const int IMPACT_BONE   = 2;    // No blood: chips and dust.
const int IMPACT_FIRE   = 3;
const int IMPACT_SHOCK  = 4;
const int IMPACT_MAGIC  = 5;
const int IMPACT_THUD   = 6;    // A body hitting the ground.

// An impact's kind, whether it was heavy, the way it was thrown (aimed;
// else any way) and its age (seconds, 0-1), packed into w (lightrender.cc).
// (w < 0 is a scorch: see scorched() in air.frag.)
void impact_info(vec4 M, out int kind, out bool heavy, out vec2 dir, out bool aimed, out float age) {
	float code = floor(M.w * 0.5);
	age        = M.w - 2.0 * code;
	int c      = int(code + 0.5);
	int d      = c % 17;
	int kh     = c / 17;
	kind       = kh / 2;
	heavy      = (kh % 2) == 1;
	aimed      = d < 16;
	float a    = float(d) * (6.2831853 / 16.0);
	dir        = aimed ? vec2(cos(a), sin(a)) : vec2(0.0);
}

// The wind (world units per second, along the ground): a westerly breeze,
// rising and falling slowly, and in a gale, three times as hard.
// (Blowing across the view, so smoke leans over visibly.)
const float GALE_SPEED = 4.0;    // What a full gale adds.

vec2 wind() {
	float t = tex_size.z;
	return vec2(0.95, -0.3) * (2.0 + 1.2 * sin(t * 0.07) + 0.6 * sin(t * 0.23 + 1.3) + GALE_SPEED * winter.x);
}

// How far the wind has carried things by now (wind() summed over time), for
// patterns that drift with it: always onwards, faster in gusts.  (Never
// wind() * time: as the wind changes that runs backwards.)
vec2 wind_travel() {
	float t = tex_size.z;
	return vec2(0.95, -0.3) * (2.0 * t - 1.2 / 0.07 * cos(t * 0.07) - 0.6 / 0.23 * cos(t * 0.23 + 1.3) + GALE_SPEED * winter.y);
}


vec3 to_linear(vec3 c) {
	return pow(c, vec3(2.2));
}

vec3 to_srgb(vec3 c) {
	return pow(max(c, 0.0), vec3(1.0 / 2.2));
}

// Leaves colours below 0.75 alone and rolls brighter ones off towards 1.
vec3 tonemap(vec3 c) {
	vec3 over = max(c - 0.75, 0.0);
	return min(c, 0.75) + 0.25 * over / (over + 0.25);
}

// Light given off by a pixel itself: the bright, coloured parts of a light
// source (flames, lantern glass, magic), not grey metal or stone.  'n' is
// the pixel's normal plane.
vec3 magic_glow(vec3 albedo, int kind, float glow, vec2 sp);    // (Below.)

// 'sp' is the pixel's position (game texels), for animating magic.
vec3 emission(vec3 albedo, vec4 n, bool unlit, vec2 sp) {
	float glow   = unlit ? 0.5 : n.b * 255.0 / 32.0;
	int   kind   = int(n.a * 255.0 + 0.5);
	if (!unlit && kind >= 2 && glow > 0.0) {    // Magic: faint in daylight.
		return magic_glow(albedo, kind, glow, sp) * mix(1.0, 0.6, daylight());
	}
	if (!unlit && kind == 1) {    // Lit window glass: lamplight through it,
								  // keeping the glass's own pattern.
		float lum = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
		return vec3(1.0, 0.74, 0.47) * glow * (0.25 + 0.75 * lum);
	}
	float bright = max(albedo.r, max(albedo.g, albedo.b));
	float chroma = bright - min(albedo.r, min(albedo.g, albedo.b));
	// (Effects such as lightning may be white; objects' grey parts never glow.)
	float mask   = unlit ? smoothstep(0.5, 0.9, bright)
						 : smoothstep(0.4, 0.8, bright) * smoothstep(0.12, 0.3, chroma);
	return glow > 0.0 ? to_linear(albedo) * glow * mask : vec3(0.0);
}

// Light falloff: bright near the light, fading smoothly to 0 at its radius.
float falloff(float dist, float radius) {
	// Bright near the light, then like inverse-square, fading out at the
	// radius; never brighter than a short way (k) from the light.
	float x      = dist / radius;
	float window = clamp(1.0 - x * x, 0.0, 1.0);
	float k      = 0.2 * radius;    // (Wider: lamps and candles light the room round them.)
	return window * window * (k * k) / (k * k + dist * dist) * 1.4;
}

// Random numbers and smooth noise for weather.
float hash11(float p) {
	p = fract(p * 0.1031);
	p *= p + 33.33;
	p *= p + p;
	return fract(p);
}

float hash12(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

// How much a pixel is the snow on a mountain's heights (the white streaks in
// their art, all the year), 0-1.  (Not boulders, nor the grey rock.)
float peak_snow_of(int material, int flags, vec3 albedo) {
	if (material != MAT_STONE || (flags & BARE) == 0) {
		return 0.0;
	}
	float sat = max(albedo.r, max(albedo.g, albedo.b)) - min(albedo.r, min(albedo.g, albedo.b));
	return smoothstep(0.62, 0.72, dot(albedo, vec3(0.2126, 0.7152, 0.0722))) * (1.0 - smoothstep(0.08, 0.16, sat));
}

// That snow glittering: how brightly the crystals at world texel 'w'
// (whole) flash now, here and there one, a tiny four-pointed star (its arms
// on the texels round it, two each way: a single texel hardly showed on the
// white, and a bloom halo only fogged it).  Mostly 0.
float peak_glint(vec2 w, float time) {
	float flash = 0.0;
	for (int k = 0; k < 9; k++) {
		int   arm  = (k + 3) / 4;    // (0 the middle, 1 or 2 texels out.)
		int   way  = (k + 3) % 4;
		vec2  o    = k == 0 ? vec2(0.0) : vec2(way == 0 ? 1.0 : way == 1 ? -1.0 : 0.0, way == 2 ? 1.0 : way == 3 ? -1.0 : 0.0) * float(arm);
		vec2  cell = w - o;    // (The crystal whose arm reaches here.)
		float h    = hash12(cell + 57.1);
		if (h > 0.96) {
			float tw = 0.5 + 0.5 * sin(time * (1.2 + 2.5 * hash12(cell + 3.9)) + h * 300.0);
			flash    = max(flash, pow(tw, 8.0) * (arm == 0 ? 2.4 : arm == 1 ? 0.8 : 0.3));
		}
	}
	return flash;
}

// How much of a gold thing's art is the gold itself (its palette's yellow
// ramp, from the pale highlights to the brown in the folds), 0-1: not its
// black outlines.
float gold_of(vec3 a) {
	return smoothstep(0.4, 0.6, a.r) * step(a.b, 0.86 * a.r) * step(a.g, a.r + 0.01);
}

float noise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	f      = f * f * (3.0 - 2.0 * f);
	return mix(mix(hash12(i), hash12(i + vec2(1.0, 0.0)), f.x), mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), f.x),
			   f.y);
}

float fbm(vec2 p) {
	float sum = 0.0;
	float amp = 0.5;
	for (int i = 0; i < 4; i++) {
		sum += amp * noise(p);
		p *= 2.03;
		amp *= 0.5;
	}
	return sum;
}

// How much snow lies on open ground at world point w (0-1): in patches as
// it starts, covering all as it deepens.
float snow_on_ground(vec2 w) {
	return weather.w * smoothstep(0.15, 0.55, 0.6 * fbm(w * 0.05) + 0.6 * weather.w);
}

/*
 *  Water.  World X, Y in game texels; the surface is at height 0.
 *
 *  The swell: several trains of waves crossing the water, each moving at
 *  the speed deep-water waves of its length do (so long swells overtake
 *  short ones).  Returns the slope (dh/dx, dh/dy).
 */
const float TAU     = 6.2831853;
const float GRAVITY = 9.0;

vec2 swell_slope(vec2 p, float t) {
	const vec4 trains[5] = vec4[5](
			// Direction angle, wavelength, steepness, phase.
			vec4(0.6, 46.0, 0.06, 0.0), vec4(1.55, 29.0, 0.05, 1.7), vec4(-0.35, 19.0, 0.045, 4.1),
			vec4(2.3, 12.0, 0.035, 2.3), vec4(0.95, 7.5, 0.03, 5.2));
	// Bend the wave fronts a little, so they don't line up into a grid.
	p += 9.0 * vec2(noise(p * 0.021 + 3.0), noise(p * 0.021 + 41.0)) + 3.0 * vec2(noise(p * 0.06 + 7.0), noise(p * 0.06 + 19.0));
	vec2 slope = vec2(0.0);
	for (int i = 0; i < 5; i++) {
		vec2  dir = vec2(cos(trains[i].x), sin(trains[i].x));
		float k   = TAU / trains[i].y;
		slope += dir * trains[i].z * cos(dot(dir, p) * k - sqrt(GRAVITY * k) * t + trains[i].w);
	}
	// Gusts: patches of rougher water drifting across.
	return slope * (0.6 + 0.8 * noise(p * 0.02 + vec2(t * 0.05, t * 0.03)));
}

/*
 *  Chop: small wind ripples on top, a few texels long, from the slope of
 *  drifting noise.
 */
vec2 chop_slope(vec2 p, float t) {
	vec2        slope = vec2(0.0);
	const float e     = 0.35;
	float       amp   = 0.16;
	float       scale = 0.5;
	for (int i = 0; i < 3; i++) {
		vec2  q = p * scale + vec2(t * 0.9, t * 0.55) * (1.0 + 0.4 * float(i)) + float(i) * 17.0;
		float n = noise(q);
		slope += amp * vec2(noise(q + vec2(e, 0.0)) - n, noise(q + vec2(0.0, e)) - n) / e;
		amp *= 0.55;
		scale *= 2.1;
	}
	return slope;
}

/*
 *  How likely a tiny wave facet on a surface facing N is to face H (half
 *  way between the viewer and a light), when facet slopes vary by 'rough':
 *  the share of the surface that glints.
 */
float glitter_share(vec3 N, vec3 H, float rough) {
	float c    = clamp(dot(N, H), 1e-3, 1.0);
	float tan2 = (1.0 - c * c) / (c * c);
	return exp(-tan2 / (2.0 * rough * rough));
}

/*
 *  Glitter: each tiny facet (a cell about half a texel across) has a
 *  random tilt that changes every fraction of a second; where it happens to
 *  mirror the light into the camera, it flashes.  Returns the brightness.
 */
float glitter(vec2 p, float t, vec3 N, vec3 H, float rough) {
	const float cell = 0.42;
	vec2        c    = floor(p / cell);
	float       seed = hash12(c);
	float       life = t * (2.5 + 2.0 * seed) + seed * 10.0;
	float       fade = sin(fract(life) * 3.14159);
	vec2        r    = vec2(hash12(c + floor(life) * 1.37), hash12(c * 1.7 + floor(life) * 2.11));
	// A random slope, normally distributed (Box-Muller).
	vec2  tilt  = rough * sqrt(-2.0 * log(max(r.x, 1e-4))) * vec2(cos(TAU * r.y), sin(TAU * r.y));
	vec3  F     = normalize(N + vec3(tilt, 0.0));
	float spark = pow(max(dot(F, H), 0.0), 900.0);
	vec2  f     = fract(p / cell) - 0.5;
	return spark * fade * (1.0 - smoothstep(0.1, 0.5, length(f)));
}

// Distance to the nearest of a random scattering of points (cell noise):
// small near the points, ~0.5-0.7 between them.  For foam and caustics.
float worley(vec2 p) {
	vec2  i = floor(p);
	vec2  f = fract(p);
	float d = 2.0;
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			vec2 o  = vec2(x, y);
			vec2 pt = o + vec2(hash12(i + o), hash12(i + o + 19.1));
			d       = min(d, length(f - pt));
		}
	}
	return d;
}

// Is a pixel blue water?  Water tiles are 8x8, and along coasts they're
// partly sand or rock, so the pixel must be blue-ish too.  (Pale pixels may
// be water too; see mask.frag.)
bool is_water(int material, vec3 albedo) {
	return (material == MAT_WATER || material == MAT_SWAMP) && albedo.b > albedo.r * 1.1 && albedo.b + 0.04 > albedo.g * 0.85;
}

// The art's twinkling dots and wave lines on water: the animated colours
// 224-231 and pale pixels.
bool water_twinkle(int index, vec3 albedo) {
	return (index >= 224 && index <= 231) || min(albedo.r, min(albedo.g, albedo.b)) > 0.45;
}

// The sky as seen reflected in direction r (r.z up), from the ambient sky
// colour: pale towards the horizon, deeper overhead.
vec3 reflected_sky(vec3 r) {
	vec3 horizon = sky.rgb * vec3(0.9, 1.2, 1.35) + key_light() * 0.03;
	vec3 zenith  = sky.rgb * vec3(0.2, 0.55, 1.15);
	return mix(horizon, zenith, smoothstep(0.35, 0.95, r.z));
}

// Ripple rings where rain hits the ground or a puddle at world point P, 0-1.
float rain_ripples(vec3 P, float t, float amount) {
	vec2  cell   = floor(P.xy / 7.0);
	float seed   = hash12(cell);
	if (seed > amount * 0.45) {
		return 0.0;
	}
	float phase  = fract(t / 0.6 + seed * 7.0);
	vec2  centre = (cell + vec2(hash12(cell + 3.1), hash12(cell + 7.7))) * 7.0;
	float dist   = length(P.xy - centre);
	float ring   = 1.0 - smoothstep(0.0, 0.6, abs(dist - phase * 2.5));
	return 0.6 * ring * (1.0 - phase) * (1.0 - phase);
}


// Hue (0-1) to a saturated colour, linear.
/*
 *  A dragon: the fire within shows through.  Its eyes burn green; the gold
 *  plates of its belly and crest glow like a furnace door, the heat welling
 *  and ebbing with each breath and rolling along them; the orange tips of
 *  its scales hold a little of the ember light.  Roused to breathe fire,
 *  all of it flares.  A drake (kind 10) is green: its eyes burn crimson
 *  and the red of its belly glows.  'pos' is the pixel's position on the
 *  screen (game texels).
 */
vec3 dragon_glow(vec3 albedo, float glow, vec2 pos, int kind) {
	float t      = tex_size.z;
	int   i      = dragon_near(pos);
	float flare  = 0.0;
	float phase  = t * 1.1;
	float seed   = 0.37;
	bool  asleep = false;
	if (i >= 0) {
		vec4 B = dragons[2 * i + 1];
		flare  = dragons[2 * i].w;
		asleep = B.z >= 1.0;
		seed   = fract(B.z);
		phase  = B.w;
	}
	float burn = 0.8 + 0.2 * sin(t * 1.7 + seed * 9.0) + 0.7 * flare;
	if (kind == 10) {
		// A drake: crimson eyes (and nostrils), the only bright red in it.
		if (albedo.r > 0.84 && albedo.g < 0.4 && albedo.b < 0.5) {
			return vec3(1.0, 0.16, 0.12) * glow * burn * 1.4;
		}
		// The red of its belly: the furnace behind it.
		bool red = albedo.r > 0.55 && albedo.g < 0.7 * albedo.r && albedo.b < 0.35;
		if (red) {
			float wave   = noise(pos * 0.16 + vec2(-phase * 0.5, phase * 0.25) + seed * 7.0);
			float breath = 0.5 + 0.5 * sin(phase + wave * 2.5);
			float heat   = ((asleep ? 0.25 : 0.45) + 0.55 * breath) * (1.0 + 1.2 * flare);
			vec3  hot    = mix(to_linear(albedo), vec3(1.0, 0.4, 0.06), 0.5 * breath + 0.4 * flare);
			float lum    = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
			return hot * glow * heat * (0.4 + 0.6 * lum) * 1.3;
		}
		// Its green scales: a faint warm sheen through them when it flares
		// (the fire's behind the belly, not in the hide).
		return mix(to_linear(albedo), vec3(1.0, 0.5, 0.1), 0.6) * glow * 0.12 * flare * smoothstep(0.3, 0.7, albedo.g);
	}
	// The eyes: the only green in it.
	if (albedo.g > 0.35 && albedo.g > 1.8 * albedo.r && albedo.g > 1.8 * albedo.b) {
		return vec3(0.35, 1.0, 0.12) * glow * burn * 1.6;
	}
	// The belly's gold: a furnace behind the plates.
	bool gold = albedo.r > 0.5 && albedo.g > 0.65 * albedo.r && albedo.g < 0.95 * albedo.r && albedo.b < 0.45 * albedo.g;
	if (gold) {
		// Heat rolling along the plates with each breath.
		float wave   = noise(pos * 0.16 + vec2(-phase * 0.5, phase * 0.25) + seed * 7.0);
		float breath = 0.5 + 0.5 * sin(phase + wave * 2.5);
		float heat   = ((asleep ? 0.25 : 0.45) + 0.55 * breath) * (1.0 + 1.2 * flare);
		// (Hotter, more orange-white, as it breathes in.)
		vec3  hot    = mix(to_linear(albedo), vec3(1.0, 0.45, 0.1), 0.5 * breath + 0.4 * flare);
		float lum    = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
		return hot * glow * heat * (0.35 + 0.65 * lum) * 1.2;
	}
	// The scales' orange tips: a little ember light, more as it flares.
	bool ember = albedo.r > 0.6 && albedo.g > 0.28 * albedo.r && albedo.g < 0.65 * albedo.r && albedo.b < 0.3;
	if (ember) {
		return to_linear(albedo) * glow * (0.12 + 0.5 * flare) * (0.9 + 0.1 * sin(t * 3.0 + pos.x));
	}
	// The red scales: only when it flares, the fire within showing through.
	return to_linear(albedo) * glow * 0.4 * flare * smoothstep(0.3, 0.7, albedo.r);
}

vec3 hue_colour(float h) {
	vec3 c = clamp(abs(fract(h + vec3(0.0, 2.0, 1.0) / 3.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
	return to_linear(mix(vec3(1.0), c, 0.6));
}

/*
 *  Light given off by magic (see gbuffer.h for the kinds), animated.  'sp'
 *  is the pixel's position in game texels.
 */
vec3 magic_glow(vec3 albedo, int kind, float glow, vec2 sp) {
	sp += env2.zw;    // (Moving with the world.)
	float t   = tex_size.z;
	float lum = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
	if (kind == 3) {
		// Moongate: its colours, swirling and shimmering, with bright
		// ripples running through.
		vec2  c      = sp * 0.18;
		float a      = t * 0.6;
		vec2  r      = mat2(cos(a), sin(a), -sin(a), cos(a)) * c;
		float swirl  = fbm(r + vec2(t * 0.3, -t * 0.2));
		float ripple = pow(1.0 - abs(noise(sp * 0.22 + vec2(t * 0.9, t * 0.4)) * 2.0 - 1.0), 6.0);
		return to_linear(albedo) * glow * (0.4 + 0.8 * swirl) * 1.1 + vec3(0.6, 0.75, 1.0) * ripple * glow * 0.35;
	} else if (kind == 4) {
		// Energy: thin, bright, crackling arcs, flickering.
		float a1  = pow(1.0 - abs(noise(sp * 0.3 + vec2(t * 2.3, -t * 1.7)) * 2.0 - 1.0), 40.0);
		float a2  = pow(1.0 - abs(noise(sp * 0.55 - vec2(t * 3.1, t * 2.2) + 9.0) * 2.0 - 1.0), 40.0);
		float fl  = 0.7 + 0.3 * step(0.5, hash11(floor(t * 14.0)));
		// Only some arcs at a time, flickering in and out.
		float on  = smoothstep(0.55, 0.8, noise(sp * 0.07 + vec2(t * 1.3, -t * 0.9)));
		return vec3(0.55, 0.7, 1.0) * glow * (0.03 + 0.06 * lum + 1.4 * (a1 + a2) * on) * fl;
	} else if (kind == 7) {
		// A rift (the Black Gate): veins of dark crimson and violet energy
		// crawling slowly through the black, pulsing, with a deep glow
		// welling up beneath them.
		vec2  q     = sp * 0.12;
		q += 0.8 * vec2(noise(q * 0.7 + t * 0.15), noise(q * 0.7 + 5.3 - t * 0.12));
		float v1    = pow(1.0 - abs(noise(q + vec2(t * 0.25, -t * 0.18)) * 2.0 - 1.0), 10.0);
		float v2    = pow(1.0 - abs(noise(q * 1.9 - vec2(t * 0.2, t * 0.3) + 7.0) * 2.0 - 1.0), 14.0);
		float pulse = 0.5 + 0.5 * sin(t * 0.9 + noise(sp * 0.03) * 4.0);
		float deep  = fbm(sp * 0.05 + vec2(t * 0.05, -t * 0.04));
		vec3  col   = mix(vec3(0.5, 0.0, 0.04), vec3(0.22, 0.02, 0.5), smoothstep(0.35, 0.75, deep));
		// Mostly black: only the brightest threads show, faintly.
		float veins = smoothstep(0.35, 1.0, v1) + 0.5 * smoothstep(0.45, 1.0, v2);
		return col * glow * (veins * 0.6 * pulse + 0.015 * smoothstep(0.45, 0.85, deep) * pulse);
	} else if (kind == 8) {
		// Starlight: each star twinkles in its own time.
		float bright = max(albedo.r, max(albedo.g, albedo.b));
		float tw     = hash12(floor(sp));
		float twink  = 0.45 + 0.55 * smoothstep(-0.3, 1.0, sin(t * (1.3 + 2.5 * tw) + tw * 40.0));
		return to_linear(albedo) * glow * smoothstep(0.3, 0.7, bright) * twink * 1.6;
	} else if (kind == 9 || kind == 10) {
		return dragon_glow(albedo, glow, sp - env2.zw, kind);
	} else if (kind == 5 || kind == 6) {
		// Poison: a swirling green mist; sleep: a slow violet haze.
		float speed = kind == 5 ? 0.35 : 0.15;
		float m     = fbm(sp * 0.1 + vec2(t * speed, -t * speed * 0.6)) + 0.4 * noise(sp * 0.3 - t * speed * 2.0);
		vec3  col   = kind == 5 ? vec3(0.25, 1.0, 0.2) : vec3(0.7, 0.4, 1.0);
		return col * glow * (0.04 + 0.5 * smoothstep(0.55, 1.0, m)) * 0.35;
	}
	// An enchanted item: a soft glow in its colour (or its own), pulsing
	// slowly, and shimmering a little across it.
	vec3  col     = kind == 2 ? to_linear(albedo) * 1.4 : hue_colour(float(kind - 16) / 240.0);
	float pulse   = 0.7 + 0.3 * sin(t * 2.2 + noise(sp * 0.05) * 6.0);
	float shimmer = 0.8 + 0.4 * noise(sp * 0.45 + vec2(t * 0.8, -t * 1.2));
	float amount  = 0.3 + 0.7 * lum;
	if (kind == 2) {    // Its own colours: only the bright, coloured parts.
		float bright = max(albedo.r, max(albedo.g, albedo.b));
		float chroma = bright - min(albedo.r, min(albedo.g, albedo.b));
		amount       = smoothstep(0.35, 0.75, bright) * smoothstep(0.1, 0.3, chroma);
	}
	return col * glow * amount * pulse * shimmer * 0.7;
}

/*
 *  Lights mirrored in a flat, shiny floor at ground level (a puddle, a
 *  polished floor): each shows where its mirror image is, as a soft streak
 *  drawn out towards the viewer (rougher surfaces blur and stretch it).
 *  'jitter' bends it (ripples).
 */
vec3 mirrored_lights(vec2 pos, float rough, vec2 jitter) {
	vec3 sum = vec3(0.0);
	for (int i = 0; i < min(light_count(), 16); i++) {
		vec4  lp  = lights[3 * i];
		vec4  lc  = lights[3 * i + 1];
		vec2  d   = pos + jitter - (lp.xy + lp.z);    // From its mirror image.
		float a   = dot(d, vec2(0.7071));             // Along the streak...
		float b   = dot(d, vec2(0.7071, -0.7071));    // ...and across.
		float len = (1.5 + 0.2 * lp.z) * (1.0 + 2.5 * rough);
		float wid = 0.9 + 2.5 * rough;
		float g   = exp(-a * a / (len * len) - b * b / (wid * wid));
		sum += lc.rgb * g / (1.0 + 0.04 * lp.z) / (1.0 + 2.0 * rough);
	}
	return sum;
}

// Where rain stands on the ground at world point p, given how wet it is:
// the level of the water against the stones' surface (see puddle_water).
// It rises in the hollows first; the wetter, the higher.
float puddle_level(vec2 p, float wet) {
	// Broad depressions with broken margins and small islands of exposed
	// paving. These stay fixed in the world as the water fills and dries.
	vec2 warp = vec2(noise(p * 0.055 + 11.0), noise(p * 0.055 + 37.0)) * 5.0;
	float hollow = fbm((p + warp) * 0.04 + 3.7) + 0.15 * noise(p * 0.06);
	float w      = smoothstep(0.25, 0.9, wet);
	// (Outside the hollows it's well below even the joints.)
	float level = mix(-0.45, 0.21, smoothstep(0.55, 0.82, hollow));
	level += (noise(p * 0.22 + 13.0) - 0.5) * 0.035;
	return level * w - 0.45 * (1.0 - w);
}

// Is there water at a spot whose surface is 'h' above (or below) the
// stones round about, with the water at 'level'?  0-1.  (So water fills
// the joints between stones first, and the tops of the stones stand out
// of a shallow puddle.)
float puddle_water(float h, float level) {
	return smoothstep(-0.018, 0.035, level - h);
}

// How wet flat ground gets: wetter in patches.
float ground_wetness(vec2 p) {
	return weather.z * mix(0.45, 1.0, smoothstep(0.35, 0.65, noise(p * 0.06)));
}

// A walkway (surface plane g): paving, or a road's ruts.  (Not the stony
// ground snow only dusts.)
bool walkway(vec4 g) {
	int m = material_of(g);
	return (flags_of(g) & GROUND) != 0 && ((m == MAT_SOLID && !dusted_of(g)) || m == MAT_TRACK);
}

/*
 *  Frozen puddles on the walkways, few and far between: the level of the
 *  ice against the stones' surface at world point p (as puddle_level),
 *  given how much has frozen (0-1).  Not quite half the patches of ground
 *  eight tiles across hold one, somewhere in them, its edge ragged; the
 *  less ice, the smaller.
 */
float ice_level(vec2 p, float ice) {
	const float CELL  = 64.0;
	float       w     = smoothstep(0.03, 0.3, ice);
	float       level = -0.45;
	if (w <= 0.0) {
		return level;
	}
	vec2 c0 = floor(p / CELL);
	for (int j = 0; j < 9; j++) {
		vec2  cell = c0 + vec2(float(j % 3 - 1), float(j / 3 - 1));
		float seed = hash12(cell + 61.7);
		if (seed > 0.42) {
			continue;
		}
		vec2  site = (cell + 0.25 + 0.5 * vec2(hash12(cell + 1.3), hash12(cell + 8.1))) * CELL;
		float r    = (10.0 + 13.0 * hash12(cell + 4.7)) * (0.4 + 0.6 * w);
		float a    = hash12(cell + 2.2) * 3.14159;
		vec2  d    = mat2(cos(a), sin(a), -sin(a), cos(a)) * (p - site) * vec2(1.0, 1.2 + 0.6 * hash12(cell + 9.4));
		float dist = length(d) + 6.0 * (noise(p * 0.13 + seed * 50.0) - 0.5) + 2.5 * (noise(p * 0.4) - 0.5);
		level      = max(level, mix(0.22, -0.45, smoothstep(0.5 * r, r, dist)));
	}
	return level + (noise(p * 0.2 + 29.0) - 0.5) * 0.03;
}

// Thin lines where the cells of a random tiling meet (0 on a line).
float cell_edges(vec2 p) {
	vec2  i  = floor(p);
	vec2  f  = fract(p);
	float d1 = 8.0;
	float d2 = 8.0;
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			vec2  o = vec2(x, y);
			vec2  r = o + vec2(hash12(i + o), hash12(i + o + 19.1)) - f;
			float d = dot(r, r);
			if (d < d1) {
				d2 = d1;
				d1 = d;
			} else if (d < d2) {
				d2 = d;
			}
		}
	}
	return sqrt(d2) - sqrt(d1);
}

/*
 *  Ice at world point p on a walkway, where the surface stands 'stone'
 *  above the stones round it: how much (0-1), and in 'frost' how white it
 *  is (0 clear): thin and white at the edges, the stones' tops standing
 *  out of it there; white along its cracks and where bubbles are caught
 *  in it; feathers of hoar frost; a powdering of snow.
 */
float ice_at(vec2 p, float stone, out float frost) {
	frost       = 0.0;
	float level = ice_level(p, winter.z);
	float cover = puddle_water(stone, level);
	if (cover <= 0.0) {
		return 0.0;
	}
	float thick   = level - stone;
	float rim     = 1.0 - smoothstep(0.012, 0.06, thick);
	vec2  wq      = p * 0.1 + vec2(noise(p * 0.07), noise(p * 0.07 + 5.0)) * 0.9;
	float cracked = smoothstep(0.5, 0.7, noise(p * 0.025 + 77.0));
	float crack   = (1.0 - smoothstep(0.015, 0.06, cell_edges(wq))) * cracked;
	vec2  bp      = p * 0.6;
	float bubble  = step(0.99 - 0.12 * rim, hash12(floor(bp) + 3.3)) * (1.0 - smoothstep(0.15, 0.45, length(fract(bp) - 0.5)));
	float feather = smoothstep(0.55, 0.8, 0.6 * noise(p * 0.7 + 13.0) + 0.4 * noise(p * 1.9)) * (1.0 - smoothstep(0.02, 0.1, thick));
	float powder  = snow_on_ground(p) * 0.4 * smoothstep(0.45, 0.75, noise(p * 0.12 + 31.0));
	frost         = clamp(max(max(rim * 0.85, crack * 0.6), max(max(bubble * 0.6, feather * 0.55), powder)), 0.0, 1.0);
	return cover;
}

/*
 *  Caves: water drips from the rock overhead here and there.  The world is
 *  cut into cells CAVE_DRIP_CELL across, and some have a drip: where it
 *  lands (world units, on the floor), how long between drops (seconds),
 *  and a random 0-1 for it.  Returns whether 'cell' has one.
 */
const float CAVE_DRIP_CELL = 46.0;

bool cave_drip(vec2 cell, out vec2 site, out float period, out float seed) {
	seed   = hash12(cell + 91.7);
	site   = (cell + 0.2 + 0.6 * vec2(hash12(cell + 2.3), hash12(cell + 6.1))) * CAVE_DRIP_CELL;
	period = 2.5 + 3.0 * seed;
	return seed <= 0.35;
}

// How high in a cave drops fall from (world units), and how long they take
// to fall (seconds).
float cave_drip_height() {
	return clamp(env.w, 20.0, 56.0);
}

float cave_drop_fall() {
	return sqrt(2.0 * cave_drip_height() / 90.0);
}

// How far into its beat a drip is now (seconds): each drop leaves the rock
// at 0 and lands cave_drop_fall() later.
float cave_drip_beat(float period, float seed) {
	return mod(tex_size.z + seed * 31.0, period);
}

/*
 *  Caves: where water stands on the floor at world point p: the level of
 *  the water against the stones' surface, as puddle_level.  A pool under
 *  most of the drips, its edge ragged; and in the wetter stretches of a
 *  cave, water in the deepest hollows.
 */
float cave_pool_level(vec2 p) {
	float wet   = 0.45 + 0.37 * smoothstep(0.45, 0.8, noise(p * 0.007 + 17.0));
	float level = puddle_level(p, wet);
	vec2  c0    = floor(p / CAVE_DRIP_CELL);
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			vec2  site;
			float period;
			float seed;
			if (!cave_drip(c0 + vec2(x, y), site, period, seed) || seed > 0.27) {
				continue;
			}
			float r = 8.0 + 10.0 * hash11(seed * 311.0);
			float d = length((p - site) * vec2(1.0, 1.3)) + 3.5 * (noise(p * 0.21 + seed * 40.0) - 0.5);
			level   = max(level, mix(0.16, -0.45, smoothstep(0.35 * r, r, d)));
		}
	}
	return level;
}

#ifdef HAS_ROOFS
// The roof map's size in tiles.  (The texture is twice as tall: under the
// map lies the lie of the land, terrain_under.)
ivec2 roof_size() {
	ivec2 s = textureSize(u_roof, 0);
	return ivec2(s.x, s.y / 2);
}

/*
 *  The lie of the land (terrain.h) under texel position p: the height
 *  (world units) of the ground drawn there, between the heights of the
 *  tile corners round it (a texel each under the roof map, corner [0, 0]
 *  the north-west one of the map's tile [0, 0]).  0 off the map.
 */
float terrain_under(vec2 p) {
	vec2  c    = (p + env2.zw) / 8.0 - roofs.xy;
	ivec2 size = roof_size();
	vec2  i    = floor(c);
	if (any(lessThan(i, vec2(0.0))) || i.x >= float(size.x - 1) || i.y >= float(size.y - 1)) {
		return 0.0;
	}
	ivec2 t = ivec2(i) + ivec2(0, size.y);
	vec2  f = c - i;
	float a = texelFetch(u_roof, t, 0).r;
	float b = texelFetch(u_roof, t + ivec2(1, 0), 0).r;
	float d = texelFetch(u_roof, t + ivec2(0, 1), 0).r;
	float e = texelFetch(u_roof, t + ivec2(1, 1), 0).r;
	return mix(mix(a, b, f.x), mix(d, e, f.x), f.y) * (255.0 / 4.0);
}

// Is the land drawn raised (stage 2), not only lit so?  (Green in the
// first texel of the heights.)
bool terrain_raised() {
	return texelFetch(u_roof, ivec2(0, roof_size().y), 0).g > 0.5;
}

// The land under the surface at a texel (its surface data g): raised, the
// land under where it is in the world; else under where it's drawn.
float land_under(vec4 g, ivec2 texel) {
	return terrain_under(vec2(texel) + 0.5 + (terrain_raised() ? g.r * 255.0 : 0.0));
}

// How far the surface at a texel (its surface data g) is above the land
// there: 0 for the ground itself, wherever the land lies.
float above_terrain(vec4 g, ivec2 texel) {
	return g.r * 255.0 - land_under(g, texel);
}

/*
 *  The height (world units) of the lowest roof over world point P, from the
 *  roof map, or 1e4 if none (or it's off the map).  It knows roofs drawn off
 *  the screen too.
 */
float roof_above(vec3 P) {
	vec2  t    = floor((P.xy + env2.zw) / 8.0) - roofs.xy;
	ivec2 size = roof_size();
	if (any(lessThan(t, vec2(0.0))) || t.x >= float(size.x) || t.y >= float(size.y)) {
		return 1e4;
	}
	vec2  v = floor(texelFetch(u_roof, ivec2(t), 0).rg * 255.0 + 0.5);
	v.g     = v.g < 255.0 ? mod(v.g, 64.0) : v.g;    // (Its top bits: room_kind().)
	float r = roofs.w > 0.5 && P.z >= roofs.w * 4.0 - 2.0 ? v.g : v.r;
	return r > 254.5 ? 1e4 : r * 4.0;
}

/*
 *  While the Avatar's inside: what the tile at world point xy is, at the
 *  Avatar's floor: 2 a room (roofed and walled in), 1 a wall round one,
 *  0 neither (outside).  (gamerend.cc marks them in the roof map.)
 */
int room_kind(vec2 xy) {
	vec2  t    = floor((xy + env2.zw) / 8.0) - roofs.xy;
	ivec2 size = roof_size();
	if (any(lessThan(t, vec2(0.0))) || t.x >= float(size.x) || t.y >= float(size.y)) {
		return 0;
	}
	float v = floor(texelFetch(u_roof, ivec2(t), 0).g * 255.0 + 0.5);
	return v < 255.0 ? int(v) / 64 : 0;
}

// Is world point P under a roof (or an upper floor, or a canopy)?
bool roof_over(vec3 P) {
	return roof_above(P) < 1e3;
}

// Is world point P sheltered: under a roof above it (indoors: the floor,
// the furniture, the walls inside)?  Rain and snow don't reach it.
bool sheltered(vec3 P) {
	return roof_over(P) && roof_above(P) > P.z - 1.0;
}
#endif
