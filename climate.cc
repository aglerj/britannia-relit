/*
 *  climate.cc - Britannia's own weather: a calendar with seasons, and
 *  weather that drifts over the land, all worked out from the game's clock.
 *
 *  Copyright (C) 2026  Britannia Relit (a fork of Exult)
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

#include "climate.h"

#include "effects.h"
#include "chunks.h"
#include "chunkter.h"
#include "game.h"
#include "gamemap.h"
#include "gamewin.h"
#include "hdlights.h"
#include "lightrender.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>

namespace {
	constexpr double tau = 6.283185307179586;

	float smoothstep(float a, float b, float x) {
		const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
		return t * t * (3 - 2 * t);
	}

	// A bump around 'at' (hours of the day, wrapping), 'width' wide.
	float bell(double hour, double at, double width) {
		double d = std::fmod(std::abs(hour - at), 24.0);
		d        = std::min(d, 24.0 - d) / width;
		return float(std::exp(-d * d));
	}

	float hash3(int x, int y, int z) {
		uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(y) * 0xd8163841u ^ uint32_t(z) * 0xcb1ab31fu;
		h ^= h >> 13;
		h *= 0x5bd1e995u;
		h ^= h >> 15;
		return float(h & 0xffffffu) / float(0xffffffu);
	}

	// Smooth noise, 0-1.
	float noise3(double x, double y, double z) {
		const double fx = std::floor(x);
		const double fy = std::floor(y);
		const double fz = std::floor(z);
		const int    ix = int(fx);
		const int    iy = int(fy);
		const int    iz = int(fz);
		auto         fade = [](double t) {
            return float(t * t * (3 - 2 * t));
		};
		const float ux = fade(x - fx);
		const float uy = fade(y - fy);
		const float uz = fade(z - fz);
		auto        lerp = [](float a, float b, float t) {
            return a + (b - a) * t;
		};
		float c[2];
		for (int k = 0; k < 2; k++) {
			const float a = lerp(hash3(ix, iy, iz + k), hash3(ix + 1, iy, iz + k), ux);
			const float b = lerp(hash3(ix, iy + 1, iz + k), hash3(ix + 1, iy + 1, iz + k), ux);
			c[k]          = lerp(a, b, uy);
		}
		return lerp(c[0], c[1], uz);
	}

	float fbm(double x, double y, double z, int octaves) {
		float sum  = 0;
		float amp  = 0.5f;
		float norm = 0;
		for (int i = 0; i < octaves; i++) {
			sum += amp * noise3(x, y, z);
			norm += amp;
			x = x * 2.03 + 17.1;
			y = y * 2.03 - 9.7;
			z = z * 1.7 + 3.3;
			amp *= 0.55f;
		}
		return sum / norm;
	}

	/*
	 *  Britannia's weather by region, from where the game's own weather
	 *  eggs are: what kind there is, and how often it comes.
	 */
	struct Region {
		float x, y, r;    // Middle and size, tiles.
		float wet;        // More cloud and rain.
		float storm;      // More thunder.
		float fog;        // More fog.
		float cold;       // Degrees colder (mountains).
		float gloom;      // Never less cloud than this.
		float dry;        // 1: no rain or snow at all (desert), and warmer.
		float mild;       // Degrees warmer in winter (islands, by the sea).
	};

	/*
	 *  Serpent Isle's.  (Its frozen north isn't here: that is wherever the
	 *  ground is snow and ice, Frozen_at.)
	 */
	const Region si_regions[] = {
			// Storms: the coast the story opens on, the straits.
			{ 600, 2450, 420, 0.04f, 0.22f,  0.0f, 0,    0, 0, 0}, // West of Monitor.
			{1300, 2150, 300, 0.04f, 0.18f,  0.0f, 0,    0, 0, 0}, // The Sleeping Bull.
			{1900, 1900, 320, 0.05f, 0.22f,  0.0f, 0,    0, 0, 0}, // The strait before Moonshade.
			{1700, 2700, 300, 0.04f, 0.18f,  0.0f, 0,    0, 0, 0}, // The southern sea.
			// Fog: the swamp, and Fawn out on the water.
			{1560, 1480, 280, 0.03f,  0.0f, 0.16f, 0,    0, 0, 0}, // Gorlab swamp.
			{1050, 1800, 240,  0.0f,  0.0f, 0.10f, 0,    0, 0, 0}, // Fawn.
			// Under the ice: the snow comes early and goes late.
			{1450, 1200, 420, 0.02f,  0.0f,  0.0f, 5,    0, 0, 0}, // The northern forest.
			{ 600, 1350, 330, 0.02f,  0.0f,  0.0f, 5,    0, 0, 0}, // The western forest.
			{2330, 1100, 260, 0.02f,  0.0f,  0.0f, 4,    0, 0, 0}, // The isles of the north-east.
			// The sea keeps the winters mild.
			{2300, 1900, 460,  0.0f,  0.0f,  0.0f, 0,    0, 0, 6}, // Moonshade.
			{1050, 1800, 260,  0.0f,  0.0f,  0.0f, 0,    0, 0, 5}, // Fawn.
			{2070, 1320, 200,  0.0f,  0.0f,  0.0f, 0,    0, 0, 5}, // The Mad Mage's isle.
	};

	/*
	 *  How much the ground round a tile is ground that's always snow and
	 *  ice (hd_lights.txt 'snow': Serpent Isle's north), 0-1: it never
	 *  thaws there.  (The last place asked about is kept.)
	 */
	float Frozen_at(double tx, double ty) {
		static int   at_x = -100000;
		static int   at_y = -100000;
		static int   game = -1;
		static float kept = 0;
		Game_window* gwin = Game_window::get_instance();
		Game_map*    map  = gwin ? gwin->get_map() : nullptr;
		if (!map) {
			return 0;
		}
		const int qx = int(std::floor(tx / 8));
		const int qy = int(std::floor(ty / 8));
		if (qx == at_x && qy == at_y && game == int(Game::get_game_type())) {
			return kept;
		}
		at_x = qx;
		at_y = qy;
		game = int(Game::get_game_type());
		Hd_object_table& table = Hd_object_table::get();
		int              snow  = 0;
		int              all   = 0;
		for (int dy = -24; dy <= 24; dy += 6) {
			for (int dx = -24; dx <= 24; dx += 6) {
				const int x = (qx * 8 + 4 + dx + c_num_tiles) % c_num_tiles;
				const int y = (qy * 8 + 4 + dy + c_num_tiles) % c_num_tiles;
				// (From the map's terrain itself: far from the party, the
				// chunk there hasn't been read.)
				const Chunk_terrain* terrain
						= Game_map::get_terrain(map->get_terrain_num(x / c_tiles_per_chunk, y / c_tiles_per_chunk));
				if (!terrain) {
					continue;
				}
				const ShapeID flat = terrain->get_flat(x % c_tiles_per_chunk, y % c_tiles_per_chunk);
				all++;
				snow += !flat.is_invalid() && table.is_snow(flat.get_shapenum()) ? 1 : 0;
			}
		}
		kept = all ? smoothstep(0.06f, 0.3f, float(snow) / float(all)) : 0.0f;
		return kept;
	}

	const Region bg_regions[] = {
			// Storms.
			{ 540,  335, 200, 0.05f, 0.25f,  0.0f, 0,    0, 0, 0}, // Yew's forest.
			{1300, 1040, 290, 0.05f, 0.25f, 0.06f, 0,    0, 0, 0}, // The Fens.
			{ 930, 1910, 170, 0.04f, 0.25f,  0.0f, 0,    0, 0, 0}, // Between Paws and Trinsic.
			{1630, 1930, 260, 0.05f, 0.25f,  0.0f, 0,    0, 0, 0}, // Buccaneer's Den.
			{1920,  860, 170, 0.04f, 0.20f,  0.0f, 0,    0, 0, 0}, // West of Vesper.
			{2550, 2790, 300, 0.05f, 0.25f,  0.0f, 0,    0, 0, 0}, // The southern seas.
			{1790, 2520, 220, 0.04f, 0.20f,  0.0f, 0,    0, 0, 0},
			{ 480, 2690, 200, 0.04f, 0.20f,  0.0f, 0,    0, 0, 0}, // Off Jhelom.
			{1010, 2640, 140, 0.03f, 0.15f,  0.0f, 0,    0, 0, 0},
			// The cold north: snow.  (The far north-east island too: the
			// game has snow there.)
			{ 750,  850, 320, 0.02f,  0.0f,  0.0f, 6,    0, 0, 0}, // Mountains south of Yew,
			{ 520, 1250, 260, 0.02f,  0.0f,  0.0f, 6,    0, 0, 0}, //  down to west of Britain.
			{1390,  610, 210, 0.02f,  0.0f,  0.0f, 6,    0, 0, 0}, // West of Minoc.
			{2040,  500, 210, 0.02f,  0.0f,  0.0f, 6,    0, 0, 0}, // East of Minoc.
			{2820,  860, 230, 0.02f,  0.0f,  0.0f, 6,    0, 0, 0}, // The far north-east.
			// Fog.
			{1130, 1760, 230,  0.0f,  0.0f, 0.14f, 0,    0, 0, 0}, // Lowlands east of Paws,
			{1220, 2200, 210,  0.0f,  0.0f, 0.14f, 0,    0, 0, 0}, //  down to Trinsic.
			{1576, 1287, 160,  0.0f,  0.0f, 0.12f, 0,    0, 0, 0}, // Cove.
			{1655, 2595, 160,  0.0f,  0.0f, 0.14f, 0,    0, 0, 0}, // The southern islands.
			{1764, 2047, 130,  0.0f,  0.0f, 0.10f, 0,    0, 0, 0},
			{1979, 2199, 130,  0.0f,  0.0f, 0.10f, 0,    0, 0, 0},
			// Skara Brae: always grey.
			{ 280, 1500, 300, 0.03f,  0.0f, 0.08f, 0, 0.85f, 0, 0},
			// Vesper, its desert and the jungle by it: dry and warm, never
			// rain or snow.
			{2300,  930, 480,  0.0f,  0.0f,  0.0f, 0,    0, 1, 0},
			// The islands: the sea keeps the winters mild (rain, hardly
			// ever snow).
			{ 270, 1500, 320,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // Skara Brae.
			{2790, 1620, 330,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // Moonglow.
			{ 300, 2600, 400,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // Jhelom.
			{1620, 1900, 290,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // Buccaneer's Den.
			{1480, 2750, 230,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // Serpent's Hold.
			{2200, 2760, 260,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // Terfin.
			{2720, 2600, 340,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // The Isle of the Avatar.
			{2140, 2140, 310,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // South-east of Buccaneer's Den.
			{1800, 2550, 210,  0.0f,  0.0f,  0.0f, 0,    0, 0, 7}, // The southern islands.
	};


	// How much sun (0-1) there is at a time (game minutes).
	float daylight(double minutes) {
		float length;
		float peak;
		Climate::sun_for(minutes, length, peak);
		const double day_t = (std::fmod(minutes / 60.0, 24.0) - (13.0 - 0.5 * length)) / length;
		return std::clamp(float(std::sin(day_t * tau / 2)), 0.0f, 1.0f) * peak / 64;
	}

	// The ground over one game hour of weather (at 'minutes').
	void step(Climate::Ground& g, const Climate::Sky& s, double minutes) {
		const float sun  = (1 - s.cloud) * daylight(minutes);
		float       melt = 0;
		g.snow           = std::min(g.snow + 0.6f * s.snow, 1.0f);
		if (s.temp > 0) {    // Thaw: warmth, sun and rain.
			melt = std::min(g.snow, 0.04f * s.temp + 0.25f * sun * std::min(s.temp / 3, 1.0f) + 0.3f * s.rain);
		}
		g.snow -= melt;
		g.wet += 1.2f * s.rain + 0.1f * s.fog + 0.8f * melt;
		// Water standing in the hollows freezes over in a frost, and thaws
		// again.  (The ice lies for days: it doesn't soak away or dry off.)
		if (s.temp < 0) {
			const float freeze = std::min({g.wet, 1.0f, 0.15f - 0.1f * s.temp});
			g.ice              = std::min(g.ice + freeze, 1.0f);
			g.wet -= freeze;
		} else {
			const float thaw = std::min(g.ice, 0.08f * s.temp + 0.3f * sun + 0.4f * s.rain);
			g.ice -= thaw;
			g.wet += thaw;
		}
		g.ice = std::max(g.ice - 0.004f, 0.0f);
		if (s.rain < 0.05f) {    // Drying.
			g.wet -= 0.05f + 0.012f * std::max(s.temp, 0.0f) + 0.15f * sun;
		}
		g.wet = std::clamp(g.wet, 0.0f, 1.0f);
	}

	// Long enough for a winter's snow to have built up.
	constexpr long history_hours = 15 * 24;
}    // namespace

const char* Climate::season_name(Season s) {
	static const char* const names[] = {"Spring", "Summer", "Autumn", "Winter"};
	return names[s];
}

std::string Climate::date_text(int day) {
	return std::string(season_name(season_of(day))) + " " + std::to_string(day_in_season(day));
}

int Climate::day_for(int day, Season s, int in_season) {
	const int target = int(s) * season_days + std::clamp(in_season, 1, season_days) - 1;
	int       delta  = target - day_of_year(day);
	if (delta > year_days / 2) {
		delta -= year_days;
	} else if (delta <= -year_days / 2) {
		delta += year_days;
	}
	const int result = day + delta;
	return result < 0 ? result + year_days : result;
}

Climate::Sky Climate::sample(double tx, double ty, double minutes) {
	const double hours = minutes / 60.0;
	const double hour  = std::fmod(hours, 24.0);
	const double doy   = std::fmod(hours / 24.0 + first_day(), double(year_days));
	// By region.
	float wet   = 0;
	float storm = 0;
	float fog   = 0;
	float cold  = 0;
	float gloom = 0;
	float dry   = 0;
	float mild  = 0;
	const Region* regions = GAME_SI ? si_regions : bg_regions;
	const size_t  count   = GAME_SI ? std::size(si_regions) : GAME_BG ? std::size(bg_regions) : 0;
	{
		for (size_t i = 0; i < count; i++) {
			const Region& r = regions[i];
			const float d = float(std::hypot(tx - r.x, ty - r.y));
			const float w = 1 - smoothstep(0.5f * r.r, r.r, d);
			if (w <= 0) {
				continue;
			}
			wet += w * r.wet;
			storm += w * r.storm;
			fog += w * r.fog;
			cold += w * r.cold;
			gloom = std::max(gloom, w * r.gloom);
			dry   = std::max(dry, w * r.dry);
			mild  = std::max(mild, w * r.mild);
		}
	}
	// The seasons: 1 at midsummer, -1 at midwinter.  Late autumn and
	// winter are the wettest.
	const float summer = float(std::cos(tau * (doy / year_days - 0.375)));
	const float rainy  = 0.03f * float(std::cos(tau * (doy / year_days - 0.75)));
	// Winter: grey skies, and snow often.
	const float winter = std::max(-summer, 0.0f);
	// Fronts come in from the west, the wind veering slowly.
	const double dx   = hours * 150 + 500 * std::sin(hours / 41.0);
	const double dy   = 350 * std::sin(hours / 57.0 + 1.3) + hours * 20;
	float        h    = fbm((tx - dx) / 900, (ty - dy) / 900, hours / 20, 3);
	// Summer afternoons: showers and thunder build up.
	const float  heat = std::max(summer, 0.0f) * bell(hour, 16, 3);
	h += wet + rainy + 0.05f * heat + 0.06f * winter - 0.35f * dry;

	Sky s;
	// (The desert sees a cloud now and then, never rain.)
	s.cloud            = std::max(smoothstep(0.43f, 0.70f, h + 0.25f * dry), gloom);
	s.temp = 8 + 13 * summer + 4 * float(std::cos(tau * (hour - 15) / 24)) * (1 - 0.6f * s.cloud)
			 + (float(ty) / 3072 - 0.45f) * 8 - cold + dry * (5 + 4 * winter) + mild * (0.5f - 0.5f * summer);
	// (Never above freezing on ground that's always snow and ice.)
	if (const float frozen = Frozen_at(tx, ty); frozen > 0) {
		s.temp = std::min(s.temp, s.temp * (1 - frozen) - 5.0f * frozen);
	}
	// Snow falls from lighter cloud than rain does.
	const float flakes = 1 - smoothstep(0.0f, 2.0f, s.temp);
	const float lo     = 0.615f - 0.045f * flakes;
	const float precip = smoothstep(lo, lo + 0.085f, h) * (1 - dry);
	s.snow             = precip * flakes * (1 - smoothstep(0.3f, 0.6f, dry));
	// Rain alone is steady and no harder than half; a thunderstorm pours.
	s.storm = smoothstep(0.64f, 0.74f, h + storm + 0.08f * heat) * smoothstep(5, 11, s.temp) * smoothstep(0.3f, 0.6f, precip);
	s.rain  = precip * (1 - flakes) * (0.5f + 0.5f * s.storm);
	// Gales: now and then a deep front brings a hard wind for some hours,
	// most often in the winter and over the cold north; with snow falling,
	// a blizzard (the snow heavier, driven on the wind).
	const float gust = fbm((tx - dx) / 1300 + 71.0, (ty - dy) / 1300 - 23.0, hours / 11 + 300, 2)
					   + 0.08f * winter - 0.06f * std::max(summer, 0.0f) + 0.3f * (h - 0.6f) + 0.008f * cold;
	s.gale = smoothstep(0.74f, 0.82f, gust) * (1 - dry);
	s.snow = std::min(s.snow * (1 + 0.5f * s.gale), 1.0f);
	// Fog: round sunrise, in the damp lowlands, mostly in autumn; gone by
	// the afternoon.
	float       day_length;
	float       peak;
	sun_for(minutes, day_length, peak);
	const float f = fbm(tx / 650 + 37.0, ty / 650 - 11.0, hours / 5 + 101, 2) + fog
					+ 0.12f * bell(hour, 13.5 - 0.5 * day_length, 2.2)
					- 0.10f * bell(hour, 14, 3.5) + 0.07f * float(std::cos(tau * (doy / year_days - 0.625)))
					+ 0.25f * (h - 0.5f);
	s.fog   = smoothstep(0.70f, 0.80f, f) * (1 - 0.7f * precip) * (1 - dry);
	s.cloud = std::max(s.cloud, 0.5f * s.fog);
	return s;
}

Climate::Ground Climate::ground_at(double tx, double ty, double minutes) {
	const long now = long(std::floor(minutes / 60));
	Ground     g;
	for (long h = std::max(now - history_hours, 0L); h < now; h++) {
		step(g, sample(tx, ty, h * 60.0 + 30), h * 60.0 + 30);
	}
	g.snow = std::max(g.snow, Frozen_at(tx, ty));    // (It always lies there.)
	return g;
}

Climate& Climate::get() {
	static Climate climate;
	return climate;
}

bool Climate::active() {
	const Game_window* gwin = Game_window::get_instance();
	return gwin && (GAME_BG || GAME_SI) && gwin->shows_hd_weather() && Light_frame::get().seasons;
}

int Climate::first_day() {
	return GAME_SI ? start_day_si : start_day;
}

void Climate::update(int tx, int ty, double minutes) {
	sky = sample(tx, ty, minutes);
	if (quiet) {    // (The test window's weather instead.)
		const float temp = sky.temp;
		sky              = Sky();
		sky.temp         = temp;
	}
	// The ground: worked out afresh each game hour (or on going somewhere
	// else), and between the hour's start and end in between.
	const long hour = long(std::floor(minutes / 60));
	if (hour != ground_hour || std::abs(tx - ground_tx) > 48 || std::abs(ty - ground_ty) > 48) {
		hour_from = ground_at(tx, ty, hour * 60.0);
		hour_to   = hour_from;
		step(hour_to, sample(tx, ty, hour * 60.0 + 30), hour * 60.0 + 30);
		ground_hour = hour;
		ground_tx   = tx;
		ground_ty   = ty;
	}
	const float t = std::clamp(float(minutes / 60 - double(hour)), 0.0f, 1.0f);
	grd.wet       = hour_from.wet + (hour_to.wet - hour_from.wet) * t;
	grd.snow      = hour_from.snow + (hour_to.snow - hour_from.snow) * t;
	grd.ice       = hour_from.ice + (hour_to.ice - hour_from.ice) * t;
	// Thunder: now and then in a storm, more often the worse it is.
	// (By the clock on the wall too: a night that goes by in seconds, slept
	// through, would flash many times a second.)
	const long          minute = long(minutes);
	const unsigned long now    = Game::get_ticks();
	if (minute != lightning_checked && (now - lightning_at >= 3000 || now < lightning_at)) {
		lightning_checked = minute;
		lightning_at      = now;
		if (!quiet && sky.storm > 0.5f && std::rand() % 100 < int(55 * sky.storm)) {
			Game_window::get_instance()->get_effects()->add_effect(
					std::make_unique<Lightning_effect>(1, std::rand() % 4000));
		}
	}
}

void Climate::sun_for(double minutes, float& day_length, float& peak) {
	const double doy    = std::fmod(minutes / (60.0 * 24) + first_day(), double(year_days));
	const float  summer = float(std::cos(tau * (doy / year_days - 0.375)));
	day_length          = 13.5f + 4.25f * summer;    // 4:15-21:45 at midsummer, 8:30-17:30 at midwinter.
	peak                = 47 + 17 * summer;
}

int Climate::moon_phase(int moon, int dom) {
	static constexpr int felucca[14] = {0, 1, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6, 7, 7};
	if (moon == 0) {
		return std::max(0, (dom + 8) % 9 - 1);
	}
	return felucca[(dom - 1) % 14];
}

const char* Climate::phase_name(int phase) {
	static const char* const names[8]
			= {"Moonglow", "Britain", "Jhelom", "Yew", "Minoc", "Trinsic", "Skara Brae", "New Magincia"};
	return names[phase & 7];
}

void Climate::moons_for(double minutes, float phase[2], int held_dom) {
	// Days since noon of day 0: the phase of each day at its noon, and
	// straight on from one to the next.
	const double days = minutes / (60.0 * 24) - 0.5;
	const int    day  = int(std::floor(days));
	const float  t    = held_dom > 0 ? 0.0f : float(days - day);
	const int    dom0 = held_dom > 0 ? held_dom : lunar_day(day);
	const int    dom1 = held_dom > 0 ? held_dom : lunar_day(day + 1);
	for (int moon = 0; moon < 2; moon++) {
		const int from = moon_phase(moon, dom0);
		const int on   = (moon_phase(moon, dom1) - from + 8) % 8;    // (7 to 0: one on.)
		phase[moon]    = std::fmod((from + on * t) / 8.0f, 1.0f);
	}
}

int Climate::music_weather() const {
	if (sky.storm > 0.5f) {
		return 2;
	}
	return sky.snow >= 0.5f ? 1 : 0;
}
