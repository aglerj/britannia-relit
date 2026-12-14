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
 *  glow.frag - The light that bright things give off by themselves (flames,
 *  lantern glass, magic, effects), at half the game's resolution.  bloom.frag
 *  spreads it into a halo.
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 1) uniform sampler2D u_index;
layout(set = 2, binding = 2) uniform sampler2D u_gbuf;
layout(set = 2, binding = 3) uniform sampler2D u_nbuf;
layout(set = 2, binding = 4) uniform sampler2D u_palette;
layout(set = 2, binding = 5) uniform sampler2D u_fx;
layout(set = 2, binding = 6) uniform sampler2D u_mask;    // Water (mask.frag).

#include "frame.glsl"

void main() {
	// Average the 2x2 game pixels under this one.
	ivec2 size = ivec2(tex_size.xy);
	ivec2 base = ivec2(floor(v_uv * tex_size.xy - 0.5));
	vec3  sum  = vec3(0.0);
	for (int j = 0; j < 4; j++) {
		ivec2 q      = clamp(base + ivec2(j & 1, j >> 1), ivec2(0), size - 1);
		int   effect = int(texelFetch(u_fx, q, 0).r * 255.0 + 0.5);
		if (effect != 255) {    // Effects layer: shines like other effects.
			vec3 colour = texelFetch(u_palette, ivec2(effect, 0), 0).rgb;
			sum += emission(colour, vec4(0.0), true, vec2(q) + 0.5) * 2.2;
			continue;
		}
		int  index  = int(texelFetch(u_index, q, 0).r * 255.0 + 0.5);
		vec3 albedo = texelFetch(u_palette, ivec2(index, 0), 0).rgb;
		vec4 g      = texelFetch(u_gbuf, q, 0);
		bool unlit  = (flags_of(g) & UNLIT) != 0;
		if (!unlit && material_of(g) == MAT_LAVA) {
			sum += 0.26 * magma(vec2(q) + 0.5 + env2.zw + g.r * 255.0, tex_size.z, albedo);
		} else {
			sum += emission(albedo, texelFetch(u_nbuf, q, 0), unlit, vec2(q) + 0.5);
		}
		if (texelFetch(u_mask, q, 0).r > 0.5) {    // A soft haze over glittering water.
			vec2 p = vec2(q) + 0.5 + env2.zw;    // (In the world, as water.frag.)
			vec3 N = normalize(vec3(-(swell_slope(p, tex_size.z) + chop_slope(p, tex_size.z)), 1.0));
			vec3 H  = normalize(mix(normalize(normalize(sun_dir.xyz) + vec3(0.57735)), vec3(0.0, 0.0, 1.0), 0.6));
			vec3 H2 = normalize(mix(normalize(normalize(moon2_dir.xyz) + vec3(0.57735)), vec3(0.0, 0.0, 1.0), 0.6));
			sum += sun_color.rgb * texelFetch(u_mask, q, 0).a * pow(max(dot(N, H), 0.0), 400.0) * 0.25;
			if (moon2_color.r > 0.0) {
				sum += moon2_color.rgb * cloud_light(vec3(p, 0.0), moon2_dir.xyz) * pow(max(dot(N, H2), 0.0), 400.0) * 0.25;
			}
		}

	}
	o_color = vec4(sum * 0.25, 1.0);
}
