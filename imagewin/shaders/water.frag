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
 *  water.frag - Water, at screen resolution.  lighting.frag leaves the light
 *  falling on each water pixel in the lit image (with shadows and lamps);
 *  this turns it into water:
 *
 *  - Body: light scattered back out of deep water, a dark teal.
 *  - Shallows: the sandy bottom shows through, fading with depth (red goes
 *    first), with caustics playing on it.
 *  - Reflection: from straight above-ish, as the camera looks, water only
 *    reflects a few percent (Fresnel), more where a wave tilts away.
 *    Things standing by the water show in it: the view ray (1, 1, 1)
 *    bounces off along (-1, -1, 1), and a point at height t on that ray is
 *    drawn 2t screen texels up and to the left, so the ray is traced
 *    through the G-buffer until it meets something.
 *  - Glitter: the sun, moon and lamps flashing on tiny facets of the chop.
 *  - Surf: waves running in to the shore steepen and break into foam,
 *    which laces along the waterline; on the beach, sheets of water wash
 *    up and drain, leaving the sand dark and wet.
 *  - Wet land: rain standing in puddles on the paving; polished floors,
 *    and wet stone and the flat tops of walls out in the rain, mirroring
 *    faintly what stands over them, traced the same way, each stone's
 *    relief tilting its mirror so the image breaks up over them.
 *
 *  The shoreline comes from shore.frag, which pixels are water from
 *  mask.frag.
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 0) uniform sampler2D u_lit;        // Lit image (screen size).
layout(set = 2, binding = 1) uniform sampler2D u_gbuf;       // Surface plane (game size).
layout(set = 2, binding = 2) uniform sampler2D u_index;
layout(set = 2, binding = 3) uniform sampler2D u_palette;
layout(set = 2, binding = 4) uniform sampler2D u_shore;      // shore.frag (linear).
layout(set = 2, binding = 5) uniform sampler2D u_mask;       // mask.frag.
layout(set = 2, binding = 6) uniform sampler2D u_ceil;       // Roofs hidden while inside.
layout(set = 2, binding = 7) uniform sampler2D u_roof;       // Roof map (frame.glsl).
layout(set = 2, binding = 8) uniform sampler2D u_river;      // World-aligned downstream current.
layout(set = 2, binding = 9) uniform sampler2D u_sea;        // The sea near the shore (sea.glsl).
layout(set = 2, binding = 10) uniform sampler2D u_foam;      // Its foam (sea_foam.frag).
layout(set = 2, binding = 11) uniform sampler2D u_ocean;     // The open sea's waves (ocean.frag).
layout(set = 2, binding = 12) uniform sampler2D u_wake;      // Ships' wakes (wake.frag).

#define HAS_ROOFS 1

#include "frame.glsl"
#include "sea.glsl"

const vec3 V = vec3(0.57735);    // Towards the viewer.

// Halfway between the way to a light and the viewer, bent towards the
// camera: U7's sun never gets round behind the water from where the camera
// looks, so true glitter would be rare.
vec3 glint_half(vec3 L, float bend) {
	return normalize(mix(normalize(normalize(L) + V), vec3(0.0, 0.0, 1.0), bend));
}

/*
 *  The moons mirrored in the water by night, at 'uv' (0-1 over the view):
 *  each a disc out from the middle of the view the way the moon is (far
 *  for a low moon, near for a high one), as much of it lit as the moon is
 *  (its lit side towards the sun), shimmering and drawn out towards the
 *  viewer as the water gets rough, with a path of glints coming in from it.
 *  'Nf' is the water's fine normal, 'calm' 1 for still water, 0 for a
 *  rough sea.
 */
vec3 moon_reflections(vec2 uv, vec3 Nf, float calm, float time) {
	vec3  sum    = vec3(0.0);
	float front  = 0.0;    // Trammel's disc, before Felucca's.
	float aspect = view_rect.z / view_rect.w;
	float px     = 1.0 / max(effects.w, 1.0);             // A pixel, of the view's height.
	vec2  p      = (uv - 0.5) * vec2(aspect, 1.0);        // From the middle, in view heights.
	for (int i = 0; i < 2; i++) {
		vec4 D = moon_disc[i];
		vec4 T = moon_tint[i];
		if (T.r + T.g + T.b <= 0.0) {
			continue;
		}
		float r      = D.z;
		float far_   = max(length(D.xy), 0.001);
		vec2  axis   = D.xy / far_;    // Out towards the moon.
		vec2  side   = vec2(-axis.y, axis.x);
		vec2  q0     = p - D.xy;
		float along  = dot(q0, axis);    // Beyond the disc (+), or in towards the viewer (-).
		float across = dot(q0, side);
		if (abs(across) > r * 8.0 || along > r * 3.0 || along < -far_) {
			continue;
		}
		// The disc: moved about by the ripples, drawn out by the waves.
		vec2  q  = q0 + Nf.xy * r * mix(1.0, 0.2, calm);
		vec2  u  = (dot(q, axis) / mix(1.5, 1.0, calm) * axis + dot(q, side) * side) / r;
		vec2  l  = vec2(cos(D.w), sin(D.w));
		float a  = dot(u, l);
		float b  = dot(u, vec2(-l.y, l.x));
		float xt = cos(6.2831853 * T.w) * sqrt(max(1.0 - b * b, 0.0));    // The terminator.
		float e  = max(2.0 * px / r, 0.04) * mix(3.0, 1.0, calm);
		// Its face, always the same one (each moon its own): dark seas,
		// craters with pale rims, and darker towards the edge.
		vec2  seed   = i == 0 ? vec2(3.1, 7.4) : vec2(11.3, 2.9);
		float seas   = smoothstep(0.42, 0.68, fbm(u * 1.4 + seed)) * 0.5 + smoothstep(0.5, 0.75, noise(u * 3.1 - seed)) * 0.2;
		float cr     = worley(u * 2.3 + seed * 1.7);
		float crater = (1.0 - smoothstep(0.1, 0.17, cr)) * 0.3 - smoothstep(0.15, 0.19, cr) * (1.0 - smoothstep(0.19, 0.25, cr)) * 0.25;
		float fine   = (noise(u * 9.0 + seed) - 0.5) * 0.12;
		float limb   = mix(0.72, 1.0, sqrt(max(1.0 - dot(u, u), 0.0)));
		float face   = clamp(1.0 - seas - crater + fine, 0.15, 1.2) * limb;
		float round_ = 1.0 - smoothstep(1.0 - e, 1.0 + e, length(u));
		float disc   = round_ * (0.04 + 0.96 * smoothstep(xt - e, xt + e, a)) * face * (1.0 - front);
		if (i == 0) {
			front = round_;
		}
		// (On rough water, broken up: only the ripples' faces turned up show it.)
		disc *= mix(1.0, smoothstep(0.93, 0.995, Nf.z), 0.8 * (1.0 - calm));
		// Its path: glints on the ripples in a band coming in from it towards
		// the viewer (so it shows even where land hides the disc), widening,
		// longer on rougher water, fading out short of the middle.
		float in_    = -along;
		float width  = r * (0.9 + 2.5 * clamp(in_, 0.0, 0.4) / 0.3);
		float band   = exp(-pow(across / width, 2.0)) * smoothstep(-r, 0.0, in_)
					 * (1.0 - smoothstep(mix(0.9, 0.35, calm) * far_, far_ - 0.04, in_));
		float spark  = pow(max(dot(Nf, normalize(vec3(-axis * 0.25, 1.0))), 0.0), 900.0) * 6.0;
		float sheen  = (1.0 - calm) * 0.05 + 0.02;
		sum += T.rgb * (disc + band * (spark + sheen) * mix(1.0, 0.4, disc));
	}
	return sum;
}

// How deep and dark the water gets.
const vec3  DEEP_ALBEDO = vec3(0.008, 0.030, 0.034);    // Light scattered back out.
const vec3  ABSORPTION  = vec3(0.35, 0.16, 0.12);       // Per texel of depth.
const float BEACH_SLOPE = 0.6;                          // Depth per texel from shore.

// Game texture position <-> lit image coordinates.
vec2 lit_uv(vec2 gp) {
	return (gp - view_rect.xy) / view_rect.zw;
}

bool in_view(vec2 gp) {
	return all(greaterThanEqual(gp, view_rect.xy)) && all(lessThan(gp, view_rect.xy + view_rect.zw));
}

bool watery(ivec2 t) {
	return texelFetch(u_mask, t, 0).r > 0.5;
}

// Refine the coarse offshore rings against the precise near-shore field.
// Otherwise an incoming wave pauses on each distance plateau then jumps.
float wave_distance_at(vec2 p) {
	// A standing sprite hides the ground, so its shore texel is unknown,
	// not a pocket of land. Extrapolate the nearest unobstructed distance
	// fields instead of letting its silhouette bend the incoming waves.
	vec4 mask = texture(u_mask, p / tex_size.xy);
	if (mask.g > 0.25) {
		float sum = 0.0;
		float weights = 0.0;
		for (int k = 0; k < 8; k++) {
			vec2 offset = vec2(cos(float(k) * 0.785398), sin(float(k) * 0.785398)) * 8.0;
			vec2 q = p + offset;
			vec4 qm = texture(u_mask, q / tex_size.xy);
			vec4 qs = texture(u_shore, q / tex_size.xy);
			if (qm.g < 0.25 && length(qs.gb) > 0.01) {
				vec2 gradient = normalize(qs.gb) * (qs.r >= 0.0 ? -1.0 : 1.0);
				sum += qs.r - dot(offset, gradient);
				weights += 1.0;
			}
		}
		if (weights > 0.0) {
			return sum / weights;
		}
	}
	vec4 sh = texture(u_shore, p / tex_size.xy);
	if (sh.r > 16.0 && sh.r < 110.0 && length(sh.gb) > 0.01) {
		vec2 near_p = p + normalize(sh.gb) * (sh.r - 8.0);
		vec4 near_sh = texture(u_shore, near_p / tex_size.xy);
		if (length(near_sh.gb) > 0.01) {
			vec2 edge = near_p + normalize(near_sh.gb) * abs(near_sh.r);
			return length(edge - p);
		}
	}
	return sh.r;
}

// Waves running in to the shore: their phase at distance d from it.  Each
// stretch of coast gets its waves at a slightly different time.
float shore_phase(vec2 p, float d, float t) {
	// Wave spacing compresses towards the beach. One phase runs from the
	// offshore swell through the breaker to the wash at distance zero.
	float travel = d / 54.0 + 0.35 * (1.0 - exp(-max(d, 0.0) / 16.0));
	return TAU * travel + t * 1.05 + noise(p * 0.009) * 1.9 + noise(p * 0.035 + 9.0) * 0.82
		 + 0.24 * sin(dot(p, vec2(0.052, 0.037)) + t * 0.39);
}

// A fast incoming wash, then a longer draining sheet. Phase zero here is
// the moment the breaking crest reaches the beach, shared with the surf.
float shore_wash(float phase) {
	float age = fract((phase - 0.25 * TAU) / TAU);
	return smoothstep(0.0, 0.16, age) * (1.0 - smoothstep(0.23, 0.88, age));
}

// The same moving lace is used on both sides of the shoreline. The water
// carries it in with the crest and back as the sheet drains off the sand.
vec2 foam_coords(vec2 p, vec2 shoreward, float phase) {
	return p - shoreward * (3.0 * sin(phase) + 5.0 * shore_wash(phase)) - wind_travel() * 0.06;
}

float foam_lace(vec2 p) {
	vec2 warp = vec2(noise(p * 0.13), noise(p * 0.13 + 19.0)) * 1.6;
	float cells = worley((p + warp) * 0.55);
	float web = smoothstep(0.28, 0.52, cells);
	float beads = 1.0 - smoothstep(0.025, 0.09, abs(worley(p * 1.7) - 0.32));
	return clamp(web * 0.8 + beads * 0.35, 0.0, 1.0);
}

// Broad swells carry the fine ripples, with a dominant wind direction and
// a weaker crossing train. Phase speeds stay fixed as gusts change strength.
vec2 ocean_slope(vec2 p, float t) {
	vec2 d = normalize(wind());
	vec2 cross_d = vec2(d.x * 0.8 - d.y * 0.6, d.x * 0.6 + d.y * 0.8);
	float bend = noise(p * 0.008) * 2.5;
	float a = dot(p, d) * (TAU / 76.0) - t * 0.70 + bend;
	float b = dot(p, cross_d) * (TAU / 43.0) - t * 0.95 + 1.7;
	float group = 0.7 + 0.5 * noise(p * 0.014 - d * t * 0.08);
	return (d * (0.19 * cos(a) + 0.045 * cos(2.0 * a)) + cross_d * 0.065 * cos(b)) * group;
}

// Two overlapping stretches of advection keep detail moving downstream
// without accumulating distortion at bends or visibly resetting it.
vec4 current_detail(vec2 p, float t) {
	return vec4(chop_slope(p, t * 0.18) * 0.85 + swell_slope(p, t * 0.12) * 0.25,
				chop_slope(p * 3.1 + 11.0, t * 0.25) * 0.60);
}

float current_froth(vec2 p, vec2 dir) {
	// Small broken filaments stretched along the current, not surf bands.
	float strands = (noise(p * 0.30) + noise((p + dir * 4.0) * 0.30)) * 0.5;
	float holes = smoothstep(0.25, 0.50, worley(p * 1.1));
	return smoothstep(0.59, 0.79, strands) * smoothstep(0.35, 0.70, noise(p * 0.075 + 27.0)) * holes;
}

// A print is stored on the walker's centre line. Offset successive
// steps to the left and right, just as on snow. Work in unprojected
// view coordinates so that both prints and ripples stay on the ground.
vec2 foot_offset(vec4 step_, vec2 forward) {
	return vec2(-forward.y, forward.x) * (1.65 * sign(step_.w));
}

// The sole compresses loose sand, with a shallower arch between toe
// and heel. The small lip facing the light catches it. The ground's
// own illumination supplies the colour, including shadows and lamps.
float sand_tracks(vec2 p, float moisture, float desert) {
	float depth = 0.0;
	float rim = 0.0;
	for (int i = 0; i < int(counts.w + 0.5); ++i) {
		vec4 stamp = prints[i];
		vec2 delta = p - stamp.xy;
		if (dot(delta, delta) > 25.0) {
			continue;
		}
		float age = abs(stamp.w);
		float life = mix(4.0, 6.0, moisture);
		float fade = 1.0 - smoothstep(0.35 * life, life, age);
		if (desert > 0.0 && fx_wind()) {
			// A drifting edge fills the sole from the windward side.
			// Damp sand clings to the impression and moves more slowly.
			float fill = desert * (1.0 - moisture);
			float speed = 0.17 + 0.135 * winter.x;
			float front = dot(delta, normalize(wind())) * 0.105 + 0.18 * noise((p + env2.zw) * 0.76);
			float covered = smoothstep(0.14 + front, 0.78 + front, age * speed);
			fade = mix(fade, (1.0 - covered) * (1.0 - smoothstep(4.0, 5.9, age)), fill);
		}
		vec2 dir = vec2(cos(stamp.z), sin(stamp.z));
		delta -= foot_offset(stamp, dir);
		vec2 side = vec2(-dir.y, dir.x);
		vec2 uv = vec2(dot(delta, dir), dot(delta, side));
		vec2 toe = (uv - vec2(0.9, 0.0)) / vec2(1.63, 1.18);
		vec2 heel = (uv + vec2(1.38, 0.0)) / vec2(1.04, 0.92);
		vec2 local = dot(toe, toe) < dot(heel, heel) ? toe : heel;
		float d = length(local);
		depth = max(depth, fade * (1.0 - smoothstep(0.55, 1.23, d)));
		float sun = max(0.0, dot(dir * local.x + side * local.y, key_dir().xy));
		rim = max(rim, fade * sun * (1.0 - smoothstep(0.0, 0.45, abs(d - 1.2))));
	}
	float pressing = mix(0.45, 0.63, moisture) + 0.20 * desert;
	return 1.0 - pressing * depth + 0.32 * rim * (1.0 - depth);
}

// A step displaces the reflected image (xy). Keep the bright crests
// and shaded troughs (zw) separate so a footfall still reads in rain.
vec4 step_rings(vec2 p, int mat) {
	vec4 ripple = vec4(0.0);
	for (int i = 0; i < int(counts.w + 0.5); ++i) {
		vec4 stamp = prints[i];
		float age = abs(stamp.w) / 1.15;    // Paving history in collect_lights.
		if (age >= 1.0) {
			break;    // Newest first.
		}
		vec2 delta = p - stamp.xy;
		if (dot(delta, delta) > 16.0 * 16.0) {
			continue;
		}
		vec2 centre = stamp.xy + foot_offset(stamp, vec2(cos(stamp.z), sin(stamp.z)));
		vec2 offset = p - centre;
		float d = length(offset);
		// The first wave spreads quickly past the boot. A smaller
		// second crest follows as the displaced water falls back.
		float radius = 1.3 + age * (15.0 - 4.5 * age);
		float dist = d - radius;
		if (dist < -6.0 || dist > 2.0) {
			continue;
		}
		// The walker can hide the surface at the point of contact.
		vec2 world = centre + env2.zw;
		float level = street_level(world, ground_wetness(world), mat);
		float strength = smoothstep(-0.09, 0.045, level) * (1.0 - smoothstep(0.25, 1.0, age));
		float width = 0.59 + 0.19 * age;
		float a = dist / width;
		float b = (dist + 3.1) / width;
		float first = exp(-a * a);
		float second = 0.60 * smoothstep(0.12, 0.3, age) * exp(-b * b);
		vec2 radial = offset / max(d, 0.01);
		ripple.xy += radial * (a * first + b * second) * strength * 0.29;
		float facing = 0.73 + 0.27 * dot(radial, key_dir().xy);
		ripple.z += (first + second) * strength * facing;
		float trough = (dist + 1.23) / (width * 1.22);
		ripple.w += exp(-trough * trough) * strength;
	}
	return ripple;
}

// Rain striking shallow pools: expanding rings with radial normals.
// Neighbouring cells let rings cross cell edges; each new drop lands at
// a different point. Z is a faint light/dark ripple, not white foam.
vec3 puddle_rings(vec2 p, float t, float rain) {
	vec3 rings = vec3(0.0);
	if (rain < 0.01) {
		return rings;
	}
	// Centres stay 1.8 texels inside a cell. Outside the nearest
	// four cells even the closest drop is at least 6.3 texels away,
	// beyond the largest ring (radius 3.6 plus its fading rim).
	vec2 cell = floor(p / 9.0 - 0.5);
	for (int y = 0; y <= 1; ++y) {
		for (int x = 0; x <= 1; ++x) {
			vec2 c = cell + vec2(x, y);
			float seed = hash12(c + 13.7);
			float life = t * (0.65 + 0.3 * seed) + seed * 19.0;
			vec2 event = c + floor(life) * vec2(7.13, 3.71);
			float threshold = hash12(event + 29.0);
			float weight = smoothstep(threshold, threshold + 0.10, rain * 0.82);
			if (weight == 0.0) {
				continue;
			}
			float age = fract(life);
			vec2 centre = (c + 0.2 + 0.6 * vec2(hash12(event), hash12(event + 5.2))) * 9.0;
			vec2 off = p - centre;
			float d = length(off);
			float radius = 0.2 + age * 3.4;
			float width = 0.22 + age * 0.2;
			float q = (d - radius) / width;
			float fade = smoothstep(0.0, 0.07, age) * (1.0 - age) * (1.0 - age);
			float ring = exp(-q * q) * fade * weight;
			rings.xy += off / max(d, 0.01) * q * ring * 0.22;
			rings.z += q * ring;
		}
	}
	return rings;
}

/*
 *  Caves: rings spreading where the drops from the rock overhead fall into
 *  a pool (air.frag draws them falling), a second ring close behind the
 *  first.  Returns the slope to add (xy) and a light/dark ripple (z), as
 *  puddle_rings does.
 */
vec3 drip_rings(vec2 p) {
	vec3  rings = vec3(0.0);
	vec2  c0    = floor(p / CAVE_DRIP_CELL);
	float fall  = cave_drop_fall();
	for (int y = -1; y <= 1; ++y) {
		for (int x = -1; x <= 1; ++x) {
			vec2  site;
			float period;
			float seed;
			if (!cave_drip(c0 + vec2(x, y), site, period, seed)) {
				continue;
			}
			float age = (cave_drip_beat(period, seed) - fall) / 1.8;    // (Rings last 1.8 seconds.)
			if (age < 0.0 || age > 1.0) {
				continue;
			}
			vec2  off = p - site;
			float d   = length(off);
			for (int k = 0; k < 2; ++k) {
				float a = age - 0.1 * float(k);
				if (a <= 0.0) {
					continue;
				}
				float radius = 0.3 + a * 10.0;
				float width  = 0.3 + a * 0.6;
				float q      = (d - radius) / width;
				float ring   = exp(-q * q) * (1.0 - a) * (1.0 - a) * (k == 0 ? 1.0 : 0.55);
				rings.xy += off / max(d, 0.01) * q * ring * 0.3;
				rings.z += q * ring;
			}
		}
	}
	return rings;
}

/*
 *  Caves: the rock overhead as a pool at gp (with normal N) mirrors it.
 *  It isn't drawn, but the torches and fires light it, and their light on
 *  it shows in the water: where the ray off the water meets it, how much
 *  light falls there (most straight over a light).
 */
vec3 cave_roof(vec2 gp, vec3 N) {
	vec3  r   = reflect(-V, N);
	float H   = clamp(env.w, 16.0, 64.0);
	vec3  Pc  = vec3(gp + r.xy * (H / max(r.z, 0.2)), H);
	vec3  sum = vec3(0.0);
	for (int i = 0; i < min(light_count(), 8); i++) {
		vec4  lp   = lights[3 * i];
		vec4  lc   = lights[3 * i + 1];
		vec3  d    = lp.xyz - Pc;
		float dist = length(d);
		if (dist >= lp.w) {
			continue;
		}
		float up = clamp(-d.z / max(dist, 0.001), 0.0, 1.0);    // (The rock faces down.)
		sum += lc.rgb * falloff(dist, lp.w) * (0.3 + 0.7 * up);
	}
	// (Rough, mottled rock, greyish brown.)
	vec2  wc   = Pc.xy + env2.zw;
	float rock = 0.25 + 1.1 * fbm(wc * 0.09 + 3.0) * (0.7 + 0.6 * noise(wc * 0.45));
	return (sum * 0.3 * rock + sky.rgb * 0.1) * vec3(0.95, 0.88, 0.8);
}

/*
 *  Is there water round someone's feet (not just mud or stones)?  0-1.
 */
float water_round(vec4 A) {
	ivec2 size = ivec2(tex_size.xy);
	float n    = 0.0;
	for (int k = 0; k < 12; k++) {
		vec2 d = vec2(cos(float(k) * 0.5236), sin(float(k) * 0.5236)) * (A.w + 2.5);
		n += texelFetch(u_mask, clamp(ivec2(floor(A.xy - A.z + d)), ivec2(0), size - 1), 0).r > 0.5 ? 1.0 : 0.0;
	}
	return smoothstep(3.0, 7.0, n);
}

// Foam texture, 0-1: soft, broad patches (not fine bubbles), slowly
// changing shape.
float bubbles(vec2 p, float t) {
	float a = noise(p * 0.35 + vec2(t * 0.15, -t * 0.1));
	float b = noise(p * 0.8 - vec2(t * 0.25, t * 0.2));
	return smoothstep(0.3, 0.75, a * 0.7 + b * 0.45);
}

// How bright the art is at texel t (its "height": the tops of stones,
// tiles and planks are light, the joints between them dark).
float art_lum(ivec2 t) {
	ivec2 size = ivec2(tex_size.xy);
	return dot(texelFetch(u_palette, ivec2(int(texelFetch(u_index, clamp(t, ivec2(0), size - 1), 0).r * 255.0 + 0.5), 0), 0).rgb,
			   vec3(0.299, 0.587, 0.114));
}

/*
 *  How high the surface at texel t stands among its neighbours, judging by
 *  its brightness (the joints between stones are dark, their tops light).
 */
float stone_height(ivec2 t) {
	float c   = art_lum(t);
	float avg = 0.0;
	for (int k = 0; k < 4; k++) {
		avg += art_lum(t + ivec2(k == 0 ? 2 : k == 1 ? -2 : 0, k == 2 ? 2 : k == 3 ? -2 : 0));
	}
	return c - avg * 0.25;
}

/*
 *  How the surface at texel t (whose surface plane is g) slopes, judging by
 *  the art's relief: the same slope lighting.frag tilts its normal by to
 *  light each stone, so the two agree.  Only between texels of the same
 *  surface (not across an outline onto what's behind); gentler on paving,
 *  whose stones are small.
 */
vec2 art_slope(ivec2 t, vec4 g) {
	ivec2 size = ivec2(tex_size.xy);
	float z    = g.r * 255.0;
	int   mat  = material_of(g);
	float h0   = art_lum(t);
	float l[8];
	for (int k = 0; k < 8; k++) {
		int   r    = k < 4 ? 1 : 2;
		int   kk   = k & 3;
		ivec2 q    = t + ivec2(kk == 0 ? r : kk == 1 ? -r : 0, kk == 2 ? r : kk == 3 ? -r : 0);
		vec4  gq   = texelFetch(u_gbuf, clamp(q, ivec2(0), size - 1), 0);
		bool  same = abs(gq.r * 255.0 - z) < 2.5 && material_of(gq) == mat && (flags_of(gq) & UNLIT) == 0;
		l[k]       = same ? art_lum(q) : h0;
	}
	float k_   = (flags_of(g) & GROUND) != 0 ? 1.4 : 2.4;
	vec2  grad = vec2(l[0] - l[1] + 0.5 * (l[4] - l[5]), l[2] - l[3] + 0.5 * (l[6] - l[7])) * 0.5;
	return clamp(grad * k_, vec2(-1.0), vec2(1.0));
}

/*
 *  Is floor point P under a roof hidden while the Avatar's inside?
 */
bool under_roof(vec3 P) {
	return roof_above(P) > P.z + 2.0 && roof_over(P);
}

/*
 *  People wading: rings of ripples spreading from where they've been (one
 *  every half second or so as they walk, slowly when they stand), and a
 *  lap of foam round their legs.  And where a fish broke the water, a few
 *  rings spreading and a fleck of foam.  Returns the slope to add (xy) and
 *  foam (z).
 */
vec3 wading(vec2 gp, float time) {
	vec2  slope = vec2(0.0);
	float foam  = 0.0;
	for (int i = 0; i < int(counts.z + 0.5); i++) {
		vec4 A      = walkers[2 * i];
		vec4 B      = walkers[2 * i + 1];
		int  ground = int(B.z + 0.5);
		if (ground == 5) {
			vec2  d    = gp - A.xy;
			float dl   = length(d);
			float size = A.w * 0.5;    // (1 a fish's splash, less a frog's.)
			if (dl < 40.0) {
				for (int k = 0; k < 3; k++) {
					float age = B.w - float(k) * 0.22;    // (Each ring a moment after the last.)
					if (age > 0.0) {
						float rr   = 1.0 + age * 12.0 * mix(0.7, 1.0, size);
						float ring = exp(-pow((dl - rr) * 0.9, 2.0)) * exp(-age * 1.6) * size;
						slope += d / max(dl, 0.01) * ring * 0.6 * cos((dl - rr) * 1.8);
						if (k == 0) {    // (The first broken into foam a moment, in flecks.)
							foam += ring * 0.6 * size * exp(-age * 4.0) * smoothstep(0.35, 0.65, noise(gp * 0.9 + A.xy));
						}
					}
				}
				foam += exp(-dl * dl * 0.25 / size) * 0.8 * size * size * exp(-B.w * 4.0) * (0.3 + smoothstep(0.3, 0.6, noise(gp * 1.3 + A.yx)));
			}
			continue;
		}
		if (ground == 4) {
			// A ship's wake.  Behind the stern, a trail of churned water:
			// streaks of foam drawn out along the way it's going, breaking up
			// and fading as the trail widens.  From the hull, the two arms of
			// the V (about 19.5 degrees each side): lines of little crests.
			// Along the hull's sides, a thin curl of white pushed up.
			float speed = length(B.xy);
			vec2  dir   = hull_way(B.xy / max(speed, 0.01), B.w);
			vec2  perp  = vec2(-dir.y, dir.x);
			vec2  rel   = gp - (A.xy - A.z);
			float half_len = hull_half_length(B.w);
			float along = -dot(rel, dir) - half_len;    // Distance behind the stern.
			float acr   = dot(rel, perp);
			float beam  = A.w * 0.6;               // The hull's half width (oars stick out).
			float sp    = smoothstep(2.0, 12.0, speed);
			if (along > -2.0 * half_len - 6.0 && along < 160.0 && abs(acr) < beam + 0.36 * max(along, 0.0) + 8.0) {
				float behind = max(along, 0.0);
				float fade   = (1.0 - smoothstep(10.0, 160.0, behind)) * smoothstep(-6.0, 4.0, along);
				// In the wake's own frame, moving with the water left behind.
				vec2  q      = vec2(acr, behind + time * speed * 0.15);
				float w      = beam * (0.75 + 0.02 * behind);
				float trail  = exp(-acr * acr / (w * w) * 2.2);
				float streak = noise(vec2(q.x * 0.55, q.y * 0.07)) * 0.6 + noise(vec2(q.x * 1.3 + 7.0, q.y * 0.15)) * 0.4;
				float clumps = bubbles(gp * 1.2 + dir * time * speed * 0.15, time);
				float churn  = trail * fade * smoothstep(0.35, 0.75, streak * 0.7 + clumps * 0.5 - behind * 0.002);
				foam += churn * mix(0.3, 0.12, smoothstep(0.0, 120.0, behind)) * sp;    // (A sailing ship: little froth.)
				slope += perp * (noise(vec2(q.x * 0.4, q.y * 0.2 - time)) - 0.5) * trail * fade * 0.7 * sp;
				// The arms of the V: thin, broken lines of crests (unless the
				// wake's waves are drawn, wake.frag: then they make the arms).
				if (wake_info.y <= 0.0) {
					float edge   = beam + 0.354 * behind;
					float arm    = exp(-pow((abs(acr) - edge) / (0.9 + 0.025 * behind), 2.0)) * fade;
					float crests = smoothstep(0.2, 0.9, sin(behind * 0.75 - abs(acr) * 0.5 + time * 5.0)) * smoothstep(0.3, 0.6, noise(vec2(behind * 0.12, acr * 0.1) + time * 0.2));
					foam += arm * crests * 0.5 * (1.0 - smoothstep(30.0, 140.0, behind)) * sp;
					slope += perp * sign(acr) * arm * 0.5 * sp;
				}
				// Along the hull: a thin curl of white, strongest at the bow.
				float hull  = exp(-pow((abs(acr) - beam * 1.05) / 1.1, 2.0)) * (1.0 - step(0.0, along)) * step(-2.0 * half_len - 2.0, along);
				float bow   = smoothstep(-half_len, -2.0 * half_len, along);
				foam += hull * (0.1 + 0.25 * bow) * smoothstep(0.3, 0.7, noise(vec2(along * 0.3 + time * 3.0, acr))) * sp;
			}
			continue;
		}
		if (ground != 1 && ground != 2) {
			continue;
		}
		vec2 rel = gp - A.xy;
		if (dot(rel, rel) > 45.0 * 45.0) {
			continue;
		}
		float speed  = length(B.xy);
		float moving = smoothstep(1.0, 6.0, speed);
		// (A steady beat, so the rings never run backwards as they start or
		// stop walking.)
		const float period = 0.6;
		float phase  = mod(time + float(i) * 0.37, period);
		for (int k = 0; k < 5; k++) {
			float age  = phase + float(k) * period;    // Rings made k steps ago.
			vec2  c    = A.xy - B.xy * age;            // Where they were then.
			float rr   = A.w * 0.8 + age * 10.0;
			vec2  d    = gp - c;
			float dl   = length(d);
			float ring = exp(-pow((dl - rr) * 0.8, 2.0)) * exp(-age * 1.4) * mix(0.35, 1.0, moving) * (k == 0 || moving > 0.3 || (k & 1) == 0 ? 1.0 : 0.0);
			slope += d / max(dl, 0.01) * ring * 0.55 * cos((dl - rr) * 1.8);
		}
		// A soft collar of churned water round the legs.
		float dl = length(rel) - A.w * 0.9;
		foam += exp(-dl * dl * 0.35) * (0.12 + 0.25 * moving) * (0.75 + 0.25 * sin(time * 3.0 + atan(rel.y, rel.x) * 3.0));
	}
	return vec3(slope, foam);
}

// The light on open water nearby (for things seen through it).
vec3 E_water(vec2 gp) {
	return sky.rgb + bounce.rgb + key_light_up() * 0.5;
}

/*
 *  Is this a person's pixel below the waterline where they're wading?
 *  Returns how far under (0 = not) and, in 'swamp', if it's swamp water.
 */
float submerged(vec3 P, out bool swamp) {
	swamp = false;
	for (int i = 0; i < int(counts.z + 0.5); i++) {
		vec4 A      = walkers[2 * i];
		vec4 B      = walkers[2 * i + 1];
		int  ground = int(B.z + 0.5);
		// (Legs are drawn reaching out of the box a little.)
		if ((ground != 1 && ground != 2) || length(P.xy - A.xy) > A.w * 2.0 + 7.0) {
			continue;
		}
		float line = A.z + (ground == 2 ? 4.0 : 3.5);    // The waterline (knee deep).
		swamp      = ground == 2;
		return clamp(line - P.z, 0.0, 6.0) * water_round(A);
	}
	return 0.0;
}

// What a mirroring surface at gp, 'z0' high in the world, with normal N
// reflects: the things standing over it (the shore, walls, people), or the
// sky.  'found' is 1 if it's something standing.  The ray goes up 'steps'
// steps of 'stride' units; 'phase' (0-1) shifts them, so several samples
// with different phases don't all step alike (which shows as stairs) and
// can take bigger steps.  Only surfaces higher than 'min_z' count (a wet
// floor shouldn't mirror the floor beside it; -1 for anything).  The ray
// goes up the screen 2 texels up and left for each unit of height, as one
// off level ground does, and 'drift' more (ray_drift, for a tilted mirror;
// 0 for the level one).  'band' is how far under a surface's top the ray
// still counts as meeting it: anything (1000) takes the first thing the
// ray enters, so a hull or a quay met from the side smears its edge along
// the whole ray; a few units makes the ray go on in to where the surface
// is at its own height, and mirrors the thing as an image.  'reach' is
// the height (world units) the image has faded out by: from high above,
// water shows only the foot of what stands at its edge.
vec3 reflection(
		vec2 gp, float z0, float min_z, vec3 N, vec2 drift, bool actors, float phase, int steps, float stride, float band,
		float reach, out float found) {
	vec3 r     = reflect(-V, N);
	vec2 start = gp + N.xy * 3.0;
	vec3 refl  = reflected_sky(r);
	found      = 0.0;
	for (int i = 1; i <= steps; i++) {
		float t = (float(i) - phase) * stride;    // Height of the ray above the surface, world units.
		vec2  s = start + (drift - 2.0) * t;
		if (!in_view(s)) {
			break;
		}
		vec4 gs = texelFetch(u_gbuf, ivec2(floor(s)), 0);
		// (Not people on rippling water: their reflections only smear.)
		if ((flags_of(gs) & (actors ? UNLIT : (UNLIT | ACTOR))) != 0 || watery(ivec2(floor(s)))) {
			continue;
		}
		float zf = gs.r * 255.0;
		float zb = gs.g * 255.0;
		float h  = z0 + t;    // Where the ray is, in the world.
		if (zf > min_z && h <= zf + 0.75 && h >= max(zb - 3.0, zf - band)) {
			// (The sea's image is taken softly, and its brights eased: the lit
			// image is in the light's own range, several times white where the
			// sun is on stone or wood, and the ripples scattered such pixels into
			// a mottle of clipped specks that looked painted on.)
			vec3 image = texture(u_lit, lit_uv(s)).rgb;
			if (band < 100.0) {
				vec3 sum = image * 2.0;
				for (int j = 0; j < 8; j++) {
					float a = float(j) * 0.785398;
					sum += texture(u_lit, lit_uv(s + vec2(cos(a), sin(a)) * 2.5)).rgb;
				}
				image = sum / 10.0;
				image = image / (1.0 + 0.5 * image);    // (A soft knee: 1 stays 0.67, 4 comes to 1.3.)
			}
			refl  = mix(refl, image, 1.0 - smoothstep(0.5 * reach, reach, t));    // Fades with height.
			found = 1.0;
			break;
		}
	}
	return refl;
}

// Where the ray a mirror with normal N reflects goes on the screen for each
// unit of height, beyond where one off a level mirror goes: a stone tilted
// one way sends the image of what stands over it another.
vec2 ray_drift(vec3 N) {
	vec3 r = reflect(-V, N);
	r.z    = max(r.z, 0.2);
	return clamp((r.xy - r.z) / r.z + 2.0, vec2(-3.0), vec2(3.0));
}

// Ground reflections start at the height of the reflecting surface.
// Include people, even on a raised street.
vec3 floor_reflection(vec2 gp, float z, vec3 N, vec2 drift, float phase, int steps, float stride, out float found) {
	return reflection(gp, z, z - 1.0, N, drift, true, phase, steps, stride, 1000.0, 80.0, found);
}


/*
 *  The sea's simulation, to look at (sea_info.z): 1 its surface (red
 *  above rest, blue below; the wash on the sand cyan), 2 the flow (red
 *  east, green south), 3 the foam (whitewater red, lace green, wet sand
 *  blue, breaking white), 4 the bed (blue down to the open sea's depth,
 *  orange up the beach).  Walls purple.
 */
vec3 sea_debug(vec2 gp, vec3 lit) {
	vec4  s    = texelFetch(u_sea, ivec2(floor(gp)), 0);
	vec4  f    = texture(u_foam, gp / tex_size.xy);
	int   mode = int(sea_info.z + 0.5);
	float h    = sea_depth(s);
	vec3  base = vec3(dot(lit, vec3(0.2126, 0.7152, 0.0722))) * 0.4;
	if (sea_wall(s.a)) {
		return vec3(0.4, 0.0, 0.4);
	}
	if (mode == 1) {
		if (s.a >= 0.0) {
			return h > SEA_DRY ? vec3(0.0, 0.6, 0.6) * (0.3 + h * 4.0) : base;
		}
		return vec3(max(s.r, 0.0) * 2.0, 0.08, max(-s.r, 0.0) * 2.0 + 0.1);
	}
	if (mode == 2) {
		return h > SEA_DRY ? vec3(0.5 + 0.12 * s.gb, 0.2) : base;
	}
	if (mode == 3) {
		return base + vec3(f.r, f.g, f.b * 0.4) + vec3(f.a);
	}
	if (mode == 5) {    // (Raw: whitewater / 4, lace / 4, breaking.)
		return vec3(f.r * 0.25, f.g * 0.25, f.a);
	}
	return clamp(-s.a / SEA_DEEP, 0.0, 1.0) * vec3(0.2, 0.4, 1.0) + clamp(s.a, 0.0, 1.0) * vec3(1.0, 0.7, 0.3);
}

/*
 *  The simulation at game texel position gp (bilinear, leaving walls out:
 *  their bed would bend the water's depth round them).  A wall's bed if
 *  it's all walls.
 */
vec4 sea_at(vec2 gp) {
	vec2  x   = gp - 0.5;
	ivec2 i   = ivec2(floor(x));
	vec2  f   = x - floor(x);
	vec4  sum = vec4(0.0);
	float n   = 0.0;
	for (int k = 0; k < 4; k++) {
		ivec2 o = ivec2(k & 1, k >> 1);
		vec4  s = texelFetch(u_sea, sea_clamp(i + o), 0);
		float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) * (sea_wall(s.a) ? 0.0 : 1.0);
		sum += s * w;
		n += w;
	}
	return n > 0.001 ? sum / n : vec4(0.0, 0.0, 0.0, SEA_WALL);
}

// A texture of the simulation at gp, smoothed (cubic B-spline, from four
// bilinear taps): its slopes don't show the texels.
vec4 sea_smooth(sampler2D tex, vec2 gp) {
	vec2 x  = gp - 0.5;
	vec2 i  = floor(x);
	vec2 f  = x - i;
	vec2 f2 = f * f;
	vec2 f3 = f2 * f;
	vec2 w0 = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;
	vec2 w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;
	vec2 w2 = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;
	vec2 w3 = f3 / 6.0;
	vec2 g0 = w0 + w1;
	vec2 g1 = w2 + w3;
	vec2 h0 = (i - 0.5 + w1 / g0) / tex_size.xy;
	vec2 h1 = (i + 1.5 + w3 / g1) / tex_size.xy;
	return g0.y * (g0.x * texture(tex, h0) + g1.x * texture(tex, vec2(h1.x, h0.y)))
		   + g1.y * (g0.x * texture(tex, vec2(h0.x, h1.y)) + g1.x * texture(tex, h1));
}

// The slope of the simulated water's surface at gp.
vec2 sea_slope(vec2 gp) {
	const float e = 0.75;
	return vec2(sea_smooth(u_sea, gp + vec2(e, 0.0)).r - sea_smooth(u_sea, gp - vec2(e, 0.0)).r,
				sea_smooth(u_sea, gp + vec2(0.0, e)).r - sea_smooth(u_sea, gp - vec2(0.0, e)).r)
		   / (2.0 * e);
}

/*
 *  Foam's own pattern at world point p, for so much whitewater and lace
 *  (sea_foam.frag): how thick it is there (0 none, about 1 thick).
 *  Whitewater is lumpy and nearly solid; as it thins to lace it opens into
 *  a web of bubbles round holes of clear water, the strands thinning and
 *  breaking as it goes.  Out at sea ('deep' 1), what's left of a whitecap
 *  is torn into streaks along the wind instead, a froth of fine bubbles.
 */
float foam_thickness(vec2 p, float white, float lace, float time, float deep) {
	// Whitewater: churning lumps, ragged at the edges.
	float lumps = fbm(p * 0.45 + vec2(time * 0.35, -time * 0.25)) + 0.35 * noise(p * 1.6 - time * 0.7);
	float w     = smoothstep(0.5, 0.95, lumps + 0.35 * min(white, 1.2)) * min(white * 1.2, 1.3);
	// Lace: strands round holes of all sizes, curving (the tiling warped),
	// thicker in places, knotted where they meet; fine bubbles between.
	vec2  q     = p + 2.6 * vec2(noise(p * 0.15 + 1.3), noise(p * 0.15 + 8.9)) + 0.9 * vec2(noise(p * 0.5 + 4.1), noise(p * 0.5 + 6.6));
	float lw    = clamp(lace * 1.3, 0.0, 1.0);
	float width = (0.03 + 0.16 * lw) * (0.6 + 0.8 * noise(p * 0.6 + 4.2));
	float big   = cell_edges(q * 0.28);
	float web   = 1.0 - smoothstep(width, width + 0.12, big);
	web += 0.55 * (1.0 - smoothstep(width * 0.8, width * 0.8 + 0.1, cell_edges(q * 0.75 + 7.3))) * smoothstep(0.3, 0.9, lw);
	web += 0.25 * smoothstep(0.6, 0.9, noise(p * 2.3 + time * 0.2)) * lw;    // (Bubbles.)
	web *= smoothstep(0.15, 0.55, noise(p * 0.2 + 3.1) * 0.7 + lw * 0.55);    // (Broken up as it thins.)
	if (deep > 0.01) {
		// (Thin lines drawn out along the wind, and specks.)
		vec2  wd     = normalize(wind());
		vec2  r      = vec2(dot(p, wd), dot(p, vec2(-wd.y, wd.x)));
		float ridge  = 1.0 - abs(2.0 * noise(r * vec2(0.06, 0.55) + 3.7) - 1.0);
		float streak = smoothstep(0.86 - 0.1 * lw, 0.97, ridge) * smoothstep(0.3, 0.6, noise(r * vec2(0.1, 0.2) + 9.1));
		float specks = smoothstep(0.82 - 0.15 * lw, 0.95, noise(p * 2.2 + time * 0.2));
		web          = mix(web, max(streak, specks * 0.7), deep);
	}
	float l = min(web, 1.0) * min(lace * 1.6, 1.0);
	return max(w, l) + 0.25 * w * l;
}

/*
 *  The foam's pattern carried along by the flow 'vel' (texels a second):
 *  two copies, each carried for a while and then started afresh elsewhere,
 *  taking turns, so it moves with the water without being stretched out.
 *  Returns the thickness and its slope (xy, per texel).
 */
vec3 foam_carried(vec2 p, vec2 vel, float white, float lace, float time, float deep) {
	const float period = 2.4;
	vec3        sum    = vec3(0.0);
	// (Each place on its own clock: on one clock for the whole sea, every
	// patch of foam in view breathed in step as its pattern crossed over.)
	float       ph_off = noise(p * 0.03 + 17.0);
	float       ph0    = fract(time / period + ph_off);
	for (int k = 0; k < 2; k++) {
		float ph = fract(ph0 + 0.5 * float(k));
		float n  = floor(time / period + ph_off + 0.5 * float(k)) + 0.5 * float(k);
		vec2  q  = p - vel * ph * period + vec2(hash11(n * 1.7), hash11(n * 3.1 + 5.0)) * 61.0;
		float wt = k == 0 ? 1.0 - abs(ph0 * 2.0 - 1.0) : abs(ph0 * 2.0 - 1.0);
		if (wt < 0.01) {
			continue;
		}
		const float e = 0.35;
		float t0 = foam_thickness(q, white, lace, time, deep);
		float tx = foam_thickness(q + vec2(e, 0.0), white, lace, time, deep);
		float ty = foam_thickness(q + vec2(0.0, e), white, lace, time, deep);
		sum += wt * vec3(t0, (tx - t0) / e, (ty - t0) / e);
	}
	return sum;
}

/*
 *  Foam over 'under' (the water or the wet sand it lies on): lit as a
 *  layer of bubbles with some body to it.  Its strands and lumps catch the
 *  light on the side towards it, are darker in their hollows, let the water
 *  show through where they're thin, and sparkle where fresh.  'T' is from
 *  foam_carried, 'fresh' how much is whitewater, 'reach' how much of the
 *  sun (or moonlight) gets there (shadows), 'wp' the world point.
 */
vec3 foam_over(vec3 under, vec3 T, float fresh, float reach, vec2 wp, float time) {
	float alpha = 1.0 - exp(-T.x * 3.2);
	if (alpha < 0.002) {
		return under;
	}
	vec3  N     = normalize(vec3(-T.yz * 0.9, 1.0));
	vec3  L     = key_dir();
	float body  = smoothstep(0.0, 1.1, T.x);
	vec3  light = key_light() * max(dot(N, L), 0.0) * reach * mix(0.7, 1.0, body)
				 + (sky.rgb + bounce.rgb) * mix(0.55, 1.0, body);
	vec3  albedo = mix(vec3(0.5, 0.54, 0.53), vec3(0.64, 0.67, 0.68), smoothstep(0.0, 0.8, fresh));
	vec3  c      = albedo * light;
	// (Thin, it's lit from within by the water under it; never darker.)
	c = max(mix(c * 0.7 + under * 1.2, c, smoothstep(0.15, 0.8, T.x)), under * 1.15);
	vec3 H = normalize(normalize(sun_dir.xyz) + vec3(0.57735));
	c += sun_color.rgb * glitter(wp * 1.6, time * 0.4, N, H, 0.45) * 2.5 * smoothstep(0.3, 1.0, fresh) * reach;
	return mix(under, c, alpha);
}

// Gather a single diffuse bounce from the lit image before reflections.
// Stay on the same floor and inside the room. Midpoint tests stop
// light from crossing a wall, and people never leave coloured trails.
vec3 indoor_bounce(vec2 gp, ivec2 gt, vec4 g) {
	float z = g.r * 255.0;
	vec3 P = vec3(gp + z, z);
	if ((flags_of(g) & (ACTOR | FLOATING | UNLIT)) != 0
		|| (material_of(g) != MAT_SOLID && material_of(g) != MAT_POLISHED)
		|| room_kind(P.xy) != 2 || !sheltered(P)) {
		return vec3(0.0);
	}
	const vec2 offsets[8] = vec2[8](
		vec2(4, 1), vec2(-4, -1), vec2(-1, 4), vec2(1, -4),
		vec2(7, -5), vec2(-7, 5), vec2(5, 7), vec2(-5, -7));
	vec3 sum = vec3(0.0);
	for (int i = 0; i < 8; ++i) {
		vec2 q = gp + offsets[i];
		if (!in_view(q)) {
			continue;
		}
		vec4 other = texelFetch(u_gbuf, ivec2(q), 0);
		float h = other.r * 255.0;
		vec2 delta = offsets[i] + (h - z);
		if ((flags_of(other) & (ACTOR | FLOATING | UNLIT)) != 0 || abs(h - z) > 9.0
			|| dot(delta, delta) > 150.0 || room_kind(P.xy + delta) != 2 || room_kind(P.xy + 0.5 * delta) != 2) {
			continue;
		}
		float mid = texelFetch(u_gbuf, ivec2(0.5 * (gp + q)), 0).r * 255.0;
		if (mid > max(z, h) + 4.0) {
			continue;
		}
		vec3 light = texture(u_lit, lit_uv(q)).rgb;
		// Limit the contribution of a single bright flame without
		// clipping its colour. Nearer samples have more weight.
		float peak = max(light.r, max(light.g, light.b));
		sum += light * (i < 4 ? 1.25 : 0.75) / (1.0 + 3.5 * peak);
	}
	int index = int(texelFetch(u_index, gt, 0).r * 255.0 + 0.5);
	vec3 receiver = texelFetch(u_palette, ivec2(index, 0), 0).rgb;
	return sum * (0.012 + 0.049 * receiver);
}

// Snow and glacier ice share a surface. Powder shifts downwind over
// fixed plates, so gusts uncover the same cracks each time.
bool glacier_floor(vec4 g) {
	return material_of(g) == MAT_SNOW && (flags_of(g) & (GROUND | ACTOR | FLOATING | UNLIT | BARE)) == GROUND;
}

vec3 glacier(vec3 lit, vec2 gp, vec2 p, float z, float inland) {
	vec2 axis = normalize(wind());
	vec2 grain = vec2(dot(p, axis), dot(p, vec2(-axis.y, axis.x)));
	vec2 warp = vec2(noise(p * 0.077), noise(p * 0.13 + 7.0)) - 0.5;
	grain += 4.0 * warp;
	float streak = noise(grain * vec2(0.055, 0.43));
	float bed = fbm(grain * vec2(0.025, 0.081)) + 0.09 * (streak - 0.5);
	float edge = 1.0 - smoothstep(0.5, 9.0 + 14.0 * bed, inland);
	float gale = fx_wind() ? winter.x : 0.0;
	float scour = bed;
	if (fx_wind()) {
		float travel = dot(wind_travel(), axis);
		float gust = noise((grain - vec2(travel, 0.0)) * vec2(0.037, 0.17));
		scour += 0.115 * gale + (gust - 0.5) * (0.075 + 0.21 * gale);
	}
	float powder = clamp(snow_on_ground(p) + 0.3 * weather.y, 0.0, 1.0);
	scour -= powder * (0.23 - 0.11 * gale);
	float compact = smoothstep(0.545, 0.76, scour);
	float bare = max(compact, edge * smoothstep(0.16, 0.56, bed + 0.29 * edge - 0.19 * powder));
	if (bare < 0.005) {
		return lit;
	}

	// Approximate subsurface scattering from the lit snow. Sample
	// farther towards the light, rejecting sprites and height breaks.
	// Keep most of the local shading, including the hollows of prints.
	vec2 light = key_dir().xy;
	vec2 side = vec2(-light.y, light.x);
	vec3 sum = lit * 2.0;
	float weight = 2.0;
	for (int i = 0; i < 4; ++i) {
		vec2 offset = i == 0 ? 5.5 * light : i == 1 ? -2.0 * light : light + (i == 2 ? 3.0 : -3.0) * side;
		vec2 q = gp + offset;
		if (in_view(q)) {
			vec4 g = texelFetch(u_gbuf, ivec2(q), 0);
			if (glacier_floor(g) && abs(g.r * 255.0 - z) < 2.5) {
				sum += textureLod(u_lit, lit_uv(q), 0.0).rgb;
				weight += 1.0;
			}
		}
	}
	vec3 diffuse = mix(lit, sum / weight, 0.26 + 0.49 * edge);
	float depth = (0.36 + 0.94 * edge) * (0.8 + 0.52 * bed + 0.3 * warp.x);
	vec3 ice = diffuse * exp(-vec3(1.02, 0.42, 0.155) * depth);
	// A thin lip transmits more blue-green light than the deep face.
	float rim = exp(-0.49 * inland);
	ice += diffuse * vec3(0.08, 0.34, 0.38) * rim;
	float crack = fracture((p + 3.2 * warp) * vec2(0.037, 0.055));
	float split = (0.34 + 0.66 * edge) * smoothstep(-0.34, 0.17, warp.y);
	float seam = 1.0 - smoothstep(0.0, 0.036, crack);
	float lip = 1.0 - smoothstep(0.0, 0.031, abs(crack - 0.05));
	ice *= 1.0 - 0.39 * seam * split;
	ice += diffuse * (vec3(0.42, 0.37, 0.26) * lip * split + 0.12 * smoothstep(0.67, 0.97, streak));
	return mix(lit, ice, bare);
}

// A slow shared current, with a different roll and heave for each
// floe. Leave room inside the cell for its whole swing and skirt.
vec3 drift_ice(vec3 water, vec3 E, vec2 wp, float time, float pack) {
	vec2 current = vec2(0.19, 0.075) * time;
	if (fx_wind()) {
		current += 0.085 * wind_travel();
	}
	// Stagger the rows so a straight coast doesn't pick out a line
	// of equally spaced floes. Transform back before the upward roll.
	const mat2 grid = mat2(0.8, 0.6, -0.6, 0.8);
	vec2 q = grid * (wp - current) / 20.0;
	q.x += hash12(vec2(floor(q.y), 27.1));
	vec2 cell = floor(q);
	float seed = hash12(cell);
	if (seed < 0.23) {
		return water;
	}
	float size = hash12(cell + 14.3);
	float radius = 1.08 + 2.85 * size * size;
	vec2 jitter = vec2(hash12(cell + 3.1), hash12(cell + 8.3)) - 0.5;
	float phase = time * (0.53 + 0.41 * size) + 6.28 * seed;
	float heave = sin(phase);
	vec2 r = (fract(q) - 0.5) * 20.0 - (10.0 - 6.0 * size) * jitter;
	r = transpose(grid) * r;
	r -= vec2(1.13 * cos(0.69 * phase + seed), 0.64 * heave);
	float angle = seed * 9.0 + 0.36 * sin(phase * 0.43) + 0.08 * heave;
	vec2 f = mat2(cos(angle), sin(angle), -sin(angle), cos(angle)) * r;
	f.y *= 1.36 + 0.36 * jitter.y + 0.12 * cos(phase);
	float d = max(max(abs(f.x), abs(f.y)), max(abs(f.x + f.y) * 0.67, abs(f.x - f.y) * 0.81));
	d += 0.36 * (noise(f * 1.3 + seed * 31.0) - 0.5) - radius;
	float skirt = 1.0 - smoothstep(-0.2, 1.1, d);
	float cover = 1.0 - smoothstep(-0.42, 0.15, d);
	float top = 1.0 - smoothstep(-1.22, -0.34, d + 0.21 * r.y + 0.12 * heave);
	vec3 cap = vec3(0.23, 0.34, 0.41) * (0.87 + 0.24 * seed + 0.1 * heave);
	vec3 ice = E * mix(vec3(0.036, 0.112, 0.16), cap, top);
	vec3 below = water * 0.46 + E * vec3(0.009, 0.039, 0.05);
	return mix(water, mix(mix(water, below, skirt), ice, cover), pack);
}

// The seabed stays in the world. The surface bends the view of it, while
// current bends the tips of the eelgrass and leaves its roots in place.
vec3 tidal_bed(vec3 sand, vec3 light, vec2 p, float time) {
	float patchiness = noise(p * 0.044 + 7.3);
	// Offset the rows and bend them around sand pockets. Fade before
	// the cell boundary, including the shadow and the longest blades.
	vec2 grid = p + 2.8 * vec2(patchiness, noise(p * 0.056 + 18.1));
	grid.x += 8.0 * hash11(floor(grid.y / 10.0));
	vec2 cell = floor(grid / 10.0);
	vec2 seed = vec2(hash12(cell), hash12(cell + 19.7));
	vec2 local = grid - (cell + 0.5) * 10.0;
	float border = 1.0 - smoothstep(4.0, 5.0, max(abs(local.x), abs(local.y)));
	vec2 q = local - (seed - 0.5) * 4.1;
	float tilt = (seed.y - 0.5) * 0.54;
	vec2 r = vec2(q.x + tilt * q.y, q.y - tilt * q.x);
	r *= vec2(0.94, 1.24 + 0.46 * seed.y);
	float radius = 0.8 + 2.05 * hash12(cell + 6.7) + 0.55 * (noise(p * 0.72) - 0.5);
	float rock = max(abs(r.x), max(abs(r.y), 0.77 * abs(r.x) + 0.60 * abs(r.y))) - radius;
	float cluster = border * smoothstep(0.42, 0.73, patchiness + 0.32 * (seed.y - 0.5));
	float shade = 1.0 - smoothstep(-0.2, 0.65, rock - 0.24 * (q.y + q.x));
	float face = 1.0 - smoothstep(-0.45, 0.14, rock + 0.32 * q.y);
	vec3 stone = light * mix(vec3(0.038, 0.052, 0.045), vec3(0.21, 0.18, 0.125), face * (0.51 + 0.49 * seed.y));
	sand = mix(sand * (1.0 - 0.5 * shade * cluster), stone, cluster * (1.0 - smoothstep(-0.22, 0.27, rock)));

	float grass = border * (1.0 - smoothstep(0.28, 0.56, patchiness)) * smoothstep(0.08, 0.46, seed.x);
	if (grass > 0.0) {
		float blade = 0.0;
		float sway = sin(time * 1.26 + dot(cell, vec2(0.71, 0.47)));
		for (int k = -1; k <= 1; ++k) {
			float side = float(k);
			float h = (1.7 - q.y) / (3.3 + 1.4 * fract(seed.x * 5.0 + side * 0.32));
			float x = q.x - side * (0.42 + 0.94 * h) - (0.74 * sway + tilt) * h * h;
			float width = mix(0.68, 0.16, clamp(h, 0.0, 1.0));
			blade = max(blade, (1.0 - smoothstep(width * 0.35, width + 0.17, abs(x)))
							 * smoothstep(-0.03, 0.11, h) * (1.0 - smoothstep(0.79, 1.0, h)));
		}
		sand = mix(sand, light * vec3(0.027, 0.094, 0.024), grass * blade);
	}
	return sand;
}

void main() {
	vec2  gp       = view_rect.xy + v_uv * view_rect.zw;    // Game texels.
	// (The scene's texel drawn here: a swaying tree's is a part of a texel off.)
	ivec2 gt       = ivec2(floor(swayed(u_index, gp)));
	vec2  wp       = gp + env2.zw;    // In the world: waves stay put as the view scrolls.
	vec4  surface  = texture(u_lit, v_uv);
	vec3  lit      = surface.rgb;
	if (sea_info.z > 8.5 && sea_info.z < 9.5) {    // (Debug: 9 the ships' wakes, wake.frag: height as grey, tumbling crests red.)
		vec4 WD = sea_smooth(u_wake, gp);
		o_color = vec4(vec3(0.5 + 2.0 * WD.r) + vec3(max(WD.a - 1.0, 0.0), 0.0, 0.3 * min(WD.a, 1.0)), 1.0);
		return;
	}
	if (sea_info.x > 0.5 && sea_info.z > 0.5 && sea_info.z < 5.5) {
		o_color = vec4(sea_debug(gp, lit), 1.0);
		return;
	}
	float time     = tex_size.z;
	vec4  sh       = texture(u_shore, gp / tex_size.xy);
	float sd       = sh.r;    // Distance to the shoreline: + in water, - on land.
	vec2  to_shore = length(sh.gb) > 0.01 ? normalize(sh.gb) : vec2(0.0);
	vec4 current = vec4(0.0);
	if (river_info.w > 0.5) {
		vec2 river_uv = (wp / 8.0 - river_info.xy) / max(river_info.z, 1.0);
		if (all(greaterThanEqual(river_uv, vec2(0.0))) && all(lessThan(river_uv, vec2(1.0)))) {
			current = texture(u_river, river_uv);
		}
	}
	float river = current.b;
	// The distance pass searches in rings, so its far distances and nearest
	// directions are discrete. Smooth the field used by waves, keeping the
	// original signed distance for the exact land/water boundary.
	float wave_distance = sd;
	if (abs(sd) < 90.0 && sh.a > 34.0 && river < 0.95) {
		float radius = mix(2.5, 10.0, smoothstep(12.0, 50.0, abs(sd)));
		vec2 dx = vec2(radius, 0.0);
		vec2 dy = vec2(0.0, radius);
		float centre = wave_distance_at(gp);
		float xp = wave_distance_at(gp + dx);
		float xm = wave_distance_at(gp - dx);
		float yp = wave_distance_at(gp + dy);
		float ym = wave_distance_at(gp - dy);
		vec2 gradient = vec2(xp - xm, yp - ym);
		if (length(gradient) > 0.1) {
			to_shore = normalize(gradient) * (sd >= 0.0 ? -1.0 : 1.0);
		}
		wave_distance = mix(sd, (centre * 4.0 + xp + xm + yp + ym) / 8.0, smoothstep(4.0, 18.0, abs(sd)));
	}
	vec2  shore_point = wp + to_shore * abs(sd);
	vec2  shoreward = sd >= 0.0 ? to_shore : -to_shore;
	float coast_phase = shore_phase(shore_point, 0.0, time);
	// Open water (the sea) gets swell and surf; narrow water (rivers,
	// ponds) is calm and flows along its banks.
	float open_    = smoothstep(34.0, 60.0, sh.a);
	// An authored river remains a river even where a bend widens beyond
	// the shore pass's width limit. Ponds have no directed flow path.
	open_ *= 1.0 - river;
	// Width alone also calls broad river bends 'sea'. Only an authored
	// coastline gets breakers and a beach wash; the rest keeps its current.
	float coast = coastal_of(texelFetch(u_gbuf, gt, 0)) ? 1.0 : 0.0;
	if (open_ > 0.0 && abs(sd) < 90.0) {
		for (int k = 0; k < 5; k++) {
			vec2 offset = k == 0 ? vec2(0.0) : vec2(k == 1 ? 3.0 : k == 2 ? -3.0 : 0.0, k == 3 ? 3.0 : k == 4 ? -3.0 : 0.0);
			ivec2 q = clamp(ivec2(shore_point - env2.zw + offset), ivec2(0), ivec2(tex_size.xy) - 1);
			coast = max(coast, coastal_of(texelFetch(u_gbuf, q, 0)) ? 1.0 : 0.0);
		}
	}
	float surf_sea = open_ * coast;
	float storm = sea_storm();
	vec2 flow = current.rg * 255.0 - 128.0;
	flow = length(flow) > 1.0 ? normalize(flow) : vec2(0.0);
	// Gently align with the bank, preserving the downstream sign of the
	// world flow map. In the centre, the path carries us through the bend.
	vec2 bank_flow = vec2(-to_shore.y, to_shore.x);
	bank_flow *= dot(bank_flow, flow) < 0.0 ? -1.0 : 1.0;
	flow = mix(flow, bank_flow, (1.0 - smoothstep(1.0, 7.0, sd)) * 0.35 * river);
	flow = length(flow) > 0.01 ? normalize(flow) : vec2(0.0);
	float through_cloud = texelFetch(u_mask, gt, 0).a;
	vec3  white    = sky.rgb + bounce.rgb + key_light_up() * through_cloud;    // Light on foam.
	// The sea near the shore as simulated (sea.glsl): its surface, flow and
	// bed here, its foam, and how deep the water is.
	bool  sim    = sea_info.x > 0.5;
	vec4  S      = sim ? sea_at(gp) : vec4(0.0, 0.0, 0.0, SEA_WALL);
	bool  sim_ok = sim && !sea_wall(S.a);
	vec4  F      = sim_ok ? max(sea_smooth(u_foam, gp), vec4(0.0)) : vec4(0.0);
	float sim_h  = sim_ok ? max(S.r - S.a, 0.0) : 0.0;

	if (!watery(gt)) {
		// The beach: wet sand along the waterline, and sheets of water
		// that wash up it with each wave and drain away.
		vec4 g = texelFetch(u_gbuf, gt, 0);
		if (roofs.z > 0.5 && env.x < 0.5 && fx_detail()) {
			lit += indoor_bounce(gp, gt, g);
		}
		// People wading: their legs below the waterline seen through the
		// water, dim and tinted, with a bright line where it meets them.
		if ((flags_of(g) & ACTOR) != 0) {
			float zs = g.r * 255.0;
			bool  swampy;
			float under = submerged(vec3(gp + zs, zs), swampy);
			if (under > 0.0) {
				// Below: seen through the water, fading into its colour the
				// deeper they go.
				vec3  water_c = E_water(gp) * (swampy ? vec3(0.012, 0.014, 0.007) : vec3(0.012, 0.035, 0.04));
				float deep    = smoothstep(0.0, 1.5, under);
				lit           = mix(lit, mix(lit * (swampy ? vec3(0.2, 0.2, 0.1) : vec3(0.3, 0.45, 0.48)), water_c, 0.35 + 0.4 * smoothstep(1.0, 5.0, under)), deep);
				// The waterline: a faint, broken glint where it meets them.
				float line = (1.0 - smoothstep(0.0, 0.35, under)) * step(0.5, fract(time * 1.3 + gp.x * 0.37));
				lit += white * (swampy ? 0.04 : 0.08) * line;
			}
			o_color = vec4(lit, 1.0);
			return;
		}
		if (fx_detail() && env.x < 0.5 && glacier_floor(g) && above_terrain(g, gt) < 3.0) {
			float z = g.r * 255.0;
			if (!sheltered(vec3(gp + z, z))) {
				// Raised surfaces have unknown shore distance. Interpolating
				// across them can produce a false coastline inland.
				bool shore = sd < 0.0 && sd > -25.0 && z < 3.0 && texelFetch(u_mask, gt, 0).g < 0.25
							 && texelFetch(u_shore, gt, 0).r > -25.0;
				lit = glacier(lit, gp, wp + z, z, shore ? -sd : 25.0);
			}
		}
		float sea = surf_sea;
		// (Not by swamp water: that's still.)
		ivec2 across = clamp(ivec2(floor(gp + to_shore * (1.0 - sd))), ivec2(0), ivec2(tex_size.xy) - 1);
		if (material_of(g) == MAT_SWAMP || (watery(across) && texelFetch(u_mask, across, 0).r < 0.9)) {
			sea = 0.0;
		}
		// Press the sand before drawing the foam or any standing water
		// over it. Loose grains at the wash line fill in quickly.
		if (fx_footsteps() && counts.w > 0.5 && sandy(material_of(g)) && (flags_of(g) & (GROUND | UNLIT)) == GROUND
			&& above_terrain(g, gt) < 3.0 && weather.w < 0.3 && env.x < 0.5) {
			float z = g.r * 255.0;
			float shore = (1.0 - smoothstep(1.0, 9.0, -sd)) * sea;
			float wash = sim_ok ? max(smoothstep(0.0, 0.035, sim_h), F.b * 0.65) : shore;
			float moisture = max(shore, sheltered(vec3(gp + z, z)) ? 0.0 : surface_wetness(wp + z));
			float desert = fx_detail() && material_of(g) == MAT_SAND ? desert_cover(gp + z) : 0.0;
			lit *= mix(sand_tracks(gp + z, moisture, desert), 1.0, clamp(wash, 0.0, 1.0));
		}
		if (sim_ok && (flags_of(g) & UNLIT) == 0 && g.r * 255.0 < 3.0 && material_of(g) != MAT_SWAMP
			&& sim_h + F.b + F.r + F.g > 0.003) {
			// The wash as simulated: a sheet of water running up the sand
			// and draining back, the sand dark where it's been, drying.
			float film = smoothstep(0.003, 0.03, sim_h);
			// A draining sheet leaves dark, saturated sand in its wake.
			// Coast tiles include painted sand as well as open water.
			float soaked = smoothstep(0.02, 0.94, F.b);
			float beach = (material_of(g) == MAT_SAND || coastal_of(g)) ? 1.0 : 0.0;
			float stain = max(soaked * mix(0.68, 1.0, beach), film);
			lit *= mix(vec3(1.0), vec3(0.46, 0.42, 0.38), stain);
			lit += reflected_sky(vec3(-V.xy, V.z)) * soaked * (1.0 - film) * beach * 0.035;
			vec2 vel = S.gb;
			vec3 Nf  = normalize(vec3(-0.5 * chop_slope(wp * 3.1 - vel * time * 0.3, time * 1.6) * film - sea_slope(gp) * 1.5, 1.0));
			// (The sheet reads as water: the sky in it, and the sand seen through
			// it tinted by the depth, so its edge shows as it runs up and back.)
			lit      = mix(lit, lit * 0.8 + reflected_sky(reflect(-V, Nf)) * 0.22, film * smoothstep(0.0, 0.08, sim_h));
			lit      = mix(lit, lit * vec3(0.6, 0.82, 0.86), 0.7 * smoothstep(0.04, 0.4, sim_h));
			lit += film * 0.54 * through_cloud
				   * (sun_color.rgb * pow(max(dot(Nf, glint_half(sun_dir.xyz, 0.6)), 0.0), 500.0)
					  + moon2_color.rgb * pow(max(dot(Nf, glint_half(moon2_dir.xyz, 0.6)), 0.0), 500.0));
			// Foam riding it, and left on the sand as it drains away.
			if (F.r + F.g > 0.01) {
				lit = foam_over(lit, foam_carried(wp, vel, F.r, F.g, time, 0.0), F.r, 1.0, wp, time);
			}
		} else if (!sim && sd > -9.0 && sd < 0.0 && (flags_of(g) & UNLIT) == 0 && g.r * 255.0 < 3.0 && sea > 0.0) {
			float land  = -sd;
			float runup = mix(4.0, 6.2, noise(wp * 0.048)) + 2.0 * storm;
			float damp = (1.0 - smoothstep(0.5, runup + 1.0, land)) * sea;
			lit *= mix(vec3(1.0), vec3(0.5, 0.46, 0.4), damp);
			float wave  = shore_wash(coast_phase);
			float reach = 0.2 + runup * wave;
			float film  = (1.0 - smoothstep(reach - 1.0, reach, land)) * sea;
			lit         = mix(lit, lit * 0.75 + reflected_sky(vec3(-V.xy, V.z)) * 0.08, film);
			// ...and the edge of each wash is a soft line of foam.
			float edge = film * (1.0 - smoothstep(0.0, 1.4, reach - land)) * smoothstep(0.15, 0.6, wave);
			vec2 foam_p = foam_coords(wp, shoreward, coast_phase);
			float lace = foam_lace(foam_p);
			float residue = film * wave * (1.0 - smoothstep(1.5, 5.0, land)) * 0.18;
			lit        = mix(lit, white * 0.65, clamp((edge * 0.65 + residue) * lace, 0.0, 0.55));
			// Glints off the thin water.
			vec3 Nf = normalize(vec3(-0.6 * chop_slope(foam_p * 3.1, time * 1.6), 1.0));
			lit += film * 0.54 * through_cloud
				   * (sun_color.rgb * pow(max(dot(Nf, glint_half(sun_dir.xyz, 0.6)), 0.0), 500.0)
					  + moon2_color.rgb * pow(max(dot(Nf, glint_half(moon2_dir.xyz, 0.6)), 0.0), 500.0));
		}
		// Rain puddles: shallow water over visible paving, with a subdued,
		// rough reflection and small rings wherever drops strike the surface.
		// In caves, still pools on the floor, the drips ringing them, the
		// torches and the rock round about mirrored in them.
		// The palette and G-buffer use projected game texels. Weather
		// patterns and roof tests use the point on the raised street.
		float floor_z = g.r * 255.0;
		vec3 floor_point = vec3(gp + floor_z, floor_z);
		vec2 street = wp + floor_z;
		int mat = material_of(g);
		float puddle_cover = 0.0;
		bool cave = env.x > 0.5;
		// Frozen puddles on the walkways (frame.glsl ice_at; lighting.frag
		// laid the stone under them and their white): the clear ice a
		// mirror, sharper than water, as it's still, but frozen in gentle
		// undulations, so what it mirrors wavers a little; the lamps in it,
		// and the sun glinting off its ridges.
		float ice_cover = 0.0;
		if (winter.z > 0.0 && !cave && fx_wet() && walkway(g) && above_terrain(g, gt) < 3.0 && !sheltered(floor_point)) {
			float frost;
			ice_cover = ice_at(street, stone_height(gt), frost);
			float clear_ = ice_cover * (1.0 - frost);
			if (clear_ > 0.0) {
				vec2  slope = 0.07 * (vec2(noise(street * 0.09 + 3.0), noise(street * 0.09 + 8.0)) - 0.5);
				vec3  N     = normalize(vec3(-slope, 1.0));
				vec3  refl  = vec3(0.0);
				float found = 0.0;
				for (int k = 0; k < 2; ++k) {
					float hit;
					vec2 offset = vec2(k == 0 ? -0.3 : 0.3, 0.0);
					refl += floor_reflection(gp + offset, floor_z, N, vec2(0.0), (float(k) + 0.5) / 2.0, 32, 1.75, hit) * 0.5;
					found += hit * 0.5;
				}
				// (The sky in it: the clouds drifting over, brighter towards
				// the horizon the way the ice tilts.)
				vec2  cw     = (street - N.xy * 10.0) * 0.012 + vec2(time * 0.01, time * 0.006);
				float clouds = smoothstep(0.4, 0.8, fbm(cw));
				vec3  sky_in = refl * (0.9 + 0.5 * clouds) * (1.0 + 4.0 * length(slope));
				refl         = mix(sky_in, refl * 0.95, found);
				float fresnel     = 0.02 + 0.98 * pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 5.0);
				float reflectance = clamp(0.45 + fresnel * 1.2 + 0.1 * found, 0.4, 0.68);
				vec3  c           = mix(lit, refl, reflectance);
				c += mirrored_lights(gp, floor_z, 0.06, N.xy * 3.0) * 0.4;
				vec3  H      = normalize(normalize(sun_dir.xyz) + V);
				float strong = smoothstep(0.6, 1.6, day_info.y);    // (Sunlight: not the moons.)
				c += sun_color.rgb * glitter(street, time * 0.15, N, H, 0.22) * 1.5 * smoothstep(0.1, 0.4, sun_dir.z) * strong * through_cloud;
				lit = mix(lit, c, clear_);
			}
		}
		if ((flags_of(g) & GROUND) != 0 && above_terrain(g, gt) < 3.0 && (weather.z > 0.15 || cave) && fx_wet()
			&& (mat == MAT_SOLID || mat == MAT_POLISHED || mat == MAT_TRACK) && ice_cover < 1.0
			&& (cave ? !under_roof(floor_point) : !sheltered(floor_point))) {
			float level = cave ? cave_pool_level(street) : street_level(street, ground_wetness(street), mat);
			float stone = stone_height(gt);
			if (!cave) {
				stone = street_stone(stone);
			}
			float pz = puddle_water(stone, level) * (1.0 - ice_cover);
			if (pz > 0.0) {
				puddle_cover = pz;
				float depth = clamp((level - stone) / 0.18, 0.0, 1.0);
				float pool = smoothstep(0.0, 0.075, level - stone);
				float rain = rain_at(street);
				vec3 rings = (cave ? drip_rings(street) : puddle_rings(street, time, rain)) * pool;
				vec4 steps = vec4(0.0);
				if (!cave && fx_footsteps() && counts.w > 0.5 && pool > 0.0) {
					// Even a shallow film carries the wave partway to the edge.
					steps = step_rings(floor_point.xy, mat) * smoothstep(0.0, 0.038, level - stone);
					rings.xy += steps.xy;
				}
				vec2 slope = (cave ? 0.025 : 0.045 + 0.09 * rain) * chop_slope(street * 1.6, time * 0.4) + rings.xy;
				if (!cave) {
					// Low undulations carry the reflected image across clear
					// water. The shallow perimeter stays nearly flat.
					vec2 wave = street - wind_travel() * 1.6;
					slope += pool * vec2(0.015, -0.008) * sin(dot(wave, vec2(0.33, -0.14)));
				}
				vec3 N = normalize(vec3(-slope, 1.0));
				// A small, stable blur rather than a sharp cutout of a wall or
				// person. Two shorter rays also bound the cost of rainy streets.
				vec3 refl = vec3(0.0);
				float found = 0.0;
				vec2 drift = cave ? vec2(0.0) : ray_drift(N) * 0.54;
				float rough = cave ? mix(0.2, 0.06, depth) : mix(0.35, 0.15, depth) + rain * 0.12;
				for (int k = 0; k < 2; ++k) {
					vec2 offset = vec2(k == 0 ? -1.0 : 1.0, k == 0 ? 0.45 : -0.45) * rough * 2.0;
					float hit;
					// Both street rays must start above the 0.75-texel
					// intersection tolerance or one reflects the floor itself.
					float phase = float(k) * 0.5 + (cave ? 0.25 : 0.13);
					refl += floor_reflection(gp + offset, floor_z, N, drift, phase, 24, 2.5, hit) * 0.5;
					found += hit * 0.5;
				}
				float fresnel = 0.02 + 0.98 * pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 5.0);
				float reflectance;
				vec3 bed;
				if (cave) {
					refl = mix(cave_roof(gp, N), refl * 0.88, found);
					reflectance = clamp(0.35 + fresnel * 1.4 + 0.23 * depth + 0.08 * found * pool, 0.35, 0.7);
					bed = lit * mix(0.7, 0.3, depth);
				} else {
					// The same clouds that cast shadows cross the reflected
					// sky. Only the rays that missed scenery see them.
					vec3 ray = reflect(-V, N);
					float clouds = 1.0 - cloud_light(vec3(street, floor_z), ray);
					vec3 sky_ref = reflected_sky(ray);
					vec3 cloud = sky.rgb * vec3(1.12, 1.16, 1.21) + key_light_up() * 0.11;
					// Under this steep viewing angle the road shows through
					// the sky, but silhouettes on its surface remain distinct.
					vec3 sky_image = mix(sky_ref, cloud, clouds);
					float luma = dot(sky_image, vec3(0.2126, 0.7152, 0.0722));
					sky_image = mix(vec3(luma), sky_image, 0.73);
					refl += (sky_image - sky_ref) * (1.0 - found);
					// The stones remain visible through the shallow margin.
					// Let passing silhouettes read clearly in deeper water.
					reflectance = mix(0.075, 0.29 + 0.27 * found, smoothstep(0.0, 0.16, level - stone));
					reflectance += fresnel * pool * 0.92;
					reflectance *= (1.0 - rain * 0.16) * (mat == MAT_TRACK ? 0.58 : 1.0);
					// Retain the relief of the original tiles underneath.
					// The dark joints show through even in the middle.
					bed = lit * mix(0.78, 0.85, depth) * (1.0 + 1.55 * stone);
				}
				bed *= mix(0.94, 1.03, noise(street * 0.18 + 11.0));
				vec3 c = mix(bed, refl, reflectance);
				if (!cave) {
					c *= 1.0 + stone * 1.18 * (1.0 - found) * pool;
					// A narrow dark contact line bordered by a broken glint
					// where the water curls up against a stone.
					float lip = 1.0 - smoothstep(0.0, 0.031, abs(level - 0.36 * stone - 0.042));
					float sparkle = smoothstep(0.32, 0.77, noise(street * 0.19));
					c += (white * 0.073 + lit * 0.37) * lip * sparkle;
				}
				// Broken, broad lamp glows and restrained sun glints. The
				// little rain rings catch light on one side and darken the other.
				c += mirrored_lights(gp, floor_z, rough, N.xy * 6.0) * (cave ? 0.6 : 0.59) * pool;
				if (cave) {    // (And spread wider by the drips' ripples.)
					c += mirrored_lights(gp, floor_z, 1.2, N.xy * 6.0) * 0.3 * pool;
				}
				// (In a cave, the rings catch the torchlight.)
				vec3 ring_light = cave ? lit * 0.6 + sky.rgb : sky.rgb + key_light_up() * through_cloud * 0.35 + lit * 0.45;
				if (cave) {
					c += ring_light * rings.z * 0.12;
				} else {
					// A trough can only dim the light already in the water.
					// Subtracting sunlight here drew black rings in shadow.
					c *= 1.0 + 0.32 * clamp(rings.z, -1.0, 0.0);
					c += mix(c, ring_light, 0.36) * 0.41 * clamp(rings.z, 0.0, 1.0);
					// Limit overlapping footfalls in a party. The wave picks up
					// the local light, including warm lamplight at night.
					c *= 1.0 - 0.28 * min(steps.w, 1.0);
					c += (ring_light * 0.36 + c * 0.72) * min(steps.z, 1.0);
				}
				vec2 gq = floor(street) + 0.5;
				vec2 fine = 0.4 * chop_slope(gq * 2.3 + 7.0, time * 0.7) + slope;
				vec3 Nf = normalize(vec3(-fine, 1.0));
				vec3 Hs = normalize(mix(normalize(normalize(sun_dir.xyz) + V), vec3(0.0, 0.0, 1.0), 0.78));
				float life = 0.5 - 0.5 * cos(time * (2.0 + 2.0 * hash12(gq + 1.7)) + hash12(gq) * 40.0);
				float gl = smoothstep(0.998, 0.9997, dot(Nf, Hs)) * step(0.65, hash12(gq + 5.3)) * life;
				float strong = smoothstep(0.6, 1.6, day_info.y);
				c += sun_color.rgb * gl * 1.8 * pool * smoothstep(0.2, 0.6, sun_dir.z) * strong * through_cloud;
				if (cave) {
					// The torches and fires glinting on the ripples near them.
					for (int i = 0; i < min(light_count(), 6); i++) {
						vec4  lp   = lights[3 * i];
						vec3  d    = lp.xyz - vec3(gp, 0.0);
						float dist = length(d);
						if (dist < lp.w) {
							float g = smoothstep(0.99, 0.999, dot(Nf, normalize(normalize(d) + V))) * step(0.6, hash12(gq + 5.3)) * life;
							c += lights[3 * i + 1].rgb * falloff(dist, lp.w) * g * 2.5 * pool;
						}
					}
				}
				// A dark, ragged wet margin instead of a bright outline.
				c *= 1.0 - (cave ? 0.2 : 0.23) * (1.0 - pool);
				lit = mix(lit, max(c, vec3(0.0)), pz);
			}
		}
		puddle_cover = max(puddle_cover, ice_cover);    // (Ice has its own mirror.)
		// Polished floors (indoors): a soft, dim mirror of the room: the
		// walls, furniture and people standing on them, blurred as on
		// worn stone, and the lamps and candles shining in it.  Darkest
		// in the joints, strongest on the smooth tops.
		if (mat == MAT_POLISHED && (flags_of(g) & GROUND) != 0 && above_terrain(g, gt) < 3.0 && fx_wet() && puddle_cover < 1.0) {
			vec3  acc   = vec3(0.0);
			float found = 0.0;
			// (Eight samples on a small disc, each stepping up out of phase
			// with the others, so what's mirrored blurs smoothly instead of
			// in steps, and they can step coarsely; up to 50 units high,
			// where it's faded anyway.)
			for (int k = 0; k < 8; k++) {
				float a = float(k) * 2.39996;    // Golden angle.
				vec2  j = vec2(cos(a), sin(a)) * sqrt((float(k) + 0.5) / 8.0);
				float f;
				vec3  N = normalize(vec3(j * 0.1, 1.0));
				acc += floor_reflection(gp + j * 2.2, floor_z, N, vec2(0.0), (float((k * 5) & 7) + 0.5) / 8.0, 20, 2.5, f);
				found += f;
			}
			acc *= 0.125;
			found *= 0.125;
			float smooth_ = smoothstep(-0.05, 0.08, stone_height(gt));    // Tops, not joints.
			// (Part of what's seen is the reflection, not the stone.)
			float k = found * 0.3 * (0.5 + 0.5 * smooth_);
			// Rainwater replaces the polished surface's reflection; adding
			// both would make outdoor polished paving twice as reflective.
			lit = mix(lit, acc * 0.85, k * (1.0 - puddle_cover))
				  + mirrored_lights(gp, floor_z, 0.22, vec2(0.0)) * 0.55 * (0.4 + 0.6 * smooth_) * (1.0 - puddle_cover);
		}
		// Wet stone and wood: paving, floors and the flat tops of walls out
		// in the rain take a faint, blurred mirror of whatever stands over
		// them (a wall, a lamp post, someone passing by), as rough stone
		// does once it's wet, until they dry.  (Puddles and polished
		// floors have their own, clearer mirrors; grass, earth, foliage
		// and people none, and lighting.frag gives them their sheen.)
		int wflags = flags_of(g);
		if (mat == MAT_SOLID && (wflags & (FACE_MASK | UNLIT | ACTOR | BARE)) == FACE_TOP && (weather.z > 0.15 || cave) && fx_wet()
			&& puddle_cover < 1.0) {
			float z0 = g.r * 255.0;
			vec2  wq = wp + z0;    // In the world (lighting.frag's Pw).
			// (Dry under a roof, and under snow; wetter in patches, as
			// the colour is.  In caves, the floor's wet round the pools.)
			float wetness = cave ? (z0 < 3.0 ? 0.7 * smoothstep(-0.3, 0.0, cave_pool_level(wq)) : 0.0)
						  : sheltered(vec3(gp + z0, z0)) ? 0.0 : ground_wetness(wq) * (1.0 - snow_on_ground(wq));
			// (Not on a narrow top, a wall's or a rail's: a strip a few
			// texels wide mirrors nothing one can make out, and what was
			// drawn there read as the floor's reflections lying on the
			// rail.  Narrow: the top drops away within a few texels, on
			// any side.  Not asked of the land itself.)
			if (wetness > 0.01 && (wflags & GROUND) == 0) {
				float room = 8.0;
				for (int d = 0; d < 4; d++) {
					ivec2 way = ivec2(d == 0 ? 1 : d == 1 ? -1 : 0, d == 2 ? 1 : d == 3 ? -1 : 0);
					for (int k = 2; k <= 8; k += 2) {
						vec4 q = texelFetch(u_gbuf, clamp(gt + way * k, ivec2(0), textureSize(u_gbuf, 0) - 1), 0);
						if (q.r * 255.0 < z0 - 2.5 && (flags_of(q) & UNLIT) == 0) {
							room = min(room, float(k));
							break;
						}
					}
				}
				wetness *= smoothstep(4.0, 8.0, room);
			}
			if (wetness > 0.01) {
				// The stones' relief (the slope lighting.frag lights them
				// by) tilts the mirror: each stone's top sends the image of
				// what stands over it a little its own way, the edges and
				// joints further, so it comes back broken up over the
				// paving, stone by stone, not as one sheet of glass.
				vec2  tilt  = art_slope(gt, g) * 0.6;
				// (Four samples on a small disc, each stepping up out of
				// phase with the others and tilted a little: a soft,
				// smeared mirror, not a sharp cutout; coarse steps, up to
				// 48 units high, where it's faded anyway.)
				// (What the rays that met something saw, and the sky the
				// others did, kept apart: a thin figure meets only some of
				// them, and averaged with the sky it would all but vanish.)
				vec3  thing = vec3(0.0);
				vec3  sky_  = vec3(0.0);
				float found = 0.0;
				for (int k = 0; k < 4; k++) {
					float a = float(k) * 2.39996;    // Golden angle.
					vec2  j = vec2(cos(a), sin(a)) * sqrt((float(k) + 0.5) / 4.0);
					float f;
					vec3  N = normalize(vec3(j * 0.18 - tilt, 1.0));
					vec3  c = reflection(gp + j * 2.5, z0, z0 + 0.5, N, ray_drift(N), true, (float((k * 3) & 3) + 0.5) / 4.0, 16, 3.0, 1000.0, 80.0, f);
					thing += c * f;
					sky_ += c * (1.0 - f);
					found += f;
				}
				float smooth_ = smoothstep(-0.05, 0.08, stone_height(gt));    // Tops of the stones, not the joints.
				// What stands there (people too), less clearly than a puddle
				// mirrors it; the sky on the stones' tops, the joints dark
				// (over all of it, it would be a milky veil over the wet
				// colour).
				float mirror = wetness * (1.0 - puddle_cover);
				lit = mix(lit, sky_ / max(4.0 - found, 1.0) * 0.85, mirror * mix(0.03, 0.1, smooth_) * (1.0 - 0.25 * found));
				lit = mix(lit, thing / max(found, 1.0) * 0.85, mirror * mix(0.4, 0.55, smooth_) * smoothstep(0.0, 2.0, found));
			}
		}
		if (material_of(g) == MAT_SWAMP && sd > -4.0 && sd < 0.0 && g.r * 255.0 < 3.0) {
			lit *= mix(1.0, 0.75, 1.0 - smoothstep(0.5, 2.5, -sd));    // Black mud round the pools.
		}
		// Pass grass cover at the roots on to air.frag.
		o_color = vec4(lit, surface.a);
		return;
	}

	// The light falling on the water (lighting.frag left it here).
	vec3 E = lit;
	float rain = rain_at(wp);

	// Swamp: still, murky water, dark with peat, the mud showing near the
	// bank.  Duckweed drifts on it in patches, thickest along the banks,
	// and now and then a bubble of marsh gas comes up and rings out.
	if (texelFetch(u_mask, gt, 0).r < 0.9) {
		float bank  = 1.0 - smoothstep(0.5, 4.0, sd);
		vec2  slope = 0.12 * chop_slope(wp * 0.7, time * 0.25);
		if (rain > 0.0) {
			slope += puddle_rings(wp, time, rain).xy;
		}
		vec3 wade = wading(gp, time);
		slope += wade.xy;
		vec2  cell   = floor(wp / 11.0);
		float seed   = hash12(cell + 5.3);
		float life   = fract(time * 0.09 + seed * 7.0);
		vec2  centre = (cell + 0.25 + 0.5 * vec2(hash12(cell + 1.7), hash12(cell + 9.1))) * 11.0;
		vec2  off    = wp - centre;
		float rd     = length(off);
		float bubbling = step(0.82, seed) * step(life, 0.35) * step(2.0, sd);
		float age    = life / 0.35;
		float ring   = bubbling * exp(-pow((rd - 0.5 - 4.5 * age) * 1.4, 2.0)) * (1.0 - age);
		slope += off / max(rd, 0.01) * ring * 0.6;
		float pop    = bubbling * (1.0 - smoothstep(0.2, 1.0, rd)) * (1.0 - smoothstep(0.0, 0.08, age));
		vec3  N      = normalize(vec3(-slope, 1.0));
		vec3  body   = E * mix(vec3(0.010, 0.013, 0.006), vec3(0.045, 0.036, 0.018), bank);
		float found;
		vec3  refl    = reflection(gp, 0.0, -1.0, N, vec2(0.0), false, 0.0, 64, 1.25, 1000.0, 80.0, found);
		float fresnel = 0.02 + 0.98 * pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 5.0);
		vec3  col     = mix(body, refl * 0.8, clamp(fresnel * 1.2 * mix(1.0, 2.5, found), 0.0, 1.0));
		// Soft sheen of lamps on the still water.
		for (int i = 0; i < min(light_count(), 12); i++) {
			vec4  lp   = lights[3 * i];
			vec3  d    = lp.xyz - vec3(gp, 0.0);
			float dist = length(d);
			if (dist < lp.w) {
				col += lights[3 * i + 1].rgb * falloff(dist, lp.w) * pow(max(dot(N, normalize(d / dist + V)), 0.0), 60.0) * 0.5;
			}
		}
		// Duckweed: tiny leaves, a texel each, in patches that drift slowly.
		vec2  dw    = wp + vec2(time * 0.05, time * 0.03);
		float patch_ = smoothstep(0.4, 0.65, fbm(dw * 0.09) * 0.9 + bank * 0.25);
		float leaf  = hash12(floor(dw));
		float cover = step(1.0 - 0.8 * patch_, leaf);    // Scattered at the edges of a patch, dense inside.
		vec3  weed  = E * vec3(0.11, 0.19, 0.035) * (0.7 + 0.6 * hash12(floor(dw) + 3.1));
		col         = mix(col, weed, clamp(cover, 0.0, 0.92));
		col += white * 0.3 * pop;
		col = mix(col, white * vec3(0.5, 0.48, 0.38), clamp(wade.z * 0.45, 0.0, 0.5));    // Churned, muddy.
		o_color = vec4(col, 1.0);
		return;
	}

	// Water raised in a trough, a pool or a fountain's basin: clear and
	// shallow over its stone floor, with caustics playing on it.  In a
	// fountain, rings of ripples spread from the jet and from where its
	// spray lands, and the water froths there.
	if (texelFetch(u_mask, gt, 0).b > 0.5) {
		float zs = texelFetch(u_gbuf, gt, 0).r * 255.0;
		vec3  P  = vec3(gp + zs, zs);
		// The fountain it's in, if any.
		float d    = 1e3;
		vec4  F    = vec4(0.0);
		bool  jet  = false;
		for (int i = 0; i < int(sky_extra.z + 0.5); i++) {
			float dd = length(P.xy - fountains[i].xy);
			if (dd < fountains[i].w * 1.4 + 2.0 && dd < d) {
				d   = dd;
				F   = fountains[i];
				jet = true;
			}
		}
		vec2  slope = 0.25 * chop_slope((P.xy + env2.zw) * 1.3, time * 0.9);
		float land  = F.w * 0.62;    // Where the spray falls.
		float froth = 0.0;
		if (jet) {
			vec2  out_ = (P.xy - F.xy) / max(d, 0.01);
			float k    = 2.0;
			float w    = 8.0;
			// Rings running out from the spray's ring, both ways, and from
			// the foot of the jet.
			float from_ring = abs(d - land);
			slope += out_ * sign(d - land) * 0.3 * exp(-from_ring * 0.3) * cos(k * from_ring - w * time);
			slope += out_ * 0.35 * exp(-d * 0.35) * cos(k * d - w * 1.2 * time);
			// Drops landing: little rings scattered round the spray's ring.
			float drops = rain_ripples(vec3((P.xy + env2.zw) * 1.4, 0.0), time * 1.7, 1.0) * (1.0 - smoothstep(1.0, 4.0, from_ring));
			slope += out_ * drops * 0.5;
			float churn = noise((P.xy + env2.zw) * 0.9 + vec2(time * 1.3, -time)) * 0.6 + noise((P.xy + env2.zw) * 2.1 - time * 2.0) * 0.4;
			froth       = (1.0 - smoothstep(0.6, 2.2, d)) * 0.8 + (1.0 - smoothstep(0.4, 1.8, from_ring)) * 0.35;
			froth *= smoothstep(0.35, 0.7, churn);
		}
		vec3 Nr = normalize(vec3(-slope, 1.0));

		// See-through: the basin's floor, DEPTH below the surface.  Looking
		// down at (1, 1, 1) the view ray would reach it DEPTH further up
		// and left; refraction at the surface bends it to about half that,
		// and the ripples bend it more.
		const float DEPTH = 7.0;
		vec2        fxy   = P.xy - vec2(0.55 * DEPTH) + Nr.xy * DEPTH * 0.9;    // Floor spot (world).
		vec2        fs    = fxy - (zs - DEPTH);                                  // ...and where it's drawn.
		bool        wall  = texelFetch(u_mask, ivec2(floor(fs)), 0).b < 0.5;     // Under the rim: the inner wall.
		// Flagstones.
		vec2  tq    = fxy / 9.0;
		tq.x += 0.5 * floor(tq.y);
		vec2  cell  = floor(tq);
		vec2  fr    = fract(tq);
		float grout = smoothstep(0.0, 0.07, min(min(fr.x, 1.0 - fr.x), min(fr.y, 1.0 - fr.y)));
		vec3  stone = vec3(0.33, 0.32, 0.29) * (0.85 + 0.3 * hash12(cell)) * mix(0.55, 1.0, grout);
		// The rim's shadow: follow the sunlight back up from the floor; if
		// it comes in over the rim, not through open water, it's blocked.
		vec3  L      = key_dir();
		float rise   = DEPTH + 2.0;
		vec2  lxy    = fxy + L.xy / max(L.z, 0.25) * rise * 0.6;
		bool  shaded = texelFetch(u_mask, ivec2(floor(lxy - (zs + 2.0))), 0).b < 0.5;
		float sunlit = shaded ? 1.0 - key_shows() : 1.0;
		if (wall) {
			stone  = vec3(0.32, 0.31, 0.29) * (0.9 + 0.2 * noise(fxy * 0.8));
			sunlit *= 0.4;
		}
		vec2  cp      = fxy * 0.75 + Nr.xy * 2.5;
		float caustic = smoothstep(0.3, 0.0, worley(cp + vec2(time * 0.35, time * 0.2)));
		caustic += 0.6 * smoothstep(0.26, 0.0, worley(cp * 1.6 - vec2(time * 0.3, -time * 0.4)));
		vec3  bottom  = E * stone * (0.35 + 0.65 * sunlit) * (0.85 + 0.6 * caustic * sunlit);
		// Clear water: a tint over the path down and back up.
		vec3  through = exp(-vec3(0.08, 0.03, 0.022) * DEPTH * 2.6);
		vec3  body    = bottom * through + E * vec3(0.012, 0.035, 0.045) * (1.0 - through);
		float fres    = 0.03 + 0.97 * pow(1.0 - clamp(dot(Nr, V), 0.0, 1.0), 5.0);
		vec3  c       = mix(body, reflected_sky(reflect(-V, Nr)), clamp(fres * 1.3, 0.0, 1.0));
		// A soft sheen on the ripples.
		c += (sun_color.rgb * pow(max(dot(Nr, glint_half(sun_dir.xyz, 0.6)), 0.0), 50.0)
			  + moon2_color.rgb * pow(max(dot(Nr, glint_half(moon2_dir.xyz, 0.6)), 0.0), 50.0))
			 * 0.12;
		c = mix(c, (sky.rgb + bounce.rgb + key_light_up() * 0.8) * 0.85, clamp(froth, 0.0, 0.8));
		o_color = vec4(c, 1.0);
		return;
	}

	// The surface: swell and chop, giving way near the shore to waves that
	// run in and steepen.  Rain roughens it.
	float depth_n = mix(0.6, 1.0, open_) * smoothstep(1.0, 24.0, sd);    // 0 at the shore, 1 past the shallows.
	float far_out = smoothstep(20.0, 120.0, sd);    // Open sea.
	float breeze  = smoothstep(0.6, 3.8, length(wind()));
	float rough   = mix(1.0, 0.58 + 0.42 * breeze, open_) + rain * mix(1.5, 0.86, open_);
	// Crossing waves break up the long swell: no repeated glossy ribbons.
	vec2 swell = vec2(0.0);
	if (!sim_ok && open_ > 0.0) {
		swell = mix(swell_slope(wp, time), ocean_slope(wp, time), 0.35);
	}
	float sphase = shore_phase(shore_point, wave_distance, time);
	float shoal = (1.0 - smoothstep(14.0, 72.0, sd)) * surf_sea;
	// The incoming train takes over gradually across the shallows. Its
	// steep front, glitter, breaking crest and beach wash share a phase.
	float steep = 0.10 + 0.10 * (1.0 - smoothstep(2.0, 20.0, sd));
	vec2 incoming = -to_shore * steep * (cos(sphase) + 0.32 * cos(2.0 * sphase - 0.5));
	vec2 slope = mix(swell * mix(0.35, 1.0, depth_n), incoming, shoal * 0.85) * rough * open_;
	float swell_height = 0.0;
	if (sim_ok) {    // (The wind's waves out at sea, fading out in the shallows; the waves coming in as simulated.)
		vec4 ocean = sea_smooth(u_ocean, gp);
		slope = ocean.gb * mix(0.35, 1.0, depth_n) * (1.0 - shoal * 0.85) * open_ + sea_slope(gp) * 1.6;
		swell_height = ocean.r;
	}
	// The channel runs faster than the banks. Both phases use the same
	// velocity for normals, glitter, caustics and floating foam.
	float speed = current.a * 12.0 * mix(0.35, 1.0, smoothstep(1.0, 14.0, sd));
	vec2 velocity = flow * speed;
	float phase0 = fract(time / 6.0);
	float phase1 = fract(time / 6.0 + 0.5);
	float flow_blend = abs(phase0 * 2.0 - 1.0);
	vec2 river_p0 = wp - velocity * phase0 * 6.0;
	vec2 river_p1 = wp - velocity * phase1 * 6.0;
	vec4 detail = vec4(0.0);
	if (river > 0.0) {
		detail = mix(current_detail(river_p0, time), current_detail(river_p1, time), flow_blend);
		// Cross-fading unrelated slopes reduces their variance; compensate
		// so the river doesn't become glassy halfway through each cycle.
		detail /= sqrt(flow_blend * flow_blend + (1.0 - flow_blend) * (1.0 - flow_blend));
	}
	// Ships' wakes (wake.frag): the fan of waves behind a ship under way,
	// on the sea (not at the water's very edge, nor on rivers).  The hull
	// leaves the water smoother: less chop, fewer whitecaps in the wake.
	vec4  WK   = vec4(0.0);
	float in_wake = 0.0;
	if (wake_info.x > 0.5 && wake_info.y > 0.0 && river < 0.5) {
		WK            = sea_smooth(u_wake, gp);
		float off_edge = smoothstep(0.5, 3.0, sd);
		in_wake        = min(WK.a, 1.0) * off_edge;
		WK.a           = max(WK.a - 1.0, 0.0) * off_edge;    // (What's left: the crests tumbling over.)
		WK.rgb *= off_edge;
	}
	vec2 chop = vec2(0.0);
	if (river < 1.0) {
		chop = chop_slope(wp - wind_travel() * 0.3 * open_, time * mix(1.0, 0.65, open_))
			 * mix(0.6, 1.0, depth_n) * rough * mix(0.7, 0.95, open_);
		chop *= 1.0 - 0.8 * in_wake;
	}
	slope += mix(chop, detail.xy * rough, river) + WK.gb;
	// Each impact tilts the surface radially. The wave can cross a
	// cell edge without a clipped arc or a preferred diagonal.
	vec3 impacts = puddle_rings(wp, time, rain);
	slope += impacts.xy;
	vec3 wade = wading(gp, time);
	slope += wade.xy;
	vec3 N = normalize(vec3(-slope, 1.0));

	// Below the surface: deep water's own colour, and in the shallows the
	// bottom showing through.  The bottom looks like the beach nearby,
	// bent by the waves, with caustics on it.
	// Rivers and ponds are deeper in the middle than a beach slope gives.
	// (The shore distance comes in steps; for how deep the water looks, and
	// so how much of the bottom shows, it's smoothed over a few texels.)
	float sd_soft = sd;
	{
		vec2 ts = tex_size.xy;
		sd_soft = (sd * 2.0 + texture(u_shore, (gp + vec2(3.0, 0.0)) / ts).r + texture(u_shore, (gp - vec2(3.0, 0.0)) / ts).r
				   + texture(u_shore, (gp + vec2(0.0, 3.0)) / ts).r + texture(u_shore, (gp - vec2(0.0, 3.0)) / ts).r
				   + texture(u_shore, (gp + vec2(2.0, 2.0)) / ts).r + texture(u_shore, (gp - vec2(2.0, 2.0)) / ts).r)
				  / 8.0;
	}
	float depth   = max(sd_soft, 0.0) * mix(1.6, BEACH_SLOPE * 0.65, open_);
	// More water over the sand as a crest arrives; the retreat reveals it.
	depth = max(0.0, depth + sin(sphase) * shoal * 0.65);
	float sheet = 1.0;    // (0 where the simulated wash has drained off the bed.)
	if (sim_ok) {
		depth = mix(depth, sim_h * 2.4, open_);
		sheet = mix(1.0, smoothstep(0.0, 0.05, sim_h), open_);
	}
	// Suspended sediment shortens the view through storm surf.
	depth *= 1.0 + 0.36 * storm * shoal;
	vec3  through = exp(-ABSORPTION * depth * 2.0);    // Down and back up.
	// The bed looks like the beach nearby: the sand along the shoreline a
	// little way in, averaged along it (one texel of it, carried straight
	// out, drew any speck or stick on the beach as a streak over the
	// shallows), with ripples in it.
	vec3  sand   = vec3(0.0);
	float n_sand = 0.0;
	float n_ice  = 0.0;
	vec2  along_ = vec2(-to_shore.y, to_shore.x);
	for (int k = 0; k < 10; k++) {
		vec2  beach = gp + to_shore * (sd + (k < 5 ? 2.5 : 5.0)) + along_ * float(k % 5 - 2) * 4.0;
		ivec2 bt_   = clamp(ivec2(floor(beach)), ivec2(0), ivec2(tex_size.xy) - 1);
		vec4  bg    = texelFetch(u_gbuf, bt_, 0);
		if (in_view(beach) && !watery(bt_) && (flags_of(bg) & (ACTOR | FLOATING | UNLIT)) == 0 && bg.r * 255.0 < 3.0) {
			sand += texture(u_lit, lit_uv(beach)).rgb;
			n_sand += 1.0;
			n_ice += material_of(bg) == MAT_SNOW ? 1.0 : 0.0;
		}
	}
	// No beach along this shoreline (a hull, a quay, a pier): a harbour's
	// bottom then, darker silt, and without the sand's ripples (made-up
	// sand with ripples drew bars behind a moored ship's stern and streaks
	// along a quay).
	float beachy = smoothstep(0.0, 3.0, n_sand);
	sand         = n_sand > 0.0 ? sand / n_sand : E * vec3(0.30, 0.28, 0.21);
	if (n_ice > 0.0) {
		// An ice floe's foot under the water: pale, cold green-blue (the
		// snow's own lilac and its blue shade glowed through the sea).
		sand = mix(sand, dot(sand, vec3(0.2126, 0.7152, 0.0722)) * vec3(0.5, 0.78, 0.82) * 0.7, n_ice / n_sand);
	}
	sand *= mix(1.0, 0.92 + 0.08 * sin(dot(wp, to_shore) * 1.1 + 4.0 * noise(wp * 0.08)), beachy) + 0.06 * (noise(wp * 0.5) - 0.5);
	// A stone in a stream bed or a ford (painted among the water): it's
	// just under the surface, seen clearly, wet and dark.
	ivec2 bt  = clamp(ivec2(floor(gp + N.xy * 1.2)), ivec2(0), ivec2(tex_size.xy) - 1);
	vec3  own = texelFetch(u_palette, ivec2(int(texelFetch(u_index, bt, 0).r * 255.0 + 0.5), 0), 0).rgb;
	vec4 bed_g = texelFetch(u_gbuf, bt, 0);
	bool bed_ground = (flags_of(bed_g) & (ACTOR | FLOATING | UNLIT)) == 0 && bed_g.r * 255.0 < 3.0;
	bool  stone = bed_ground && !(own.b > own.r * 1.1) && !water_twinkle(int(texelFetch(u_index, bt, 0).r * 255.0 + 0.5), own)
				  && material_of(texelFetch(u_gbuf, gt, 0)) != MAT_SWAMP;
	if (stone) {
		sand    = to_linear(own) * E * 0.7;
		depth   = min(depth, 0.8);
		through = exp(-ABSORPTION * depth * 2.0);
	}
	if (!stone && fx_detail() && surf_sea > 0.0 && n_ice == 0.0 && depth > 0.3 && depth < 8.5) {
		float visible = smoothstep(0.3, 1.45, depth) * (1.0 - smoothstep(5.5, 8.5, depth));
		vec2 bed_p = wp + N.xy * min(depth, 4.0) * 0.87;
		sand = mix(sand, tidal_bed(sand, E, bed_p, time), visible * beachy * surf_sea);
	}
	float caustic = 0.0;
	if (river < 1.0) {
		caustic = smoothstep(0.35, 0.0, worley(wp * 0.55 + N.xy * 2.0 + vec2(time * 0.25, time * 0.15)));
		caustic += 0.6 * smoothstep(0.3, 0.0, worley(wp * 0.9 - N.xy * 2.0 - vec2(time * 0.2, -time * 0.3)));
	}
	if (river > 0.0 && sd < 24.0) {
		float c0 = 1.0 - smoothstep(0.0, 0.35, worley(river_p0 * 0.55 + N.xy * 2.0));
		float c1 = 1.0 - smoothstep(0.0, 0.35, worley(river_p1 * 0.55 + N.xy * 2.0));
		caustic = mix(caustic, mix(c0, c1, flow_blend), river);
	}
	sand *= 0.8 + mix(0.7, 0.38, surf_sea) * caustic * (1.0 - depth_n);
	if (sea_info.z > 5.5) {    // (Debug: 6 the bed seen through the water, 7 its depth, 8 its sand.)
		o_color = vec4(sea_info.z < 6.5 ? sand * through : sea_info.z < 7.5 ? vec3(depth * 0.1, sim_h * 0.3, open_ * 0.3) : sand, 1.0);
		return;
	}
	// The further out, the deeper and darker.
	vec3 body = E * DEEP_ALBEDO * mix(1.0, 0.35, far_out) * (1.0 - through) + sand * through;
	// Clear sea water has dark teal depth beneath the bright surface facets.
	body *= mix(vec3(1.0), vec3(0.65, 0.88, 0.78), open_ * (1.0 - through));
	body *= mix(vec3(1.0), vec3(0.78, 0.93, 0.83), river * (1.0 - through));
	// Wave faces turned towards the sun (or the moons) catch a little more light.
	body *= mix(1.0, 0.7 + 0.6 * clamp(dot(N, key_dir()) * 1.2 - 0.1, 0.0, 1.0), key_shows());

	// Reflection: Fresnel (Schlick) for water, with a little extra so the
	// sky and shore show.
	vec3  r       = reflect(-V, N);
	float cos_v   = clamp(dot(N, V), 0.0, 1.0);
	float fresnel = 0.02 + 0.98 * pow(1.0 - cos_v, 5.0);
	fresnel       = clamp(fresnel * 1.2, 0.0, 1.0);
	// (Several rays, their steps out of phase and spread a little, so the
	// hulls and quays mirrored in the water don't come out in stairs or
	// streaks; bent a little by the ripples, so their images wobble as a
	// reflection on water does, yet stay the boat and the quay.)
	float found = 0.0;
	vec3  refl  = vec3(0.0);
	vec2  bend  = ray_drift(N) * 0.6;
	for (int k = 0; k < 6; k++) {
		float f;
		vec2  jit = vec2(float(k % 3) - 1.0, float(k / 3) - 0.5) * 0.8;
		refl += reflection(gp + jit, 0.0, -1.0, N, bend, false, (float(k) + 0.5) / 6.0, 20, 3.0, 3.0, 60.0, f) / 6.0;
		found += f / 6.0;
	}
	// Keep the sky reflection translucent, rather than a grey film over
	// the sea. Reflections of boats and the shore retain their own colours.
	refl *= mix(vec3(1.0), vec3(0.72, 0.9, 0.92), open_ * (1.0 - found));
	// On a steep breaker the extra weight for a reflected object can
	// exceed one. Never subtract the colour of the water underneath.
	float mirror = min(1.0, fresnel * mix(1.0, 3.5, found)) * sheet;
	vec3 col = mix(body * mix(0.7, 1.0, sheet), refl, mirror);

	// Glints of the sun or moon, and of lamps and fires: highlights on the
	// fine ripples riding the waves, so they come and go in squiggles and
	// dots that move with the water.  (U7's sun never gets round behind
	// the water from where the camera looks, so true sun glitter would be
	// rare; it's bent towards the camera.)
	vec2 fine_chop = vec2(0.0);
	if (river < 1.0) {
		fine_chop = 0.55 * chop_slope(wp * 3.1 + 11.0, time * 1.6);
	}
	vec2 fine = slope + mix(fine_chop, detail.zw, river) * rough;
	vec3  Nf   = normalize(vec3(-fine, 1.0));
	float facing  = max(dot(Nf, glint_half(sun_dir.xyz, 0.6)), 0.0);
	float spec    = pow(facing, 700.0);
	float facing2 = max(dot(Nf, glint_half(moon2_dir.xyz, 0.6)), 0.0);    // (Felucca, by night.)
	// Glints come in drifting patches, where the wind roughens the water.
	float patch_ = smoothstep(0.3, 0.75, noise(wp * 0.03 + vec2(time * 0.04, -time * 0.03)) * 0.7 + noise(wp * 0.11 - time * 0.08) * 0.45);
	// The light buffer includes shadows cast onto water. Subtract its sky
	// contribution so sun glitter disappears behind a boat or cliff too.
	const vec3 lum_weights = vec3(0.2126, 0.7152, 0.0722);
	float direct = dot(max(E - (sky.rgb + bounce.rgb * 0.5), vec3(0.0)), lum_weights);
	float sky_direct = dot(sun_color.rgb, lum_weights) * max(sun_dir.z, 0.05) + dot(moon2_color.rgb, lum_weights) * max(moon2_dir.z, 0.05);
	float sun_reach  = clamp(direct / max(sky_direct, 0.001), 0.0, 1.0);
	// Sharp, brilliant glints with a restrained wider reflection beneath
	// them. Their position and colour follow the sun and the moving facets.
	float sun_glint = spec * mix(4.0, 8.0, far_out) + pow(facing, 110.0) * 0.16 * open_;
	float glint2    = pow(facing2, 700.0) * mix(4.0, 8.0, far_out) + pow(facing2, 110.0) * 0.16 * open_;
	// The sea already gets local shadows from E. On narrow water
	// preserve the two moons' different paths through the clouds.
	float reach1 = mix(through_cloud, sun_reach, open_);
	float reach2 = reach1;
	if (moon2_color.r > 0.0 && open_ < 1.0 && sky_extra.x > 0.01) {
		reach2 = mix(cloud_light(vec3(wp, 0.0), moon2_dir.xyz), sun_reach, open_);
	}
	// Keep a few bright streaks on moving facets. In between, leave the
	// view through the shallows clear, even under the midday sun.
	float glint_mask = mix(1.0, mix(0.34, 0.72, depth_n) * smoothstep(0.18, 0.95, patch_), open_);
	col += (sun_color.rgb * sun_glint * reach1 + moon2_color.rgb * glint2 * reach2)
		 * patch_ * sheet * glint_mask * (1.0 - 0.52 * storm * open_);
	col += E * impacts.z * 0.055 * (1.0 - 0.7 * open_) * sheet;
	col = max(col, vec3(0.0));
	// Thin, sun-facing crests transmit a little green-blue light before
	// they break. The foam and this light belong to the same moving ridge.
	float crest_light = sim_ok ? smoothstep(0.035, 0.43, S.r) * smoothstep(0.04, 0.27, length(slope))
							   : smoothstep(0.55, 0.98, sin(sphase));
	col += key_light() * vec3(0.006, 0.026, 0.022) * crest_light * shoal * sun_reach * sheet;
	// In a storm keep the troughs deep between tumbling whitecaps.
	col *= 1.0 + 0.27 * storm * depth_n * open_ * tanh(swell_height);
	// A ship's wake: its crests catch the light, its troughs lie dark
	// (wake.frag; its slope is in N already).
	col *= 1.0 + 0.8 * tanh(6.0 * WK.r);
	// A smooth wave face can catch a whole string of coloured lights.
	// Roll off their combined reflection in daylight, especially at a
	// breaking lip, while keeping the night reflections of harbour lamps.
	vec3 local_glints = vec3(0.0);
	int count = light_count();
	for (int i = 0; i < min(count, 12); i++) {
		vec4 lp = lights[3 * i];
		vec3 d = lp.xyz - vec3(gp, 0.0);
		float dist = length(d);
		if (dist < lp.w) {
			vec3 Hl = normalize(d / max(dist, 0.001) + V);
			float facing_lamp = max(dot(Nf, Hl), 0.0);
			local_glints += lights[3 * i + 1].rgb * falloff(dist, lp.w)
						  * (pow(facing_lamp, 300.0) * 6.0 + pow(facing_lamp, 20.0) * 0.15);
		}
	}
	float peak = max(local_glints.r, max(local_glints.g, local_glints.b));
	float lip = smoothstep(0.16, 0.55, length(slope));
	col += local_glints * sheet / (1.0 + peak * open_ * daylight() * mix(2.4, 9.0, lip));

	// The glow of the low sky stretches over ripples on the sunward
	// side. Keep the outlines of reflected buildings, ships and trees.
	if (depth_cue2.w != 0.0 && roofs.z < 0.5) {
		float east = sign(depth_cue2.w);
		vec2 uv = (v_uv - 0.5) * vec2(view_rect.z / view_rect.w, 1.0);
		float side = smoothstep(-0.15, 0.65, uv.x * east - 0.22 * uv.y);
		float band = uv.y + 0.12 + 0.15 * uv.x * east + Nf.y * 0.66;
		float path = exp(-band * band * 15.0) * side;
		float facet = smoothstep(-0.09, 0.16, east * Nf.x + 0.5 * Nf.y);
		float glow = abs(depth_cue2.w) * (1.0 - found) * sheet * reach1;
		vec3 gold = mix(vec3(1.0, 0.32, 0.083), vec3(1.0, 0.51, 0.24), step(0.0, east));
		col += gold * glow * path * (0.064 + 0.28 * facet * facet);
	}

	// The moons mirrored in it, where nothing on the shore is.
	float calm = 1.0 - clamp((rough - 0.6) * 1.2 * open_ + 2.0 * rain + 0.6 * winter.x + 0.4 * river, 0.0, 1.0);
	col += moon_reflections(v_uv, Nf, calm, time) * (1.0 - found);

	float river_foam = 0.0;
	if (river > 0.0) {
		float froth = mix(current_froth(river_p0, flow), current_froth(river_p1, flow), flow_blend);
		float shallows = 1.0 - smoothstep(4.0, 18.0, sd);
		river_foam = river * froth * (0.035 + 0.12 * shallows + (stone ? 0.10 : 0.0));
	}
	if (sim_ok) {
		// The simulated foam: under fresh whitewater the water's milky with
		// bubbles, turquoise where the sun gets into it; the foam's shadow
		// lies beside it on the water; then the foam itself.
		float out_sea = smoothstep(1.5, 4.0, sim_h);
		float aerated = smoothstep(0.0, 1.0, F.r * 0.8 + F.a * 0.6) * (1.0 - 0.9 * out_sea);
		col = mix(col, (E * vec3(0.12, 0.25, 0.24) + key_light() * vec3(0.02, 0.06, 0.055) * sun_reach), aerated * 0.42);
		vec3 L  = key_dir();
		vec4 Fs = sea_smooth(u_foam, gp - L.xy / max(L.z, 0.35) * 1.2);
		col *= 1.0 - 0.3 * smoothstep(0.1, 1.0, Fs.r + Fs.g * 0.6) * key_shows() * sun_reach * (1.0 - 0.7 * out_sea);
		col = foam_over(col, foam_carried(wp, S.gb + sea_drift(S.a), F.r, F.g, time, smoothstep(1.0, 4.0, sim_h)), F.r, sun_reach, wp,
						time);
		// Whitecaps tumbling now, out at sea: where a crest of the wind's
		// waves folds over (ocean.frag), crisp and ragged along it, ahead of
		// the foam it leaves behind (carried on, above).
		if (out_sea > 0.0) {
			float cap[3];
			for (int k = 0; k < 3; k++) {
				vec2  o  = k == 0 ? vec2(0.0) : k == 1 ? vec2(0.4, 0.0) : vec2(0.0, 0.4);
				vec2  q  = wp + o;
				float J  = sea_smooth(u_ocean, gp + o).a + 0.16 * (fbm(q * 0.8 + vec2(time * 0.9, -time * 0.4)) - 0.5);
				// (And the crests of a ship's wake tumbling over: wake.frag.)
				float Wa = sea_smooth(u_wake, gp + o).a;
				// (The wake's foam comes and goes more slowly than the whitecaps'.)
				cap[k]   = (1.0 - smoothstep(0.3, 0.46, J)) * (1.0 - 0.8 * min(Wa, 1.0)) * (0.75 + 0.5 * noise(q * 1.7 - time * 1.1))
						 + max(Wa - 1.0, 0.0) * 0.5 * (0.7 + 0.5 * noise(q * 0.6 - time * 0.25));
			}
			if (cap[0] > 0.0) {
				col = foam_over(col, vec3(cap[0], (cap[1] - cap[0]) / 0.4, (cap[2] - cap[0]) / 0.4) * out_sea, 1.0, sun_reach, wp, time);
			}
		}
		col = mix(col, white * mix(0.85, 0.65, open_), clamp(river_foam + wade.z * 0.25, 0.0, 0.72));
	} else {
		// Surf: foam on the breaking crests, and lace along the waterline.
		float crest  = smoothstep(0.72, 0.98, sin(sphase)) * (1.0 - smoothstep(7.0, 18.0, sd)) * surf_sea * 0.55;
		float wash   = shore_wash(coast_phase);
		float edge   = (1.0 - smoothstep(0.0, mix(1.2, 1.8, surf_sea), sd)) * mix(0.12, 0.08 + 0.32 * wash, surf_sea);
		float age    = fract((sphase - 0.25 * TAU) / TAU);
		float trail  = (1.0 - smoothstep(0.04, 0.55, age)) * (1.0 - smoothstep(7.0, 22.0, sd)) * 0.4 * surf_sea;
		float lace = 0.0;
		if (surf_sea > 0.0 && sd < 24.0) {
			lace = foam_lace(foam_coords(wp, shoreward, sphase));
		}
		// Sparse wind-driven whitecaps, confined to open water in rough weather.
		float caps = smoothstep(0.22, 0.31, length(swell) * rough)
				 * smoothstep(0.65, 0.85, noise(wp * 0.055 - wind_travel() * 0.1))
				 * far_out * open_ * (0.08 * breeze + 0.35 * rain) * (1.0 - in_wake);
		// A thin, broken line where the water laps at piers, posts and hulls.
		float lap = 0.0;
		for (int k = 0; k < 8; k++) {
			vec2  d = vec2(cos(float(k) * 0.785398), sin(float(k) * 0.785398));
			ivec2 q = sea_clamp(ivec2(floor(gp + d * 1.2)));
			float m = texelFetch(u_mask, q, 0).g;
			lap     = max(lap, (m > 0.25 && m < 0.75 && texelFetch(u_gbuf, q, 0).r * 255.0 < 4.0) ? 1.0 : 0.0);
		}
		lap *= mix(0.16, 0.34, storm) * (1.0 + sin(time * 1.7 + wp.x * 0.4 + wp.y * 0.3));
		float b      = bubbles(wp + to_shore * time * 0.8 * open_, time);
		float surf = (crest + trail + edge * surf_sea) * (0.1 + 0.9 * lace) * mix(0.66, 1.23, storm);
		float foam = clamp(surf + river_foam + (edge * (1.0 - surf_sea) + lap + caps) * (0.35 + 0.65 * b) + wade.z * 0.55 + WK.a * 0.3, 0.0, 0.72);
		col = mix(col, white * mix(0.85, 0.65, open_), foam);
	}
	// The floating cap rides above both kinds of foam.
	if (n_ice > 0.0 && sd_soft < 44.0 && fx_detail()) {
		float pack = smoothstep(0.0, 4.0, n_ice) * smoothstep(2.0, 7.0, sd_soft) * (1.0 - smoothstep(16.0, 44.0, sd_soft));
		col = drift_ice(col, E, wp, time, pack);
	}
	o_color = vec4(col, 1.0);
}
