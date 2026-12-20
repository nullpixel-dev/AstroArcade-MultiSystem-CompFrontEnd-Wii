// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.

#include "romset.h"

#include "kabuki.h"

#include "cps2crypt.h"

#include "archive.h"

#include <zlib.h>

#include <algorithm>
#include <functional>
#include <filesystem>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace cps2recomp {
void (*g_romProgress)(const char *what) = nullptr; // (the Wii's log: where a load that runs out of memory stops)
static void Progress(const char *what) { if (g_romProgress) g_romProgress(what); }

namespace {
    // A path given as UTF-8 text, as every path here is (the launcher's, and the game's from its command line). Windows
    // reads a narrow path in the system's code page instead, so a folder named with an accent (é, ã, ç) is opened by
    // its wide name there (#223).
    std::filesystem::path PathOf(const std::string &text) {
#ifdef __cpp_char8_t
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
#else
        return std::filesystem::u8path(text);
#endif
    }
    FILE *OpenRead(const std::string &path) {
#ifdef _WIN32
        return _wfopen(PathOf(path).wstring().c_str(), L"rb");
#else
        return fopen(path.c_str(), "rb");
#endif
    }

    RomFile ParseFile(const std::string &item) {
        const size_t colon = item.find(':');
        RomFile file;
        file.name = item.substr(0, colon);
        if (colon != std::string::npos) {
            char *end;
            file.crc = static_cast<uint32_t>(strtoul(item.c_str() + colon + 1, &end, 16));
            file.highFirst = strcmp(end, "/be") == 0;
        }
        return file;
    }

    // "name:crc name:crc ...", where a word may join several files with '+' (RomFile::parts)
    std::vector<RomFile> ParseFiles(const char *text) {
        std::vector<RomFile> files;
        std::istringstream in(text);
        std::string item;
        while (in >> item) {
            if (item.find('+') == std::string::npos) {
                files.push_back(ParseFile(item));
                continue;
            }
            RomFile joined;
            for (size_t at = 0; at <= item.size();) {
                const size_t plus = std::min(item.find('+', at), item.size());
                joined.parts.push_back(ParseFile(item.substr(at, plus - at)));
                at = plus + 1;
            }
            joined.name = joined.parts[0].name;
            files.push_back(joined);
        }
        return files;
    }

    bool ReadWhole(const std::string &path, std::vector<uint8_t> &data) {
        FILE *f = OpenRead(path);
        if (!f) {
            return false;
        }
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        data.resize(size > 0 ? static_cast<size_t>(size) : 0);
        const size_t got = fread(data.data(), 1, data.size(), f);
        fclose(f);
        return got == data.size();
    }

    // Where the set's files are looked for: archives (.zip or .7z) first (by checksum), then loose files in a folder (by name)
    struct Places {
        std::vector<recomp::Archive> zips;
        std::string folder;
    };

    bool ReadFile(const Places &places, const RomFile &file, std::vector<uint8_t> &data, std::string &error) {
        for (const recomp::Archive &zip : places.zips) {
            for (const recomp::Archive::Entry &e : zip.entries) {
                const size_t slash = e.name.find_last_of('/');
                const std::string base = slash == std::string::npos ? e.name : e.name.substr(slash + 1);
                if (file.crc && e.hasCrc ? e.crc == file.crc : base == file.name) {
                    if (zip.Read(e, data) &&
                        (!file.crc || static_cast<uint32_t>(crc32(0, data.data(), static_cast<uInt>(data.size()))) == file.crc)) {
                        return true;
                    }
                    error = "could not unpack " + e.name + " from " + zip.path;
                    return false;
                }
            }
        }
        if (places.folder.empty()) {
            char crc[16];
            snprintf(crc, sizeof(crc), "%08x", file.crc);
            error = "the set has no " + file.name + (file.crc ? std::string(" (CRC32 ") + crc + ")" : std::string()) +
                    " (it may be in the parent set's .zip or .7z, which should be beside this one)";
            return false;
        }
        const std::string path = places.folder + "/" + file.name;
        if (!ReadWhole(path, data)) {
            error = "missing file: " + path;
            return false;
        }
        const uint32_t crc = static_cast<uint32_t>(crc32(0, data.data(), static_cast<uInt>(data.size())));
        if (file.crc && crc != file.crc) {
            char text[160];
            snprintf(text, sizeof(text), "%s is not the file this port is made from (CRC32 %08x, expected %08x)",
                     file.name.c_str(), crc, file.crc);
            error = text;
            return false;
        }
        return true;
    }

    // How big a file is, without reading it (0 if it cannot be told)
    size_t SizeOf(const Places &places, const RomFile &file) {
        for (const recomp::Archive &zip : places.zips) {
            for (const recomp::Archive::Entry &e : zip.entries) {
                const size_t slash = e.name.find_last_of('/');
                const std::string base = slash == std::string::npos ? e.name : e.name.substr(slash + 1);
                if (file.crc && e.hasCrc ? e.crc == file.crc : base == file.name) {
                    return static_cast<size_t>(e.size);
                }
            }
        }
        if (places.folder.empty()) {
            return 0;
        }
        std::error_code failed;
        const auto size = std::filesystem::file_size(PathOf(places.folder + "/" + file.name), failed);
        return failed ? 0 : static_cast<size_t>(size);
    }

    // A file handed over in pieces (a folder's files are read a little at a time: an 8 MB ROM does not need an 8 MB
    // buffer beside the place it is going to). fn(data, offset, size, whole) for each piece; a zip's file comes whole.
    // Checked against its CRC at the end, as ReadFile does.
    bool ReadPieces(const Places &places, const RomFile &file, std::string &error,
                    const std::function<void(const uint8_t *, size_t, size_t, size_t)> &fn) {
        bool inZip = false;
        for (const recomp::Archive &zip : places.zips) {
            for (const recomp::Archive::Entry &e : zip.entries) {
                const size_t slash = e.name.find_last_of('/');
                const std::string base = slash == std::string::npos ? e.name : e.name.substr(slash + 1);
                if (file.crc && e.hasCrc ? e.crc == file.crc : base == file.name) {
                    inZip = true;
                }
            }
        }
        if (inZip || places.folder.empty()) {
            std::vector<uint8_t> whole;
            if (!ReadFile(places, file, whole, error)) {
                return false;
            }
            fn(whole.data(), 0, whole.size(), whole.size());
            return true;
        }
        const std::string path = places.folder + "/" + file.name;
        const size_t whole = SizeOf(places, file);
        FILE *f = whole ? fopen(PathOf(path).c_str(), "rb") : nullptr;
        if (!f) {
            error = "missing file: " + path;
            return false;
        }
        std::vector<uint8_t> piece(256 * 1024);
        uint32_t crc = crc32(0, nullptr, 0);
        size_t at = 0;
        while (at < whole) {
            const size_t want = std::min(piece.size(), whole - at);
            if (fread(piece.data(), 1, want, f) != want) {
                fclose(f);
                error = "could not read " + path;
                return false;
            }
            crc = static_cast<uint32_t>(crc32(crc, piece.data(), static_cast<uInt>(want)));
            fn(piece.data(), at, want, whole);
            at += want;
        }
        fclose(f);
        if (file.crc && crc != file.crc) {
            char text[160];
            snprintf(text, sizeof(text), "%s is not the file this port is made from (CRC32 %08x, expected %08x)",
                     file.name.c_str(), crc, file.crc);
            error = text;
            return false;
        }
        return true;
    }

    // The graphics ROMs' address lines are wired in a shuffled order; this undoes it for one bank
    // (the same recursive swap as MAME's cps2 driver)
    void Unshuffle(uint64_t *buf, size_t len) {
        if (len == 2) {
            return;
        }
        len /= 2;
        Unshuffle(buf, len);
        Unshuffle(buf + len, len);
        for (size_t i = 0; i < len / 2; i++) {
            const uint64_t t = buf[len / 2 + i];
            buf[len / 2 + i] = buf[len + i];
            buf[len + i] = t;
        }
    }

    // The key file: ten 16-bit words, bit-reversed and rotated (as MAME reads it)
    bool DecodeKey(const std::vector<uint8_t> &file, RomSet &set) {
        if (file.size() < 20) {
            return false;
        }
        uint16_t decoded[10] = {};
        for (int b = 0; b < 10 * 16; b++) {
            const int bit = (317 - b) % 160;
            if ((file[bit / 8] >> ((bit ^ 7) % 8)) & 1) {
                decoded[b / 16] |= (0x8000 >> (b % 16));
            }
        }
        set.key[0] = (static_cast<uint32_t>(decoded[0]) << 16) | decoded[1];
        set.key[1] = (static_cast<uint32_t>(decoded[2]) << 16) | decoded[3];
        set.encryptedEnd = (((~decoded[9] & 0x3FFu) << 14) | 0x3FFF) + 1;
        // A "phoenix" (dead or suicided board's) key, every bit set: MAME takes the enciphered range as FF0000-FFFFFF,
        // past the program ROM, so nothing in it is enciphered (the community's CPS-2 sets made from scratch use one)
        if (decoded[9] == 0xFFFF) {
            set.encryptedEnd = 0;
        }
        return true;
    }
    // A file of the set to read a piece at a time: its stored zip entry (read from the archive as asked), or the loose file
    bool OpenSource(const Places &places, const RomFile &file, PagedFile::Read &read, uint64_t &size, std::string &error) {
        for (const recomp::Archive &zip : places.zips) {
            for (const recomp::Archive::Entry &e : zip.entries) {
                const size_t slash = e.name.find_last_of('/');
                const std::string base = slash == std::string::npos ? e.name : e.name.substr(slash + 1);
                if (file.crc && e.hasCrc ? e.crc == file.crc : base == file.name) {
                    std::shared_ptr<recomp::ArchiveFile> in(zip.OpenFile(e).release());
                    if (!in) {
                        error = file.name + " cannot be read a piece at a time";
                        return false;
                    }
                    size = in->size;
                    read = [in](uint64_t at, uint8_t *out, size_t n) { return in->ReadAt(at, out, n); };
                    return true;
                }
            }
        }
        if (!places.folder.empty()) {
            const std::string path = places.folder + "/" + file.name;
            std::shared_ptr<FILE> f(fopen(PathOf(path).c_str(), "rb"), [](FILE *p) { if (p) fclose(p); });
            if (f) {
                fseek(f.get(), 0, SEEK_END);
                size = static_cast<uint64_t>(ftell(f.get()));
                read = [f](uint64_t at, uint8_t *out, size_t n) {
                    return fseek(f.get(), static_cast<long>(at), SEEK_SET) == 0 && fread(out, 1, n, f.get()) == n;
                };
                return true;
            }
        }
        error = "missing file: " + file.name;
        return false;
    }

    // The CPS+ extra graphics in the order the video wants them, in a file of their own (a bank at a time: the shuffle
    // is within a bank of 2 MiB). Made once; written under another name and renamed, so that a file there is whole.
    bool MakeGraphicsFile(const Places &places, const RomFile &file, const std::string &path, std::string &error, bool unshuffle = true) {
        PagedFile::Read read;
        uint64_t size = 0;
        if (!OpenSource(places, file, read, size, error)) {
            return false;
        }
        if (FILE *have = fopen(PathOf(path).c_str(), "rb")) {
            fseek(have, 0, SEEK_END);
            const uint64_t there = static_cast<uint64_t>(ftell(have));
            fclose(have);
            if (there == size) {
                return true;
            }
        }
        const std::string part = path + ".part";
        FILE *out = fopen(PathOf(part).c_str(), "wb");
        if (!out) {
            error = "cannot write " + part;
            return false;
        }
        const size_t bank = 0x200000;
        std::vector<uint64_t> words(bank / 8);
        for (uint64_t at = 0; at < size; at += bank) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(bank, size - at));
            if (!read(at, reinterpret_cast<uint8_t *>(words.data()), n)) {
                error = "cannot read " + file.name;
                fclose(out);
                return false;
            }
            if (unshuffle && n == bank) {
                Unshuffle(words.data(), bank / 8);
            }
            if (fwrite(words.data(), 1, n, out) != n) {
                error = "cannot write " + part + " (is the card full?)";
                fclose(out);
                return false;
            }
            Progress("making the graphics file");
        }
        if (fclose(out) != 0) {
            error = "cannot write " + part;
            return false;
        }
        remove(PathOf(path).c_str());
        if (rename(PathOf(part).c_str(), PathOf(path).c_str()) != 0) {
            error = "cannot rename " + part;
            return false;
        }
        return true;
    }
} // namespace

namespace {
// The stock graphics (groups of four files, two bytes of each 64-bit word from each) in order, in a file of their own, a
// bank (2 MiB: 512 KiB of each file) at a time. Made once, like MakeGraphicsFile.
bool MakeStockGraphicsFile(const Places &places, const std::vector<RomFile> &files, const std::string &path, std::string &error) {
    if (files.empty() || files.size() % 4) {
        error = "CPS+ streaming wants the stock graphics in groups of four files";
        return false;
    }
    struct Source {
        PagedFile::Read read;
        uint64_t size = 0;
    };
    std::vector<Source> source(files.size());
    uint64_t total = 0;
    for (size_t g = 0; g < files.size(); g += 4) {
        for (size_t n = 0; n < 4; n++) {
            if (!files[g + n].parts.empty()) {
                error = "CPS+ streaming wants plain graphics files";
                return false;
            }
            Source &src = source[g + n];
            if (!OpenSource(places, files[g + n], src.read, src.size, error)) {
                return false;
            }
            if (src.size != source[g].size || src.size % 0x80000) {
                error = "graphics files of different sizes";
                return false;
            }
        }
        total += source[g].size * 4;
    }
    if (FILE *have = fopen(PathOf(path).c_str(), "rb")) {
        fseek(have, 0, SEEK_END);
        const uint64_t there = static_cast<uint64_t>(ftell(have));
        fclose(have);
        if (there == total) {
            return true;
        }
    }
    const std::string part = path + ".part";
    FILE *out = fopen(PathOf(part).c_str(), "wb");
    if (!out) {
        error = "cannot write " + part;
        return false;
    }
    const size_t bank = 0x200000, piece = bank / 4;
    std::vector<uint64_t> words(bank / 8);
    std::vector<uint8_t> in(piece);
    uint8_t *bytes = reinterpret_cast<uint8_t *>(words.data());
    for (size_t g = 0; g < files.size(); g += 4) {
        for (uint64_t off = 0; off < source[g].size; off += piece) {
            for (size_t n = 0; n < 4; n++) {
                if (!source[g + n].read(off, in.data(), piece)) {
                    error = "cannot read " + files[g + n].name;
                    fclose(out);
                    return false;
                }
                for (size_t i = 0; i + 1 < piece; i += 2) {
                    bytes[i * 4 + n * 2] = in[i];
                    bytes[i * 4 + n * 2 + 1] = in[i + 1];
                }
            }
            Unshuffle(words.data(), bank / 8);
            if (fwrite(words.data(), 1, bank, out) != bank) {
                error = "cannot write " + part + " (is the card full?)";
                fclose(out);
                return false;
            }
            Progress("making the stock graphics file");
        }
    }
    if (fclose(out) != 0) {
        error = "cannot write " + part;
        return false;
    }
    remove(PathOf(path).c_str());
    if (rename(PathOf(part).c_str(), PathOf(path).c_str()) != 0) {
        error = "cannot rename " + part;
        return false;
    }
    return true;
}
} // namespace

bool MakeGfxTable(const Board &board, GfxTable &table) {
    table.on = false;
    if (board.gfxMap.empty()) {
        return true;
    }
    for (const GfxRange &range : board.gfxMap) {
        if (range.start % GfxTable::kStep || (range.end + 1) % GfxTable::kStep || range.end / GfxTable::kStep >= GfxTable::kEntries) {
            return false;
        }
    }
    static const uint8_t kKinds[4] = {GfxRange::kObjects, GfxRange::kScroll1, GfxRange::kScroll2, GfxRange::kScroll3};
    for (int kind = 0; kind < 4; kind++) {
        for (uint32_t entry = 0; entry < GfxTable::kEntries; entry++) {
            table.base[kind][entry] = -1;
            table.mask[kind][entry] = 0;
            const uint32_t unit = entry * GfxTable::kStep;
            // (the first range that has it, as the board model's MapTile takes it)
            for (const GfxRange &range : board.gfxMap) {
                if ((range.kinds & kKinds[kind]) && unit >= range.start && unit <= range.end) {
                    uint32_t base = 0;
                    for (unsigned b = 0; b < range.bank; b++) {
                        base += board.gfxBanks[b];
                    }
                    table.base[kind][entry] = static_cast<int32_t>(base);
                    table.mask[kind][entry] = board.gfxBanks[range.bank] - 1;
                    break;
                }
            }
        }
    }
    table.on = true;
    return true;
}

bool ParseGfxMap(const char *text, Board &board) {
    board.gfxMap.clear();
    std::fill(std::begin(board.gfxBanks), std::end(board.gfxBanks), 0u);
    std::istringstream words(text);
    std::string word;
    unsigned banks = 0;
    while (words >> word && word != "|") {
        if (banks == 4) {
            return false;
        }
        board.gfxBanks[banks++] = static_cast<uint32_t>(strtoul(word.c_str(), nullptr, 16));
    }
    while (words >> word) {
        GfxRange range;
        unsigned long start, end, bank;
        char kind[16];
        if (sscanf(word.c_str(), "%15[a-z0-9]:%lx-%lx:%lu", kind, &start, &end, &bank) != 4 || bank >= banks || end < start) {
            return false;
        }
        const std::string name = kind;
        range.kinds = name == "objects" ? GfxRange::kObjects
                      : name == "scroll1" ? GfxRange::kScroll1
                      : name == "scroll2" ? GfxRange::kScroll2
                      : name == "scroll3" ? GfxRange::kScroll3
                                          : 0;
        if (!range.kinds) {
            return false;
        }
        range.start = static_cast<uint32_t>(start);
        range.end = static_cast<uint32_t>(end);
        range.bank = static_cast<unsigned>(bank);
        board.gfxMap.push_back(range);
    }
    return true;
}

RomList ParseRomList(const char *program, const char *graphics, const char *soundProgram, const char *samples,
                     const char *key, const char *set, const char *parent, const char *board, const char *cpsB, const char *others) {
    RomList list;
    {
        // ("cps1", or "cps1-classic": a CPS-1 with no QSound; and "pairs=N" after it: Board::programPairs)
        std::istringstream words(board);
        std::string word;
        words >> word;
        list.board.cps1 = word == "cps1" || word == "cps1-classic";
        list.board.qsound = word != "cps1-classic";
        while (words >> word) {
            if (word.rfind("pairs=", 0) == 0) {
                list.board.programPairs = atoi(word.c_str() + 6);
            }
            if (word == "output_mirror") {
                list.board.outputMirror = true;
            }
        }
    }
    if (list.board.cps1) {
        // (cps_b: layer control, four priority masks, palette control, three enable bits; hex bytes; and, for a chip
        // with an ID register, its offset and value)
        unsigned values[11];
        int count = 0;
        for (const char *at = cpsB; *at && count < 11;) {
            char *end;
            const unsigned long value = strtoul(at, &end, 16);
            if (end == at) {
                break;
            }
            values[count++] = static_cast<unsigned>(value);
            at = end;
        }
        if (count == 11) {
            list.board.idRegister = static_cast<uint8_t>(values[9]);
            list.board.idValue = static_cast<uint16_t>(values[10]);
        }
        if (count >= 9) {
            list.board.layerControl = static_cast<uint8_t>(values[0]);
            for (int n = 0; n < 4; n++) {
                list.board.priority[n] = static_cast<uint8_t>(values[1 + n]);
            }
            list.board.paletteControl = static_cast<uint8_t>(values[5]);
            for (int n = 0; n < 3; n++) {
                list.board.enable[n] = static_cast<uint8_t>(values[6 + n]);
            }
        }
    }
    list.set = set;
    list.parent = parent;
    list.program = ParseFiles(program);
    if (graphics[0] == '@') {
        char *end;
        list.graphicsBase = strtoul(graphics + 1, &end, 16);
        graphics = end;
    }
    list.graphics = ParseFiles(graphics);
    list.soundProgram = ParseFiles(soundProgram);
    list.samples = ParseFiles(samples);
    list.key = ParseFiles(key);
    {
        // (CPS+: the files the stock board does not have are named "plus/name")
        auto take = [](std::vector<RomFile> &from, std::vector<RomFile> &to) {
            for (auto it = from.begin(); it != from.end();) {
                if (it->name.rfind("plus/", 0) == 0) {
                    it->name.erase(0, 5);
                    to.push_back(*it);
                    it = from.erase(it);
                } else {
                    ++it;
                }
            }
        };
        take(list.program, list.plusProgram);
        take(list.graphics, list.plusGraphics);
        take(list.samples, list.plusSamples);
    }
    // (others: "set | name | program | key", " || " between two)
    const std::string all = others ? others : "";
    for (size_t at = 0; at < all.size();) {
        const size_t end = std::min(all.find(" || ", at), all.size());
        std::vector<std::string> parts;
        for (size_t from = at; from <= end;) {
            const size_t bar = std::min(all.find('|', from), end);
            std::string part = all.substr(from, bar - from);
            part.erase(0, part.find_first_not_of(' '));
            part.erase(part.find_last_not_of(' ') + 1);
            parts.push_back(part);
            from = bar + 1;
        }
        if (parts.size() == 4 && !parts[0].empty()) {
            list.others.push_back({parts[0], parts[1], ParseFiles(parts[2].c_str()), ParseFiles(parts[3].c_str())});
        }
        at = end + 4;
    }
    return list;
}

bool LoadRomSet(const std::string &path, const RomList &list, RomSet &set, std::string &error) {
    std::vector<uint8_t> data;
    Places folder;
    {
        std::error_code missing;
        const std::filesystem::file_status info = std::filesystem::status(PathOf(path), missing);
        if (missing || !std::filesystem::exists(info)) {
            error = "there is no " + path;
            return false;
        }
        std::vector<std::string> zips;
        std::string beside;
        if (std::filesystem::is_directory(info)) {
            folder.folder = path;
            beside = path;
        } else {
            zips.push_back(path);
            const size_t slash = path.find_last_of("/\\");
            beside = slash == std::string::npos ? "." : path.substr(0, slash);
        }
        std::vector<std::string> names = {list.set, list.parent};
        for (const RomList::Other &other : list.others) {
            names.push_back(other.set);
        }
        for (const std::string &name : names) {
            for (const std::string &archive : recomp::ArchivePaths(beside, name)) {
                if (!name.empty() && archive != path && std::filesystem::exists(PathOf(archive), missing)) {
                    zips.push_back(archive);
                }
            }
        }
        for (size_t n = 0; n < zips.size(); n++) {
            recomp::Archive zip;
            if (zip.Open(zips[n])) {
                folder.zips.push_back(std::move(zip));
            } else if (n == 0 && folder.folder.empty()) {
                error = path + " is not a zip or 7z file";
                return false;
            }
        }
    }

    // The big buffers first, in one go, while memory is empty: the Wii's allocator never moves anything, and a set with
    // 32 MB of graphics and 8 MB of samples will not find room for them once the smaller things are in place. The
    // temporary buffers then come out of what is left.
    {
        auto total = [&](const std::vector<RomFile> &files) {
            size_t sum = 0;
            for (const RomFile &file : files) {
                if (file.parts.empty()) {
                    sum += SizeOf(folder, file);
                } else {
                    for (const RomFile &part : file.parts) {
                        sum += SizeOf(folder, part);
                    }
                }
            }
            return sum;
        };
        const size_t graphics = total(list.graphics), samples = total(list.samples), program = total(list.program);
        // (CPS+ on the Wii: the graphics are streamed from a file of their own, nothing to hold)
        const bool streamedGraphics = list.streamPlus && !list.plusGraphics.empty() && !getenv("CPS2_NO_STOCK_STREAM");
        if (graphics && !streamedGraphics) {
            set.graphics.reserve(list.graphicsBase + graphics);
        }
        if (samples) {
            set.samples.reserve(samples);
        }
        if (program) {
            set.program.reserve(program);
            if (!list.board.cps1) {
                set.opcodes.reserve(program);
            }
        }
    }

    // Program: the files hold each 16-bit word low byte first; the set's own, else one of its others' (the first
    // whose files are all there), with its key
    auto readProgram = [&](const std::vector<RomFile> &program, const std::vector<RomFile> &key, std::string &why) {
        set.program.clear();
        for (size_t n = 0; n < program.size(); n++) {
            // (two joined files: the words' even bytes, then their odd ones, as board's pairs=N has the game's own set's)
            if (!program[n].parts.empty()) {
                std::vector<uint8_t> odd;
                if (program[n].parts.size() != 2) {
                    why = "game.cfg: the program joins files only in pairs";
                    return false;
                }
                if (!ReadFile(folder, program[n].parts[0], data, why)) {
                    return false;
                }
                odd.swap(data);
                if (!ReadFile(folder, program[n].parts[1], data, why)) {
                    return false;
                }
                odd.swap(data); // (data: the even bytes)
                for (size_t i = 0; i < data.size() && i < odd.size(); i++) {
                    set.program.push_back(data[i]);
                    set.program.push_back(odd[i]);
                }
                continue;
            }
            if (!ReadFile(folder, program[n], data, why)) {
                return false;
            }
            if (n == 0) {
                set.program.reserve(data.size() * program.size()); // (once: growing by doubling needs room for the old and the new at the same time)
            }
            if (static_cast<int>(n) < 2 * list.board.programPairs) {
                // (a pair: this file's bytes are the words' even ones, the next file's the odd ones)
                std::vector<uint8_t> odd;
                if (n + 1 >= program.size() || !ReadFile(folder, program[n + 1], odd, why)) {
                    return false;
                }
                for (size_t i = 0; i < data.size() && i < odd.size(); i++) {
                    set.program.push_back(data[i]);
                    set.program.push_back(odd[i]);
                }
                n++;
                continue;
            }
            for (size_t i = 0; i + 1 < data.size(); i += 2) {
                set.program.push_back(data[program[n].highFirst ? i : i + 1]);
                set.program.push_back(data[program[n].highFirst ? i + 1 : i]);
            }
        }

        if (list.board.cps1) {
            return true;
        }
        if (key.empty() || !ReadFile(folder, key[0], data, why) || !DecodeKey(data, set)) {
            if (why.empty()) {
                why = "the key file is not a CPS-2 key";
            }
            return false;
        }
        return true;
    };
    // (the set the zip or folder chosen is named for comes first: mvscj.zip is that set, even with the set's own zip
    // beside it, which a collection of split sets keeps the files they share in)
    std::string chosen = path;
    while (!chosen.empty() && (chosen.back() == '/' || chosen.back() == '\\')) {
        chosen.pop_back();
    }
    chosen = chosen.substr(chosen.find_last_of("/\\") + 1);
    chosen = recomp::WithoutArchiveEnding(chosen);
    std::vector<const RomList::Other *> order;
    for (const RomList::Other &other : list.others) {
        if (other.set == chosen) {
            order.insert(order.begin(), &other);
        } else {
            order.push_back(&other);
        }
    }
    auto take = [&](const RomList::Other &other) {
        std::string why;
        if (!readProgram(other.program, other.key, why)) {
            return false;
        }
        set.set = other.set;
        set.name = other.name;
        return true;
    };
    set.set = list.set;
    if (order.empty() || order[0]->set != chosen || !take(*order[0])) {
        if (!readProgram(list.program, list.key, error)) {
            if (std::none_of(order.begin(), order.end(), [&](const RomList::Other *other) { return take(*other); })) {
                return false; // (what was missing of the set's own)
            }
            error.clear();
        }
    }

    set.board = list.board;
    if (list.board.cps1) {
        set.opcodes = set.program; // (a CPS-1's program is not enciphered)
    }
    if (!list.board.cps1) {
        const size_t words = set.program.size() / 2;
        set.opcodes.resize(set.program.size()); // (the deciphered words are written straight into it, then turned into bytes in place: the Wii has no room for another copy)
        {
            std::vector<uint16_t> in(words);
            for (size_t i = 0; i < words; i++) {
                in[i] = static_cast<uint16_t>((set.program[i * 2] << 8) | set.program[i * 2 + 1]);
            }
            DecryptProgram(in.data(), reinterpret_cast<uint16_t *>(set.opcodes.data()), words, set.key, 0, set.encryptedEnd / 2);
        }
        for (size_t i = 0; i < words; i++) {
            const uint16_t w = reinterpret_cast<const uint16_t *>(set.opcodes.data())[i];
            set.opcodes[i * 2] = static_cast<uint8_t>(w >> 8);
            set.opcodes[i * 2 + 1] = static_cast<uint8_t>(w);
        }
        // Street Fighter Alpha 2 EX (the Arcade Patches rc5 patch): the patch's routine for the endings, at 0FAD5C, ends
        // with jmp $12794, two bytes into the routine that builds the object list (012792, tst.b 0x118(a5)). There the
        // 68000 reads btst d0,(a0)+, so the list is built only on frames when that bit of the patch's ROM is clear and the
        // ending text (objects) moves in jumps of 2 or 3 pixels while the picture behind it scrolls smoothly. The jump is
        // made to go to the routine's start, as every other one does, and the text moves a pixel every 4 frames.
        static const uint8_t kEndingJump[] = {0x4E, 0xB9, 0x00, 0x01, 0xEC, 0xEA, 0x4E, 0xF9, 0x00, 0x01, 0x27, 0x94};
        constexpr size_t kEndingJumpAt = 0x0FAD72;
        if (set.set == "sfa2ex" && set.opcodes.size() >= kEndingJumpAt + sizeof kEndingJump &&
            std::equal(std::begin(kEndingJump), std::end(kEndingJump), set.opcodes.begin() + kEndingJumpAt)) {
            set.opcodes[kEndingJumpAt + 11] = 0x92;
        }
    }

    // Graphics: four files side by side make 64-bit words, two bytes from each; or eight joined files, one byte from
    // each
    Progress("program done");
    set.graphics.assign(list.graphicsBase, 0);
    const bool streamStock = list.streamPlus && !list.plusGraphics.empty() && !getenv("CPS2_NO_STOCK_STREAM"); // (the env: for testing against the stock graphics held) // (CPS+ on the Wii: the stock graphics are read a page at a time too)
    for (size_t group = 0; group < list.graphics.size() && !streamStock;) {
        if (!list.graphics[group].parts.empty()) {
            const std::vector<RomFile> &parts = list.graphics[group].parts;
            if (parts.size() != 8) {
                error = "game.cfg: the graphics join files only in eights";
                return false;
            }
            const size_t base = set.graphics.size();
            size_t size0 = 0;
            for (int n = 0; n < 8; n++) { // (a piece at a time: the Wii has little memory to spare)
                size_t seen = 0;
                if (!ReadPieces(folder, parts[n], error, [&](const uint8_t *d, size_t off, size_t len, size_t whole) {
                        if (n == 0 && off == 0) {
                            size0 = whole;
                            set.graphics.reserve(base + size0 * 8); // (already done for all of them, above, when the sizes could be told)
                            set.graphics.resize(base + size0 * 8);
                        }
                        if (whole == size0) {
                            for (size_t i = 0; i < len; i++) {
                                set.graphics[base + (off + i) * 8 + n] = d[i];
                            }
                        }
                        seen = whole;
                    })) {
                    return false;
                }
                if (seen != size0) {
                    error = "graphics files of different sizes";
                    return false;
                }
            }
            group++;
            continue;
        }
        if (group + 3 >= list.graphics.size()) {
            break; // (as before: a group of four not finished is left out)
        }
        for (size_t n = 1; n < 4; n++) {
            if (!list.graphics[group + n].parts.empty()) {
                error = "game.cfg: eight joined graphics files in the middle of a group of four";
                return false;
            }
        }
        const size_t base = set.graphics.size();
        size_t size0 = 0;
        for (int n = 0; n < 4; n++) { // (a piece at a time, into a buffer reserved for all the groups)
            size_t seen = 0;
            if (!ReadPieces(folder, list.graphics[group + n], error, [&](const uint8_t *d, size_t off, size_t len, size_t whole) {
                    if (n == 0 && off == 0) {
                        size0 = whole;
                        set.graphics.reserve(base + size0 * 4);
                        set.graphics.resize(base + size0 * 4);
                    }
                    if (whole == size0) {
                        for (size_t i = 0; i + 1 < len; i += 2) {
                            set.graphics[base + (off + i) * 4 + n * 2] = d[i];
                            set.graphics[base + (off + i) * 4 + n * 2 + 1] = d[i + 1];
                        }
                    }
                    seen = whole;
                })) {
                return false;
            }
            if (seen != size0) {
                error = "graphics files of different sizes";
                return false;
            }
        }
        group += 4;
        Progress("graphics group");
    }
    Progress("graphics read");
    if (!list.board.cps1 && !streamStock) { // (a CPS-2's graphics ROMs have their tiles in another order)
        const size_t bank = 0x200000;
        std::vector<uint64_t> words(bank / 8);
        for (size_t at = 0; at + bank <= set.graphics.size(); at += bank) {
            memcpy(words.data(), &set.graphics[at], bank);
            Unshuffle(words.data(), bank / 8);
            memcpy(&set.graphics[at], words.data(), bank);
        }
    }

    Progress("graphics unshuffled");
    set.soundProgram.clear();
    for (const RomFile &file : list.soundProgram) {
        if (!ReadFile(folder, file, data, error)) {
            return false;
        }
        set.soundProgram.insert(set.soundProgram.end(), data.begin(), data.end());
    }

    // A CPS-1's sound program is enciphered (Kabuki): its key is worked out from the program itself (kabuki.h). The
    // classic CPS-1's is not
    set.soundOpcodes.clear();
    if (list.board.cps1 && list.board.qsound) {
        KabukiKey kabuki;
        if (set.soundProgram.size() < 0x8000) {
            error = "the sound program's cipher could not be worked out (is it the right ROM set?)";
            return false;
        }
        // Working the key out takes a second on a computer and about a minute on a Wii, so it is kept beside the ROM
        // set (<set>.kabuki) the first time and read back after that. A hash of the program's first bytes says that
        // the kept key is for this very program.
        uint32_t sum = 2166136261u;
        for (size_t i = 0; i < 0x400; i++) sum = (sum ^ set.soundProgram[i]) * 16777619u;
        const std::string cachePath = path + ".kabuki";
        bool have = false;
#if defined(GEKKO)
        if (FILE *kf = fopen(cachePath.c_str(), "r")) {
            unsigned h = 0, s1 = 0, s2 = 0, ad = 0, xk = 0;
            if (fscanf(kf, "%x %x %x %x %x", &h, &s1, &s2, &ad, &xk) == 5 && h == sum) {
                kabuki.swap1 = s1; kabuki.swap2 = s2; kabuki.address = (uint16_t)ad; kabuki.xorKey = (uint8_t)xk;
                have = true;
            }
            fclose(kf);
        }
#endif
        if (!have) {
            if (!FindKabukiKey(set.soundProgram.data(), set.soundProgram.size(), kabuki)) {
                error = "the sound program's cipher could not be worked out (is it the right ROM set?)";
                return false;
            }
#if defined(GEKKO)
            if (FILE *kf = fopen(cachePath.c_str(), "w")) {
                fprintf(kf, "%x %x %x %x %x\n", sum, (unsigned)kabuki.swap1, (unsigned)kabuki.swap2, (unsigned)kabuki.address, (unsigned)kabuki.xorKey);
                fclose(kf);
            }
#endif
        }
        set.soundOpcodes.resize(0x8000);
        std::vector<uint8_t> plain(0x8000);
        KabukiDecode(set.soundProgram.data(), 0x8000, kabuki, set.soundOpcodes.data(), plain.data());
        std::copy(plain.begin(), plain.end(), set.soundProgram.begin());
    }

    Progress("sound program done");
    // Samples: on a CPS-2, 16-bit words low byte first, like the program; on a CPS-1, bytes as they are
    set.samples.clear();
    std::vector<uint8_t>().swap(data); // (let go of the last file read: the Wii's memory is tight)
    for (const RomFile &file : list.samples) {
        if (!ReadPieces(folder, file, error, [&](const uint8_t *d, size_t, size_t len, size_t whole) {
                if (set.samples.capacity() == 0) {
                    set.samples.reserve(whole * list.samples.size());
                }
                for (size_t i = 0; i + 1 < len; i += 2) {
                    set.samples.push_back(d[list.board.cps1 ? i : i + 1]);
                    set.samples.push_back(d[list.board.cps1 ? i + 1 : i]);
                }
            })) {
            return false;
        }
    }
    Progress("samples done");
    if (!list.plusProgram.empty() || !list.plusGraphics.empty()) { // (Ultra Street Fighter II: extra graphics and samples, no extra program)
        // CPS+: the program windows (words low byte first on the chips, like the program), the extra graphics, the
        // extra samples
        set.plus = std::make_shared<RomSet>();
        if (list.plusProgram.size() > 2) {
            error = "game.cfg: CPS+ program windows are one or two 4 MiB files";
            return false;
        }
        // (A00000-DFFFFF: the first file; E00000-FEFFFF: the second's first 1F0000 bytes; 500000-5FFFFF: its 200000 on)
        auto swapped = [](std::vector<uint8_t> &v) {
            for (size_t i = 0; i + 1 < v.size(); i += 2) {
                std::swap(v[i], v[i + 1]);
            }
        };
        for (size_t n = 0; n < list.plusProgram.size(); n++) {
            if (!ReadFile(folder, list.plusProgram[n], data, error)) {
                return false;
            }
            if (data.size() != 0x400000) {
                error = "game.cfg: CPS+ program windows are 4 MiB files";
                return false;
            }
            swapped(data);
            if (n == 0) { // (one file: A00000-DFFFFF only, as Cyberbots EX has)
                set.plus->program.reserve(0x5F0000);
                set.plus->program.assign(data.begin(), data.end());
            } else {
                set.plus->program.insert(set.plus->program.end(), data.begin(), data.begin() + 0x1F0000);
                set.windowF.assign(data.begin() + 0x200000, data.begin() + 0x300000);
            }
        }
        std::vector<uint8_t>().swap(data);
        // (plain: its opcodes are its program's bytes; Machine reads the program for them, no second copy)
        Progress("program windows done");
        if (list.streamPlus) {
            // Streamed: the graphics from a file kept beside the set (made the first time), the samples from the set's own file
            if (list.sidecar.empty() || list.plusGraphics.empty() || list.plusSamples.size() != 1) {
                error = "CPS+ streaming needs a place for its graphics file";
                return false;
            }
            const std::string gfxPath = list.sidecar + ".gfxext";
            if (!MakeGraphicsFile(folder, list.plusGraphics[0], gfxPath, error)) {
                return false;
            }
            PagedFile::Read gfxRead, sndRead;
            uint64_t gfxSize = 0, sndSize = 0;
            {
                std::shared_ptr<FILE> f(fopen(PathOf(gfxPath).c_str(), "rb"), [](FILE *p) { if (p) fclose(p); });
                if (!f) {
                    error = "cannot read " + gfxPath;
                    return false;
                }
                fseek(f.get(), 0, SEEK_END);
                gfxSize = static_cast<uint64_t>(ftell(f.get()));
                gfxRead = [f](uint64_t at, uint8_t *out, size_t n) {
                    return fseek(f.get(), static_cast<long>(at), SEEK_SET) == 0 && fread(out, 1, n, f.get()) == n;
                };
            }
            // (the samples: a zip's file is packed, and a page of it is found by unpacking from its start, 100 ms and more on a
            // Wii: so they too are kept whole in a file beside the set, made the first time)
            {
                const std::string sndPath = list.sidecar + ".sndext";
                if (!MakeGraphicsFile(folder, list.plusSamples[0], sndPath, error, false)) {
                    return false;
                }
                std::shared_ptr<FILE> f(fopen(PathOf(sndPath).c_str(), "rb"), [](FILE *p) { if (p) fclose(p); });
                if (!f) {
                    error = "cannot read " + sndPath;
                    return false;
                }
                fseek(f.get(), 0, SEEK_END);
                sndSize = static_cast<uint64_t>(ftell(f.get()));
                sndRead = [f](uint64_t at, uint8_t *out, size_t n) {
                    return fseek(f.get(), static_cast<long>(at), SEEK_SET) == 0 && fread(out, 1, n, f.get()) == n;
                };
            }
            if (streamStock) {
                const std::string basePath = list.sidecar + ".gfxbase";
                if (!MakeStockGraphicsFile(folder, list.graphics, basePath, error)) {
                    return false;
                }
                std::shared_ptr<FILE> f(fopen(PathOf(basePath).c_str(), "rb"), [](FILE *p) { if (p) fclose(p); });
                if (!f) {
                    error = "cannot read " + basePath;
                    return false;
                }
                fseek(f.get(), 0, SEEK_END);
                const uint64_t baseSize = static_cast<uint64_t>(ftell(f.get()));
                PagedFile::Read baseRead = [f](uint64_t at, uint8_t *out, size_t n) {
                    return fseek(f.get(), static_cast<long>(at), SEEK_SET) == 0 && fread(out, 1, n, f.get()) == n;
                };
                set.graphicsFile = std::make_shared<PagedFile>(baseRead, baseSize, list.gfxPageSize, list.stockPages);
            }
            set.plusGraphicsFile = std::make_shared<PagedFile>(gfxRead, gfxSize, list.gfxPageSize, list.gfxPages);
            set.plusSamplesFile = std::make_shared<PagedFile>(sndRead, sndSize, list.sndPageSize, list.sndPages);
            Progress("streaming files ready");
        } else {
            if (!list.plusGraphics.empty()) {
                if (!ReadFile(folder, list.plusGraphics[0], set.plus->graphics, error)) {
                    return false;
                }
                std::vector<uint64_t> words(0x200000 / 8);
                for (size_t at = 0; at + 0x200000 <= set.plus->graphics.size(); at += 0x200000) {
                    memcpy(words.data(), &set.plus->graphics[at], 0x200000);
                    Unshuffle(words.data(), 0x200000 / 8);
                    memcpy(&set.plus->graphics[at], words.data(), 0x200000);
                }
            }
            for (const RomFile &file : list.plusSamples) {
                if (!ReadFile(folder, file, data, error)) {
                    return false;
                }
                set.samples.insert(set.samples.end(), data.begin(), data.end());
            }
        }
    }
    return true;
}

bool LoadFromArchive(const std::string &name, const RomList &list, RomSet &set, std::string &firstError) {
    bool first = true, said = false;
    for (const std::string &archive : recomp::ArchivePaths("", name)) {
        std::string error;
        if (LoadRomSet(archive, list, set, error)) {
            return true;
        }
        std::error_code missing;
        if (first || !said) {
            const bool there = std::filesystem::exists(PathOf(archive), missing);
            if (first || there) {
                firstError = error;
                said = there;
            }
        }
        first = false;
    }
    return false;
}

} // namespace cps2recomp
