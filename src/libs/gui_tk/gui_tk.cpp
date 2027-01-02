/*
 *  gui_tk - framework-agnostic GUI toolkit
 *  Copyright (C) 2005-2013 Jörg Walter
 *
 *  gui_tk is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  gui_tk is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>
 */

/* TODO:
  - make menu a bufferedwindow with shadow
*/

/** \file
 *  \brief Implementation file for gui_tk.
 *
 *  It contains implementations for all non-inlined class methods.
 *
 *  Also contained is a small test program that demonstrates all features of
 *  gui_tk. It is enabled by defining the preprocessor macro TESTING.
 */

#include "config.h"
#include "dosbox.h"
#include "setup.h"
#include "jfont.h"
#include "gui_sysfont.h"
#include "cross.h"
#include "dos_inc.h"

#include <SDL.h>
#include "logging.h"
#include "gui_tk.h"

#include <math.h> /* floor */
extern unsigned int maincp;
extern bool dos_kernel_disabled, isDBCSCP();
uint8_t *GetDbcsFont(Bitu code);
uint8_t *GetDbcs14Font(Bitu code, bool &is14);
bool CodePageGuestToHostUTF16(uint16_t *d/*CROSS_LEN*/,const char *s/*CROSS_LEN*/);
std::string GetDOSBoxXPath(bool withexe=false);
extern bool font_16_init;
extern uint8_t int10_font_16[256 * 16], int10_font_16_init[256 * 16], JPNHN16X[];

namespace GUI {

/* start <= y < stop, region reserved for top level window title bar */
int titlebar_y_start = 5; // TODO move to some theme constants class
int titlebar_y_stop = 25; // TODO move to some theme constants class

/* region where title bar is drawn */
int titlebox_y_start = 4;  // TODO move to some theme constants class
int titlebox_y_height = 20;  // TODO move to some theme constants class

/* width of the system menu */
int titlebox_sysmenu_width = 20; // includes black divider line // TODO move to some theme constants class

// OLD theme // BUG OBSOLETE
Theme CurrentTheme = ThemeLight();

// NEW theme
ThemeWindows31 DefaultTheme = ThemeWindows31WindowsDefault();

/* contrast of two colors, from 1 (none) to 21 (black and white), as defined by the WCAG */
static double colorContrast(RGB a, RGB b) {
	double l[2] = {0,0};
	const RGB c[2] = {a,b};
	const double weight[3] = {0.0722,0.7152,0.2126};
	for (int i = 0; i < 2; i++) {
		for (int j = 0; j < 3; j++) {
			const double v = ((c[i] >> (j*8)) & 0xffu) / 255.0;
			l[i] += weight[j] * (v <= 0.04045 ? v/12.92 : pow((v+0.055)/1.055,2.4));
		}
	}
	return l[0] > l[1] ? (l[0]+0.05)/(l[1]+0.05) : (l[1]+0.05)/(l[0]+0.05);
}

/* the text color of the theme, or black or white if that is hard to read */
static RGB readableColor(RGB text, RGB bg, double min_contrast) {
	if (colorContrast(text,bg) >= min_contrast) return text;
	return colorContrast(Color::Black,bg) >= colorContrast(Color::White,bg) ? Color::Black : Color::White;
}

/* enough for bold text and for the colors in help texts */
static const double min_contrast = 3.0;

RGB WindowTextColor() {
	return readableColor(DefaultTheme.WindowText,DefaultTheme.ApplicationWorkspace,4.5);
}

RGB WindowTextColor(RGB color) {
	const RGB text = WindowTextColor();
	for (unsigned int i = 0; i < 8; i++) {
		RGB c = Color::Black;
		for (int j = 0; j < 24; j += 8)
			c |= ((((color >> j) & 0xffu) * (8u-i) + ((text >> j) & 0xffu) * i) / 8u) << j;
		if (colorContrast(c,DefaultTheme.ApplicationWorkspace) >= min_contrast) return c;
	}
	return text;
}

std::map<const char *,Font *,Font::ltstr> Font::registry;

bool ToplevelWindow::mouseDoubleClicked(int x, int y, MouseButton button) {
	if (button == Left && x < (6+titlebox_sysmenu_width) && x > 6 && y >= titlebar_y_start && y < titlebar_y_stop) {
		systemMenu->executeAction(MSG_Get("CLOSE"));
		return true;
	}
	BorderedWindow::mouseClicked(x,y,button);
	return true;
}

void Drawable::drawText(const String& text, bool interpret, Size start, Size len) {
	if (interpret) {
		if (len > text.size()-start) len = (Size)(text.size()-start);
		len += start;

		Size wordstart = start;
		int width = 0;
		bool prevwide = false;
		/* position in the line in characters, for text that is arranged in columns with spaces */
		const int colwidth = columns ? font->getColumnWidth() : 0;
		int column = 0, spaces = 0;
		/* the color to return to, and the color that was selected before it is made readable */
		const RGB basecolor = color;
		RGB ansicolor = Color::Black;
		bool wrapped = false;

		while (start < len) {
			Size n = 1;
			const Font::SpecialChar special = font->toSpecial(text[start]);
			if (special != Font::Space && special != Font::ESC) spaces = 0;
			switch (special) {
			case Font::CR:
				if (wordstart != start) {
					drawText(text,false,wordstart,start-wordstart);
					wordstart = start;
					width = 0;
				}
				wordstart++;
				gotoXY(0,y);
				column = 0; wrapped = false;
				break;
			case Font::LF:
				if (wordstart != start) {
					drawText(text,false,wordstart,start-wordstart);
					wordstart = start;
					width = 0;
				}
				wordstart++;
				gotoXY(0,y+font->getHeight());
				column = 0; wrapped = false;
				break;
			case Font::BS:
				if (wordstart != start) {
					drawText(text,false,wordstart,start-wordstart);
					wordstart = start;
					width = 0;
				}
				wordstart++;
				gotoXY(imax(0,x-font->getWidth()),y);
				break;
			case Font::Tab:
				if (wordstart != start) {
					drawText(text,false,wordstart,start-wordstart);
					wordstart = start;
					width = 0;
				}
				wordstart++;
				gotoXY((x/font->getTabWidth()+1)*font->getTabWidth(),y);
				break;
			case Font::Space:
				if (wordstart != start) {
					drawText(text,false,wordstart,start-wordstart);
					wordstart = start;
					width = 0;
				}
				wordstart++;
				font->drawString(this,text,start,1);
				column++;
				if (++spaces >= 3 && colwidth > 0 && !wrapped && column*colwidth > x && column*colwidth < (this->fw))
					gotoXY(column*colwidth,y);
				break;
			case Font::ESC: // ignore ANSI sequences except for colors
				if (wordstart != start) {
					drawText(text,false,wordstart,start-wordstart);
					wordstart = start;
					width = 0;
				}
				wordstart++;
				do {
					Size seqstart = start+1u;
					Char c;
					do {
						start++;
						wordstart++;
						c = font->toSpecial(text[start]);
					} while (start < len && ((c >= '0' && c <= '9') || c == ';' || c == '['));
					if (c == 'm' && start < len) {
						if (text[seqstart++] != '[') break;
						c = font->toSpecial(text[seqstart++]);
						while (c != 'm') {
							unsigned int param = 0;
							if (c == ';') c = '0';
							while (c != 'm' && c != ';') {
								param = param * 10u + (unsigned int)c - '0';
								c = font->toSpecial(text[seqstart++]);
							}
							const RGB bright = 0x00808080u;
							const RGB intensity = (ansicolor&bright?~0u:~bright);
							switch (param) {
							case 0: ansicolor = Color::Black; break;
							case 1: ansicolor |= bright; break;
							case 30: ansicolor = (Color::Black|bright) & intensity; break;
							case 31: ansicolor = Color::Red & intensity; break;
							case 32: ansicolor = Color::Green & intensity; break;
							case 33: ansicolor = Color::Yellow & intensity; break;
							case 34: ansicolor = Color::Blue & intensity; break;
							case 35: ansicolor = Color::Magenta & intensity; break;
							case 36: ansicolor = Color::Cyan & intensity; break;
							case 37: ansicolor = Color::White & intensity; break;
							default: break;
							}
							setColor(ansicolor == Color::Black ? basecolor : WindowTextColor(ansicolor));
						}
					}
				} while (0);
				break;
			default:
				n = imin(font->charLength(text,start),len-start);
				/* a line can also be wrapped before and after characters that are not written with spaces */
				if (wordstart != start && (n > 1 || prevwide) && !font->noBreakBefore(text,start)) {
					drawText(text,false,wordstart,start-wordstart);
					wordstart = start;
					width = 0;
				}
				width += n > 1 ? font->getWidth(text,start,n) : font->getWidth(text[start]);
				column += (int)n;
				if (x > 0 && x+width > (this->fw)) { gotoXY(0,y+font->getHeight()); wrapped = true; }
			}
			prevwide = n > 1;
			start += n;
		}
		if (wordstart != start) drawText(text,false,wordstart,start-wordstart);
		return;
	}

	font->drawString(this,text,start,len);
}

bool ToplevelWindow::mouseDown(int x, int y, MouseButton button) {
	if (button == Left && x >= (6+titlebox_sysmenu_width) && x < width-6 && y >= titlebar_y_start && y < titlebar_y_stop) {
		dragx = x;
		dragy = y;
		mouseChild = NULL;
		systemMenu->setVisible(false);
		return true;
	} else if (button == Left && x < (6+titlebox_sysmenu_width) && x >= 6 && y >= titlebar_y_start && y < titlebar_y_stop) {
		mouseChild = NULL;
		raise();
		systemMenu->setVisible(!systemMenu->isVisible());
		return true;
	}
	systemMenu->setVisible(false);
	BorderedWindow::mouseDown(x,y,button);
	return true;
}

Drawable::Drawable(int w, int h, RGB clear) :
	buffer(new uint8_t[(size_t)w*(size_t)h*4u]),
	pitch(w*4), format(), scale(1),
	owner(true),
	font(NULL),
	lineWidth(1),
	tx(0), ty(0),
	cx(0), cy(0),
	cw(w), ch(h),
	fw(w), fh(h),
	x(0), y(0)
{
	setColor(Color::Black);
	this->clear(clear);
}

Drawable::Drawable(Drawable &src, RGB clear) :
	buffer(new uint8_t[(size_t)src.cw*(size_t)src.scale*src.format.bytes*(size_t)src.ch*(size_t)src.scale]),
	pitch(src.cw*src.scale*(int)src.format.bytes), format(src.format), scale(src.scale),
	owner(true),
	font(src.font),
	lineWidth(src.lineWidth),
	tx(0), ty(0),
	cx(0), cy(0),
	cw(src.cw), ch(src.ch),
	fw(src.fw), fh(src.fh),
	x(src.x), y(src.y)
{
	setColor(src.color);
	if (clear != 0) {
		this->clear(clear);
	} else {
		const uint8_t *s = src.address(0,0);
		for (int h = 0; h < ch*scale; h++) memcpy(buffer+(ptrdiff_t)h*pitch,s+(ptrdiff_t)h*src.pitch,(size_t)pitch);
	}
}

Drawable::Drawable(void *pixels, int pitch, const PixelFormat &format, int w, int h, int scale) :
	buffer((uint8_t*)pixels),
	pitch(pitch), format(format), scale(scale),
	owner(false),
	font(NULL),
	lineWidth(1),
	tx(0), ty(0),
	cx(0), cy(0),
	cw(w), ch(h),
	fw(w), fh(h),
	x(0), y(0)
{
	setColor(Color::Black);
}

Drawable::Drawable(Drawable &src, int x, int y, int w, int h) :
	buffer(src.buffer),
	pitch(src.pitch), format(src.format), scale(src.scale),
	owner(false),
	color(src.color), pixel(src.pixel), invisible(src.invisible),
	font(src.font),
	lineWidth(src.lineWidth),
	tx(src.tx+x), ty(src.ty+y),
	cx(imax(imax(-x,src.cx-x),0)), cy(imax(imax(-y,src.cy-y),0)),
	cw(imax(0,imin(src.cw-x,w))), ch(imax(0,imin(src.ch-y,h))),
	fw(w), fh(h),
	x(imax(0,imin(src.tx-tx,cw))), y(imax(0,imin(src.ty-ty,cw)))
{
}

Drawable::~Drawable()
{
	if (owner) delete[] buffer;
}

void Drawable::fillBlock(int x, int y, int w, int h)
{
	if (x < cx) { w -= cx-x; x = cx; }
	if (y < cy) { h -= cy-y; y = cy; }
	if (w > cw-x) w = cw-x;
	if (h > ch-y) h = ch-y;
	if (w <= 0 || h <= 0 || invisible) return;

	uint8_t *const first = address(x,y);

	w *= scale; h *= scale;
	switch (format.bytes) {
	case 4: {
		/* the common case, also used for single pixels */
		uint8_t *row = first;
		for (; h > 0; h--, row += pitch) {
			uint32_t *p = (uint32_t*)row;
			for (int i = 0; i < w; i++) p[i] = pixel;
		}
		return; }
	case 3:
		for (int i = 0; i < w; i++) {
#if defined(WORDS_BIGENDIAN)
			first[i*3+0] = (uint8_t)(pixel >> 16); first[i*3+1] = (uint8_t)(pixel >> 8); first[i*3+2] = (uint8_t)pixel;
#else
			first[i*3+0] = (uint8_t)pixel; first[i*3+1] = (uint8_t)(pixel >> 8); first[i*3+2] = (uint8_t)(pixel >> 16);
#endif
		}
		break;
	default:
		for (int i = 0; i < w; i++) ((uint16_t*)first)[i] = (uint16_t)pixel;
		break;
	}

	for (int i = 1; i < h; i++) memcpy(first+(ptrdiff_t)i*pitch,first,(size_t)w*format.bytes);
}

void Drawable::drawDots(int x, int y, int n, bool vertical)
{
	int &pos = vertical ? y : x;
	const int clip1 = vertical ? cy : cx, clip2 = vertical ? ch : cw;

	if (vertical ? (x < cx || x >= cw) : (y < cy || y >= ch)) return;
	if (pos < clip1) { n -= clip1-pos; pos = clip1; }
	if (n > clip2-pos) n = clip2-pos;
	if ((x^y)&1) { pos++; n--; }
	if (n <= 0 || invisible) return;

	if (format.bytes == 4 && scale == 1) {
		const ptrdiff_t step = vertical ? (ptrdiff_t)pitch*2 : 8;
		uint8_t *p = address(x,y);
		for (; n > 0; n -= 2, p += step) *(uint32_t*)p = pixel;
	} else {
		for (; n > 0; n -= 2, pos += 2) fillBlock(x,y,1,1);
	}
}

template <typename T> void Drawable::drawBits(const unsigned char *bits, int step, int x, int y, int h, unsigned int invert, unsigned int mask)
{
	const T value = (T)pixel;
	uint8_t *line = address(x,y);

	for (; h > 0; h--, bits += step, line += (ptrdiff_t)pitch*scale) {
		const unsigned int first = (*bits^invert)&mask;

		if (scale == 1) {
			T *p = (T*)line;
			for (unsigned int b = first; b != 0; b = (b<<1)&0xffu, p++) {
				if (b&0x80u) *p = value;
			}
		} else {
			for (int i = 0; i < scale; i++) {
				T *p = (T*)(line+(ptrdiff_t)i*pitch);
				for (unsigned int b = first; b != 0; b = (b<<1)&0xffu, p += scale) {
					if (b&0x80u) { for (int j = 0; j < scale; j++) p[j] = value; }
				}
			}
		}
	}
}

void Drawable::drawBitmap8(const unsigned char *bits, int step, int x, int y, int h, bool invert)
{
	const unsigned int inv = invert ? 0xffu : 0u;

	if (y < cy) { h -= cy-y; bits += (ptrdiff_t)(cy-y)*step; y = cy; }
	if (h > ch-y) h = ch-y;
	if (h <= 0 || x >= cw || x+8 <= cx || invisible) return;

	unsigned int mask = 0xffu;
	if (x < cx) mask &= 0xffu>>(cx-x);
	if (x+8 > cw) mask &= ~(0xffu>>(cw-x));

	switch (format.bytes) {
	case 4: drawBits<uint32_t>(bits,step,x,y,h,inv,mask); break;
	case 2: drawBits<uint16_t>(bits,step,x,y,h,inv,mask); break;
	default:
		for (; h > 0; h--, bits += step, y++) {
			const unsigned int b = (*bits^inv)&mask;
			for (int i = 0; i < 8; i++) {
				if (b&(0x80u>>i)) fillBlock(x+i,y,1,1);
			}
		}
		break;
	}
}

RGB Drawable::getPixel() const
{
	if (x < cx || x >= cw || y < cy || y >= ch) return Color::Transparent;

	const uint8_t *const p = address(x,y);
	switch (format.bytes) {
	case 4: return format.unmap(*(const uint32_t*)p);
#if defined(WORDS_BIGENDIAN)
	case 3: return format.unmap(((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]);
#else
	case 3: return format.unmap(((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0]);
#endif
	default: return format.unmap(*(const uint16_t*)p);
	}
}

void Drawable::clear(RGB clear)
{
	const RGB old = color;

	setColor(clear);
	fillBlock(cx,cy,cw-cx,ch-cy);
	setColor(old);
}

void Drawable::drawDotLine(int x2, int y2)
{
	int x0 = x2, x1 = x, y0 = y2, y1 = y;
	int dx = x2-x1, dy = y2-y1;
	drawPixel();

	if (lineWidth == 1 && (dx == 0 || dy == 0)) {
		/* the ends are always drawn */
		if (dx != 0) drawDots(imin(x1,x2),y1,abs(dx)+1,false);
		else if (dy != 0) drawDots(x1,imin(y1,y2),abs(dy)+1,true);
		drawPixel(x0,y0);
		return;
	}

	if (abs(dx) > abs(dy)) {
		if (x1 > x2) {
			x = x2; x2 = x1; x1 = x;
			y = y2; y2 = y1; y1 = y;
		}
		for (x = x1; x <= x2; x++) {
			y = y1+(x-x1)*dy/dx-lineWidth/2;
			for (int i = 0; i < lineWidth; i++, y++) {
                if (((x^y)&1) == 0)
                    drawPixel();
            }
        }
    } else if (y1 != y2) {
        if (y1 > y2) {
            x = x2; x2 = x1; x1 = x;
            y = y2; y2 = y1; y1 = y;
        }
        for (y = y1; y <= y2; y ++) {
            x = x1+(y-y1)*dx/dy-lineWidth/2;
            for (int i = 0; i < lineWidth; i++, x++) {
                if (((x^y)&1) == 0)
                    drawPixel();
            }
		}
	}

	drawPixel(x0,y0);
}

void Drawable::drawLine(int x2, int y2)
{
	int x0 = x2, x1 = x, y0 = y2, y1 = y;
	int dx = x2-x1, dy = y2-y1;

	if (lineWidth == 1 && (dx == 0 || dy == 0)) {
		/* nearly all lines */
		fillBlock(imin(x1,x2),imin(y1,y2),abs(dx)+1,abs(dy)+1);
		gotoXY(x0,y0);
		return;
	}

	drawPixel();

	if (abs(dx) > abs(dy)) {
		if (x1 > x2) {
			x = x2; x2 = x1; x1 = x;
			y = y2; y2 = y1; y1 = y;
		}
		for (x = x1; x <= x2; x++) {
			y = y1+(x-x1)*dy/dx-lineWidth/2;
			for (int i = 0; i < lineWidth; i++, y++) {
				drawPixel();
			}
		}
	} else if (y1 != y2) {
		if (y1 > y2) {
			x = x2; x2 = x1; x1 = x;
			y = y2; y2 = y1; y1 = y;
		}
		for (y = y1; y <= y2; y ++) {
			x = x1+(y-y1)*dx/dy-lineWidth/2;
			for (int i = 0; i < lineWidth; i++, x++) {
				drawPixel();
			}
		}
	}

	drawPixel(x0,y0);
}

void Drawable::drawCircle(int d) {
	int xo = 0, yo = d/2, rest = (d+1)/2-yo, x0 = x, y0 = y, rsq = d*d/4, lwo = lineWidth/2;

	while (xo <= yo) {
		while (xo*xo+(2*yo-1)*(2*yo-1)/4 > rsq) yo--;
		for (int i = 0, yow = yo+lwo; i < lineWidth; i++, yow--) {
			drawPixel(x0+xo,y0-yow-rest);
			drawPixel(x0+yow,y0-xo-rest);
			drawPixel(x0+yow,y0+xo);
			drawPixel(x0+xo,y0+yow);

			drawPixel(x0-xo-rest,y0-yow-rest);
			drawPixel(x0-yow-rest,y0-xo-rest);
			drawPixel(x0-yow-rest,y0+xo);
			drawPixel(x0-xo-rest,y0+yow);
		}

		xo++;
	}
	gotoXY(x0,y0);
}

void Drawable::drawRect(int w, int h)
{
    gotoXY(x - lineWidth / 2, y);             // tl
    drawLine(x + (w - 1) + lineWidth - 1, y); // tr
    gotoXY(x - (lineWidth - 1) / 2, y);       // tl
    drawLine(x, y + (h - 1));                 // bl
    gotoXY(x + (lineWidth - 1) / 2, y);       // tl
    drawLine(x - (w - 1) - lineWidth + 1, y); // tr
    gotoXY(x + lineWidth / 2, y);             // tl
    drawLine(x, y - (h - 1));                 // bl
}

void Drawable::drawDotRect(int w, int h)
{
    gotoXY(x - lineWidth / 2, y);                // tl
    drawDotLine(x + (w - 1) + lineWidth - 1, y); // tr
    gotoXY(x - (lineWidth - 1) / 2, y);          // tl
    drawDotLine(x, y + (h - 1));                 // bl
    gotoXY(x + (lineWidth - 1) / 2, y);          // tl
    drawDotLine(x - (w - 1) - lineWidth + 1, y); // tr
    gotoXY(x + lineWidth / 2, y);                // tl
    drawDotLine(x, y - (h - 1));                 // bl
}

void Drawable::fill()
{
	int x0 = x, xmin;
	RGB color = getPixel();

	/* compare as stored, the color may have been rounded */
	if (invisible || color == format.unmap(pixel)) return;

	for (x--; x >= 0 && getPixel() == color; x--) drawPixel();
	xmin = ++x;
	for (x = x0; x < cw && getPixel() == color; x++) drawPixel();
	y++;
	for (x--; x >= xmin; x--) {
		if (getPixel() == color) fill();
		y -= 2;
		if (getPixel() == color) fill();
		y += 2;
	}
	y--;
	x = x0;
}

void Drawable::fillCircle(int d)
{
	int xo = 0, yo = d/2, rest = (d+1)/2-yo, x0 = x, y0 = y, rsq = d*d/4;

	while (xo <= yo) {
		while (xo*xo+(2*yo-1)*(2*yo-1)/4 > rsq) yo--;
		x = x0+xo;
		for (y = y0-yo-rest; y <= y0+yo; y++) drawPixel();
		x = x0-xo-rest;
		for (y = y0-yo-rest; y <= y0+yo; y++) drawPixel();

		y = y0-xo-rest;
		for (x = x0-yo-rest; x <= x0+yo; x++) drawPixel();
		y = y0+xo;
		for (x = x0-yo-rest; x <= x0+yo; x++) drawPixel();

		xo++;
	}
	gotoXY(x0,y0);
}

void Drawable::fillRect(int w, int h)
{
	fillBlock(x,y,w,h);
}

void Drawable::drawDrawable(Drawable &d, unsigned char alpha)
{
	int scw = d.cw, sch = d.ch, w, h;
	const int x0 = x, y0 = y;
	const RGB old = color;

	for (h = imax(d.cy,cy-y0); h < sch && y0+h < ch; h++) {
		for (w = imax(d.cx,cx-x0); w < scw && x0+w < cw; w++) {
			RGB srcb = d.getPixel(w,h), destb = getPixel(x0+w,y0+h);
			unsigned int sop = Color::A(srcb)*((unsigned int)alpha)/255;
			unsigned int rop = Color::A(destb) + sop - Color::A(destb)*sop/255;
			if (rop == 0) {
				setColor(Color::Transparent);
			} else {
				unsigned int dop = Color::A(destb)*(255-sop)/255;
				unsigned int magval = ((destb&Color::MagentaMask)*dop+(srcb&Color::MagentaMask)*sop);
				setColor((((magval&0xffff)/rop)&Color::BlueMask) |
					(((magval&0xffff0000)/rop)&Color::RedMask) |
					((((destb&Color::GreenMask)*dop+(srcb&Color::GreenMask)*sop)/rop)&Color::GreenMask) |
					(rop<<Color::AlphaShift));
			}
			drawPixel();
		}
	}
	setColor(old);
	gotoXY(x0,y0);
}

void Drawable::drawText(const Char c, bool interpret)
{
	if (interpret) {
		switch (font->toSpecial(c)) {
		case Font::CR: gotoXY(0,y); return;
		case Font::LF: gotoXY(0,y+font->getHeight()); return;
		case Font::BS: gotoXY(imax(0,x-font->getWidth()),y); return;
		case Font::Tab: gotoXY((x/font->getTabWidth()+1)*font->getTabWidth(),y); return;
		default: break;
		}
		if (font->getWidth(c)+x > (this->fw)) gotoXY(0,y+font->getHeight());
	}
	font->drawChar(this,c);
}

Char prvc = 0;
void BitmapFont::drawChar(Drawable *d, const Char c) const {
	const unsigned char *ptr = bitmap, *optr = ptr;
	int bit = 0, i = 0, w = 0, h = 0;
	bool is14 = false;
	if (c > last) {prvc = 0;return;}
	unsigned int cpbak = dos.loaded_codepage;
	if (dos_kernel_disabled&&maincp) dos.loaded_codepage = maincp;
    if (IS_PC98_ARCH || IS_JEGA_ARCH || isDBCSCP()) {
        if (isKanji1(c) && prvc == 0) {
            prvc = c;
            dos.loaded_codepage = cpbak;
            return;
        } else if (isKanji2(c) && prvc > 2) {
            optr = GetDbcs14Font(prvc*0x100+c, is14);
            prvc = is14?2:1;
        } else if (prvc < 0x81)
            prvc = 0;
    } else
        prvc = 0;
    dos.loaded_codepage = cpbak;

	if (prvc <= 2 && width == 8 && row_step == 8 && col_step == -1 &&
		widths == NULL && ascents == NULL && char_position == NULL && (character_step&7) == 0) {
		/* the layout of the VGA fonts, one byte per line, or two for the characters that are twice as wide */
		const int x = d->getX(), y = d->getY();

		if (prvc == 0) {
			d->drawBitmap8(bitmap+(ptrdiff_t)(character_step/8)*(ptrdiff_t)c,1,x,y-ascent,height,background_set);
			d->gotoXY(x+8,y);
		} else {
			const int h = prvc==1?16:height, a = prvc==1?11:ascent;
			d->drawBitmap8(optr,2,x,y-a,h,background_set);
			d->drawBitmap8(optr+1,2,x+8,y-a,h,background_set);
			d->gotoXY(x+16,y);
			prvc = 0;
		}
		return;
	}

#define move(x) (ptr += (((x)+bit)/8-(((x)+bit)<0))*(prvc==1||prvc==2?2:1), bit = ((x)+bit+(((x)+bit)<0?8:0))%8)
	int ht = prvc==1?16:height, at = prvc==1?11:ascent;
	int rs = row_step;
	for (i=0; i<(prvc?2:1); i++) {
		if (prvc==1||prvc==2)
			ptr = optr+i;
		else if (char_position != NULL) {
			ptr = char_position[i||!prvc?c:prvc];
			bit = 0;
		} else {
			if (i) ptr = bitmap;
			move(character_step*((int)(i||!prvc?c:prvc)));
		}
		w = widths!=NULL && prvc!=1 && prvc!=2 ? widths[i||!prvc?c:prvc] : width;
		h = ascents!=NULL && prvc!=1 && prvc!=2 ? ascents[i||!prvc?c:prvc] : ht;
        if (!i) {
            if (rs == 0) rs = isign(col_step)*w;
            if (rs < 0) move(-rs*(h-1));
            if (col_step < 0) move(abs(rs)-1);
        }
		Drawable out(*d,d->getX(),d->getY()-at,w,h);
		for (int row = ht-h; row < ht; row++, move(rs-w*col_step)) {
			for (int col = 0; col < w; col++, move(col_step)) {
				if (!background_set != !(*ptr&(1<<bit)))
					out.drawPixel(col,row);
			}
		}
		d->gotoXY(d->getX()+w,d->getY());
	}
#undef move
	prvc = 0;
}

/* WenQuanYi Bitmap Song, for the languages that it is made for. It is read only when a character
 * of two bytes is needed, and only the characters of the usual size are kept. */
static const std::map<unsigned int,std::vector<uint16_t> > &wqyGlyphs() {
	static std::map<unsigned int,std::vector<uint16_t> > glyphs;
	static bool loaded = false;

	if (loaded) return glyphs;
	loaded = true;

	const std::string dirs[] = { "", GetDOSBoxXPath(), Cross::GetPlatformConfigDir(), Cross::GetPlatformResDir() };
	FILE *f = NULL;
	for (size_t i = 0; i < sizeof(dirs)/sizeof(dirs[0]) && f == NULL; i++)
		if (i == 0 || !dirs[i].empty()) f = fopen((dirs[i] + "wqy_12pt.bdf").c_str(),"rb");
	if (f == NULL) return glyphs;

	char line[256];
	unsigned int code = 0, bits;
	int w = 0, h = 0, left = 0, bottom = 0, row = -1;
	std::vector<uint16_t> rows(16);
	while (fgets(line,sizeof(line),f)) {
		if (row >= 0) {
			if (!strncmp(line,"ENDCHAR",7)) {
				if (code >= 0x100) glyphs[code] = rows;
				row = -1;
			} else if (sscanf(line,"%x",&bits) == 1) {
				/* the lines have as many bytes as the width needs */
				/* they start one line above the ones of System, and Hangul is a bit smaller */
				const int y = (code >= 0xac00 && code < 0xd7a4 ? 15 : 14)-bottom-h+row++;
				if (w <= 8) bits <<= 8;
				if (y >= 0 && y < 16) rows[(size_t)y] = (uint16_t)(left >= 0 ? (bits&0xffffu)>>left : bits<<-left);
			}
		} else if (!strncmp(line,"ENCODING ",9)) {
			const int c = atoi(line+9);
			code = c > 0 ? (unsigned int)c : 0u;
		} else if (!strncmp(line,"BBX ",4)) {
			if (sscanf(line+4,"%d %d %d %d",&w,&h,&left,&bottom) != 4 || w > 16 || left > 15 || left < -15) code = 0;
		} else if (!strncmp(line,"BITMAP",6)) {
			row = 0;
			rows.assign(16,0);
		}
	}
	fclose(f);
	return glyphs;
}

/* Use the code page of the text while this object exists */
struct TextCodePage {
	const decltype(dos.loaded_codepage) saved;
	TextCodePage() : saved(dos.loaded_codepage) { if (dos_kernel_disabled&&maincp) dos.loaded_codepage = maincp; }
	~TextCodePage() { dos.loaded_codepage = saved; }
};

/* Unicode character of a character in the current code page, or 0 */
static unsigned int toUnicode(unsigned int code) {
	char text[8] = { 0 };
	uint16_t uni[8] = { 0 };
	if (code >= 0x100) { text[0] = (char)(code>>8); text[1] = (char)code; }
	else text[0] = (char)code;
	return CodePageGuestToHostUTF16(uni,text) && uni[1] == 0 ? uni[0] : 0u;
}

SystemFont::SystemFont(bool bold) : bold(bold), codepage(0), valid(false) {}

int SystemFont::getHeight() const { return GUI_SYSFONT_HEIGHT; }
int SystemFont::getAscent() const { return GUI_SYSFONT_ASCENT; }

void SystemFont::update() const {
	if (valid && codepage == dos.loaded_codepage) return;
	valid = true;
	codepage = dos.loaded_codepage;
	dbl.clear();

	/* half-width Katakana are not part of the VGA font */
	const bool jis = IS_PC98_ARCH || IS_JEGA_ARCH || codepage == 932;
	const unsigned char *vga = font_16_init && codepage && codepage != 437 ? int10_font_16_init : int10_font_16;
	const GUISysFontGlyph *font = bold ? gui_sysfont : gui_sansfont;
	const size_t count = bold ? sizeof(gui_sysfont)/sizeof(gui_sysfont[0]) : sizeof(gui_sansfont)/sizeof(gui_sansfont[0]);
	for (unsigned int c = 0; c < 256; c++) {
		Glyph &g = single[c];
		const bool kana = jis && c >= 0xa1 && c <= 0xdf;
		const unsigned int u = c < 0x20 || c == 0x7f || kana ? 0u : c < 0x7f ? c : toUnicode(c);
		size_t a = 0, b = count;
		while (a < b) {
			const size_t m = (a+b)/2;
			if (font[m].code < u) a = m+1; else b = m;
		}
		if (u != 0 && a < count && font[a].code == u) {
			g.width = font[a].width;
			g.embolden = false;
			memcpy(g.rows,font[a].rows,sizeof(g.rows));
		} else {
			const unsigned char *p = kana ? JPNHN16X+17+c*16 : vga+c*16;
			g.width = 8;
			g.embolden = bold;
			for (int i = 0; i < 16; i++) g.rows[i] = (uint16_t)(p[i]<<8);
		}
	}
}

const SystemFont::Glyph &SystemFont::getDouble(unsigned int code) const {
	std::map<unsigned int,Glyph>::iterator i = dbl.find(code);
	if (i != dbl.end()) return i->second;

	Glyph &g = dbl[code];
	g.width = 16;
	g.embolden = bold;
	if (codepage == 936 || codepage == 949 || codepage == 950 || codepage == 951) {
		const std::map<unsigned int,std::vector<uint16_t> > &wqy = wqyGlyphs();
		const std::map<unsigned int,std::vector<uint16_t> >::const_iterator w = wqy.find(toUnicode(code));
		if (w != wqy.end()) {
			memcpy(g.rows,&w->second[0],sizeof(g.rows));
			return g;
		}
	}
	const uint8_t *p = GetDbcsFont(code);
	for (int y = 0; y < 16; y++) g.rows[y] = (uint16_t)((p[y*2]<<8) | p[y*2+1]);
	return g;
}

void SystemFont::drawGlyph(Drawable *d, const Glyph &g) const {
	const int x = d->getX(), y = d->getY();
	unsigned char bits[32];

	for (int i = 0; i < 16; i++) { bits[i*2] = (unsigned char)(g.rows[i]>>8); bits[i*2+1] = (unsigned char)g.rows[i]; }
	for (int i = 0; i < (g.embolden?2:1); i++) {
		d->drawBitmap8(bits,2,x+i,y-GUI_SYSFONT_ASCENT,16,false);
		d->drawBitmap8(bits+1,2,x+i+8,y-GUI_SYSFONT_ASCENT,16,false);
	}
	d->gotoXY(x+g.width,y);
}

void SystemFont::drawChar(Drawable *d, const Char c) const {
	if (c > 255) return;
	const TextCodePage cp;
	update();
	drawGlyph(d,single[c]);
}

void SystemFont::drawString(Drawable *d, const String &s, Size start, Size len) const {
	const TextCodePage cp;
	update();
	if (len > s.size()-start) len = (Size)(s.size()-start);
	for (const Size end = start+len; start < end;) {
		const Size n = imin(charLength(s,start),end-start);
		if (n > 1) drawGlyph(d,getDouble((unsigned int)(s[start]*0x100+s[start+1])));
		else if (s[start] < 256) drawGlyph(d,single[s[start]]);
		start += n;
	}
}

int SystemFont::getWidth(Char c) const {
	if (c > 255) return 0;
	const TextCodePage cp;
	update();
	return single[c].width;
}

int SystemFont::getWidth(const String &s, Size start, Size len) const {
	const TextCodePage cp;
	int width = 0;
	update();
	if (start >= s.size()) return 0;
	if (len > s.size()-start) len = (Size)(s.size()-start);
	for (const Size end = start+len; start < end;) {
		const Size n = imin(charLength(s,start),end-start);
		if (n > 1) width += 16;
		else if (s[start] < 256) width += single[s[start]].width;
		start += n;
	}
	return width;
}

Size SystemFont::charLength(const String &s, Size start) const {
	if (start+1 >= s.size() || s[start] < 0x81 || s[start] > 255 || s[start+1] > 255) return 1;
	const TextCodePage cp;
	return (IS_PC98_ARCH || IS_JEGA_ARCH || isDBCSCP()) && isKanji1((uint8_t)s[start]) && isKanji2((uint8_t)s[start+1]) ? 2 : 1;
}

bool SystemFont::noBreakBefore(const String &s, Size start) const {
	unsigned int c = (unsigned int)s[start];
	if (charLength(s,start) > 1) {
		const TextCodePage cp;
		c = toUnicode(c*0x100+(unsigned int)s[start+1]);
	}
	/* closing punctuation, small Kana and the sign for long vowels */
	static const uint16_t closing[] = {
		'!', '%', ')', ',', '.', ':', ';', '?', ']', '}', 0x2019, 0x201d, 0x2026, 0x3001, 0x3002, 0x3009, 0x300b, 0x300d,
		0x300f, 0x3011, 0x3015, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x30a1, 0x30a3,
		0x30a5, 0x30a7, 0x30a9, 0x30c3, 0x30e3, 0x30e5, 0x30e7, 0x30fb, 0x30fc, 0xff01, 0xff05, 0xff09, 0xff0c, 0xff0e,
		0xff1a, 0xff1b, 0xff1f, 0xff3d, 0xff5d };
	for (size_t i = 0; i < sizeof(closing)/sizeof(closing[0]); i++) if (closing[i] == c) return true;
	return false;
}

bool Timer::check_to(unsigned int ticks) {
	return (ticks >= Timer::ticks) && check(ticks - Timer::ticks);
}

bool Timer::check(unsigned int ticks)
{
	bool expired = false;

	if (timers.empty()) {
		Timer::ticks += ticks;
		return false;
	}

	if (Timer::ticks > (Timer::ticks+ticks)) {
		ticks -= (unsigned int)(-(int)Timer::ticks) - 1u;
		expired = check((unsigned int)(-(int)Timer::ticks) - 1u);
	}

	std::multimap<unsigned int,Timer_Callback*,Timer::ltuint>::iterator old, i = timers.lower_bound(Timer::ticks+1);
	Timer::ticks += ticks;

	while (i != timers.end() && (*i).first <= Timer::ticks) {
		Timer_Callback *c = (*i).second;
		unsigned int time = (*i).first;
		old = i;
		++i;
		timers.erase(old);
		expired = true;
		unsigned int next = c->timerExpired(time);
		/* do not lose the timer if the next time is already over */
		if (next) add(c, (time+next > Timer::ticks) ? (time+next-Timer::ticks) : next);
	}

	return expired;
}

void Timer::remove(const Timer_Callback *const timer)
{
	if (timers.empty()) return;

	std::multimap<unsigned int,Timer_Callback*,Timer::ltuint>::iterator old, i = timers.begin();

	while (i != timers.end()) {
		old = i;
		++i;
		if ((*old).second == timer) timers.erase(old);
	}
}

unsigned int Timer::next()
{
	if (timers.empty()) return 0;

	std::multimap<unsigned int,Timer_Callback*,Timer::ltuint>::iterator i = timers.upper_bound(ticks);

	if (i == timers.end()) return 0;
	return (*i).first-Timer::ticks;
}

std::multimap<unsigned int,Timer_Callback*,Timer::ltuint> Timer::timers;
unsigned int Timer::ticks = 0;

BitmapFont::BitmapFont(const unsigned char *data, int height, int ascent, bool owner,
		int width, bool background_set,
		int col_step, int row_step, int character_step, Char last,
		const int *widths, const int *ascents, const unsigned char *const* char_position,
		const Font::SpecialChar *special) :
		bitmap(data),
		width(width), height(height), ascent(ascent), widths(widths), ascents(ascents),
		background_set(background_set), col_step(col_step), row_step(row_step),
		character_step(character_step?character_step:abs((row_step?row_step:width*col_step)*height)),
		char_position(char_position), special(special), owner(owner), last(last)
{
}

BitmapFont::~BitmapFont() {
	if (owner) {
		if (bitmap != NULL) delete bitmap;
		if (ascents != NULL) delete ascents;
		if (widths != NULL) delete widths;
		if (special != NULL) delete special;
	}
}

Window::Window(Window *parent, int x, int y, int w, int h) :
	width(w), height(h),
	x(x), y(y),
	dirty(true),
	visible(true),
    tabbable(true),
	parent(parent),
	mouseChild(NULL),
    transient(false),
    toplevel(false),
    mouse_in_window(false),
    first_tabbable(false),
    last_tabbable(false)
{
	parent->addChild(this);
}

Window::Window() :
	width(0), height(0),
	x(0), y(0),
	dirty(false),
	visible(true),
    tabbable(true),
	parent(NULL),
	mouseChild(NULL),
    transient(false),
    toplevel(false),
    mouse_in_window(false)
{
}


Window::~Window()
{
    // WARNING: Child windows will call parent->removeChild() each child we delete here.
    //          That means the list is modified per call, therefore it's not safe to
    //          blindly iterate over the children list.
    //
    //          Furthermore, modifying the code so that removeChild() does nothing during
    //          the destructor, and then iterating over the children list normally and
    //          deleting the child windows, works OK except for a segfault when the user
    //          uses the "Close" menu item from the system menu.
    //
    //          This code is a good framework for the GUI but a knotted mess when it comes
    //          to pointer ownership and when things are valid.
	while (!children.empty()) delete children.front();
	if (parent) parent->removeChild(this);
	if (parent && parent->mouseChild == this) parent->mouseChild = NULL;
}

void Window::addChild(Window *child)
{
	children.push_back(child);
	setDirty();
}

void Window::removeChild(Window *child)
{
	children.remove(child);
	if (mouseChild == child) mouseChild = NULL;
	setDirty();
}

void Window::move(int x, int y)
{
	this->x = x;
	this->y = y;
	std::list<Window_Callback*>::iterator i = movehandlers.begin();
	bool end = (i == movehandlers.end());
	while (!end) {
		Window_Callback *c = *i;
		++i;
		end = (i == movehandlers.end());
		c->windowMoved(this,x,y);
	}
	parent->setDirty();
}

void Window::resize(int w, int h)
{
	this->width = w;
	this->height = h;
	setDirty();
}

void Window::paintAll(Drawable &d) const
{
	paint(d);
	std::list<Window *>::const_iterator i = children.begin();
	while (i != children.end()) {
		Window *child = *i;
		++i;
		if (child->visible) {
			Drawable *cd = new Drawable(d,child->x,child->y,child->width,child->height);
			child->paintAll(*cd);
			delete cd;
		}
	}
}

void WindowInWindow::onTabbing(const int msg) {
	Window::onTabbing(msg);
	if (msg == ONTABBING_TABTOTHIS || msg == ONTABBING_REVTABTOTHIS)
		scrollToWindow(children.back());
}

void Window::onTabbing(const int msg) {
	if (msg == ONTABBING_TABTOTHIS) {
		if (scan_tabbing) {
			std::list<Window *>::iterator i = children.begin(), e = children.end();
			while (i != e) {
				if ((*i)->tabbable && (*i)->first_tabbable) {
					if ((*i)->raise())
						break;
				}

				i++;
			}
		}
	}
	else if (msg == ONTABBING_REVTABTOTHIS) {
		if (scan_tabbing) {
			std::list<Window *>::reverse_iterator i = children.rbegin(), e = children.rend();
			while (i != e) {
				if ((*i)->tabbable && (*i)->last_tabbable) {
					if ((*i)->raise())
						break;
				}

				i++;
			}
		}
	}
}

bool Window::keyDown(const Key &key)
{
	if (children.empty()) return false;
	if ((*children.rbegin())->keyDown(key)) return true;
	if (key.ctrl || key.alt || key.windows || key.special != Key::Tab) return false;

	bool tab_quit = false;

	if (key.shift) {
		std::list<Window *>::reverse_iterator i = children.rbegin(), e = children.rend();
		++i;
		while (i != e) {
			if ((*i)->last_tabbable)
				tab_quit = true;

			if ((*i)->tabbable) {
				// WARNING: remember raise() changes the order of children, therefore using
				//          *i after raise() is invalid (stale reference)
				if ((*i) != children.back()) children.back()->onTabbing(ONTABBING_REVTABFROMTHIS);
				(*i)->onTabbing(ONTABBING_REVTABTOTHIS);
				if ((*i)->raise())
				{
				    toplevel = true;
				    break;
				}
			}

			++i;
		}
		return handleTab(tab_quit, i, e);
	} else {
		std::list<Window *>::iterator i = children.begin(), e = children.end();
		--e;
		while (i != e) {
			if ((*i)->first_tabbable)
				tab_quit = true;

			if ((*i)->tabbable) {
				// WARNING: remember raise() changes the order of children, therefore using
				//          *i after raise() is invalid (stale reference)
				if ((*i) != children.back()) children.back()->onTabbing(ONTABBING_TABFROMTHIS);
				(*i)->onTabbing(ONTABBING_TABTOTHIS);
				if ((*i)->raise())
				{
				    toplevel = true;
				    break;
				}
			}

			++i;
		}
		return handleTab(tab_quit, i, e);
	}
}

void WindowInWindow::scrollToWindow(Window *child) {
    if (child->parent != this) {
        fprintf(stderr,"BUG: scrollToWindow given a window not a child of this parent\n");
        return;
    }

    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;
    int bw = width;
    int bh = height;

    if (border) {
        bw -= 2 + (vscroll?vscroll_display_width:0);
        bh -= 2;
    }

    int rx = child->getX() + xadj;
    int ry = child->getY() + yadj;

    if (rx < 0)
        scroll_pos_x += rx;
    if (ry < 0)
        scroll_pos_y += ry;

    {/*UNTESTED*/
        int ext = (rx+child->getWidth()) - bw;
        if (ext > 0) scroll_pos_x += ext;
    }

    {
        int ext = (ry+child->getHeight()) - bh;
        if (ext > 0) scroll_pos_y += ext;
    }

    /* the user could not scroll back without a scroll bar */
    if (!hscroll) scroll_pos_x = 0;

    if (scroll_pos_x < 0) scroll_pos_x = 0;
    if (scroll_pos_y < 0) scroll_pos_y = 0;
    if (scroll_pos_x > scroll_pos_w) scroll_pos_x = scroll_pos_w;
    if (scroll_pos_y > scroll_pos_h) scroll_pos_y = scroll_pos_h;
}

bool WindowInWindow::keyDown(const Key &key)
{
	if (children.empty()) return false;
	if ((*children.rbegin())->keyDown(key)) return true;
	if (dragging || vscroll_dragging) return true;

	if (key.special == Key::Up) {
		scroll_pos_y -= 64;
		if (scroll_pos_y < 0) scroll_pos_y = 0;
		if (scroll_pos_y > scroll_pos_h) scroll_pos_y = scroll_pos_h;
		return true;
	}

	if (key.special == Key::Down) {
		scroll_pos_y += 64;
		if (scroll_pos_y < 0) scroll_pos_y = 0;
		if (scroll_pos_y > scroll_pos_h) scroll_pos_y = scroll_pos_h;
		return true;
	}

	if (key.special == Key::PageUp) {
		scroll_pos_y -= height - 16;
		if (scroll_pos_y < 0) scroll_pos_y = 0;
		if (scroll_pos_y > scroll_pos_h) scroll_pos_y = scroll_pos_h;
		return true;
	}

	if (key.special == Key::PageDown) {
		scroll_pos_y += height - 16;
		if (scroll_pos_y < 0) scroll_pos_y = 0;
		if (scroll_pos_y > scroll_pos_h) scroll_pos_y = scroll_pos_h;
		return true;
	}

	if (key.ctrl || key.alt || key.windows || key.special != Key::Tab) return false;

	bool tab_quit = false;

	if (key.shift) {
		std::list<Window *>::reverse_iterator i = children.rbegin(), e = children.rend();
		++i;
		while (i != e) {
			if ((*i)->last_tabbable)
				tab_quit = true;

			if ((*i)->tabbable) {
				// WARNING: remember raise() changes the order of children, therefore using
				//          *i after raise() is invalid (stale reference)
				if ((*i) != children.back()) children.back()->onTabbing(ONTABBING_REVTABFROMTHIS);
				(*i)->onTabbing(ONTABBING_REVTABTOTHIS);
				if (!tab_quit) scrollToWindow(*i);
				if ((*i)->raise())
					break;
			}

			++i;
		}
		return handleTab(tab_quit, i, e);
	} else {
		std::list<Window *>::iterator i = children.begin(), e = children.end();
		--e;
		while (i != e) {
			if ((*i)->first_tabbable)
				tab_quit = true;

			if ((*i)->tabbable) {
				// WARNING: remember raise() changes the order of children, therefore using
				//          *i after raise() is invalid (stale reference)
				if ((*i) != children.back()) children.back()->onTabbing(ONTABBING_TABFROMTHIS);
				(*i)->onTabbing(ONTABBING_TABTOTHIS);
				if (!tab_quit) scrollToWindow(*i);
				if ((*i)->raise())
				{
				    toplevel = true;
				    break;
				}
			}

			++i;
		}
		return handleTab(tab_quit, i, e);
	}
}

bool Window::keyUp(const Key &key)
{
	if (children.empty()) return false;
	return (*children.rbegin())->keyUp(key);
}

void Window::mouseMovedOutside(void) {
}

bool Window::mouseMoved(int x, int y)
{
	std::list<Window *>::reverse_iterator i = children.rbegin();
	bool end = (i == children.rend());
	while (!end) {
		Window *w = *i;
		++i;
		end = (i == children.rend());
		if (w->visible && x >= w->x && x <= w->x+w->width
			&& y >= w->y && y <= w->y+w->height
			&& w->mouseMoved(x-w->x, y-w->y)) {
            w->mouse_in_window = true;
            return true;
        }
        else if (w->mouse_in_window) {
            w->mouse_in_window = false;
            w->mouseMovedOutside();
        }
	}

	return false;
}

bool Window::mouseDragged(int x, int y, MouseButton button)
{
	if (mouseChild == NULL) return false;
	return mouseChild->mouseDragged(x-mouseChild->x, y-mouseChild->y, button);
}

bool Window::mouseDownOutside(MouseButton button) {
	std::list<Window *>::reverse_iterator i = children.rbegin();
    bool handled = false;

	while (i != children.rend()) {
		Window *w = *i;

		if (w->hasFocus()) {
			if (w->mouseDownOutside(button))
				handled = true;
		}

		++i;
	}

    return handled;
}

bool Window::mouseDown(int x, int y, MouseButton button)
{
	std::list<Window *>::reverse_iterator i = children.rbegin();
	bool handled = false;
	bool doraise = !(button == GUI::WheelUp || button == GUI::WheelDown); /* do not raise if the scroll wheel */
	Window *last = NULL;

	while (i != children.rend()) {
		Window *w = *i;

		if (w->visible && x >= w->x && x < (w->x+w->width) && y >= w->y && y < (w->y+w->height)) {
			if (handled) {
				mouseChild = NULL;
				return true;
			}
			mouseChild = last = w;
			if (w->mouseDown(x-w->x, y-w->y, button)) {
				if (doraise) w->raise();
				return true;
			}
		}
		else if (w->transient) {
			handled |= w->mouseDownOutside(button);
		}

		++i;
	}

	mouseChild = NULL;
	if (last != NULL && doraise) last->raise();
	return handled;
}

bool Window::mouseUp(int x, int y, MouseButton button)
{
	if (mouseChild == NULL) return false;
	return mouseChild->mouseUp(x-mouseChild->x, y-mouseChild->y, button);
}

bool Window::mouseClicked(int x, int y, MouseButton button)
{
	if (mouseChild == NULL) return false;
	return mouseChild->mouseClicked(x-mouseChild->x, y-mouseChild->y, button);
}

bool Window::mouseDoubleClicked(int x, int y, MouseButton button)
{
	if (mouseChild == NULL) return false;
	return mouseChild->mouseDoubleClicked(x-mouseChild->x, y-mouseChild->y, button);
}

bool Window::mouseWheel(int x, int y, int wheel)
{
    for(const auto& win1 : children)
    {
        if(win1->hasFocus())
        {
            for(const auto& win2 : win1->children)
            {
                if(dynamic_cast<WindowInWindow*>(win2))
                {
                    const auto xMin = win1->x + win2->x;
                    const auto yMin = win1->y + win2->y;
                    const auto xMax = xMin + win2->width - 1;
                    const auto yMax = yMin + win2->height - 1;

                    if(x >= xMin && x <= xMax && y >= yMin && y <= yMax)
                    {
                        return win2->mouseWheel(x, y, wheel);
                    }
                }
            }
        }
    }

	if (mouseChild == NULL) return false;
	return mouseChild->mouseWheel(x, y, wheel);
}

bool BorderedWindow::mouseDown(int x, int y, MouseButton button)
{
	mouseChild = NULL;
	if (x > width-border_right || y > height-border_bottom) return false;
	x -= border_left; y -= border_top;
	if (x < 0 || y < 0) return false;
	return Window::mouseDown(x,y,button);
}

bool BorderedWindow::mouseUp(int x, int y, MouseButton button) {
	if (mouseChild == NULL && (x > width-border_right || y > height-border_bottom)) return false;
	x -= border_left; y -= border_top;
    if (mouseChild == NULL && (x < 0 || y < 0)) return false;
	return Window::mouseUp(x,y,button);
}

bool BorderedWindow::mouseMoved(int x, int y)
{
	if (x > width-border_right || y > height-border_bottom) return false;
	x -= border_left; y -= border_top;
	if (x < 0 || y < 0) return false;
	return Window::mouseMoved(x,y);
}

bool BorderedWindow::mouseDragged(int x, int y, MouseButton button)
{
	if (mouseChild == NULL && (x > width-border_right || y > height-border_bottom)) return false;
	x -= border_left; y -= border_top;
    if (mouseChild == NULL && (x < 0 || y < 0)) return false;
	return Window::mouseDragged(x,y,button);
}

void ToplevelWindow::paint(Drawable &d) const
{
    // window frame (outer)
    d.setColor(DefaultTheme.WindowFrame);
    d.drawRect(0, 0, width, height);

    // active border, only what is visible around the inner area
    d.setColor(DefaultTheme.ActiveTitleBar);
    d.fillRect(1, 1, width - 2, 3);
    d.fillRect(1, height - 4, width - 2, 3);
    d.fillRect(1, 4, 4, height - 8);
    d.fillRect(width - 5, 4, 4, height - 8);

    // window frame (inner)
    d.setColor(DefaultTheme.ApplicationWorkspace);
    d.fillRect(5, 4, width - 10, height - 8);

    // title bar background
    d.setColor(DefaultTheme.WindowFrame);
    d.fillRect(6, 5, width - 6 - 6, 19);

    // system menu (hardcoded)
    d.setColor(0xFFC0C7C8);
    d.fillRect(6, 5, 18, 18);
    d.setColor(0xFF87888F);
    d.fillRect(9, 13, 13, 3);
    d.setColor(DefaultTheme.WindowFrame);
    d.fillRect(8, 12, 13, 3);
    d.setColor(0xFFFFFFFF);
    d.fillRect(9, 13, 11, 1);

    bool active = hasFocus();

    // FIX: "has focus" is defined as "being at the back of the child list".
    //      Transient windows such as menus will steal focus, but we don't
    //      want the title to flash inactive every time a menu comes up.
    //      Avoid that by searching backwards past transient windows above
    //      us to check if we'd be at the top anyway without the transient windows.
    if (!active) {
        auto i = parent->children.rbegin();
        while (i != parent->children.rend()) {
            Window *w = *i;

            if (w->transient) {
                i++;
            }
            else if (w == this) {
                active = true;
                break;
            }
            else {
                break;
            }
        }
    }

    // title
    d.setColor(active ? DefaultTheme.ActiveTitleBar : DefaultTheme.InactiveTitleBar);
    d.fillRect(25, 5, width - 25 - 6, 18);
    const Font* titleFont = Font::getFont("title");
    const auto titleW = width - (25 + 6);
    const auto titleX = 25 + (titleW / 2 - titleFont->getWidth(title) / 2);
    d.setFont(titleFont);
    d.setColor(active ? readableColor(DefaultTheme.ActiveTitleBarText,DefaultTheme.ActiveTitleBar,min_contrast)
                      : readableColor(DefaultTheme.InactiveTitleBarText,DefaultTheme.InactiveTitleBar,min_contrast));
    d.drawText(titleX, 5 + (18 - titleFont->getHeight()) / 2 + titleFont->getAscent(), title, false, 0);
}

void Input::posToEnd(void) {
	pos = (GUI::Size)text.size();
	checkOffset();
}

void Input::paint(Drawable &d) const
{
	d.clear(CurrentTheme.EditableBackground);

	d.setColor(CurrentTheme.Shadow3D);
	d.drawLine(0,0,width-2,0);
	d.drawLine(0,0,0,height-2);

	d.setColor(CurrentTheme.Background);
	d.drawLine(1,height-2,width-2,height-2);
	d.drawLine(width-2,1,width-2,height-2);

	d.setColor(CurrentTheme.TextColor);
	d.drawLine(1,1,width-3,1);
	d.drawLine(1,1,1,height-3);

	const Font *f = font;
	d.setFont(f);

	const int pad = padding();
	Drawable d1(d,3,pad,width-6,height-2*pad);
	Drawable dr(d1,(multi?0:-offset),(multi?-offset:0),width-6+(multi?0:offset),height-2*pad+(multi?offset:0));

	const Size start = imin(start_sel, end_sel), end = imax(start_sel, end_sel);
	dr.drawText(0,f->getAscent()+1,text,multi,0,start);

	int sx = dr.getX(), sy = dr.getY();
	dr.drawText(text, multi, start, end-start);
	int ex = dr.getX(), ey = dr.getY();

	if (sx != ex || sy != ey) {
		dr.setColor(CurrentTheme.SelectionBackground);
		if (sy == ey) dr.fillRect(sx,sy-f->getAscent(),ex-sx,f->getHeight()+1);
		else {
			dr.fillRect(sx, sy-f->getAscent(),		width-sx+offset, f->getHeight()	);
			dr.fillRect(0,  sy-f->getAscent()+f->getHeight(), width+offset,    ey-sy-f->getHeight());
			dr.fillRect(0,  ey-f->getAscent(),		ex,	      f->getHeight()	);
		}
		dr.setColor(CurrentTheme.SelectionForeground);
		dr.drawText(sx, sy, text, multi, start, end-start);
	}

	dr.setColor(CurrentTheme.TextColor);

	dr.drawText(text, multi, end);

	if (blink && hasFocus()) {
		if (insert) dr.drawLine(posx,posy,posx,posy+f->getHeight()+1);
		else dr.fillRect(posx,posy,pos<text.size()?f->getWidth(text,pos,nextPos(pos)-pos):f->getWidth(),f->getHeight()+1);
	}
}

Size Input::findPos(int x, int y) {
	const Font *f = font;
	if (multi) y += offset;
	else x += offset;
	y = (y-4) / f->getHeight();
	int line = 0;
	Size pos = 0;
	while (line < y && pos < text.size()) if (f->toSpecial(text[pos++]) == Font::LF) line++;
	Drawable d(width-6,1);
	d.setFont(f);
	Size prev = pos>0?pos-1:0;
	while (pos <= text.size() && d.getY() == 0 && x > d.getX()) {
		const Size n = pos<text.size()?f->charLength(text,pos):1;
		d.drawText(text, multi, pos, n);
		prev = pos;
		pos += n;
	}
	return prev;
}

bool Input::mouseDown(int x, int y, MouseButton button)
{
	if (button == Left || (button == Middle && start_sel == end_sel)) {
		end_sel = start_sel = pos = findPos(x,y);
		blink = true;
		checkOffset();
	}
	if (button == Middle) keyDown(Key(0,Key::Insert,true,false,false,false));
	return true;
}

bool Input::mouseDragged(int x, int y, MouseButton button)
{
	if (button == Left) {
		end_sel = pos = findPos(x,y);
		blink = true;
		checkOffset();
	}
	return true;
}

bool Input::keyDown(const Key &key)
{
	const Font *f = font;
	switch (key.special) {
		case Key::None:
			if (key.ctrl) {
				switch (key.character) {
					case 1:
					case 'a':
					case 'A':
						if (key.shift) {
							start_sel = end_sel = pos;
						} else {
							start_sel = 0;
							pos = end_sel = (Size)text.size();
						}
						break;
					case 24:
					case 'x':
					case 'X':
						cutSelection();
						break;
					case 3:
					case 'c':
					case 'C':
						copySelection();
						break;
					case 22:
					case 'v':
					case 'V':
						pasteSelection();
						break;
					default: printf("Ctrl-0x%x\n",key.character); break;
				}
				break;
			}
			if (start_sel != end_sel) clearSelection();
			if (insert || pos >= text.size() ) text.insert(text.begin()+int(pos++),key.character);
			else text[pos++] = key.character;
			break;
		case Key::Left:
			pos = prevPos(pos);
			break;
		case Key::Right:
			pos = nextPos(pos);
			break;
		case Key::Down:
			if (multi) pos = findPos(posx+3, posy-offset+f->getHeight()+4);
			else return false;
			break;
		case Key::Up:
			if (multi) pos = findPos(posx+3, posy-offset-f->getHeight()+4);
			else return false;
			break;
		case Key::Home:
			if (multi) {
				while (pos > 0 && f->toSpecial(text[pos-1]) != Font::LF) pos--;
			} else pos = 0;
			break;
		case Key::End:
			if (multi) {
				while (pos < text.size() && f->toSpecial(text[pos]) != Font::LF) pos++;
			} else pos = (Size)text.size();
			break;
		case Key::Backspace:
			if (!key.shift && start_sel != end_sel) clearSelection();
			else if (pos > 0) {
				const Size old = pos;
				pos = prevPos(pos);
				text.erase(text.begin()+int(pos),text.begin()+int(old));
				if (start_sel > pos) start_sel = pos;
				if (end_sel > pos) end_sel = pos;
			}
			break;
		case Key::Delete:
			if (key.shift) cutSelection();
			else if (start_sel != end_sel) clearSelection();
			else if (pos < text.size()) text.erase(text.begin()+int(pos),text.begin()+int(nextPos(pos)));
			break;
		case Key::Insert:
			if (key.ctrl) copySelection();
			else if (key.shift) pasteSelection();
			else insert = !insert;
			break;
		case Key::Enter:
			if (multi) {
				if (start_sel != end_sel) clearSelection();
				if (insert || pos >= text.size() ) text.insert(text.begin()+int(pos++),f->fromSpecial(Font::LF));
				else text[pos++] = f->fromSpecial(Font::LF);
			} else executeAction(text);
			break;
		case Key::Tab:
			if (multi && enable_tab_input) {
				if (start_sel != end_sel) clearSelection();
				if (insert || pos >= text.size() ) text.insert(text.begin()+int(pos++),f->fromSpecial(Font::Tab));
				else text[pos++] = f->fromSpecial(Font::Tab);
			} else return false;
			break;
		default:
			return false;
	}
	if (!key.ctrl) {
		if (!key.shift || key.special == Key::None) start_sel = end_sel = pos;
		else end_sel = pos;
	}
	checkOffset();
	blink = true;
	return true;
}

void BorderedWindow::paintAll(Drawable &d) const
{
	this->paint(d);
	Drawable dchild(d,border_left,border_top,width-border_left-border_right,height-border_top-border_bottom);
	for (std::list<Window *>::const_iterator i = children.begin(); i != children.end(); ++i) {
		Window *child = *i;
		if (child->isVisible()) {
			Drawable cd(dchild,child->getX(),child->getY(),child->getWidth(),child->getHeight());
			child->paintAll(cd);
		}
	}
}

void Button::paint(Drawable& d) const
{
    // Windows 3.1 pixel perfect button style
#define WIN31_STYLE 1
#define WIN31_STYLE_DEBUG 0
#if WIN31_STYLE
#if WIN31_STYLE_DEBUG
    d.setColor(0xFFFF00FF);
    d.fillRect(0, 0, width, height);
#endif
    const auto w = width;
    const auto h = height;

    if(hasFocus())
    {
        d.setColor(CurrentTheme.ButtonBorder);
        d.fillRect(0, 1, 2, h - 2);     // L
        d.fillRect(1, 0, w - 2, 2);     // T
        d.fillRect(w - 2, 1, 2, h - 2); // R
        d.fillRect(1, h - 2, w - 2, 2); // B

        if(pressed)
        {
            d.setColor(CurrentTheme.ButtonBevel2);
            d.drawLine(2, 2, 2, h - 3); // L
            d.drawLine(3, 2, w - 3, 2); // T
            d.setColor(CurrentTheme.ButtonFiller);
            d.fillRect(3, 3, w - 5, h - 5);
        }
        else
        {
            d.setColor(CurrentTheme.ButtonBevel1);
            d.drawLine(2, 2, 2, h - 4); // L
            d.drawLine(3, 2, 3, h - 5); // L
            d.drawLine(4, 2, w - 4, 2); // T
            d.drawLine(4, 3, w - 5, 3); // T
            d.setColor(CurrentTheme.ButtonBevel2);
            d.drawLine(w - 4, 3, w - 4, h - 3); // R
            d.drawLine(w - 3, 2, w - 3, h - 3); // R
            d.drawLine(3, h - 4, w - 5, h - 4); // B
            d.drawLine(2, h - 3, w - 5, h - 3); // B
            d.setColor(CurrentTheme.ButtonFiller);
            d.fillRect(4, 4, w - 8, h - 8);
        }
    }
    else
    {
        d.setColor(CurrentTheme.ButtonBorder);
        d.drawLine(0, 1, 0, h - 2);         // L
        d.drawLine(1, 0, w - 2, 0);         // T
        d.drawLine(w - 1, 1, w - 1, h - 2); // R
        d.drawLine(1, h - 1, w - 2, h - 1); // B
        d.setColor(CurrentTheme.ButtonBevel1);
        d.drawLine(1, 1, 1, h - 3); // L
        d.drawLine(2, 1, 2, h - 4); // L
        d.drawLine(3, 1, w - 3, 1); // T
        d.drawLine(3, 2, w - 4, 2); // T
        d.setColor(CurrentTheme.ButtonBevel2);
        d.drawLine(w - 2, 1, w - 2, h - 2); // R
        d.drawLine(w - 3, 2, w - 3, h - 2); // R
        d.drawLine(2, h - 3, w - 4, h - 3); // B
        d.drawLine(1, h - 2, w - 4, h - 2); // B
        d.setColor(CurrentTheme.ButtonFiller);
        d.fillRect(3, 3, w - 6, h - 6);
    }
 // TODO delete old style once satisfied
 #else
	int offset = -1;

	if (hasFocus()) {
		offset = 0;
		d.setColor(CurrentTheme.Border);
		d.drawLine(0,0,width,0);
		d.drawLine(0,0,0,height);

		d.drawLine(0,height-1,width,height-1);
		d.drawLine(width-1,0,width-1,height);
	}

	d.setColor(CurrentTheme.Background);
	d.fillRect(2,2,width-4,height-4);

	if (pressed) {
		d.setColor(CurrentTheme.Shadow3D);

		d.drawLine(1+offset,1+offset,width-2-offset,1+offset);
		d.drawLine(1+offset,1+offset,1+offset,height-2-offset);
	} else {
		d.setColor(CurrentTheme.Background);

		d.drawLine(1+offset,1+offset,width-3-offset,1+offset);
		d.drawLine(1+offset,1+offset,1+offset,height-3-offset);

		d.setColor(CurrentTheme.Light3D);

		d.drawLine(2+offset,2+offset,width-4-offset,2+offset);
		d.drawLine(2+offset,2+offset,2+offset,height-4-offset);

		d.setColor(CurrentTheme.Shadow3D);

		d.drawLine(2+offset,height-3-offset,width-2-offset,height-3-offset);
		d.drawLine(width-3-offset,2+offset,width-3-offset,height-2-offset);

		d.setColor(CurrentTheme.Border);

		d.drawLine(width-2-offset,1+offset,width-2-offset,height-2-offset);
		d.drawLine(1+offset,height-2-offset,width-2-offset,height-2-offset);
    }
#endif
}

bool Checkbox::keyDown(const Key &key)
{
	switch (key.special) {
		case Key::None:
			if (key.character != ' ') return false;
		case Key::Enter:
			break;
		default: return false;
	}
	mouseDown(0,0,Left);
	return true;
}

bool Checkbox::keyUp(const Key &key)
{
	if (key.ctrl || key.alt || key.windows || (key.character != ' ' && key.special != Key::Enter)) return false;
	mouseUp(0,0,Left);
	mouseClicked(0,0,Left);
	return true;
}

void Checkbox::paint(Drawable &d) const
{
	d.setColor(CurrentTheme.Background);
	d.fillRect(2,(height/2)-7,14,14);

	d.setColor(CurrentTheme.Shadow3D);
	d.drawLine(2,(height/2)-7,13,(height/2)-7);
	d.drawLine(2,(height/2)-7,2,(height/2)+5);

	d.setColor(CurrentTheme.Light3D);
	d.drawLine(2,(height/2)+5,14,(height/2)+5);
	d.drawLine(14,(height/2)-7,14,(height/2)+5);

	if (!pressed) {
		d.setColor(CurrentTheme.EditableBackground);
		d.fillRect(4,(height/2)-5,9,9);
	}

	d.setColor(CurrentTheme.Border);
	d.drawLine(3,(height/2)-6,12,(height/2)-6);
	d.drawLine(3,(height/2)-6,3,(height/2)+4);

	if (hasFocus()) {
		d.setColor(WindowTextColor());
		d.drawDotRect(1,(height/2)-8,14,14);
	}

	if (checked) {
		d.setColor(CurrentTheme.TextColor);
		d.drawLine(5,(height/2)-2,7,(height/2)  );
		d.drawLine(11,(height/2)-4);
		d.drawLine(5,(height/2)-1,7,(height/2)+1);
		d.drawLine(11,(height/2)-3);
		d.drawLine(5,(height/2)  ,7,(height/2)+2);
		d.drawLine(11,(height/2)-2);
	}
}

Radiobox::Radiobox(Window *parent, int x, int y, int w, int h) : BorderedWindow(parent,x,y,w,h,16,0,0,0), ActionEventSource("GUI::Radiobox"), checked(0), pressed(0)
{
}

bool Radiobox::keyDown(const Key &key)
{
	switch (key.special) {
	case Key::None:
		if (key.character != ' ') return false;
	case Key::Enter:
		break;
	default: return false;
	}
	mouseDown(0,0,Left);
	return true;
}

bool Radiobox::keyUp(const Key &key)
{
	if (key.ctrl || key.alt || key.windows || (key.character != ' ' && key.special != Key::Enter)) return false;
	mouseUp(0,0,Left);
	mouseClicked(0,0,Left);
	return true;
}

void Radiobox::paint(Drawable &d) const
{
	d.setColor(CurrentTheme.Light3D);
	d.drawLine(6,(height/2)+6,9,(height/2)+6);
	d.drawLine(4,(height/2)+5,11,(height/2)+5);
	d.drawLine(13,(height/2)-1,13,(height/2)+2);
	d.drawLine(12,(height/2)-2,12,(height/2)+4);

	d.setColor(CurrentTheme.Background);
	d.drawLine(6,(height/2)+5,9,(height/2)+5);
	d.drawLine(4,(height/2)+4,11,(height/2)+4);
	d.drawLine(12,(height/2)-1,12,(height/2)+2);
	d.drawLine(11,(height/2)-2,11,(height/2)+4);

	d.setColor(CurrentTheme.Shadow3D);
	d.drawLine(6,(height/2)-5,9,(height/2)-5);
	d.drawLine(4,(height/2)-4,11,(height/2)-4);
	d.drawLine(2,(height/2)-1,2,(height/2)+2);
	d.drawLine(3,(height/2)-3,3,(height/2)+4);

	d.setColor(CurrentTheme.Border);
	d.drawLine(6,(height/2)-4,9,(height/2)-4);
	d.drawLine(4,(height/2)-3,11,(height/2)-3);
	d.drawLine(3,(height/2)-1,3,(height/2)+2);
	d.drawLine(4,(height/2)-3,4,(height/2)+3);

	d.setColor(pressed ? CurrentTheme.Background : CurrentTheme.EditableBackground); // do not omit this draw, doing so makes the radio button look a little crappy
	d.fillRect(5,(height/2)-2,6,6);
	d.fillRect(4,(height/2)-1,8,4);
	d.fillRect(6,(height/2)-3,4,8);

	if (hasFocus()) {
		d.setColor(WindowTextColor());
		d.drawDotRect(1,(height/2)-6,13,13);
	}

	if (checked) {
		d.setColor(CurrentTheme.TextColor);
		d.fillRect(6,(height/2),4,2);
		d.fillRect(7,(height/2)-1,2,4);
	}
}

bool Menu::mouseDragged(int x, int y, MouseButton button)
{
	(void)button;//UNUSED

	if (!visible) return false;

	Menubar *bar = dynamic_cast<Menubar*>(realparent);
	if (bar != NULL && bar->switchMenu(x+getX(),y+getY())) return true;

	if (x >= 0 && x < width && y >= 0 && y < height)
		firstMouseUp = false;

	selectItem(x,y);
	return true;
}

void Menu::paint(Drawable &d) const
{
	d.clear(DefaultTheme.MenuBar);

	d.setColor(CurrentTheme.Border); // TODO
	d.drawRect(0,0,width,height);

	d.setFont(Font::getFont("menu"));
	const int asc = Font::getFont("menu")->getAscent()+1;
	const int height = Font::getFont("menu")->getHeight()+2;
	int x = 1,cwidth = width-1-x;
	int y = asc+1;
	int index = 0;
	unsigned int coli = 0;

	if (coli < colx.size()) {
		x = colx[coli++];
		cwidth = width-1-x;
		if (coli < colx.size()) {
			cwidth = colx[coli] - x;
		}
	}

	for (std::vector<String>::const_iterator i = items.begin(); i != items.end(); ++i) {
		if ((*i).empty()) {
			d.setColor(Color::Black); // TODO
			d.drawLine(x,y-asc+3,cwidth,y-asc+3);
			y += 3+1+3;
		} else if (*i == "|") {
			y = asc+1;
			if (coli < colx.size()) {
				x = colx[coli++];
				cwidth = width-1-x;
				if (coli < colx.size()) {
					cwidth = colx[coli] - x;
				}

				d.setColor(Color::Black); // TODO
				d.drawLine(x-1,1,x-1,this->height-2);
			}
		} else {
			if (index == selected && hasFocus()) {
				d.setColor(DefaultTheme.Highlight);
				d.fillRect(x,y-asc,cwidth,height);
				d.setColor(readableColor(DefaultTheme.HighlightedText,DefaultTheme.Highlight,min_contrast));
			} else {
				d.setColor(readableColor(DefaultTheme.MenuText,DefaultTheme.MenuBar,min_contrast));
			}
			d.drawText(x+7,y,(*i),false,0);
			y += height;
		}
		index++;
	}
}

void Menubar::paint(Drawable &d) const
{
	const Font *f = Font::getFont("menu");

	d.setColor(DefaultTheme.MenuBar);
	d.fillRect(0, 0, width, height - 1);

	d.setColor(Color::Black);
	d.gotoXY(0,height-1);
	d.drawLine(width,height-1);

	int index = 0, x = 0;
	d.setFont(f);
	d.gotoXY(x,f->getAscent()+2);
	for (std::vector<Menu*>::const_iterator i = menus.begin(); i != menus.end(); ++i, ++index) {
		const int w = f->getWidth((*i)->getName());
		if (index == selected && (*i)->isVisible()) {
			d.setColor(DefaultTheme.Highlight);
			d.fillRect(x,0,w+14,height-1);
			d.setColor(readableColor(DefaultTheme.HighlightedText,DefaultTheme.Highlight,min_contrast));
		} else {
			d.setColor(readableColor(DefaultTheme.MenuText,DefaultTheme.MenuBar,min_contrast));
		}
		d.gotoXY(x+7,f->getAscent()+2);
		d.drawText((*i)->getName(),false);
		x += w+14;
	}
}

void DropDown::paint(Drawable &d) const
{
	const int bw = 17, bx = width-bw;

	d.clear(CurrentTheme.EditableBackground);
	d.setColor(Color::Black);
	d.drawRect(0,0,width,height);
	d.drawRect(bx,0,bw,height);

	/* the button, in the same style as those of a scroll bar */
	const bool pressed = list != NULL && list->isVisible() && list->held && !list->entered;
	d.setColor(CurrentTheme.ButtonFiller);
	d.fillRect(bx+1,1,bw-2,height-2);
	if (pressed) {
		d.setColor(CurrentTheme.Shadow3D);
		d.drawLine(bx+1,1,width-2,1);
		d.drawLine(bx+1,1,bx+1,height-2);
	}
	else {
		d.setColor(CurrentTheme.Light3D);
		d.drawLine(bx+1,1,width-3,1);
		d.drawLine(bx+1,1,bx+1,height-3);
		d.setColor(CurrentTheme.Shadow3D);
		d.drawLine(bx+1,height-2,width-2,height-2);
		d.drawLine(width-2,1,width-2,height-2);
		d.drawLine(bx+2,height-3,width-2,height-3);
		d.drawLine(width-3,2,width-3,height-3);
	}

	/* the arrow of Windows 3.1, 7x9 pixels */
	const int ax = bx+(bw-7)/2+(pressed?1:0), ay = (height-9)/2+(pressed?1:0);
	d.setColor(Color::Black);
	d.fillRect(ax+2,ay,3,3);
	for (int i = 0; i < 4; i++) d.drawLine(ax+i,ay+3+i,ax+6-i,ay+3+i);
	d.drawLine(ax,ay+8,ax+6,ay+8);

	const Font *f = Font::getFont("default");
	const bool focus = hasFocus();
	if (focus) {
		d.setColor(DefaultTheme.Highlight);
		d.fillRect(3,3,bx-6,height-6);
	}
	if (selected >= 0 && selected < (int)items.size()) {
		Drawable dt(d,3,3,bx-6,height-6);
		dt.setFont(f);
		dt.setColor(focus ? readableColor(DefaultTheme.HighlightedText,DefaultTheme.Highlight,min_contrast) : CurrentTheme.TextColor);
		dt.drawText(2,(height-6-f->getHeight())/2+f->getAscent(),items[(unsigned int)selected],false,0);
	}
}

void DropDown::openList(bool by_mouse)
{
	if (items.empty()) return;
	if (list == NULL) list = new DropDownList(this);
	list->open(by_mouse);
}

void DropDown::changeSelected(int index)
{
	if (index < 0 || index == selected) return;
	setSelected(index);
	executeAction(items[(unsigned int)index]);
}

int DropDown::findItem(int current, const Key &key, int page) const
{
	const int count = (int)items.size();

	if (count == 0 || key.ctrl || key.alt || key.windows) return -1;
	switch (key.special) {
		case Key::Up:
		case Key::Left:
			return imax(current-1,0);
		case Key::Down:
		case Key::Right:
			return imin(current+1,count-1);
		case Key::PageUp:
			return imax(current-page,0);
		case Key::PageDown:
			return imin(imax(current,0)+page,count-1);
		case Key::Home:
			return 0;
		case Key::End:
			return count-1;
		case Key::None:
			break;
		default:
			return -1;
	}

	/* the next item that starts with this character */
	if (key.character <= ' ') return -1;
	for (int i = 1; i <= count; i++) {
		const int n = (current+i) % count;
		const String &s = items[(unsigned int)n];
		if (s.size() > 0 && s[0] < 128 && key.character < 128 && toupper((int)s[0]) == toupper((int)key.character)) return n;
	}
	return imax(current,0);
}

bool DropDown::mouseDown(int x, int y, MouseButton button)
{
	(void)x;//UNUSED
	(void)y;//UNUSED

	if (button != Left) return false;
	/* this click has just closed the list */
	if (list != NULL && list->closed_outside && list->closed_time == Timer::now()) return true;
	openList(true);
	return true;
}

bool DropDown::keyDown(const Key &key)
{
	if (key.special == Key::F4 || (key.alt && (key.special == Key::Down || key.special == Key::Up))) {
		openList(false);
		return true;
	}
	const int n = findItem(selected,key,DropDownList::max_items-1);
	if (n < 0) return false;
	changeSelected(n);
	return true;
}

DropDownList::DropDownList(DropDown *owner) :
	TransientWindow(owner,0,0,1,1), owner(owner), view(new WindowInWindow(this,0,0,1,1)), content(new Items(view,this)),
	current(-1), rows(1), autoscroll(0), held(false), entered(false), scrollbar(false), closed_time(0), closed_outside(false)
{
	tabbable = false;
	TransientWindow::setVisible(false);
	view->enableBorder(true);
}

DropDownList::~DropDownList()
{
	Timer::remove(this);
	owner->list = NULL;
}

void DropDownList::Items::paint(Drawable &d) const
{
	const Font *f = Font::getFont("default");
	const int h = itemHeight();

	d.clear(CurrentTheme.EditableBackground);
	d.setFont(f);
	for (int i = 0; i < (int)list->owner->items.size(); i++) {
		if (i == list->current) {
			d.setColor(DefaultTheme.Highlight);
			d.fillRect(0,i*h,width,h);
			d.setColor(readableColor(DefaultTheme.HighlightedText,DefaultTheme.Highlight,min_contrast));
		}
		else d.setColor(CurrentTheme.TextColor);
		d.drawText(4,i*h+f->getAscent(),list->owner->items[(unsigned int)i],false,0);
	}
}

int DropDownList::itemAt(int y) const
{
	const int i = (y-1+view->scroll_pos_y)/itemHeight();
	return imax(0,imin(i,(int)owner->items.size()-1));
}

bool DropDownList::inItems(int x, int y) const
{
	return x >= 0 && x < width-(view->vscroll?view->vscroll_display_width:0) && y >= 1 && y < height-1;
}

void DropDownList::highlight(int index)
{
	const int h = itemHeight();

	current = index;
	if (index >= 0) {
		if (view->scroll_pos_y > index*h) view->scroll_pos_y = index*h;
		if (view->scroll_pos_y < (index+1-rows)*h) view->scroll_pos_y = (index+1-rows)*h;
	}
	setDirty();
}

void DropDownList::scrollToItem()
{
	const int h = itemHeight();

	view->scroll_pos_y = ((view->scroll_pos_y+h/2)/h)*h;
	setDirty();
}

void DropDownList::open(bool by_mouse)
{
	const int h = itemHeight();
	const int count = (int)owner->items.size();
	const int top = owner->getScreenY();
	const int above = top, below = parent->getHeight()-(top+owner->getHeight());

	/* below the field, or above it if there is more space */
	rows = imin(count,max_items);
	const bool up = rows*h+1 > below && above > below;
	rows = imax(1,imin(rows,((up?above:below)-1)/h));

	const int w = owner->getWidth();
	const bool scroll = rows < count;
	resize(w,rows*h+2);
	view->scroll_pos_y = 0;
	content->resize(w-1-(scroll?view->vscroll_display_width:1),count*h);
	view->enableScrollBars(false,scroll);
	view->resize(w,rows*h+2);
	/* the borders overlap */
	move(0,up?1-height:owner->getHeight()-1);

	held = by_mouse;
	entered = scrollbar = closed_outside = false;
	highlight(owner->selected);
	setVisible(true);
}

void DropDownList::close(bool accept)
{
	setVisible(false);
	if (accept) owner->changeSelected(current);
}

void DropDownList::setVisible(bool v)
{
	autoscroll = 0;
	Timer::remove(this);
	TransientWindow::setVisible(v);
	if (v) parent->mouseChild = this;
}

bool DropDownList::mouseDown(int x, int y, MouseButton button)
{
	if (!visible) return false;
	if (button == WheelUp || button == WheelDown) {
		view->scroll_pos_y = imax(0,imin(view->scroll_pos_y+(button == WheelUp?-3:3)*itemHeight(),view->scroll_pos_h));
		setDirty();
	}
	else if (button == Left) {
		held = false;
		if (inItems(x,y)) {
			entered = true;
			highlight(itemAt(y));
		}
		else if (view->vscroll && x >= width-view->vscroll_display_width) {
			scrollbar = true;
			view->mouseDown(x,y,button);
			if (view->vscroll_dragging) scrollToItem();
		}
	}
	return true;
}

bool DropDownList::mouseDragged(int x, int y, MouseButton button)
{
	if (!visible) return false;
	if (scrollbar) {
		view->mouseDragged(x,y,button);
		if (view->vscroll_dragging) scrollToItem();
		return true;
	}
	if (button != Left) return true;
	if (inItems(x,y)) entered = true;
	if (!entered) return true;

	const int dir = y < 1 ? -1 : (y >= height-1 ? 1 : 0);
	if (dir == 0) highlight(itemAt(y));
	if (dir != autoscroll) {
		Timer::remove(this);
		if (dir != 0) Timer::add(this,scroll_time);
		autoscroll = dir;
	}
	return true;
}

Ticks DropDownList::timerExpired(Ticks time)
{
	(void)time;//UNUSED
	if (!visible || autoscroll == 0) return 0;
	highlight(imax(0,imin(current+autoscroll,(int)owner->items.size()-1)));
	return scroll_time;
}

bool DropDownList::mouseUp(int x, int y, MouseButton button)
{
	if (!visible) return false;
	if (scrollbar) {
		scrollbar = false;
		view->mouseUp(x,y,button);
		scrollToItem();
		return true;
	}
	if (button != Left) return true;

	autoscroll = 0;
	Timer::remove(this);
	held = false;
	if (entered && inItems(x,y)) {
		highlight(itemAt(y));
		close(true);
	}
	else if (entered) {
		/* released somewhere else: nothing was selected */
		entered = false;
		highlight(owner->selected);
	}
	setDirty();
	return true;
}

bool DropDownList::mouseDownOutside(MouseButton button)
{
	(void)button;//UNUSED
	if (visible) {
		close(false);
		closed_outside = true;
		closed_time = Timer::now();
	}
	/* the window below gets the click, too */
	return false;
}

bool DropDownList::keyDown(const Key &key)
{
	if (!visible) return false;
	if (key.special == Key::F4 || (key.alt && (key.special == Key::Down || key.special == Key::Up))) close(true);
	else if (key.special == Key::Tab) {
		close(true);
		raiseOwner();
		return parent->keyDown(key);
	}
	else {
		const int n = owner->findItem(current,key,imax(1,rows-1));
		if (n >= 0) highlight(n);
	}
	return true;
}

/* The list closes when the key is released, or else the window that has the focus next would get the release. */
bool DropDownList::keyUp(const Key &key)
{
	if (!visible) return false;
	if (key.special == Key::Enter) close(true);
	else if (key.special == Key::Escape) close(false);
	return true;
}

bool Button::keyDown(const Key &key)
{
	switch (key.special) {
		case Key::None:
			if (key.character != ' ') return false;
		case Key::Enter:
			break;
		default: return false;
	}
	mouseDown(0,0,Left);
	return true;
}

bool Button::keyUp(const Key &key)
{
	if (key.ctrl || key.alt || key.windows || (key.character != ' ' && key.special != Key::Enter)) return false;
	mouseUp(0,0,Left);
	mouseClicked(0,0,Left);
	return true;
}

void Frame::paint(Drawable &d) const {
	const Font *f = Font::getFont("default");
	const int top = (label.empty()?1:f->getAscent()/2+1);

	d.setColor(CurrentTheme.Shadow3D);
	d.drawLine(1,height-2,1,top);
	d.drawLine(8,top);
	d.drawLine((label.empty()?8:f->getWidth(label)+14),top,width-2,top);
	d.drawLine(2,height-3,width-3,height-3);
	d.drawLine(width-3,top+1);
	
	d.setColor(CurrentTheme.Light3D);
	d.drawLine(2,height-3,2,top+1);
	d.drawLine(8,top+1);
	d.drawLine((label.empty()?8:f->getWidth(label)+14),top+1,width-3,top+1);
	d.drawLine(2,height-2,width-2,height-2);
	d.drawLine(width-2,top+1);

	d.setColor(WindowTextColor());
	d.setFont(f);
	d.drawText(11,f->getAscent()+1,label,false,0);
}

Screen *Window::getScreen() { return (parent == NULL?dynamic_cast<Screen*>(this):parent->getScreen()); }

Screen::Screen(unsigned int width, unsigned int height) :
	Window(),
	buffer(new Drawable((int)width, (int)height)),
    buffer_i_alloc(true)
{
	this->width = (int)width;
	this->height = (int)height;
}

Screen::Screen(Drawable *d) :
	Window(),
	buffer(d),
    buffer_i_alloc(true) /* our primary use is from ScreenSDL that calls new */
{
	this->width = d->getClipWidth();
	this->height = d->getClipHeight();
}

Screen::Screen(Size width, Size height, Drawable *d) :
	Window(),
	buffer(d),
	buffer_i_alloc(d != NULL)
{
	this->width = (int)width;
	this->height = (int)height;
}

Screen::~Screen()
{
    if (buffer_i_alloc) delete buffer;
}

void Screen::paint(Drawable &d) const
{
	d.clear(Color::Transparent);
}

unsigned int Screen::update(void *surface, unsigned int ticks)
{
    return 0; // FIXME
    (void)ticks;//UNUSED
	paintAll(*buffer);
	RGB *buf = (RGB*)buffer->buffer;
	for (y = 0; y < height; y++) {
		for (x = 0; x < width; x++, buf++) {
			RGB sval = surfaceToRGB(surface);
			RGB bval = *buf;
			unsigned int a = Color::A(bval);
			bval = ((((sval&Color::MagentaMask)*a+(bval&Color::MagentaMask)*(256-a))>>8)&Color::MagentaMask)
				| ((((sval&Color::GreenMask)*a+(bval&Color::GreenMask)*(256-a))>>8)&Color::GreenMask);
			rgbToSurface(bval, &surface);
		}
	}

	return Timer::next();
}

void Screen::move(int x, int y)
{
    (void)x;//UNUSED
    (void)y;//UNUSED
}

void Screen::resize(int w, int h)
{
    (void)w;//UNUSED
    (void)h;//UNUSED
}

#ifdef TESTING
static void test(Drawable &d) {
	const int width = d.getClipWidth();
	const int height = d.getClipHeight();

	d.clear(Color::rgba(0,0,255,128));

	d.setColor(Color::Black);
	for (int x = 0; x < width; x += 10) d.drawLine(x,0,x,height);
	for (int y = 0; y < height; y += 10) d.drawLine(0,y,width,y);

	d.setColor(Color::Red);
	for (int x = 10; x <= 130 ; x += 10) {
		d.drawLine(x,10,70,70);
		d.drawLine(x,130);
	}
	for (int y = 10; y <= 130 ; y += 10) {
		d.drawLine(10,y,70,70);
		d.drawLine(130,y);
	}

	d.setColor(Color::Yellow);
	d.fillRect(150,10,30,30);
	d.setColor(Color::Blue);
	d.drawRect(30,30);

	d.drawRect(150,60,30,30);
	d.setColor(Color::Yellow);
	d.fillRect(30,30);

	for (int x = 0; x <= 100 ; x += 10) {
		d.setColor(Color::rgba(0xff,0x00,0xff,(255*x/100)&255));
		d.fillRect(200+2*x,0,20,20);
	}

	d.setColor(Color::Yellow);
	d.fillCircle(210,60,40);
	d.setColor(Color::Blue);
	d.drawCircle(40);

	d.drawCircle(210,110,40);
	d.setColor(Color::Yellow);
	d.fillCircle(40);

	d.setColor(Color::rgba(0,0,255,128));
	d.fillRect(251,41,9,59);
	d.fillRect(251,41,59,9);
	d.fillRect(301,41,9,59);
	d.fillRect(291,91,19,9);
	d.fillRect(291,51,9,49);
	d.fillRect(261,51,39,9);
	d.fillRect(261,51,9,49);
	d.fillRect(261,91,29,9);
	d.fillRect(281,61,9,39);
	d.fillRect(271,61,19,9);
	d.fillRect(271,61,9,29);
	d.fillRect(241,41,9,59);
	d.fillRect(241,41,19,9);
	d.fillRect(241,91,19,9);
	d.setColor(Color::rgba(255,0,0,128));
	d.fill(255,64);

	d.setColor(Color::Green);
	Drawable(d,500,355,30,30).fillCircle(65);

	for (int i = 0; i <= 100; i += 10) {
		Drawable(d,25,155+i*3,420,30).drawDrawable(0,0,d,255*i/100);
	}

	d.setColor(Color::White);
	d.setFont(Font::getFont("VGA14"));
	d.drawText(270,110,"GUI:: Test Program\n");
	d.drawText("Still testing\tTable\n");
	d.drawText("More of...\tTable\n");
	d.drawText("Overwrite\rXXXXXXXXX\n");
	d.drawText("Fake int'l chars: O\b/e\b\"\n");
	d.drawText("Real ones: \211\222\234\345\246\321");
}
#else
static void test(Drawable &d) { (void)d; }
#endif


void ScreenRGB32le::paint(Drawable &d) const
{
	parent->paint(d);
	test(d);
}

static MouseButton SDL_to_GUI(const int button)
{
	switch (button) {
	case SDL_BUTTON_LEFT:      return GUI::Left;
	case SDL_BUTTON_RIGHT:     return GUI::Right;
	case SDL_BUTTON_MIDDLE:    return GUI::Middle;
#if !defined(C_SDL2)
	case SDL_BUTTON_WHEELUP:   return GUI::WheelUp;
	case SDL_BUTTON_WHEELDOWN: return GUI::WheelDown;
#endif /* !C_SDL2 */
	default: return GUI::NoButton;
	}
}

#if defined(C_SDL2)
static GUI::Char SDLSymToChar(const SDL_Keysym &key) {
    /* SDL will not uppercase the char for us with shift, etc. */
    /* Additionally we have to filter out non-char values */
    GUI::Char ret = key.scancode;
    bool is_shift = (key.mod & KMOD_SHIFT) > 0; /* True if Shift key is pressed */
    bool is_caps = (key.mod & KMOD_CAPS) > 0;   /* True if caps lock is enabled */
    bool is_num = (key.mod & KMOD_NUM) > 0; /* True if NumLock is enabled */
    if (key.sym < 0x40000000){ // key.sym of printable characters are < 0x40000000 except for those of Keypad 
        switch (ret) {
            case 45: // '-'
                ret = is_shift ? (GUI::Char)('_') : (GUI::Char)('-');
                break;
            case 46: // '='
                ret = is_shift ? (GUI::Char)('+') : (GUI::Char)('=');
                break;
            case 47: // '['
                ret = is_shift ? (GUI::Char)('{') : (GUI::Char)('[');
                break;
            case 48: // ']'
                ret = is_shift ? (GUI::Char)('}') : (GUI::Char)(']');
                break;
            case 49: // '\\'
                ret = is_shift ? (GUI::Char)('|') : (GUI::Char)('\\');
                break;
            //case 50: /* FIX_ME: Key with this scancode is not known. Please report if character is not correct */
            case 51: //';'
                ret = is_shift ? (GUI::Char)(':') : (GUI::Char)(';');
                break;
            case 52: //'\''
                ret = is_shift ? (GUI::Char)('"') : (GUI::Char)('\'');
                break;
            case 53: //'`'
                ret = is_shift ? (GUI::Char)('~') : (GUI::Char)('`');
                break;
            case 54: //','
                ret = is_shift ? (GUI::Char)('<') : (GUI::Char)(',');
                break;
            case 55: //'.'
                ret = is_shift ? (GUI::Char)('>') : (GUI::Char)('.');
                break;
            case 56: //'/'
                ret = is_shift ? (GUI::Char)('?') : (GUI::Char)('/');
                break;
            case 135: // Int'l 5
                ret = is_shift ? (GUI::Char)('_') : (GUI::Char)('\\');
                break;
            case 137: // JP Yen
                ret = is_shift ? (GUI::Char)('|') : (GUI::Char)('\\');
                break;
            case 30:
                ret = is_shift ? (GUI::Char)('!') : (GUI::Char)('1');
                break;
            case 31:
                ret = is_shift ? (GUI::Char)('@') : (GUI::Char)('2');
                break;
            case 32:
                ret = is_shift ? (GUI::Char)('#') : (GUI::Char)('3');
                break;
            case 33:
                ret = is_shift ? (GUI::Char)('$') : (GUI::Char)('4');
                break;
            case 34:
                ret = is_shift ? (GUI::Char)('%') : (GUI::Char)('5');
                break;
            case 35:
                ret = is_shift ? (GUI::Char)('^') : (GUI::Char)('6');
                break;
            case 36:
                ret = is_shift ? (GUI::Char)('&') : (GUI::Char)('7');
                break;
            case 37:
                ret = is_shift ? (GUI::Char)('*') : (GUI::Char)('8');
                break;
            case 38:
                ret = is_shift ? (GUI::Char)('(') : (GUI::Char)('9');
                break;
            case 39: //'0'
                ret = is_shift ? (GUI::Char)(')') : (GUI::Char)('0');
                break;
            default:
                if(ret == 50) LOG_MSG("gui_tk: scancode 0x50 sym=%x", key.sym);
                ret = (is_shift ^ is_caps) ? (GUI::Char)toupper((int)key.sym) : key.sym;
                break;
        }
    } else {
        switch(ret){
            case 53:
                ret = is_shift ? (GUI::Char)('~') : (GUI::Char)('`'); // Zenkaku/Hankaku
                break;
            case 84:
                ret = (GUI::Char)('/');
                break;
            case 85:
                ret = (GUI::Char)('*');
                break;
            case 86:
                ret = (GUI::Char)('-');
                break;
            case 87:
                ret = (GUI::Char)('+');
                break;
         // case 88: /* Kp enter */
            case 89:
                ret = (is_num && !is_shift) ? (GUI::Char)('1') : 0;
                break;
            case 90:
                ret = (is_num && !is_shift) ? (GUI::Char)('2') : 0;
                break;
            case 91:
                ret = (is_num && !is_shift) ? (GUI::Char)('3') : 0;
                break;
            case 92:
                ret = (is_num && !is_shift) ? (GUI::Char)('4') : 0;
                break;
            case 93:
                ret = (is_num && !is_shift) ? (GUI::Char)('5') : 0;
                break;
            case 94:
                ret = (is_num && !is_shift) ? (GUI::Char)('6') : 0;
                break;
            case 95:
                ret = (is_num && !is_shift) ? (GUI::Char)('7') : 0;
                break;
            case 96:
                ret = (is_num && !is_shift) ? (GUI::Char)('8') : 0;
                break;
            case 97:
                ret = (is_num && !is_shift) ? (GUI::Char)('9') : 0;
                break;
            case 98:
                ret = (is_num && !is_shift) ? (GUI::Char)('0') : 0;
                break;
            case 99:
                ret = (is_num && !is_shift) ? (GUI::Char)('.') : 0;
                break;
            default:
                ret = 0; // ignore all other keys as non-printable
            }
    }
    return ret;
}
#endif

#if defined(C_SDL2)
static const Key SDL_to_GUI(const SDL_Keysym &key)
#else
static const Key SDL_to_GUI(const SDL_keysym &key)
#endif
{
	GUI::Key::Special ksym = GUI::Key::None;
	switch (key.sym) {
#if !defined(C_SDL2) /* hack for SDL1 that fails to send char code for spacebar up event */
    case SDLK_SPACE:
    	return Key(' ', ksym,
    		(key.mod&KMOD_SHIFT)>0,
    		(key.mod&KMOD_CTRL)>0,
    		(key.mod&KMOD_ALT)>0,
    		(key.mod&KMOD_META)>0);
#endif
	case SDLK_ESCAPE: ksym = GUI::Key::Escape; break;
	case SDLK_BACKSPACE: ksym = GUI::Key::Backspace; break;
	case SDLK_TAB: ksym = GUI::Key::Tab; break;
	case SDLK_LEFT: ksym = GUI::Key::Left; break;
	case SDLK_RIGHT: ksym = GUI::Key::Right; break;
	case SDLK_UP: ksym = GUI::Key::Up; break;
	case SDLK_DOWN: ksym = GUI::Key::Down; break;
	case SDLK_HOME: ksym = GUI::Key::Home; break;
	case SDLK_END: ksym = GUI::Key::End; break;
	case SDLK_DELETE: ksym = GUI::Key::Delete; break;
	case SDLK_INSERT: ksym = GUI::Key::Insert; break;
	case SDLK_RETURN: ksym = GUI::Key::Enter; break;
    case SDLK_KP_ENTER: ksym = GUI::Key::Enter; break;
	case SDLK_MENU: ksym = GUI::Key::Menu; break;
	case SDLK_PAGEUP: ksym = GUI::Key::PageUp; break;
	case SDLK_PAGEDOWN: ksym = GUI::Key::PageDown; break;
#if !defined(C_SDL2)
	case SDLK_PRINT: ksym = GUI::Key::Print; break;
#endif
	case SDLK_PAUSE: ksym = GUI::Key::Pause; break;
#if !defined(C_SDL2)
	case SDLK_BREAK: ksym = GUI::Key::Break; break;
#endif
	case SDLK_CAPSLOCK: ksym = GUI::Key::CapsLock; break;
#if !defined(C_SDL2)
	case SDLK_NUMLOCK: ksym = GUI::Key::NumLock; break;
	case SDLK_SCROLLOCK: ksym = GUI::Key::ScrollLock; break;
#endif
	case SDLK_F1:case SDLK_F2:case SDLK_F3:case SDLK_F4:case SDLK_F5:case SDLK_F6:
	case SDLK_F7:case SDLK_F8:case SDLK_F9:case SDLK_F10:case SDLK_F11:case SDLK_F12:
		ksym = (GUI::Key::Special)(GUI::Key::F1 + key.sym-SDLK_F1);
    /* do not provide a character code for these keys */
    case SDLK_LSHIFT: case SDLK_RSHIFT:
    case SDLK_LCTRL:  case SDLK_RCTRL:
    case SDLK_LALT:   case SDLK_RALT:
#if defined(C_SDL2)
    	return Key(0, ksym,
    		(key.mod&KMOD_SHIFT)>0,
    		(key.mod&KMOD_CTRL)>0,
    		(key.mod&KMOD_ALT)>0,
            false);
#else
    	return Key(0, ksym,
    		(key.mod&KMOD_SHIFT)>0,
    		(key.mod&KMOD_CTRL)>0,
    		(key.mod&KMOD_ALT)>0,
    		(key.mod&KMOD_META)>0);
#endif
    /* anything else, go ahead */
	default:
        break;
	}
#if defined(C_SDL2)
    return Key(SDLSymToChar(key), ksym,
		(key.mod&KMOD_SHIFT)>0,
		(key.mod&KMOD_CTRL)>0,
		(key.mod&KMOD_ALT)>0,
        false);
#else
	return Key(key.unicode, ksym,
		(key.mod&KMOD_SHIFT)>0,
		(key.mod&KMOD_CTRL)>0,
		(key.mod&KMOD_ALT)>0,
		(key.mod&KMOD_META)>0);
#endif
}

/** \brief Convert an SDL pixel format. Returns \c false if it is one that GUI::Drawable cannot draw to. */
static bool SDL_to_GUI(PixelFormat &f, const SDL_PixelFormat &s)
{
	if (s.BytesPerPixel < 2 || s.BytesPerPixel > 4) return false;
	/* each color needs 4 to 8 bits */
	if (s.Rloss > 4 || s.Gloss > 4 || s.Bloss > 4) return false;
	if ((s.Rmask >> s.Rshift) > 0xffu || (s.Gmask >> s.Gshift) > 0xffu || (s.Bmask >> s.Bshift) > 0xffu) return false;

	f.bytes = s.BytesPerPixel;
	f.rshift = s.Rshift; f.gshift = s.Gshift; f.bshift = s.Bshift;
	f.rloss = s.Rloss; f.gloss = s.Gloss; f.bloss = s.Bloss;
	f.ashift = s.Amask ? s.Ashift : 0; f.aloss = s.Amask ? s.Aloss : 8;
	return true;
}

ScreenSDL::~ScreenSDL() {
	if (shadow != NULL) SDL_FreeSurface(shadow);
}

ScreenSDL::ScreenSDL(SDL_Surface *surface, int scale) : Screen((Size)(surface->w/scale), (Size)(surface->h/scale), NULL), surface(surface), downx(0), downy(0), lastclick(0), lastdown(0), scale(scale), background(NULL), shadow(NULL), redraw(true), redraw_all(true), redraw_all_time(0), changed_time(0), changed(false) {
	setChanged();
	memset(&covered,0,sizeof(covered));
	memset(&drawn,0,sizeof(drawn));

	/* the timers do not start at zero again if there was another screen before */
	current_time = Timer::now();
	current_abs_time = SDL_GetTicks();
	start_abs_time = current_abs_time - current_time;
}

SDL_Rect ScreenSDL::getArea(int x1, int y1, int x2, int y2) const {
	SDL_Rect r;

	x1 = imax(x1,0); x2 = imin(x2,imin(width,surface->w/scale));
	y1 = imax(y1,0); y2 = imin(y2,imin(height,surface->h/scale));

	memset(&r,0,sizeof(r));
	if (x1 < x2 && y1 < y2) {
		r.x = x1*scale; r.w = (x2-x1)*scale;
		r.y = y1*scale; r.h = (y2-y1)*scale;
	}
	return r;
}

void ScreenSDL::drawBackground(SDL_Surface *target, int x1, int y1, int x2, int y2) const {
	SDL_Rect src, dst;

	if (x1 >= x2 || y1 >= y2) return;
	memset(&src,0,sizeof(src));
	src.x = x1; src.w = x2-x1;
	src.y = y1; src.h = y2-y1;

	/* SDL changes the rectangles to the part that was used */
	dst = src;
	if (background == NULL || x2 > background->w || y2 > background->h)
		SDL_FillRect(target,&dst,SDL_MapRGB(target->format,0,0,0));
	if (background != NULL) {
		dst = src;
		SDL_BlitSurface(background,&src,target,&dst);
	}
}

SDL_Rect ScreenSDL::getCovered() const {
	int x1 = width, y1 = height, x2 = 0, y2 = 0;

	for (std::list<Window *>::const_iterator i = children.begin(); i != children.end(); ++i) {
		const Window *w = *i;
		if (!w->visible) continue;
		x1 = imin(x1,w->x); x2 = imax(x2,w->x+w->width);
		y1 = imin(y1,w->y); y2 = imax(y2,w->y+w->height);
	}
	return getArea(x1,y1,x2,y2);
}

Ticks ScreenSDL::nextUpdate() const
{
	const Uint32 spent = SDL_GetTicks() - redraw_all_time;
	const Ticks redraw_ticks = (spent < redrawInterval()) ? (redrawInterval() - spent) : 1u;
	const Ticks timer_ticks = Timer::next();

	return (timer_ticks != 0 && timer_ticks < redraw_ticks) ? timer_ticks : redraw_ticks;
}

Ticks ScreenSDL::update(Ticks ticks)
{
	drawn.w = drawn.h = 0;

	if (Timer::check_to(ticks)) redraw = true;

	/* Show everything once in a while, in case that something else damaged the
	 * contents of the window without an event. */
	const Uint32 now = SDL_GetTicks();
	if ((Uint32)(now - redraw_all_time) >= redrawInterval()) redraw_all = true;
	if (changed && (Uint32)(now - changed_time) >= 1000u) changed = false;

	if (!redraw && !redraw_all) return nextUpdate();

	const SDL_Rect current = getCovered();
	if (redraw_all) {
		drawn.x = drawn.y = 0;
		drawn.w = surface->w; drawn.h = surface->h;
		redraw_all_time = now;
	} else if (covered.w == 0) {
		drawn = current;
	} else if (current.w == 0) {
		drawn = covered;
	} else {
		/* where the windows are now and where they were before */
		const int x2 = imax(current.x+current.w,covered.x+covered.w);
		const int y2 = imax(current.y+current.h,covered.y+covered.h);
		drawn.x = imin(current.x,covered.x); drawn.w = x2-drawn.x;
		drawn.y = imin(current.y,covered.y); drawn.h = y2-drawn.y;
	}
	covered = current;
	redraw = redraw_all = false;
	if (drawn.w == 0) return nextUpdate();

	SDL_Surface *target = surface;
	PixelFormat fmt;

	if (!SDL_to_GUI(fmt,*surface->format)) {
		if (shadow != NULL && (shadow->w != surface->w || shadow->h != surface->h)) {
			SDL_FreeSurface(shadow);
			shadow = NULL;
		}
		if (shadow == NULL)
			shadow = SDL_CreateRGBSurface(SDL_SWSURFACE,surface->w,surface->h,32,Color::RedMask,Color::GreenMask,Color::BlueMask,0);
		if (shadow == NULL || !SDL_to_GUI(fmt,*shadow->format)) {
			drawn.w = drawn.h = 0;
			return nextUpdate();
		}
		target = shadow;
	}

	/* The background is not visible below the largest window that covers its entire area */
	SDL_Rect hidden;
	memset(&hidden,0,sizeof(hidden));
	for (std::list<Window *>::const_iterator i = children.begin(); i != children.end(); ++i) {
		if ((*i)->visible && (*i)->isOpaque()) {
			const SDL_Rect r = getArea((*i)->x,(*i)->y,(*i)->x+(*i)->width,(*i)->y+(*i)->height);
			if ((int)r.w*(int)r.h > (int)hidden.w*(int)hidden.h) hidden = r;
		}
	}

	if (hidden.w == 0) {
		drawBackground(target,drawn.x,drawn.y,drawn.x+drawn.w,drawn.y+drawn.h);
	} else {
		/* above, below, left, right. All windows are within the area to draw. */
		drawBackground(target,drawn.x,drawn.y,drawn.x+drawn.w,hidden.y);
		drawBackground(target,drawn.x,hidden.y+hidden.h,drawn.x+drawn.w,drawn.y+drawn.h);
		drawBackground(target,drawn.x,hidden.y,hidden.x,hidden.y+hidden.h);
		drawBackground(target,hidden.x+hidden.w,hidden.y,drawn.x+drawn.w,hidden.y+hidden.h);
	}

	if (!SDL_MUSTLOCK(target) || SDL_LockSurface(target) == 0) {
		{
			Drawable d(target->pixels,target->pitch,fmt,imin(width,target->w/scale),imin(height,target->h/scale),scale);
			paintAll(d);
		}
		if (SDL_MUSTLOCK(target)) SDL_UnlockSurface(target);
	}

	if (target != surface) {
		SDL_Rect src = drawn, dst = drawn;
		SDL_BlitSurface(target,&src,surface,&dst);
	}

	return nextUpdate();
}

void ScreenSDL::watchTime() {
	current_abs_time = SDL_GetTicks();
	current_time = current_abs_time - start_abs_time;
}

void ScreenSDL::paint(Drawable &d) const {
	/* the background was already drawn by update() */
	test(d);
}

bool ScreenSDL::event(SDL_Event &event) {
	const bool rc = handleEvent(event);

	/* a menu that was closed must not keep the keyboard focus */
	if (!children.empty() && children.back()->transient && !children.back()->visible) {
		TransientWindow *w = dynamic_cast<TransientWindow*>(children.back());
		if (w != NULL) w->raiseOwner();
	}
	return rc;
}

bool ScreenSDL::handleEvent(SDL_Event &event) {
	bool rc;

	/* The state of the windows only changes by events and timers. The contents of
	 * the real window may be lost if it was covered, hidden or moved. */
	redraw = true;
#if defined(C_SDL2)
	if (event.type == SDL_WINDOWEVENT) setChanged();
#else
	if (event.type == SDL_VIDEOEXPOSE || event.type == SDL_ACTIVEEVENT || event.type == SDL_VIDEORESIZE) setChanged();
#endif

#if defined(C_SDL2)
    /* handle mouse events only if it comes from the mouse.
     * ignore the fake mouse events some OSes generate from the touchscreen.
     * Note that Windows will fake mouse events, Linux/X11 will not */
    if (event.type == SDL_MOUSEMOTION || event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) {
        if (event.button.which == SDL_TOUCH_MOUSEID) /* don't handle mouse events faked by touchscreen */
            return true;/*eat the event or else it will just keep calling objects until processed*/
    }
#endif

	switch (event.type) {
#if defined(C_SDL2) && !defined(IGNORE_TOUCHSCREEN)
    case SDL_FINGERUP:
    case SDL_FINGERDOWN:
    case SDL_FINGERMOTION: {
        SDL_Event fake;
        bool comb = false;

        memset(&fake,0,sizeof(fake));
        fake.type = SDL_MOUSEMOTION;
        fake.motion.state = SDL_BUTTON(1);
        fake.motion.x = (Sint32)(event.tfinger.x * surface->w);
        fake.motion.y = (Sint32)(event.tfinger.y * surface->h);
        fake.motion.xrel = (Sint32)event.tfinger.dx;
        fake.motion.yrel = (Sint32)event.tfinger.dy;
        comb |= this->event(fake);

        if (event.type == SDL_FINGERUP || event.type == SDL_FINGERDOWN) {
            memset(&fake,0,sizeof(fake));
            fake.button.button = SDL_BUTTON_LEFT;
            fake.button.x = (Sint32)(event.tfinger.x * surface->w);
            fake.button.y = (Sint32)(event.tfinger.y * surface->h);
            fake.type = (event.type == SDL_FINGERUP) ? SDL_MOUSEBUTTONUP : SDL_MOUSEBUTTONDOWN;
            comb |= this->event(fake);
        }

        return comb;
    }
#endif
	case SDL_KEYUP: {
		const Key &key = SDL_to_GUI(event.key.keysym);
		if (key.special == GUI::Key::None && key.character == 0) break;
		if (key.special == GUI::Key::CapsLock || key.special == GUI::Key::NumLock) keyDown(key);
		return keyUp(key);
	}
	case SDL_KEYDOWN: {
		const Key &key = SDL_to_GUI(event.key.keysym);
        //LOG_MSG("scancode=%x, sim=%x", event.key.keysym.scancode, event.key.keysym.sym);
		if (key.special == GUI::Key::None && key.character == 0) break;
		rc = keyDown(key);
		if (key.special == GUI::Key::CapsLock || key.special == GUI::Key::NumLock) keyUp(key);
		return rc;
	}
    case SDL_MOUSEMOTION:
    {
        const auto m = event.motion;
        const auto x = m.x / scale;
        const auto y = m.y / scale;

        if (m.state)
        {
            if(abs(x - downx) <= 10 && abs(y - downy) <= 10)
                break;

            downx = -11;
            downy = -11;

            if(m.state & SDL_BUTTON(1))
                return mouseDragged(x, y, Left);

            if(m.state & SDL_BUTTON(2))
                return mouseDragged(x, y, Middle);

            if(m.state & SDL_BUTTON(3))
                return mouseDragged(x, y, Right);

            break;
        }

        return mouseMoved(x, y);
    }
	case SDL_MOUSEBUTTONDOWN:
		event.button.x /= scale; event.button.y /= scale;
		rc = mouseDown(event.button.x, event.button.y, SDL_to_GUI(event.button.button));
		if (abs(event.button.x-downx) > 10 || abs(event.button.y-downy) > 10) lastclick = 0;
		downx = event.button.x; downy = event.button.y;
		lastdown = GUI::Timer::now();
		return rc;

	case SDL_MOUSEBUTTONUP:
		event.button.x /= scale; event.button.y /= scale;
		rc = mouseUp(event.button.x, event.button.y, SDL_to_GUI(event.button.button));
		if (lastdown != 0 && abs(event.button.x-downx) < 10 && abs(event.button.y-downy) < 10) {
			if (lastclick == 0 || (GUI::Timer::now()-lastclick) > 200) {
				lastclick = GUI::Timer::now();
				rc |= mouseClicked(downx, downy, SDL_to_GUI(event.button.button));
			} else if (lastclick != 0) {
				rc |= mouseDoubleClicked(downx, downy, SDL_to_GUI(event.button.button));
				lastclick = 0;
			} else {
				lastclick = 0;
			}
		} else {
			lastclick = 0;
		}
		lastdown = 0;
		return rc;
#if C_SDL2	    
#if WIN32
    case SDL_MOUSEWHEEL:
    {
        const auto wheel = event.wheel;
        return mouseWheel(wheel.mouseX / scale, wheel.mouseY / scale, wheel.y);
    }
#endif
#endif
    }

	return false;
}

void WindowInWindow::paintScrollBar3DInset(Drawable &dscroll, int x, int y, int w, int h) const {
    // Windows 3.1 renders the shadow one pixel wide, no highlight
    dscroll.setColor(CurrentTheme.Shadow3D);
    dscroll.drawLine(x,y,x+w-1,y);
    dscroll.drawLine(x,y,x,    y+h-1);
}

void WindowInWindow::paintScrollBar3DOutset(Drawable &dscroll, int x, int y, int w, int h) const {
    dscroll.setColor(CurrentTheme.Light3D);
    dscroll.drawLine(x,y,x+w-2,y);
    dscroll.drawLine(x,y,x,    y+h-2);

    // Windows 3.1 renders the shadow two pixels wide
    dscroll.setColor(CurrentTheme.Shadow3D);
    dscroll.drawLine(x,    y+h-1,x+w-1,y+h-1);
    dscroll.drawLine(x+w-1,y,    x+w-1,y+h-1);

    dscroll.drawLine(x+1,  y+h-2,x+w-1,y+h-2);
    dscroll.drawLine(x+w-2,y+1,  x+w-2,y+h-2);
}

void WindowInWindow::paintScrollBarThumb(Drawable &dscroll, vscrollbarlayout &vsl) const {
    // black border
    dscroll.setColor(vsl.disabled ? CurrentTheme.Shadow3D : Color::Black);
    dscroll.drawRect(vsl.xleft,vsl.ytop,vsl.thumbwidth,vsl.thumbheight);

    // 3D outset style, 1 pixel inward each side, inside the black rectangle we just drew
    paintScrollBar3DOutset(dscroll, vsl.xleft+1, vsl.ytop+1, vsl.thumbwidth-2, vsl.thumbheight-2);
}

void WindowInWindow::paintScrollBarBackground(Drawable &dscroll,const vscrollbarlayout &vsl) const {
    /* scroll bar border, background */
    dscroll.setColor(vsl.disabled ? CurrentTheme.Shadow3D : Color::Black);
    dscroll.drawRect(vsl.scrollthumbRegion.x,  vsl.scrollthumbRegion.y,  vsl.scrollthumbRegion.w,vsl.scrollthumbRegion.h);

    dscroll.setColor(CurrentTheme.Background);
    dscroll.fillRect(vsl.scrollthumbRegion.x+1,vsl.scrollthumbRegion.y+1,vsl.scrollthumbRegion.w-2,vsl.scrollthumbRegion.h-2);
}

void WindowInWindow::paintScrollBarThumbDragOutline(Drawable &dscroll,const vscrollbarlayout &vsl) const {
    // Windows 3.1 also draws an inverted dotted rectangle around the thumb where it WOULD be
    // before quantization to scroll position.
    int x = 0;
    int y = (drag_y - vsl.scrollthumbRegion.y) - ((vsl.thumbheight + 2) / 2);
    if (y < 0) y = 0;
    if (y > vsl.thumbtravel) y = vsl.thumbtravel;
    dscroll.setColor(CurrentTheme.Light3D);
    dscroll.drawDotRect(x+vsl.scrollthumbRegion.x,y+vsl.scrollthumbRegion.y,vsl.thumbwidth-1,vsl.thumbheight-1);
}

void WindowInWindow::getVScrollInfo(vscrollbarlayout &vsl) const {
    vsl.draw = vsl.drawthumb = vsl.disabled = false;
    if (vscroll_display_width >= 4 && height >= 4) {
        vsl.disabled = (scroll_pos_h == 0);

        vsl.draw = true;
        vsl.scrollbarRegion.x = width - vscroll_display_width;
        vsl.scrollbarRegion.y = 0;
        vsl.scrollbarRegion.w = vscroll_display_width;
        vsl.scrollbarRegion.h = height;

        /* the "thumb". make it fixed size, Windows 3.1 style.
         * this code could adapt to the more range-aware visual style of Windows 95 later. */
        vsl.thumbwidth = vsl.scrollbarRegion.w;
        vsl.thumbheight = vsl.scrollbarRegion.w;

        vsl.scrollthumbRegion.x = 0; /* relative to scrollbarRegion */
        vsl.scrollthumbRegion.y = vsl.thumbheight - 1;/* relative to scrollbarRegion */
        vsl.scrollthumbRegion.w = vsl.scrollbarRegion.w;
        vsl.scrollthumbRegion.h = vsl.scrollbarRegion.h - ((vsl.thumbheight - 1) * 2);

        vsl.thumbtravel = vsl.scrollthumbRegion.h - vsl.thumbheight;
        if (vsl.thumbtravel < 0) vsl.thumbtravel = 0;
        vsl.drawthumb = (vsl.thumbheight <= vsl.scrollthumbRegion.h) && (!vsl.disabled) && (scroll_pos_h > 0);

        if (vsl.drawthumb) {
            vsl.ytop = ((vsl.thumbtravel * scroll_pos_y) / scroll_pos_h) + vsl.scrollthumbRegion.y;
            vsl.xleft = vsl.scrollthumbRegion.x;
        }
        else {
            vsl.thumbwidth = vsl.thumbheight = vsl.thumbtravel = 0;
        }
    }
}

void WindowInWindow::paintScrollBarArrowInBox(Drawable &dscroll,const int x,const int y,const int w,const int h,bool downArrow,bool disabled) const {
    const int aw = 7;
    const int ah = 7;
    const int ax = ((w - aw) / 2) + x;
    const int ay = ((h - ah) / 2) + y;

    dscroll.setColor(disabled ? CurrentTheme.Shadow3D : Color::Black);

    if (downArrow) {
        dscroll.fillRect(ax+2,ay,3,3);
        for (int c=0;c <= 3;c++) dscroll.drawLine(ax+3-(3-c), ay+3+c, ax+3+(3-c), ay+3+c);
    }
    else {
        for (int c=0;c <= 3;c++) dscroll.drawLine(ax+3-c, ay+c, ax+3+c, ay+c);
        dscroll.fillRect(ax+2,ay+4,3,3);
    }
}

void WindowInWindow::paintAll(Drawable &d) const {
    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;

    if (border) {
        xadj++;
        yadj++;
    }

	Drawable dchild(d,0,0,width,height);
	for (std::list<Window *>::const_iterator i = children.begin(); i != children.end(); ++i) {
		Window *child = *i;
		if (child->isVisible()) {
			Drawable cd(dchild,child->getX() + xadj,child->getY() + yadj,child->getWidth(),child->getHeight());
			child->paintAll(cd);
		}
	}

    if (border) {
        int w = width-1;
        int h = height-1;

        if (vscroll)
            w -= (vscroll?vscroll_display_width:0);

        // Windows 3.1 draws a plain frame, in the same color as the border of the scroll bar
        dchild.setColor(Color::Black);
        dchild.drawLine(0,0,w,0);
        dchild.drawLine(0,0,0,h);
        dchild.drawLine(0,h,w,h);
        if (!vscroll) dchild.drawLine(w,0,w,h); // else the scroll bar has a border there
    }

    if (vscroll) {
        vscrollbarlayout vsl;

        getVScrollInfo(vsl);
        if (vsl.draw) {
            Drawable dscroll(d,vsl.scrollbarRegion.x,vsl.scrollbarRegion.y,vsl.scrollbarRegion.w,vsl.scrollbarRegion.h);

            paintScrollBarBackground(dscroll,vsl);

            /* up arrow */
            {
                const int x = 0;
                const int y = 0;
                const int w = vsl.scrollbarRegion.w;
                const int h = vsl.scrollthumbRegion.y + 1; /* want black border of thumb to overlap our black border 1 pixel */

                // black border
                dscroll.setColor(vsl.disabled ? CurrentTheme.Shadow3D : Color::Black);
                dscroll.drawRect(x,y,w,h);
                dscroll.setColor(CurrentTheme.ButtonFiller); // NTS: Actually, scroll bar buttons are always gray regardless of theme
                dscroll.fillRect(x+1,y+1,w-2,h-2);

                // 3D outset style, 1 pixel inward each side, inside the black rectangle we just drew
                if (vscroll_uparrowhold && vscroll_uparrowdown)
                    paintScrollBar3DInset(dscroll,x+1,y+1,w-2,h-2);
                else
                    paintScrollBar3DOutset(dscroll,x+1,y+1,w-2,h-2);

                // up arrow
                const int nudge = ((vscroll_uparrowhold && vscroll_uparrowdown) ? 1 : 0);
                paintScrollBarArrowInBox(dscroll,x+nudge,y+nudge,w,h,/*downArrow*/false,vsl.disabled);
            }

            /* down arrow */
            {
                const int x = 0;
                const int y = vsl.scrollthumbRegion.y + vsl.scrollthumbRegion.h - 1; /* want black border of thumb to overlap our black border 1 pixel */
                const int w = vsl.scrollbarRegion.w;
                const int h = height - y;

                // black border
                dscroll.setColor(vsl.disabled ? CurrentTheme.Shadow3D : Color::Black);
                dscroll.drawRect(x,y,w,h);
                dscroll.setColor(CurrentTheme.ButtonFiller); // NTS: Actually, scroll bar buttons are always gray regardless of theme
                dscroll.fillRect(x+1,y+1,w-2,h-2);

                // 3D outset style, 1 pixel inward each side, inside the black rectangle we just drew
                if (vscroll_downarrowhold && vscroll_downarrowdown)
                    paintScrollBar3DInset(dscroll,x+1,y+1,w-2,h-2);
                else
                    paintScrollBar3DOutset(dscroll,x+1,y+1,w-2,h-2);

                // down arrow
                const int nudge = ((vscroll_downarrowhold && vscroll_downarrowdown) ? 1 : 0);
                paintScrollBarArrowInBox(dscroll,x+nudge,y+nudge,w,h,/*downArrow*/true,vsl.disabled);
            }

            if (vsl.drawthumb) {
                paintScrollBarThumb(dscroll,vsl);
                if (vscroll_dragging) paintScrollBarThumbDragOutline(dscroll,vsl);
            }
        }
    }
}

static const Ticks vscroll_holdwait = 150;
static const Ticks vscroll_unitstep = 50;
static const Ticks vscroll_unitinit = 50;
static const Ticks vscroll_unitpersec = 600;

Ticks WindowInWindow::DragTimer_Callback::timerExpired(Ticks time) {
    (void)time;//UNUSED
    if (wnd != NULL) {
        if (wnd->vscroll_downarrowhold) {
            Ticks tdelta = Timer::now() - wnd->drag_start;
            if (tdelta >= vscroll_holdwait) {
                tdelta -= vscroll_holdwait;

                const int pdelta = (int)((tdelta * vscroll_unitpersec) / 1000) + vscroll_unitinit;

                wnd->scroll_pos_y = wnd->drag_start_pos + pdelta;
                if (wnd->scroll_pos_y > wnd->scroll_pos_h) {
                    wnd->scroll_pos_y = wnd->scroll_pos_h;
                    return 0;
                }
                if (wnd->scroll_pos_y < 0) {
                    wnd->scroll_pos_y = 0;
                    return 0;
                }
            }

            return 55;
        }
        if (wnd->vscroll_uparrowhold) {
            Ticks tdelta = Timer::now() - wnd->drag_start;
            if (tdelta >= vscroll_holdwait) {
                tdelta -= vscroll_holdwait;

                const int pdelta = (int)((tdelta * vscroll_unitpersec) / 1000) + vscroll_unitinit;

                wnd->scroll_pos_y = wnd->drag_start_pos - pdelta;
                if (wnd->scroll_pos_y > wnd->scroll_pos_h) {
                    wnd->scroll_pos_y = wnd->scroll_pos_h;
                    return 0;
                }
                if (wnd->scroll_pos_y < 0) {
                    wnd->scroll_pos_y = 0;
                    return 0;
                }
            }

            return 55;
        }
    }

    return 0;
}

bool WindowInWindow::mouseDragged(int x, int y, MouseButton button)
{
    if (vscroll_uparrowhold) {
        vscrollbarlayout vsl;

        getVScrollInfo(vsl);

        if (x >= vsl.scrollbarRegion.x && x < (vsl.scrollbarRegion.x+vsl.scrollbarRegion.w) && y >= 0 && y < vsl.scrollthumbRegion.y) {
            if (!vscroll_uparrowdown) {
                vscroll_uparrowdown = true;
                drag_start = Timer::now();
                drag_start_pos = scroll_pos_y;

                drag_timer_cb.wnd = this;
                drag_timer.remove(&drag_timer_cb);
                drag_timer.add(&drag_timer_cb,55);
            }
        }
        else {
            vscroll_uparrowdown = false;
            drag_timer.remove(&drag_timer_cb);
        }

        return true;
    }
    if (vscroll_downarrowhold) {
        vscrollbarlayout vsl;

        getVScrollInfo(vsl);

        if (x >= vsl.scrollbarRegion.x && x < (vsl.scrollbarRegion.x+vsl.scrollbarRegion.w) && y >= (vsl.scrollthumbRegion.y+vsl.scrollthumbRegion.h) && y < height) {
            if (!vscroll_downarrowdown) {
                vscroll_downarrowdown = true;
                drag_start = Timer::now();
                drag_start_pos = scroll_pos_y;

                drag_timer_cb.wnd = this;
                drag_timer.remove(&drag_timer_cb);
                drag_timer.add(&drag_timer_cb,55);
            }
        }
        else {
            vscroll_downarrowdown = false;
            drag_timer.remove(&drag_timer_cb);
        }

        return true;
    }
    if (vscroll_dragging) {
        vscrollbarlayout vsl;

        getVScrollInfo(vsl);

        drag_x = x;
        drag_y = y;

        double npos = (double(y - vsl.scrollthumbRegion.y - (vsl.thumbheight / 2)) * scroll_pos_h) / vsl.thumbtravel;
        int nipos = int(floor(npos + 0.5));
        if (nipos < 0) nipos = 0;
        if (nipos > scroll_pos_h) nipos = scroll_pos_h;
        scroll_pos_y = nipos;
        return true;
    }

    if (dragging) {
        scroll_pos_x -= x - drag_x;
        scroll_pos_y -= y - drag_y;
        if (scroll_pos_x < 0) scroll_pos_x = 0;
        if (scroll_pos_y < 0) scroll_pos_y = 0;
        if (scroll_pos_x > scroll_pos_w) scroll_pos_x = scroll_pos_w;
        if (scroll_pos_y > scroll_pos_h) scroll_pos_y = scroll_pos_h;
        drag_x = x;
        drag_y = y;
        return true;
    }

    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;

    if (border) {
        xadj++;
        yadj++;
    }

    return Window::mouseDragged(x-xadj,y-yadj,button);
}

bool WindowInWindow::mouseDown(int x, int y, MouseButton button)
{
    if (vscroll && x >= (width - vscroll_display_width) && button == GUI::Left) {
        vscrollbarlayout vsl;

        getVScrollInfo(vsl);

        if (y < vsl.scrollthumbRegion.y) {
            vscroll_uparrowdown = true;
            vscroll_uparrowhold = true;
            drag_start_pos = scroll_pos_y;
            drag_start = Timer::now();
            mouseChild = this;
            drag_x = x;
            drag_y = y;

            drag_timer_cb.wnd = this;
            drag_timer.remove(&drag_timer_cb);
            drag_timer.add(&drag_timer_cb,55);
        }
        else if (y >= (vsl.scrollthumbRegion.y+vsl.scrollthumbRegion.h)) {
            vscroll_downarrowdown = true;
            vscroll_downarrowhold = true;
            drag_start_pos = scroll_pos_y;
            drag_start = Timer::now();
            mouseChild = this;
            drag_x = x;
            drag_y = y;

            drag_timer_cb.wnd = this;
            drag_timer.remove(&drag_timer_cb);
            drag_timer.add(&drag_timer_cb,55);
        }
        else if (y >= vsl.scrollthumbRegion.y && y < (vsl.scrollthumbRegion.y+vsl.scrollthumbRegion.h)) {
            vscroll_dragging = true;
            mouseChild = this;
            drag_x = x;
            drag_y = y;

            double npos = (double(y - vsl.scrollthumbRegion.y - (vsl.thumbheight / 2)) * scroll_pos_h) / vsl.thumbtravel;
            int nipos = int(floor(npos + 0.5));
            if (nipos < 0) nipos = 0;
            if (nipos > scroll_pos_h) nipos = scroll_pos_h;
            scroll_pos_y = nipos;
        }

        return true;
    }
    if (mouseChild == NULL && button == GUI::WheelUp) {
        scroll_pos_y -= 50;
        if (scroll_pos_y < 0) scroll_pos_y = 0;
        mouseChild = this;
        dragging = true;
        return true;
    }
    if (mouseChild == NULL && button == GUI::WheelDown) {
        scroll_pos_y += 50;
        if (scroll_pos_y > scroll_pos_h) scroll_pos_y = scroll_pos_h;
        mouseChild = this;
        dragging = true;
        return true;
    }

    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;

    if (border) {
        xadj++;
        yadj++;
    }

    bool ret = Window::mouseDown(x-xadj,y-yadj,button);

    if (!ret && mouseChild == NULL && button == GUI::Left) {
        drag_x = x;
        drag_y = y;
        mouseChild = this;
        dragging = true;
        ret = true;
    }

    return ret;
}

bool WindowInWindow::mouseUp(int x, int y, MouseButton button)
{
    if (vscroll_uparrowhold) {
        drag_timer.remove(&drag_timer_cb);
        vscroll_uparrowdown = false;
        vscroll_uparrowhold = false;
        mouseChild = NULL;

        if (scroll_pos_y == drag_start_pos) {
            if ((scroll_pos_y -= vscroll_unitstep) < 0)
                scroll_pos_y = 0;
        }

        return true;
    }
    if (vscroll_downarrowhold) {
        drag_timer.remove(&drag_timer_cb);
        vscroll_downarrowdown = false;
        vscroll_downarrowhold = false;
        mouseChild = NULL;

        if (scroll_pos_y == drag_start_pos) {
            if ((scroll_pos_y += vscroll_unitstep) > scroll_pos_h)
                scroll_pos_y = scroll_pos_h;
        }

        return true;
    }
    if (vscroll_dragging) {
        vscrollbarlayout vsl;

        getVScrollInfo(vsl);

        drag_x = x;
        drag_y = y;

        double npos = (double(y - vsl.scrollthumbRegion.y - (vsl.thumbheight / 2)) * scroll_pos_h) / vsl.thumbtravel;
        int nipos = int(floor(npos + 0.5));
        if (nipos < 0) nipos = 0;
        if (nipos > scroll_pos_h) nipos = scroll_pos_h;
        scroll_pos_y = nipos;

        vscroll_dragging = false;
        mouseChild = NULL;
        return true;
    }

    if (hscroll_dragging) {
        hscroll_dragging = false;
        mouseChild = NULL;
        return true;
    }

    if (dragging) {
        mouseChild = NULL;
        dragging = false;
        return true;
    }

    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;

    if (border) {
        xadj++;
        yadj++;
    }

    return Window::mouseUp(x-xadj,y-xadj,button);
}

bool WindowInWindow::mouseMoved(int x, int y) {
    if (dragging) return true;

    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;

    if (border) {
        xadj++;
        yadj++;
    }

    return Window::mouseMoved(x-xadj,y-xadj);
}

bool WindowInWindow::mouseClicked(int x, int y, MouseButton button) {
    if (dragging) return true;

    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;

    if (border) {
        xadj++;
        yadj++;
    }

    return Window::mouseClicked(x-xadj,y-xadj,button);
}

bool WindowInWindow::mouseDoubleClicked(int x, int y, MouseButton button) {
    if (dragging) return true;

    int xadj = -scroll_pos_x;
    int yadj = -scroll_pos_y;

    if (border) {
        xadj++;
        yadj++;
    }

    return Window::mouseDoubleClicked(x-xadj,y-xadj,button);
}

bool WindowInWindow::mouseWheel(int x, int y, int wheel)
{
    scroll_pos_y = imin(imax(scroll_pos_y - wheel * 30, 0), scroll_pos_h);
    return Window::mouseWheel(x, y, wheel);
}

void WindowInWindow::resize(int w, int h) {
    int mw = 0,mh = 0;
    int cmpw = w;
    int cmph = h;

    if (vscroll) cmpw -= vscroll_display_width;
    if (border) {
        cmpw -= 2;
        cmph -= 2;
    }

	for (std::list<Window *>::const_iterator i = children.begin(); i != children.end(); ++i) {
		Window *child = *i;
        int mx = child->getX() + child->getWidth();
        int my = child->getY() + child->getHeight();
        if (mw < mx) mw = mx;
        if (mh < my) mh = my;
	}

    mw -= cmpw;
    mh -= cmph;
    if (mw < 0) mw = 0;
    if (mh < 0) mh = 0;
    scroll_pos_w = mw;
    scroll_pos_h = mh;

    Window::resize(w,h);
}

void WindowInWindow::enableBorder(bool en) {
    if (border != en) {
        border = en;
        resize(width, height);
    }
}

void WindowInWindow::enableScrollBars(bool hs,bool vs) {
    if (hs != hscroll || vs != vscroll) {
        hscroll = hs;
        vscroll = vs;
        resize(width, height);
    }
}

} /* end namespace GUI */
