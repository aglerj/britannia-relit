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
// Smooth the terrain at game resolution. Work over the padded scene
// so stereo and parallax can sample across the edges of the view.
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 2, binding = 1) uniform sampler2D u_roof;

#define HAS_ROOFS 1
#include "frame.glsl"
#include "land.glsl"

// The land's mean height in a disc of radius R round world point p, from
// n taps on a golden-angle spiral.
float land_mean(vec2 p, float R, int n) {
	float sum = 0.0;
	for (int i = 0; i < n; i++) {
		float r = R * sqrt((float(i) + 0.5) / float(n));
		float a = float(i) * 2.39996;
		sum += land_height(p + r * vec2(cos(a), sin(a)));
	}
	return sum / float(n);
}

void main() {
	vec2 p = land_point(v_uv * tex_size.xy);
	float near_z = land_mean(p, depth_cue.z, 6);
	float far_z = land_mean(p, depth_cue.z * 5.0, 12);
	// Subtract before storing in half precision to retain small height
	// differences on high ground. R is for haze, G for relief.
	o_color = vec4(near_z, near_z - far_z, 0.0, 1.0);
}
