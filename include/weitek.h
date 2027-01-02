/*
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
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#ifndef DOSBOX_WEITEK_H
#define DOSBOX_WEITEK_H

/* a Weitek 3167 (386) or 4167 (486) coprocessor is there: "weitek" of the section [dosbox] */
extern bool enable_weitek;

void Weitek_Init(void);
/* follows the setting and the CPU type, after Weitek_Init() */
void Weitek_ConfigChanged(void);

#endif
