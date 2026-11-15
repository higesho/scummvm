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

 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.

 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "common/scummsys.h"
#include "common/archive.h"
#include "common/compression/unzip.h"
#include "common/config-manager.h"
#include "common/fs.h"
#include "common/engine_data.h"
#include "common/memstream.h"
#include "common/substream.h"
#include "common/textconsole.h"
#include "mm/xeen/xeen.h"
#include "mm/xeen/files.h"
#include "mm/xeen/saves.h"

namespace MM {
namespace Xeen {

/**
 * The GOG release keeps the audio tracks of the CD version (the speech) as
 * MUSIC/xeenNN.ogg next to the CD images. The audio CD manager looks for
 * trackNN.*, so this archive offers those names for the files in that folder.
 */
class XeenTrackArchive : public Common::Archive {
private:
	Common::FSDirectory _dir;

	Common::Path mapName(const Common::Path &path) const {
		Common::String name = path.baseName();
		name.toLowercase();
		if (!name.hasPrefix("track"))
			return Common::Path();
		const char *p = name.c_str() + 5;
		if (*p == '_')
			++p;
		int num = 0, digits = 0;
		while (Common::isDigit(*p)) {
			num = num * 10 + (*p++ - '0');
			++digits;
		}
		if (!digits || digits > 2 || *p != '.')
			return Common::Path();
		return Common::Path(Common::String::format("xeen%02d%s", num, p));
	}

public:
	XeenTrackArchive(const Common::FSNode &node) : _dir(node) {}

	bool hasFile(const Common::Path &path) const override {
		Common::Path name = mapName(path);
		return !name.empty() && _dir.hasFile(name);
	}
	int listMembers(Common::ArchiveMemberList &list) const override {
		Common::ArchiveMemberList files;
		_dir.listMembers(files);
		int count = 0;
		for (const Common::ArchiveMemberPtr &m : files) {
			Common::String name = m->getFileName();
			name.toLowercase();
			if (name.size() > 7 && name.hasPrefix("xeen") && Common::isDigit(name[4]) &&
					Common::isDigit(name[5]) && name[6] == '.') {
				Common::String track = "track" + Common::String(name.c_str() + 4);
				list.push_back(Common::ArchiveMemberPtr(new Common::GenericArchiveMember(Common::Path(track), *this)));
				++count;
			}
		}
		return count;
	}
	const Common::ArchiveMemberPtr getMember(const Common::Path &path) const override {
		if (!hasFile(path))
			return Common::ArchiveMemberPtr();
		return Common::ArchiveMemberPtr(new Common::GenericArchiveMember(path, *this));
	}
	Common::SeekableReadStream *createReadStreamForMember(const Common::Path &path) const override {
		Common::Path name = mapName(path);
		return name.empty() ? nullptr : _dir.createReadStreamForMember(name);
	}
};

FileManager::FileManager(XeenEngine *vm) {
	_ccNum = vm->getGameID() == GType_DarkSide;
	_xeenCc = _darkCc = _introCc = nullptr;
	_xeenSave = _darkSave = nullptr;
	_currentSave = nullptr;
	_currentArchive = nullptr;
}

FileManager::~FileManager() {
	SearchMan.remove("intro");
	SearchMan.remove("data");
	SearchMan.remove("xeen_ja");
	SearchMan.remove("xeen_tracks");
	_jaArchive = nullptr;
	delete _xeenCc;
	delete _darkCc;
}

bool FileManager::setup() {
	if (g_vm->getGameID() == GType_Swords) {
		_xeenCc = nullptr;
		_darkCc = new CCArchive("swrd.cc", "xeen", true);
	} else {
		_xeenCc = (g_vm->getGameID() == GType_DarkSide) ? nullptr :
			new CCArchive("xeen.cc", "xeen", true);
		_darkCc = (g_vm->getGameID() == GType_Clouds) ? nullptr :
			new CCArchive("dark.cc", "dark", true);
	}

	if (Common::File::exists("intro.cc")) {
		_introCc = new CCArchive("intro.cc", "intro", true);
		SearchMan.add("intro", _introCc);
	}

	if (g_vm->getLanguage() == Common::JA_JPN) {
		// The Japanese translation keeps the original CC files untouched and
		// adds the translated text, the font and the constants in a zip file.
		// Files at its top level (constants, font) are found through SearchMan
		_jaArchive = Common::makeZipArchive("xeen_ja.dat");
		if (!_jaArchive) {
			GUIErrorMessage(Common::U32String("Could not open xeen_ja.dat"));
			return false;
		}
		SearchMan.add("xeen_ja", _jaArchive, 50, true);

		// The CD version from GOG: the CC files are taken out of the CD
		// image into a folder inside the game folder, and the speech stays
		// in the game folder's MUSIC folder as xeenNN.ogg
		if (g_vm->getIsCD()) {
			Common::FSNode gameDir(ConfMan.getPath("path"));
			const Common::FSNode dirs[] = { gameDir.getChild("MUSIC"), gameDir.getParent().getChild("MUSIC") };
			for (const Common::FSNode &node : dirs) {
				if (node.exists() && node.isDirectory()) {
					SearchMan.add("xeen_tracks", new XeenTrackArchive(node), 0, true);
					break;
				}
			}
		}
	}

	_currentArchive = g_vm->getGameID() == GType_DarkSide || g_vm->getGameID() == GType_Swords ?
		_darkCc : _xeenCc;
	assert(_currentArchive);

	// Set up the engine data file
	Common::U32String errMsg;
	if (!Common::load_engine_data("mm.dat", "xeen", 1, 3, errMsg)) {
		GUIErrorMessage(errMsg);
		return false;
	}

	return true;
}

void FileManager::setGameCc(int ccMode) {
	if (ccMode != 2) {
		if (g_vm->getGameID() != GType_WorldOfXeen)
			ccMode = g_vm->getGameID() == GType_Clouds ? 0 : 1;
	}

	File::setCurrentArchive(ccMode);
	_ccNum = ccMode != 0;
}

Common::Path FileManager::getJaPath(const Common::Path &filename, bool intro) const {
	if (!_jaArchive || filename.empty())
		return Common::Path();

	const char *prefix;
	if (intro)
		prefix = "intro";
	else if (_currentArchive && _currentArchive == _xeenCc)
		prefix = "xeen";
	else if (_currentArchive && _currentArchive == _darkCc)
		prefix = "dark";
	else
		prefix = "intro";

	// The replacements are stored by resource id, like in the CC files
	uint16 id = BaseCCArchive::convertNameToId(filename);
	if (id == 0xffff)
		return Common::Path();

	// The CD (talkie) version rewords some of the text to match the speech.
	// Those files have their own translation (xeencd/, darkcd/, introcd/)
	if (g_vm->getIsCD()) {
		Common::Path cdPath(Common::String::format("%scd/%04x", prefix, id));
		if (_jaArchive->hasFile(cdPath))
			return cdPath;
	}

	Common::Path jaPath(Common::String::format("%s/%04x", prefix, id));
	return _jaArchive->hasFile(jaPath) ? jaPath : Common::Path();
}

static byte *readAll(Common::SeekableReadStream *s, uint32 &size) {
	size = s->size();
	byte *data = (byte *)malloc(size ? size : 1);
	size = s->read(data, size);
	delete s;
	return data;
}

Common::SeekableReadStream *FileManager::openJa(const Common::Path &filename, bool intro) const {
	Common::Path jaPath = getJaPath(filename, intro);
	if (jaPath.empty())
		return nullptr;
	Common::SeekableReadStream *jaStream = _jaArchive->createReadStreamForMember(jaPath);
	if (!jaStream)
		return nullptr;

	uint32 jaSize;
	byte *jaData = readAll(jaStream, jaSize);
	if (!memchr(jaData, 0x7f, jaSize))
		return new Common::MemoryReadStream(jaData, jaSize, DisposeAfterUse::YES);

	// Strings kept in English are only marked in xeen_ja.dat, so that it
	// doesn't contain the original text: copy them from the original file
	Common::Archive *src = intro ? _introCc : _currentArchive;
	Common::SeekableReadStream *origStream = src ? src->createReadStreamForMember(filename) : nullptr;
	uint32 origSize = 0;
	byte *origData = origStream ? readAll(origStream, origSize) : nullptr;

	Common::MemoryWriteStreamDynamic out(DisposeAfterUse::NO);
	const byte *p = jaData, *end = jaData + jaSize;
	const byte *op = origData, *oEnd = origData + origSize;
	while (p < end) {
		const byte *e = (const byte *)memchr(p, 0, end - p);
		if (!e)
			e = end;
		const byte *oe = op < oEnd ? (const byte *)memchr(op, 0, oEnd - op) : nullptr;
		if (!oe)
			oe = oEnd;

		if (e - p == 1 && *p == 0x7f)
			out.write(op, oe - op);
		else
			out.write(p, e - p);
		if (e < end)
			out.writeByte(0);

		p = e + 1;
		op = (oe < oEnd) ? oe + 1 : oEnd;
	}

	free(jaData);
	free(origData);
	return new Common::MemoryReadStream(out.getData(), out.size(), DisposeAfterUse::YES);
}

void FileManager::load(Common::SeekableReadStream &stream) {
	setGameCc(stream.readByte());
}

void FileManager::save(Common::WriteStream &s) {
	s.writeByte(_ccNum ? 1 : 0);
}

/*------------------------------------------------------------------------*/

SaveArchive::SaveArchive(Party *party) : BaseCCArchive(), _party(party), _data(nullptr), _dataSize(0) {
}

SaveArchive::~SaveArchive() {
	for (Common::HashMap<uint16, Common::MemoryWriteStreamDynamic *>::iterator it = _newData.begin(); it != _newData.end(); ++it) {
		delete it->_value;
	}
	delete[] _data;
}

Common::SeekableReadStream *SaveArchive::createReadStreamForMember(const Common::Path &path) const {
	// If the given resource has already been perviously "written" to the
	// save manager, then return that new resource
	uint16 id = BaseCCArchive::convertNameToId(path);
	return createReadStreamForMember(id);
}

Common::SeekableReadStream *SaveArchive::createReadStreamForMember(uint16 id) const {
	if (_newData.contains(id)) {
		Common::MemoryWriteStreamDynamic *stream = _newData[id];
		return new Common::MemoryReadStream(stream->getData(), stream->size());
	}

	// Retrieve the resource from the loaded savefile
	CCEntry ccEntry;
	if (getHeaderEntry(id, ccEntry)) {
		// Open the correct CC entry
		return new Common::MemoryReadStream(_data + ccEntry._offset, ccEntry._size);
	}

	return nullptr;
}

void SaveArchive::load(Common::SeekableReadStream &stream) {
	_newData.clear();
	loadIndex(stream);

	delete[] _data;
	_dataSize = stream.size();
	_data = new byte[_dataSize];

	if (!stream.seek(0))
		error("Failed to seek to 0 in the save archive");

	if (!stream.read(_data, _dataSize))
		error("Failed to read %u bytes from save archive", _dataSize);
}

void SaveArchive::loadParty() {
	// Load in the character roster and active party
	Common::SeekableReadStream *chr = createReadStreamForMember("maze.chr");
	Common::Serializer sChr(chr, nullptr);
	_party->_roster.synchronize(sChr);
	delete chr;

	Common::SeekableReadStream *pty = createReadStreamForMember("maze.pty");
	Common::Serializer sPty(pty, nullptr);
	_party->synchronize(sPty);
	delete pty;
}

void SaveArchive::reset(CCArchive *src) {
	Common::MemoryWriteStreamDynamic saveFile(DisposeAfterUse::YES);
	File fIn;
	_newData.clear();

	g_vm->_files->setGameCc(g_vm->getGameID() == GType_DarkSide ? 1 : 0);
	const int RESOURCES[6] = { 0x2A0C, 0x2A1C, 0x2A2C, 0x2A3C, 0x284C, 0x2A5C };
	for (int i = 0; i < 6; ++i) {
		Common::Path filename(Common::String::format("%.4x", RESOURCES[i]));
		if (src->hasFile(filename)) {
			// Read in the next resource
			fIn.open(filename, *src);

			size_t size = fIn.size();
			byte *data = new byte[size];

			if (fIn.read(data, size) != size) {
				delete[] data;
				error("Failed to read %zu bytes from resource '%s' in save archive", size, filename.toString().c_str());
			}

			// Copy it to the combined savefile resource
			saveFile.write(data, size);
			delete[] data;
			fIn.close();
		}
	}

	assert(saveFile.size() > 0);
	Common::MemoryReadStream f(saveFile.getData(), saveFile.size());
	load(f);
}

void SaveArchive::save(Common::WriteStream &s) {
	// Save the character stats and active party
	OutFile chr("maze.chr", this);
	XeenSerializer sChr(nullptr, &chr);
	_party->_roster.synchronize(sChr);
	chr.finalize();

	OutFile pty("maze.pty", this);
	Common::Serializer sPty(nullptr, &pty);
	_party->synchronize(sPty);
	pty.finalize();

	// First caclculate new offsets and total filesize
	_dataSize = _index.size() * 8 + 2;
	for (uint idx = 0; idx < _index.size(); ++idx) {
		_index[idx]._writeOffset = (idx == 0) ? _dataSize :
			_index[idx - 1]._writeOffset + _index[idx - 1]._size;
		_dataSize += _index[idx]._size;
	}

	s.writeUint32LE(_dataSize);

	// Save out the index
	SubWriteStream dataStream(&s);
	saveIndex(dataStream);

	// Save out each resource in turn
	for (uint idx = 0; idx < _index.size(); ++idx) {
		// Get the entry
		Common::SeekableReadStream *entry = createReadStreamForMember(_index[idx]._id);

		size_t size = entry->size();
		byte *data = new byte[size];

		if (entry->read(data, size) != size) {
			delete[] data;
			delete entry;
			error("Failed to read %zu bytes from entry %hu", size, _index[idx]._id);
		}

		// Write it out to the savegame
		assert(dataStream.pos() == _index[idx]._writeOffset);
		dataStream.write(data, size);
		delete[] data;
		delete entry;
	}
}

void SaveArchive::replaceEntry(uint16 id, const byte *data, size_t size) {
	// Delete any prior set entry
	if (_newData.contains(id))
		delete _newData[id];

	// Create a new entry and write out the data to it
	Common::MemoryWriteStreamDynamic *out = new Common::MemoryWriteStreamDynamic(DisposeAfterUse::YES);
	out->write(data, size);
	_newData[id] = out;

	// Update the index with the entry's size for later convenience when creating savegames
	for (uint idx = 0; idx < _index.size(); ++idx) {
		if (_index[idx]._id == id) {
			_index[idx]._size = size;
			break;
		}
	}
}

/*------------------------------------------------------------------------*/

OutFile::OutFile(const Common::Path &filename) :
		_filename(filename), _backingStream(DisposeAfterUse::YES) {
	FileManager &files = *g_vm->_files;
	_archive = files._currentSave;
}

OutFile::OutFile(const Common::Path &filename, SaveArchive *archive) :
	_filename(filename), _archive(archive), _backingStream(DisposeAfterUse::YES) {
}

OutFile::OutFile(const Common::Path &filename, int ccMode) :
		_filename(filename), _backingStream(DisposeAfterUse::YES) {
	FileManager &files = *g_vm->_files;
	g_vm->_files->setGameCc(ccMode);
	_archive = files._currentSave;
}

uint32 OutFile::write(const void *dataPtr, uint32 dataSize) {
	return _backingStream.write(dataPtr, dataSize);
}

int64 OutFile::pos() const {
	return _backingStream.pos();
}

void OutFile::finalize() {
	uint16 id = BaseCCArchive::convertNameToId(_filename);

	_archive->replaceEntry(id, _backingStream.getData(), _backingStream.size());
}

} // End of namespace Xeen
} // End of namespace MM
