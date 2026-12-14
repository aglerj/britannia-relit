/*
 *  screenframe.h - Framed full screen: the picture in the middle of a backdrop.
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

#ifndef SCREENFRAME_H
#define SCREENFRAME_H

/*
 *  Framed full screen: the window covers the screen, but the game's picture
 *  keeps the size it has in a window and sits in the middle of a dark
 *  backdrop: "Ultima VII" and "Britannia Relit" above it, the game's name
 *  below.
 *
 *  The picture is drawn into a texture of its own; present() lays the
 *  backdrop and that texture onto the window.  The window's view keeps a
 *  viewport over the picture, so SDL turns mouse positions into the
 *  picture's coordinates as it does in a window.
 */

#include <string>

struct SDL_FRect;
struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Window;

class Screen_frame {
public:
	static Screen_frame& get();
	// Is the frame asked for (config/video/fullscreen_frame)?
	static bool wanted();
	// The game being played, for the title below the picture: "blackgate",
	// "serpentisle", or "" for none.
	static void set_game(const std::string& name);

	// The window's gone full screen: lay a w x h picture out in its middle.
	bool layout(SDL_Renderer* renderer, SDL_Window* window, int w, int h);
	// Back to a plain window or plain full screen.
	void off(SDL_Renderer* renderer, SDL_Window* window);
	// Let go of the textures (their renderer's about to go).
	void release();

	bool active() const {
		return picture != nullptr;
	}

	// Where the picture's drawn while the frame's on, else null (the window).
	SDL_Texture* target() const {
		return picture;
	}

	// Backdrop and picture onto the window; it's ready to be shown after.
	void present(SDL_Renderer* renderer);
	// The picture's place on the screen in output pixels; false if off.
	bool picture_rect(SDL_FRect& rect) const;

private:
	SDL_Window*  window   = nullptr;
	SDL_Texture* picture  = nullptr;    // The game's picture, w x h.
	SDL_Texture* backdrop = nullptr;    // What lies round it, in output pixels.
	SDL_Texture* title    = nullptr;    // "Ultima VII", above.
	SDL_Texture* byline   = nullptr;    // "Britannia Relit", small under it.
	SDL_Texture* subtitle = nullptr;    // The game's name, below.
	std::string  subtitle_of;           // The game 'subtitle' was made for.
	int          w = 0, h = 0;          // The picture's size.
	int          out_w = 0, out_h = 0;  // The screen in output pixels.
	int          log_w = 0, log_h = 0;  // The screen in the picture's units.
	int          pic_x = 0, pic_y = 0;  // The picture's corner in those.

	bool place(SDL_Renderer* renderer);
	void make_backdrop(SDL_Renderer* renderer);
	void draw_titles(SDL_Renderer* renderer);
};

#endif
