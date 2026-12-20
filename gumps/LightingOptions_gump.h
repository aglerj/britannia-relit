/*
Copyright (C) 2026 Britannia Relit

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/

#ifndef LIGHTINGOPTIONS_GUMP_H
#define LIGHTINGOPTIONS_GUMP_H

#include "Modal_gump.h"
#include "lightrender.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

class Gump_button;

/*
 *  Options for the true-colour lighting (imagewin/lightrender.h).
 */
class LightingOptions_gump : public Modal_gump {
	int lighting;    // 0 = original look, 1 = new lighting.
	int quality;     // 0 low, 1 medium, 2 high, 3 custom.
	int bloom;       // Levels: see Light_frame::set_levels.
	int tilt_shift;
	int vignette;
	int occlusion;    // Ambient occlusion: see Light_frame::set_ao.
	int water;      // 0 = original, 1 = new.
	int weather;    // 0 = original, 1 = new, 2 = new with seasons (climate.h).
	int stereo;     // 3D for red/cyan glasses: see Light_frame::set_stereo.
	int terrain;    // Relief (terrain.h): 0 off, 1 subtle, 2 normal, 3 bold.
	// The look (Light_frame::lut): 0 none, else 1 + its index in
	// look_names (the .cube files found, plus one from the config that
	// isn't among them); and how much of it shows: 0-3 for 25-100%.
	int                      look;
	int                      look_strength;
	std::vector<std::string> look_names;
	int                      crt;    // The CRT screen (Light_frame::crt_kind): 0 off.
	int camera;      // 0 = U7's own view, 1 = isometric (Light_frame::iso).
	int iso_zoom;    // 0 wide, 1 medium, 2 close (fills the screen).
	int iso_zoom_loaded;    // (As opened: a zoom set in the config stays unless changed.)
	// Which effects are on (Light_frame::Effect), as being edited.
	bool effects[Light_frame::Fx_count];

	enum button_ids {
		id_first = 0,
		id_ok    = id_first,
		id_cancel,
		id_effects,
		id_first_setting,
		id_lighting = id_first_setting,
		id_quality,
		id_bloom,
		id_tilt_shift,
		id_vignette,
		id_occlusion,
		id_water,
		id_weather,
		id_stereo,
		id_terrain,
		id_look,
		id_look_strength,
		id_crt,
		id_camera,
		id_iso_zoom,
		id_count
	};

	std::array<std::unique_ptr<Gump_button>, id_count> buttons;

	void build_buttons();
	void load_settings();
	void save_settings();

public:
	LightingOptions_gump();

	void paint() override;
	void close() override;
	void cancel();
	void effects_page();

	void toggle_lighting(int state) {
		lighting = state;
	}

	void toggle_quality(int state);

	void toggle_bloom(int state) {
		bloom = state;
	}

	void toggle_tilt_shift(int state) {
		tilt_shift = state;
	}

	void toggle_vignette(int state) {
		vignette = state;
	}

	void toggle_occlusion(int state) {
		occlusion = state;
	}

	void toggle_water(int state) {
		water = state;
	}

	void toggle_weather(int state) {
		weather = state;
	}

	void toggle_stereo(int state) {
		stereo = state;
	}

	void toggle_terrain(int state) {
		terrain = state;
	}

	void toggle_look(int state) {
		look = state;
	}

	void toggle_look_strength(int state) {
		look_strength = state;
	}

	void toggle_crt(int state) {
		crt = state;
	}

	void toggle_camera(int state) {
		camera = state;
	}

	void toggle_iso_zoom(int state) {
		iso_zoom = state;
	}

	Gump_button* on_button(int mx, int my) override;
};

/*
 *  Which of the lighting's effects are on (opened from LightingOptions_gump).
 */
class LightingEffects_gump : public Modal_gump {
	bool* effects;    // The caller's: changed on OK.
	int   states[Light_frame::Fx_count];

	enum button_ids {
		id_ok = 0,
		id_cancel,
		id_first_effect,
		id_count = id_first_effect + Light_frame::Fx_count
	};

	std::array<std::unique_ptr<Gump_button>, id_count> buttons;

public:
	explicit LightingEffects_gump(bool* fx);

	void paint() override;
	void close() override;
	void cancel();
	void toggle(Gump_widget* button);

	Gump_button* on_button(int mx, int my) override;
};

#endif
