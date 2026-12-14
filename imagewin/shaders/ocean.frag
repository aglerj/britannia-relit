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
 *  ocean.frag - The open sea's own waves, at game resolution: the waves
 *  the wind raises, a spectrum of them as an FFT ocean has (here summed
 *  directly): long ones along the wind, shorter and shorter ones riding
 *  them, spread wider about it, each moving at the speed deep water lets
 *  waves of its length move, their crests sharpened as Gerstner waves'
 *  are.  Higher in a wind, a lot higher in a storm.
 *
 *  Writes R the surface's height, GB its slope, and A how much the waves
 *  squeeze the surface together there (the Jacobian of their sideways
 *  motion): 1 on flat water, smaller on crests, below about 0.4 where a
 *  crest is so steep it tumbles over: a whitecap (sea_foam.frag).
 *  water.frag lights the open sea by it; the shallows are sea.glsl's.
 */

layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

#include "frame.glsl"

const int   OCEAN_WAVES = 40;
const float LONGEST     = 64.0;    // Wavelengths, texels.
const float SHORTEST    = 4.5;

void main() {
	vec2  p     = floor(v_uv * tex_size.xy) + 0.5 + env2.zw;    // (In the world: the waves stay put.)
	float t     = tex_size.z;
	vec2  wd    = normalize(wind());
	float along = atan(wd.y, wd.x);
	float wind_ = smoothstep(0.5, 4.5, length(wind()));
	// How rough: a little on a still day, more in a breeze, a lot in rain
	// and a gale.  (Steepness of each wave, so the long ones are highest.)
	float storm = sea_storm();
	float steep = 0.016 + 0.019 * wind_ + 0.044 * storm;
	float chop  = mix(1.35, 1.68, storm);    // How much the crests are sharpened.
	float h     = 0.0;
	vec2  slope = vec2(0.0);
	float jxx   = 0.0;
	float jyy   = 0.0;
	float jxy   = 0.0;
	for (int i = 0; i < OCEAN_WAVES; i++) {
		float fi = float(i);
		float r1 = hash11(fi * 7.13 + 1.1);
		float r2 = hash11(fi * 3.71 + 4.2);
		float r3 = hash11(fi * 5.17 + 9.7);
		float lambda = LONGEST * pow(SHORTEST / LONGEST, (fi + r1) / float(OCEAN_WAVES));
		float k      = TAU / lambda;
		// (Mostly along the wind: the long ones closely, the short ones less so.)
		float x      = r2 * 2.0 - 1.0;
		float a      = along + sign(x) * pow(abs(x), 1.6) * mix(0.45, 1.4, fi / float(OCEAN_WAVES));
		vec2  kd     = vec2(cos(a), sin(a));
		// In high seas put the extra energy into the longer waves.
		float s_i    = steep * (0.55 + 0.9 * r3) * mix(1.0, mix(0.72, 1.28, smoothstep(6.0, 36.0, lambda)), storm);
		float amp    = s_i / k;
		float th     = dot(kd, p) * k - sqrt(GRAVITY * k) * t + r1 * 61.0;
		float sn     = sin(th);
		float cs     = cos(th);
		h += amp * sn;
		slope += kd * (s_i * cs);
		float q = chop * s_i * sn;
		jxx += q * kd.x * kd.x;
		jyy += q * kd.y * kd.y;
		jxy += q * kd.x * kd.y;
	}
	float J = (1.0 - jxx) * (1.0 - jyy) - jxy * jxy;
	o_color = vec4(h, slope, J);
}
