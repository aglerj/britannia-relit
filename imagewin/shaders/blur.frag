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
 *  blur.frag - Softens the occlusion pass's shadows.  A 5x5 blur that only
 *  mixes texels lying on similar surfaces (close in height and facing the
 *  same way), so shadows don't bleed from the ground onto walls.
 *
 *  A texel a swaying tree reaches over counts for less the more of it the
 *  tree hides, and for nothing as the tree comes to its middle and takes
 *  it (tree.frag): else the shadows beside a crown jumped each time the
 *  crown stepped on to the next texel, the hidden texel's dark gone from
 *  the blur at once.
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 1) uniform sampler2D u_occlusion;
layout(set = 2, binding = 2) uniform sampler2D u_gbuf;
layout(set = 2, binding = 3) uniform sampler2D u_nbuf;
layout(set = 2, binding = 4) uniform sampler2D u_index;    // The pixels' plane: what trees reach over (tree.frag).

#include "frame.glsl"

void main() {
	ivec2 size   = ivec2(tex_size.xy);
	ivec2 texel  = ivec2(floor(v_uv * tex_size.xy));
	vec4  g0     = texelFetch(u_gbuf, texel, 0);
	float z0     = g0.r * 255.0;
	vec3  n0     = normal_of(texelFetch(u_nbuf, texel, 0));
	int   unlit0 = flags_of(g0) & UNLIT;
	vec4  sum    = vec4(0.0);
	float wsum   = 0.0;
	for (int dy = -2; dy <= 2; dy++) {
		for (int dx = -2; dx <= 2; dx++) {
			ivec2 q = clamp(texel + ivec2(dx, dy), ivec2(0), size - 1);
			vec4  g = texelFetch(u_gbuf, q, 0);
			if ((flags_of(g) & UNLIT) != unlit0) {
				continue;
			}
			vec3  n = normal_of(texelFetch(u_nbuf, q, 0));
			float w = exp(-0.3 * float(dx * dx + dy * dy)) * exp(-0.4 * abs(g.r * 255.0 - z0))
					  * pow(max(dot(n, n0), 0.0), 8.0);
			if (pass.z > 0.5) {    // (Only while trees sway.)
				int over = int(texelFetch(u_index, q, 0).b * 255.0 + 0.5);
				if (over != 0) {
					w *= max(1.0 - 2.0 * abs(sway_decode(over)), 0.002);
				}
			}
			sum += texelFetch(u_occlusion, q, 0) * w;
			wsum += w;
		}
	}
	o_color = wsum > 0.0 ? sum / wsum : texelFetch(u_occlusion, texel, 0);
}
