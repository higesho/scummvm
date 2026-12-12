/* ScummVM - Graphic Adventure Engine
 *
 * ScummVM is the legal property of its developers, whose names
 * are too numerous to list here. Please refer to the COPYRIGHT
 * file distributed with this source distribution.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#ifndef XEEN_WAW_BRIDGE_H
#define XEEN_WAW_BRIDGE_H

namespace MM {
namespace Xeen {

/**
 * Support for the "Where Are We?" automapping tool (Windows only).
 *
 * The tool reads the memory of a DOSBox process running the original game.
 * When this executable is named like DOSBox (dosbox*.exe), a copy of the
 * game state is kept in a block laid out like the DOS version's memory,
 * and the window caption is set so that the tool can find the process.
 * The copy is only written by the engine: changes made by the tool are
 * not read back into the game.
 */
namespace WawBridge {

/**
 * Sets up the memory block and the window caption if the bridge is enabled
 */
void init();

/**
 * Copies the current game state into the memory block (throttled)
 */
void update();

/**
 * Frees the memory block
 */
void shutdown();

} // End of namespace WawBridge

} // End of namespace Xeen
} // End of namespace MM

#endif
