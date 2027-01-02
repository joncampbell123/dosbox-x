#!/usr/bin/env python3
"""Writes include/gui_sysfont.h, the glyphs of the configuration GUI's fonts.

usage: gui_sysfont.py system.ttf ms_sans_serif.ttf > include/gui_sysfont.h

These are Wine's replacements of the Windows 3.1 fonts "System" and "MS Sans Serif"
(Debian package fonts-wine, made from fonts/system.sfd and fonts/ms_sans_serif.sfd in
the Wine source code). Only the bitmaps for 16 pixels (System) and 13 pixels (MS Sans
Serif, 8 points) are used, with the same base line. Needs the Python package fontTools.
"""
import sys
from fontTools.ttLib import TTFont

ASCENT, HEIGHT = 13, 16



def metrics(location, data, name):
    """metrics of a glyph, which are stored with it or for a range of glyphs"""
    if hasattr(data[name], 'metrics'):
        return data[name].metrics
    return next(t.metrics for t in location.indexSubTables if name in t.names)


def write(array, filename, size):
    font = TTFont(filename)
    index = [s.bitmapSizeTable.ppemY for s in font['EBLC'].strikes].index(size)
    location, data = font['EBLC'].strikes[index], font['EBDT'].strikeData[index]
    print('static const GUISysFontGlyph %s[] = {' % array)
    for code, name in sorted(font.getBestCmap().items()):
        if code > 0xffff or 0xe000 <= code <= 0xf8ff or name not in data:  # private use area
            continue
        m = metrics(location, data, name)
        left = getattr(m, 'BearingX', getattr(m, 'horiBearingX', None))
        top = getattr(m, 'BearingY', getattr(m, 'horiBearingY', None))
        advance = getattr(m, 'Advance', getattr(m, 'horiAdvance', None))
        rows = [0] * HEIGHT
        for y in range(m.height):
            row = data[name].getRow(y, bitDepth=1, metrics=m)
            bits = int.from_bytes(row, 'big') >> (len(row) * 8 - m.width) if m.width else 0
            if not bits:
                continue
            line, shift = ASCENT - top + y, 16 - left - m.width
            if not 0 <= line < HEIGHT or shift < 0 or left < 0:
                sys.exit('U+%04X does not fit' % code)
            rows[line] = bits << shift
        print('\t{0x%04x,%d,{%s}},' % (code, advance, ','.join('0x%x' % r if r else '0' for r in rows)))
    print('};\n')


print('''/*
 *  Fonts of the configuration GUI: Wine's replacements of the variable width fonts that
 *  Windows 3.1 uses for title bars and menus (System) and dialogs (MS Sans Serif).
 *
 *  Copyright (C) 2004 Huw D M Davies, Dmitry Timoshkov
 *
 *  This library is free software; you can redistribute it and/or modify it under the
 *  terms of the GNU Lesser General Public License as published by the Free Software
 *  Foundation; either version 2.1 of the License, or (at your option) any later version.
 *
 *  This library is distributed in the hope that it will be useful, but WITHOUT ANY
 *  WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
 *  PARTICULAR PURPOSE. See the GNU Lesser General Public License for more details.
 *
 *  Written by contrib/fonts/gui_sysfont.py. Do not edit.
 */

#ifndef DOSBOX_GUI_SYSFONT_H
#define DOSBOX_GUI_SYSFONT_H

#define GUI_SYSFONT_HEIGHT %d
#define GUI_SYSFONT_ASCENT %d

/* the highest bit of a row is the leftmost pixel */
struct GUISysFontGlyph { uint16_t code; uint8_t width; uint16_t rows[GUI_SYSFONT_HEIGHT]; };

/* sorted by Unicode character */''' % (HEIGHT, ASCENT))
write('gui_sysfont', sys.argv[1], 16)
write('gui_sansfont', sys.argv[2], 13)
print('#endif')
