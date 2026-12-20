// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// The CPS-2 board as the game's code needs it: the 68000 and what it is wired to (ROM, RAM, the video
// chips' registers and memory, the object memory, inputs, the settings EEPROM), the Z80 with the QSound
// chip, and the timing that ties them: 262 raster lines a frame, an interrupt at the start of vertical
// blanking and the raster interrupts the game asks for. Or a CPS-1 with QSound (RomSet::board): a 12 MHz 68000,
// its objects in the video memory, inputs, settings memory and the sound CPU's memory where that board has them,
// no raster interrupts, and the Z80 running from the start with its program deciphered (Kabuki).
//
// It is not a model of the board's timing: a line is a fixed amount of CPU time, and the picture's lines
// are drawn as they pass. The hardware facts follow MAME's cps2 driver (BSD-3-Clause).
#pragma once

#include <cstdio>
#include <cstdlib>

#include "../sound/driver.h"
#include "../sound/qsound.h"
#include "../sound/z80.h"
#include "../video/video.h"
#include "cps1_sound.h"
#include "cdmusic.h"
#include "eeprom.h"
#include "m68k.h"
#include "romset.h"
#include "sound_board.h"
#include "soundtrack.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace cps2recomp {

// A player's controls, as bits that are 1 while pressed
enum Button : uint16_t {
    kRight = 1 << 0,
    kLeft = 1 << 1,
    kDown = 1 << 2,
    kUp = 1 << 3,
    kPunch1 = 1 << 4, // light, medium, hard
    kPunch2 = 1 << 5,
    kPunch3 = 1 << 6,
    kKick1 = 1 << 7,
    kKick2 = 1 << 8,
    kKick3 = 1 << 9,
    kStart = 1 << 10,
    kCoin = 1 << 11,
    // Never on the board's lines: a gamepad's left trigger while the game runs (port/frontend_sdl.cpp), for a game's
    // sources' own use (the team battle's tag: fight/battle.h)
    kTag = 1 << 12,
};

class Machine final : public M68KBus, public Z80Bus {
public:
    static constexpr int kLines = 262, kBlankingLine = 240;
    static constexpr int kCpuCyclesPerLine = 1024; // 16 MHz, 512 pixel clocks of 8 MHz a line
    static constexpr int kCps1CpuCyclesPerLine = 768; // (a CPS-1 at 12 MHz; at 10 MHz, 640: Board::cpuClock)
    static constexpr int kSoundCyclesPerLine = 512; // 8 MHz
    // For tests: the 68000 this many times as fast as the board's, so that the game is never short of time in
    // a frame (runs whose code takes different amounts of time can then be compared picture by picture)
    int cpuSpeed = 1;
    // Off: the frame's lines are not drawn (the picture keeps what it had). For frames whose picture nobody sees: a
    // rollback's frames run again, but for the last (port/port.h). Drawing reads the video memory and changes nothing.
    bool drawing = true;
    static constexpr double kFramesPerSecond = 8000000.0 / 512 / 262;

    explicit Machine(const RomSet &roms);

    // A second program, of another set (a game's game.cfg names it: extra_set), seen by the 68000 at `base` on: for
    // a game that runs code and reads tables of another made from the same program (the CPS-2 board leaves
    // A00000-EFFFFF unused). As data and as program (deciphered) both; reads only.
    void SetExtraProgram(const RomSet *extra, uint32_t base) {
        m_extra = extra;
        m_extraBase = base;
        if (extra && !extra->graphics.empty()) {
            video.SetExtraGraphics(extra->graphics.data(), extra->graphics.size());
            scrollFromExtra.assign(videoRam.size() / 4, 0);
            video.SetScrollFromExtra(scrollFromExtra.data());
            nativeVideo.SetExtraGraphics(extra->graphics.data(), extra->graphics.size());
            nativeVideo.objectsFromExtra = objectsFromExtra;
            nativeVideo.scrollFromExtra = scrollFromExtra.data();
        }
        // (its sound side too, where it has one: machine/sound_board.h)
        extraSound.reset();
        if (extra && !extra->soundProgram.empty() && !extra->samples.empty()) {
            extraSound = std::make_unique<SoundBoard>(*extra);
            extraSound->SetRunning(m_soundRunning);
        }
    }
    // The extra set's sound side (none: no extra set, or it has no sound), run beside this one and heard with it
    std::unique_ptr<SoundBoard> extraSound;
    // An object list entry is drawn from the extra set's graphics when the extra set's program was read (as data)
    // since the entry before was written, and just before (kExtraReadNear): what the game draws an object from (its
    // picture's tiles and places) is read just before the entry is written, so an object of the other set's is drawn
    // from its graphics; and one the game makes up itself (a shadow), written long after the other set's code last
    // read its tables, is not
    uint8_t objectsFromExtra[2][0x400] = {};
    // ... and a scroll screen's tile the same way: video RAM's tile word written just after the extra set's program
    // was read (a byte for each four bytes of video RAM; none without an extra set)
    std::vector<uint8_t> scrollFromExtra;

    void Reset();
    // Runs to the start of the next vertical blanking: one picture and its sound
    void RunFrame();
    // Called at each visible line (0-223), drawing or not: a picture drawn elsewhere (video/gxscene.h) takes the registers
    std::function<void(int row)> lineHook;

    const uint32_t *Picture() const {
        return m_picture.data();
    }
    // How many pixels a line of it has: Video::kWidth, or more when the game's sources asked for a wider
    // picture (Video::wide) before the frame
    int PictureWidth() const {
        return m_pictureWidth;
    }
    // For a game's own sources that put the picture together themselves (two stages side by side, say): the
    // picture the frame made, to change before it is shown
    uint32_t *Picture() {
        return m_picture.data();
    }
    // For the port's zoom that leaves the game's panel (its bars and clock) where it is (port/zoom.h): while `panel.object`
    // is given (the panel's objects, as Game::panel tells them; and `panel.layers`, its scroll screens), each line is
    // drawn a second time without the panel. Of the frame then, the picture without it, and which pixels of its own
    // picture are the panel's (1); nullptr when the frame was not drawn so (not asked, or the game's sources were putting
    // a picture together of their own with its marks: Video::markObjects). Not part of a save state.
    struct Panel {
        bool (*object)(uint32_t tile, uint16_t attributes) = nullptr;
        unsigned layers = 0;
    } panel;
    const uint32_t *Unpanelled() const {
        return m_panelDrawn ? m_unpanelled.data() : nullptr;
    }
    const uint8_t *PanelPixels() const {
        return m_panelDrawn ? m_panelPixels.data() : nullptr;
    }
    // Sound made and not yet taken: left and right samples at QSound::kSampleRate
    std::vector<int16_t> audio;

    // How the 68000 is run: translated code, or the interpreter (machine/m68k.h)
    M68K::Mode cpuMode = M68K::Mode::Interpreter;
    Z80::Mode soundMode = Z80::Mode::Interpreter;
    // What works the QSound chip: the board's Z80 running the game's sound program; that program as
    // ordinary code (sound/driver.h), where the game has a version of it that is known; or the Z80 with the
    // other beside it, every write to the chip compared
    enum class SoundSide { Z80, Driver, Check };
    SoundSide soundSide = SoundSide::Z80;
    std::unique_ptr<SoundDriver> soundDriver; // (none: the sound program is not a known one)
    uint64_t soundWritesChecked = 0;
    void ReportSoundTimes() const;
    bool monoForTest = false; // (--sound-test) the Z80 reads the game's stereo setting as mono

    // The board's timing (the port's slowdown feature, "Arcade perfect" unless chosen; docs/TIMING.md): the 68000
    // waits a clock for each bus access outside the board's unwaited range (M68K::busWait), and the CPS-A's DMA takes
    // the bus from it for the row scroll, the scroll layers' tile rows, the palette and (a CPS-1's, whose objects are
    // in video RAM) the object table. Off: the 68000 has every clock.
    void SetBoardTiming(bool on) {
        boardTiming = on;
        cpu.busWait = on ? 1 : 0;
    }
    bool BoardTiming() const {
        return boardTiming;
    }
    uint64_t dmaCounted = 0; // (CPS2RECOMP_BUS_LOG: the DMA's clocks since the last frame)
    std::FILE *ramLog = nullptr; // (--ram-log) work RAM written at the start of every vertical blank
    // The game's music from the player's files (machine/soundtrack.h): sees the game's sound requests
    Soundtrack soundtrack;
    // The arranged CD music of a fan patch (machine/cdmusic.h), when the game has a pack: it takes the classic CPS-1's music requests
    CdMusic cdMusic;
    uint8_t CdMusicRequest(uint8_t code);
    void CdMusicQsoundRequest();
    // Diagnostics (the Wii's log): requests of the QSound shared memory, the last song asked for, and how many had a track
    unsigned cdQRequests = 0, cdQTracks = 0;
    int cdQLastSong = -1;
    // A request left for the sound side as the game leaves one (sixteen bytes, the last written last), not seen by
    // the soundtrack: for the music switched over by the player. Only when the last request has been taken (the
    // sixteenth byte back to FF); false when not yet, to be tried again
    bool LeaveSoundRequest(const uint8_t request[16]);

    // Each player's Button bits (a game has two, three or four: the board's three- and four-player wiring is
    // there for every game, and a two-player game never reads it)
    static constexpr int kMaxPlayers = 4;
    uint16_t players[kMaxPlayers] = {};
    bool serviceButton = false, testSwitch = false;
    // The DIP switches, banks A, B and C (a bit 1: the switch off), as the 68000 reads them: the board's (game.cfg's
    // dip, DipAsSet) unless the port sets them (the Board page's choices, before every frame; not in save states)
    uint8_t dip[3] = {0xFF, 0xFF, 0xFF};
    const uint8_t *DipAsSet() const {
        return m_roms.board.dip;
    }

    M68K cpu;
    Z80 soundCpu;
    QSound qsound;
    Video video;
    NativeVideo nativeVideo; // (the picture at the game's level: video/native.h; --video check compares it)
    // (the frame's picture was put together over a guest board's: fight/guest_stages.cpp; the GPU's picture follows it)
    bool guestBehind = false;
    // (... and the guest's picture moved down this many lines under it: its camera not as high as the game's, or lower;
    // its top or bottom line repeated where it moved off)
    int guestShift = 0;
    // Whether the machine draws its own picture's lines (false: only the native records are kept, a frame at a time, for
    // another machine to draw it from them, NativeVideo::LastFrame and DrawFrame: a guest board's stage, drawn by the
    // game showing it; still drawn while the records are checked against it)
    bool ownPicture = true;
    Eeprom eeprom;

    // Memory, as bytes in the 68000's order
    std::vector<uint8_t> ram;       // FF0000-FFFFFF
    std::vector<uint8_t> videoRam;  // 900000-92FFFF
    std::vector<uint8_t> objectRam; // two banks of 0x2000
    // The object list the next frame's picture will be made from (the board takes it at the start of the
    // frame): 1024 entries of four big-endian words, as Video::LatchObjects reads them
    const uint8_t *ObjectsToCome() const {
        return &objectRam[m_objectBank ? 0x2000 : 0];
    }
    std::vector<uint8_t> extraRam;  // 660000-663FFF
    uint8_t soundRam[0x1000] = {};  // shared with the Z80 (its C000-CFFF)
    uint8_t soundRam2[0x1000] = {}; // the Z80's own (F000-FFFF)
    uint16_t cpsA[32] = {}, cpsB[32] = {}, objectRegs[6] = {};

    uint64_t frame = 0;
    void Serialize(Archive &ar);

    // M68KBus
    uint8_t Read8(uint32_t address) override;
    uint16_t Read16(uint32_t address) override;
    void Write8(uint32_t address, uint8_t value) override;
    void Write16(uint32_t address, uint16_t value) override;
    uint16_t Fetch16(uint32_t address) override;
    void InterruptAck(unsigned level) override;
    void BeginCheck() override;
    void CheckWrite(uint32_t address, unsigned size, uint32_t value) override;
    void EndCheck() override;
    // Z80Bus
    uint8_t Read(uint16_t address) override;
    uint8_t ReadOpcode(uint16_t address) override {
        return address < 0x8000 && !m_roms.soundOpcodes.empty() ? m_roms.soundOpcodes[address] : Read(address);
    }
    void Write(uint16_t address, uint8_t value) override;
    bool ChangesMapping(uint16_t address) override {
        return address == (m_classic ? 0xF004 : 0xD003);
    }
    uint32_t Mapping() override {
        return m_soundBank;
    }
    void SetMapping(uint32_t mapping) override {
        m_soundBank = static_cast<uint8_t>(mapping);
    }

private:
    GfxTable m_gfxTable; // (Board::gfxMap as a table: MakeGfxTable)
    const RomSet &m_roms;
    const RomSet *m_extra = nullptr;
    uint32_t m_extraBase = 0;
    bool InExtra(uint32_t address) const {
        return m_extra && address >= m_extraBase && address - m_extraBase < m_extra->program.size();
    }
public:
    // CPS+ (Street Fighter Alpha 3 MAX): the extra graphics (SetExtraProgram's set) are selected by the board's own
    // bits: an object entry written through the alias window (704000, 70C000) and a scroll tile's attribute bit 9.
    // False: the extra set's tiles are guessed from its program having been read (SetExtraProgram's note)
    bool cpsPlus = false;
    // CPS+ (Street Fighter Alpha 3 MAX): window F, plaintext read-only program at 500000 (the board's registers are
    // not there on a CPS-2); SetWindowF(nullptr, 0) turns it off
    void SetWindowF(const uint8_t *data, uint32_t size) { m_winF = data; m_winFSize = size; }
private:
    const uint8_t *m_winF = nullptr;
    uint32_t m_winFSize = 0;
    bool InWinF(uint32_t a) const { return m_winF && a >= 0x500000 && a - 0x500000 < m_winFSize; }
    bool m_readExtra = false; // (the extra program read as data since the last object entry was written)
    bool m_readExtraEver = false;
    uint64_t m_readExtraAt = 0; // (... the 68000's cycle count then)
    static constexpr uint64_t kExtraReadNear = 256;
    void ReadExtra() {
        m_readExtra = m_readExtraEver = true;
        m_readExtraAt = cpu.cycles;
    }
    void VideoWritten(uint32_t address) {
        if (!cpsPlus && !scrollFromExtra.empty() && (address & 2) == 0) { // (a map entry's tile word)
            scrollFromExtra[(address - 0x900000) / 4] = m_readExtraEver && cpu.cycles - m_readExtraAt < kExtraReadNear;
        }
        if (nativeVideo.Active()) {
            nativeVideo.VideoWritten(address); // (with the mark just made)
        }
    }
    void ObjectWritten(int bank, uint32_t address) {
        if (cpsPlus) {
            // An entry is the extra set's (mark 1) when a word of it is written through the alias window (704000, 70C000). The copy
            // routine reading what the mod added in the stock program's free space (3F0000-3FFFFF: the lamps, lamp posts and glows of
            // the ship stage, written through the stock window) makes it the extra set's one bank up (mark 2: tile + 0x10000; the
            // game's y word carries no bank bits for them, and the pieces are at 0x10590-0x10640 of the extra set). Only a first word
            // written from anywhere else makes it the stock set's again.
            uint8_t &mark = objectsFromExtra[bank][(address & 0x1FFE) / 8];
            const bool fromAdded = (cpu.a[0] >> 16) == 0x3F || (cpu.a[1] >> 16) == 0x3F;
            if (address & 0x4000) {
                mark = 1;
            } else if (fromAdded && !getenv("CPS2RECOMP_NO_MARK2")) { // (diagnostic: the one-bank-up rule off)
                mark = 2;
            } else if ((address & 6) == 0 && !getenv("CPS2RECOMP_NO_CLEAR")) { // (diagnostic: a normal write no longer takes the extra mark off)
                mark = 0;
            }
            return;
        }
        if (m_extra && (address & 6) == 0) { // (an entry's first word)
            objectsFromExtra[bank][(address & 0x1FFE) / 8] = m_readExtra && cpu.cycles - m_readExtraAt < kExtraReadNear;
            m_readExtra = false;
        }
    }
    std::vector<uint32_t> m_picture;
    std::vector<uint32_t> m_unpanelled; // (Unpanelled, PanelPixels)
    std::vector<uint8_t> m_panelPixels;
    bool m_panelDrawing = false, m_panelDrawn = false;
    bool (*m_panelMarks)(uint32_t, uint16_t) = nullptr; // (Video::panelObject as set for it)
    int m_pictureWidth = Video::kWidth;
    int m_line = 0;
    uint64_t m_lineStart = 0;  // the CPU's cycle count at which the next line starts
    bool m_blankInterrupt = false, m_rasterInterrupt = false;
    uint16_t m_rasterCounter[3] = {}, m_rasterReload[3] = {};
    uint8_t m_objectBank = 0;
    bool m_soundRunning = false;
    uint8_t m_soundBank = 0;
    uint64_t m_soundTime = 0;        // the Z80's cycle count at which the sound side has caught up
    uint64_t m_soundInterruptAt = 0; // ... of its next interrupt
    uint64_t m_sampleCount = 0;      // sound samples made
    uint64_t m_sampleAt = 0;         // the Z80's cycle count at which the next is due
    uint16_t m_checkFactors[2] = {}; // temporary block-check trial state, never game/save state
    // The classic CPS-1's sound side (none on other boards): its chips, the Z80's own memory, the two latches the
    // 68000 writes requests to, and what is left over in turning the 8 MHz of a line into the Z80's 3.579545 MHz
    std::unique_ptr<Cps1Sound> m_classic;
    uint8_t m_classicRam[0x800] = {};
    uint8_t m_latch[2] = {};
    uint64_t m_classicFraction = 0;
    bool m_logClassic = false; // (CPS2RECOMP_SOUND_COMMANDS: the latches and the OKI's commands)
    void RunClassicSound(int cycles);
    uint8_t ReadClassic(uint16_t address);
    void WriteClassic(uint16_t address, uint8_t value);

    void RunLine();
    void DrawPanelApart(int row, uint32_t *out, const std::function<void(uint32_t *)> &draw);
    int LineCycles() const;
    const bool m_cps1;          // (RomSet::board)
    const int m_cyclesPerLine;  // the 68000's
    uint16_t ReadCps1(uint32_t address);
    void WriteCps1(uint32_t address, uint16_t value, uint16_t mask);
    uint32_t LineDma();
    bool boardTiming = false;
    bool m_palettePending = false; // (the game has set the palette's base: the DMA copies it at the next line)
    // (a CPS-1: the object table's entries the DMA is yet to copy, one a line, from the line after the game sets its
    // base; and what is left over of a 68000 clock in turning the DMA's 16 MHz into the CPU's)
    uint16_t m_objectDmaLeft = 0;
    uint32_t m_dmaCarry = 0;
    void RunSound(int cycles);
    struct ChipWrite {
        uint8_t reg;
        uint16_t data;
        uint16_t pc;
        uint32_t gap; // Z80 cycles since the write before, or since the piece of work began
    };
    // (SoundSide::Driver) the driver's writes wait here for their time: each as long after the one before as
    // the Z80 would have been, and no more than one a sample
    std::vector<ChipWrite> m_chipQueue;
    uint64_t m_chipNext = 0, m_chipLast = 0; // when the first in the queue is due; when the last write was made
    uint64_t m_z80Mark = 0;                  // (SoundSide::Check) when the Z80 last wrote, or began a piece of work
    std::vector<ChipWrite> m_z80Writes, m_driverWrites; // (SoundSide::Check) not yet compared
    std::vector<ChipWrite> m_soundHistory;              // ... the last few that were
    uint16_t m_chipLatch = 0;
    bool m_driverInterrupt = false; // (SoundSide::Driver) raised and not yet taken
    void CompareSound();
    struct GapStat {
        uint64_t count = 0, z80 = 0, driver = 0;
    };
    std::unique_ptr<std::map<uint16_t, GapStat>> m_gapStats;
    void UpdateInterruptLevel();
    uint16_t ReadRegister(uint32_t address);
    void WriteRegister(uint32_t address, uint16_t value, uint16_t mask);
    uint16_t Input(int port) const;
};

} // namespace cps2recomp
