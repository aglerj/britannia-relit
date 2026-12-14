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
 *  sea.glsl - The water near the shore, simulated: shared by the passes
 *  that step it (sea_flow.frag, sea_level.frag, sea_foam.frag) and by
 *  water.frag, which draws it.
 *
 *  Shallow water on a grid of game texels over the whole surface (the
 *  view and its margin).  Each texel holds the height of the water's
 *  surface (R: 0 at rest; on dry land, the bed's), the flow out through
 *  its east and south sides (G, B: texels a second) and the bed under it
 *  (A: below 0 under the water, above on land).  The game has no depths,
 *  so the bed is made up from the distance to the shoreline (shore.frag):
 *  a beach rising gently out of the water, and the bed falling away to the
 *  open sea's depth.  Out there the swell is kept to the analytic waves
 *  the open sea has; nearer in, the grid carries it: the waves slow and
 *  bunch up, turn to face the beach, steepen and break, run up the sand
 *  and drain back, wrap round rocks and posts, and meet the ripples of
 *  people wading and the wakes of ships.  The foam (sea_foam.frag) rides
 *  on the flow.
 *
 *  Units are texels and seconds.  The grid moves with the view: sea.xy is
 *  how far it moved since the last step, so a step reads the last one's
 *  texel t at t + sea.xy; sea.z is the step's length (0: start afresh).
 *
 *  The shader including this declares u_gbuf, u_mask and u_shore.
 */

const float SEA_G     = 10.0;              // Gravity.
const float SEA_DEEP  = 8.0;               // The open sea's depth.
const float SEA_SHELF = 0.16;              // How fast the bed falls away from the shoreline.
const float SEA_BEACH = 0.025;             // How fast the beach rises from it (then faster): gentle, so the wash runs well up it.
const float SEA_WALL  = 64.0;              // The bed under what the water can't enter.
const float SEA_DRY   = 0.004;             // Shallower than this is dry.
const float SEA_OMEGA = 6.2831853 / 6.0;   // The swell: a wave every 6 seconds.

ivec2 sea_size() {
	return ivec2(tex_size.xy);
}

ivec2 sea_clamp(ivec2 t) {
	return clamp(t, ivec2(0), sea_size() - 1);
}

/*
 *  The distance to the shoreline at texel t, where something standing in
 *  the water hides it (a person, a ship's hull, a tall sprite): from the
 *  distances round about, carried on to t.
 */
float sea_hidden_distance(ivec2 t) {
	float sum     = 0.0;
	float weights = 0.0;
	for (int k = 0; k < 8; k++) {
		vec2  offset = vec2(cos(float(k) * 0.785398), sin(float(k) * 0.785398)) * 8.0;
		ivec2 q      = sea_clamp(t + ivec2(round(offset)));
		vec4  qs     = texelFetch(u_shore, q, 0);
		if (texelFetch(u_mask, q, 0).g < 0.25 && length(qs.gb) > 0.01) {
			vec2 away = normalize(qs.gb) * (qs.r >= 0.0 ? -1.0 : 1.0);    // The way the distance grows.
			sum += qs.r - dot(vec2(q - t), away);
			weights += 1.0;
		}
	}
	return weights > 0.0 ? sum / weights : texelFetch(u_shore, sea_clamp(t), 0).r;
}

/*
 *  The distance from the shore the swell comes in over, smoothed (the ring
 *  search's far distances come in steps): from a point 8 texels off the
 *  shore, where its distance is precise, to the shore point nearest that.
 */
float sea_wave_distance_at(vec2 p) {
	ivec2 t  = sea_clamp(ivec2(floor(p)));
	vec4  sh = texelFetch(u_shore, t, 0);
	if (sh.r > 16.0 && sh.r < 110.0 && length(sh.gb) > 0.01) {
		vec2  near_p  = p + normalize(sh.gb) * (sh.r - 8.0);
		vec4  near_sh = texelFetch(u_shore, sea_clamp(ivec2(floor(near_p))), 0);
		if (length(near_sh.gb) > 0.01) {
			return length(near_p + normalize(near_sh.gb) * abs(near_sh.r) - p);
		}
	}
	return sh.r;
}

/*
 *  The bed at signed distance sd from the shoreline (+ in the water), at
 *  world texel w: the beach going down into the water, a sand bar a little
 *  way out (broken along the coast) where the bigger waves break first,
 *  and then the shelf down to the open sea.
 */
float sea_bed_at(float sd, vec2 w) {
	if (sd >= 0.0) {
		// Channels through a wandering sandbar. Vary the grade smoothly
		// from the waterline and rejoin the deep bed before the open sea.
		float depth = min(sd * SEA_SHELF, SEA_DEEP);
		if (sd < 40.0) {
			float shelf = noise(w * 0.024 + 12.5);
			float bar = (sd - mix(9.0, 20.0, shelf)) / 5.0;
			float shoal = smoothstep(0.28, 0.73, noise(w * 0.038));
			depth *= 1.0 + (shelf - 0.5) * 0.6 * (1.0 - smoothstep(15.0, 40.0, sd));
			depth -= min(depth * 0.48, 0.81) * exp(-bar * bar) * shoal;
		}
		return -depth;
	}
	float up = -sd;
	// (Gentler here, steeper there along the shore, so the wash runs further
	// up in places and the edge of it is ragged, not one line.)
	float slope = SEA_BEACH * (0.72 + 0.56 * noise(w * 0.035 + 23.0));
	return min(up * slope + max(up - 20.0, 0.0) * 0.1, 3.0) + 0.04 * (noise(w * 0.25) - 0.5) * smoothstep(0.0, 2.0, up);
}

// The distance to the shoreline at texel t as the bed follows it: the
// ring search's distances come in steps (1.5 texels near the shore, more
// further out), which as steps in the bed would turn the waves back, so
// they're evened out (near the shore, by its neighbours'; further out,
// carried in from a point 8 texels off the shore, where it's precise).
float sea_bed_distance(ivec2 t) {
	float sd = texelFetch(u_shore, t, 0).r;
	if (sd > 16.0) {
		vec2  p = vec2(t) + 0.5;
		float r = 4.0;
		return (sea_wave_distance_at(p) * 2.0 + sea_wave_distance_at(p + vec2(r, 0.0)) + sea_wave_distance_at(p - vec2(r, 0.0))
				+ sea_wave_distance_at(p + vec2(0.0, r)) + sea_wave_distance_at(p - vec2(0.0, r)))
			   / 6.0;
	}
	if (abs(sd) < 1.0) {    // (The shoreline itself stays where it is.)
		return sd;
	}
	float sum = sd * 2.0;
	float n   = 2.0;
	for (int k = 0; k < 4; k++) {
		ivec2 q  = sea_clamp(t + ivec2(k == 0 ? 2 : k == 1 ? -2 : 0, k == 2 ? 2 : k == 3 ? -2 : 0));
		float sq = texelFetch(u_shore, q, 0).r;
		if (sign(sq) == sign(sd) && texelFetch(u_mask, q, 0).g < 0.25) {
			sum += sq;
			n += 1.0;
		}
	}
	return sum / n;
}

/*
 *  The bed under texel t: SEA_WALL where the water can't go (raised water,
 *  a swamp's, the foot of a post, a rock or a pier standing in the sea).
 */
/*
 *  How much of what stands at the shore sd texels from t is a wall the
 *  water lies deep against (a hull, a quay, a pier, a rock), 0-1, rather
 *  than a beach it runs up.  Only such things count: people in the water
 *  don't (their sprites change every frame, and a bed that followed them
 *  jumped about and pumped waves), nor does low ground.
 */
float sea_wall_at(ivec2 t, float sd) {
	vec4  sh       = texelFetch(u_shore, t, 0);
	vec2  to_shore = length(sh.gb) > 0.01 ? normalize(sh.gb) : vec2(0.0);
	vec2  shore_p  = vec2(t) + 0.5 + to_shore * max(sd, 0.0);
	vec2  along    = vec2(-to_shore.y, to_shore.x);
	// (Five points along the shore, each looked at just past the edge and
	// well in: the foot of a hull's or a quay's face is low, its top isn't;
	// and any one tall thing makes it a wall, so a crenellated quay or a
	// gangplank doesn't leave the bed beside it mottled.)
	for (int k = 0; k < 5; k++) {
		vec2 base = shore_p + along * float(k - 2) * 4.0;
		for (int d = 0; d < 2; d++) {
			ivec2 q = sea_clamp(ivec2(floor(base + to_shore * (d == 0 ? 1.5 : 5.5))));
			vec4  g = texelFetch(u_gbuf, q, 0);
			int   f = flags_of(g);
			if ((f & ACTOR) == 0 && ((f & FLOATING) != 0 || g.r * 255.0 >= 3.0)) {
				return 1.0;
			}
		}
	}
	return 0.0;
}

// The bed under open water at texel t, sd texels from the shore: the
// beach's profile, or deep to the edge where a hull, a quay or a wall
// stands there.
float sea_bed_open(ivec2 t, float sd) {
	float b = sea_bed_at(sd, vec2(t) + 0.5 + env2.zw);
	// (Only in the water: on land the 'shore' is the texel itself, and
	// every raised thing there, a stall, a crate, a wall's top, came out a
	// hole of deep sea, ringing things far inland with water.)
	if (sd > 0.0 && b > -SEA_DEEP + 0.01) {
		b = mix(b, -SEA_DEEP, sea_wall_at(t, sd));
	}
	return b;
}

float sea_bed(ivec2 t) {
	t      = sea_clamp(t);
	vec4 m = texelFetch(u_mask, t, 0);
	if (m.b > 0.5 || (m.r > 0.6 && m.r < 0.8)) {
		return SEA_WALL;
	}
	if (m.g > 0.25) {
		vec4 g = texelFetch(u_gbuf, t, 0);
		if (m.g < 0.75 && (flags_of(g) & (ACTOR | FLOATING)) == 0 && g.r * 255.0 < 4.0) {
			return SEA_WALL;
		}
		// Hidden by something standing there (a person, a hull).  Out in the
		// water: the bed of the open water round about, carried on under it
		// (a bed made from the hidden distance rose into a mound that moved
		// with the sprite's frames, and pumped waves), deep where none is
		// near.  By the shore (land within 8 texels): the bed the hidden
		// distance gives, so the beach goes on under someone standing on it.
		float sum  = 0.0;
		float n    = 0.0;
		bool  land = false;
		for (int k = 0; k < 8; k++) {
			vec2  offset = vec2(cos(float(k) * 0.785398), sin(float(k) * 0.785398)) * 8.0;
			ivec2 q      = sea_clamp(t + ivec2(round(offset)));
			vec4  mq     = texelFetch(u_mask, q, 0);
			if (mq.g < 0.25 && mq.b < 0.5) {
				if (mq.r > 0.5) {
					sum += sea_bed_open(q, texelFetch(u_shore, q, 0).r);
					n += 1.0;
				} else {
					land = true;
				}
			}
		}
		if (land) {
			return sea_bed_open(t, sea_hidden_distance(t));
		}
		if (n > 0.0) {
			return sum / n;
		}
		// Nothing seen round about (under a big hull, or among the things
		// crowding a room): as the nearest texel that is seen.  Deep only by
		// open water: in a stable full of stalls there were pockets of deep
		// sea under them.
		vec4  sh = texelFetch(u_shore, t, 0);
		ivec2 q  = sea_clamp(t + ivec2(round(sh.gb * (abs(sh.r) + 0.5))));
		vec4  mq = texelFetch(u_mask, q, 0);
		return length(sh.gb) > 0.01 && mq.r > 0.5 && mq.g < 0.25 && mq.b < 0.5 ? -SEA_DEEP : SEA_WALL;
	}
	return sea_bed_open(t, sea_bed_distance(t));
}

// What floats on the water (its foam) drifts with the wind as well as the
// flow, out where it's deep enough not to be churned about.
vec2 sea_drift(float bed) {
	return wind() * 0.25 * smoothstep(-0.5, -2.5, bed);
}

bool sea_wall(float b) {
	return b >= SEA_WALL - 1.0;
}

// The water's surface (the bed, where it's dry) and its depth, from a
// texel of the simulation.
float sea_surface(vec4 s) {
	return sea_wall(s.a) ? 0.0 : max(s.r, s.a);
}

float sea_depth(vec4 s) {
	return sea_wall(s.a) ? 0.0 : max(s.r - s.a, 0.0);
}

// How long a wave takes to come in to the shore from distance D (as deep
// as the bed there makes it: c = sqrt(g d)).
float sea_travel(float D) {
	float D1 = SEA_DEEP / SEA_SHELF;    // Where the bed levels out.
	return 2.0 * sqrt(clamp(D, 0.0, D1) / (SEA_G * SEA_SHELF)) + max(D - D1, 0.0) / sqrt(SEA_G * SEA_DEEP);
}

// The open sea's swell (wave amplitude, texels): more in a wind and in the
// rain, a lot in a gale; sea_info.y if set by hand.
float sea_swell_amplitude() {
	if (sea_info.y >= 0.0) {
		return sea_info.y;
	}
	return 0.22 + 0.058 * length(wind()) + 0.40 * sea_storm();
}

/*
 *  Does the swell come in to the shore at texel t (open sea along a coast,
 *  not a river or a lake)?  0-1.
 */
float sea_open_coast(ivec2 t) {
	vec4  sh    = texelFetch(u_shore, t, 0);
	float open_ = smoothstep(34.0, 60.0, sh.a);
	if (open_ <= 0.0) {
		return 0.0;
	}
	if (coastal_of(texelFetch(u_gbuf, t, 0))) {
		return open_;
	}
	vec2 to_shore = length(sh.gb) > 0.01 ? normalize(sh.gb) : vec2(0.0);
	vec2 shore_p  = vec2(t) + 0.5 + to_shore * max(sh.r, 0.0);
	for (int k = 0; k < 5; k++) {
		vec2 offset = k == 0 ? vec2(0.0) : vec2(k == 1 ? 3.0 : k == 2 ? -3.0 : 0.0, k == 3 ? 3.0 : k == 4 ? -3.0 : 0.0);
		if (coastal_of(texelFetch(u_gbuf, sea_clamp(ivec2(floor(shore_p + offset))), 0))) {
			return open_;
		}
	}
	return 0.0;
}

/*
 *  The analytic swell at texel t, over water as deep as 'depth': the
 *  surface's height (x) and the flow (yz) it carries, coming in square to
 *  the shore, in sets of bigger and smaller waves; each stretch of coast
 *  gets its waves at a slightly different time.
 */
vec3 sea_swell(ivec2 t, float depth, float time) {
	vec2  p  = vec2(t) + 0.5;
	vec2  w  = p + env2.zw;
	float r  = 6.0;
	float D  = sea_wave_distance_at(p);
	float xp = sea_wave_distance_at(p + vec2(r, 0.0));
	float xm = sea_wave_distance_at(p - vec2(r, 0.0));
	float yp = sea_wave_distance_at(p + vec2(0.0, r));
	float ym = sea_wave_distance_at(p - vec2(0.0, r));
	D        = (D * 4.0 + xp + xm + yp + ym) / 8.0;
	vec2 grad = vec2(xp - xm, yp - ym);
	vec2 in_  = length(grad) > 0.01 ? -normalize(grad) : normalize(wind());    // Towards the shore.
	// A smaller crossing swell drifts in and out of phase with the main
	// train. Both use the same travel time, so crests bunch up in shoals.
	float travel = time + sea_travel(D);
	float phase = SEA_OMEGA * travel + noise(w * 0.009) * 1.9 + noise(w * 0.03 + 9.0) * 0.63;
	float cross_wave = cos(1.37 * SEA_OMEGA * travel + dot(w, vec2(0.052, 0.037)));
	float sets = 0.57 + 0.91 * noise(w * 0.012 + vec2(time * 0.031, -time * 0.014));
	float d     = max(depth, 0.3);
	float amp   = min(sea_swell_amplitude() * sets * pow(SEA_DEEP / d, 0.25), 0.35 * d);
	float eta   = amp * (0.82 * cos(phase) + 0.18 * cross_wave);
	return vec3(eta, in_ * eta * sqrt(SEA_G / d));
}
