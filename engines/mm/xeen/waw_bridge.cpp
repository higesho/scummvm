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

#if defined(WIN32)
// The engine is built without windows.h, so declare the few functions needed
extern "C" {
__declspec(dllimport) void *__stdcall VirtualAlloc(void *address, size_t size, unsigned long type, unsigned long protect);
__declspec(dllimport) int __stdcall VirtualFree(void *address, size_t size, unsigned long type);
__declspec(dllimport) unsigned long __stdcall GetModuleFileNameW(void *module, wchar_t *filename, unsigned long size);
}
#endif

#include "common/memstream.h"
#include "common/serializer.h"
#include "common/system.h"
#include "common/ustr.h"
#include "mm/xeen/waw_bridge.h"
#include "mm/xeen/xeen.h"
#include "mm/xeen/files.h"
#include "mm/xeen/map.h"
#include "mm/xeen/party.h"

namespace MM {
namespace Xeen {
namespace WawBridge {

#if defined(WIN32)

// Layout of the floppy version's memory, as read by Where Are We?.
// All offsets are relative to the position of the search bytes.
enum {
	BLOCK_SIZE = 16781312,		// DOSBox's memory block (16MB + 4KB)
	SEARCH_POS = 7952,			// One of the tool's quick scan positions

	LOADING_MAP = 228178,
	MONSTER_DATA = 260016,		// The monster table (xeen.mon / dark.mon)
	SPECIAL_SQUARES = 267310,	// Event index: x, y, direction, line, offset
	SPECIAL_SQUARES_SIZE = 17120,
	GAME_STATE3 = 324830,
	ACTING_CASTER = 329245,
	MAP_SIDE = 329276,
	MOVED_THIS_ROUND = 329313,
	IN_COMBAT = 329671,
	GAME_STATE1 = 329712,
	STRINGS_LENGTH = 330666,
	SCRIPTS_LENGTH = 330670,
	NUM_MONSTERS = 330673,
	STRINGS_POINTER = 330680,	// Segment: block offset = seg * 16 + 32
	PARTY_INFO = 336710,		// Active party characters, 354 bytes each
	MAZES = 339188,				// The 9 mazes, 892 bytes each
	MAZE_SIZE = 892,
	VISIBLE_OBJECTS = 347944,
	VISIBLE_OBJECTS_SIZE = 1328,
	MONSTER_POSITIONS = 349272,
	MONSTER_POSITIONS_SIZE = 2140,
	PARTY_BYTES = 351412,		// The party (maze.pty)
	PARTY_BYTES_SIZE = 1528,
	CURRENT_MAP_QUAD = 353210,
	GAME_STATE2 = 359154,
	ACTING_CHARACTER = 359168,
	LAST_KEYPRESS = 359170,
	WORLD_SIDE = 637662,
	STRINGS = 700000,			// Any free place; found through STRINGS_POINTER
	SCRIPTS_BLOCK_OFFSET = 1196064	// From the start of the block
};

enum {
	CHARACTER_SIZE = 354,
	MAX_CHARS = 6,
	STATE_ADVENTURING = 6646
};

static byte *_block = nullptr;		// Start of the block
static byte *_mem = nullptr;		// Position of the search bytes
static uint32 _lastUpdate = 0;
static Common::Path _monsterFile;
static int _monsterCc = -1;
static int _stringsMap = -1, _stringsCc = -1;

enum {
	PATH_SIZE = 1024,
	WIN_MEM_COMMIT = 0x1000,
	WIN_MEM_RESERVE = 0x2000,
	WIN_MEM_RELEASE = 0x8000,
	WIN_PAGE_READWRITE = 0x04
};

static bool isEnabled() {
	wchar_t path[PATH_SIZE];
	unsigned long len = GetModuleFileNameW(nullptr, path, PATH_SIZE);
	if (len == 0 || len >= PATH_SIZE)
		return false;

	const wchar_t *name = path;
	for (const wchar_t *p = path; *p; ++p) {
		if (*p == L'\\' || *p == L'/')
			name = p + 1;
	}

	// The executable's name starts with "dosbox" (in any case)
	static const char PREFIX[] = "dosbox";
	for (int i = 0; i < 6; ++i) {
		wchar_t c = name[i];
		if (c >= L'A' && c <= L'Z')
			c += L'a' - L'A';
		if (c != (wchar_t)PREFIX[i])
			return false;
	}
	return true;
}

static void writeByte(int offset, int value) {
	_mem[offset] = (byte)value;
}

static void writeUint16(int offset, int value) {
	_mem[offset] = (byte)(value & 0xff);
	_mem[offset + 1] = (byte)((value >> 8) & 0xff);
}

static void writeUint32(int offset, uint32 value) {
	writeUint16(offset, value & 0xffff);
	writeUint16(offset + 2, value >> 16);
}

/**
 * Copies the original (English) file from the CC archive, without the
 * Japanese replacement, since the tool shows the text as single bytes
 */
static uint32 copyOriginal(const Common::Path &name, int ccNum, byte *dest, uint32 maxSize) {
	FileManager &files = *g_vm->_files;
	CCArchive *cc = ccNum ? files._darkCc : files._xeenCc;
	if (!cc)
		return 0;

	Common::SeekableReadStream *s = cc->createReadStreamForMember(name);
	if (!s)
		return 0;
	uint32 size = MIN<uint32>((uint32)s->size(), maxSize);
	size = s->read(dest, size);
	delete s;
	return size;
}

static void updateMonsterData() {
	Map &map = *g_vm->_map;
	if (map._monsterData._sourceName == _monsterFile && map._monsterData._sourceCc == _monsterCc)
		return;
	_monsterFile = map._monsterData._sourceName;
	_monsterCc = map._monsterData._sourceCc;

	// Room for 95 monsters of 60 bytes
	Common::fill(&_mem[MONSTER_DATA], &_mem[MONSTER_DATA + 95 * 60], 0);
	if (!_monsterFile.empty())
		copyOriginal(_monsterFile, _monsterCc, &_mem[MONSTER_DATA], 95 * 60);
}

static void updateStrings(int mapId, int ccNum) {
	if (mapId == _stringsMap && ccNum == _stringsCc)
		return;
	_stringsMap = mapId;
	_stringsCc = ccNum;

	uint32 size = 0;
	Common::fill(&_mem[STRINGS], &_mem[STRINGS + 0xffff], 0);
	if (mapId) {
		Common::Path name(Common::String::format("aaze%c%03d.txt",
			(mapId >= 100) ? 'x' : '0', mapId));
		size = copyOriginal(name, ccNum, &_mem[STRINGS], 0xfffe);
	}

	writeUint16(STRINGS_LENGTH, size);
	writeUint32(STRINGS_POINTER, (uint32)(SEARCH_POS + STRINGS - 32) / 16);
}

static void updateScripts() {
	Map &map = *g_vm->_map;
	Common::MemoryWriteStreamDynamic out(DisposeAfterUse::YES);
	Common::Serializer s(nullptr, &out);

	// The event index: one entry per script line, unused entries are 0x80
	byte *index = &_mem[SPECIAL_SQUARES];
	Common::fill(index, index + SPECIAL_SQUARES_SIZE, 0x80);

	for (uint idx = 0; idx < map._events.size(); ++idx) {
		uint32 offset = out.pos();
		map._events[idx].synchronize(s);

		if ((idx + 1) * 10 <= (uint)SPECIAL_SQUARES_SIZE && offset <= 0xffff) {
			const MazeEvent &e = map._events[idx];
			byte *p = index + idx * 10;
			WRITE_LE_UINT16(p, (uint16)(int16)e._position.x);
			WRITE_LE_UINT16(p + 2, (uint16)(int16)e._position.y);
			WRITE_LE_UINT16(p + 4, e._direction);
			WRITE_LE_UINT16(p + 6, e._line);
			WRITE_LE_UINT16(p + 8, offset);
		}
	}

	uint32 size = MIN<uint32>(out.size(), 0xffff);
	byte *scripts = _block + SCRIPTS_BLOCK_OFFSET;
	Common::fill(scripts, scripts + 0xffff, 0);
	memcpy(scripts, out.getData(), size);
	writeUint16(SCRIPTS_LENGTH, size);
}

static void updateMazes() {
	Map &map = *g_vm->_map;

	for (int idx = 0; idx < 9; ++idx) {
		Common::MemoryWriteStreamDynamic out(DisposeAfterUse::YES);
		XeenSerializer s(nullptr, &out);
		map.mazeDataAt(idx).synchronize(s);
		memcpy(&_mem[MAZES + idx * MAZE_SIZE], out.getData(), MIN<uint32>(out.size(), MAZE_SIZE));
	}
	writeByte(CURRENT_MAP_QUAD, 0);
}

static void updateMobs() {
	Map &map = *g_vm->_map;

	// Monsters: x, y, frame, id, attacking, -, type, condition, ..., hit points
	byte *mons = &_mem[MONSTER_POSITIONS];
	Common::fill(mons, mons + MONSTER_POSITIONS_SIZE, 0);
	uint numMonsters = MIN<uint>(map._mobData._monsters.size(), MONSTER_POSITIONS_SIZE / 20);
	for (uint idx = 0; idx < numMonsters; ++idx) {
		const MazeMonster &m = map._mobData._monsters[idx];
		byte *p = mons + idx * 20;
		p[0] = (byte)m._position.x;
		p[1] = (byte)m._position.y;
		p[2] = (byte)m._frame;
		p[3] = (byte)m._id;
		p[4] = m._isAttacking ? 1 : 0;
		p[6] = (byte)m._spriteId;
		WRITE_LE_UINT16(p + 18, (uint16)m._hp);
	}
	writeByte(NUM_MONSTERS, numMonsters);

	// Objects: x, y, image, frame, id, direction, flipped
	byte *objs = &_mem[VISIBLE_OBJECTS];
	Common::fill(objs, objs + VISIBLE_OBJECTS_SIZE, 0);
	uint numObjects = MIN<uint>(map._mobData._objects.size(), VISIBLE_OBJECTS_SIZE / 8);
	for (uint idx = 0; idx < numObjects; ++idx) {
		const MazeObject &o = map._mobData._objects[idx];
		byte *p = objs + idx * 8;
		p[0] = (byte)o._position.x;
		p[1] = (byte)o._position.y;
		p[2] = (byte)o._spriteId;
		p[3] = (byte)o._frame;
		p[4] = (byte)o._id;
		p[5] = (byte)o._direction;
		p[6] = o._flipped ? 1 : 0;
	}
}

static void updateParty() {
	Party &party = *g_vm->_party;

	// The party, in the format of maze.pty. The synchronize call resets the
	// dead flag, so keep it
	{
		bool dead = party._dead;
		Common::MemoryWriteStreamDynamic out(DisposeAfterUse::YES);
		Common::Serializer s(nullptr, &out);
		s.setVersion(1);
		party.synchronize(s);
		party._dead = dead;
		memcpy(&_mem[PARTY_BYTES], out.getData(), MIN<uint32>(out.size(), PARTY_BYTES_SIZE));
	}

	// The characters of the active party
	uint numChars = MIN<uint>(party._activeParty.size(), MAX_CHARS);
	Common::fill(&_mem[PARTY_INFO], &_mem[PARTY_INFO + CHARACTER_SIZE * MAX_CHARS], 0);
	for (uint idx = 0; idx < numChars; ++idx) {
		Common::MemoryWriteStreamDynamic out(DisposeAfterUse::YES);
		Common::Serializer s(nullptr, &out);
		party._activeParty[idx].synchronize(s);
		memcpy(&_mem[PARTY_INFO + idx * CHARACTER_SIZE], out.getData(),
			MIN<uint32>(out.size(), CHARACTER_SIZE));
	}
}

void init() {
	if (_block || !isEnabled())
		return;

	_block = (byte *)VirtualAlloc(nullptr, BLOCK_SIZE, WIN_MEM_RESERVE | WIN_MEM_COMMIT, WIN_PAGE_READWRITE);
	if (!_block)
		return;
	_mem = _block + SEARCH_POS;

	// The search bytes. Built here, so that they don't appear as they are
	// anywhere else in the executable's memory
	static const byte SEARCH[16] = {
		0xa5, 0x91, 0x0c, 0xcc, 0xc8, 0xdf, 0x9a, 0x2e,
		0x58, 0xad, 0xb9, 0xb9, 0x5f, 0xcb, 0xad, 0xbc
	};
	for (int i = 0; i < 16; ++i)
		_mem[i] = SEARCH[i] ^ 0x5a;

	_lastUpdate = 0;
	_monsterFile.clear();
	_monsterCc = _stringsMap = _stringsCc = -1;

	// Where Are We? finds the game by the end of the window title
	g_system->setWindowCaption(Common::U32String(
		"World of Xeen \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe7\x89\x88 - 0 cycles/ms -  XEEN",
		Common::kUtf8));
}

void update() {
	if (!_block)
		return;
	uint32 time = g_system->getMillis();
	if (_lastUpdate && time - _lastUpdate < 200)
		return;
	_lastUpdate = time;

	Party &party = *g_vm->_party;
	Map &map = *g_vm->_map;
	FileManager &files = *g_vm->_files;
	int ccNum = files._ccNum ? 1 : 0;
	bool inGame = party._activeParty.size() > 0 && map.mazeDataAt(0)._mazeId != 0;

	updateParty();
	updateMazes();
	updateMobs();
	updateScripts();
	updateStrings(inGame ? party._mazeId : 0, ccNum);
	updateMonsterData();

	writeByte(WORLD_SIDE, ccNum);
	writeByte(MAP_SIDE, ccNum);
	writeByte(LOADING_MAP, 0);
	writeUint16(GAME_STATE1, inGame ? STATE_ADVENTURING : 0);
	writeUint16(GAME_STATE2, 0);
	writeUint16(GAME_STATE3, 0);
	writeByte(IN_COMBAT, g_vm->_mode == MODE_COMBAT ? 1 : 0);
	writeByte(ACTING_CHARACTER, 0);
	writeByte(ACTING_CASTER, 0);
	writeByte(LAST_KEYPRESS, 0);
	Common::fill(&_mem[MOVED_THIS_ROUND], &_mem[MOVED_THIS_ROUND + 9], 0);
}

void shutdown() {
	if (_block)
		VirtualFree(_block, 0, WIN_MEM_RELEASE);
	_block = _mem = nullptr;
}

#else

void init() {}
void update() {}
void shutdown() {}

#endif

} // End of namespace WawBridge
} // End of namespace Xeen
} // End of namespace MM
