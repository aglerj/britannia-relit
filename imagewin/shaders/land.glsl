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
// Shared by the depth pass and the full-resolution parallax lookup.
// Both bind the roof map with linear filtering.
// The land's height at world point p (world units), as terrain_under
// (frame.glsl) but held at the map's edge beyond it (it reads 0 there, a
// cliff to the wide disc's taps near the edge of the view).
float land_height(vec2 p) {
	vec2  c    = (p + env2.zw) / 8.0 - roofs.xy;
	ivec2 size = roof_size();
	c          = clamp(c, vec2(0.0), vec2(size - 1) - 0.001);
	// One lookup interpolates the four tile corners.
	vec2 uv = (c + vec2(0.5, float(size.y) + 0.5)) / vec2(textureSize(u_roof, 0));
	return textureLod(u_roof, uv, 0.0).r * (255.0 / 4.0);
}

// Where the land drawn at game texel t lies (world xy at lift 0): raised,
// the land is drawn as high up and left as it is high, so found in a few
// steps (its slopes are gentle).
vec2 land_point(vec2 t) {
	if (!terrain_raised()) {
		return t;
	}
	float h = land_height(t);
	h       = land_height(t + h);
	h       = land_height(t + h);
	return t + h;
}
