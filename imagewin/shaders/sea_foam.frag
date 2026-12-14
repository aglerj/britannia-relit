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
 *  sea_foam.frag - The sea's foam (sea.glsl), carried on the flow from one
 *  frame to the next.  Writes R: whitewater (fresh, thick foam), G: lace
 *  (what's left as it thins, a web of bubbles that lasts), B: how wet the
 *  sand is (1 under water, fading as it dries), A: how hard the water's
 *  breaking there.
 *
 *  Foam is made where a wave breaks (its front steep, the water piling
 *  in), along the edge of each wash up the sand, where the water rushes
 *  past posts and rocks, round people wading, along a moving ship's hull
 *  and behind it, where a fish leapt; and out at sea, where a crest of the
 *  wind's waves (ocean.frag) tumbles over into a whitecap (a few in a
 *  breeze, many in a gale).  Whitewater turns to lace in a second or two.
 *  Lace lasts a few seconds in the churn of the shallows and on the sand,
 *  longer out at sea, drifting with the wind.
 *
 *  With sea.w set, it only copies u_foam (the ping-pong back).
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 1) uniform sampler2D u_foam;     // The last frame's foam.
layout(set = 2, binding = 2) uniform sampler2D u_state;    // The sea now (sea_level.frag).
layout(set = 2, binding = 3) uniform sampler2D u_gbuf;
layout(set = 2, binding = 4) uniform sampler2D u_mask;
layout(set = 2, binding = 5) uniform sampler2D u_shore;
layout(set = 2, binding = 6) uniform sampler2D u_ocean;    // The open sea's waves (ocean.frag).
layout(set = 2, binding = 7) uniform sampler2D u_wake;     // Ships' wakes (wake.frag).

#include "frame.glsl"
#include "sea.glsl"

// The last frame's foam at texel t (moved with the view; none off it).
vec4 last(ivec2 t) {
	ivec2 q = t + ivec2(round(sea.xy));
	if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, sea_size()))) {
		return vec4(0.0);
	}
	return texelFetch(u_foam, q, 0);
}

vec4 cubic_weights(float f) {
	float f2 = f * f;
	float f3 = f2 * f;
	return vec4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// The last frame's whitewater and lace at x (texels; centres on whole
// numbers), sharp (Catmull-Rom, kept within the four texels round x), so
// that carrying it a little each frame doesn't blur it away.
vec2 last_at(vec2 x) {
	ivec2 i   = ivec2(floor(x));
	vec2  f   = x - floor(x);
	vec4  wx  = cubic_weights(f.x);
	vec4  wy  = cubic_weights(f.y);
	vec2  sum = vec2(0.0);
	vec2  lo  = vec2(1e4);
	vec2  hi  = vec2(-1e4);
	for (int y = -1; y <= 2; y++) {
		vec2 row = vec2(0.0);
		for (int x_ = -1; x_ <= 2; x_++) {
			vec2 c = last(i + ivec2(x_, y)).rg;
			row += c * wx[x_ + 1];
			if (x_ >= 0 && x_ <= 1 && y >= 0 && y <= 1) {
				lo = min(lo, c);
				hi = max(hi, c);
			}
		}
		sum += row * wy[y + 1];
	}
	return clamp(sum, lo, hi);
}

vec4 now_at(ivec2 t) {
	return texelFetch(u_state, sea_clamp(t), 0);
}

void main() {
	ivec2 t = ivec2(floor(v_uv * tex_size.xy));
	if (sea.w > 0.5) {
		o_color = texelFetch(u_foam, t, 0);
		return;
	}
	float dt = sea.z;
	if (dt <= 0.0) {
		o_color = vec4(0.0);
		return;
	}
	float time = tex_size.z;
	vec4  s    = now_at(t);
	vec4  sw   = now_at(t - ivec2(1, 0));
	vec4  se   = now_at(t + ivec2(1, 0));
	vec4  sn   = now_at(t - ivec2(0, 1));
	vec4  ss   = now_at(t + ivec2(0, 1));
	float h    = sea_depth(s);
	bool  wet  = h > SEA_DRY;
	vec2  w    = vec2(t) + 0.5 + env2.zw;

	// Carried along by the flow (at the texel's centre), and the wind.
	vec2 vel  = vec2(s.g + sw.g, s.b + sn.b) * 0.5;
	vec2 foam = last_at(vec2(t) - (vel + sea_drift(s.a)) * dt);

	float spawn = 0.0;
	float brk   = 0.0;
	float trapped = 0.0;
	float storm = sea_storm();
	if (wet) {
		// The water's slope (from wet texels only: not up onto the sand).
		float e0    = sea_surface(s);
		float ew    = sea_depth(sw) > SEA_DRY ? sea_surface(sw) : e0;
		float ee    = sea_depth(se) > SEA_DRY ? sea_surface(se) : e0;
		float en    = sea_depth(sn) > SEA_DRY ? sea_surface(sn) : e0;
		float es    = sea_depth(ss) > SEA_DRY ? sea_surface(ss) : e0;
		float steep = length(vec2(ee - ew, es - en)) * 0.5;
		float inflow = -((s.g - sw.g) + (s.b - sn.b));
		// A breaking front: steep, the water piling in; or a crest standing
		// too high for the water under it.
		brk = smoothstep(0.07, 0.2, steep) * smoothstep(0.2, 1.2, inflow) * smoothstep(SEA_DRY, 0.12, h);
		if (s.a < 0.0) {
			brk = max(brk, smoothstep(0.5, 0.85, s.r / max(h, 0.05)) * smoothstep(0.03, 0.12, s.r));
		}
		// Adjacent stretches of a crest tumble at different times. Leave
		// gaps between groups of bubbles, especially on quiet beaches.
		float groups = smoothstep(0.22, 0.75, noise(w * 0.061 + vec2(time * 0.16, -time * 0.09)));
		float breaker = mix(0.12, 1.0, groups) * mix(0.64, 1.1, storm);
		brk *= breaker;
		spawn += brk * 5.2;
		// The front of the wash running up onto dry sand.
		float front = 0.0;
		float impact = 0.0;
		for (int k = 0; k < 4; k++) {
			vec4 q   = k == 0 ? sw : k == 1 ? se : k == 2 ? sn : ss;
			vec2 dir = vec2(k == 0 ? -1.0 : k == 1 ? 1.0 : 0.0, k == 2 ? -1.0 : k == 3 ? 1.0 : 0.0);
			if (!sea_wall(q.a) && sea_depth(q) <= SEA_DRY) {
				front = max(front, dot(vel, dir));
			}
			// A solid foot catches the incoming flow. Sample just inside
			// the silhouette too, where the solver extends the bed under
			// raised art. Ignore people, hull wakes and the grid border.
			ivec2 edge = sea_clamp(t + ivec2(dir) * (sea_wall(q.a) ? 1 : 2));
			float mask = texelFetch(u_mask, edge, 0).g;
			if (mask > 0.25 && mask < 0.75) {
				vec4 g = texelFetch(u_gbuf, edge, 0);
				if ((flags_of(g) & (ACTOR | FLOATING | UNLIT)) == 0 && g.g * 255.0 <= 4.0) {
					float hit = max(dot(vel, dir), 0.0) + 0.4 * abs(dot(vel, vec2(-dir.y, dir.x)));
					impact = max(impact, hit);
					trapped = 1.0;
				}
			}
		}
		spawn += smoothstep(0.5, 2.5, front) * 1.75 * breaker;
		// Whitecaps: out at sea, where a crest of the wind's waves tumbles
		// over (ocean.frag); the foam's left behind as the crest moves on.
		float J  = texelFetch(u_ocean, t, 0).a;
		float Wa = texelFetch(u_wake, t, 0).a;    // A ship's wake: how much of one, + its crests tumbling over.
		spawn += (1.0 - smoothstep(0.15, 0.45, J)) * smoothstep(2.0, 4.0, -s.a) * 3.8 * (1.0 - 0.8 * min(Wa, 1.0));
		spawn += max(Wa - 1.0, 0.0) * 1.0;
		if (trapped > 0.0) {
			// The long swell and short wind waves both strike the foot.
			float chop = length(texelFetch(u_ocean, t, 0).gb) * smoothstep(0.7, 2.0, h);
			spawn += smoothstep(0.025, 0.41, impact + chop) * (0.14 + 1.24 * groups) * mix(1.4, 1.95, storm);
		}
	}
	// People wading, ships, fish.
	for (int i = 0; i < int(counts.z + 0.5); i++) {
		vec4 A      = walkers[2 * i];
		vec4 B      = walkers[2 * i + 1];
		int  ground = int(B.z + 0.5);
		vec2 rel    = vec2(t) + 0.5 - (A.xy - A.z);
		if (ground == 1 && wet) {
			float r = max(A.w, 2.0);
			float k = exp(-dot(rel, rel) / (r * r));
			spawn += k * (0.3 + 3.0 * smoothstep(1.0, 6.0, length(B.xy)));
		} else if (ground == 4 && wet) {
			float speed = length(B.xy);
			if (speed > 0.5) {
				vec2  dir    = hull_way(B.xy / speed, B.w);
				float along  = dot(rel, dir);                   // + ahead of the middle.
				float acr    = abs(dot(rel, vec2(-dir.y, dir.x)));
				float beam   = max(A.w * 0.6, 2.0);
				float len    = max(hull_half_length(B.w), 2.0);
				float sp     = smoothstep(1.0, 12.0, speed);
				// Curling off along the hull, most at the bow...
				float hull   = exp(-pow((acr - beam * 1.05) / 1.3, 2.0)) * smoothstep(-len * 1.1, -len * 0.6, along)
							 * (1.0 - smoothstep(len * 0.9, len * 1.15, along));
				// ...and churned up behind the stern.
				float stern  = exp(-pow(acr / (beam * 0.9), 2.0)) * smoothstep(-len * 1.6, -len * 1.0, along)
							 * (1.0 - smoothstep(-len * 1.0, -len * 0.7, along));
				// (A sailing ship, not a motorboat: a little froth, no boiling.)
				spawn += (hull * (0.3 + 0.6 * smoothstep(0.0, len, along)) + stern * 1.0) * sp * 2.0;
			}
		} else if (ground == 5 && B.w < 0.35) {
			float d = length(vec2(t) + 0.5 - A.xy);
			float size = A.w * 0.5;    // (1 a fish's, less a frog's.)
			spawn += exp(-pow(d - 1.5 * size - B.w * 6.0 * size, 2.0)) * 1.2 * size * size;
		}
	}
	// (In clumps, not evenly: new foam comes in its own pattern.)
	spawn *= 0.35 + 1.3 * noise(w * 0.45 + vec2(time * 0.9, -time * 0.6));

	float white   = foam.r + spawn * dt;
	float thinned = white * (1.0 - exp(-dt / 1.2));
	white -= thinned;
	// (Lace lasts out at sea; in the churn of the shallows, and on the
	// sand, it soon goes.)
	float deep = smoothstep(1.0, 4.0, h);
	// Fresh foam moves on. Older bubbles linger against a solid edge.
	vec4 previous = last(t);
	float pooled = mix(foam.g, previous.g, trapped * 0.73);
	float lace = pooled * exp(-dt / (mix(2.1, 4.5, deep) + 2.0 * trapped)) + thinned * 0.46;

	if (!wet) {
		white *= exp(-dt / 0.35);
		lace *= exp(-dt / 2.0);
	}
	// Pockets of finer sand hold water longer. Keep this history on
	// the ground, separate from the floating foam.
	float sand = wet ? 1.0 : previous.b;
	if (!wet && sand > 0.0) {
		float dry_time = mix(7.0, 19.0, noise(w * 0.12 + 8.6));
		sand = max(sand - dt / dry_time, 0.0);
	}
	o_color    = vec4(min(white, 1.5), min(lace, 0.9), sand, brk);
}
