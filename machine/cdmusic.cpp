// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
#include "cdmusic.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#ifdef GEKKO
#include <ogc/lwp.h>
#include <ogc/mutex.h>
#include <unistd.h>
#else
#include <mutex>
#include <thread>
#endif

namespace cps2recomp {

namespace {
    constexpr uint32_t kHeader = 4096;
    constexpr uint32_t kTrackRecord = 32;
    constexpr int kFrameBytes = 18, kFrameSamples = 32;
    constexpr size_t kChunk = 131072;      // a piece: about 2.4 s of stereo ADX, so one slow card read (a USB stick stalls now and then) is covered
    constexpr size_t kFirstChunk = 16384;  // the first piece of a track is small, so the music starts at once

    uint32_t U32(const uint8_t *p) {
        return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }
    uint16_t U16(const uint8_t *p) {
        return static_cast<uint16_t>(p[0] | (p[1] << 8));
    }
    int16_t Clip(int v) {
        return static_cast<int16_t>(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
    }
} // namespace


// The reader thread: reads the piece the player has asked for (one at a time, the latest ask wins) and leaves it for the player
struct CdMusic::Reader {
    CdMusic *owner;
    FILE *file;
    std::atomic<bool> quit{false};
    bool started = false;
    // (guarded by the lock)
    uint32_t curGen = 0;
    bool pending = false;
    uint32_t reqGen = 0, reqFileOff = 0, reqStreamPos = 0, reqN = 0;
    bool gotReady = false;
    uint32_t gotGen = 0, gotStreamPos = 0;
    std::vector<uint8_t> got;
#ifdef GEKKO
    mutex_t mx;
    lwp_t th = LWP_THREAD_NULL;
    void Lock() { LWP_MutexLock(mx); }
    void Unlock() { LWP_MutexUnlock(mx); }
    static void *Entry(void *self) {
        static_cast<Reader *>(self)->Loop();
        return nullptr;
    }
    static void Nap() { usleep(3000); }
    Reader(CdMusic *o, FILE *f) : owner(o), file(f) { LWP_MutexInit(&mx, false); }
    ~Reader() {
        Stop();
        LWP_MutexDestroy(mx);
    }
    bool Start() {
        if (started) return true;
        quit = false;
        // (above the game's thread: it is asleep or waiting on the card nearly all the time, and the game spins with yields that
        // would never reach a lower one)
        if (LWP_CreateThread(&th, &Reader::Entry, this, nullptr, 32 * 1024, 100) != 0) return false;
        started = true;
        return true;
    }
    void Stop() {
        if (!started) return;
        quit = true;
        LWP_JoinThread(th, nullptr);
        started = false;
    }
#else
    std::mutex mx;
    std::thread th;
    void Lock() { mx.lock(); }
    void Unlock() { mx.unlock(); }
    static void Nap() { std::this_thread::sleep_for(std::chrono::milliseconds(3)); }
    Reader(CdMusic *o, FILE *f) : owner(o), file(f) {}
    ~Reader() { Stop(); }
    bool Start() {
        if (started) return true;
        quit = false;
        th = std::thread([this] { Loop(); });
        started = true;
        return true;
    }
    void Stop() {
        if (!started) return;
        quit = true;
        th.join();
        started = false;
    }
#endif
    void Loop() {
        std::vector<uint8_t> buf;
        while (!quit.load()) {
            Lock();
            const bool have = pending;
            const uint32_t gen = reqGen, off = reqFileOff, sp = reqStreamPos, n = reqN;
            pending = false;
            Unlock();
            if (!have) {
                Nap();
                continue;
            }
            buf.resize(n);
            const auto began = std::chrono::steady_clock::now();
            const bool ok = fseek(file, static_cast<long>(off), SEEK_SET) == 0 && fread(buf.data(), 1, n, file) == n;
            const unsigned ms = static_cast<unsigned>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
            if (ms > 8) owner->m_slowReads++;
            unsigned longest = owner->m_longestMs.load();
            while (ms > longest && !owner->m_longestMs.compare_exchange_weak(longest, ms)) {
            }
            Lock();
            if (ok && gen == curGen) {
                got.swap(buf);
                gotGen = gen;
                gotStreamPos = sp;
                gotReady = true;
            }
            Unlock();
        }
    }
};

CdMusic::~CdMusic() {
    delete m_reader; // (its thread ends before the file closes)
    m_reader = nullptr;
    if (m_file) {
        fclose(m_file);
    }
}

bool CdMusic::Open(const std::string &path, std::string &error) {
    delete m_reader;
    m_reader = nullptr;
    if (m_file) {
        fclose(m_file);
        m_file = nullptr;
    }
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) {
        error = "cannot open " + path;
        return false;
    }
    std::vector<uint8_t> head(kHeader);
    if (fread(head.data(), 1, kHeader, f) != kHeader || memcmp(head.data(), "CP2A", 4) != 0) {
        fclose(f);
        error = path + " is not an audio pack";
        return false;
    }
    // (header layout: the kit's sound/pack/format.py; all little-endian)
    const uint16_t version = U16(&head[4]);
    const uint32_t triggerOffset = U32(&head[0x5C]), triggerRows = U32(&head[0x60]), indexOffset = U32(&head[0x64]),
                   trackCount = U32(&head[0x68]);
    m_dataOffset = U32(&head[0x6C]); // (a u64; the packs are far under 4 GiB)
    if (version > 2 || triggerRows == 0 || triggerRows > 0x10000 || trackCount == 0 || trackCount > 4096) {
        fclose(f);
        error = path + ": an audio pack this player does not know";
        return false;
    }
    m_controlStart = U16(&head[0x9A]);
    const uint32_t verbCount = std::min<uint32_t>(U32(&head[0xA4]), 32);
    m_control.clear();
    for (uint32_t n = 0; n < verbCount; n++) {
        const uint8_t *p = &head[0xA8 + n * 4];
        m_control.emplace_back(U16(p), p[2]);
    }
    std::vector<uint8_t> rows(static_cast<size_t>(triggerRows) * 4), index(static_cast<size_t>(trackCount) * kTrackRecord);
    if (fseek(f, static_cast<long>(triggerOffset), SEEK_SET) != 0 || fread(rows.data(), 1, rows.size(), f) != rows.size() ||
        fseek(f, static_cast<long>(indexOffset), SEEK_SET) != 0 || fread(index.data(), 1, index.size(), f) != index.size()) {
        fclose(f);
        error = path + ": the pack's tables cannot be read";
        return false;
    }
    m_rows.assign(triggerRows, Row{});
    for (uint32_t n = 0; n < triggerRows; n++) {
        const uint8_t *p = &rows[n * 4];
        m_rows[n].verb = p[0];
        m_rows[n].track = static_cast<uint16_t>(p[1] | ((p[3] >> 4) << 8));
        m_rows[n].gain = p[2];
        m_rows[n].suppress = p[3] & 1;
    }
    m_tracks.assign(trackCount, Track{});
    for (uint32_t n = 0; n < trackCount; n++) {
        const uint8_t *p = &index[n * kTrackRecord];
        Track &t = m_tracks[n];
        t.offset = U32(p);
        t.length = U32(p + 4);
        t.loopStartSample = U32(p + 8);
        t.loopStartByte = U32(p + 12);
        t.loopEndSample = U32(p + 16);
        t.loopEndByte = U32(p + 20);
        t.rate = U16(p + 24);
        t.channels = p[26] & 0x0F;
        t.codec = (p[26] >> 4) & 1;
        t.xfade = (p[26] >> 5) & 1;
        t.loopCount = (p[26] >> 6) & 3;
        t.gain = p[27];
        t.coef1 = static_cast<int16_t>(U16(p + 28));
        t.coef2 = static_cast<int16_t>(U16(p + 30));
    }
    m_file = f;
    m_playing = false;
    return true;
}

std::vector<bool> CdMusic::MusicCommands() const {
    std::vector<bool> songs(256, false);
    for (size_t c = 0; c < 256 && c < m_rows.size(); c++) {
        if (m_rows[c].verb == 1 && m_rows[c].track < m_tracks.size() && m_tracks[m_rows[c].track].codec == 0) {
            songs[c] = true;
        }
    }
    return songs;
}

std::vector<bool> CdMusic::StopCommands() const {
    std::vector<bool> stops(256, false);
    for (const auto &control : m_control) {
        // (2 stop, 3 and 4 fade out, 6 the master fade: all of them end the music here)
        if (control.first < 256 && (control.second == 2 || control.second == 3 || control.second == 4 || control.second == 6)) {
            stops[control.first] = true;
        }
    }
    return stops;
}

int CdMusic::TrackFor(unsigned command, int &gain, bool &suppress) const {
    if (command >= m_rows.size() || m_rows[command].verb != 1 || m_rows[command].track >= m_tracks.size()) {
        return -1;
    }
    gain = m_rows[command].gain;
    suppress = m_rows[command].suppress != 0;
    return m_rows[command].track;
}

void CdMusic::Stop() {
    m_playing = false;
    m_track = -1;
}

void CdMusic::Play(int track, int gain) {
    if (!m_file || track < 0 || track >= static_cast<int>(m_tracks.size()) || m_tracks[track].codec != 0 ||
        m_tracks[track].channels < 1 || m_tracks[track].channels > 2) {
        Stop();
        return;
    }
    const Track &t = m_tracks[track];
    m_track = track;
    m_gain = static_cast<uint32_t>(static_cast<uint64_t>(gain) * t.gain * 0x10000 / (127 * 127));
    m_in.clear();
    m_inAt = 0;
    m_pos = 0;
    m_wraps = 0;
    m_ch[0] = m_ch[1] = Channel{};
    m_latchedValid = false;
    m_pcmAt = kFrameSamples;
    m_prev[0] = m_prev[1] = 0;
    m_decodedFrames = 0;
    m_playing = true;
    // (nothing is read here: the piece is asked of the reader thread, and until it is in the music is silent. The resampler
    // starts two frames behind, which pulls the stream's first two frames as the first output is made.)
    m_ab[0] = m_ab[1] = m_ab[2] = m_ab[3] = 0;
    m_phase = 2.0;
    m_starved = false;
    if (!m_reader) {
        m_reader = new Reader(this, m_file);
    }
    if (!m_reader->Start()) {
        Stop();
        return;
    }
    m_gen++;
    m_asked = false;
    m_reader->Lock();
    m_reader->curGen = m_gen;
    m_reader->pending = false;
    m_reader->gotReady = false;
    m_reader->Unlock();
    Ask(0, 0);
}

// The size of the piece the stream has at `pos`, up to where the loop turns round (or the end)
uint32_t CdMusic::PieceAt(uint32_t pos, int wraps) const {
    const Track &t = m_tracks[m_track];
    const bool looping = t.loopEndByte != 0 && (t.loopCount == 0 || wraps < t.loopCount);
    const uint32_t limit = looping ? std::min(t.loopEndByte, t.length) : t.length;
    if (pos >= limit) {
        return 0;
    }
    const uint32_t unit = static_cast<uint32_t>(t.channels) * kFrameBytes;
    const size_t want = pos == 0 ? kFirstChunk : kChunk;
    size_t n = std::min<size_t>(want / unit * unit, limit - pos);
    return static_cast<uint32_t>(n / unit * unit);
}

void CdMusic::Ask(uint32_t pos, int wraps) {
    const uint32_t n = PieceAt(pos, wraps);
    if (n == 0 || !m_reader || (m_asked && m_askedPos == pos)) {
        return;
    }
    const Track &t = m_tracks[m_track];
    m_reader->Lock();
    m_reader->pending = true;
    m_reader->reqGen = m_gen;
    m_reader->reqFileOff = m_dataOffset + t.offset + pos;
    m_reader->reqStreamPos = pos;
    m_reader->reqN = n;
    m_reader->Unlock();
    m_asked = true;
    m_askedPos = pos;
}

// The stream's next piece, from the reader thread. It never waits for the card: if the piece is not in yet, this says no (and
// m_starved) and the music is silent until it is. The piece after is asked for as this one is taken, so there is a piece's
// worth (a third of a second) between a read starting and the music needing it.
bool CdMusic::ReadMore() {
    const uint32_t n = PieceAt(m_pos, m_wraps);
    if (n == 0 || !m_reader) {
        return false;
    }
    std::vector<uint8_t> piece;
    bool ready = false;
    m_reader->Lock();
    if (m_reader->gotReady) {
        if (m_reader->gotGen == m_gen && m_reader->gotStreamPos == m_pos && m_reader->got.size() == n) {
            piece.swap(m_reader->got);
            ready = true;
        } else {
            m_asked = false; // (a piece nobody wants: ask again)
        }
        m_reader->gotReady = false;
    }
    m_reader->Unlock();
    if (!ready) {
        Ask(m_pos, m_wraps);
        m_starved = true;
        m_starves++;
        return false;
    }
    // drop what is used, keep the rest
    if (m_inAt) {
        m_in.erase(m_in.begin(), m_in.begin() + static_cast<long>(m_inAt));
        m_inAt = 0;
    }
    m_in.insert(m_in.end(), piece.begin(), piece.end());
    const uint32_t from = m_pos;
    m_pos += n;
    m_asked = false;
    // the piece after (past the loop's end it is the loop's start)
    const Track &t = m_tracks[m_track];
    const bool looping = t.loopEndByte != 0 && (t.loopCount == 0 || m_wraps < t.loopCount);
    const uint32_t limit = looping ? std::min(t.loopEndByte, t.length) : t.length;
    if (from + n >= limit && looping) {
        Ask(t.loopStartByte, m_wraps + 1);
    } else {
        Ask(from + n, m_wraps);
    }
    return true;
}

// 32 frames of the stream decoded into m_pcm (stereo)
bool CdMusic::Fill() {
    const Track &t = m_tracks[m_track];
    const uint32_t unit = static_cast<uint32_t>(t.channels) * kFrameBytes;
    for (;;) {
        // where the next frame is in the stream: what is read, less what is waiting
        const uint32_t at = m_pos - static_cast<uint32_t>(m_in.size() - m_inAt);
        const bool loops = t.loopEndByte != 0 && (t.loopCount == 0 || m_wraps < t.loopCount);
        if (loops && at >= t.loopEndByte) { // the loop turns round, with the history the start had
            if (m_latchedValid) {
                m_ch[0] = m_latched[0];
                m_ch[1] = m_latched[1];
            }
            m_pos = t.loopStartByte;
            m_in.clear();
            m_inAt = 0;
            m_wraps++;
            continue;
        }
        if (t.loopEndByte != 0 && at == t.loopStartByte && !m_latchedValid) {
            m_latched[0] = m_ch[0];
            m_latched[1] = m_ch[1];
            m_latchedValid = true;
        }
        if (at >= t.length) {
            return false;
        }
        if (m_in.size() - m_inAt < unit && !ReadMore()) {
            return false;
        }
        if (m_in.size() - m_inAt < unit) {
            return false;
        }
        break;
    }
    const uint8_t *frame = &m_in[m_inAt];
    m_inAt += unit;
    for (int c = 0; c < t.channels; c++) {
        const uint8_t *p = frame + c * kFrameBytes;
        const int scale = (p[0] << 8) | p[1];
        if (scale & 0x8000) {
            return false; // (an end mark)
        }
        int s1 = m_ch[c].s1, s2 = m_ch[c].s2;
        for (int i = 0; i < kFrameSamples; i++) {
            int d = (p[2 + i / 2] >> (i & 1 ? 0 : 4)) & 0x0F;
            d = d >= 8 ? d - 16 : d;
            const int s0 = Clip(d * scale + ((t.coef1 * s1 + t.coef2 * s2) >> 12));
            s2 = s1;
            s1 = s0;
            m_pcm[i * 2 + c] = static_cast<int16_t>(s0);
        }
        m_ch[c].s1 = s1;
        m_ch[c].s2 = s2;
    }
    if (t.channels == 1) {
        for (int i = 0; i < kFrameSamples; i++) {
            m_pcm[i * 2 + 1] = m_pcm[i * 2];
        }
    }
    m_pcmAt = 0;
    return true;
}

bool CdMusic::NextFrame(int16_t *out) {
    if (m_pcmAt >= kFrameSamples && !Fill()) {
        return false;
    }
    out[0] = m_pcm[m_pcmAt * 2];
    out[1] = m_pcm[m_pcmAt * 2 + 1];
    m_pcmAt++;
    m_decodedFrames++;
    return true;
}

void CdMusic::Render(const int16_t *in, int n, int rate, std::vector<int16_t> &out, uint32_t level) {
    out.clear();
    if (n <= 0) {
        return;
    }
    const double step = static_cast<double>(rate) / kRate;
    while (m_srcPhase < n) {
        const int i = static_cast<int>(m_srcPhase);
        const double f = m_srcPhase - i;
        for (int c = 0; c < 2; c++) {
            const int a = i > 0 ? in[2 * (i - 1) + c] : m_srcLast[c], b = in[2 * i + c];
            out.push_back(static_cast<int16_t>(a + static_cast<int>((b - a) * f)));
        }
        m_srcPhase += step;
    }
    m_srcPhase -= n;
    m_srcLast[0] = in[2 * (n - 1)];
    m_srcLast[1] = in[2 * (n - 1) + 1];
    Mix(out.data(), static_cast<int>(out.size() / 2), level);
}

void CdMusic::Mix(int16_t *out, int frames, uint32_t level) {
    if (!m_playing) {
        return;
    }
    const double step = static_cast<double>(m_tracks[m_track].rate) / kRate;
    const int64_t gain = static_cast<int64_t>(m_gain) * level >> 16; // 16.16
    for (int i = 0; i < frames; i++) {
        while (m_phase >= 1.0) {
            int16_t next[2];
            if (!NextFrame(next)) {
                if (m_starved) { // (the card's piece is not in yet: silence from here, and try again at the next call)
                    m_starved = false;
                    return;
                }
                Stop();
                return;
            }
            m_ab[0] = m_ab[2];
            m_ab[1] = m_ab[3];
            m_ab[2] = next[0];
            m_ab[3] = next[1];
            m_phase -= 1.0;
        }
        const double f = m_phase;
        for (int c = 0; c < 2; c++) {
            const int v = static_cast<int>(m_ab[c] + (m_ab[2 + c] - m_ab[c]) * f);
            out[i * 2 + c] = Clip(out[i * 2 + c] + static_cast<int>(v * gain >> 16));
        }
        m_phase += step;
    }
}

} // namespace cps2recomp
