// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// CD music from an Arcade Patches CPS+ audio pack (.cpk, "CP2A"): the arranged soundtrack of a fan patch (Final Fight EX's
// Sega CD music, say) played in place of the board's. The pack is read from a file a little at a time (it is far too big
// to hold), its tracks are CRI ADX (4-bit ADPCM, 18-byte frames of 32 samples a channel), and its trigger table says
// which of the game's sound commands start which track. This is the player; machine/soundtrack.h keeps what the game
// has asked for (the song, the game's fades) and the port mixes the two. 44100 Hz stereo out, whatever the track's rate.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace cps2recomp {

class CdMusic {
public:
    ~CdMusic();
    CdMusic() = default;
    CdMusic(const CdMusic &) = delete;
    CdMusic &operator=(const CdMusic &) = delete;

    static constexpr int kRate = 44100;

    // The pack's header, trigger table and track index are read (and kept); the data stays in the file
    bool Open(const std::string &path, std::string &error);
    bool IsOpen() const {
        return m_file != nullptr;
    }

    // The game's sound commands the pack plays a track for (one flag per command, 0-255)
    std::vector<bool> MusicCommands() const;
    // The commands that stop the music (the pack's control verbs: stop, and the fades, which here stop too)
    std::vector<bool> StopCommands() const;
    // The track the command starts (-1: none) and the gain the trigger row gives it (0-127)
    int TrackFor(unsigned command, int &gain, bool &suppress) const;

    void Play(int track, int gain);
    void Stop();
    bool Playing() const {
        return m_playing;
    }
    int Current() const {
        return m_track;
    }
    // Adds `frames` stereo frames (interleaved, 44100 Hz) of what is playing into `out`, at `level` (0x10000: as recorded)
    void Mix(int16_t *out, int frames, uint32_t level);

    // The game's own stereo sound (`n` frames at `rate`) brought up to 44100 Hz into `out`, with the music mixed in
    void Render(const int16_t *in, int n, int rate, std::vector<int16_t> &out, uint32_t level);

    // Diagnostics: the card reads that took over 8 ms since the last call, and the longest of them (ms); the last start/stop events
    void TakeReadStats(unsigned &slow, unsigned &longestMs) {
        slow = m_slowReads.exchange(0);
        longestMs = m_longestMs.exchange(0);
    }
    // How many times the music ran out of read-ahead data (and played silence for a moment) since the last call
    unsigned TakeStarves() {
        return m_starves.exchange(0);
    }

    uint32_t frameCount() const {
        return m_decodedFrames;
    }

private:
    struct Row {
        uint8_t verb = 0, gain = 0x7F, suppress = 0;
        uint16_t track = 0;
    };
    struct Track {
        uint32_t offset = 0, length = 0, loopStartSample = 0, loopStartByte = 0, loopEndSample = 0, loopEndByte = 0;
        uint16_t rate = 44100;
        uint8_t channels = 2, codec = 0, gain = 0x7F, xfade = 0, loopCount = 0;
        int16_t coef1 = 0, coef2 = 0;
    };
    struct Channel {
        int s1 = 0, s2 = 0;
    };

    bool NextFrame(int16_t *out); // one stereo frame
    bool Fill();     // decodes the next 32 frames into m_pcm
    bool ReadMore(); // the next piece of the track's stream into m_in (never waits for the card: false with m_starved set if it is not in yet)
    uint32_t PieceAt(uint32_t pos, int wraps) const; // the size of the piece the stream has at `pos` (0: none, the end)
    void Ask(uint32_t pos, int wraps);               // asks the reader thread for the piece at `pos` (unless it already has been)

    // The card is read by a thread of its own, a piece ahead, so a slow read never holds up a frame
    struct Reader;
    Reader *m_reader = nullptr;
    uint32_t m_gen = 0; // (which Play the reader's pieces belong to)
    bool m_asked = false, m_starved = false;
    uint32_t m_askedPos = 0;

    FILE *m_file = nullptr;
    std::vector<Row> m_rows;
    std::vector<Track> m_tracks;
    std::vector<std::pair<uint16_t, uint8_t>> m_control; // (command, verb)
    uint32_t m_controlStart = 0xF0, m_dataOffset = 0;
    int16_t m_ab[4] = {0, 0, 0, 0}; // the two frames the resampler stands between

    bool m_playing = false;
    int m_track = -1;
    uint32_t m_gain = 0x10000; // 16.16, the row's and the track's together
    // the stream's read position (bytes into the track), and the pieces read ahead
    uint32_t m_pos = 0;
    std::vector<uint8_t> m_in;
    size_t m_inAt = 0;
    int m_wraps = 0;
    Channel m_ch[2], m_latched[2];
    bool m_latchedValid = false;
    // decoded: 32 frames, and where the resampler is in them
    int16_t m_pcm[64];
    int m_pcmAt = 32; // (frames used: 32 = none left)
    int16_t m_prev[2] = {0, 0};
    std::atomic<unsigned> m_slowReads{0}, m_longestMs{0}, m_starves{0};
    double m_phase = 0, m_srcPhase = 0;
    int16_t m_srcLast[2] = {0, 0};
    uint32_t m_decodedFrames = 0;
};

} // namespace cps2recomp
