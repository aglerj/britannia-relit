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
 *  trace.glsl - Shadow tracing through the G-buffer.  Shaders that include
 *  this declare u_gbuf (the surface plane) first, and include frame.glsl.
 *  With HAS_CEILING defined they also declare u_ceil, the surface plane of
 *  roofs hidden while the Avatar is inside, which also block light.
 *  With HAS_SWAY, u_index, the pixels' plane: trees swaying are met where
 *  they stand, between the texels (swayed(), frame.glsl).
 */

/*
 *  Is world point Q inside something, judging by the surface recorded at the
 *  pixel it projects to?  Below a top surface (ground, floors, roofs, table
 *  tops) counts as solid; behind a side face, only within the object's span.
 */
bool solid_in(vec4 g, vec3 Q);

// Set by trace(): the ray starts under a roof (so the roof map blocks it
// wherever it passes through a roof).
bool from_under_roof = false;
// Set by trace() while it marches: where the ray started (so off the screen
// the roof map's solid things block it, but not right by where it started,
// whose own coarse box would shade it).
bool trace_off_view = false;
vec3 trace_from     = vec3(0.0);
// Set by whoever traces: the ray starts on a person (whose own body
// doesn't shade them).
bool trace_from_person = false;
// A joined mountain is painted at summit height down to its last pixel.
// Its silhouette cannot locate a cast or contact shadow on the land.
bool trace_from_land = false;

bool at_mountain_foot(vec4 g) {
	int flags = flags_of(g);
	int mat = material_of(g);
	// Include people and loose stones standing on the lit ground.
	return ((flags & (GROUND | ACTOR)) != 0 && mat != MAT_WATER)
		|| (mat == MAT_STONE && (flags & BARE) == 0);
}
// Set by whoever traces: roofs hidden while the Avatar's inside (the
// ceiling plane) don't count (ao.frag: they'd enclose every floor alike).
bool trace_skip_ceiling = false;
// Set by solid_at(): what it found was leaves (trees, bushes), which let a
// little light through here and there; or a person.
bool hit_foliage = false;
bool hit_person  = false;
// Set by solid_at(): where the surface it went by is, in the world (far
// away for roofs and the ceiling, which aren't any object's own).
vec3 hit_surface = vec3(-1e4);
#ifdef HAS_SWAY
// Set by whoever traces: where in its texel (-0.5 to 0.5 each way) this
// texel's rays look at swaying trees, different from texel to texel
// (sway_spot()).  A ray a texel meets a tree's edge as it passes the
// middle of a texel, and so did all the others: the tree's shadow moved a
// whole texel at once, every time the tree had moved that far.  Spread
// over the texel, and blurred after, it moves a little at a time.
vec2 sway_jitter = vec2(0.0);
// A ray of trace()'s looks along its own line instead, by this much: the
// part of a step sway_jitter's x says.  (Aside, the point looked at was no
// longer on the ray, and a ray passing just in front of a crown, all the
// way up it, found some texel of it standing nearer and stopped there: a
// pale striped fringe, texels wide, beside every tree's shadow.)
vec3 sway_along = vec3(0.0);
#endif

// The spot in its texel for sway_jitter: one of 16, each once in the
// pattern's 4x4 texels (w: which of them this is).  Across by the ordered
// pattern itself, so whichever of them lie past a tree's edge are spread
// evenly among the rest, and down the same, taken in another order.  (In
// quarters, four across by four down, those past an edge stood two and
// two together: the blur after left them as stripes along the shadows.)
vec2 sway_spot(ivec2 w) {
	const int bayer[16] = int[](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
	int       i         = bayer[w.y * 4 + w.x];
	return (vec2(float(i), float((i * 7 + 3) & 15)) + 0.5) / 16.0 - 0.5;
}

/*
 *  A point on the unit disc, different from texel to texel: lights have a
 *  size (and the sun a little), so each texel traces to a point of its own
 *  on them, and the blur after mixes those into soft shadow edges, wider
 *  the further a shadow reaches from what casts it.  (Fixed to the world,
 *  so the pattern doesn't crawl as the view scrolls.)
 */
vec2 disc_point(ivec2 w) {
	// (A 4x4 ordered pattern, which the 5x5 blur after averages out
	// evenly: soft edges that stay smooth as a shadow slides along.)
	const int bayer[16] = int[](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
	float i   = float(bayer[w.y * 4 + w.x]);
	float a   = i * 2.3999632;    // Golden angle.
	return vec2(cos(a), sin(a)) * sqrt((i + 0.5) / 16.0);
}

vec2 disc_point(vec3 P) {
	return disc_point(ivec2(floor(P.xy + env2.zw)) & 3);
}

/*
 *  Light through leaves: the gaps between them, where the light at world
 *  point Q gets through (0-1), fixed to the world, stirring in the wind.
 */
float leaf_gaps(vec3 Q) {
	vec2  w = Q.xy + env2.zw;
	vec2  d = wind_travel() * 0.35;
	// Separate the breaks between sprays from the smaller moving
	// gaps within them. Both are sampled where the ray meets foliage.
	float spray = noise(w * 0.106 + d * 0.15);
	float n = 0.62 * noise(w * 0.32 + d) + 0.38 * noise(w * 0.78 - d * 1.3 + 7.0);
	return smoothstep(0.53, 0.73, mix(n, spray, 0.42)) * 0.88;
}

#ifdef HAS_ROOFS
/*
 *  Off the screen: is world point Q inside something, by the roof map's
 *  tiles (a bit per lift for what's solid there)?
 */
bool solid_off_view(vec3 Q) {
	if (Q.z < 0.0 || dot(Q.xy - trace_from.xy, Q.xy - trace_from.xy) < 144.0) {
		return false;
	}
	vec2  t    = floor((Q.xy + env2.zw) / 8.0) - roofs.xy;
	ivec2 size = roof_size();
	if (any(lessThan(t, vec2(0.0))) || t.x >= float(size.x) || t.y >= float(size.y)) {
		return false;
	}
	// (Raised, what stands on the land stands that much higher; the land
	// itself is solid_at's.)
	float land = terrain_raised() ? terrain_under(Q.xy) : 0.0;
	vec4 v    = texelFetch(u_roof, ivec2(t), 0) * 255.0;
	int  lift = int(max(Q.z - land, 0.0) / 4.0);
	int  bits = int(v.b + 0.5) | (int(v.a + 0.5) << 8);
	if (lift >= 16 || ((bits >> lift) & 1) == 0) {
		return false;
	}
	// Only leaves there (under the roof map: Light_frame::leaf_map): the
	// light comes through their gaps, as through the trees on the screen.
	vec4 l      = texelFetch(u_roof, ivec2(t) + ivec2(0, size.y), 0) * 255.0;
	int  leaves = int(l.b + 0.5) | (int(l.a + 0.5) << 8);
	hit_foliage = ((leaves >> lift) & 1) != 0;
	return true;
}
#endif

bool solid_at(vec3 Q) {
	hit_foliage  = false;
	hit_person   = false;
	hit_surface  = vec3(-1e4);
	vec2 sp      = Q.xy - Q.z;
	bool offview = sp.x < 0.0 || sp.y < 0.0 || sp.x >= tex_size.x || sp.y >= tex_size.y;
#ifdef HAS_ROOFS
	// The land drawn raised (terrain.h): solid below its height there, on
	// the screen and off it alike.  (Not by the surface data: its ground,
	// solid all the way down along the line of sight, filled in the far
	// side of every rise; and off the screen the land wasn't there at all.
	// Two different lands, so a hill's long evening shadow changed as it
	// came near the screen, rising up as the view moved towards the sun.)
	const bool raised_land = terrain_raised();
	if (raised_land && Q.z < terrain_under(Q.xy) - 1.0) {
		return true;
	}
	// Roofs, by the roof map, wherever they're drawn: for rays from under
	// a roof (it may be hidden while the Avatar's inside, or drawn above
	// the top of the screen, so missing from the ceiling layer) and for
	// any ray once it's off the screen.  Solid from the underside up
	// through their thickness.  (The roof as seen from Q's own height, as
	// from_under_roof was found: from the ground floor's, the game takes
	// anything 4 lifts up for a roof, a pillar's top, and with the Avatar
	// up on a dais the pillars stood in for solid blocks to well over
	// their tops, shading them as it stepped up and lighting them as it
	// stepped down.)
	if (from_under_roof) {    // (Only while inside: outdoors the roofs are drawn and shade as they are.)
		float r = roof_above(Q);
		if (r < 1e3 && Q.z >= r - 0.5 && Q.z <= r + 40.0) {
			return true;
		}
	}
#endif
	if (offview) {
#ifdef HAS_ROOFS
		return trace_off_view && solid_off_view(Q);
#else
		return false;
#endif
	}
#ifdef HAS_CEILING
	// A hidden roof is solid only through its own thickness: the room
	// under it is open.
	vec4 c = texelFetch(u_ceil, ivec2(sp), 0);
	// (Unless it's a tall figure reaching up into it, as in a low cave:
	// the figure's still in the room.)
	if (!trace_skip_ceiling && (flags_of(c) & UNLIT) == 0 && Q.z < c.r * 255.0 + 0.5 && Q.z > c.g * 255.0 - 3.0
		&& !(trace_from_person && trace_from.z > c.g * 255.0 - 3.0)) {
		return true;
	}
#endif
#ifdef HAS_SWAY
	// Trees swaying: what's there is the scene's a part of a texel off
	// (swayed(), frame.glsl).  And by a tree, the point looked at is
	// sway_jitter aside: the rays of the texels round about then meet its
	// edge at different times as it moves, not all as it passes the
	// middle of a texel.
	if (pass.z > 0.5) {    // (Only while there are any.)
		vec3  Qj = Q + sway_along;
		vec2  js = Qj.xy - Qj.z + sway_jitter;
		ivec2 tj = clamp(ivec2(floor(js)), ivec2(0), ivec2(tex_size.xy) - 1);
		if (sway_near(texelFetch(u_index, tj, 0))) {
			sp = swayed(u_index, js);
			Q  = Qj;
		} else if (tj != ivec2(sp) && sway_near(texelFetch(u_index, ivec2(sp), 0))) {
			sp = vec2(tj) + fract(js);    // (Beside the tree there: what stands still.)
			Q  = Qj;
		}
	}
#endif
	vec4 g = texelFetch(u_gbuf, ivec2(sp), 0);
#ifdef HAS_ROOFS
	if (raised_land && (flags_of(g) & GROUND) != 0) {
		return false;    // (The land: tested above.)
	}
#endif
	if (!solid_in(g, Q)) {
		return false;
	}
	int m       = material_of(g);
	if (trace_from_land && (m == MAT_STONE || m == MAT_SNOW) && (flags_of(g) & (BARE | GROUND | ACTOR | FACE_MASK)) == BARE) {
		return false;
	}
	hit_foliage = m == MAT_FOREST || m == MAT_ORGANIC;    // (Not MAT_STONE: rock is solid.)
#ifdef HAS_NBUF
	// (Nor palms and cacti, glow kind 12: their shadows fall whole.)
	if (hit_foliage && int(texelFetch(u_nbuf, ivec2(sp), 0).a * 255.0 + 0.5) == 12) {
		hit_foliage = false;
	}
#endif
	hit_person  = (flags_of(g) & ACTOR) != 0;
	hit_surface = world_at(ivec2(sp), g);
	return true;
}

// Is Q inside the solid the surface data 'g' describes?
bool solid_in(vec4 g, vec3 Q) {
	int  fl = flags_of(g);
	if ((fl & UNLIT) != 0) {
		return false;
	}
	float zfront = g.r * 255.0;
	if (Q.z >= zfront - 0.5) {
		return false;
	}
	// (A top surface is solid all the way down: ground, floors, things
	// standing on the ground.  Not people: what's drawn behind their heads
	// is the ground far behind them.  Nor a thin thing held up well off the
	// ground, a lattice roof on posts: only through its own thickness, or
	// the ground seen through its holes, and all the ground beside it, lay
	// in the shadow of a solid block.)
	if ((fl & FACE_MASK) == FACE_TOP && (fl & ACTOR) == 0) {
		return !raised_of(g) || Q.z > zfront - 2.0;    // (Thin: slats, not a slab.)
	}
	return Q.z > g.g * 255.0 - 2.0;
}

/*
 *  People's shadows.  Figures are drawn upright, taller than their boxes,
 *  so the G-buffer can't say where they stand in the world; instead each
 *  one near the view is a capsule standing on their feet (walkers[]: feet,
 *  how wide, how tall), and the ray is tested against those: a soft-edged
 *  shadow the shape of a standing figure, stretching away from the sun as
 *  the walls' do.  Not one's own body (the ray starts on their sprite), nor
 *  whoever carries the light the ray goes to (it ends in them).
 */
float figures_visibility(vec3 P, vec3 dir, float dist) {
	float vis = 1.0;
	vec3  E   = P + dir * dist;
	for (int i = 0; i < int(counts.z + 0.5); i++) {
		vec4  A = walkers[2 * i];
		vec4  B = walkers[2 * i + 1];
		float h = B.w;
		if (int(B.z + 0.5) >= 4 || h <= 0.0) {    // (A ship or a splash; or no height.)
			continue;
		}
		float r   = max(4.5, A.w * 1.8);
		vec2  rel = P.xy - A.xy;
		if (trace_from_person) {
			// (Not their own body: the texel the ray starts from is on this
			// figure's sprite, drawn upright over their feet.  The sprite's
			// wider than their box, the head off to one side: a narrower
			// window left the head in the shadow of its own capsule.)
			vec2 s = P.xy - P.z - (A.xy - A.z);
			if (abs(s.x) < A.w * 1.7 + 16.0 && s.y > -h - 2.0 && s.y < 4.0) {
				continue;
			}
		}
#ifdef HAS_ROOFS
		// (Not up through the roof over them: a tall creature in a low hall
		// threw its shadow onto the roof above.)
		if (P.z >= A.z + 4.0) {
			float ceiling = roof_above(vec3(A.xy, A.z + 1.0));
			if (ceiling < 1e3 && P.z >= ceiling - 0.5) {
				continue;
			}
		}
#endif
		vec2 rele = E.xy - A.xy;
		if (dot(rele, rele) < (r + 1.0) * (r + 1.0) && E.z > A.z - 1.0 && E.z < A.z + h + 1.0) {
			continue;
		}
		// Where the ray passes within r of the figure's axis (in the ground
		// plane)...
		vec2  d2 = dir.xy;
		float aa = dot(d2, d2);
		float t0;
		float t1;
		if (aa < 1e-4) {    // (Straight up: over the figure or not.)
			if (dot(rel, rel) > r * r) {
				continue;
			}
			t0 = 0.0;
			t1 = dist;
		} else {
			float b    = dot(rel, d2);
			float c    = dot(rel, rel) - r * r;
			float disc = b * b - aa * c;
			if (disc <= 0.0) {
				continue;
			}
			float s = sqrt(disc);
			t0      = (-b - s) / aa;
			t1      = (-b + s) / aa;
		}
		// ...and between their feet and the top of their head.
		if (abs(dir.z) > 1e-4) {
			float za = (A.z - P.z) / dir.z;
			float zb = (A.z + h - P.z) / dir.z;
			t0       = max(t0, min(za, zb));
			t1       = min(t1, max(za, zb));
		} else if (P.z < A.z || P.z > A.z + h) {
			continue;
		}
		t0 = max(t0, 0.0);
		t1 = min(t1, dist);
		if (t0 >= t1) {
			continue;
		}
		// How near the axis it passes there: dark in the middle, soft at the
		// sides, and rounded off at the head.
		float tc  = clamp(-dot(rel, d2) / max(aa, 1e-4), t0, t1);
		vec2  q   = rel + d2 * tc;
		float zc  = P.z + dir.z * tc;
		float cap = clamp((A.z + h - zc) / r, 0.0, 1.0);
		float re  = max(r * sqrt(cap * (2.0 - cap)), 0.01);
		vis *= smoothstep(re * 0.7, re, length(q));
	}
	return vis;
}

/*
 *  Flying carpets aloft (carpets[]): the shadow each casts, where the ray
 *  crosses its underside.  (Traced through the screen, what rode on it
 *  stood in for posts down to the ground, seats and people, and behind a
 *  rider's sprite the carpet itself was missing: light came through in
 *  their shape.)  Soft at the edges, the more so the higher it flies over
 *  P, as the shadow of something well off the ground.
 */
float carpets_visibility(vec3 P, vec3 dir, float dist) {
	float vis = 1.0;
	for (int i = 0; i < MAX_CARPETS; i++) {
		vec4 A = carpets[2 * i];
		vec4 B = carpets[2 * i + 1];
		if (B.z <= 0.0 || P.z > A.z - 0.5 || dir.z < 1e-3) {
			continue;
		}
		float t = (A.z - P.z) / dir.z;
		if (t > dist) {
			continue;
		}
		vec2  q    = abs(P.xy + dir.xy * t - A.xy) - B.xy;
		float edge = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);    // (< 0 under it.)
		float soft = clamp(1.0 + 0.12 * (A.z - P.z), 1.5, 9.0);
		vis *= smoothstep(-soft, soft, edge);
	}
	return vis;
}

// Is world point Q in a carpet aloft or on it (what rides it), for a ray
// that started below it?  (Its shadow is carpets_visibility()'s.)
bool on_carpet(vec3 Q) {
	for (int i = 0; i < MAX_CARPETS; i++) {
		vec4 A = carpets[2 * i];
		vec4 B = carpets[2 * i + 1];
		if (B.z > 0.0 && trace_from.z < A.z - 0.5 && all(lessThan(abs(Q.xy - A.xy), B.xy + 3.0)) && Q.z > A.z - 2.0
			&& Q.z < A.z + 32.0) {
			return true;
		}
	}
	return false;
}

/*
 *  March from P towards 'dir' for 'dist' units, one screen texel per step so
 *  nothing thin is skipped.  Samples inside the box centred on 'skip_xy.xy'
 *  (half size skip_xy.zw, heights skip_z) are ignored, and so is what's
 *  drawn in it: a light's own lamp or sconce.  Returns 1 if the way is
 *  clear, 0 if blocked.
 */
float trace(vec3 P, vec3 dir, float dist, vec4 skip_xy, vec2 skip_z) {
	vec2  screen_step = dir.xy - dir.z;    // Screen texels moved per world unit.
	float per_unit    = max(abs(screen_step.x), abs(screen_step.y));
	float stepd       = per_unit > 0.25 ? 1.0 / per_unit : 4.0;
	int   steps       = int(min(dist / stepd, 400.0));
#ifdef HAS_ROOFS
	from_under_roof = roofs.z > 0.5 && roof_over(P) && roof_above(P) > P.z + 1.0;
#endif
	trace_off_view = true;
	trace_from     = P;
#ifdef HAS_SWAY
	const vec2 spot = sway_jitter;
	sway_along      = dir * (stepd * spot.x);
	sway_jitter     = vec2(0.0);
#endif
	// (Through leaves, only what gets through the gaps where it first meets
	// them; it goes on, as a trunk or a wall beyond still stops it.)
	float through = 1.0;
	bool  leaves  = false;
	// (People are passed over here: they shade as capsules instead, below.)
	for (int i = 1; i <= steps; i++) {
		vec3 Q    = P + dir * (stepd * float(i));
		bool skip = all(lessThan(abs(Q.xy - skip_xy.xy), skip_xy.zw)) && Q.z > skip_z.x && Q.z < skip_z.y;
		if (!skip && solid_at(Q)) {
			// (Below a top the surface data counts as solid all the way down
			// to the ground, so a tall, thin lamp post stood in for a slab
			// slanting away behind it, which the box round the flame didn't
			// cover: its shadow cut the pool of light round the post off
			// sharp.  What's found is the post itself: pass it by.  Its art
			// spills a little past its box.  Not what it stands on, though:
			// a table still shades the floor under it from its candle.)
			if (skip_xy.z > 0.0 && all(lessThan(abs(hit_surface.xy - skip_xy.xy), skip_xy.zw + 3.0)) && hit_surface.z > skip_z.x + 1.5
				&& hit_surface.z < skip_z.y + 1.0) {
				continue;
			}
			if (hit_person || on_carpet(hit_surface)) {
				continue;
			}
			if (hit_foliage) {
				if (!leaves) {
					leaves  = true;
					through = leaf_gaps(Q);
				}
				if (through > 0.0) {
					continue;
				}
			}
			trace_off_view = false;
#ifdef HAS_SWAY
			sway_jitter = spot;
			sway_along  = vec3(0.0);
#endif
			return 0.0;
		}
	}
	trace_off_view = false;
#ifdef HAS_SWAY
	sway_jitter = spot;
	sway_along  = vec3(0.0);
#endif
	return through * figures_visibility(P, dir, dist) * carpets_visibility(P, dir, dist);
}

float trace(vec3 P, vec3 dir, float dist) {
	return trace(P, dir, dist, vec4(0.0, 0.0, -1.0, -1.0), vec2(0.0));
}

#ifdef HAS_SUN_WINDOWS
// Follow a sun ray from a surface or a floating mote to the inside face
// of the window. All tests are in world units, including the lead strips.
vec3 window_sun(vec3 P, vec3 L, bool scatter) {
	vec3 sum = vec3(0.0);
	for (int i = 0; i < int(window_info.x); ++i) {
		vec4 A = sun_windows[5 * i];
		vec4 B = sun_windows[5 * i + 1];
		float facing = dot(L.xy, B.xy);
		float t = dot(A.xy - P.xy, B.xy) / max(facing, 0.001);
		vec3 origin = P;
		float path = 1.0;
		if (scatter) {
			// A screen ray goes up (1,1,1) from the visible surface.
			// Clip it to the four sides of the shaft and the glass, then
			// sample visibility at the midpoint of the lit interval.
			float dt = -(B.x + B.y) / max(facing, 0.001);
			vec3 hit = P + L * t - A.xyz;
			vec3 rate = 1.0 + L * dt;
			vec3 slope = vec3(dot(rate.xy, abs(B.yx)), rate.z, dt);
			slope = mix(slope, vec3(0.0001), lessThan(abs(slope), vec3(0.0001)));
			vec3 start = vec3(dot(hit.xy, abs(B.yx)), hit.z, t);
			vec3 a = (vec3(-A.w, 0.0, 0.0) - start) / slope;
			vec3 b = (vec3(A.w, B.z, 100.0) - start) / slope;
			vec3 lo = min(a, b), hi = max(a, b);
			float enter = max(0.0, max(lo.x, max(lo.y, lo.z)));
			float leave = min(A.z + B.z - P.z, min(hi.x, min(hi.y, hi.z)));
			if (leave <= enter) {
				continue;
			}
			float middle = 0.5 * (enter + leave);
			origin += middle;
			t += middle * dt;
			path = 1.0 - exp(-0.08 * (leave - enter));
		}
		if (facing <= 0.0 || t <= 0.0 || t > 144.0) {
			continue;
		}
		vec3 hit = origin + L * t - A.xyz;
		float x = dot(hit.xy, abs(B.yx));
		float y = hit.z - 0.5 * B.z;
		float edge = min(A.w - abs(x), 0.5 * B.z - abs(y));
		float penumbra = 0.50 + 0.026 * t;
		if (edge < -penumbra) {
			continue;
		}

		// Shadows from furniture and interior walls. Stop short of the
		// window's own solid box. Only march inside the projected patch.
		float pass = smoothstep(-penumbra, penumbra, edge);
		int steps = int(clamp(ceil(t / 3.0), 2.0, 32.0));
		trace_from = origin;
		for (int k = 1; k < steps; ++k) {
			vec3 Q = origin + L * (max(t - 1.0, 0.0) * float(k) / float(steps));
			ivec2 q = ivec2(floor(Q.xy - Q.z));
			bool on = all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, ivec2(tex_size.xy)));
			if (on ? solid_in(texelFetch(u_gbuf, q, 0), Q) : solid_off_view(Q)) {
				pass = 0.0;
				break;
			}
		}
		if (pass <= 0.0) {
			continue;
		}

		// The same three bands of glass sampled from the original art
		// colour the panes and the dust. Soften the bars farther away.
		float bar = abs(x) - A.w / 3.0;
		float lead = min(abs(bar), abs(y));
		float frame = 1.0 - 0.92 * (1.0 - smoothstep(0.34, 1.0 + penumbra, lead)) / (1.0 + 0.012 * t);
		vec3 left = sun_windows[5 * i + 2].rgb;
		vec3 mid = sun_windows[5 * i + 3].rgb;
		vec3 right = sun_windows[5 * i + 4].rgb;
		float blur = (scatter ? 3.5 : 1.4) * penumbra;
		vec3 tint = mix(mid, x < 0.0 ? left : right, smoothstep(-blur, blur, bar));
		// Adjacent panes mix in the air. Let some of that colour into
		// the projected pattern too, especially far from the glass.
		vec3 mean = (left + mid + right) / 3.0;
		tint = mix(tint, mean, scatter ? 0.58 : 0.12 + 0.20 * smoothstep(8.0, 72.0, t));
		float energy = pass * path * B.w * (1.0 - smoothstep(72.0, 144.0, t));
		sum += mix(vec3(1.0), tint, 0.84) * energy * (scatter ? 1.0 : frame);
	}
	float sky_pass = (1.0 - smoothstep(0.0, 0.65, max(weather.x, weather.y))) * (1.0 - winter.w);
	return min(sum, vec3(1.0)) * sun_color.rgb * sky_pass;
}
#endif
