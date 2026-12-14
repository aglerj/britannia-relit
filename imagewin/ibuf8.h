/*
 *  ibuf8.h - 8-bit image buffer.
 *
 *  Copyright (C) 1998-1999  Jeffrey S. Freedman
 *  Copyright (C) 2000-2022  The Exult Team
 *  Modified 2026 for the Britannia Relit fork (HD lighting, smooth walking).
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

#ifndef INCL_IBUF8
#define INCL_IBUF8 1

#include "gbuffer.h"
#include "imagebuf.h"

#include <cstring>

/*
 *  An 8-bit image buffer:
 */
class Image_buffer8 : public Image_buffer {
	bool bits_owned;
	// Optional lighting G-buffer planes with the same layout as 'bits' (see
	// gbuffer.h).  Everything painted also records 'gstamp' here.
	uint32*    gbits = nullptr;    // Surface plane.
	uint32*    nbits = nullptr;    // Normal plane.
	// The glass layer (laid out the same): whatever is painted here hides
	// the glass painted there earlier, so it's cleared.
	unsigned char* glass_bits = nullptr;
	// Trees the lighting draws by themselves, swaying (treelayer.h): the
	// trees each pixel painted here is in front of (a bit each), taken from
	// those met so far in painting ('tree_seen', laid out the same).
	uint32*    tree_front = nullptr;
	uint32*    tree_seen  = nullptr;
	Gbuf_stamp gstamp;

	void gspan(int x, int y, int n) {
		if (gbits && n > 0) {
			const int offset = y * line_width + x;
			gstamp.stamp(gbits + offset, nbits + offset, x, y, n);
			if (glass_bits) {
				std::memset(glass_bits + offset, 255, n);
			}
			if (tree_front) {
				std::memcpy(tree_front + offset, tree_seen + offset, n * sizeof(uint32));
			}
		}
	}

	// See-through pixels: only a lit window's glow is recorded.
	void gpane(int x, int y, int n) {
		if (gbits && n > 0 && gstamp.pane_glow) {
			gstamp.stamp_pane(nbits + y * line_width + x, n);
		}
	}

	// Private ctor. for Image_window8.
	Image_buffer8(unsigned int w, unsigned int h, Image_buffer*) : Image_buffer(w, h, 8), bits_owned(false) {}

public:
	Image_buffer8(unsigned int w, unsigned int h) : Image_buffer(w, h, 8), bits_owned(true) {
		bits = new unsigned char[w * h];
	}
	friend class Image_window8;

	// The planes must have the same layout as the pixel bits (or be null).
	void set_gbuffer(uint32* surface, uint32* normals) {
		gbits = surface;
		nbits = normals;
	}

	uint32* get_gbuffer() const {
		return gbits;
	}

	uint32* get_gnormals() const {    // The normal plane.
		return nbits;
	}

	void set_glass_plane(unsigned char* g) {
		glass_bits = g;
	}

	// (Both laid out as the pixel bits, or null.)
	void set_tree_planes(uint32* front, uint32* seen) {
		tree_front = front;
		tree_seen  = seen;
	}

	// Paint somewhere else: into a store 'line_width' wide and 'height'
	// rows high (with surface and normal planes laid out the same), where
	// screen pixel (x, y) is the store's (x + ox, y + oy).  (A sheet of
	// sprites: treelayer.h.)
	void place(unsigned char* store, uint32* surface, uint32* normals, int ox, int oy) {
		const int origin = oy * int(line_width) + ox;
		offset_x         = ox;
		offset_y         = oy;
		bits             = store + origin;
		gbits            = surface + origin;
		nbits            = normals + origin;
	}

	// Record the current stamp over a rectangle without painting.
	void gstamp_rect(int x, int y, int w, int h) {
		int srcx = 0;
		int srcy = 0;
		if (!gbits || !clip(srcx, srcy, w, h, x, y)) {
			return;
		}
		for (int row = 0; row < h; row++) {
			gspan(x, y + row, w);
		}
	}

	// Within a rectangle, the pixels of material 'from' whose colour 'which'
	// marks (by palette index) get material 'mat' in the G-buffer, and the
	// flags 'add' (a piece of ground that's part one thing, part another: a
	// shore's sand, say).  'keep': the material's marks (its high bits)
	// that stay.
	void gmaterial_where(
			int x, int y, int w, int h, const bool* which, uint8 from, uint8 mat, uint8 add = 0, uint8 keep = 0x20) {
		int srcx = 0;
		int srcy = 0;
		if (!gbits || !clip(srcx, srcy, w, h, x, y)) {
			return;
		}
		for (int row = 0; row < h; row++) {
			const int off = (y + row) * line_width + x;
			for (int i = 0; i < w; i++) {
				if (((gbits[off + i] >> 24) & 0x0f) == from && which[bits[off + i]]) {
					gbits[off + i] = (gbits[off + i] & ((uint32(keep & 0xf0) << 24) | 0xffffffu)) | (uint32(add) << 16)
									 | (uint32(mat) << 24);
				}
			}
		}
	}

	const Gbuf_stamp& get_gstamp() const {
		return gstamp;
	}

	// Set what painting records in the G-buffer; returns the previous stamp.
	Gbuf_stamp set_gstamp(const Gbuf_stamp& s) {
		Gbuf_stamp prev = gstamp;
		gstamp          = s;
		return prev;
	}

	// for Image_window::Layer to create a buffer backed by a SDL_Surface with a guard band
	Image_buffer8(unsigned int w, unsigned int h, unsigned int pitch, unsigned char* bits, int guard_band)
			: Image_buffer(w - guard_band * 2, h - guard_band * 2, 8), bits_owned(false) {
		this->line_width = pitch;
		this->bits       = bits + guard_band + pitch * guard_band;
	}

	~Image_buffer8() {
		if (!bits_owned) {
			bits = nullptr;
		}
	}

	/*
	 *  Depth-independent methods:
	 */
	std::unique_ptr<Image_buffer> create_another(int w, int h) override {
		return std::make_unique<Image_buffer8>(w, h);
	}

	// Copy within itself.
	void copy(int srcx, int srcy, int srcw, int srch, int destx, int desty) override;
	// Get rect. into another buf.
	void get(Image_buffer* dest, int srcx, int srcy) override;
	// Put rect. back.
	void put(Image_buffer* src, int destx, int desty) override;

	void fill_static(int black, int gray, int white) override;

	/*
	 *  8-bit color methods:
	 */
	// Fill with given (8-bit) value.
	void fill8(unsigned char pix) override;
	// Fill rect. wth pixel.
	void fill8(unsigned char pix, int srcw, int srch, int destx, int desty) override;
	// Fill line with pixel.
	void fill_hline8(unsigned char pix, int srcw, int destx, int desty) override;
	// Draw an arbitrary line from any point to any point inclusive. Accuracy
	// not guarenteed
	void draw_line8(unsigned char val, int startx, int starty, int endx, int endy, const Xform_palette* xform = nullptr) override;
	// Copy rectangle into here.
	void copy8(const unsigned char* src_pixels, int srcw, int srch, int destx, int desty) override;
	// Copy line to here.
	void copy_hline8(const unsigned char* src_pixels, int srcw, int destx, int desty) override;
	// Copy with translucency table.
	void copy_hline_translucent8(
			const unsigned char* src_pixels, int srcw, int destx, int desty, int first_translucent, int last_translucent,
			const Xform_palette* xforms) override;
	// Apply translucency to a line.
	void fill_hline_translucent8(unsigned char val, int srcw, int destx, int desty, const Xform_palette& xform) override;
	// Apply translucency to a rectangle
	void fill_translucent8(unsigned char val, int srcw, int srch, int destx, int desty, const Xform_palette& xform) override;
	// Copy rect. with transp. color.
	void copy_transparent8(const unsigned char* src_pixels, int srcw, int srch, int destx, int desty) override;

	// Get/put a single pixel.
	unsigned char get_pixel8(int x, int y) override {
		return bits[y * line_width + x];
	}

	void put_pixel8(unsigned char pix, int x, int y) override {
		if (x >= clipx && x < clipx + clipw && y >= clipy && y < clipy + cliph) {
			bits[y * line_width + x] = pix;
			gspan(x, y, 1);
		}
	}

	// A pixel of the ground with its own surface data 'g' and normal 'n'
	// (the land drawn raised, a pixel at a time: terrain.h).
	void put_ground8(unsigned char pix, int x, int y, uint32 g, uint32 n) {
		if (x >= clipx && x < clipx + clipw && y >= clipy && y < clipy + cliph) {
			const int offset = y * line_width + x;
			bits[offset]     = pix;
			if (gbits) {
				gbits[offset] = g;
				nbits[offset] = n;
				if (glass_bits) {
					glass_bits[offset] = 255;
				}
				if (tree_front) {
					tree_front[offset] = tree_seen[offset];
				}
			}
		}
	}

	void paint_rle(int xoff, int yoff, const unsigned char* in);
	void paint_rle_remapped(int xoff, int yoff, const unsigned char* inptr, const unsigned char*& trans);

	void draw_beveled_box(
			int x, int y, int w, int h, int depth, uint8 colfill, uint8 coltop, uint8 coltr, uint8 colbottom, uint8 colbl,
			std::optional<uint8> coltlbr = {}) override;
};

#endif
