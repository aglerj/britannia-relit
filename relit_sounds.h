/*
 *  relit_sounds.h - Britannia Relit's own sounds.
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
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 */

#ifndef RELIT_SOUNDS_H
#define RELIT_SOUNDS_H

#include <string>

class Actor;

/*
 *  Sounds of our own: thunder, footsteps,
 *  the sleep time-lapse, the flying carpet, tactical combat's pause and slow
 *  motion, a ship under way.  Each is a few takes, <DATA>/relit_sounds/
 *  <name>_<n>.ogg (n from 0), one picked at random each time (never the
 *  same twice running).  At the sound effects' volume; config
 *  config/audio/effects/relit_sounds (yes) and .../footsteps (no).
 */
namespace Relit_sounds {
	// Is there a take of 'name'?
	bool have(const std::string& name);

	// Play a take of 'name', volume 0-255. False if no sound started.
	bool play(const std::string& name, int volume = 255);

	// Keep 'name' playing round and round at 'volume' (0-255), starting it
	// if it isn't; volume 0 stops it.
	void loop(const std::string& name, int volume);
	void stop_loop(const std::string& name);

	// 'act' has just stepped onto a new tile: a footstep every other tile,
	// for the Avatar and the party, by what the ground is.
	void footstep(const Actor* act);

	// Once a frame: a ship or the flying carpet under way loops its sound
	// ("ship", "carpet"), and stops it a moment after it stops.
	void update();

	// The sound a footstep there makes ("step_grass", ...; "" none).
	std::string footstep_name(const Actor* act);
}    // namespace Relit_sounds

#endif
