/*
 *  lightrender.cc - True-colour lighting of the game image on the GPU.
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

#include "lightrender.h"

#include "Configuration.h"
#include "colorlut.h"
#include "gbuffer.h"
#include "listfiles.h"
#include "utils.h"

#include "shaders/air.frag.spv.h"
#include "shaders/ao.frag.spv.h"
#include "shaders/bloom.frag.spv.h"
#include "shaders/blur.frag.spv.h"
#include "shaders/crt.frag.spv.h"
#include "shaders/depth.frag.spv.h"
#include "shaders/glow.frag.spv.h"
#include "shaders/lighting.frag.spv.h"
#include "shaders/mask.frag.spv.h"
#include "shaders/ocean.frag.spv.h"
#include "shaders/wake.frag.spv.h"
#include "shaders/occlusion.frag.spv.h"
#include "shaders/post.frag.spv.h"
#include "shaders/sea_flow.frag.spv.h"
#include "shaders/sea_foam.frag.spv.h"
#include "shaders/sea_level.frag.spv.h"
#include "shaders/shore.frag.spv.h"
#include "shaders/tree.frag.spv.h"
#include "shaders/water.frag.spv.h"

#ifdef HAVE_MSL_SHADERS
// Made from the SPIR-V for Metal, on macOS (shaders/spv_to_msl.py).
#	include "shaders/air.frag.msl.h"
#	include "shaders/ao.frag.msl.h"
#	include "shaders/bloom.frag.msl.h"
#	include "shaders/blur.frag.msl.h"
#	include "shaders/crt.frag.msl.h"
#	include "shaders/depth.frag.msl.h"
#	include "shaders/glow.frag.msl.h"
#	include "shaders/lighting.frag.msl.h"
#	include "shaders/mask.frag.msl.h"
#	include "shaders/ocean.frag.msl.h"
#	include "shaders/occlusion.frag.msl.h"
#	include "shaders/post.frag.msl.h"
#	include "shaders/sea_flow.frag.msl.h"
#	include "shaders/sea_foam.frag.msl.h"
#	include "shaders/sea_level.frag.msl.h"
#	include "shaders/shore.frag.msl.h"
#	include "shaders/tree.frag.msl.h"
#	include "shaders/wake.frag.msl.h"
#	include "shaders/water.frag.msl.h"
#	define SHADER_MSL(name) name##_frag_msl
#else
#	define SHADER_MSL(name) nullptr
#endif
// The Metal ones compiled ahead (for size), if the build had Apple's compiler.
#ifdef HAVE_METALLIB_SHADERS
#	define SHADER_METALLIB(name) name##_frag_metallib, sizeof(name##_frag_metallib)
#else
#	define SHADER_METALLIB(name) nullptr, 0
#endif
// A shader in each form this build has it in, for make_shader.
#define SHADER(name) name##_frag_spv, sizeof(name##_frag_spv), SHADER_MSL(name), SHADER_METALLIB(name)

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <string>
#include <utility>

namespace {
	constexpr int max_lights    = 64;    // These must match frame.glsl.
	constexpr int max_fountains = 8;
	constexpr int max_motes     = 16;
	constexpr int max_leaves    = 24;
	constexpr int max_smokes    = 16;
	constexpr int max_wisps     = 4;
	constexpr int max_walkers   = 24;
	constexpr int max_prints    = 64;
	constexpr int max_impacts   = 16;
	constexpr int max_drips     = 32;
	constexpr int max_openings  = 32;
	constexpr int max_sun_windows = 20;
	constexpr int max_breaths   = 24;
	constexpr int max_carpets   = 2;
	constexpr int max_dragons   = 4;
	constexpr int max_wakes     = 96;

	// Matches the uniform blocks in frame.glsl (std140), one after another:
	// SDL's Vulkan backend lets a shader see only the first 4 KiB of each,
	// so they're split into four (see Light_renderer::set_uniforms).
	struct Frame_uniforms {
		// Block 0.
		float tex_size[4];
		float sun_dir[4];
		float sun_color[4];
		float sky[4];
		float bounce[4];
		float haze[4];
		float pass[4];
		float view_rect[4];
		float effects[4];
		float grade_dark[4];
		float grade_light[4];
		float weather[4];
		float sky_extra[4];
		float env[4];
		float env2[4];
		float counts[4];
		float extra[4];
		float roofs[4];    // Roof map: world tile of its [0, 0], 1 if inside, Avatar's lift.
		float fx[3][4];    // Effects on (Light_frame::Effect order), 1 or 0.
		float motes[max_motes * 2][4];
		float smokes[max_smokes][4];
		float wisps[max_wisps][4];
		float impacts[max_impacts][4];
		float fountains[max_fountains][4];
		float breath_info[4];    // x: how many puffs of breath, y: dragons, z: gold in view,
								 // w: clouds' drift ahead (seconds).
		float breaths[max_breaths * 2][4];
		float river_info[4];
		float winter[4];    // Gale, its drift, frozen puddles, overcast.
		float moon2_dir[4];       // Felucca: towards it, shadow ray length.
		float moon2_color[4];     // Its light, shadow strength.
		float moon_disc[2][4];    // The moons on the water: middle (screen 0-1), radius, lit side.
		float moon_tint[2][4];    // Their colour there, phase.
		float day_info[4];        // Daylight, the sun's light, its height.
		float sea[4];         // The sea's step: how far the grid moved (texels), its length, copy.
		float sea_info[4];    // Simulated, the swell's height (< 0: weather's), debug view.
		float look[4];        // The look's table: how much of it shows, its size (post.frag).
		float wake_info[4];   // Ships' wakes: how many points, their height, wavelength, speed (wake.frag).
		float crt[4];         // The CRT (crt.frag): on, mask, curvature, mask strength;
		float crt2[4];        // scanlines, narrowest and widest beam, halation;
		float crt3[4];        // brightness, softness, triad width, corners.
		float crt4[4];        // and the game's picture in the window (0-1).
		float depth_cue[4];   // Depth cues: relief, haze, radius, haze range (post.frag).
		float depth_cue2[4];  // Mean height, parallax, shadow light count, signed horizon glow.
		float iso[4];         // Isometric camera (post.frag): on, zoom.
		// Block 1.
		float lights[max_lights * 3][4];
		// Block 2.
		float leaves[max_leaves * 2][4];
		float walkers[max_walkers * 2][4];
		float drips[max_drips][4];
		float carpets[max_carpets * 2][4];
		float dragons[max_dragons * 2][4];
		float wakes[max_wakes][4];
		// Block 3.
		float prints[max_prints][4];
		float openings[max_openings * 2][4];
		float showers[4][4];
		float rain_grid[4], rain_front[4], rain_ground[4];
		float window_info[4];
		float sun_windows[max_sun_windows * 5][4];
	};

	constexpr size_t block_starts[5]
			= {0, offsetof(Frame_uniforms, lights), offsetof(Frame_uniforms, leaves), offsetof(Frame_uniforms, prints),
			   sizeof(Frame_uniforms)};
	static_assert(block_starts[1] <= 4096 && block_starts[2] - block_starts[1] <= 4096
						  && block_starts[3] - block_starts[2] <= 4096 && block_starts[4] - block_starts[3] <= 4096,
				  "Each uniform block must fit in 4 KiB");

	// How dark contact shadows get (pass[1]); 1 = fully dark in a corner.
	constexpr float contact_strength = 1.1f;

	struct Rgb {
		float r, g, b;
	};

	Rgb mix(const Rgb& a, const Rgb& b, float t) {
		return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
	}

	Rgb scale(const Rgb& a, float s) {
		return {a.r * s, a.g * s, a.b * s};
	}

	float smoothstep(float e0, float e1, float x) {
		const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
		return t * t * (3 - 2 * t);
	}

	void set4(float* v, const Rgb& c, float w) {
		v[0] = c.r;
		v[1] = c.g;
		v[2] = c.b;
		v[3] = w;
	}

	/*
	 *  Sun, moon, sky and weather for the frame.  All colours are linear.
	 *  World axes: +X east, +Y south, +Z up.
	 */
	float lum(const Rgb& c) {
		return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
	}

	// Trammel's light is a cool silver, Felucca's a pale amber.
	constexpr Rgb moon_colours[2] = {{0.55f, 0.68f, 1.0f}, {1.0f, 0.82f, 0.60f}};
	// How bright each is when full (Trammel, the larger, about as bright as
	// the one moon of old, whose light was 'still_moon').
	constexpr float moon_gains[2] = {0.24f, 0.12f};
	constexpr Rgb   still_moon    = {0.13f, 0.17f, 0.30f};

	// Long enough to reach tall buildings' roofs (20 lifts up) and to cast
	// long shadows when the sun (or a moon) is low.
	float shadow_length(float z) {
		const float sun_z = std::clamp(z, 0.05f, 1.0f);
		return std::clamp(std::max(64.0f / std::tan(std::asin(sun_z)), 90.0f / sun_z), 24.0f, 600.0f);
	}

	// Where a body in the sky shows reflected on the water: from the middle
	// of the view (where the Avatar is), the way towards it (the way its
	// shadows point from), nearer for a high one and further for a low one,
	// in view heights.  The mirror image of something far off keeps its
	// place on the screen as the view moves; land going by hides it.  (The
	// water in view really looks up to the north-west, where the moons
	// never are: this is how it looks to someone in the middle of it.)
	void sky_on_water(const float dir[3], float elevation, float& x, float& y) {
		constexpr float pi   = 3.14159265f;
		const float     h    = std::hypot(dir[0], dir[1]);
		const float     dist = 0.2f + 0.25f * (1.0f - std::sin(std::clamp(elevation, 0.0f, 90.0f) * pi / 180.0f));
		x                    = h > 0.01f ? dir[0] / h * dist : 0.0f;
		y                    = h > 0.01f ? dir[1] / h * dist : dist;
	}

	// Use elevation for both sides of the horizon. Keep east and west
	// distinct, blending through noon even on a short winter day.
	float morning_weight(float hour) {
		return 1.0f - smoothstep(11.5f, 14.5f, hour);
	}

	float clear_sky(const Light_frame& f) {
		return (1.0f - smoothstep(0.10f, 0.96f, f.overcast)) * (1.0f - 0.85f * std::clamp(f.fog, 0.0f, 1.0f))
			   * (1.0f - 0.8f * std::clamp(f.rain, 0.0f, 1.0f));
	}

	void compute_sky(const Light_frame& f, Frame_uniforms& u) {
		const Rgb       sky_day = {0.20f, 0.235f, 0.31f};    // (Dimmer than the sun by far: deep shadows.)
		const Rgb       sky_ngt = {0.070f, 0.085f, 0.16f};
		const Rgb       bnc_day = {0.10f, 0.085f, 0.06f};
		const Rgb       bnc_ngt = {0.015f, 0.015f, 0.03f};

		const Light_frame::Key_lights keys = f.key_lights();
		float       dir[3]   = {keys.dir[0], keys.dir[1], keys.dir[2]};
		float       dir2[3]  = {keys.dir2[0], keys.dir2[1], keys.dir2[2]};
		const float daylight = keys.daylight;
		const float warm     = 1.0f - smoothstep(4.0f, 30.0f, keys.elevation);
		Rgb         key_color = {keys.rgb[0], keys.rgb[1], keys.rgb[2]};
		Rgb         key2      = {keys.rgb2[0], keys.rgb2[1], keys.rgb2[2]};
		float       shadow    = keys.sun ? 0.95f : f.on(Light_frame::Fx_moons) ? 0.75f : 0.6f;
		float       shadow2   = 0.75f;
		// The moons light the night sky a little too: darker when they're
		// new, as before (the one moon of old, 0.17) with one about full.
		const float moonlit   = std::clamp(keys.moonlight / 0.17f, 0.0f, 1.6f);
		const float night_sky = 0.75f + 0.25f * (1.0f + (moonlit - 1.0f) * keys.night);

		Rgb sky    = mix(scale(sky_ngt, night_sky), sky_day, daylight);
		sky        = {sky.r + 0.08f * warm * daylight, sky.g + 0.03f * warm * daylight, sky.b};
		Rgb bounce = mix(bnc_ngt, bnc_day, daylight);
		// The sky is still lit when the sun is just below the horizon.
		// Bring in the cool fill before the moon hands off to the sun,
		// with a shorter interval of peach or copper light from below.
		const float morning = morning_weight(f.hour);
		const float clear   = clear_sky(f);
		const float twilight = (1.0f - keys.night) * (1.0f - smoothstep(1.0f, 13.0f, keys.elevation));
		const float horizon = smoothstep(-5.5f, 3.0f, keys.elevation) * (1.0f - smoothstep(9.0f, 27.0f, keys.elevation));
		const float afterglow = twilight * (0.32f + 0.68f * clear);
		const Rgb fill = mix({0.168f, 0.092f, 0.164f}, {0.12f, 0.114f, 0.186f}, morning);
		sky = mix(sky, {0.174f, 0.208f, 0.342f}, clear * horizon * daylight * 0.76f);
		sky = {sky.r + fill.r * afterglow, sky.g + fill.g * afterglow, sky.b + fill.b * afterglow};
		const float low = (0.62f * twilight + 0.38f * horizon) * clear;
		bounce = {bounce.r + 0.088f * low, bounce.g + (0.029f + 0.014f * morning) * low, bounce.b + 0.017f * low};

		Rgb haze   = {0, 0, 0};
		float haze_amount = 0;

		if (f.dungeon) {    // Caves: dark, with a faint cool fill.
			key_color = {0, 0, 0};
			key2      = {0, 0, 0};
			shadow    = 0;
			shadow2   = 0;
			sky       = {0.05f, 0.058f, 0.075f};
			bounce    = {0.025f, 0.024f, 0.024f};
		} else {
			if (f.overcast > 0) {
				const float grey = (sky.r + sky.g + sky.b) / 3 * 1.15f;
				key_color        = scale(key_color, 1.0f - 0.8f * f.overcast);
				key2             = scale(key2, 1.0f - 0.8f * f.overcast);
				shadow *= 1.0f - 0.85f * f.overcast;
				shadow2 *= 1.0f - 0.85f * f.overcast;
				sky = mix(sky, {grey, grey, grey * 1.05f}, f.overcast);
			}
			if (f.fog > 0) {    // Moonlit at night.
				haze        = mix(scale({0.075f, 0.085f, 0.12f}, night_sky), {0.55f, 0.57f, 0.60f}, daylight);
				haze_amount = 0.35f * f.fog;
			}
		}
		if (f.rain > 0) {    // Grey, with a little haze in the distance.
			const float grey = (sky.r + sky.g + sky.b) / 3;
			sky              = mix(sky, {grey, grey, grey * 1.08f}, 0.5f * f.rain);
			haze             = mix(haze, scale(sky, 0.9f), haze_amount > 0 ? 0.5f : 1.0f);
			haze_amount      = std::max(haze_amount, 0.12f * f.rain);
		}
		if (f.light_spell) {
			sky    = {std::max(sky.r, 0.42f), std::max(sky.g, 0.42f), std::max(sky.b, 0.40f)};
			bounce = {std::max(bounce.r, 0.12f), std::max(bounce.g, 0.11f), std::max(bounce.b, 0.10f)};
		}
		// Lightning (palette 10): a blinding blue-white light from high up.
		const float flash = f.palette == 10 ? 1.0f : f.flash;
		if (flash > 0) {
			sky       = {sky.r + 0.5f * flash, sky.g + 0.55f * flash, sky.b + 0.7f * flash};
			key_color = {2.6f * flash, 2.8f * flash, 3.4f * flash};
			dir[0]    = -0.25f;
			dir[1]    = 0.35f;
			dir[2]    = 0.9f;
			shadow    = 1.0f;
		}
		// What lights the land by day (not the moons): for the creatures and
		// glitter that are only about by day.
		const float day_key = keys.sun || flash > 0 ? lum(key_color) : 0.0f;
		// x: as bright as day (with the sky), y: the sun's light, z: how high
		// the light's from (the moon of old's height by night).
		u.day_info[0] = lum(sky) + day_key;
		u.day_info[1] = day_key;
		u.day_info[2] = 0.76f + (dir[2] - 0.76f) * smoothstep(0.0f, 0.3f, daylight);
		u.day_info[3] = std::clamp((f.sun_peak - 30.0f) / 34.0f, 0.0f, 1.0f);

		// The moons on the water: where (sky_on_water), how big (of the view's
		// height; Trammel the larger), which side is lit (towards the sun:
		// waxing, the west, where it set; waning, the east, where it'll
		// rise; west is to the left, and a little up the screen), their
		// colour (dimmed by the clouds and rain) and phase.
		const float seen = f.dungeon || !f.on(Light_frame::Fx_moons)
								   ? 0.0f
								   : keys.night * (1.0f - f.overcast) * (1.0f - f.overcast) * (1.0f - 0.8f * std::min(f.rain, 1.0f))
											 * (1.0f - 0.7f * f.fog);
		for (int i = 0; i < 2; i++) {
			float       md[3];
			float       elev;
			const float lit = f.moon_direction(i, md, elev);
			float       x;
			float       y;
			sky_on_water(md, elev, x, y);
			u.moon_disc[i][0] = x;
			u.moon_disc[i][1] = y;
			u.moon_disc[i][2] = i == 0 ? 0.05f : 0.034f;
			u.moon_disc[i][3] = std::atan2(-0.3f, f.moon_phase[i] < 0.5f ? -1.0f : 1.0f);
			const float k     = seen * smoothstep(-1.0f, 6.0f, elev) * (lit > 0.01f ? 1.0f : 0.0f);
			const Rgb   c     = scale(moon_colours[i], (i == 0 ? 0.42f : 0.34f) * k);
			set4(u.moon_tint[i], c, f.moon_phase[i]);
		}

		// Colour grading: cool shadows and warm highlights by day, more so
		// at sunrise and sunset; blue, less saturated nights.
		Rgb   dark       = mix({0.90f, 0.95f, 1.10f}, mix({0.95f, 0.98f, 1.05f}, {0.93f, 0.92f, 1.06f}, warm), daylight);
		Rgb   light      = mix({1.00f, 0.98f, 0.96f}, mix({1.04f, 1.01f, 0.95f}, {1.08f, 0.97f, 0.88f}, warm), daylight);
		float saturation = 0.92f + daylight * (0.18f + 0.05f * warm);
		float contrast   = 1.04f + 0.02f * daylight;
		if (f.dungeon) {
			dark       = {0.96f, 0.97f, 1.02f};
			light      = {1.04f, 1.00f, 0.95f};
			saturation = 1.0f;
			contrast   = 1.05f;
		}
		set4(u.grade_dark, dark, saturation);
		set4(u.grade_light, light, contrast);

		u.sun_dir[0] = dir[0];
		u.sun_dir[1] = dir[1];
		u.sun_dir[2] = dir[2];
		u.sun_dir[3] = shadow_length(dir[2]);
		set4(u.sun_color, key_color, lum(key_color) > 0.004f ? shadow : 0.0f);
		u.moon2_dir[0] = dir2[0];
		u.moon2_dir[1] = dir2[1];
		u.moon2_dir[2] = dir2[2];
		u.moon2_dir[3] = shadow_length(dir2[2]);
		// (No shadow, and no tracing it, when it's too dim to see.)
		set4(u.moon2_color, key2, lum(key2) > 0.004f ? shadow2 : 0.0f);
		set4(u.sky, sky, std::clamp(f.fade, 0.0f, 1.0f));
		set4(u.bounce, bounce, 0);
		set4(u.haze, haze, haze_amount);
		// Positive in the east, negative in the west. Unlike sun_dir
		// this keeps pointing at the sun once the moons are up.
		u.depth_cue2[3] = f.dungeon ? 0.0f : (2.0f * morning - 1.0f) * clear * horizon * (1.0f - flash);
	}
}    // namespace

/*
 *  The palettes the lighting knows how to replace.  (Numbers from palette.h:
 *  day, dawn/dusk, night, overcast, fog, light spell, candle, lightning,
 *  single light, many lights.)  Others, like invisibility, the red flash of
 *  being hit and custom palettes in cut scenes, show the original look.
 */
bool Light_frame::classic() const {
	if (!enabled || original) {
		return true;
	}
	switch (palette) {
	case 0:
	case 1:
	case 2:
	case 4:
	case 5:
	case 6:
	case 7:
	case 10:
	case 11:
	case 12:
		return false;
	default:
		return true;
	}
}

/*
 *  The isometric camera.  On the screen, from the view's middle, a game
 *  pixel step east is (a, a/2) and south (-a, a/2): the tiles become 2:1
 *  diamonds, and U7's step up (one pixel up and to the left) goes straight
 *  up.  Matches iso_uv in post.frag.
 */
bool Light_frame::iso_active() const {
	return iso && !classic() && (view == 0 || view == 11 || view == 13) && !(skip_passes & 4);
}

float Light_frame::iso_scale(float w, float h) const {
	// Just enough that the screen's corners come from inside the view.
	const float fill = (0.5f * w + h) / std::max(std::min(w, h), 1.0f);
	return fill * std::clamp(iso_zoom, 0.25f, 4.0f);
}

void Light_frame::iso_to_world(float w, float h, float& x, float& y) const {
	const float a  = iso_scale(w, h);
	const float dx = x - 0.5f * w, dy = y - 0.5f * h;
	x = 0.5f * w + (0.5f * dx + dy) / a;
	y = 0.5f * h + (-0.5f * dx + dy) / a;
}

void Light_frame::iso_to_screen(float w, float h, float& x, float& y) const {
	const float a  = iso_scale(w, h);
	const float dx = x - 0.5f * w, dy = y - 0.5f * h;
	x = 0.5f * w + a * (dx - dy);
	y = 0.5f * h + 0.5f * a * (dx + dy);
}

/*
 *  U7 has daylight from 5:00 to 21:00, the sun climbing to 62 degrees at
 *  13:00, crossing from the east through the south to the west.  With
 *  Britannia's seasons (climate.h) the days are short and the sun low in
 *  winter, long and high in summer (day_length, sun_peak).
 */
float Light_frame::sun_direction(float dir[3], float& elevation) const {
	constexpr float pi    = 3.14159265f;
	const float     day_t = (hour - sunrise()) / day_length;
	const bool      up    = day_t > 0 && day_t < 1;
	// By night it sinks below the horizon as fast as it set (so the dusk
	// fades on smoothly), lowest half way through the night.
	const float night_length = 24.0f - day_length;
	const float night_t      = std::fmod(hour - sunset() + 48.0f, 24.0f) / night_length;
	elevation                = up ? sun_peak * std::sin(pi * day_t)
								  : -sun_peak * night_length / day_length * std::sin(pi * std::clamp(night_t, 0.0f, 1.0f));
	const float az = pi * std::clamp(day_t, 0.0f, 1.0f);
	const float a  = std::max(elevation, 4.0f) * pi / 180.0f;
	dir[0]         = std::cos(az) * std::cos(a);
	dir[1]         = std::sin(az) * std::cos(a);
	dir[2]         = std::sin(a);
	return smoothstep(-3.0f, 14.0f, elevation);
}

/*
 *  A moon is highest when it's as far round from the sun as it is through
 *  its cycle: full, at 1:00 (the sun's at 13:00); at its first quarter, at
 *  19:00.  It's up for twelve hours, crossing from the east through the
 *  south to the west like the sun.
 */
float Light_frame::moon_direction(int moon, float dir[3], float& elevation) const {
	constexpr float pi       = 3.14159265f;
	constexpr float peaks[2] = {60.0f, 46.0f};
	const float     p        = moon_phase[moon];
	const float     dh       = std::fmod(hour - (13.0f + 24.0f * p) + 84.0f, 24.0f) - 12.0f;    // Hours from its highest.
	const float     t        = 0.5f + dh / 12.0f;                                               // 0 rising, 1 setting.
	elevation                = peaks[moon] * std::sin(pi * t);
	const float az           = pi * std::clamp(t, 0.0f, 1.0f);
	const float a            = std::max(elevation, 4.0f) * pi / 180.0f;
	dir[0]                   = std::cos(az) * std::cos(a);
	dir[1]                   = std::sin(az) * std::cos(a);
	dir[2]                   = std::sin(a);
	return 0.5f - 0.5f * std::cos(2 * pi * p);
}

void Light_frame::moon_light(int moon, float rgb[3]) const {
	float       dir[3];
	float       elevation;
	const float lit = moon_direction(moon, dir, elevation);
	// Half lit, it's a third as bright as full; low, it's dim.
	const float k = moon_gains[moon] * lit * std::sqrt(lit) * smoothstep(0.0f, 10.0f, elevation);
	rgb[0]        = moon_colours[moon].r * k;
	rgb[1]        = moon_colours[moon].g * k;
	rgb[2]        = moon_colours[moon].b * k;
}

/*
 *  By day the sun; by night Trammel (in the sun's place: its shadows are
 *  done the same way) and Felucca (in a place of its own).  They don't
 *  overlap: the sun has gone as the moons come out, so nothing jumps when
 *  one takes the other's place.  (They're always in the same places, so
 *  nothing jumps as one moon grows brighter than the other.)
 */
Light_frame::Key_lights Light_frame::key_lights() const {
	constexpr Rgb noon   = {1.00f, 0.95f, 0.86f};
	Key_lights    k;
	k.daylight       = sun_direction(k.dir, k.elevation);
	// Let moonlight recede as the sky brightens through twilight.
	// At -0.5 degrees the sun's direct beam is still zero, so the
	// change of shadow direction takes place with both lights dark.
	k.night          = 1.0f - smoothstep(-9.0f, -0.5f, k.elevation);
	k.sun            = k.night <= 0;
	if (k.sun) {
		// The lowest rays are rose at dawn, copper at sunset. Pass
		// through gold before reaching neutral daylight. Clouds soften
		// the colour as well as the intensity of the sun.
		const float morning = morning_weight(hour);
		const Rgb edge = mix({1.0f, 0.285f, 0.115f}, {1.0f, 0.455f, 0.31f}, morning);
		const Rgb gold = mix({1.0f, 0.54f, 0.205f}, {1.0f, 0.655f, 0.37f}, morning);
		const Rgb low = mix(edge, gold, smoothstep(0.0f, 12.0f, k.elevation));
		const float warm = 1.0f - smoothstep(11.0f, 30.0f, k.elevation);
		const Rgb sunlight = mix(noon, low, warm * (0.42f + 0.58f * clear_sky(*this)));
		const Rgb c = scale(sunlight, 2.6f * k.daylight * smoothstep(0.06f, 0.31f, k.daylight));
		k.rgb[0]    = c.r;
		k.rgb[1]    = c.g;
		k.rgb[2]    = c.b;
	}
	if (!on(Fx_moons)) {    // One moon that stays put, in the south-west.
		k.moonlight = lum(still_moon);
		if (!k.sun) {
			k.dir[0] = -0.35f;
			k.dir[1] = 0.55f;
			k.dir[2] = 0.76f;
			k.rgb[0] = still_moon.r * k.night;
			k.rgb[1] = still_moon.g * k.night;
			k.rgb[2] = still_moon.b * k.night;
		}
		return k;
	}
	float elevation;
	float rgb[3];
	moon_light(0, rgb);
	k.moonlight = lum({rgb[0], rgb[1], rgb[2]});
	if (!k.sun) {
		moon_direction(0, k.dir, elevation);
		for (int i = 0; i < 3; i++) {
			k.rgb[i] = rgb[i] * k.night;
		}
	}
	moon_light(1, rgb);
	k.moonlight += lum({rgb[0], rgb[1], rgb[2]});
	moon_direction(1, k.dir2, elevation);
	for (int i = 0; i < 3; i++) {
		k.rgb2[i] = rgb[i] * k.night;
	}
	return k;
}

void Light_frame::set_levels(int bloom_lvl, int tilt_lvl, int vignette_lvl) {
	constexpr float blooms[4]    = {0.0f, 0.8f, 1.6f, 2.6f};
	constexpr float tilts[4]     = {0.0f, 1.2f, 2.5f, 4.0f};
	constexpr float vignettes[4] = {0.0f, 0.15f, 0.3f, 0.5f};
	bloom_level                  = std::clamp(bloom_lvl, 0, 3);
	tilt_shift_level             = std::clamp(tilt_lvl, 0, 3);
	vignette_level               = std::clamp(vignette_lvl, 0, 3);
	bloom                        = blooms[bloom_level];
	tilt_shift                   = tilts[tilt_shift_level];
	vignette                     = vignettes[vignette_level];
}

void Light_frame::set_stereo(int level) {
	constexpr float depths[4] = {0.0f, 0.08f, 0.14f, 0.22f};
	stereo_level              = std::clamp(level, 0, 3);
	stereo                    = depths[stereo_level];
}

void Light_frame::set_ao(int level) {
	constexpr float strengths[4] = {0.0f, 0.6f, 1.2f, 1.8f};
	ao_level                     = std::clamp(level, 0, 3);
	ao                           = strengths[ao_level];
}

void Light_frame::load_settings(Configuration* config) {
	int         b;
	int         t;
	int         v;
	std::string value;
	config->value("config/video/hd_bloom", b, 2);
	config->value("config/video/hd_tilt_shift", t, 2);
	config->value("config/video/hd_vignette", v, 2);
	set_levels(b, t, v);
	int st;
	config->value("config/video/hd_stereo", st, 0);
	set_stereo(st);
	int ao_lvl;
	config->value("config/video/hd_ambient_occlusion", ao_lvl, 2);
	set_ao(ao_lvl);
	config->value("config/video/hd_terrain", terrain_level, 2);
	terrain_level = std::clamp(terrain_level, 0, 3);
	config->value("config/video/hd_lut", lut, "none");
	if (lut == "none") {
		lut.clear();
	}
	int percent;
	config->value("config/video/hd_lut_strength", percent, 100);
	lut_strength = float(std::clamp(percent, 0, 100)) / 100.0f;
	config->value("config/video/hd_crt", value, "off");
	set_crt(0);
	for (int i = 1; i < crt_count(); i++) {
		if (value == crt_names[i]) {
			set_crt(i);
		}
	}
	config->value("config/video/hd_isometric", value, "no");
	iso = value == "yes";
	int zoom;
	config->value("config/video/hd_isometric_zoom", zoom, 100);
	iso_zoom = float(std::clamp(zoom, 25, 400)) / 100.0f;
	config->value("config/video/hd_water", value, "yes");
	hd_water = value == "yes";
	config->value("config/video/hd_weather", value, "yes");
	hd_weather = value == "yes";
	config->value("config/video/hd_seasons", value, "yes");
	seasons = value == "yes";
	config->value("config/video/hd_clouds", value, "auto");
	cloud_mode = value == "none" ? 1 : value == "few" ? 2 : value == "many" ? 3 : 0;
	config->value("config/video/hd_quality", value, "high");
	quality = value == "low" ? 0 : value == "medium" ? 1 : value == "custom" ? 3 : 2;
	quality_effects(quality == 3 ? 2 : quality, effect_on);
	if (quality == 3) {
		for (int i = 0; i < Fx_count; i++) {
			config->value(std::string("config/video/hd_effects/") + effect_keys[i], value, "yes");
			effect_on[i] = value == "yes";
		}
	}
}

/*
 *  The tubes (crt.frag), after the kinds the CRT shaders copy: a home TV
 *  (slot mask, curved, soft, glowing), a studio monitor (a Sony PVM:
 *  aperture grille, nearly flat, sharp, strong lines) and an arcade
 *  cabinet's monitor (shadow mask, a gentle curve, bright).  (The TV and the
 *  arcade monitor one after the other, as F9 goes round them.)
 */
const char* const Light_frame::crt_names[] = {"off", "tv", "arcade", "pvm"};

int Light_frame::crt_count() {
	return int(std::size(crt_names));
}

void Light_frame::set_crt(int kind) {
	crt_kind = std::clamp(kind, 0, crt_count() - 1);
	Crt t;
	switch (crt_kind) {
	case 1:    // Home TV.
		t.mask       = 2;
		t.curvature  = 0.10f;
		t.mask_str   = 0.45f;
		t.scanlines  = 0.75f;
		t.beam_min   = 0.55f;
		t.beam_max   = 1.05f;
		t.halation   = 0.10f;
		t.brightness = 1.30f;
		t.softness   = 0.55f;
		t.triad      = 3.0f;
		t.corners    = 0.04f;
		break;
	case 2:    // Arcade monitor.
		t.mask       = 3;
		t.curvature  = 0.07f;    // (Less than the TV: asked.)
		t.mask_str   = 0.55f;
		t.scanlines  = 0.9f;
		t.beam_min   = 0.5f;
		t.beam_max   = 1.0f;
		t.halation   = 0.14f;
		t.brightness = 1.45f;
		t.softness   = 0.5f;
		t.triad      = 3.0f;
		t.corners    = 0.04f;
		break;
	case 3:    // Studio monitor.
		t.mask       = 1;
		t.curvature  = 0.03f;
		t.mask_str   = 0.35f;
		t.scanlines  = 1.0f;
		t.beam_min   = 0.42f;
		t.beam_max   = 0.85f;
		t.halation   = 0.04f;
		t.brightness = 1.35f;
		t.softness   = 0.35f;
		t.triad      = 3.0f;
		t.corners    = 0.02f;
		break;
	default:
		break;
	}
	crt = t;
}

float Light_frame::depth_relief_for(int level) {
	static constexpr float relief[4] = {0.0f, 0.6f, 1.0f, 1.5f};
	return relief[std::clamp(level, 0, 3)];
}

float Light_frame::depth_haze_for(int level) {
	static constexpr float haze[4] = {0.0f, 0.3f, 0.5f, 0.75f};
	return haze[std::clamp(level, 0, 3)];
}

void Light_frame::quality_effects(int level, bool out[Fx_count]) {
	// Low leaves out what costs the most (and the least needed); rooms
	// still get their daylight.
	constexpr bool levels[3][Fx_count] = {
			// grass wind  mist   wild   smoke  steps  wet    indoor rim    detail moons
			{false, false, false, false, false, false, false, true, false, false, true},
			{true, true, true, true, true, true, false, true, false, true, true},
			{true, true, true, true, true, true, true, true, true, true, true}};
	for (int i = 0; i < Fx_count; i++) {
		out[i] = levels[std::clamp(level, 0, 2)][i];
	}
}

int Light_frame::quality_of(const bool fx[Fx_count]) {
	for (int level = 0; level < 3; level++) {
		bool preset[Fx_count];
		quality_effects(level, preset);
		if (std::equal(preset, preset + Fx_count, fx)) {
			return level;
		}
	}
	return 3;
}

int Light_frame::quality_of_effects() const {
	return quality_of(effect_on);
}

void Light_frame::save_settings(Configuration* config) const {
	config->set("config/video/hd_bloom", bloom_level, false);
	config->set("config/video/hd_tilt_shift", tilt_shift_level, false);
	config->set("config/video/hd_vignette", vignette_level, false);
	config->set("config/video/hd_stereo", stereo_level, false);
	config->set("config/video/hd_ambient_occlusion", ao_level, false);
	config->set("config/video/hd_terrain", terrain_level, false);
	config->set("config/video/hd_lut", lut.empty() ? std::string("none") : lut, false);
	config->set("config/video/hd_lut_strength", int(std::lround(std::clamp(lut_strength, 0.0f, 1.0f) * 100.0f)), false);
	config->set("config/video/hd_crt", crt_names[std::clamp(crt_kind, 0, crt_count() - 1)], false);
	config->set("config/video/hd_isometric", iso ? "yes" : "no", false);
	config->set("config/video/hd_isometric_zoom", int(std::lround(std::clamp(iso_zoom, 0.25f, 4.0f) * 100.0f)), false);
	config->set("config/video/hd_water", hd_water ? "yes" : "no", false);
	config->set("config/video/hd_weather", hd_weather ? "yes" : "no", false);
	config->set("config/video/hd_seasons", seasons ? "yes" : "no", false);
	static const char* const cloud_names[4] = {"auto", "none", "few", "many"};
	config->set("config/video/hd_clouds", cloud_names[std::clamp(cloud_mode, 0, 3)], false);
	const int q = quality_of_effects();
	config->set("config/video/hd_quality", q == 0 ? "low" : q == 1 ? "medium" : q == 2 ? "high" : "custom", false);
	for (int i = 0; i < Fx_count; i++) {
		config->set(std::string("config/video/hd_effects/") + effect_keys[i], effect_on[i] ? "yes" : "no", false);
	}
}

const char* const Light_frame::effect_keys[Fx_count]
		= {"grass", "wind", "mist", "wildlife", "smoke", "footsteps", "wet", "indoor", "rim", "detail", "moons"};

std::vector<std::string> Light_frame::lut_names() {
	FileList files;
	U7ListFiles("<DATA>/luts/*.cube", files, true);
	if (is_system_path_defined("<BUNDLE>")) {    // The macOS app's own.
		U7ListFiles("<BUNDLE>/luts/*.cube", files, true);
	}
	std::vector<std::string> names;
	for (const std::string& file : files) {
		const size_t slash = file.find_last_of("/\\");
		std::string  name  = slash == std::string::npos ? file : file.substr(slash + 1);
		name.erase(name.size() - 5);    // ".cube"
		names.push_back(name);
	}
	std::sort(names.begin(), names.end());
	names.erase(std::unique(names.begin(), names.end()), names.end());    // In both.
	return names;
}

std::string Light_frame::lut_path(const std::string& name) {
	if (name.empty() || name == "none") {
		return std::string();
	}
	// A path is taken as given; a name finds the file in <DATA>/luts.
	const bool is_file = name.size() > 5 && name.compare(name.size() - 5, 5, ".cube") == 0;
	if (is_file || name.find_first_of("/\\") != std::string::npos) {
		return name;
	}
	return get_data_file_path("luts/" + name + ".cube");
}

Light_frame& Light_frame::get() {
	static Light_frame frame;
	return frame;
}

namespace {
	// The form of shader 'device' takes, of those this build has: SPIR-V
	// (Vulkan), or on macOS a compiled Metal library, else Metal source; or
	// SDL_GPU_SHADERFORMAT_INVALID.  (Given the source, the driver compiles
	// the big shaders for minutes on AMD and Intel graphics the first time.)
	SDL_GPUShaderFormat shader_format(SDL_GPUDevice* device) {
		const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
		if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
			return SDL_GPU_SHADERFORMAT_SPIRV;
		}
#ifdef HAVE_METALLIB_SHADERS
		if (formats & SDL_GPU_SHADERFORMAT_METALLIB) {
			return SDL_GPU_SHADERFORMAT_METALLIB;
		}
#endif
#ifdef HAVE_MSL_SHADERS
		if (formats & SDL_GPU_SHADERFORMAT_MSL) {
			return SDL_GPU_SHADERFORMAT_MSL;
		}
#endif
		return SDL_GPU_SHADERFORMAT_INVALID;
	}
}    // namespace

std::unique_ptr<Light_renderer> Light_renderer::create(SDL_Renderer* renderer) {
	SDL_GPUDevice* device = renderer ? SDL_GetGPURendererDevice(renderer) : nullptr;
	if (!device) {
		std::cerr << "Lighting: needs SDL's GPU renderer, but the renderer is '"
				  << (renderer ? SDL_GetRendererName(renderer) : "none") << "'" << std::endl;
		return nullptr;
	}
	if (shader_format(device) == SDL_GPU_SHADERFORMAT_INVALID) {
		std::cerr << "Lighting: GPU driver '" << SDL_GetGPUDeviceDriver(device) << "' doesn't take the shaders this build has"
				  << std::endl;
		return nullptr;
	}
	std::unique_ptr<Light_renderer> lr(new Light_renderer(renderer, device));
	if (!lr->init()) {
		return nullptr;
	}
	std::cout << "Lighting: using GPU driver '" << SDL_GetGPUDeviceDriver(device) << "'" << std::endl;
	return lr;
}

namespace {
	// 'samplers' counts the renderer's own texture in slot 0.
	// 'msl' is null if this build has no Metal shaders, 'metallib' if it has
	// no compiled ones.
	SDL_GPUShader* make_shader(
			SDL_GPUDevice* device, const uint32_t* spv, size_t spv_size, const char* msl, const unsigned char* metallib,
			size_t metallib_size, Uint32 samplers) {
		SDL_GPUShaderCreateInfo info{};
		info.format = shader_format(device);
		if (info.format == SDL_GPU_SHADERFORMAT_METALLIB) {
			info.code       = metallib;
			info.code_size  = metallib_size;
			info.entrypoint = "main0";
		} else if (info.format == SDL_GPU_SHADERFORMAT_MSL) {
			info.code       = reinterpret_cast<const Uint8*>(msl);
			info.code_size  = std::strlen(msl);
			info.entrypoint = "main0";    // spirv-cross renames main.
		} else {
			info.code       = reinterpret_cast<const Uint8*>(spv);
			info.code_size  = spv_size;
			info.entrypoint = "main";
		}
		info.stage               = SDL_GPU_SHADERSTAGE_FRAGMENT;
		info.num_samplers        = samplers;
		info.num_uniform_buffers = 4;
		SDL_GPUShader* shader    = SDL_CreateGPUShader(device, &info);
		if (!shader && info.format == SDL_GPU_SHADERFORMAT_METALLIB && msl) {
			// (A macOS too old for the library?  The source still works.)
			std::cerr << "Lighting: couldn't load a compiled shader (" << SDL_GetError() << "), so compiling it" << std::endl;
			info.format    = SDL_GPU_SHADERFORMAT_MSL;
			info.code      = reinterpret_cast<const Uint8*>(msl);
			info.code_size = std::strlen(msl);
			shader         = SDL_CreateGPUShader(device, &info);
		}
		if (!shader) {
			std::cerr << "Lighting: couldn't create shader: " << SDL_GetError() << std::endl;
		}
		return shader;
	}

	SDL_GPUSampler* make_sampler(SDL_GPUDevice* device, SDL_GPUFilter filter) {
		SDL_GPUSamplerCreateInfo info{};
		info.min_filter     = filter;
		info.mag_filter     = filter;
		info.mipmap_mode    = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		SDL_GPUSampler* s   = SDL_CreateGPUSampler(device, &info);
		if (!s) {
			std::cerr << "Lighting: couldn't create sampler: " << SDL_GetError() << std::endl;
		}
		return s;
	}
}    // namespace

bool Light_renderer::init() {
	occlusion_shader = make_shader(device, SHADER(occlusion), 6);
	ao_shader        = make_shader(device, SHADER(ao), 6);
	blur_shader      = make_shader(device, SHADER(blur), 5);
	lighting_shader  = make_shader(device, SHADER(lighting), 16);
	glow_shader      = make_shader(device, SHADER(glow), 7);
	bloom_shader     = make_shader(device, SHADER(bloom), 2);
	depth_shader     = make_shader(device, SHADER(depth), 2);
	post_shader      = make_shader(device, SHADER(post), 7);
	crt_shader       = make_shader(device, SHADER(crt), 1);
	water_shader     = make_shader(device, SHADER(water), 13);
	ocean_shader     = make_shader(device, SHADER(ocean), 1);
	wake_shader      = make_shader(device, SHADER(wake), 1);
	sea_flow_shader  = make_shader(device, SHADER(sea_flow), 5);
	sea_level_shader = make_shader(device, SHADER(sea_level), 5);
	sea_foam_shader  = make_shader(device, SHADER(sea_foam), 8);
	shore_shader     = make_shader(device, SHADER(shore), 2);
	mask_shader      = make_shader(device, SHADER(mask), 4);
	tree_shader      = make_shader(device, SHADER(tree), 5);
	air_shader       = make_shader(device, SHADER(air), 11);
	sampler          = make_sampler(device, SDL_GPU_FILTER_NEAREST);
	linear_sampler   = make_sampler(device, SDL_GPU_FILTER_LINEAR);
	if (!occlusion_shader || !ao_shader || !blur_shader || !lighting_shader || !glow_shader || !bloom_shader || !depth_shader || !post_shader
		|| !crt_shader || !water_shader || !shore_shader || !mask_shader || !tree_shader || !air_shader || !sea_flow_shader || !sea_level_shader
		|| !sea_foam_shader || !ocean_shader || !wake_shader || !sampler || !linear_sampler) {
		return false;
	}
	uniforms.assign(sizeof(Frame_uniforms), 0);
	start_ticks = SDL_GetTicks();
	return load_lut(Light_frame::get().lut);
}

Light_renderer::~Light_renderer() {
	free_textures();
	if (lut_tex) {
		SDL_ReleaseGPUTexture(device, lut_tex);
	}
	for (SDL_GPUSampler* s : {sampler, linear_sampler}) {
		if (s) {
			SDL_ReleaseGPUSampler(device, s);
		}
	}
	for (SDL_GPUShader* shader :
		 {occlusion_shader, ao_shader, blur_shader, lighting_shader, glow_shader, bloom_shader, depth_shader, post_shader, crt_shader,
		  water_shader, shore_shader, mask_shader, tree_shader, air_shader, sea_flow_shader, sea_level_shader, sea_foam_shader, ocean_shader,
		  wake_shader}) {
		if (shader) {
			SDL_ReleaseGPUShader(device, shader);
		}
	}
}

void Light_renderer::free_textures() {
	for (Pass* pass :
		 {&occlusion[0], &occlusion[1], &occlusion[2], &occlusion[3], &blur[0], &blur[1], &blur[2], &blur[3], &ao, &ao_blur,
		  &depth, &glow, &mask, &shore, &bloom[0], &bloom[1], &bloom[2], &bloom[3], &sea_flow, &sea_level, &sea_foam, &sea_copy, &ocean, &wake}) {
		if (pass->state) {
			SDL_DestroyGPURenderState(pass->state);
		}
		if (pass->target) {
			SDL_DestroyTexture(pass->target);
		}
		*pass = Pass();
	}
	for (SDL_GPURenderState** state : {&lighting_state, &water_state, &air_state, &post_state, &crt_state}) {
		if (*state) {
			SDL_DestroyGPURenderState(*state);
			*state = nullptr;
		}
	}
	for (SDL_Texture** tex : {&placeholder, &lit, &wet, &crt_src}) {
		if (*tex) {
			SDL_DestroyTexture(*tex);
			*tex = nullptr;
		}
	}
	for (SDL_GPUTexture** tex :
		 {&index_tex, &surface_tex, &normal_tex, &palette_tex, &effects_tex, &ceiling_tex, &glass_tex, &roof_tex, &print_tex, &river_tex}) {
		if (*tex) {
			SDL_ReleaseGPUTexture(device, *tex);
			*tex = nullptr;
		}
	}
	if (transfer) {
		SDL_ReleaseGPUTransferBuffer(device, transfer);
		transfer = nullptr;
	}
	if (over_state) {
		SDL_DestroyGPURenderState(over_state);
		over_state = nullptr;
	}
	if (halo_state) {
		SDL_DestroyGPURenderState(halo_state);
		halo_state = nullptr;
	}
	if (scene_over) {
		SDL_DestroyTexture(scene_over);
		scene_over = nullptr;
	}
	if (scene_raw) {
		SDL_DestroyTexture(scene_raw);
		scene_raw = nullptr;
	}
	for (int i = 0; i < 3; i++) {
		if (tree_state[i]) {
			SDL_DestroyGPURenderState(tree_state[i]);
			tree_state[i] = nullptr;
		}
		if (scene[i]) {
			SDL_DestroyTexture(scene[i]);
			scene[i] = nullptr;
		}
		if (sheet_tex[i]) {
			SDL_ReleaseGPUTexture(device, sheet_tex[i]);
			sheet_tex[i] = nullptr;
		}
	}
	if (front_tex) {
		SDL_ReleaseGPUTexture(device, front_tex);
		front_tex = nullptr;
	}
	if (tree_transfer) {
		SDL_ReleaseGPUTransferBuffer(device, tree_transfer);
		tree_transfer      = nullptr;
		tree_transfer_size = 0;
	}
	sheet_stale = true;
	width = height = out_width = out_height = 0;
	sea_ready                               = false;
}

namespace {
	size_t align16(size_t n) {
		return (n + 15) & ~size_t(15);
	}

	SDL_GPUTexture* make_texture(SDL_GPUDevice* device, SDL_GPUTextureFormat format, int w, int h) {
		SDL_GPUTextureCreateInfo info{};
		info.type                 = SDL_GPU_TEXTURETYPE_2D;
		info.format               = format;
		info.usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width                = w;
		info.height               = h;
		info.layer_count_or_depth = 1;
		info.num_levels           = 1;
		return SDL_CreateGPUTexture(device, &info);
	}

	SDL_GPUTexture* gpu_texture_of(SDL_Texture* tex) {
		return static_cast<SDL_GPUTexture*>(
				SDL_GetPointerProperty(SDL_GetTextureProperties(tex), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
	}

	SDL_Texture* make_target(SDL_Renderer* renderer, SDL_PixelFormat format, int w, int h) {
		SDL_Texture* tex = SDL_CreateTexture(renderer, format, SDL_TEXTUREACCESS_TARGET, std::max(w, 1), std::max(h, 1));
		if (tex && !gpu_texture_of(tex)) {
			SDL_DestroyTexture(tex);
			tex = nullptr;
		}
		return tex;
	}

	SDL_GPURenderState* make_state(
			SDL_Renderer* renderer, SDL_GPUShader* shader,
			std::initializer_list<std::pair<SDL_GPUTexture*, SDL_GPUSampler*>> textures) {
		std::vector<SDL_GPUTextureSamplerBinding> bindings;
		for (const auto& [tex, smp] : textures) {
			bindings.push_back({tex, smp});
		}
		SDL_GPURenderStateCreateInfo info{};
		info.fragment_shader      = shader;
		info.num_sampler_bindings = Sint32(bindings.size());
		info.sampler_bindings     = bindings.data();
		SDL_GPURenderState* state = SDL_CreateGPURenderState(renderer, &info);
		if (!state) {
			std::cerr << "Lighting: couldn't create render state: " << SDL_GetError() << std::endl;
		}
		return state;
	}
}    // namespace

bool Light_renderer::resize(int w, int h) {
	if (w == width && h == height && lighting_state) {
		return true;
	}
	free_textures();
	index_tex   = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8_UNORM, w, h);
	surface_tex = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, w, h);
	normal_tex  = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, w, h);
	palette_tex = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 256, 2);
	effects_tex = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8_UNORM, w, h);
	ceiling_tex = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, w, h);
	glass_tex   = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8_UNORM, w, h);
	// (The roof map, and under it the lie of the land: frame.glsl.)
	roof_tex    = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, Light_frame::roof_map_w, 3 * Light_frame::roof_map_h);
	print_tex   = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8_UNORM, Light_frame::print_map_size, Light_frame::print_map_size);
	river_tex   = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, Light_frame::river_map_size, Light_frame::river_map_size);
	SDL_GPUTransferBufferCreateInfo tinfo{};
	tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	tinfo.size  = Uint32(3 * align16(size_t(w) * h) + 3 * align16(size_t(w) * h * 4) + 256 * 2 * 4
						 + 3 * Light_frame::roof_map_bytes * Light_frame::roof_map_w * Light_frame::roof_map_h
						 + Light_frame::print_map_size * Light_frame::print_map_size
						 + 4 * Light_frame::river_map_size * Light_frame::river_map_size);
	transfer    = SDL_CreateGPUTransferBuffer(device, &tinfo);
	placeholder = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
	bool ok = index_tex && surface_tex && normal_tex && palette_tex && effects_tex && ceiling_tex && glass_tex && roof_tex && print_tex
			  && river_tex && transfer
			  && placeholder;
	for (Pass* pass :
		 {&occlusion[0], &occlusion[1], &occlusion[2], &occlusion[3], &blur[0], &blur[1], &blur[2], &blur[3], &ao, &ao_blur}) {
		pass->target = make_target(renderer, SDL_PIXELFORMAT_ABGR8888, w, h);
		ok           = ok && pass->target;
	}
	// Glow and its halo, in floating point so bright light stays bright.
	const int half_w = (w + 1) / 2, half_h = (h + 1) / 2;
	const int quarter_w = (w + 3) / 4, quarter_h = (h + 3) / 4;
	glow.target         = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, half_w, half_h);
	bloom[0].target     = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, half_w, half_h);
	bloom[1].target     = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, half_w, half_h);
	bloom[2].target     = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, quarter_w, quarter_h);
	bloom[3].target     = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, quarter_w, quarter_h);
	depth.target        = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, w, h);
	shore.target        = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, w, h);
	mask.target         = make_target(renderer, SDL_PIXELFORMAT_ABGR8888, w, h);
	ok = ok && depth.target && glow.target && shore.target && mask.target && bloom[0].target && bloom[1].target && bloom[2].target && bloom[3].target;
	for (Pass* pass : {&sea_flow, &sea_level, &sea_foam, &sea_copy, &ocean, &wake}) {
		pass->target = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, w, h);
		ok           = ok && pass->target;
	}
	wake_clear = false;
	if (!ok) {
		std::cerr << "Lighting: couldn't create textures: " << SDL_GetError() << std::endl;
		free_textures();
		return false;
	}
	SDL_SetTextureScaleMode(placeholder, SDL_SCALEMODE_NEAREST);
	SDL_SetTextureBlendMode(placeholder, SDL_BLENDMODE_NONE);

	// The trees' sheet, what's in front of them, and the scene they're
	// drawn into: what every pass below reads instead of the planes
	// themselves.
	sheet_tex[0] = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8_UNORM, Light_frame::Tree_sheet::width, Light_frame::Tree_sheet::height);
	sheet_tex[1] = make_texture(
			device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, Light_frame::Tree_sheet::width, Light_frame::Tree_sheet::height);
	sheet_tex[2] = make_texture(
			device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, Light_frame::Tree_sheet::width, Light_frame::Tree_sheet::height);
	front_tex    = make_texture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, w, h);
	sheet_stale  = true;
	ok           = ok && sheet_tex[0] && sheet_tex[1] && sheet_tex[2] && front_tex;
	SDL_GPUTexture* const planes[3] = {index_tex, surface_tex, normal_tex};
	for (int i = 0; i < 3 && ok; i++) {
		scene[i]      = make_target(renderer, SDL_PIXELFORMAT_ABGR8888, w, h);
		tree_state[i] = make_state(
				renderer, tree_shader, {{planes[i], sampler}, {sheet_tex[i], sampler}, {sheet_tex[1], sampler}, {front_tex, sampler}});
		ok            = ok && scene[i] && tree_state[i];
	}
	if (ok) {
		scene_raw  = make_target(renderer, SDL_PIXELFORMAT_ABGR8888, w, h);
		scene_over = make_target(renderer, SDL_PIXELFORMAT_ABGR8888, w, h);
		halo_state = scene_raw && scene_over ? make_state(
													   renderer, tree_shader,
													   {{gpu_texture_of(scene_raw), sampler},
														{gpu_texture_of(scene_over), sampler},
														{sheet_tex[1], sampler},
														{front_tex, sampler}})
											 : nullptr;
		over_state = make_state(
				renderer, tree_shader, {{index_tex, sampler}, {sheet_tex[0], sampler}, {sheet_tex[1], sampler}, {front_tex, sampler}});
		ok         = scene_raw && scene_over && halo_state && over_state;
	}
	if (!ok) {
		std::cerr << "Lighting: couldn't create the trees' textures: " << SDL_GetError() << std::endl;
		free_textures();
		return false;
	}
	SDL_GPUTexture* const scene_index   = gpu_texture_of(scene[0]);
	SDL_GPUTexture* const scene_surface = gpu_texture_of(scene[1]);
	SDL_GPUTexture* const scene_normal  = gpu_texture_of(scene[2]);

	for (int i = 0; i < shadow_passes; i++) {
		occlusion[i].state = make_state(
				renderer, occlusion_shader,
				{{scene_surface, sampler}, {scene_normal, sampler}, {ceiling_tex, sampler}, {roof_tex, sampler}, {scene_index, sampler}});
		blur[i].state      = make_state(
                renderer, blur_shader,
                {{gpu_texture_of(occlusion[i].target), sampler},
				 {scene_surface, sampler},
				 {scene_normal, sampler},
				 {scene_index, sampler}});
		ok = ok && occlusion[i].state && blur[i].state;
	}
	// Ambient occlusion over a few tiles, blurred the same way.
	ao.state = make_state(
			renderer, ao_shader,
			{{scene_surface, sampler}, {scene_normal, sampler}, {ceiling_tex, sampler}, {roof_tex, sampler}, {scene_index, sampler}});
	ao_blur.state = make_state(
			renderer, blur_shader,
			{{gpu_texture_of(ao.target), sampler}, {scene_surface, sampler}, {scene_normal, sampler}, {scene_index, sampler}});
	ok = ok && ao.state && ao_blur.state;
	glow.state = make_state(
			renderer, glow_shader,
			{{scene_index, sampler},
			 {scene_surface, sampler},
			 {scene_normal, sampler},
			 {palette_tex, sampler},
			 {effects_tex, sampler},
			 {gpu_texture_of(mask.target), sampler}});
	mask.state = make_state(
			renderer, mask_shader, {{scene_surface, sampler}, {scene_index, sampler}, {palette_tex, sampler}});
	shore.state = make_state(renderer, shore_shader, {{gpu_texture_of(mask.target), sampler}});
	depth.state = make_state(renderer, depth_shader, {{roof_tex, linear_sampler}});
	ok          = ok && mask.state && shore.state && depth.state;
	sea_flow.state = make_state(
			renderer, sea_flow_shader,
			{{gpu_texture_of(sea_level.target), sampler},
			 {scene_surface, sampler},
			 {gpu_texture_of(mask.target), sampler},
			 {gpu_texture_of(shore.target), sampler}});
	sea_level.state = make_state(
			renderer, sea_level_shader,
			{{gpu_texture_of(sea_flow.target), sampler},
			 {scene_surface, sampler},
			 {gpu_texture_of(mask.target), sampler},
			 {gpu_texture_of(shore.target), sampler}});
	sea_foam.state  = make_state(
            renderer, sea_foam_shader,
            {{gpu_texture_of(sea_copy.target), sampler},
			 {gpu_texture_of(sea_level.target), sampler},
			 {scene_surface, sampler},
			 {gpu_texture_of(mask.target), sampler},
			 {gpu_texture_of(shore.target), sampler},
			 {gpu_texture_of(ocean.target), sampler},
			 {gpu_texture_of(wake.target), sampler}});
	sea_copy.state = make_state(
			renderer, sea_foam_shader,
			{{gpu_texture_of(sea_foam.target), sampler},
			 {gpu_texture_of(sea_level.target), sampler},
			 {scene_surface, sampler},
			 {gpu_texture_of(mask.target), sampler},
			 {gpu_texture_of(shore.target), sampler},
			 {gpu_texture_of(ocean.target), sampler},
			 {gpu_texture_of(wake.target), sampler}});
	ocean.state = make_state(renderer, ocean_shader, {});
	wake.state  = make_state(renderer, wake_shader, {});
	ok = ok && sea_flow.state && sea_level.state && sea_foam.state && sea_copy.state && ocean.state && wake.state;
	// Each bloom pass reads the one before it (the first reads the glow).
	SDL_Texture* source = glow.target;
	for (Pass& pass : bloom) {
		pass.state = make_state(renderer, bloom_shader, {{gpu_texture_of(source), linear_sampler}});
		ok         = ok && pass.state;
		source     = pass.target;
	}
	lighting_state = make_state(
			renderer, lighting_shader,
			{{scene_index, sampler},
			 {scene_surface, sampler},
			 {scene_normal, sampler},
			 {palette_tex, sampler},
			 {gpu_texture_of(blur[0].target), sampler},
			 {gpu_texture_of(blur[1].target), sampler},
			 {gpu_texture_of(blur[2].target), sampler},
			 {gpu_texture_of(blur[3].target), sampler},
			 {effects_tex, sampler},
			 {gpu_texture_of(mask.target), sampler},
			 {glass_tex, sampler},
			 {ceiling_tex, sampler},
			 {roof_tex, sampler},
			 {print_tex, sampler},
			 {gpu_texture_of(ao_blur.target), sampler}});
	if (!ok || !glow.state || !lighting_state) {
		free_textures();
		return false;
	}
	width  = w;
	height = h;
	return true;
}

/*
 *  The lit image is drawn at screen size before post.frag finishes it.
 */
bool Light_renderer::resize_output(int w, int h) {
	SDL_GPUTexture* const scene_index   = gpu_texture_of(scene[0]);
	SDL_GPUTexture* const scene_surface = gpu_texture_of(scene[1]);
	if (w == out_width && h == out_height && post_state) {
		return true;
	}
	for (SDL_GPURenderState** state : {&water_state, &air_state, &post_state, &crt_state}) {
		if (*state) {
			SDL_DestroyGPURenderState(*state);
			*state = nullptr;
		}
	}
	for (SDL_Texture** tex : {&lit, &wet}) {
		if (*tex) {
			SDL_DestroyTexture(*tex);
		}
		*tex = make_target(renderer, SDL_PIXELFORMAT_RGBA64_FLOAT, w, h);
	}
	if (crt_src) {
		SDL_DestroyTexture(crt_src);
	}
	crt_src = make_target(renderer, SDL_PIXELFORMAT_ABGR8888, w, h);
	if (crt_src) {
		SDL_SetTextureScaleMode(crt_src, SDL_SCALEMODE_LINEAR);
		SDL_SetTextureBlendMode(crt_src, SDL_BLENDMODE_NONE);
		crt_state = make_state(renderer, crt_shader, {});
	}
	if (lit && wet) {
		water_state = make_state(
				renderer, water_shader,
				{{scene_surface, sampler},
				 {scene_index, sampler},
				 {palette_tex, sampler},
				 {gpu_texture_of(shore.target), linear_sampler},
				 {gpu_texture_of(mask.target), sampler},
				 {ceiling_tex, sampler},
				 {roof_tex, sampler},
				 {river_tex, linear_sampler},
				 {gpu_texture_of(sea_level.target), linear_sampler},
				 {gpu_texture_of(sea_copy.target), linear_sampler},
				 {gpu_texture_of(ocean.target), linear_sampler},
				 {gpu_texture_of(wake.target), linear_sampler}});
		air_state = make_state(
				renderer, air_shader,
				{{scene_surface, sampler},
				 {effects_tex, sampler},
				 {palette_tex, sampler},
				 {gpu_texture_of(blur[0].target), sampler},
				 {gpu_texture_of(blur[1].target), sampler},
				 {gpu_texture_of(blur[2].target), sampler},
				 {gpu_texture_of(blur[3].target), sampler},
				 {scene_index, sampler},
				 {gpu_texture_of(mask.target), sampler},
				 {roof_tex, sampler}});
		post_state = make_post_state();
	}
	if (!water_state || !air_state || !post_state) {
		std::cerr << "Lighting: couldn't create screen-size textures: " << SDL_GetError() << std::endl;
		out_width = out_height = 0;
		return false;
	}
	for (SDL_Texture* tex : {lit, wet}) {
		SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
		SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
	}
	out_width  = w;
	out_height = h;
	return true;
}

SDL_GPURenderState* Light_renderer::make_post_state() {
	SDL_GPUTexture* const scene_surface = gpu_texture_of(scene[1]);
	return make_state(
			renderer, post_shader,
			{{gpu_texture_of(bloom[1].target), linear_sampler},
			 {gpu_texture_of(bloom[3].target), linear_sampler},
			 {scene_surface, sampler},
			 {lut_tex, lut_nearest ? sampler : linear_sampler},
			 {roof_tex, linear_sampler},
			 {gpu_texture_of(depth.target), linear_sampler}});
}

/*
 *  The look's table as a 3D texture, trilinearly sampled (post.frag), or
 *  nearest-neighbour when the file asks (Color_lut::nearest: a table that
 *  quantises).  A file that can't be read is reported and leaves the image
 *  as it is.
 */
bool Light_renderer::load_lut(const std::string& name) {
	Color_lut         lut;
	const std::string path = Light_frame::lut_path(name);
	lut_ok                 = false;
	if (path.empty()) {
		lut = Color_lut::identity(2);
	} else if (lut.load(path)) {
		lut_ok = true;
		std::cout << "Lighting: look '" << name << "', " << lut.size << " points" << (lut.nearest ? ", nearest" : "")
				  << (lut.title.empty() ? "" : ": " + lut.title) << std::endl;
	} else {
		std::cerr << "Lighting: look '" << name << "' not used: " << lut.error << std::endl;
		lut = Color_lut::identity(2);
	}
	lut_loaded = name;
	// 16 bits a channel keep gentle gradients smooth; 8 where the driver
	// can't sample that.
	SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
	if (!SDL_GPUTextureSupportsFormat(device, format, SDL_GPU_TEXTURETYPE_3D, SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
		format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
	}
	const size_t             texels = size_t(lut.size) * lut.size * lut.size;
	const size_t             bytes  = texels * (format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM ? 8 : 4);
	SDL_GPUTextureCreateInfo info{};
	info.type                 = SDL_GPU_TEXTURETYPE_3D;
	info.format               = format;
	info.usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER;
	info.width                = lut.size;
	info.height               = lut.size;
	info.layer_count_or_depth = lut.size;
	info.num_levels           = 1;
	SDL_GPUTexture* tex = SDL_CreateGPUTexture(device, &info);
	SDL_GPUTransferBufferCreateInfo tinfo{};
	tinfo.usage                   = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	tinfo.size                    = Uint32(bytes);
	SDL_GPUTransferBuffer* buffer = tex ? SDL_CreateGPUTransferBuffer(device, &tinfo) : nullptr;
	void*                  dst    = buffer ? SDL_MapGPUTransferBuffer(device, buffer, false) : nullptr;
	if (!dst) {
		std::cerr << "Lighting: couldn't make the look's texture: " << SDL_GetError() << std::endl;
		if (buffer) {
			SDL_ReleaseGPUTransferBuffer(device, buffer);
		}
		if (tex) {
			SDL_ReleaseGPUTexture(device, tex);
		}
		return false;
	}
	if (format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM) {
		std::memcpy(dst, lut.rgba.data(), bytes);
	} else {
		auto* d = static_cast<uint8*>(dst);
		for (size_t i = 0; i < texels * 4; i++) {
			d[i] = uint8(lut.rgba[i] >> 8);
		}
	}
	SDL_UnmapGPUTransferBuffer(device, buffer);
	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
	if (cmd) {
		SDL_GPUCopyPass*           pass = SDL_BeginGPUCopyPass(cmd);
		SDL_GPUTextureTransferInfo src{};
		SDL_GPUTextureRegion       region{};
		src.transfer_buffer = buffer;
		src.pixels_per_row  = lut.size;
		src.rows_per_layer  = lut.size;
		region.texture      = tex;
		region.w = region.h = region.d = lut.size;
		SDL_UploadToGPUTexture(pass, &src, &region, false);
		SDL_EndGPUCopyPass(pass);
		SDL_SubmitGPUCommandBuffer(cmd);
	}
	SDL_ReleaseGPUTransferBuffer(device, buffer);    // (Freed once the upload's done.)
	// The post pass binds the table, so it needs its state made again.
	SDL_GPUTexture* old = lut_tex;
	lut_tex             = tex;
	lut_size            = lut.size;
	lut_nearest         = lut.nearest;
	if (post_state) {
		SDL_DestroyGPURenderState(post_state);
		post_state = make_post_state();
	}
	if (old) {
		SDL_ReleaseGPUTexture(device, old);
	}
	return cmd != nullptr;
}

bool Light_renderer::upload(
		const SDL_Surface* surface, const uint32* surface_plane, const uint32* normal_plane, const uint32* ceiling_plane,
		const unsigned char* effects, const unsigned char* glass, const unsigned char* albedo, const unsigned char* live,
		const unsigned char* roofs, const unsigned char* heights, const unsigned char* desert, bool raised, const uint16* leaves, const Light_frame::Woodland* woodland,
		const unsigned char* prints,
		const unsigned char* rivers) {
	const size_t index_size = align16(size_t(width) * height);
	const size_t plane_size = align16(size_t(width) * height * 4);
	auto*        dst        = static_cast<uint8*>(SDL_MapGPUTransferBuffer(device, transfer, true));
	if (!dst) {
		return false;
	}
	const auto* pixels = static_cast<const uint8*>(surface->pixels);
	for (int y = 0; y < height; y++) {
		std::memcpy(dst + size_t(y) * width, pixels + size_t(y) * surface->pitch, width);
	}
	// The planes' rows are as many pixels long as the surface's are bytes.
	uint8* plane_dst[2] = {dst + index_size, dst + index_size + plane_size};
	for (int y = 0; y < height; y++) {
		std::memcpy(plane_dst[0] + size_t(y) * width * 4, surface_plane + size_t(y) * surface->pitch, size_t(width) * 4);
		std::memcpy(plane_dst[1] + size_t(y) * width * 4, normal_plane + size_t(y) * surface->pitch, size_t(width) * 4);
	}
	uint8* fdst = dst + index_size + 2 * plane_size;
	for (int y = 0; y < height; y++) {
		std::memcpy(fdst + size_t(y) * width, effects + size_t(y) * surface->pitch, width);
	}
	uint8* cdst = fdst + index_size;
	for (int y = 0; y < height; y++) {
		std::memcpy(cdst + size_t(y) * width * 4, ceiling_plane + size_t(y) * surface->pitch, size_t(width) * 4);
	}
	uint8* gldst = cdst + plane_size;
	for (int y = 0; y < height; y++) {
		std::memcpy(gldst + size_t(y) * width, glass + size_t(y) * surface->pitch, width);
	}
	uint8* pdst = gldst + index_size;
	for (int i = 0; i < 256; i++) {
		for (int c = 0; c < 3; c++) {
			pdst[i * 4 + c]         = albedo[i * 3 + c];
			pdst[(256 + i) * 4 + c] = live[i * 3 + c];
		}
		pdst[i * 4 + 3]         = 255;
		pdst[(256 + i) * 4 + 3] = 255;
	}
	uint8* rdst = pdst + 256 * 2 * 4;
	if (roofs) {
		std::memcpy(rdst, roofs, Light_frame::roof_map_bytes * Light_frame::roof_map_w * Light_frame::roof_map_h);
	} else {
		std::memset(rdst, 255, Light_frame::roof_map_bytes * Light_frame::roof_map_w * Light_frame::roof_map_h);
		for (int i = 0; i < Light_frame::roof_map_w * Light_frame::roof_map_h; i++) {
			rdst[i * Light_frame::roof_map_bytes + 2] = rdst[i * Light_frame::roof_map_bytes + 3] = 0;    // (Nothing solid.)
		}
	}
	// The lie of the land under it, a texel (red) for each tile corner.
	uint8* hdst = rdst + Light_frame::roof_map_bytes * Light_frame::roof_map_w * Light_frame::roof_map_h;
	std::memset(hdst, 0, size_t(Light_frame::roof_map_bytes) * Light_frame::roof_map_w * Light_frame::roof_map_h);
	if (heights) {
		for (int i = 0; i < Light_frame::roof_map_w * Light_frame::roof_map_h; i++) {
			hdst[i * Light_frame::roof_map_bytes] = heights[i];
			hdst[i * Light_frame::roof_map_bytes + 1] = desert ? desert[i] : 0;
		}
		hdst[1] = raised ? 255 : 0;    // (Green, in the first: the land drawn raised.)
	}
	if (leaves) {    // (Blue and alpha: the lifts that are only leaves.)
		for (int i = 0; i < Light_frame::roof_map_w * Light_frame::roof_map_h; i++) {
			hdst[i * Light_frame::roof_map_bytes + 2] = uint8(leaves[i] & 0xff);
			hdst[i * Light_frame::roof_map_bytes + 3] = uint8(leaves[i] >> 8);
		}
	}
	constexpr size_t map_size = Light_frame::roof_map_bytes * Light_frame::roof_map_w * Light_frame::roof_map_h;
	static_assert(sizeof(Light_frame::Woodland) == Light_frame::roof_map_bytes);
	uint8* wdst = hdst + map_size;
	if (woodland) {
		std::memcpy(wdst, woodland, map_size);
	} else {
		std::memset(wdst, 0, map_size);
	}
	uint8*       mdst       = wdst + map_size;
	const size_t print_size = size_t(Light_frame::print_map_size) * Light_frame::print_map_size;
	if (prints) {
		std::memcpy(mdst, prints, print_size);
	} else {
		std::memset(mdst, 0, print_size);
	}
	const size_t river_size = 4 * Light_frame::river_map_size * Light_frame::river_map_size;
	if (rivers) {
		std::memcpy(mdst + print_size, rivers, river_size);
	} else {
		std::memset(mdst + print_size, 0, river_size);
	}
	SDL_UnmapGPUTransferBuffer(device, transfer);

	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
	if (!cmd) {
		return false;
	}
	SDL_GPUCopyPass*           pass = SDL_BeginGPUCopyPass(cmd);
	SDL_GPUTextureTransferInfo src{};
	SDL_GPUTextureRegion       region{};
	src.transfer_buffer = transfer;
	src.pixels_per_row  = width;
	src.rows_per_layer  = height;
	region.w            = width;
	region.h            = height;
	region.d            = 1;
	region.texture      = index_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset     = Uint32(index_size);
	region.texture = surface_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset     = Uint32(index_size + plane_size);
	region.texture = normal_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset     = Uint32(index_size + 2 * plane_size);
	region.texture = effects_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset     = Uint32(2 * index_size + 2 * plane_size);
	region.texture = ceiling_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset     = Uint32(2 * index_size + 3 * plane_size);
	region.texture = glass_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset         = Uint32(3 * index_size + 3 * plane_size);
	src.pixels_per_row = 256;
	src.rows_per_layer = 2;
	region.w           = 256;
	region.h           = 2;
	region.texture     = palette_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset         = Uint32(3 * index_size + 3 * plane_size + 256 * 2 * 4);
	src.pixels_per_row = Light_frame::roof_map_w;
	src.rows_per_layer = 3 * Light_frame::roof_map_h;
	region.w           = Light_frame::roof_map_w;
	region.h           = 3 * Light_frame::roof_map_h;
	region.texture     = roof_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset += Uint32(3 * Light_frame::roof_map_bytes * Light_frame::roof_map_w * Light_frame::roof_map_h);
	src.pixels_per_row = Light_frame::print_map_size;
	src.rows_per_layer = Light_frame::print_map_size;
	region.w           = Light_frame::print_map_size;
	region.h           = Light_frame::print_map_size;
	region.texture     = print_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	src.offset += Uint32(print_size);
	src.pixels_per_row = Light_frame::river_map_size;
	src.rows_per_layer = Light_frame::river_map_size;
	region.w = region.h = Light_frame::river_map_size;
	region.texture = river_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	SDL_EndGPUCopyPass(pass);
	return SDL_SubmitGPUCommandBuffer(cmd);
}

// Render a pass over the whole of its target with the current uniforms.
void Light_renderer::set_uniforms(SDL_GPURenderState* state) {
	for (Uint32 i = 0; i < 4; i++) {
		SDL_SetGPURenderStateFragmentUniforms(
				state, i, uniforms.data() + block_starts[i], Uint32(block_starts[i + 1] - block_starts[i]));
	}
}

void Light_renderer::run_pass(Pass& pass) {
	set_uniforms(pass.state);
	SDL_SetRenderTarget(renderer, pass.target);
	SDL_SetGPURenderState(renderer, pass.state);
	SDL_RenderTexture(renderer, placeholder, nullptr, nullptr);
}

/*
 *  The trees drawn apart from the picture (treelayer.h): send what's new
 *  on their sheet, and the plane that says which of them each pixel of the
 *  picture is in front of.
 */

bool Light_renderer::upload_trees(const SDL_Surface* surface, const uint32* tree_front, const Light_frame& frame) {
	const Light_frame::Tree_sheet& sheet = frame.tree_sheet;
	trees_drawn                          = false;
	if (!tree_front || !sheet.index || !sheet.surface || !sheet.normal) {
		sheet.fresh.clear();
		sheet_stale = true;    // (When there are trees again, all of them.)
		return true;
	}
	// What to send of the sheet: after it was made anew, every tree's part.
	// (With the clear pixels round it, as when a tree's first painted: the
	// card's copy starts out as anything, and sent without them a tree had
	// a thin dark line down each side, where its mesh reads the column
	// beside it.)
	std::vector<std::array<int, 4>> parts;
	if (sheet_stale) {
		constexpr int side = Light_frame::Tree_sheet::side;
		for (const Light_frame::Tree_sprite& t : sheet.sprites) {
			parts.push_back({t.ax - side, t.ay - 1, t.w + 2 * side, t.h + 2});
		}
	} else {
		parts = sheet.fresh;
	}
	sheet.fresh.clear();
	sheet_stale        = false;
	const size_t front = align16(size_t(width) * height * 4);
	size_t       need  = front;
	for (const auto& r : parts) {
		need += align16(size_t(r[2]) * r[3]) + 2 * align16(size_t(r[2]) * r[3] * 4);
	}
	if (need > tree_transfer_size) {
		if (tree_transfer) {
			SDL_ReleaseGPUTransferBuffer(device, tree_transfer);
		}
		SDL_GPUTransferBufferCreateInfo tinfo{};
		tinfo.usage        = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		tinfo.size         = Uint32(need + need / 2);
		tree_transfer      = SDL_CreateGPUTransferBuffer(device, &tinfo);
		tree_transfer_size = tree_transfer ? tinfo.size : 0;
	}
	if (!tree_transfer) {
		return false;
	}
	auto* dst = static_cast<uint8*>(SDL_MapGPUTransferBuffer(device, tree_transfer, true));
	if (!dst) {
		return false;
	}
	for (int y = 0; y < height; y++) {
		std::memcpy(dst + size_t(y) * width * 4, tree_front + size_t(y) * surface->pitch, size_t(width) * 4);
	}
	size_t          at = front;
	constexpr int   sw = Light_frame::Tree_sheet::width;
	for (const auto& r : parts) {
		const size_t n = size_t(r[2]) * r[3];
		for (int y = 0; y < r[3]; y++) {
			const size_t from = size_t(r[1] + y) * sw + r[0];
			std::memcpy(dst + at + size_t(y) * r[2], sheet.index + from, r[2]);
			std::memcpy(dst + at + align16(n) + size_t(y) * r[2] * 4, sheet.surface + from, size_t(r[2]) * 4);
			std::memcpy(dst + at + align16(n) + align16(n * 4) + size_t(y) * r[2] * 4, sheet.normal + from, size_t(r[2]) * 4);
		}
		at += align16(n) + 2 * align16(n * 4);
	}
	SDL_UnmapGPUTransferBuffer(device, tree_transfer);

	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
	if (!cmd) {
		return false;
	}
	SDL_GPUCopyPass*           pass = SDL_BeginGPUCopyPass(cmd);
	SDL_GPUTextureTransferInfo src{};
	SDL_GPUTextureRegion       region{};
	src.transfer_buffer = tree_transfer;
	src.pixels_per_row  = width;
	src.rows_per_layer  = height;
	region.w            = width;
	region.h            = height;
	region.d            = 1;
	region.texture      = front_tex;
	SDL_UploadToGPUTexture(pass, &src, &region, true);
	at = front;
	for (const auto& r : parts) {
		const size_t n     = size_t(r[2]) * r[3];
		src.pixels_per_row = r[2];
		src.rows_per_layer = r[3];
		region.x           = r[0];
		region.y           = r[1];
		region.w           = r[2];
		region.h           = r[3];
		src.offset         = Uint32(at);
		region.texture     = sheet_tex[0];
		SDL_UploadToGPUTexture(pass, &src, &region, false);
		src.offset     = Uint32(at + align16(n));
		region.texture = sheet_tex[1];
		SDL_UploadToGPUTexture(pass, &src, &region, false);
		src.offset     = Uint32(at + align16(n) + align16(n * 4));
		region.texture = sheet_tex[2];
		SDL_UploadToGPUTexture(pass, &src, &region, false);
		at += align16(n) + 2 * align16(n * 4);
	}
	SDL_EndGPUCopyPass(pass);
	trees_drawn = SDL_SubmitGPUCommandBuffer(cmd);
	return trees_drawn;
}

namespace {
	// (As frame.glsl's, so the trees lean when the gusts that toss their
	// leaves come over them.)
	float fract_of(float v) {
		return v - std::floor(v);
	}

	float hash12(float x, float y) {
		float p3x = fract_of(x * 0.1031f);
		float p3y = fract_of(y * 0.1031f);
		float p3z = fract_of(x * 0.1031f);
		const float d = p3x * (p3y + 33.33f) + p3y * (p3z + 33.33f) + p3z * (p3x + 33.33f);
		p3x += d;
		p3y += d;
		p3z += d;
		return fract_of((p3x + p3y) * p3z);
	}

	float noise2(float x, float y) {
		const float ix = std::floor(x);
		const float iy = std::floor(y);
		float       fx = x - ix;
		float       fy = y - iy;
		fx             = fx * fx * (3.0f - 2.0f * fx);
		fy             = fy * fy * (3.0f - 2.0f * fy);
		const float a  = hash12(ix, iy);
		const float b  = hash12(ix + 1, iy);
		const float c  = hash12(ix, iy + 1);
		const float d  = hash12(ix + 1, iy + 1);
		return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
	}

	float fbm2(float x, float y) {
		float sum = 0;
		float amp = 0.5f;
		for (int i = 0; i < 4; i++) {
			sum += amp * noise2(x, y);
			x *= 2.03f;
			y *= 2.03f;
			amp *= 0.5f;
		}
		return sum;
	}

	float smooth_step(float a, float b, float v) {
		const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}
}    // namespace

/*
 *  Make the scene the shaders read: each plane of the picture, with the
 *  trees drawn into it from their sheet (tree.frag), every one a mesh bent
 *  by the wind.
 *
 *  A tree bends in its trunk, from the foot up, and its crown rides on
 *  that, whole: it leans with the wind, further as a gust comes over it,
 *  and rocks slowly back and forth about that (big trees: some eight
 *  seconds there and back).  Across the screen, each row of it whole.  The wind
 *  is frame.glsl's, so the trees lean as the gusts that toss their leaves
 *  pass (lighting.frag) and with the grass.
 *
 *  The planes are the game's own pixels, so here a tree moves by whole
 *  pixels of the art; lighting.frag draws it the part of a pixel further
 *  that's left (tree.frag), so it moves smoothly.
 */

void Light_renderer::compose_scene(const Light_frame& frame, int origin_x, int origin_y, float time, float gale, float gale_drift) {
	tree_verts.clear();
	tree_indices.clear();
	const Light_frame::Tree_sheet& sheet = frame.tree_sheet;
	sheet.bent.clear();
	if (trees_drawn && !sheet.sprites.empty()) {
		// (wind() and wind_travel() of frame.glsl.)
		const float breeze = 2.0f + 1.2f * std::sin(time * 0.07f) + 0.6f * std::sin(time * 0.23f + 1.3f);
		const float blow   = std::max(frame.tree_wind, gale);
		const float travel = 2.0f * time - 1.2f / 0.07f * std::cos(time * 0.07f) - 0.6f / 0.23f * std::cos(time * 0.23f + 1.3f)
							 + 4.0f * gale_drift;
		const float wdx    = 0.95f / std::hypot(0.95f, 0.3f);
		const float wdy    = -0.3f / std::hypot(0.95f, 0.3f);
		const float still  = frame.classic() ? 0.0f : sheet.sway;
		const float limit  = float(Light_frame::Tree_sheet::reach) - 0.5f;    // (Less the mesh's slack.)
		std::ofstream dump;
		if (!sheet.dump_mesh.empty()) {
			dump.open(sheet.dump_mesh);
			sheet.dump_mesh.clear();
		}
		constexpr int cell = 6;
		for (const Light_frame::Tree_sprite& t : sheet.sprites) {
			// Where it stands in the world (as lighting.frag's Pw).
			const float px     = float(t.x) + t.foot_x + t.z + frame.world_x;
			const float py     = float(t.y) + t.foot_y + t.z + frame.world_y;
			// (The gusts come on gently: a big tree is slow to answer.)
			const float gust   = smooth_step(0.25f, 0.75f, fbm2(px * 0.02f - wdx * travel * 0.06f, py * 0.02f - wdy * travel * 0.06f));
			const float own    = hash12(std::floor(px), std::floor(py));    // (Each tree a little different.)
			const float along  = px * wdx + py * wdy;
			// How hard it blows: the breeze as it rises and falls, and what
			// the weather adds, rain, a storm or a gale (Light_frame's
			// tree_wind).  In a breeze a tree's top goes two or three texels
			// and back; in a storm it's bent well over and thrown about.
			const float wind   = 3.6f * std::clamp(breeze / 3.2f, 0.3f, 1.2f) + 4.2f * blow;
			const float rock   = std::sin(time * 0.75f * (0.9f + 0.2f * own) - along * 0.03f + own * 2.0f);
			const float slow   = std::sin(time * 0.31f + own * 6.283f);
			// (Buffeted, in hard weather: quicker, on top of the slow sway.)
			const float buffet = blow * std::sin(time * 1.9f * (0.9f + 0.2f * own) - along * 0.05f + own * 9.0f);
			const float size   = std::clamp(t.height / 36.0f, 0.35f, 1.15f);    // (Tall ones sway further.)
			// (A dead tree, bare of leaves and needles, gives the wind
			// little to push on: it hardly moves.)
			// In a breeze it rocks to and fro about upright; the harder it
			// blows the more it's held over, downwind, and shakes there: a
			// tree that swung as far back into a storm as with it looked
			// like a metronome.
			const float lean   = still * t.limber * size * wind
								 * (0.5f + 0.5f * blow + 0.6f * gust + (0.8f - 0.3f * blow) * rock + 0.3f * slow + 0.35f * buffet);
			const float across = still * t.limber * size * wind * 0.3f * std::sin(time * 0.52f + own * 12.0f);
			// As far as it can go (the limit) it comes up to gently, not
			// against a stop.
			// Push low branches away from a passing walker. Measure to a
			// short trailing segment so the leaves settle behind the feet.
			float push = 0;
			if (still > 0 && frame.on(Light_frame::Fx_footsteps)) {
				const float reach = std::clamp(0.53f * t.w, 11.5f, 15.0f);
				for (const Walker& w : frame.walkers) {
					if ((w.ground != Walker::Dry && w.ground != Walker::Dusty) || std::abs(w.z - t.z) > 5) {
						continue;
					}
					const float dx = t.x + t.foot_x + t.z - w.x;
					const float dy = t.y + t.foot_y + t.z - w.y;
					const float speed2 = w.vx * w.vx + w.vy * w.vy;
					if (speed2 < 0.1f || std::abs(dx) > reach + w.radius + 12 || std::abs(dy) > reach + w.radius + 12) {
						continue;
					}
					const float ago = std::clamp(-(dx * w.vx + dy * w.vy) / speed2, 0.0f, 0.18f);
					const float side = dx + ago * w.vx;
					const float dist = std::hypot(side, dy + ago * w.vy);
					const float touch = 1 - smooth_step(w.radius + 2.0f, reach + w.radius, dist);
					push += touch * smooth_step(0.0f, 49.0f, speed2) * std::clamp(side * 0.28f + w.vx * 0.09f, -1.0f, 1.0f);
				}
			}
			// The crown of a tall tree stays in the wind. Its low
			// branches give slightly, while a shrub bends as a whole.
			const float brush = 3.8f * still * t.limber * std::clamp(push, -1.0f, 1.0f);
			const float tall = smooth_step(14.0f, 26.0f, t.height);
			const float want = wdx * lean - wdy * across + brush * (1 - tall);
			const float top    = want / std::sqrt(1.0f + (want / limit) * (want / limit));
			// (A texel wider than the tree to each side: where its edge
			// laps over the texel next to it, tree.frag.  The sheet's
			// clear that far round each tree.)
			const int   nx     = (t.w + 2 + cell - 1) / cell;
			const int   ny     = (t.h + cell - 1) / cell;
			const int   first  = int(tree_verts.size());
			if (dump) {    // (Each tree: where, its cells, then every corner: at rest x y, moved by.)
				dump << "tree " << t.x << " " << t.y << " " << t.w << " " << t.h << " " << nx << " " << ny << " " << t.foot_x << " "
					 << t.foot_y << " " << t.height << " " << t.limber << "\n";
			}
			// (For what flies up out of it, or comes down into it.)
			sheet.bent.push_back(std::clamp(sheet.held ? sheet.hold : top, -limit, limit));
			// (Its bit goes in the vertices' colour, for tree.frag.  Added
			// to the sheet's coordinate as a big number it left the part
			// of a texel too coarse, a 64th with the last bits, and what
			// the card made of it between the vertices coarser still: a
			// crown close to half a texel off found the texel to this
			// side for some of its pixels and the one to that side for
			// others.  A grove of forty trees shimmered at every step;
			// a few cypresses, with the first bits, didn't.)
			// (In blue, its place in the order they're drawn in: a tree
			// next to one in front of it keeps to its own texels there.)
			const SDL_FColor code{float(t.bit + 1) / 64.0f, 0.0f, float(std::min(int(sheet.bent.size()), 255)) / 255.0f, 1.0f};
			for (int j = 0; j <= ny; j++) {
				for (int i = 0; i <= nx; i++) {
					const float u = float(std::min(i * cell - 1, t.w + 1));
					const float v = float(std::min(j * cell, t.h));
					// How high up the tree this is: by its rows on the
					// screen, so a row leans whole.  (By its height in the
					// world, up the screen and to the left (gbuffer.h),
					// the texels of one row leant by different amounts:
					// where that came to a whole texel's difference a
					// texel of the art was left out or drawn twice, all
					// along a slanting line, and those lines moved up and
					// down through the lower leaves as the tree swayed,
					// their shadows with them.  Thick with trees, the
					// wood crawled.)
					const float k  = std::clamp((t.foot_y + t.low - v) / t.top, 0.0f, 1.0f);
					// It bends from the foot up through the trunk and the
					// lower crown, most in the middle of that, and the top
					// of the crown moves whole.  (All of the bend in the few
					// rows above the foot, as it was, is a kink there once
					// the top goes more than a texel or two.)
					// A fir, or a bushy tree, has leaves down to the ground,
					// in front of its foot as well: bent from the foot up
					// like the others, its lowest boughs stood still and
					// all above them slid to and fro, a tree snapped off
					// above the ground.  It leans from its lowest boughs,
					// further and further up to its tip, like a rod.
					const float trunk = smooth_step(0.02f, 0.8f, k);
					const float b     = trunk + (std::pow(k, 1.6f) - trunk) * t.skirt;
					// (Across the screen only: up and down it, rows would
					// be left out or drawn twice the same way.)
					const float branch = smooth_step(0.0f, 5.0f, k * t.top) * (1 - smooth_step(6.0f, 16.0f, k * t.top));
					float dx = b * top + branch * brush * tall * t.skirt * 0.66f;
					if (sheet.held) {
						dx = b * sheet.hold;
					}
					dx = std::clamp(dx, -limit, limit);
					if (dump) {
						dump << float(t.x) + u << " " << float(t.y) + v << " " << dx << "\n";
					}
					// Moved by whole texels here; the part of a texel left
					// over goes with the sheet's coordinates, for
					// lighting.frag to draw it by (tree.frag).  Which
					// texel is decided here, once, and not for each pixel
					// as it falls: half a texel off, the pixels of one
					// tree chose differently, row by row, and a ripple
					// ran through it.
					const float rx = std::floor(dx + 0.5f);
					SDL_Vertex  vert{};
					vert.position.x  = float(t.x + origin_x) + u + rx;
					vert.position.y  = float(t.y + origin_y) + v;
					vert.color       = code;
					vert.tex_coord.x = float(t.ax) + u - std::clamp(dx - rx, -0.49f, 0.49f);
					vert.tex_coord.y = float(t.ay) + v;
					tree_verts.push_back(vert);
				}
			}
			for (int j = 0; j < ny; j++) {
				for (int i = 0; i < nx; i++) {
					const int a = first + j * (nx + 1) + i;
					const int c = a + nx + 1;
					tree_indices.insert(tree_indices.end(), {a, a + 1, c, a + 1, c + 1, c});
				}
			}
		}
	}
	auto&       u    = *reinterpret_cast<Frame_uniforms*>(uniforms.data());
	const float pass = u.pass[0];
	for (int i = 0; i < 3; i++) {
		u.pass[0] = float(i);    // (Which plane: tree.frag.)
		set_uniforms(tree_state[i]);
		// (The pixels' plane goes through a second step, below.)
		SDL_SetRenderTarget(renderer, i == 0 && !tree_indices.empty() ? scene_raw : scene[i]);
		SDL_SetGPURenderState(renderer, tree_state[i]);
		SDL_RenderTexture(renderer, placeholder, nullptr, nullptr);
		if (!tree_indices.empty()) {
			SDL_RenderGeometry(
					renderer, placeholder, tree_verts.data(), int(tree_verts.size()), tree_indices.data(), int(tree_indices.size()));
		}
	}
	if (!tree_indices.empty()) {
		// Where the trees lap over the texels beside their own, and that
		// put into the pixels' plane (tree.frag).
		u.pass[0] = 4.0f;
		set_uniforms(over_state);
		SDL_SetRenderTarget(renderer, scene_over);
		SDL_SetGPURenderState(renderer, nullptr);
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
		SDL_RenderClear(renderer);
		SDL_SetGPURenderState(renderer, over_state);
		SDL_RenderGeometry(
				renderer, placeholder, tree_verts.data(), int(tree_verts.size()), tree_indices.data(), int(tree_indices.size()));
		u.pass[0] = 3.0f;
		set_uniforms(halo_state);
		SDL_SetRenderTarget(renderer, scene[0]);
		SDL_SetGPURenderState(renderer, halo_state);
		SDL_RenderTexture(renderer, placeholder, nullptr, nullptr);
	}
	u.pass[0] = pass;
	u.pass[2] = tree_indices.empty() ? 0.0f : 1.0f;    // (Trees sway: the rays look for them, trace.glsl.)
	SDL_SetGPURenderState(renderer, nullptr);
}

bool Light_renderer::prepare(
		const SDL_Surface* surface, const uint32* surface_plane, const uint32* normal_plane, const uint32* ceiling_plane,
		const unsigned char* effects, const unsigned char* glass, const uint32* tree_front, const unsigned char* albedo,
		const unsigned char* live, const Light_frame& frame, int origin_x, int origin_y, const SDL_FRect& view) {
	if (frame.lut != lut_loaded) {
		load_lut(frame.lut);
	}
	if (!surface || !surface_plane || !normal_plane || !ceiling_plane || !effects || !glass || !resize(surface->w, surface->h)
		|| !upload(surface, surface_plane, normal_plane, ceiling_plane, effects, glass, albedo, live,
				   frame.roof_map.size() == size_t(Light_frame::roof_map_bytes * Light_frame::roof_map_w * Light_frame::roof_map_h)
						   ? frame.roof_map.data()
						   : nullptr,
				   frame.terrain_map.size() == size_t(Light_frame::roof_map_w * Light_frame::roof_map_h) ? frame.terrain_map.data()
																										  : nullptr,
				   frame.desert_map.size() == size_t(Light_frame::roof_map_w * Light_frame::roof_map_h) ? frame.desert_map.data()
																										 : nullptr,
				   frame.terrain_raised,
				   frame.leaf_map.size() == size_t(Light_frame::roof_map_w * Light_frame::roof_map_h) ? frame.leaf_map.data()
																									   : nullptr,
				   frame.woodland.size() == size_t(Light_frame::roof_map_w * Light_frame::roof_map_h) ? frame.woodland.data() : nullptr,
				   frame.print_map.size() == size_t(Light_frame::print_map_size) * Light_frame::print_map_size
						   ? frame.print_map.data()
						   : nullptr,
				   frame.river_map.size() == size_t(4 * Light_frame::river_map_size * Light_frame::river_map_size)
						   ? frame.river_map.data() : nullptr)
		|| !upload_trees(surface, tree_front, frame)) {
		return false;
	}
	auto& u          = *reinterpret_cast<Frame_uniforms*>(uniforms.data());
	u                = Frame_uniforms{};
	u.tex_size[0]    = float(width);
	u.tex_size[1]    = float(height);
	u.tex_size[2]    = float(SDL_GetTicks() - start_ticks) / 1000.0f;
	if (frame.tree_sheet.clock >= 0.0f) {
		u.tex_size[2] = frame.tree_sheet.clock;
	}
	u.tex_size[3]    = frame.classic() ? 1.0f : float(frame.view);
	u.pass[1]        = contact_strength;
	u.view_rect[0]   = view.x;
	u.view_rect[1]   = view.y;
	u.view_rect[2]   = view.w;
	u.view_rect[3]   = view.h;
	u.effects[0]     = frame.bloom;
	u.effects[1]     = frame.tilt_shift;
	u.effects[2]     = frame.vignette;
	u.look[0]        = lut_ok ? std::clamp(frame.lut_strength, 0.0f, 1.0f) : 0.0f;
	u.look[1]        = float(lut_size);
	{
		const Light_frame::Crt& t      = frame.crt;
		const float             screen = float(std::max(out_height, 1)) / 768.0f;
		u.crt[0]  = frame.crt_kind > 0 ? 1.0f : 0.0f;
		u.crt[1]  = float(t.mask);
		u.crt[2]  = t.curvature;
		u.crt[3]  = t.mask_str;
		u.crt2[0] = t.scanlines;
		u.crt2[1] = t.beam_min;
		u.crt2[2] = t.beam_max;
		u.crt2[3] = t.halation;
		u.crt3[0] = t.brightness;
		u.crt3[1] = t.softness;
		u.crt3[2] = std::max(3.0f, std::round(t.triad * screen / 3.0f) * 3.0f);    // (Whole pixels a phosphor.)
		u.crt3[3] = t.corners;
	}
	// (Part of the hills, as strong as they are: Light_frame::depth_tuned.)
	const bool hills = !frame.terrain_map.empty();    // (Filled while the hills are on: gamerend.cc.)
	const int  hl    = hills ? frame.terrain_level : 0;
	u.depth_cue[0]   = frame.classic() ? 0.0f : frame.depth_tuned ? frame.depth_relief : Light_frame::depth_relief_for(hl);
	u.depth_cue[1]   = frame.classic() ? 0.0f : frame.depth_tuned ? frame.depth_haze : Light_frame::depth_haze_for(hl);
	if (frame.dungeon) {
		u.depth_cue[0] = u.depth_cue[1] = 0.0f;
	}
	u.depth_cue[2] = frame.depth_radius;
	u.depth_cue[3] = std::max(frame.depth_range, 1.0f);
	{
		// The land's mean height round the view (the terrain map is
		// quarter units), eased over a second or so as the view moves.
		static float  mean_z = -1.0f;
		static Uint64 last   = 0;
		const Uint64  now    = SDL_GetTicks();
		if (frame.terrain_map.size() == size_t(Light_frame::roof_map_w * Light_frame::roof_map_h)) {
			double sum = 0;
			for (const unsigned char h : frame.terrain_map) {
				sum += h;
			}
			const float target = float(sum / double(frame.terrain_map.size())) * 0.25f;
			const float dt     = std::min(float(now - last) / 1000.0f, 1.0f);
			mean_z             = mean_z < 0.0f ? target : mean_z + (target - mean_z) * (1.0f - std::exp(-dt / 1.2f));
		} else {
			mean_z = 0.0f;
		}
		last             = now;
		u.depth_cue2[0]  = mean_z;
		u.depth_cue2[1]  = frame.classic() || frame.terrain_map.empty() ? 0.0f : frame.parallax;
		u.iso[0]         = frame.iso_active() ? 1.0f : 0.0f;
		u.iso[1]         = std::clamp(frame.iso_zoom, 0.25f, 4.0f);
	}
	const auto& showers = frame.showers;
	std::memcpy(u.showers, showers.grid, sizeof(u.showers));
	u.rain_grid[0]   = showers.x;
	u.rain_grid[1]   = showers.y;
	u.rain_grid[2]   = showers.spacing;
	u.rain_grid[3]   = showers.peak;
	u.rain_front[0]  = showers.front_x;
	u.rain_front[1]  = showers.front_y;
	u.rain_front[2]  = showers.age;
	u.rain_front[3]  = showers.amount;
	u.rain_ground[0] = frame.ground_held ? 1.0f : showers.initial_wetness;
	u.weather[0]     = frame.rain;
	u.weather[1]     = frame.snow;
	// (The ground outside stays wet or snowy while the party is underground;
	// a cave's floor doesn't.)
	u.weather[2]     = frame.dungeon ? 0.0f : frame.wetness;
	u.weather[3]     = frame.dungeon ? 0.0f : frame.snow_cover;
	u.sky_extra[0]   = frame.clouds;
	// The G-buffer already includes the scroll margin, floes and the
	// ground under swaying trees. Check it without a GPU readback. Begin
	// warming up the sea while the first water is still off screen.
	bool has_water = frame.sea_debug != 0 || !frame.sea_dump.empty();
	if (frame.hd_water && !frame.classic()) {
		for (int y = 0; y < height && !has_water; ++y) {
			const auto* row = surface_plane + size_t(y) * surface->pitch;
			has_water = std::any_of(row, row + width, [](uint32 p) {
				const auto mat = (p >> 24) & 15;
				return !(p & (Gbuf::Unlit << 16)) && (mat == Gbuf::Water || mat == Gbuf::Swamp);
			});
		}
	}
	u.sky_extra[1]   = frame.hd_water && has_water ? 1.0f : 0.0f;
	u.river_info[0] = float(frame.river_tx);
	u.river_info[1] = float(frame.river_ty);
	u.river_info[2] = float(Light_frame::river_map_size * 2);
	u.river_info[3] = frame.hd_water && !frame.dungeon && !frame.river_map.empty() ? 1.0f : 0.0f;
	u.winter[0]     = frame.dungeon ? 0.0f : frame.gale;
	u.winter[1]     = frame.gale_drift;
	u.winter[2]     = frame.dungeon ? 0.0f : frame.ice;
	u.winter[3]     = frame.dungeon ? 0.0f : frame.overcast;
	const bool sea_on = frame.sea_sim && has_water && frame.hd_water && !frame.dungeon && !frame.classic();
	u.sea_info[0]   = sea_on ? 1.0f : 0.0f;
	u.sea_info[1]   = frame.sea_swell;
	u.sea_info[2]   = float(frame.sea_debug);
	u.sea_info[3]   = frame.wake_alpha;
	// Lights glow in the air: a lot in caves, a little in fog and at night.
	u.env[0] = frame.dungeon ? 1.0f : 0.0f;
	u.env[1] = frame.dungeon ? 1.0f : std::max(0.6f * frame.fog, 0.25f + 0.2f * frame.rain);
	u.env[2] = frame.dungeon ? 0.35f : 0.0f;
	u.env[3] = frame.ceiling;
	view_src[0]      = view.x;
	view_src[1]      = view.y;
	view_src[2]      = view.w;
	view_src[3]      = view.h;
	finish           = !frame.classic() && (frame.view == 0 || frame.view == 11 || frame.view == 13);    // (11, 13: the fog's and the gale's debug views, air.frag.)
	compute_sky(frame, u);
	int count = 0;
	// Each light takes the seed of the one nearest where it is in the last
	// frame (a carried torch moves a few texels at most), or a new one.
	std::vector<Light_seed> seeds;
	std::vector<bool>       taken(light_seeds.size(), false);
	for (const Point_light& l : frame.lights) {
		if (count == max_lights) {
			break;
		}
		const float wx   = l.x + frame.world_x;
		const float wy   = l.y + frame.world_y;
		int         seed = 0;
		float       best = 8.0f * 8.0f;
		int         k    = -1;
		for (size_t j = 0; j < light_seeds.size(); j++) {
			const Light_seed& s  = light_seeds[j];
			const float       dx = s.x - wx;
			const float       dy = s.y - wy;
			const float       dz = s.z - l.z;
			const float       d2 = dx * dx + dy * dy + dz * dz;
			if (!taken[j] && d2 < best) {
				best = d2;
				k    = int(j);
			}
		}
		if (k >= 0) {
			taken[k] = true;
			seed     = light_seeds[k].seed;
		} else {
			seed            = next_light_seed;
			next_light_seed = next_light_seed % 1023 + 1;
		}
		seeds.push_back({wx, wy, l.z, seed});
		float* p   = u.lights[3 * count];
		float* c   = u.lights[3 * count + 1];
		float* own = u.lights[3 * count + 2];
		// Screen-relative world units to texture-relative ones.
		p[0]   = l.x + float(origin_x);
		p[1]   = l.y + float(origin_y);
		p[2]   = l.z;
		p[3]   = l.radius;
		c[0]   = l.r;
		c[1]   = l.g;
		c[2]   = l.b;
		// (Below 0: no shadows.  The seed on top, in steps of 8.)
		c[3]   = (l.shadow ? l.flicker : -1.0f - l.flicker) + 8.0f * float(seed);
		own[0] = l.half_x;
		own[1] = l.half_y;
		own[2] = l.z_min;
		own[3] = l.z_max;
		count++;
		if (l.shadow) {
			u.depth_cue2[2] = float(count);
		}
	}
	light_seeds = std::move(seeds);
	u.bounce[3] = float(count);
	int n = 0;
	for (const Fountain& f : frame.fountains) {
		if (n == max_fountains) {
			break;
		}
		u.fountains[n][0] = f.x + float(origin_x);
		u.fountains[n][1] = f.y + float(origin_y);
		u.fountains[n][2] = f.z;
		u.fountains[n][3] = f.radius;
		n++;
	}
	u.sky_extra[2] = float(n);
	n              = 0;
	u.sky_extra[3] = frame.insects;
	n              = 0;
	for (const Breath& b : frame.breaths) {
		if (n == max_breaths) {
			break;
		}
		float* a = u.breaths[2 * n];
		float* c = u.breaths[2 * n + 1];
		a[0]     = b.x + float(origin_x);
		a[1]     = b.y + float(origin_y);
		a[2]     = b.z;
		a[3]     = b.seed;
		c[0]     = b.dx;
		c[1]     = b.dy;
		c[2]     = b.age;
		c[3]     = b.amount;
		n++;
	}
	u.breath_info[0] = float(n);
	n                = 0;
	// Visible gates, spells and actor enchantments first. A roomful of
	// trinkets or reagents shouldn't crowd them out of the uniform.
	for (int pass = 0; pass < 3 && n < max_motes; pass++) {
		for (const Magic_motes& m : frame.motes) {
			if (n == max_motes) {
				break;
			}
			const int priority = m.style == Magic_motes::Reagent ? 2 : m.style == Magic_motes::Item ? 1 : 0;
			const float x = m.x + float(origin_x) - m.z - view.x;
			const float y = m.y + float(origin_y) - m.z - view.y;
			const float reach = 1.5f * m.spread + 40.0f;
			if (priority != pass || x < -reach || x > view.w + reach || y < -reach || y > view.h + reach) {
				continue;
			}
			float* a = u.motes[2 * n];
			float* c = u.motes[2 * n + 1];
			a[0]     = m.x + float(origin_x);
			a[1]     = m.y + float(origin_y);
			a[2]     = m.z;
			a[3]     = m.spread;
			c[0]     = m.r;
			c[1]     = m.g;
			c[2]     = m.b;
			c[3]     = float(m.style);
			n++;
		}
	}
	u.env2[0] = float(n);
	n         = 0;
	for (const Leaf_fall& f : frame.leaves) {
		if (n == max_leaves) {
			break;
		}
		float* a = u.leaves[2 * n];
		float* c = u.leaves[2 * n + 1];
		a[0]     = f.x + float(origin_x);
		a[1]     = f.y + float(origin_y);
		a[2]     = f.z;
		a[3]     = f.radius;
		c[0]     = f.r;
		c[1]     = f.g;
		c[2]     = f.b;
		c[3]     = f.ground;
		n++;
	}
	u.env2[1] = float(n);
	n         = 0;
	for (const Smoke_source& m : frame.smokes) {
		if (n == max_smokes) {
			break;
		}
		u.smokes[n][0] = m.x + float(origin_x);
		u.smokes[n][1] = m.y + float(origin_y);
		u.smokes[n][2] = m.z;
		u.smokes[n][3] = m.amount;
		n++;
	}
	u.counts[0] = float(n);
	n           = 0;
	for (const Wisp& w : frame.wisps) {
		if (n == max_wisps) {
			break;
		}
		u.wisps[n][0] = w.x + float(origin_x);
		u.wisps[n][1] = w.y + float(origin_y);
		u.wisps[n][2] = w.z;
		u.wisps[n][3] = w.alpha;
		n++;
	}
	u.counts[1] = float(n);
	u.extra[0]  = frame.ether;
	u.extra[3]  = frame.woods;
	u.roofs[0]  = float(frame.roof_tx);
	u.roofs[1]  = float(frame.roof_ty);
	u.roofs[2]  = frame.inside ? 1.0f : 0.0f;
	u.roofs[3]  = float(frame.avatar_floor);
	for (int i = 0; i < 12; i++) {
		u.fx[i / 4][i % 4] = i < Light_frame::Fx_count && frame.effect_on[i] ? 1.0f : 0.0f;
	}
	u.fx[2][2] = frame.classic() ? 0.0f : frame.stereo;    // 3D (post.frag).
	u.fx[2][3] = frame.classic() ? 0.0f : frame.ao;        // Ambient occlusion (ao.frag, lighting.frag).
	n           = 0;
	for (const Drip& d : frame.drips) {
		if (n == max_drips) {
			break;
		}
		u.drips[n][0] = d.x + float(origin_x);
		u.drips[n][1] = d.y + float(origin_y);
		u.drips[n][2] = d.z;
		u.drips[n][3] = d.phase;
		n++;
	}
	u.extra[1] = float(n);
	n          = 0;
	for (const Carpet& c : frame.carpets) {    // (Thickness 0: none.)
		if (n == max_carpets) {
			break;
		}
		float* a = u.carpets[2 * n];
		float* b = u.carpets[2 * n + 1];
		a[0]     = c.x + float(origin_x);
		a[1]     = c.y + float(origin_y);
		a[2]     = c.z;
		b[0]     = c.half_x;
		b[1]     = c.half_y;
		b[2]     = c.thick;
		n++;
	}
	n = 0;
	for (const Dragon_fire& d : frame.dragons) {
		if (n == max_dragons) {
			break;
		}
		float* a = u.dragons[2 * n];
		float* b = u.dragons[2 * n + 1];
		a[0]     = d.x + float(origin_x);
		a[1]     = d.y + float(origin_y);
		a[2]     = d.z;
		a[3]     = d.flare;
		b[0]     = d.dx;
		b[1]     = d.dy;
		// (Asleep: 1 + the seed; awake: the seed alone.)
		b[2]     = (d.asleep ? 1.0f : 0.0f) + std::clamp(d.seed, 0.0f, 0.999f);
		b[3]     = d.phase;
		n++;
	}
	u.breath_info[1] = float(n);
	u.breath_info[2] = float(frame.gold);
	u.breath_info[3] = frame.cloud_time;
	n                = 0;
	for (const Opening& o : frame.openings) {
		if (n == max_openings) {
			break;
		}
		float* a = u.openings[2 * n];
		float* b = u.openings[2 * n + 1];
		a[0]     = o.x + float(origin_x);
		a[1]     = o.y + float(origin_y);
		a[2]     = o.z;
		a[3]     = o.half_width;
		b[0]     = o.in_x;
		b[1]     = o.in_y;
		b[2]     = o.height;
		b[3]     = o.window ? std::max(o.let_in, 0.01f) : 0.0f;
		n++;
	}
	u.extra[2] = float(n);
	n = 0;
	for (const Sun_window& win : frame.sun_windows) {
		if (n == max_sun_windows) {
			break;
		}
		auto* pane = &u.sun_windows[5 * n];
		pane[0][0] = win.x + float(origin_x);
		pane[0][1] = win.y + float(origin_y);
		pane[0][2] = win.sill;
		pane[0][3] = win.half_width;
		pane[1][0] = win.out_x;
		pane[1][1] = win.out_y;
		pane[1][2] = win.height;
		pane[1][3] = win.strength;
		for (int i = 0; i < 3; ++i) {
			std::copy_n(win.glass[i], 3, pane[2 + i]);
		}
		n++;
	}
	u.window_info[0] = float(n);
	n = 0;
	for (const Walker& w : frame.walkers) {
		if (n == max_walkers) {
			break;
		}
		float* a = u.walkers[2 * n];
		float* b = u.walkers[2 * n + 1];
		a[0]     = w.x + float(origin_x);
		a[1]     = w.y + float(origin_y);
		a[2]     = w.z;
		a[3]     = w.radius;
		b[0]     = w.vx;
		b[1]     = w.vy;
		b[2]     = float(w.ground);
		b[3]     = w.ground == Walker::Ship || w.ground == Walker::Splash ? w.length : w.height;
		n++;
	}
	u.counts[2] = float(n);
	n           = 0;
	for (const Wake_point& w : frame.wakes) {
		if (n == max_wakes) {
			break;
		}
		float* a = u.wakes[n];
		float  ang = std::atan2(w.vy, w.vx);
		if (ang < 0) {
			ang += 6.2831853f;
		}
		a[0] = w.x + float(origin_x);
		a[1] = w.y + float(origin_y);
		a[2] = std::clamp(w.age, 0.0f, 99.0f) + 100.0f * std::floor(std::clamp(w.half_length, 0.0f, 200.0f));
		a[3] = 8.0f * std::floor(std::clamp(std::hypot(w.vx, w.vy), 0.0f, 400.0f)) + ang;
		n++;
	}
	u.wake_info[0] = float(n);
	if (n > 0 && std::getenv("EXULT_DEBUG_WAKE")) {    // (Where the newest point lands on the grid, and the view.)
		std::cout << "[wake] t " << u.tex_size[2] << " n " << n << " newest grid " << u.wakes[0][0] << "," << u.wakes[0][1] << " age "
				  << frame.wakes[0].age << " view " << frame.world_x << "," << frame.world_y << std::endl;
	}
	u.wake_info[1] = frame.hd_water && !frame.dungeon && !frame.classic() ? frame.wake_amp : 0.0f;
	u.wake_info[2] = frame.wake_lambda;
	u.wake_info[3] = frame.wake_speed;
	n           = 0;
	for (const Footprint& f : frame.footprints) {
		if (n == max_prints) {
			break;
		}
		u.prints[n][0] = f.x + float(origin_x);
		u.prints[n][1] = f.y + float(origin_y);
		u.prints[n][2] = f.angle;
		u.prints[n][3] = f.side * (f.age + 0.01f);
		n++;
	}
	u.counts[3] = float(n);
	n           = 0;
	for (const Impact& m : frame.impacts) {
		if (n == max_impacts) {
			break;
		}
		u.impacts[n][0] = m.x + float(origin_x);
		u.impacts[n][1] = m.y + float(origin_y);
		if (m.kind == Impact::scorch) {
			// (Its height and radius in z, its age negative.)
			u.impacts[n][2] = m.z + 256.0f * std::round(std::clamp(m.radius, 1.0f, 60.0f));
			u.impacts[n][3] = -(1.0f + m.age);
		} else {
			// (Kind, heavy and direction in a code, then twice that plus
			// the age, 0-1 s: see impact_info() in frame.glsl.)
			const int code  = (int(m.kind) * 2 + (m.heavy ? 1 : 0)) * 17 + (m.dir >= 0 ? m.dir % 16 : 16);
			u.impacts[n][2] = m.z;
			u.impacts[n][3] = 2.0f * float(code) + std::clamp(m.age, 0.0f, 1.0f);
		}
		n++;
	}
	u.env2[1] += 1000.0f * float(n);    // (Leaf count in the low part.)
	u.env2[2] = frame.world_x - float(origin_x);
	u.env2[3] = frame.world_y - float(origin_y);
	SDL_Texture* prev_target = SDL_GetRenderTarget(renderer);
	// The scene every pass reads: the picture, with its trees swaying.
	compose_scene(frame, origin_x, origin_y, u.tex_size[2], u.winter[0], u.winter[1]);
	if (frame.classic()) {    // No shadows or glow needed.
		SDL_SetRenderTarget(renderer, prev_target);
		set_uniforms(lighting_state);
		return true;
	}

	// Shadows: pass 0 does the sun, contact shadows and lights 0-1; each pass
	// after it four more lights (2-5, 6-9, 10-13), as far as there are lights.
	// Each is then blurred.  (A pass not run is never read: the shaders only
	// look up the lights there are.)
	const int shadow_count = int(u.depth_cue2[2] + 0.5f);
	for (int i = 0; i < shadow_passes; i++) {
		const int first = i == 0 ? 0 : 2 + 4 * (i - 1);
		if (first >= shadow_count && i > 0) {
			break;
		}
		u.pass[0] = float(first);
		run_pass(occlusion[i]);
		u.pass[0] = 0;
		run_pass(blur[i]);
	}
	// Ambient occlusion over a few tiles, softened like the shadows.
	// (Felucca's shadow is done there too.)
	if (frame.ao > 0 || u.moon2_color[3] > 0) {
		run_pass(ao);
		run_pass(ao_blur);
	}
	// Water and the shoreline.
	run_pass(mask);
	run_pass(shore);
	step_sea(frame, origin_x, origin_y);
	// Glow, then its halo: blurred across and down at half size, then again
	// at quarter size for a wider spread.
	run_pass(glow);
	const float half_w = 1.0f / ((width + 1) / 2), half_h = 1.0f / ((height + 1) / 2);
	const float quarter_h = 1.0f / ((height + 3) / 4);
	const float steps[4][2] = {{half_w, 0}, {0, half_h}, {2 * half_w, 0}, {0, quarter_h}};
	for (int i = 0; i < 4; i++) {
		u.pass[2] = steps[i][0];
		u.pass[3] = steps[i][1];
		run_pass(bloom[i]);
	}
	u.pass[2] = tree_indices.empty() ? 0.0f : 1.0f;    // (As compose_scene() left it.)
	u.pass[3] = 0;
	SDL_SetGPURenderState(renderer, nullptr);
	SDL_SetRenderTarget(renderer, prev_target);
	set_uniforms(lighting_state);
	return true;
}

/*
 *  Step the sea's simulation (sea.glsl) on by the time since the last
 *  frame, in steps of up to 1/60 second, moving it with the view.  It
 *  starts afresh when it wasn't running, or the view jumped: the swell out
 *  at sea, still water nearer in, and then two seconds of it stepped on at
 *  once, unseen, so the waves have come in by the time it shows (else they
 *  all broke along every shore at once).
 */
void Light_renderer::step_sea(const Light_frame& frame, int origin_x, int origin_y) {
	auto& u = *reinterpret_cast<Frame_uniforms*>(uniforms.data());
	// Ships' wakes (drawn whether the sea's simulated or not; once there
	// are none, the texture's left blank).
	const bool wakes_now = u.wake_info[0] > 0.5f && u.wake_info[1] > 0.0f;
	if (wakes_now || !wake_clear) {
		run_pass(wake);
		wake_clear = !wakes_now;
	}
	if (u.sea_info[0] < 0.5f) {
		if (sea_ready && std::getenv("EXULT_SEA_LOG")) {
			std::cout << "[sea] paused at " << frame.world_x << " " << frame.world_y << std::endl;
		}
		sea_ready = false;
		return;
	}
	const float now   = u.tex_size[2];
	const float x     = frame.world_x - float(origin_x);
	const float y     = frame.world_y - float(origin_y);
	const float dx    = x - sea_x;
	const float dy    = y - sea_y;
	const bool  fresh = !sea_ready || frame.sea_reset || std::abs(dx) > 24.0f || std::abs(dy) > 24.0f || now < sea_time;
	if (std::getenv("EXULT_SEA_LOG") && (dx != 0 || dy != 0)) {    // (How the grid moves with the view.)
		std::cout << "[sea] t " << now << " d " << dx << " " << dy << " world " << frame.world_x << " " << frame.world_y << " origin "
				  << origin_x << " " << origin_y << std::endl;
	}
	// (A long pause, as while loading, steps on a little only.)
	const float dt    = fresh ? 0.0f : std::clamp(now - sea_time, 0.0005f, 0.05f);
	const int   steps = fresh ? 1 : std::min(3, int(std::ceil(dt * 60.0f - 0.01f)));
	constexpr int warm_up = 120;
	run_pass(ocean);
	if (fresh) {
		u.tex_size[2] = now - float(warm_up) / 60.0f;    // (Starting where the warming up starts.)
	}
	for (int i = 0; i < steps; i++) {
		u.sea[0] = i == 0 ? dx : 0.0f;
		u.sea[1] = i == 0 ? dy : 0.0f;
		u.sea[2] = dt / float(steps);
		u.sea[3] = 0;
		run_pass(sea_flow);
		u.sea[0] = u.sea[1] = 0;
		run_pass(sea_level);
	}
	if (fresh) {
		for (int i = 0; i < warm_up; i++) {
			u.tex_size[2] = now - float(warm_up - 1 - i) / 60.0f;
			u.sea[2]      = 1.0f / 60.0f;
			run_pass(sea_flow);
			run_pass(sea_level);
		}
		u.tex_size[2] = now;
	}
	u.sea[0] = dx;
	u.sea[1] = dy;
	u.sea[2] = dt;
	run_pass(sea_foam);
	u.sea[3] = 1;
	run_pass(sea_copy);
	u.sea[0] = u.sea[1] = u.sea[2] = u.sea[3] = 0;
	sea_ready = true;
	sea_time  = now;
	sea_x     = x;
	sea_y     = y;
	Light_frame::get().sea_reset = false;
	if (!frame.sea_dump.empty()) {
		std::ofstream out(frame.sea_dump, std::ios::binary);
		out.write("SEA1", 4);
		for (SDL_Texture* tex : {sea_level.target, sea_copy.target, shore.target, ocean.target, wake.target}) {
			SDL_SetRenderTarget(renderer, tex);
			SDL_Surface* s = SDL_RenderReadPixels(renderer, nullptr);
			if (!s) {
				std::cerr << "sea dump: " << SDL_GetError() << std::endl;
				break;
			}
			const int32_t size[2] = {s->w, s->h};
			out.write(reinterpret_cast<const char*>(size), sizeof(size));
			for (int row = 0; row < s->h; row++) {
				out.write(static_cast<const char*>(s->pixels) + size_t(row) * s->pitch, std::streamsize(s->w) * 8);
			}
			SDL_DestroySurface(s);
		}
		Light_frame::get().sea_dump.clear();
	}
}

bool Light_renderer::draw(const SDL_FRect* dst) {
	if (!lighting_state) {
		return false;
	}
	int ow = 0;
	int oh = 0;
	if (finish) {
		SDL_RendererLogicalPresentation mode;
		SDL_GetRenderLogicalPresentation(renderer, &ow, &oh, &mode);
		if (ow <= 0 || oh <= 0) {
			SDL_GetCurrentRenderOutputSize(renderer, &ow, &oh);
		}
	}
	const SDL_FRect src = {view_src[0], view_src[1], view_src[2], view_src[3]};
	if (!finish || !resize_output(ow, oh)) {
		// Original look and debug views go straight to the screen.
		SDL_SetGPURenderState(renderer, lighting_state);
		const bool ok = SDL_RenderTexture(renderer, placeholder, &src, dst);
		SDL_SetGPURenderState(renderer, nullptr);
		return ok;
	}
	SDL_Texture* window = SDL_GetRenderTarget(renderer);
	SDL_SetRenderTarget(renderer, lit);
	SDL_SetGPURenderState(renderer, lighting_state);
	SDL_RenderTexture(renderer, placeholder, &src, nullptr);

	auto& u      = *reinterpret_cast<Frame_uniforms*>(uniforms.data());
	u.effects[3] = float(oh);
	const int skip = Light_frame::get().skip_passes;
	SDL_SetRenderTarget(renderer, wet);
	set_uniforms(water_state);
	SDL_SetGPURenderState(renderer, skip & 1 ? nullptr : water_state);
	SDL_RenderTexture(renderer, lit, nullptr, nullptr);
	// (The air goes back into 'lit', which isn't needed any more.)
	SDL_SetRenderTarget(renderer, lit);
	set_uniforms(air_state);
	SDL_SetGPURenderState(renderer, skip & 2 ? nullptr : air_state);
	SDL_RenderTexture(renderer, wet, nullptr, nullptr);
	// Use the same switch as post.frag so it never samples stale cues.
	if (!(skip & 4) && (u.depth_cue[0] != 0.0f || u.depth_cue[1] > 0.0f)) {
		run_pass(depth);
	}
	SDL_SetRenderTarget(renderer, window);

	set_uniforms(post_state);
	SDL_SetGPURenderState(renderer, skip & 4 ? nullptr : post_state);
	if (Light_frame::get().crt_kind > 0 && crt_src && crt_state) {
		// The finished picture on a cathode-ray tube (crt.frag).
		SDL_SetRenderTarget(renderer, crt_src);
		SDL_RenderTexture(renderer, lit, nullptr, nullptr);
		SDL_SetRenderTarget(renderer, window);
		auto& cu = *reinterpret_cast<Frame_uniforms*>(uniforms.data());
		std::copy(game_area, game_area + 4, cu.crt4);
		set_uniforms(crt_state);
		SDL_SetGPURenderState(renderer, crt_state);
		const bool ok = SDL_RenderTexture(renderer, crt_src, nullptr, dst);
		SDL_SetGPURenderState(renderer, nullptr);
		return ok;
	}
	const bool ok = SDL_RenderTexture(renderer, lit, nullptr, dst);
	SDL_SetGPURenderState(renderer, nullptr);
	return ok;
}
