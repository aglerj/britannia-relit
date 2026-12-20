/*
 *  lightrender.h - True-colour lighting of the game image on the GPU.
 *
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
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#ifndef INCL_LIGHTRENDER
#define INCL_LIGHTRENDER 1

#include "common_types.h"

#include <memory>
#include <string>
#include <array>
#include <vector>

class Configuration;
struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Surface;
struct SDL_FRect;
struct SDL_GPUDevice;
struct SDL_GPUTexture;
struct SDL_GPUSampler;
struct SDL_GPUShader;
struct SDL_GPUTransferBuffer;
struct SDL_Vertex;
struct SDL_GPURenderState;

/*
 *  A light in the world.  Positions are in screen-relative world units (see
 *  gbuffer.h): X = screen x + Z, Y = screen y + Z, Z = 4 per lift.
 */
struct Point_light {
	float x, y, z;
	float radius;
	float r, g, b;    // Linear colour times intensity.
	float flicker;    // 0 = steady, 1 = flame.
	// The light's own object (half its width and depth, and its bottom and
	// top), which doesn't cast shadows from this light.
	float half_x, half_y, z_min, z_max;
	// Casts shadows (a lamp, a fire); not light only spread about near
	// where it falls (a lit window's glow outside it, sunlight or moonlight
	// on a floor), which would be shaded by the roof over it.
	bool shadow = true;
};

/*
 *  A fountain: the middle of its water surface (world units, like lights)
 *  and the basin's radius.
 */
struct Fountain {
	float x, y, z, radius;
};

/*
 *  Where motes of magic drift up from an enchanted thing or a moongate:
 *  middle (world units, like lights), spread, colour (linear) and style.
 */
struct Magic_motes {
	float x, y, z, spread;
	float r, g, b;
	// Sent as motes[2*i+1].w in frame.glsl. Gates can face either way.
	enum Style { Item, Gate_x, Gate_y, Enchantment, Spell, Reagent, Sleep };
	Style style = Item;
};

/*
 *  A tree dropping leaves: the middle of its crown at the top (world
 *  units), the crown's radius, the leaves' colour (linear) and the height
 *  of the ground they fall to.
 */
struct Leaf_fall {
	float x, y, z, radius;
	float r, g, b;
	float ground;
};

/*
 *  Where smoke rises from (world units, like lights), and how much.
 */
struct Smoke_source {
	float x, y, z, amount;
};

/*
 *  A puff of breath in the cold: where it was breathed out (world units,
 *  like lights), which way the breather faced, how old it is (seconds),
 *  and how much shows (0-1).
 */
struct Breath {
	float x, y, z;
	float seed;
	float dx, dy;
	float age;
	float amount;
};

/*
 *  Someone near the view: where their feet are (world units, like lights),
 *  how they're moving (units per second), how wide they are, and what
 *  they're standing in.
 */
struct Walker {
	enum Ground {
		Dry,
		Water,
		Swamp,
		Dusty,
		Ship,     // A ship under way: x, y its middle, radius half its beam.
		Splash    // Not someone: where a fish broke the water, rings spreading.
	};

	float  x, y, z;
	float  vx, vy;
	float  radius;
	Ground ground;
	float  length = 0;    // (Ships: half their length + 1000 x which way they face, 0 N 1 E 2 S 3 W.  Splashes: how long ago, seconds.)
	float  height = 0;    // How tall they're drawn (world units): for their shadows.
};

/*
 *  A point along a ship's path, for its wake (wake.frag): where the ship's
 *  middle was (screen-relative world units), how long ago (seconds), how
 *  it was moving then (units per second), and half its length.
 */
struct Wake_point {
	float x, y;
	float age;
	float vx, vy;
	float half_length;
};

/*
 *  A footprint in sand, mud or snow: where (world units), which way the
 *  foot pointed (radians), left (+1) or right (-1), and how old (seconds).
 */
struct Footprint {
	float x, y, angle, side, age;
};

/*
 *  Someone struck in combat: where (world units, middle of them), how long
 *  ago (seconds), and whether it glanced off armour.
 */
struct Impact {
	// What struck: a blow glancing off armour, one drawing blood, one on
	// bone or stone (no blood), fire, lightning, magic; a body hitting the
	// ground; and the scorch an explosion leaves.
	enum Kind { glance, blood, bone, fire, shock, magic, thud, scorch };
	float x, y, z, age;    // World units; seconds since.
	Kind  kind  = glance;
	bool  heavy = false;
	int   dir   = -1;      // Thrown towards (16ths of a turn), -1 any way.
	float radius = 0;      // A scorch's, world units.
};

/*
 *  A drip of water off the eaves: where it falls from (world units: the
 *  roof's lower edge) and when (0-1, so drips don't fall together).
 */
struct Drip {
	float x, y, z, phase;
};

// An inward shaft of direct sun. Kept apart from diffuse openings:
// high stained glass can be a storey above the room's ordinary windows.
struct Sun_window {
	float x, y, sill, half_width;    // Middle of the sill at the inside face.
	float out_x, out_y, height, strength;
	float glass[3][3];    // Linear RGB, west to east or north to south.
};

/*
 *  A doorway (an open door, an archway) between a roofed room and the open
 *  air: the middle of its threshold (world units, at the floor), the way
 *  into the room (a unit vector along x or y), its half width and height.
 */
struct Opening {
	float x, y, z;
	float in_x, in_y;
	float half_width, height;
	bool  window = false;    // A window (z: its sill), not a doorway.
	float let_in = 1;        // How much of the daylight a window lets in (shut: a little).
};

/*
 *  A will-o'-the-wisp: where it floats (world units) and how much of it
 *  shows (fading in and out), 0-1.
 */
struct Wisp {
	float x, y, z, alpha;
};

/*
 *  A flying carpet aloft: the middle of its underside (world units, like
 *  lights), half its width and depth, and how thick it is.  Its shadow is
 *  drawn from this, soft at the edges the higher it flies, and the trace
 *  passes by it and what rides on it.
 */
struct Carpet {
	float x, y, z;
	float half_x, half_y;
	float thick;
};

/*
 *  A dragon, with the fire within it showing: its mouth (world units, like
 *  lights), how far its fire is flaring (0-1: roused to attack, breathing
 *  fire), which way its snout points on the screen, whether it's asleep,
 *  its own seed (0-1: so no two breathe together) and how far through a
 *  breath it is (radians: the furnace behind its belly plates swells and
 *  ebbs with it).
 */
struct Dragon_fire {
	float x, y, z;
	float flare;
	float dx, dy;
	bool  asleep;
	float seed;
	float phase;
};

/*
 *  What the game tells the renderer about the current frame.
 */
struct Light_frame {
	bool  enabled     = false;    // Use the lighting renderer at all.
	bool  original    = false;    // Show the original lighting anyway.
	int   view        = 0;        // Debug view (see lighting.frag).
	int   palette     = 0;        // Live palette # (-1 = custom).
	float fade        = 1;        // Palette fade: 0 = black, 1 = normal.
	float hour        = 12;       // Game time of day, 0-24.
	float cloud_time  = 0;        // Seconds the clouds' drift is ahead (a sleep's time-lapse).
	// The sun: hours from sunrise to sunset (round 13:00) and how high it
	// gets at noon, in degrees (with the seasons: Climate::sun_for).
	float day_length  = 16;
	float sun_peak    = 62;
	// Fireflies and butterflies about, 0-1 (not in the cold or over snow).
	float insects     = 1;
	int   lit_windows = 0;    // Windows glowing in view * 1000 + all of them (for the dev script).

	float sunrise() const {
		return 13.0f - 0.5f * day_length;
	}

	float sunset() const {
		return 13.0f + 0.5f * day_length;
	}
	// The world position (pixels) of the game area's top left, so that
	// patterns (waves, fog, wet patches) stay put as the view scrolls.
	float world_x = 0;
	float world_y = 0;
	// A small world-aligned flow map around the view: RG signed current,
	// B river coverage, A speed / 12. One texel covers two game tiles.
	static constexpr int river_map_size = 96;
	std::vector<unsigned char> river_map;
	int river_tx = 0, river_ty = 0;
	int river_map_num = -1, river_game = -1;
	float ether   = 0;    // 0-1: how much of the starry void is in view.
	int   trees   = 0;    // How many trees there are round the view.
	float woods   = 0;    // 0-1: deep in a forest (many trees), eased.
	// Where the roofs (and solid things) are, a tile at a time, round the
	// view (so it's known even for those drawn off the screen).  Tile [0, 0]
	// is world tile roof_tx, roof_ty.
	static constexpr int roof_map_w = 192;
	static constexpr int roof_map_h = 160;
	// Bytes per tile: the lowest roof over the ground and over the Avatar's
	// floor (lifts), then the solid things standing there (lowest bottom,
	// highest top, lifts; for shadows cast from off the screen).  255: none.
	static constexpr int roof_map_bytes = 4;
	int                  off_view_solids = 1;    // (Dev switch "offview": 0 off, 2 all solid, 3 leaves solid.)
	std::vector<unsigned char> roof_map;
	// A tile at a time as the roof map: the lifts where what's solid is only
	// leaves (trees, bushes), so shadows cast from off the screen come
	// through their gaps, as on it.  (Else a tree just off the screen threw
	// a solid block of shadow that changed to dappled leaves as it came into
	// view: a dark band sliding along the edge as the view moved.)  The
	// shaders have it in the blue and alpha of the map under the roof map.
	std::vector<uint16> leaf_map;
	// Below the terrain plane, per tile: root cover, canopy cover and
	// the red and green of the leaf litter, weighted by root cover.
	using Woodland = std::array<unsigned char, 4>;
	std::vector<Woodland> woodland;
	// The lie of the land (terrain.h) at the corners of the roof map's
	// tiles (corner [0, 0] the north-west one of tile roof_tx, roof_ty), in
	// quarter world units; the shaders have it under the roof map
	// (frame.glsl: terrain_under).  Empty: all level.
	std::vector<unsigned char> terrain_map;
	std::vector<unsigned char> desert_map;    // Inland sand coverage at the same corners.
	bool                       terrain_raised = false;    // The land drawn raised too (terrain.h, stage 2).
	// Relief (terrain.h): 0 off, 1 subtle, 2 normal, 3 bold.
	int terrain_level = 2;
	// Footprints in the snow, in the world: how deep the snow's pressed at
	// each world pixel, wrapped (x and y modulo print_map_size), round the
	// view.  (Empty: none.)
	static constexpr int       print_map_size = 1024;
	std::vector<unsigned char> print_map;
	int                        roof_tx      = 0;
	int                        roof_ty      = 0;
	int                        avatar_lift  = 0;
	int                        avatar_floor = 0;    // Its lift, over the land (terrain.h).
	bool                       inside       = false;    // Roofs over the Avatar hidden.
	bool  dungeon     = false;
	float ceiling     = 1000;    // In a cave, the height (world units) of its ceiling.
	float overcast    = 0;    // 0-1.
	float overcast_held = -1;    // Set by hand (testing), 0-1, else -1.
	float fog         = 0;    // 0-1.
	bool  light_spell = false;
	float flash       = 0;    // Lightning, 0-1.
	float rain        = 0;    // 0-1 at the Avatar.
	// Rain on a world-aligned grid. The last row of metadata describes
	// the moving edge of rain started by an egg or a script.
	struct Rain_field {
		float grid[4][4] = {};
		float x = 0, y = 0, spacing = 0, peak = 0;
		float front_x = 0, front_y = 0, age = 0, amount = 0;
		float initial_wetness = 0;
		int   minute = -1;
	} showers;
	float snow        = 0;    // 0-1.
	float wetness     = 0;    // Surfaces: 0 = dry, 1 = soaked.
	float snow_cover  = 0;    // 0 = none, 1 = white over.
	bool  ground_held = false;    // Set by hand (testing): wetness and snow stay as they are.
	// Wetness and snow from the game's own weather effects (eggs, scripts,
	// the test window), building up and going in real seconds.
	float fx_wetness    = 0;
	float fx_snow_cover = 0;
	// The wind: 0 a breeze, 1 a gale (and with snow falling, a blizzard);
	// eased.  'gale_drift' is the gale summed over time (seconds of a full
	// gale), for what it blows along.  'gale_held': set by hand (testing),
	// 0-1, else -1.
	float gale       = 0;
	float gale_drift = 0;
	// How hard the weather tosses the trees (compose_scene): 0 a breeze,
	// about half in rain, 1 in a thunderstorm or a gale; eased.
	float tree_wind = 0;
	float gale_held  = -1;
	// Puddles frozen over, 0-1 (how full the hollows are; with
	// ground_held, as set by hand).
	float ice        = 0;
	float clouds      = 0;    // Drifting cloud shadows, 0-1.
	// Finishing effects.
	float bloom      = 1.6f;    // Glow halo strength.
	float tilt_shift = 2.5f;    // Blur at the top and bottom of the screen
								// (pixels at 768 high).
	float vignette   = 0.3f;    // Darkening towards the corners.
	// Settings (see LightingOptions_gump): 0 = off, 1 low, 2 normal, 3 high.
	int  bloom_level      = 2;
	int  tilt_shift_level = 2;
	int  vignette_level   = 2;
	// A look: a colour look-up table over the finished image (post.frag).
	// The name of a .cube file in <DATA>/luts (without the extension), or
	// a path to one; "" = none.  'lut_strength' is how much of it shows
	// (0-1).
	std::string lut;
	float       lut_strength = 1.0f;
	// The .cube files in <DATA>/luts, by name; and the file a name means
	// ("" for none).
	static std::vector<std::string> lut_names();
	static std::string              lut_path(const std::string& name);
	// A cathode-ray tube over the finished picture (crt.frag): 0 off, or
	// one of the tubes in Crt_tubes (lightrender.cc), by Crt_names; the
	// settings it gives, which the dev script can change one by one.
	struct Crt {
		int   mask       = 0;        // 0 none, 1 aperture grille, 2 slot mask, 3 shadow mask.
		float curvature  = 0;        // The glass's barrel (0 flat).
		float mask_str   = 0;        // How much the mask shows (0-1).
		float scanlines  = 0;        // How much the lines show (0-1).
		float beam_min   = 0.5f;     // The beam's width (rows) where dark...
		float beam_max   = 1.0f;     // ...and where bright.
		float halation   = 0;        // Light spreading in the glass.
		float brightness = 1;        // Making up for the mask and lines.
		float softness   = 0.4f;     // Along the line (source pixels).
		float triad      = 3;        // The mask's triad width (screen pixels at 768 high).
		float corners    = 0;        // Corners' rounding (of the height).
	};
	// Depth cues without 3D glasses (post.frag, depth_cues), part of the
	// hills: as strong as they are (terrain_level), unless the dev script
	// has set them ('depth_tuned'): how much the land is lightened and
	// shaded by standing above or sinking below what's round it, how much
	// land below the mean in view is hazed, the radius round (world units)
	// and the haze's height range (world units).
	bool  depth_tuned  = false;
	float depth_relief = 0;
	float depth_haze   = 0;
	float depth_radius = 10;
	float depth_range  = 24;
	// Motion parallax (post.frag, parallax_uv): how much higher land
	// spreads out from the middle of the view, a world unit of height (0
	// none).
	float parallax = 0;
	// Isometric camera (post.frag, iso_uv), after Ultima Online: the
	// finished picture is turned 45 degrees and squashed to half its
	// height, so the square tiles become 2:1 diamonds and what U7 draws
	// leaning up and to the left (walls, posts, trunks) stands straight up.
	// 'iso_zoom' 1 just fills the screen; less shows more of the world,
	// with dark corners where the game painted nothing.
	bool  iso      = false;
	float iso_zoom = 1;
	// Is the turn in the picture now?  (Only with the post pass.)
	bool  iso_active() const;
	// How much a game pixel along the ground's axes is stretched, for a
	// view w x h game pixels (as iso_uv).
	float iso_scale(float w, float h) const;
	// A point of a w x h view, game pixels from its top left: where the
	// game drew what the screen shows there (to_world), and the reverse.
	void  iso_to_world(float w, float h, float& x, float& y) const;
	void  iso_to_screen(float w, float h, float& x, float& y) const;
	// The strength for a level of the hills (0 off, 1 subtle, 2 normal, 3
	// bold).
	static float depth_relief_for(int level);
	static float depth_haze_for(int level);
	// (Dev: screen passes left out, for timing: 1 water, 2 air, 4 post.)
	int                             skip_passes = 0;
	int                             crt_kind = 0;
	Crt                             crt;
	static const char* const        crt_names[];    // "off", then the tubes.
	static int                      crt_count();
	void                            set_crt(int kind);
	// 3D for red/cyan glasses: 0 off, 1 low, 2 normal, 3 strong; 'stereo'
	// is the parallax, in game pixels per world unit of height.
	int   stereo_level = 0;
	float stereo       = 0;
	void  set_stereo(int level);
	// Ambient occlusion over a few tiles (ao.frag): 0 off, 1 low, 2 normal,
	// 3 strong; 'ao' is how dark the enclosed places get (set_ao: 1.2 = normal).
	int   ao_level = 2;
	float ao       = 1.2f;
	void  set_ao(int level);
	bool hd_water         = true;    // Draw water the new way.
	// The sea near the shore simulated (sea.glsl): waves breaking, running
	// up the sand, foam carried on the flow.  Off: the analytic surf.
	// 'sea_debug' shows the simulation (water.frag: 1 surface, 2 flow,
	// 3 foam, 4 bed); 'sea_swell' sets the swell's height by hand (< 0:
	// the weather's).
	bool  sea_sim   = true;
	int   sea_debug = 0;
	float sea_swell = -1;
	bool  sea_reset = false;    // Start the simulation afresh (dev script).
	// Ships' wakes (wake.frag): their height (0: none), the length of the
	// waves straight behind a ship sailing at 'wake_speed' (texels), and
	// that speed (texels per second); set by hand with the dev script.
	float wake_amp    = 1.4f;
	float wake_lambda = 150;
	float wake_speed  = 140;
	float wake_alpha  = 0.7;    // The waves' dispersion: 0.5 deep water (a narrow fan), nearer 1 shallow (wide).
	// Write the simulation to this file after the next step (dev script):
	// "SEA1", then for the sea, its foam, the shore distances (shore.frag),
	// the open sea's waves (ocean.frag) and the ships' wakes (wake.frag)
	// each its width and height (int32) and its texels (RGBA, half floats).
	std::string sea_dump;
	bool hd_weather       = true;    // Draw rain, snow and fog the new way.
	bool seasons          = true;    // Britannia's own weather and seasons (climate.h).
	// Clouds' shadows drifting over the land: 0 as the weather has them (a
	// few on a fair day, many when it's cloudy), 1 none, 2 a few, 3 many.
	int cloud_mode = 0;
	// Groups of effects that can be switched off (see LightingOptions_gump).
	enum Effect {
		Fx_grass,        // Blades of grass.
		Fx_wind,         // Wind in the trees and grass, falling leaves.
		Fx_mist,         // Forest mist, swamp haze, cave mist.
		Fx_wildlife,     // Fireflies, butterflies, birds, wisps; bats in caves.
		Fx_smoke,        // Smoke, sparks and embers, heat shimmer.
		Fx_footsteps,    // Dust, wading, splashes.
		Fx_wet,          // Puddles, drips, reflections in floors; caves' pools, wet rock.
		Fx_indoor,       // Daylight through windows and doors.
		Fx_rim,          // Rim light on people.
		Fx_detail,       // Towns: worn, mossy streets and roofs; crystals in caves' rock; gold's sheen and glints.
		Fx_moons,        // Trammel and Felucca by night (off: one still moon).
		Fx_count
	};
	bool effect_on[Fx_count] = {true, true, true, true, true, true, true, true, true, true, true};
	// Trees the lighting draws by itself, so they can sway in the wind
	// (treelayer.h): each is painted once onto a sheet, whole, and drawn
	// from there every frame as a mesh the wind bends.
	struct Tree_sprite {
		int   x, y, w, h;        // Where it's drawn (window pixels: its top left), how big.
		int   ax, ay;            // Its place on the sheet.
		float foot_x, foot_y;    // Its foot, from its top left.
		float z;                 // How high it stands (world units).
		float height;            // How tall it is (world units).
		float top;               // Rows of its art above where it bends from (a tree's own, for what rides in it too).
		float low   = 0;         // Rows below its foot it bends from: leaves down to the ground there.
		float skirt = 0;         // Such leaves (1) or a bare trunk (0): how it bends.
		float limber;            // How much of the sway it takes, 0-1 (a bare, dead tree: hardly any).
		int   bit;               // Its bit in the plane of what's in front of which tree.
	};
	struct Tree_sheet {
		static constexpr int width  = 1024;
		static constexpr int height = 2048;
		// How far (pixels) a tree may be bent aside from where it stands
		// (Tree_layer::reach: what's in front of it is known that far).
		static constexpr int reach = 10;
		// Clear columns kept to each side of a tree on the sheet (and one
		// row above and below): the meshes read that far beside it.
		static constexpr int side = 4;
		// (Testing: the meshes as they're next drawn are written here.)
		mutable std::string dump_mesh;
		std::vector<Tree_sprite>        sprites;    // Back to front.
		mutable std::vector<std::array<int, 4>> fresh;    // Parts of the sheet painted since they were last taken (x, y, w, h).
		mutable std::vector<float>      bent;       // How far aside each one's crown was when last drawn (pixels).
		const unsigned char*            index   = nullptr;    // The sheet: pixels,
		const uint32*                   surface = nullptr;    // surface plane (alpha 255: no tree there),
		const uint32*                   normal  = nullptr;    // normal plane.
		float                           sway    = 1.0f;       // How far they sway, times (dev).
		bool                            held    = false;      // Held bent by 'hold', not swaying (dev).
		float                           hold    = 0.0f;       // (How far aside, texels.)
		float                           clock   = -1.0f;      // The shaders' clock held here, seconds (dev; < 0: runs).
	};
	Tree_sheet tree_sheet;
	// Quality: 0 low, 1 medium, 2 high (all on), 3 custom.
	int quality = 2;
	// The effects a quality level has on.
	static void quality_effects(int level, bool out[Fx_count]);
	// Which quality level the effects that are on make (3 if none).
	int        quality_of_effects() const;
	static int quality_of(const bool fx[Fx_count]);
	bool on(Effect e) const {
		return effect_on[e];
	}
	static const char* const effect_keys[Fx_count];    // In the config.

	// The sun: direction towards it (world axes, +X east, +Y south, +Z up),
	// how high it is (degrees), and how much daylight (0-1, 0 = night).
	float sun_direction(float dir[3], float& elevation) const;

	// The moons, Trammel (0) and Felucca (1): how far through their cycles,
	// 0-1 (0 new, 0.5 full; Climate::moons_for), and the day of their month
	// held by hand (testing, 1-28), else -1.
	float moon_phase[2]  = {0.5f, 0.25f};
	int   lunar_day_held = -1;
	// A moon: direction towards it, how high it is (degrees), and how much
	// of its face is lit (0-1).  Its place follows from its phase: full,
	// it's up all night; a crescent is near the sun, seen at dusk or dawn.
	float moon_direction(int moon, float dir[3], float& elevation) const;
	// The light a moon sheds on the land (linear, before the clouds).
	void moon_light(int moon, float rgb[3]) const;
	// The lights from the sky that cast shadows: the sun's by day and
	// Trammel's by night (sun_dir/sun_color, occlusion.frag), and Felucca's
	// (moon2_dir/moon2_color, ao.frag).  Direction and colour (linear,
	// before the clouds).
	struct Key_lights {
		float dir[3]    = {0, 0, 1};
		float rgb[3]    = {0, 0, 0};
		float dir2[3]   = {0, 0, 1};
		float rgb2[3]   = {0, 0, 0};
		float daylight  = 0;        // As sun_direction.
		float elevation = 0;        // Of the sun (degrees).
		bool  sun       = false;    // The first is the sun's.
		float night     = 0;        // How far the moons are out, 0-1 (as the sun goes).
		float moonlight = 0;        // How bright the moons are together (luminance, when out).
	};

	Key_lights key_lights() const;

	void set_levels(int bloom_lvl, int tilt_lvl, int vignette_lvl);
	void load_settings(Configuration* config);
	void save_settings(Configuration* config) const;

	std::vector<Point_light> lights;    // Nearest first.
	std::vector<Fountain>    fountains;
	std::vector<Magic_motes> motes;
	std::vector<Leaf_fall>    leaves;
	std::vector<Smoke_source> smokes;
	std::vector<Breath>       breaths;
	std::vector<Wisp>         wisps;
	std::vector<Walker>       walkers;
	std::vector<Wake_point>   wakes;    // Along ships' paths, newest first (wake.frag).
	std::vector<Footprint>    footprints;
	std::vector<Impact>       impacts;
	std::vector<Drip>         drips;
	std::vector<Opening>      openings;
	std::vector<Sun_window>   sun_windows;
	std::vector<Carpet>       carpets;
	std::vector<Dragon_fire>  dragons;
	int                       gold = 0;    // Gold lying about in view (coins, nuggets, bars).

	// Should the original palette lighting be shown instead?
	bool classic() const;

	static Light_frame& get();
};

/*
 *  Draws the game's 8-bit image lit in true colour, using the SDL GPU
 *  renderer with custom fragment shaders (shaders/):
 *    occlusion.frag  sun, light and contact shadows at game resolution;
 *    ao.frag         ambient occlusion over a few tiles, at game resolution;
 *    blur.frag       softens them;
 *    glow.frag       light given off by flames and magic, at half size;
 *    bloom.frag      spreads it into a halo;
 *    lighting.frag   lights each screen pixel;
 *    mask.frag       finds which pixels are water;
 *    shore.frag      finds the distance to the shoreline;
 *    sea_flow.frag   and
 *    sea_level.frag  step the sea near the shore (sea.glsl) on from the
 *                    last frame;
 *    ocean.frag      the open sea's waves;
 *    sea_foam.frag   carries its foam on the flow;
 *    water.frag      turns water pixels into water;
 *    air.frag        adds fog, rain, snow and effects over it all;
 *    post.frag       adds the halo, tilt-shift, tone, grading, vignette
 *                    and the look (a colour look-up table, colorlut.h).
 */
class Light_renderer {
public:
	// Returns null if 'renderer' isn't SDL's GPU renderer or setup fails.
	static std::unique_ptr<Light_renderer> create(SDL_Renderer* renderer);
	~Light_renderer();

	Light_renderer(const Light_renderer&)            = delete;
	Light_renderer& operator=(const Light_renderer&) = delete;

	// Upload this frame and render its shadows.  Changes the render target,
	// so call it before starting to draw the window's frame.  'surface' is
	// the 8-bit image and the planes have its layout (see gbuffer.h);
	// 'albedo' is the day palette and 'live' the palette shown now (256 RGB
	// triples each).  (origin_x, origin_y) is the surface pixel where screen
	// (0, 0) is.
	// (origin_x, origin_y) is the surface pixel where screen (0, 0) is, and
	// 'view' the part of the surface that draw() will show.
	// 'ceiling_plane' is the surface plane of hidden roofs; 'effects' the
	// effects layer and 'glass' the glass layer (255 = none), laid out like
	// the surface; and so is 'tree_front', which trees each pixel is in
	// front of (null: no trees are drawn apart, frame.tree_sheet).
	bool prepare(
			const SDL_Surface* surface, const uint32* surface_plane, const uint32* normal_plane,
			const uint32* ceiling_plane, const unsigned char* effects, const unsigned char* glass, const uint32* tree_front,
			const unsigned char* albedo, const unsigned char* live, const Light_frame& frame, int origin_x, int origin_y,
			const SDL_FRect& view);

	// Draw the prepared frame's view to 'dst' on the window (null = all of
	// it).  The window must be the render target.
	bool draw(const SDL_FRect* dst);
	// Where the game's picture is in the window (0-1; the rest is the
	// borders): the CRT's glass is fitted to it (crt.frag).
	void set_game_area(float x, float y, float w, float h) {
		game_area[0] = x;
		game_area[1] = y;
		game_area[2] = w;
		game_area[3] = h;
	}

private:
	explicit Light_renderer(SDL_Renderer* renderer, SDL_GPUDevice* device) : renderer(renderer), device(device) {}

	struct Pass {
		SDL_Texture*        target = nullptr;    // Game-resolution result.
		SDL_GPURenderState* state  = nullptr;
	};

	bool init();
	bool resize(int w, int h);
	bool resize_output(int w, int h);
	// Make the look's texture from Light_frame::lut (colorlut.h), or with
	// no name one that changes nothing; and the post pass's state again.
	bool                load_lut(const std::string& name);
	SDL_GPURenderState* make_post_state();
	void free_textures();
	void run_pass(Pass& pass);
	// The trees' sheet and what's in front of them, to the GPU; then the
	// scene made of the picture and the trees, swaying (tree.frag).
	bool upload_trees(const SDL_Surface* surface, const uint32* tree_front, const Light_frame& frame);
	void compose_scene(const Light_frame& frame, int origin_x, int origin_y, float time, float gale, float gale_drift);
	void step_sea(const Light_frame& frame, int origin_x, int origin_y);
	// Give a render state this frame's uniforms (all four blocks).
	void set_uniforms(SDL_GPURenderState* state);
	bool upload(
			const SDL_Surface* surface, const uint32* surface_plane, const uint32* normal_plane,
			const uint32* ceiling_plane, const unsigned char* effects, const unsigned char* glass,
			const unsigned char* albedo, const unsigned char* live, const unsigned char* roofs,
			const unsigned char* heights, const unsigned char* desert, bool raised, const uint16* leaves, const Light_frame::Woodland* woodland,
			const unsigned char* prints,
			const unsigned char* rivers);

	SDL_Renderer*          renderer;
	SDL_GPUDevice*         device;
	SDL_GPUShader*         occlusion_shader = nullptr;
	SDL_GPUShader*         ao_shader        = nullptr;
	SDL_GPUShader*         blur_shader      = nullptr;
	SDL_GPUShader*         lighting_shader  = nullptr;
	SDL_GPUShader*         depth_shader     = nullptr;
	SDL_GPUShader*         glow_shader      = nullptr;
	SDL_GPUShader*         bloom_shader     = nullptr;
	SDL_GPUShader*         post_shader      = nullptr;
	SDL_GPUShader*         crt_shader       = nullptr;
	SDL_GPUShader*         water_shader     = nullptr;
	SDL_GPUShader*         shore_shader     = nullptr;
	SDL_GPUShader*         mask_shader      = nullptr;
	SDL_GPUShader*         tree_shader      = nullptr;
	SDL_GPUShader*         air_shader       = nullptr;
	SDL_GPUShader*         sea_flow_shader  = nullptr;
	SDL_GPUShader*         sea_level_shader = nullptr;
	SDL_GPUShader*         sea_foam_shader  = nullptr;
	SDL_GPUShader*         ocean_shader     = nullptr;
	SDL_GPUShader*         wake_shader      = nullptr;
	SDL_GPUSampler*        sampler          = nullptr;    // Nearest.
	SDL_GPUSampler*        linear_sampler   = nullptr;
	SDL_GPUTexture*        index_tex        = nullptr;
	SDL_GPUTexture*        surface_tex      = nullptr;
	SDL_GPUTexture*        normal_tex       = nullptr;
	SDL_GPUTexture*        palette_tex      = nullptr;
	SDL_GPUTexture*        effects_tex      = nullptr;
	SDL_GPUTexture*        ceiling_tex      = nullptr;
	SDL_GPUTexture*        glass_tex        = nullptr;
	SDL_GPUTexture*        roof_tex         = nullptr;
	SDL_GPUTexture*        print_tex        = nullptr;
	SDL_GPUTexture*        river_tex        = nullptr;
	// The trees' sheet (pixels, surface, normals) and what's in front of
	// which tree (treelayer.h).  The sheet's kept: only what's new on it
	// is sent (all of it after it was made anew: sheet_stale).
	SDL_GPUTexture*        sheet_tex[3]     = {};
	SDL_GPUTexture*        front_tex        = nullptr;
	SDL_GPUTransferBuffer* tree_transfer    = nullptr;
	size_t                 tree_transfer_size = 0;
	bool                   sheet_stale      = true;
	bool                   trees_drawn      = false;    // (The sheet and the front plane are there for this frame.)
	// The scene the shaders read: the picture's planes with the trees
	// drawn in (tree.frag): pixels, surface, normals.
	SDL_Texture*           scene[3]         = {};
	SDL_Texture*           scene_raw        = nullptr;    // The pixels' plane before what laps over is put in,
	SDL_Texture*           scene_over       = nullptr;    // and where the trees lap over the texels beside their own.
	SDL_GPURenderState*    halo_state       = nullptr;
	SDL_GPURenderState*    over_state       = nullptr;
	SDL_GPURenderState*    tree_state[3]    = {};
	std::vector<SDL_Vertex> tree_verts;
	std::vector<int>        tree_indices;
	// The look's table (post.frag): a 3D texture, kept across resizes.
	SDL_GPUTexture*        lut_tex          = nullptr;
	int                    lut_size         = 0;
	bool                   lut_nearest      = false;    // Sampled nearest-neighbour (Color_lut::nearest).
	std::string            lut_loaded;                 // The Light_frame::lut it was made from.
	bool                   lut_ok           = false;    // A table was read (else it changes nothing).
	// Each light's seed (its flicker and the glints it strikes run on it),
	// kept from frame to frame: the lights come nearest the Avatar first,
	// so their places in the list change as the Avatar walks.
	struct Light_seed {
		float x, y, z;    // Where it was last frame, in the world.
		int   seed;
	};
	std::vector<Light_seed> light_seeds;
	int                     next_light_seed = 1;
	SDL_GPUTransferBuffer* transfer         = nullptr;
	SDL_Texture*           placeholder      = nullptr;    // Drawn to run a shader.
	// Shadow passes (occlusion.frag): the first does the sun, the contact
	// shadows and lights 0-1, each after it four more lights; so lighting.frag's
	// MAX_SHADOW_LIGHTS is 2 + 4 * (shadow_passes - 1).
	static constexpr int   shadow_passes = 4;
	Pass                   occlusion[shadow_passes];
	Pass                   blur[shadow_passes];    // Each softened.
	Pass                   ao;          // Ambient occlusion over a few tiles...
	Pass                   ao_blur;     // ...softened.
	Pass                   depth;       // Height and relief at game resolution.
	Pass                   glow;        // Half size.
	Pass                   mask;        // Which pixels are water.
	Pass                   shore;       // Distance to the shoreline.
	Pass                   bloom[4];    // Across and down at 1/2 size, then at 1/4.
	// The sea (sea.glsl), ping-ponged: sea_flow reads sea_level's target
	// and writes its own, which sea_level reads, writing the step's result
	// back to its target; sea_foam reads sea_copy's (the last frame's foam)
	// and sea_copy copies it back.  So sea_level.target and sea_copy.target
	// hold the sea as it is now.
	Pass                   ocean;    // The open sea's waves (ocean.frag).
	Pass                   wake;     // Ships' wakes (wake.frag).
	bool                   wake_clear = false;    // Its texture holds nothing (no need to draw it again).
	Pass                   sea_flow;
	Pass                   sea_level;
	Pass                   sea_foam;
	Pass                   sea_copy;
	bool                   sea_ready = false;    // Holds a step (else start afresh).
	float                  sea_time  = 0;        // When it was taken.
	float                  sea_x     = 0;        // Where the grid's [0, 0] was in the world.
	float                  sea_y     = 0;
	SDL_GPURenderState*    lighting_state = nullptr;
	SDL_Texture*           lit            = nullptr;    // Lit image at screen size.
	SDL_Texture*           wet            = nullptr;    // ...with water added.
	SDL_GPURenderState*    water_state    = nullptr;
	SDL_GPURenderState*    air_state      = nullptr;
	SDL_GPURenderState*    post_state     = nullptr;
	SDL_Texture*           crt_src        = nullptr;    // The finished picture, for the CRT (crt.frag).
	SDL_GPURenderState*    crt_state      = nullptr;
	float                  game_area[4]   = {0, 0, 1, 1};
	std::vector<uint8>     uniforms;    // Frame_uniforms (lightrender.cc).
	bool                   finish       = false;    // Use the post pass this frame.
	float                  view_src[4]  = {};    // x, y, w, h.
	int                    width        = 0;
	int                    height       = 0;
	int                    out_width    = 0;
	int                    out_height   = 0;
	uint32                 start_ticks = 0;
};

#endif
