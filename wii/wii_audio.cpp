// QSound output: the game's stereo samples (24038 Hz, a frame at a time) to the Wii's audio interface (48 kHz DMA).
// A ring between them: each frame is resampled (linear) into it, and the DMA's blocks are taken from it, silence when
// it has run dry. The resampling speeds up or slows down a little to keep the ring near its level. After the MVC2 port.
#include <gccore.h>
#include <cstdint>
#include <cmath>
#include <cstring>

namespace {
constexpr int kOut = 48000, kBlock = 512, kBlockBytes = kBlock * 4, kRing = 8192, kTarget = kBlock * 4;
uint8_t g_dma[2][kBlockBytes] __attribute__((aligned(32)));
int16_t g_ring[kRing * 2];
volatile uint32_t g_head, g_tail, g_dry, g_blocks;
int g_cur;
bool g_open;
double g_pos, g_level = -1;
int16_t g_last[2];

// The upsampling filter (a windowed sinc, 32 taps, 256 phases, Q14): the game's sound (24038 Hz for the CPS boards) is
// brought to 48 kHz with the images above the old rate filtered out. The straight line it replaces left them in, a
// harsh metallic edge on bright sounds (noise, FM effects).
constexpr int kTaps = 32, kHalf = 16, kPhases = 256;
int16_t g_sincTab[kPhases][kTaps];
int16_t g_hist[kTaps * 2]; // the last 32 input frames of the block before (L R, oldest first)
bool g_sincTabReady;
void BuildTable() {
    const double kPi = 3.14159265358979323846, fcn = 0.92; // (cutoff 92% of the input's Nyquist)
    for (int p = 0; p < kPhases; p++) {
        const double frac = static_cast<double>(p) / kPhases;
        double c[kTaps], sum = 0;
        for (int k = 0; k < kTaps; k++) {
            const double x = frac + (kHalf - 1) - k, a = x * fcn;
            const double h = fcn * (a == 0 ? 1.0 : std::sin(kPi * a) / (kPi * a));
            const double t = x / kHalf;
            c[k] = h * (0.42 + 0.5 * std::cos(kPi * t) + 0.08 * std::cos(2 * kPi * t));
            sum += c[k];
        }
        for (int k = 0; k < kTaps; k++) g_sincTab[p][k] = static_cast<int16_t>(std::lround(c[k] / sum * 16384.0));
    }
    g_sincTabReady = true;
}

void BlockDone() {
    g_cur ^= 1;
    int16_t *out = reinterpret_cast<int16_t *>(g_dma[g_cur]);
    const uint32_t have = g_head - g_tail, n = kBlock;
    g_blocks++;
    if (have < n) g_dry++;
    for (uint32_t i = 0; i < n; i++) {
        if (i < have) {
            const uint32_t at = (g_tail + i) & (kRing - 1);
            out[2 * i] = g_ring[2 * at];
            out[2 * i + 1] = g_ring[2 * at + 1];
        } else {
            out[2 * i] = out[2 * i + 1] = 0;
        }
    }
    g_tail += have < n ? have : n;
    DCFlushRange(out, kBlockBytes);
    AUDIO_InitDMA(reinterpret_cast<u32>(out), kBlockBytes);
}
} // namespace

void AudioOpen() {
    if (g_open) return;
    AUDIO_Init(nullptr);
    AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
    memset(g_dma, 0, sizeof g_dma);
    DCFlushRange(g_dma, sizeof g_dma);
    AUDIO_RegisterDMACallback(BlockDone);
    AUDIO_InitDMA(reinterpret_cast<u32>(g_dma[0]), kBlockBytes);
    AUDIO_StartDMA();
    g_open = true;
}

void AudioClose() { // (before another program is started: the DMA stopped and its callback let go)
    if (!g_open) return;
    AUDIO_RegisterDMACallback(nullptr);
    AUDIO_StopDMA();
    g_open = false;
    g_head = g_tail = 0;
    g_pos = 0;
    g_level = -1;
    memset(g_hist, 0, sizeof g_hist);
}

unsigned AudioDry() { return g_dry; }
unsigned AudioBlocks() { return g_blocks; }
unsigned AudioRing() { return g_head - g_tail; }

// n stereo frames at `rate` Hz (interleaved int16)
void AudioPush(const int16_t *in, int n, int rate) {
    if (!g_open || n <= 0) return;
    const uint32_t have = g_head - g_tail;
    if (g_level < 0) g_level = have;
    g_level += (static_cast<double>(have) - g_level) * 0.05;
    // (a gentle correction, at most half a percent: more is heard as the pitch wavering, in the games that keep their
    // own frame rate (The Simpsons, TMNT: 59.185 Hz) and fill the ring unevenly against the Wii's refresh)
    double stretch = (static_cast<double>(kTarget) - g_level) * 0.000005;
    stretch = stretch > 0.005 ? 0.005 : stretch < -0.005 ? -0.005 : stretch;
    const double step = static_cast<double>(rate) / (kOut * (1.0 + stretch));
    if (have + static_cast<uint32_t>(n / step) + 2 >= kRing) return; // far too full: this frame's sound is dropped
    if (step <= 0.75) {
        // Upsampling by 1.33 or more (24038 Hz to 48 kHz): the filtered path. Each output is centred 16 input frames behind
        // the newest, so that all its taps are already in hand (0.66 ms later, which nobody hears).
        if (!g_sincTabReady) BuildTable();
        while (g_pos < n) {
            const double c = g_pos - kHalf;
            const int fl = static_cast<int>(std::floor(c));
            int ph = static_cast<int>((c - fl) * kPhases);
            ph = ph < 0 ? 0 : ph >= kPhases ? kPhases - 1 : ph;
            const int16_t *w = g_sincTab[ph];
            const int j0 = fl - (kHalf - 1);
            int32_t accL = 8192, accR = 8192;
            for (int k = 0; k < kTaps; k++) {
                const int j = j0 + k;
                const int16_t *s = j >= 0 ? &in[2 * j] : &g_hist[2 * (kTaps + j)];
                accL += w[k] * s[0];
                accR += w[k] * s[1];
            }
            accL >>= 14;
            accR >>= 14;
            const uint32_t at = g_head & (kRing - 1);
            g_ring[2 * at] = static_cast<int16_t>(accL > 32767 ? 32767 : accL < -32768 ? -32768 : accL);
            g_ring[2 * at + 1] = static_cast<int16_t>(accR > 32767 ? 32767 : accR < -32768 ? -32768 : accR);
            g_head++;
            g_pos += step;
        }
    } else {
        while (g_pos < n) {
            const int i = static_cast<int>(g_pos);
            const double f = g_pos - i;
            const int a0 = i > 0 ? in[2 * (i - 1)] : g_last[0], a1 = i > 0 ? in[2 * (i - 1) + 1] : g_last[1];
            const int b0 = in[2 * i], b1 = in[2 * i + 1];
            const uint32_t at = g_head & (kRing - 1);
            g_ring[2 * at] = static_cast<int16_t>(a0 + static_cast<int>((b0 - a0) * f));
            g_ring[2 * at + 1] = static_cast<int16_t>(a1 + static_cast<int>((b1 - a1) * f));
            g_head++;
            g_pos += step;
        }
    }
    g_pos -= n;
    g_last[0] = in[2 * (n - 1)];
    g_last[1] = in[2 * (n - 1) + 1];
    // the last 32 input frames, for the taps of the next block that reach back
    int16_t keep[kTaps * 2];
    for (int t = 0; t < kTaps; t++) {
        const int idx = n - kTaps + t;
        const int16_t *s = idx >= 0 ? &in[2 * idx] : &g_hist[2 * (kTaps + idx)];
        keep[2 * t] = s[0];
        keep[2 * t + 1] = s[1];
    }
    memcpy(g_hist, keep, sizeof g_hist);
}
