/*
 *  screenframe.cc - Framed full screen: the picture in the middle of a backdrop.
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

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "screenframe.h"

#include "Configuration.h"
#include "utils.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {
	std::string game_name;    // The game played, for the title below.

	// How much of the screen the picture may take before it's made smaller.
	constexpr float max_width  = 0.94f;
	constexpr float max_height = 0.86f;

	// The backdrop's colours: next to the picture, and at the screen's edge.
	constexpr float near_colour[3] = {30.0f, 38.0f, 62.0f};
	constexpr float far_colour[3]  = {5.0f, 7.0f, 13.0f};
	constexpr float rim_colour[3]  = {74.0f, 88.0f, 124.0f};

	// The title above: how faint it is at its faintest and its clearest, how
	// much nearer it comes, and how long one breath takes.
	constexpr float title_alpha_low  = 0.04f;
	constexpr float title_alpha_high = 0.115f;
	constexpr float title_swell      = 0.035f;
	constexpr float title_seconds    = 26.0f;
	// "Britannia Relit" under it, in the torch's colour: as faint, as slow.
	constexpr float byline_alpha_low  = 0.085f;
	constexpr float byline_alpha_high = 0.17f;
	constexpr float byline_height     = 0.21f;    // Of the title's.
	constexpr float subtitle_alpha   = 0.2f;

	// A number in 0..1 from a pixel's place, the same every time.
	inline float noise(uint32_t x, uint32_t y, uint32_t salt) {
		uint32_t n = x * 0x9e3779b1u ^ (y + salt) * 0x85ebca6bu;
		n ^= n >> 15;
		n *= 0x2c1b3c6du;
		n ^= n >> 12;
		n *= 0x297a2d39u;
		n ^= n >> 15;
		return float(n & 0xffffu) / 65535.0f;
	}

	SDL_Texture* load_title(SDL_Renderer* renderer, const std::string& name) {
		const std::string path = get_data_file_path("frame/" + name + ".png");
		SDL_Surface*      surf = SDL_LoadPNG(path.c_str());
		if (!surf) {
			std::cerr << "Framed full screen: no title " << path << ": " << SDL_GetError() << std::endl;
			SDL_ClearError();
			return nullptr;
		}
		SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
		SDL_DestroySurface(surf);
		if (tex) {
			SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
			SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
		}
		return tex;
	}

	// The system's pointer shows while the mouse is on the backdrop, where the
	// game doesn't draw its own.
	bool pointer_out   = false;
	bool pointer_shown = false;    // Was it showing before it left the picture?

	void pointer_on_backdrop(bool out) {
		if (out == pointer_out) {
			return;
		}
		pointer_out = out;
		if (out) {
			pointer_shown = SDL_CursorVisible();
			SDL_ShowCursor();
		} else if (!pointer_shown) {
			SDL_HideCursor();
		}
	}
}    // namespace

Screen_frame& Screen_frame::get() {
	static Screen_frame frame;
	return frame;
}

bool Screen_frame::wanted() {
	std::string value;
	config->value("config/video/fullscreen_frame", value, "no");
	return value == "yes";
}

void Screen_frame::set_game(const std::string& name) {
	game_name = name;
}

bool Screen_frame::layout(SDL_Renderer* renderer, SDL_Window* win, int width, int height) {
	release();
	if (!renderer || !win || width <= 0 || height <= 0) {
		return false;
	}
	window = win;
	w      = width;
	h      = height;
	SDL_SyncWindow(window);    // (It may still be on its way to full screen.)
	picture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
	if (!picture) {
		std::cerr << "Framed full screen: " << SDL_GetError() << std::endl;
		SDL_ClearError();
		return false;
	}
	SDL_SetTextureBlendMode(picture, SDL_BLENDMODE_NONE);
	title  = load_title(renderer, "ultima7");
	byline = load_title(renderer, "relit");
	SDL_SetRenderTarget(renderer, nullptr);
	if (!place(renderer)) {
		release();
		return false;
	}
	return true;
}

/*
 *  Find the picture's place on the screen as it is now, and paint the
 *  backdrop round it.  (The window's the render target.)
 */

bool Screen_frame::place(SDL_Renderer* renderer) {
	int sw = 0;
	int sh = 0;
	SDL_GetWindowSize(window, &sw, &sh);
	SDL_GetRenderOutputSize(renderer, &out_w, &out_h);
	if (sw <= 0 || sh <= 0 || out_w <= 0 || out_h <= 0) {
		return false;
	}
	// The picture at its own size, or smaller if the screen hasn't the room.
	const float fit = std::min({1.0f, max_width * float(sw) / float(w), max_height * float(sh) / float(h)});
	log_w           = int(std::lround(float(sw) / fit));
	log_h           = int(std::lround(float(sh) / fit));
	pic_x           = (log_w - w) / 2;
	pic_y           = (log_h - h) / 2;
	SDL_SetRenderLogicalPresentation(renderer, log_w, log_h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
	const SDL_Rect view = {pic_x, pic_y, w, h};
	SDL_SetRenderViewport(renderer, &view);
	// Sharp when each of its pixels covers whole pixels of the screen.
	const float each = float(out_w) / float(log_w);
	SDL_SetTextureScaleMode(picture, std::fabs(each - std::round(each)) < 0.01f ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
	make_backdrop(renderer);
	return backdrop != nullptr;
}

/*
 *  The backdrop: dark blue, lightest next to the picture and darker to the
 *  screen's edges; close round the picture a soft shadow and a thin rim.
 *  Painted once for the screen's size, with a little noise so the dark
 *  gradient shows no bands.
 */

void Screen_frame::make_backdrop(SDL_Renderer* renderer) {
	if (backdrop) {
		SDL_DestroyTexture(backdrop);
		backdrop = nullptr;
	}
	const float px   = float(out_w) / float(log_w);    // Screen pixels to one of the picture's.
	const float unit = std::max(float(out_h) / 1600.0f, 0.4f);
	const float cx   = (float(pic_x) + float(w) * 0.5f) * px;
	const float cy   = (float(pic_y) + float(h) * 0.5f) * px;
	const float hx   = float(w) * 0.5f * px;
	const float hy   = float(h) * 0.5f * px;
	const float glow_reach   = 380.0f * unit;    // How far the light round the picture carries.
	const float shadow_reach = 30.0f * unit;     // The dark band close round it.
	const float shadow_drop  = 7.0f * unit;      // (It falls a little below.)
	const float rim_width    = std::max(1.5f * unit, 1.0f);

	std::vector<Uint32> pixels(size_t(out_w) * out_h);
	for (int y = 0; y < out_h; y++) {
		const float fy     = float(y) + 0.5f;
		const float dy     = std::max(std::fabs(fy - cy) - hy, 0.0f);
		const float dys    = std::max(std::fabs(fy - cy - shadow_drop) - hy, 0.0f);
		const float ny     = (fy - cy) / (float(out_h) * 0.5f);
		Uint32*     row    = pixels.data() + size_t(y) * out_w;
		for (int x = 0; x < out_w; x++) {
			const float fx = float(x) + 0.5f;
			const float dx = std::max(std::fabs(fx - cx) - hx, 0.0f);
			const float d  = std::sqrt(dx * dx + dy * dy);       // From the picture's edge.
			const float ds = std::sqrt(dx * dx + dys * dys);     // From its shadow's.
			const float nx = (fx - cx) / (float(out_w) * 0.5f);
			// Light: strong near the picture, and a wide, weak pool over the
			// middle of the screen.
			const float near = std::exp(-d / glow_reach);
			const float pool = std::max(1.0f - 0.6f * (nx * nx + ny * ny), 0.0f);
			float       lit  = 0.72f * near + 0.28f * pool * pool;
			lit *= 1.0f - 0.8f * std::exp(-ds / shadow_reach);
			const float rim = d < rim_width ? 0.55f : 0.55f * std::exp(-(d - rim_width) / (2.0f * unit)) * 0.35f;
			// Two noises make a triangular one: no bands, no visible grain.
			const float dither = noise(x, y, 0) + noise(x, y, 7919) - 1.0f;
			Uint32      argb   = 0xff000000u;
			for (int c = 0; c < 3; c++) {
				float v = far_colour[c] + (near_colour[c] - far_colour[c]) * lit;
				v += (rim_colour[c] - v) * rim * (d > 0 ? 1.0f : 0.0f);
				const int q = std::clamp(int(std::floor(v + 0.5f + dither)), 0, 255);
				argb |= Uint32(q) << (16 - 8 * c);
			}
			row[x] = argb;
		}
	}
	backdrop = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, out_w, out_h);
	if (!backdrop) {
		std::cerr << "Framed full screen: " << SDL_GetError() << std::endl;
		SDL_ClearError();
		return;
	}
	SDL_UpdateTexture(backdrop, nullptr, pixels.data(), out_w * int(sizeof(Uint32)));
	SDL_SetTextureBlendMode(backdrop, SDL_BLENDMODE_NONE);
	SDL_SetTextureScaleMode(backdrop, SDL_SCALEMODE_NEAREST);
}

/*
 *  "Ultima VII" above the picture, hardly there, slowly coming nearer and
 *  going back, with "Britannia Relit" small under it; the game's name below
 *  the picture.
 */

void Screen_frame::draw_titles(SDL_Renderer* renderer) {
	if (subtitle_of != game_name) {
		if (subtitle) {
			SDL_DestroyTexture(subtitle);
			subtitle = nullptr;
		}
		subtitle_of = game_name;
		if (!game_name.empty()) {
			subtitle = load_title(renderer, game_name);
		}
	}
	const float above = float(pic_y);
	const float below = float(log_h - pic_y - h);
	const float room  = float(log_h) * 0.03f;    // Less than this and there's no place for a title.
	if (title && above > room) {
		const float breath = 0.5f - 0.5f * std::cos(float(SDL_GetTicks() % Uint64(title_seconds * 1000.0f)) / (title_seconds * 1000.0f) * 6.2831853f);
		float       th     = std::min(above * 0.42f, float(log_h) * 0.13f) * (1.0f + title_swell * breath);
		float       tw     = th * float(title->w) / float(title->h);
		if (tw > float(log_w) * 0.8f) {
			th *= float(log_w) * 0.8f / tw;
			tw = float(log_w) * 0.8f;
		}
		// The two lines as one block, a little above the middle of the room.
		const float bh  = byline ? th * byline_height : 0.0f;
		const float bw  = byline ? bh * float(byline->w) / float(byline->h) : 0.0f;
		const float top = above * 0.48f - (th + bh) * 0.5f;
		const SDL_FRect dst = {(float(log_w) - tw) * 0.5f, top, tw, th};
		SDL_SetTextureColorMod(title, 168, 186, 228);
		SDL_SetTextureAlphaModFloat(title, title_alpha_low + (title_alpha_high - title_alpha_low) * breath);
		SDL_RenderTexture(renderer, title, nullptr, &dst);
		if (byline) {
			const SDL_FRect under = {(float(log_w) - bw) * 0.5f, top + th, bw, bh};
			SDL_SetTextureColorMod(byline, 233, 164, 73);
			SDL_SetTextureAlphaModFloat(byline, byline_alpha_low + (byline_alpha_high - byline_alpha_low) * breath);
			SDL_RenderTexture(renderer, byline, nullptr, &under);
		}
	}
	if (subtitle && below > room) {
		float th = std::min(below * 0.2f, float(log_h) * 0.06f);
		float tw = th * float(subtitle->w) / float(subtitle->h);
		if (tw > float(log_w) * 0.8f) {
			th *= float(log_w) * 0.8f / tw;
			tw = float(log_w) * 0.8f;
		}
		const SDL_FRect dst = {(float(log_w) - tw) * 0.5f, float(pic_y + h) + below * 0.5f - th * 0.5f, tw, th};
		SDL_SetTextureColorMod(subtitle, 196, 204, 226);
		SDL_SetTextureAlphaModFloat(subtitle, subtitle_alpha);
		SDL_RenderTexture(renderer, subtitle, nullptr, &dst);
	}
}

void Screen_frame::present(SDL_Renderer* renderer) {
	if (!picture) {
		return;
	}
	SDL_SetRenderTarget(renderer, nullptr);
	int ow = 0;
	int oh = 0;
	SDL_GetRenderOutputSize(renderer, &ow, &oh);
	if ((ow != out_w || oh != out_h) && !place(renderer)) {
		return;
	}
	SDL_SetRenderViewport(renderer, nullptr);
	const SDL_FRect all = {0, 0, float(log_w), float(log_h)};
	SDL_RenderTexture(renderer, backdrop, nullptr, &all);
	draw_titles(renderer);
	const SDL_FRect dst = {float(pic_x), float(pic_y), float(w), float(h)};
	SDL_RenderTexture(renderer, picture, nullptr, &dst);
	const SDL_Rect view = {pic_x, pic_y, w, h};
	SDL_SetRenderViewport(renderer, &view);

	float mx = 0;
	float my = 0;
	SDL_GetMouseState(&mx, &my);
	SDL_RenderCoordinatesFromWindow(renderer, mx, my, &mx, &my);
	pointer_on_backdrop(SDL_GetMouseFocus() == window && (mx < 0 || my < 0 || mx >= float(w) || my >= float(h)));
}

bool Screen_frame::picture_rect(SDL_FRect& rect) const {
	if (!picture || log_w <= 0) {
		return false;
	}
	const float px = float(out_w) / float(log_w);
	rect           = {float(pic_x) * px, float(pic_y) * px, float(w) * px, float(h) * px};
	return true;
}

void Screen_frame::off(SDL_Renderer* renderer, SDL_Window*) {
	const bool was_on = picture != nullptr;
	release();
	if (renderer && was_on) {
		SDL_SetRenderTarget(renderer, nullptr);
		SDL_SetRenderViewport(renderer, nullptr);
	}
}

void Screen_frame::release() {
	for (SDL_Texture** tex : {&picture, &backdrop, &title, &byline, &subtitle}) {
		if (*tex) {
			SDL_DestroyTexture(*tex);
			*tex = nullptr;
		}
	}
	subtitle_of.clear();
	pointer_on_backdrop(false);
	out_w = out_h = 0;
}
