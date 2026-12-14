/*
 *  climate.h - Britannia's own weather: a calendar with seasons, and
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

#ifndef CLIMATE_H
#define CLIMATE_H

#include <string>

/*
 *  The weather is the same every time it's asked for a place and a time,
 *  so nothing needs saving: loading a game, sleeping or teleporting all
 *  find the weather (and the snow on the ground) as it would have been.
 *  The game's random weather eggs are left out while this is on; weather
 *  the game's scripts set, and magic sparkles, still show on top.
 */
class Climate {
public:
	// The calendar: a year of four seasons of ten days (a game day is two
	// hours of play, so a season is about twenty).  A new game (day 0)
	// starts late in the summer: the story darkens through the autumn,
	// winter comes in the middle of it, and the end comes with the spring.
	static constexpr int season_days = 10;
	static constexpr int year_days   = 4 * season_days;
	static constexpr int start_day   = season_days + 7;    // Day 0 is Summer 8.
	// Serpent Isle's story begins in the autumn (its trees have turned
	// already): day 0 is Autumn 3, the winter comes early, and the year is
	// well round before the end.
	static constexpr int start_day_si = 2 * season_days + 2;
	// Day 0's place in the year, in the game that's running.
	static int first_day();

	enum Season {
		Spring,
		Summer,
		Autumn,
		Winter
	};

	static int day_of_year(int day) {    // 0 to year_days - 1.
		return (day + first_day()) % year_days;
	}

	static int year_of(int day) {    // From 1.
		return (day + first_day()) / year_days + 1;
	}

	static Season season_of(int day) {
		return Season(day_of_year(day) / season_days);
	}

	static int day_in_season(int day) {    // 1 to season_days.
		return day_of_year(day) % season_days + 1;
	}

	static const char* season_name(Season s);
	static std::string date_text(int day);    // "Autumn 11".
	// The game day (closest to 'day') that's the given day of a season.
	static int day_for(int day, Season s, int in_season);

	// The weather over a tile at a time (game minutes since day 0).
	struct Sky {
		float cloud = 0;     // 0 clear to 1 overcast.
		float rain  = 0;     // Falling, 0-1 (rain alone up to half; storms harder).
		float snow  = 0;     // Falling, 0-1.
		float fog   = 0;     // 0-1.
		float storm = 0;     // A thunderstorm, 0-1 (thunder and lightning over a half).
		float gale  = 0;     // The wind: 0 a breeze, 1 a gale (and with snow falling, a blizzard).
		float temp  = 10;    // Degrees.

		// Snow driven on a gale, 0-1.
		float blizzard() const {
			return snow * gale;
		}
	};

	static Sky sample(double tx, double ty, double minutes);

	// The sun on a day (game minutes): hours from sunrise to sunset (round
	// 13:00), short in winter and long in summer, and its height at noon.
	static void sun_for(double minutes, float& day_length, float& peak);

	// Britannia's moons: Trammel (0), the larger, and Felucca (1).  Their
	// month is 28 days, starting with both new.  Trammel goes through its
	// eight phases in nine days (two nights new, three as the month turns),
	// Felucca in fourteen (two nights to a phase, but one new and one
	// full).  The phases change at midnight and are named for the towns,
	// from Moonglow (new) through Minoc (full) to New Magincia.
	static constexpr int lunar_days  = 28;
	static constexpr int lunar_start = 4;    // Day 0 is the 5th: bright moons the first nights.

	static int lunar_day(int day) {    // 1 to lunar_days.
		return ((day + lunar_start) % lunar_days + lunar_days) % lunar_days + 1;
	}

	static int         moon_phase(int moon, int dom);    // 0 (new) to 7; 4 is full.
	static const char* phase_name(int phase);            // "Minoc".
	// How far through its cycle each moon is (game minutes), 0-1 (0 new,
	// 0.5 full), moving on smoothly: the phase of the lore at noon, and
	// half way to the next one at midnight.  'held_dom' (1-28, testing)
	// keeps the moons as on that day of their month.
	static void moons_for(double minutes, float phase[2], int held_dom = -1);

	// The ground there then, from the weather of the days before.
	struct Ground {
		float wet  = 0;    // 0-1.
		float snow = 0;    // Snow lying, 0-1.
		float ice  = 0;    // Puddles frozen over, 0-1 (how full the hollows are).
	};

	static Ground ground_at(double tx, double ty, double minutes);

	static Climate& get();

	// Is it deciding the weather?  (Black Gate or Serpent Isle, the new
	// lighting's weather, and seasons on in its options.)
	static bool active();

	// Once a frame: the weather where the Avatar is.
	void update(int tx, int ty, double minutes);

	const Sky& now() const {
		return sky;
	}

	const Ground& ground() const {
		return grd;
	}

	// For the music: 0 none, 1 snowing hard (or a blizzard), 2 a thunderstorm (as
	// Effects_manager::get_weather).
	int music_weather() const;

	// While the test window has weather set by hand, this keeps quiet.
	bool quiet = false;

private:
	Sky    sky;
	Ground grd;
	// The ground at the start and end of the current game hour, and where.
	Ground hour_from, hour_to;
	long   ground_hour = -1;
	int    ground_tx   = -10000;
	int    ground_ty   = -10000;
	long   lightning_checked = -1;    // Game minute last checked.
	unsigned long lightning_at = 0;    // When that was (so a time-lapse night doesn't flicker with it).
};

#endif
