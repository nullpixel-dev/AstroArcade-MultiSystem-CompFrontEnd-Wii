// SPDX-License-Identifier: GPL-3.0-only
// The Wii launcher: a 4:3 front end that lists the games, shows their art, keeps the settings and DIP switches, and starts
// the chosen game's program (sd:/cps2/games/<id>.dol). Drawn with GX in 640x480; no scanline effects (the screen is a CRT).
//   art:      sd:/cps2/art/<id>/logo.png|jpg and shot1..shot4.png|jpg
//   settings: sd:/cps2/cps2.cfg (video, filter, renderer: read by the games too), sd:/cps2/launcher.cfg (favourites, theme)
//   DIP:      sd:/cps2/<rom set>.dip (three hex bytes, read by the games)
#include <fat.h>
#include <gccore.h>
#include <malloc.h>
#include <ogc/cache.h>
#include <ogc/conf.h>
#include <ogc/es.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/usb.h>
#include <network.h>
#include <errno.h>
#define g_last wa_g_last // (the audio file has a g_last of its own)
#include "../wii_audio.cpp"
#undef g_last
#include "../astropad.h"
#include "../home.h"
#if __has_include("sfx.h")
#include "sfx.h"
#define HAVE_SFX 1
#endif
#include <ogc/lwp.h>
#include <unistd.h>
#include <sys/stat.h>
#include <wiiuse/wpad.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <dirent.h>
#include <ctime>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

#include "catalog.h"
#include "cheats.h"
#include "font.h"


static void Log(const char *m) {
    if (FILE *f = fopen(HP("/launcher.log"), "a")) {
        fprintf(f, "%s\n", m);
        fflush(f);
        fclose(f);
    }
}
// ---------------------------------------------------------------- video and drawing

static GXRModeObj *g_rmode;
static void *g_xfb[2];
static int g_fb;
static GXTexObj g_atlasTex[kNumAtlas], g_cornerTex, g_ringTex, g_shadowTex, g_blurTex, g_orbTex;
static GXTexObj *g_bound; // what is loaded in texture map 0
static void *g_blurBuf;
static int g_mode = -1; // what the TEV is set up for: 0 colour only, 1 font, 2 image

typedef u32 Col; // 0xRRGGBBAA
static inline Col C(u32 r, u32 g, u32 b, u32 a = 255) { return (r << 24) | (g << 16) | (b << 8) | a; }
static inline Col Alpha(Col c, u32 a) { return (c & 0xFFFFFF00u) | (a & 255); }
static inline Col Mix(Col a, Col b, int t /*0-255*/) {
    auto ch = [&](int s) { return (u32)((((a >> s) & 255) * (255 - t) + ((b >> s) & 255) * t) / 255); };
    return (ch(24) << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

static void BindTex(GXTexObj *t) {
    if (g_bound == t) return;
    g_bound = t;
    GX_LoadTexObj(t, GX_TEXMAP0);
}

// ---- soft-edged shapes: textures made at start. IA8 is tiled 4x4: alpha, then intensity (always full)
static void IA8Put(u8 *buf, int W, int x, int y, int a) {
    u8 *p = buf + ((y >> 2) * (W >> 2) + (x >> 2)) * 32 + (y & 3) * 8 + (x & 3) * 2;
    p[0] = (u8)(a < 0 ? 0 : a > 255 ? 255 : a);
    p[1] = 255;
}
static const int kCr[8] = {2, 3, 4, 5, 6, 8, 10, 12}; // the corner radii that have a mask (16 pixels each, side by side)
static u8 *g_cornerBuf, *g_ringBuf, *g_shadowBuf, *g_orbBuf;
static void MakeMasks() {
    // corner masks: a quarter circle, 8x8 samples a pixel; outside the quarter it is all inside the shape
    const int CW = 128, CHh = 16;
    g_cornerBuf = (u8 *)memalign(32, CW * CHh * 2);
    for (int m = 0; m < 8; m++) {
        const int R = kCr[m];
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) {
                int a = 255;
                if (x < R && y < R) {
                    int in = 0;
                    for (int sy = 0; sy < 8; sy++)
                        for (int sx = 0; sx < 8; sx++) {
                            const float dx = R - (x + (sx + 0.5f) / 8), dy = R - (y + (sy + 0.5f) / 8);
                            in += dx * dx + dy * dy <= (float)R * R;
                        }
                    a = in * 255 / 64;
                }
                IA8Put(g_cornerBuf, CW, m * 16 + x, y, a);
            }
    }
    DCFlushRange(g_cornerBuf, CW * CHh * 2);
    GX_InitTexObj(&g_cornerTex, g_cornerBuf, CW, CHh, GX_TF_IA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&g_cornerTex, GX_LINEAR, GX_LINEAR);
    // corner rings (a 2-pixel border following the corner), for panels whose fill is see-through
    g_ringBuf = (u8 *)memalign(32, CW * CHh * 2);
    for (int m = 0; m < 8; m++) {
        const int R = kCr[m];
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) {
                int a = 0;
                if (x < R && y < R) {
                    int in = 0;
                    for (int sy = 0; sy < 8; sy++)
                        for (int sx = 0; sx < 8; sx++) {
                            const float dx = R - (x + (sx + 0.5f) / 8), dy = R - (y + (sy + 0.5f) / 8);
                            const float d2 = dx * dx + dy * dy, ri = (float)(R - 2) * (R - 2);
                            in += d2 <= (float)R * R && d2 >= ri;
                        }
                    a = in * 255 / 64;
                }
                IA8Put(g_ringBuf, CW, m * 16 + x, y, a);
            }
    }
    DCFlushRange(g_ringBuf, CW * CHh * 2);
    GX_InitTexObj(&g_ringTex, g_ringBuf, CW, CHh, GX_TF_IA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&g_ringTex, GX_LINEAR, GX_LINEAR);
    // an orb of light for the background: white, opaque in the middle, fading to nothing at the edge
    g_orbBuf = (u8 *)memalign(32, 64 * 64 * 2);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            const float dx = (x + 0.5f - 32) / 32, dy = (y + 0.5f - 32) / 32, r = sqrtf(dx * dx + dy * dy);
            const float a = r >= 1 ? 0 : r < 0.55f ? 1.0f - 0.5f * (r / 0.55f) : 0.5f * (1 - r) / 0.45f;
            IA8Put(g_orbBuf, 64, x, y, (int)(255.0f * a * a + 0.5f)); // (squared: a softer shoulder)
        }
    DCFlushRange(g_orbBuf, 64 * 64 * 2);
    GX_InitTexObj(&g_orbTex, g_orbBuf, 64, 64, GX_TF_IA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&g_orbTex, GX_LINEAR, GX_LINEAR);
    // shadow: 64x64, a 24-pixel soft edge each side of a 16-pixel core (drawn as nine pieces)
    g_shadowBuf = (u8 *)memalign(32, 64 * 64 * 2);
    auto edge = [](int t) { // 0 outside .. 1 inside, a Gaussian's edge (sigma 6)
        const float d = (t < 32 ? (t + 0.5f) - 24.0f : 40.0f - (t + 0.5f));
        return 0.5f * (1.0f + erff(d / (6.0f * 1.41421356f)));
    };
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) IA8Put(g_shadowBuf, 64, x, y, (int)(255.0f * edge(x) * edge(y) + 0.5f));
    DCFlushRange(g_shadowBuf, 64 * 64 * 2);
    GX_InitTexObj(&g_shadowTex, g_shadowBuf, 64, 64, GX_TF_IA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&g_shadowTex, GX_LINEAR, GX_LINEAR);
}

static void GxInit() {
    VIDEO_Init();
    g_rmode = VIDEO_GetPreferredMode(nullptr);
    g_xfb[0] = SYS_AllocateFramebuffer(g_rmode);
    g_xfb[1] = SYS_AllocateFramebuffer(g_rmode);
    VIDEO_Configure(g_rmode);
    VIDEO_ClearFrameBuffer(g_rmode, g_xfb[0], COLOR_BLACK);
    VIDEO_ClearFrameBuffer(g_rmode, g_xfb[1], COLOR_BLACK);
    VIDEO_SetNextFramebuffer(g_xfb[0]);
    VIDEO_SetBlack(FALSE);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    if (g_rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();

    void *fifo = memalign(32, 256 * 1024);
    memset(fifo, 0, 256 * 1024);
    GX_Init(fifo, 256 * 1024);
    GXColor bg = {8, 11, 18, 255};
    GX_SetCopyClear(bg, GX_MAX_Z24);
    GX_SetViewport(0, 0, g_rmode->fbWidth, g_rmode->efbHeight, 0, 1);
    const f32 yscale = GX_GetYScaleFactor(g_rmode->efbHeight, g_rmode->xfbHeight);
    const u32 xfbh = GX_SetDispCopyYScale(yscale);
    GX_SetScissor(0, 0, g_rmode->fbWidth, g_rmode->efbHeight);
    GX_SetDispCopySrc(0, 0, g_rmode->fbWidth, g_rmode->efbHeight);
    GX_SetDispCopyDst(g_rmode->fbWidth, xfbh);
    GX_SetCopyFilter(g_rmode->aa, g_rmode->sample_pattern, GX_TRUE, g_rmode->vfilter);
    GX_SetFieldMode(g_rmode->field_rendering, (g_rmode->viHeight == 2 * g_rmode->xfbHeight) ? GX_ENABLE : GX_DISABLE);
    GX_SetCullMode(GX_CULL_NONE);
    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GX_SetColorUpdate(GX_TRUE);
    GX_SetDispCopyGamma(GX_GM_1_0);
    GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);

    GX_ClearVtxDesc();
    GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_F32, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    GX_SetNumChans(1);
    GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHTNULL, GX_DF_NONE, GX_AF_NONE);
    GX_SetNumTexGens(1);
    GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
    Mtx44 proj;
    guOrtho(proj, 0, 480, 0, 640, 0, 1);
    GX_LoadProjectionMtx(proj, GX_ORTHOGRAPHIC);
    Mtx mv;
    guMtxIdentity(mv);
    GX_LoadPosMtxImm(mv, GX_PNMTX0);

    DCFlushRange((void *)kFontData, sizeof kFontData);
    for (int i = 0; i < kNumAtlas; i++) {
        GX_InitTexObj(&g_atlasTex[i], (void *)(kFontData + kAtlas[i].offset), kAtlas[i].w, kAtlas[i].h, GX_TF_IA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
        GX_InitTexObjFilterMode(&g_atlasTex[i], GX_LINEAR, GX_LINEAR);
    }
    MakeMasks();
    g_blurBuf = memalign(32, GX_GetTexBufferSize(g_rmode->fbWidth / 2, g_rmode->efbHeight / 2, GX_TF_RGB565, GX_FALSE, 0));
    GX_InvalidateTexAll();
}

static void SetMode(int m) {
    if (g_mode == m) return;
    g_mode = m;
    if (m == 0) {
        GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
        GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    } else {
        GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
        GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);
    }
}

static inline void V(float x, float y, Col c, float u = 0, float v = 0) {
    GX_Position2f32(x, y);
    GX_Color4u8(c >> 24, (c >> 16) & 255, (c >> 8) & 255, c & 255);
    GX_TexCoord2f32(u, v);
}

static void RectV(float x, float y, float w, float h, Col top, Col bottom) {
    SetMode(0);
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
    V(x, y, top);
    V(x + w, y, top);
    V(x + w, y + h, bottom);
    V(x, y + h, bottom);
    GX_End();
}
static void Rect(float x, float y, float w, float h, Col c) { RectV(x, y, w, h, c, c); }

// a rounded rectangle filled top to bottom, the corners anti-aliased (nine pieces: four corner masks, edges, middle)
static void RoundFill(float x, float y, float w, float h, float r, Col top, Col bot) {
    if (w <= 0 || h <= 0) return;
    float rr = std::min(r, std::min(w, h) * 0.5f);
    if (rr < 1.5f) {
        RectV(x, y, w, h, top, bot);
        return;
    }
    int m = 0;
    for (int i = 1; i < 8; i++)
        if (fabsf(kCr[i] - rr) < fabsf(kCr[m] - rr)) m = i;
    const float R = (float)kCr[m];
    SetMode(1);
    BindTex(&g_cornerTex);
    auto at = [&](float yy) { int t = (int)(255.0f * (yy - y) / h); return Mix(top, bot, t < 0 ? 0 : t > 255 ? 255 : t); };
    const float u0 = m * 16 / 128.0f, u1 = (m * 16 + R) / 128.0f, v1 = R / 16.0f;
    const float su = (m * 16 + R + 1.5f) / 128.0f, sv = (R + 1.5f) / 16.0f; // a solid texel: for the pieces that are all inside
    const float xs[4] = {x, x + rr, x + w - rr, x + w}, ys[4] = {y, y + rr, y + h - rr, y + h};
    GX_Begin(GX_QUADS, GX_VTXFMT0, 36);
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) {
            const bool cx = i != 1, cy = j != 1; // a corner piece uses the mask, flipped for the right and bottom
            float ua = su, ub = su, va = sv, vb = sv;
            if (cx && cy) {
                ua = i == 0 ? u0 : u1; ub = i == 0 ? u1 : u0;
                va = j == 0 ? 0.0f : v1; vb = j == 0 ? v1 : 0.0f;
            }
            V(xs[i], ys[j], at(ys[j]), ua, va);
            V(xs[i + 1], ys[j], at(ys[j]), ub, va);
            V(xs[i + 1], ys[j + 1], at(ys[j + 1]), ub, vb);
            V(xs[i], ys[j + 1], at(ys[j + 1]), ua, vb);
        }
    GX_End();
}
// a 2-pixel border that follows the rounded corners (a ring), over whatever is behind
static void RoundRing(float x, float y, float w, float h, float r, Col c) {
    float rr = std::min(r, std::min(w, h) * 0.5f);
    if (rr < 2.5f) {
        Rect(x, y, w, 2, c); Rect(x, y + h - 2, w, 2, c); Rect(x, y + 2, 2, h - 4, c); Rect(x + w - 2, y + 2, 2, h - 4, c);
        return;
    }
    int m = 0;
    for (int i = 1; i < 8; i++)
        if (fabsf(kCr[i] - rr) < fabsf(kCr[m] - rr)) m = i;
    const float R = (float)kCr[m];
    Rect(x + rr, y, w - 2 * rr, 2, c);
    Rect(x + rr, y + h - 2, w - 2 * rr, 2, c);
    Rect(x, y + rr, 2, h - 2 * rr, c);
    Rect(x + w - 2, y + rr, 2, h - 2 * rr, c);
    SetMode(1);
    BindTex(&g_ringTex);
    const float u0 = m * 16 / 128.0f, u1 = (m * 16 + R) / 128.0f, v1 = R / 16.0f;
    const float xs[2][2] = {{x, x + rr}, {x + w - rr, x + w}}, ys[2][2] = {{y, y + rr}, {y + h - rr, y + h}};
    GX_Begin(GX_QUADS, GX_VTXFMT0, 16);
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            const float ua = i == 0 ? u0 : u1, ub = i == 0 ? u1 : u0, va = j == 0 ? 0.0f : v1, vb = j == 0 ? v1 : 0.0f;
            V(xs[i][0], ys[j][0], c, ua, va);
            V(xs[i][1], ys[j][0], c, ub, va);
            V(xs[i][1], ys[j][1], c, ub, vb);
            V(xs[i][0], ys[j][1], c, ua, vb);
        }
    GX_End();
}
// a soft shadow behind a box: `soft` scales the blur (1 is a sigma of 6 pixels); it reaches 24 * soft pixels out
static void Shadow(float x, float y, float w, float h, float soft, Col c) {
    if (w <= 0 || h <= 0) return;
    SetMode(1);
    BindTex(&g_shadowTex);
    const float M = 24.0f * soft;
    const float xs[4] = {x - M, x, x + w, x + w + M}, ys[4] = {y - M, y, y + h, y + h + M};
    const float us[4] = {0, 24 / 64.0f, 40 / 64.0f, 1}, vs[4] = {0, 24 / 64.0f, 40 / 64.0f, 1};
    GX_Begin(GX_QUADS, GX_VTXFMT0, 36);
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) {
            V(xs[i], ys[j], c, us[i], vs[j]);
            V(xs[i + 1], ys[j], c, us[i + 1], vs[j]);
            V(xs[i + 1], ys[j + 1], c, us[i + 1], vs[j + 1]);
            V(xs[i], ys[j + 1], c, us[i], vs[j + 1]);
        }
    GX_End();
}
// a panel with rounded corners, a border and a vertical fill; a big one sits on a soft shadow
static void Panel(float x, float y, float w, float h, Col top, Col bottom, Col border, float r = 5) {
    if (h >= 22 && w >= 40 && (top & 255) > 128) Shadow(x, y + 2, w, h, 0.4f, 0x00000070);
    if ((border & 255) && ((top & 255) < 255 || (bottom & 255) < 255)) { // a see-through fill: the border laid over it, not under
        RoundFill(x, y, w, h, r, top, bottom);
        RoundRing(x, y, w, h, r, border);
    } else if (border & 255) {
        RoundFill(x, y, w, h, r, border, border);
        RoundFill(x + 2, y + 2, w - 4, h - 4, std::max(1.0f, r - 2), top, bottom);
    } else {
        RoundFill(x, y, w, h, r, top, bottom);
    }
}

// the picture so far, blurred (the screen copied to half size twice and stretched back: a soft backdrop), then dimmed
static void BlurScreen() {
    const int bw = g_rmode->fbWidth / 2, bh = g_rmode->efbHeight / 2;
    GX_InitTexObj(&g_blurTex, g_blurBuf, bw, bh, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&g_blurTex, GX_LINEAR, GX_LINEAR);
    for (int pass = 0; pass < 2; pass++) {
        GX_SetTexCopySrc(0, 0, g_rmode->fbWidth, g_rmode->efbHeight);
        GX_SetTexCopyDst(bw, bh, GX_TF_RGB565, GX_TRUE);
        GX_CopyTex(g_blurBuf, GX_FALSE);
        GX_PixModeSync();
        GX_InvalidateTexAll();
        SetMode(2);
        GX_LoadTexObj(&g_blurTex, GX_TEXMAP0);
        g_bound = nullptr;
        const Col w = 0xffffffff;
        GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        V(0, 0, w, 0, 0);
        V(640, 0, w, 1, 0);
        V(640, 480, w, 1, 1);
        V(0, 480, w, 0, 1);
        GX_End();
    }
}
static void Dim(Col c) {
    BlurScreen();
    Rect(0, 0, 640, 480, c);
}

static int PickAtlas(float size) { // small text: Orbitron (0-5), titles: Michroma (6-9); the baked size nearest the asked one
    int best = size < 15 ? 0 : 6;
    const int last = size < 15 ? 5 : kNumAtlas - 1;
    for (int i = best; i <= last; i++)
        if (fabsf(kAtlas[i].size - size) < fabsf(kAtlas[best].size - size)) best = i;
    return best;
}
static float TextW(const char *s, float size) {
    const FontAtlas &a = kAtlas[PickAtlas(size)];
    const float k = size / a.size;
    float w = 0;
    for (; *s; s++) {
        const int c = (unsigned char)*s;
        w += (c >= 32 && c < 127 ? a.adv[c - 32] + a.track : a.size * 0.6f) * k;
    }
    return w;
}
static void Text(float x, float y, float size, Col c, const char *s) {
    const int ai = PickAtlas(size);
    const FontAtlas &a = kAtlas[ai];
    SetMode(1);
    BindTex(&g_atlasTex[ai]);
    const float k = size / a.size;
    const bool exact = fabsf(k - 1.0f) < 0.02f;
    if (exact) { x = floorf(x + 0.5f); y = floorf(y + 0.5f); } // whole pixels: the baked glyphs stay sharp
    x -= k;
    y -= 2 * k;
    int drawn = 0; // (the letters the font has: the chip waits for ever if it is promised a corner that does not come)
    for (const char *q = s; *q; q++) drawn += (unsigned char)*q >= 32 && (unsigned char)*q < 127;
    if (!drawn) return;
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4 * drawn);
    for (; *s; s++) {
        const int ch = (unsigned char)*s;
        if (ch < 32 || ch >= 127) {
            x += a.size * 0.6f * k;
            continue;
        }
        const int i = ch - 32;
        const float u0 = (float)((i % a.cols) * a.cellW) / a.w, u1 = (float)((i % a.cols + 1) * a.cellW) / a.w;
        const float v0 = (float)((i / a.cols) * a.cellH) / a.h, v1 = (float)((i / a.cols + 1) * a.cellH) / a.h;
        const float w = a.cellW * k, h = a.cellH * k;
        V(x, y, c, u0, v0);
        V(x + w, y, c, u1, v0);
        V(x + w, y + h, c, u1, v1);
        V(x, y + h, c, u0, v1);
        x += (a.adv[i] + a.track) * k;
    }
    GX_End();
}
static void TextR(float xr, float y, float size, Col c, const char *s) { Text(xr - TextW(s, size), y, size, c, s); }
static void TextC(float xc, float y, float size, Col c, const char *s) { Text(xc - TextW(s, size) / 2, y, size, c, s); }
// the string cut to a width
static std::string Fit(const char *s, float size, float maxw) {
    std::string t = s;
    if (TextW(t.c_str(), size) <= maxw) return t;
    while (!t.empty() && TextW((t + "..").c_str(), size) > maxw) t.pop_back();
    return t + "..";
}
// wrapped text; returns the next y
static float Wrap(float x, float y, float w, float size, float lineH, Col c, const char *s, int maxLines = 99) {
    std::string line, word;
    int lines = 0;
    auto flush = [&]() {
        if (line.empty()) return;
        Text(x, y, size, c, line.c_str());
        y += lineH;
        lines++;
        line.clear();
    };
    for (const char *p = s;; p++) {
        if (*p == ' ' || !*p) {
            const std::string t = line.empty() ? word : line + " " + word;
            if (TextW(t.c_str(), size) > w && !line.empty()) {
                flush();
                if (lines >= maxLines) return y;
                line = word;
            } else {
                line = t;
            }
            word.clear();
            if (!*p) break;
        } else {
            word += *p;
        }
    }
    if (lines < maxLines) flush();
    return y;
}

// ---------------------------------------------------------------- art

struct Img {
    void *buf = nullptr;
    int w = 0, h = 0;
    GXTexObj tex;
};
static Img *g_shot[4]; // the chosen game's pictures that are in memory (they belong to the store below)
static int g_shots;
static int g_artFor = -1;
static bool g_artNew;       // (a different game was chosen: the pictures start from the first, after a pause)
static unsigned g_artSince; // (the frame it was chosen at)

static void FreeImg(Img &im) {
    free(im.buf);
    im.buf = nullptr;
    im.w = im.h = 0;
}
static bool LoadImg(const char *base, Img &im, int have) { // (have: 1 a .tex is there, 2 a .png, 4 a .jpg)
    if (have & 1) {   // a ready-made texture first (8 byte header: width, height as 32 bit big-endian; then RGB565 4x4 tiles): no decoding, so it shows at once
        char tp[160];
        snprintf(tp, sizeof tp, "%s.tex", base);
        FILE *f = fopen(tp, "rb");
        if (f) {
            u32 hd[2];
            if (fread(hd, 4, 2, f) == 2 && hd[0] >= 4 && hd[1] >= 4 && hd[0] <= 1024 && hd[1] <= 1024 && !(hd[0] & 3) && !(hd[1] & 3)) {
                const size_t n = (size_t)hd[0] * hd[1] * 2;
                im.buf = memalign(32, n);
                if (im.buf && fread(im.buf, 1, n, f) == n) {
                    fclose(f);
                    im.w = (int)hd[0];
                    im.h = (int)hd[1];
                    DCFlushRange(im.buf, (u32)n);
                    GX_InitTexObj(&im.tex, im.buf, im.w, im.h, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
                    GX_InitTexObjFilterMode(&im.tex, GX_LINEAR, GX_LINEAR);
                    return true;
                }
                free(im.buf);
                im.buf = nullptr;
            }
            fclose(f);
        }
    }
    static const char *ext[] = {".png", ".jpg"};
    for (const char *e : ext) {
        if (!(have & (e[1] == 'p' ? 2 : 4))) continue;
        char path[160];
        snprintf(path, sizeof path, "%s%s", base, e);
        int w, h, n;
        unsigned char *px = stbi_load(path, &w, &h, &n, 4);
        if (!px) continue;
        const int cw = w & ~3, ch = h & ~3;
        if (cw < 4 || ch < 4 || cw > 1024 || ch > 1024) {
            stbi_image_free(px);
            continue;
        }
        im.buf = memalign(32, (size_t)cw * ch * 2);
        if (!im.buf) {
            stbi_image_free(px);
            return false;
        }
        for (int ty = 0; ty < ch; ty += 4) {
            for (int tx = 0; tx < cw; tx += 4) {
                u16 *d = (u16 *)im.buf + ((ty / 4) * (cw / 4) + (tx / 4)) * 16; // (16-bit colour, as the ready-made ones: half the memory)
                for (int y = 0; y < 4; y++) {
                    for (int x = 0; x < 4; x++) {
                        const u8 *p = px + ((ty + y) * w + tx + x) * 4;
                        *d++ = (u16)((p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3);
                    }
                }
            }
        }
        stbi_image_free(px);
        im.w = cw;
        im.h = ch;
        DCFlushRange(im.buf, (u32)cw * ch * 2);
        GX_InitTexObj(&im.tex, im.buf, cw, ch, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
        GX_InitTexObjFilterMode(&im.tex, GX_LINEAR, GX_LINEAR);
        return true;
    }
    return false;
}
// The pictures are read by a thread of their own, below the menu's in priority, so that the menu never waits for the card or for a PNG:
// the chosen game's first picture, the first ones of the games around it in the list, then the chosen game's others. They stay in memory
// (the least recently wanted go first when there are too many), so that going back to a game shows its picture at once
struct Pic { int game, shot; u32 bytes; unsigned used; Img im; };
enum { kWants = 7, kPicMax = 32 };
static const u32 kPicKeep = 6u << 20, kPicStop = 8u << 20; // (above the first the oldest are dropped, above the second nothing more is read)
static Pic *g_pics[kPicMax];
static int g_picN;
static u32 g_picBytes;
static int g_want[kWants] = {-1, -1, -1, -1, -1, -1, -1}; // the chosen game, then its neighbours, nearest first
static s8 g_artKnown[kNumGames];          // the game's folder was looked at
static u8 g_artHave[kNumGames][4];        // which files each picture has (as LoadImg's `have`)
static mutex_t g_artLock = LWP_MUTEX_NULL; // (for all of the above)
static bool g_picFresh;
static unsigned g_artTick;
static lwp_t g_artThr;
static bool g_artOn;
static volatile bool g_artStop, g_cfgSoon;
static bool g_hasSd, g_hasUsb;
static u32 g_picReads, g_picMsMax;
static void WriteFavLast();

static Pic *FindPic(int game, int shot) {
    for (int i = 0; i < g_picN; i++)
        if (g_pics[i]->game == game && g_pics[i]->shot == shot) return g_pics[i];
    return nullptr;
}
static int FirstShot(int game) {
    for (int k = 0; k < 4; k++) if (g_artHave[game][k]) return k;
    return -1;
}
// what to do next (under the lock): 0 nothing, 1 look at `game`'s folder, 2 read its picture `shot`
static int NextPic(int &game, int &shot, int &have) {
    if (g_picN >= kPicMax || g_picBytes >= kPicStop) return 0;
    for (int w = 0; w < kWants; w++) {
        const int g = g_want[w];
        if (g < 0) continue;
        game = g;
        if (!g_artKnown[g]) return 1;
        shot = FirstShot(g);
        if (shot >= 0 && !FindPic(g, shot)) { have = g_artHave[g][shot]; return 2; }
    }
    game = g_want[0];
    if (game < 0) return 0;
    for (shot = 0; shot < 4; shot++)
        if (g_artHave[game][shot] && !FindPic(game, shot)) { have = g_artHave[game][shot]; return 2; }
    return 0;
}
static void *ArtThread(void *) {
    u64 looked = 0;
    while (!g_artStop) {
        if (g_cfgSoon) { g_cfgSoon = false; WriteFavLast(); }
        if (!looked || ticks_to_millisecs(gettime() - looked) >= 2000) { // (the header's SD and USB signs)
            struct stat st;
            g_hasSd = stat("sd:/", &st) == 0;
            g_hasUsb = stat("usb:/", &st) == 0;
            looked = gettime();
        }
        int game = -1, shot = 0, have = 0;
        LWP_MutexLock(g_artLock);
        const int what = NextPic(game, shot, have);
        LWP_MutexUnlock(g_artLock);
        if (!what) { usleep(10000); continue; }
        char base[160];
        if (what == 1) {
            u8 got[4] = {};
            snprintf(base, sizeof base, "%s/art/%s", g_home, kGames[game].id);
            if (DIR *d = opendir(base)) {
                while (const dirent *e = readdir(d)) {
                    const char *n = e->d_name;
                    if (strncasecmp(n, "shot", 4) || n[4] < '1' || n[4] > '4' || n[5] != '.') continue;
                    got[n[4] - '1'] |= !strcasecmp(n + 6, "tex") ? 1 : !strcasecmp(n + 6, "png") ? 2 : !strcasecmp(n + 6, "jpg") ? 4 : 0;
                }
                closedir(d);
            }
            LWP_MutexLock(g_artLock);
            memcpy(g_artHave[game], got, 4);
            g_artKnown[game] = 1;
            LWP_MutexUnlock(g_artLock);
            continue;
        }
        const u64 t0 = gettime();
        snprintf(base, sizeof base, "%s/art/%s/shot%d", g_home, kGames[game].id, shot + 1);
        Pic *p = new Pic{};
        const bool ok = LoadImg(base, p->im, have);
        LWP_MutexLock(g_artLock);
        if (ok) {
            p->game = game;
            p->shot = shot;
            p->bytes = (u32)p->im.w * p->im.h * 2;
            p->used = g_artTick;
            g_pics[g_picN++] = p;
            g_picBytes += p->bytes;
            g_picFresh = true;
            g_picReads++;
            g_picMsMax = std::max(g_picMsMax, (u32)ticks_to_millisecs(gettime() - t0));
        } else {
            g_artHave[game][shot] = 0; // (it cannot be read: not asked for again)
            delete p;
        }
        LWP_MutexUnlock(g_artLock);
    }
    if (g_cfgSoon) { g_cfgSoon = false; WriteFavLast(); }
    return nullptr;
}
static void ArtUp() {
    if (g_artOn) return;
    if (g_artLock == LWP_MUTEX_NULL) LWP_MutexInit(&g_artLock, false);
    g_artStop = false;
    g_artOn = LWP_CreateThread(&g_artThr, ArtThread, nullptr, nullptr, 65536, 40) == 0; // (the menu runs at 64)
}
static void ArtDown() { // (before anything that lets go of the card, and before a game starts)
    if (!g_artOn) return;
    g_artStop = true;
    LWP_JoinThread(g_artThr, nullptr);
    g_artOn = false;
}
// once a frame, with nothing being drawn: the games whose pictures are wanted, and the chosen one's that are there
static void ArtStep(int game, const std::vector<int> &list, int sel) {
    if (g_artLock == LWP_MUTEX_NULL) return;
    LWP_MutexLock(g_artLock);
    g_artTick++;
    if (game != g_artFor) {
        g_artFor = game;
        g_artNew = true;
    }
    g_want[0] = game;
    const int n = (int)list.size();
    static const int around[kWants - 1] = {1, -1, 2, -2, 3, -3};
    for (int i = 0; i < kWants - 1; i++) g_want[i + 1] = game >= 0 && n > 6 ? list[(sel + around[i] + n) % n] : game >= 0 && sel + around[i] >= 0 && sel + around[i] < n ? list[sel + around[i]] : -1;
    g_shots = 0;
    for (int k = 0; k < 4; k++)
        if (Pic *p = game >= 0 ? FindPic(game, k) : nullptr) {
            p->used = g_artTick;
            g_shot[g_shots++] = &p->im;
        }
    for (int w = 1; w < kWants; w++)
        if (g_want[w] >= 0 && g_artKnown[g_want[w]])
            if (Pic *p = FindPic(g_want[w], FirstShot(g_want[w]))) p->used = g_artTick;
    while (g_picBytes > kPicKeep || g_picN >= kPicMax - 1) { // (too many: the one wanted longest ago goes, never one wanted now)
        int old = -1;
        for (int i = 0; i < g_picN; i++)
            if (g_pics[i]->used != g_artTick && (old < 0 || g_pics[i]->used < g_pics[old]->used)) old = i;
        if (old < 0) break;
        g_picBytes -= g_pics[old]->bytes;
        FreeImg(g_pics[old]->im);
        delete g_pics[old];
        g_pics[old] = g_pics[--g_picN];
    }
    const bool fresh = g_picFresh;
    g_picFresh = false;
    LWP_MutexUnlock(g_artLock);
    if (fresh) GX_InvalidateTexAll();
}
static void Image(Img &im, float x, float y, float w, float h, int alpha = 255) {
    SetMode(2);
    GX_LoadTexObj(&im.tex, GX_TEXMAP0);
    g_bound = nullptr; // (the shared bind is not this)
    const Col c = C(255, 255, 255, alpha);
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
    V(x, y, c, 0, 1);
    V(x + w, y, c, 1, 1);
    V(x + w, y + h, c, 1, 0);
    V(x, y + h, c, 0, 0);
    GX_End();
}
// the image inside a box, whole and centred
static void ImageFit(Img &im, float bx, float by, float bw, float bh, int alpha = 255) {
    const float s = std::min(bw / im.w, bh / im.h);
    Image(im, bx + (bw - im.w * s) / 2, by + (bh - im.h * s) / 2, im.w * s, im.h * s, alpha);
}

// ---------------------------------------------------------------- input

enum {
    kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kA = 16, kB = 32, kX = 64, kY = 128, kL = 256, kR = 512, kTest = 1024, kStartB = 2048, kQuit = 4096
};
static int g_device; // 0 GameCube pad, 1 Classic Controller, 2 Wii Remote, 3 Astro City pad: the last one used
static bool Psx() { return g_device == 3 && astropad::g_kind == 5; } // (the USB pad in use is the PlayStation adapter: its buttons are named by the PlayStation symbols)
// button names in the on-screen hints, for the controller in use: {a} accept, {b} back, {x} moves/details, {y} favourite / reset
static const char *H(const char *t) {
    static char buf[4][160];
    static int n;
    char *o = buf[n = (n + 1) & 3];
    int k = 0;
    while (*t && k < 150) {
        if (t[0] == '{' && t[2] == '}') {
            const char *r = "?";
            if (t[1] == 'a') r = Psx() ? "CIRCLE" : g_device == 3 ? "E" : "A";
            else if (t[1] == 'b') r = Psx() ? "CROSS" : g_device == 3 ? "D" : "B";
            else if (t[1] == 'x') r = Psx() ? "SQUARE" : g_device == 3 ? "A" : "X";
            else if (t[1] == 'y') r = Psx() ? "TRIANGLE" : g_device == 3 ? "B" : "Y";
            while (*r && k < 150) o[k++] = *r++;
            t += 3;
        } else {
            o[k++] = *t++;
        }
    }
    o[k] = 0;
    return o;
}
static int g_repeat[4];
static unsigned g_prev;

static unsigned ReadPads() {
    PAD_ScanPads();
    WPAD_ScanPads();
    const u32 pd = PAD_ButtonsHeld(0);
    u32 wd = 0;
    for (int c = 0; c < 4; c++) {
        u32 type;
        if (WPAD_Probe(c, &type) == WPAD_ERR_NONE) wd |= WPAD_ButtonsHeld(c);
    }
    unsigned b = 0;
    int dev = -1;
    auto set = [&](bool cond, unsigned bit, int d) {
        if (cond) {
            b |= bit;
            dev = d;
        }
    };
    const int sy = PAD_StickY(0), sx = PAD_StickX(0);
    set((pd & PAD_BUTTON_UP) || sy > 40, kUp, 0);
    set((pd & PAD_BUTTON_DOWN) || sy < -40, kDown, 0);
    set((pd & PAD_BUTTON_LEFT) || sx < -40, kLeft, 0);
    set((pd & PAD_BUTTON_RIGHT) || sx > 40, kRight, 0);
    set(pd & PAD_BUTTON_A, kA, 0);
    set(pd & PAD_BUTTON_B, kB, 0);
    set(pd & PAD_BUTTON_X, kX, 0);
    set(pd & PAD_BUTTON_Y, kY, 0);
    set(pd & PAD_TRIGGER_L, kL, 0);
    set(pd & PAD_TRIGGER_R, kR, 0);
    set(pd & PAD_TRIGGER_Z, kTest, 0);
    set(pd & PAD_BUTTON_START, kStartB, 0);
    set(wd & WPAD_CLASSIC_BUTTON_UP, kUp, 1);
    set(wd & WPAD_CLASSIC_BUTTON_DOWN, kDown, 1);
    set(wd & WPAD_CLASSIC_BUTTON_LEFT, kLeft, 1);
    set(wd & WPAD_CLASSIC_BUTTON_RIGHT, kRight, 1);
    set(wd & WPAD_CLASSIC_BUTTON_A, kA, 1);
    set(wd & WPAD_CLASSIC_BUTTON_B, kB, 1);
    set(wd & WPAD_CLASSIC_BUTTON_X, kX, 1);
    set(wd & WPAD_CLASSIC_BUTTON_Y, kY, 1);
    set(wd & (WPAD_CLASSIC_BUTTON_FULL_L | WPAD_CLASSIC_BUTTON_ZL), kL, 1);
    set(wd & (WPAD_CLASSIC_BUTTON_FULL_R | WPAD_CLASSIC_BUTTON_ZR), kR, 1);
    set(wd & WPAD_CLASSIC_BUTTON_MINUS, kTest, 1);
    set(wd & WPAD_CLASSIC_BUTTON_PLUS, kStartB, 1);
    // a Wii Remote held sideways: its d-pad turned a quarter
    set(wd & WPAD_BUTTON_RIGHT, kUp, 2);
    set(wd & WPAD_BUTTON_LEFT, kDown, 2);
    set(wd & WPAD_BUTTON_UP, kLeft, 2);
    set(wd & WPAD_BUTTON_DOWN, kRight, 2);
    set(wd & (WPAD_BUTTON_A | WPAD_BUTTON_2), kA, 2);
    set(wd & WPAD_BUTTON_B, kB, 2);
    set(wd & WPAD_BUTTON_1, kX, 2);
    set(wd & WPAD_BUTTON_MINUS, kTest, 2);
    set(wd & WPAD_BUTTON_PLUS, kR, 2);
    const unsigned ap = astropad::Bits(0) | astropad::Bits(1);
    set(ap & astropad::kUp, kUp, 3);
    set(ap & astropad::kDown, kDown, 3);
    set(ap & astropad::kLeft, kLeft, 3);
    set(ap & astropad::kRight, kRight, 3);
    set(ap & astropad::kB2, kA, 3); // (the pad's own letters: E accepts, D goes back, C and F flip the tabs, A is X, B is Y)
    set(ap & astropad::kB1, kB, 3);
    set(ap & astropad::kB4, kX, 3);
    set(ap & astropad::kB5, kY, 3);
    set(ap & astropad::kB6, kL, 3);
    set(ap & astropad::kB3, kR, 3);
    set(ap & astropad::kStart, kStartB, 3);
    set(ap & astropad::kCoin, kTest, 3);
    if (ap & astropad::kHome) b |= kQuit; // (Home leaves, as on the Wii Remote)
    if ((wd & (WPAD_CLASSIC_BUTTON_HOME | WPAD_BUTTON_HOME)) ||
        ((pd & (PAD_TRIGGER_L | PAD_TRIGGER_R | PAD_BUTTON_START)) == (PAD_TRIGGER_L | PAD_TRIGGER_R | PAD_BUTTON_START)))
        b |= kQuit;
    if (dev >= 0) g_device = dev;
    return b;
}
// the buttons newly pressed this frame, with the d-pad repeating while held
static unsigned Pressed(unsigned now) {
    unsigned p = now & ~g_prev;
    const unsigned dirs[4] = {kUp, kDown, kLeft, kRight};
    for (int i = 0; i < 4; i++) {
        if (now & dirs[i]) {
            if (++g_repeat[i] > 22 && (g_repeat[i] % 5) == 0) p |= dirs[i];
        } else {
            g_repeat[i] = 0;
        }
    }
    g_prev = now;
    return p;
}

// ---------------------------------------------------------------- settings

static int g_video = 1;   // 0 480i, 1 240p, 2 480p
static bool g_sharp;      // nearest-pixel scaling in the games
static bool g_gpu = true; // the GX renderer
static bool g_defl = true; // 480i deflicker filter (cps2.cfg "deflicker")
static void ApplyDeflicker() {
    if (g_rmode->viTVMode & VI_NON_INTERLACE) return; // (only 480i flickers)
    static const u8 on[7] = {8, 8, 10, 12, 10, 8, 8}, off[7] = {0, 0, 21, 22, 21, 0, 0};
    u8 v[7];
    memcpy(v, g_defl ? on : off, 7);
    GX_SetCopyFilter(g_rmode->aa, g_rmode->sample_pattern, GX_TRUE, v);
}
static int g_ax, g_ay; // screen alignment: the picture moved by this many pixels across and lines down (240p lines)
static void ApplyAlign() {
    const float f = g_rmode->efbHeight / 240.0f;
    GX_SetViewport((float)g_ax, g_ay * f, g_rmode->fbWidth, g_rmode->efbHeight, 0, 1);
}
static bool g_fav[kNumGames];
static int g_last = -1;
static int g_theme = 0; // index into kThemes: 0 Crimson-Violet (default)
static const int kNumThemes = 22; // (the first five are the original cabinet palettes; the rest come from the HTML frontends)

static bool g_music = true, g_sfx = true, g_aup;
static void ReadCfg() {
    char line[200];
    if (FILE *f = fopen(HP("/cps2.cfg"), "r")) {
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#') continue;
            if (strstr(line, "filter")) g_sharp = strstr(line, "sharp") != nullptr;
            if (!strncmp(line, "deflicker", 9)) { const char *q = strchr(line, '='); if (q) g_defl = atoi(q + 1) != 0; }
            if (!strncmp(line, "alignx", 6)) { const char *q = strchr(line, '='); if (q) g_ax = atoi(q + 1); }
            if (!strncmp(line, "aligny", 6)) { const char *q = strchr(line, '='); if (q) g_ay = atoi(q + 1); }
            if (strstr(line, "renderer")) g_gpu = strstr(line, "cpu") == nullptr;
            if (strstr(line, "video")) g_video = strstr(line, "480i") ? 0 : strstr(line, "240") ? 1 : strstr(line, "480p") ? 2 : g_video;
        }
        fclose(f);
    }
    if (FILE *f = fopen(HP("/launcher.cfg"), "r")) {
        while (fgets(line, sizeof line, f)) {
            char id[64];
            if (sscanf(line, "fav = %63s", id) == 1) {
                for (int i = 0; i < kNumGames; i++)
                    if (!strcmp(kGames[i].id, id)) g_fav[i] = true;
            } else if (!strncmp(line, "music = ", 8)) {
                g_music = atoi(line + 8) != 0;
            } else if (!strncmp(line, "sfx = ", 6)) {
                g_sfx = atoi(line + 6) != 0;
            } else if (!strncmp(line, "theme = ", 8)) {
                g_theme = std::max(0, std::min(kNumThemes - 1, atoi(line + 8)));
            } else if (sscanf(line, "last = %63s", id) == 1) {
                for (int i = 0; i < kNumGames; i++)
                    if (!strcmp(kGames[i].id, id)) g_last = i;
            }
        }
        fclose(f);
    }
}

// ---- sound: the menu music (sd:/cps2/theme.pcm: 32 kHz, 16-bit, stereo, big-endian, looped) and the menu sounds, mixed by a thread into the
// same ring and DMA the games use (wii_audio.cpp); not ASND, which played nothing on this console
static const int kMusBuf = 16384;
static const int kMixFrames = 320, kMixRate = 32000; // a mix of 10 ms at a time
struct SfxVoice { const s16 *d; volatile int n; volatile float pos; };
static SfxVoice g_sv[10];
static volatile bool g_mplay, g_mstop;
static bool g_mthrOn;
static lwp_t g_mthr;
static volatile int g_mcb;
// The menu music held whole in memory (read once, on the splash screen), so that playing it never waits for the card: at the top of the
// second memory, given back before a game starts
static u8 *g_mmem;
static size_t g_mmemN, g_mmemAt;
static void *g_mmemOldHi;
static void MusicPreload() {
    if (!g_music || g_mmem) return;
    FILE *f = fopen(HP("/theme.pcm"), "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f) & ~3L;
    fseek(f, 0, SEEK_SET);
    u8 *hi = (u8 *)((u32)SYS_GetArena2Hi() & ~31u);
    u8 *at = hi - (((size_t)n + 31) & ~31u);
    if (n < 4 || at < (u8 *)SYS_GetArena2Lo() + 30 * 1024 * 1024) { // (not if the games' own memory would be short of it)
        fclose(f);
        Log("music: not preloaded (no room)");
        return;
    }
    size_t got = 0;
    while (got < (size_t)n) {
        const size_t r = fread(at + got, 1, std::min<size_t>(262144, (size_t)n - got), f);
        if (!r) break;
        got += r;
    }
    fclose(f);
    if (got < 4) return;
    g_mmemOldHi = SYS_GetArena2Hi();
    SYS_SetArena2Hi(at);
    g_mmem = at;
    g_mmemN = got & ~3u;
    g_mmemAt = 0;
    Log("music: theme.pcm in memory");
}
// (the thread is stopped first: AudioDown)
static void MusicRelease() {
    if (!g_mmem) return;
    SYS_SetArena2Hi(g_mmemOldHi);
    g_mmem = nullptr;
}
static void Sfx(int i) {
#ifdef HAVE_SFX
    if (!g_sfx || !g_aup || i < 0 || i > 9) return;
    static bool fl;
    if (!fl) {
        for (int k = 0; k < 10; k++) { DCFlushRange((void *)kSfxD[k], kSfxN[k]); g_sv[k].d = (const s16 *)kSfxD[k]; }
        fl = true;
    }
    g_sv[i].n = (int)(kSfxN[i] / 2);
    g_sv[i].pos = 0;
#else
    (void)i;
#endif
}
static void *MixThread(void *) {
    Log("audio: mixer start");
    static u8 mb[kMusBuf] __attribute__((aligned(32)));
    FILE *f = nullptr;
    int mn = 0, mat = 0; // bytes held in mb, and the read position
    static s16 mix[kMixFrames * 2];
    while (!g_mstop) {
        if (AudioRing() >= 3072) { usleep(8000); continue; } // (the ring holds ~96 ms; a mix is 10 ms: no need to look more often)
        const bool music = g_mplay && g_music;
        if (music && !f && !g_mmem) {
            f = fopen(HP("/theme.pcm"), "rb");
            Log(f ? "music: theme.pcm open" : "music: cannot open theme.pcm");
            if (!f) g_mplay = false;
        }
        int act[10], na = 0; // (the menu sounds playing in this mix: the others are not looked at per sample)
        for (int v = 0; v < 10; v++)
            if (g_sv[v].d && g_sv[v].pos < (float)g_sv[v].n) act[na++] = v;
        for (int i = 0; i < kMixFrames; i++) {
            int l = 0, r = 0;
            if (music && g_mmem) {
                if (g_mmemAt + 4 > g_mmemN) g_mmemAt = 0;
                l = (*(const s16 *)(g_mmem + g_mmemAt) * 100) >> 7;
                r = (*(const s16 *)(g_mmem + g_mmemAt + 2) * 100) >> 7;
                g_mmemAt += 4;
            } else if (music && f) {
                if (mat + 4 > mn) { // the next block of the file, from the top again at its end
                    size_t got = fread(mb, 1, kMusBuf, f);
                    if (got < 4) { fseek(f, 0, SEEK_SET); got = fread(mb, 1, kMusBuf, f); }
                    mn = (int)(got & ~3u);
                    mat = 0;
                }
                if (mat + 4 <= mn) {
                    l = (*(const s16 *)(mb + mat) * 100) >> 7; // (x 0.78, in integers)
                    r = (*(const s16 *)(mb + mat + 2) * 100) >> 7;
                    mat += 4;
                }
            }
            for (int a = 0; a < na; a++) {
                const int v = act[a];
                const int n = g_sv[v].n;
                const float p = g_sv[v].pos;
                if (p < n && g_sv[v].d) {
                    const int s = (int)(g_sv[v].d[(int)p] * 0.9f);
                    l += s;
                    r += s;
                    g_sv[v].pos = p + 1.5f; // 48 kHz voices at a 32 kHz mix
                }
            }
            mix[2 * i] = (s16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            mix[2 * i + 1] = (s16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
        AudioPush(mix, kMixFrames, kMixRate);
        g_mcb = g_mcb + 1;
        if (g_mcb == 100 || g_mcb == 1000) { char b[64]; snprintf(b, sizeof b, "audio: %d mixes, ring %u", (int)g_mcb, AudioRing()); Log(b); }
    }
    if (f) fclose(f);
    return nullptr;
}
static void AudioUp() {
    if (g_aup) return;
    AudioOpen();
    g_mstop = false;
    g_mthrOn = LWP_CreateThread(&g_mthr, MixThread, nullptr, nullptr, 32768, 64) == 0;
    Log(g_mthrOn ? "audio: up" : "audio: thread create failed");
    g_aup = true;
}
static void AudioDown() {
    if (!g_aup) return;
    g_mstop = true;
    if (g_mthrOn) LWP_JoinThread(g_mthr, nullptr);
    g_mthrOn = false;
    AudioClose();
    MusicRelease();
    g_aup = false;
}
static void MusicStart() { g_mplay = g_music; } // (the menu music: theme.pcm, if it is on the card and the setting is on)
static void MusicStop() { g_mplay = false; }
static void WriteCfg() {
    if (FILE *f = fopen(HP("/cps2.cfg"), "w")) {
        fprintf(f, "video = %s\nfilter = %s\nrenderer = %s\nframeskip = 0\nalignx = %d\naligny = %d\ndeflicker = %d\n", g_video == 0 ? "480i" : g_video == 1 ? "240p" : "480p", g_sharp ? "sharp" : "smooth", g_gpu ? "gx" : "cpu", g_ax, g_ay, g_defl ? 1 : 0);
        fclose(f);
    }
}
static void WriteFav(int last) {
    char path[64]; // (not HP: this runs on the art thread too)
    snprintf(path, sizeof path, "%s/launcher.cfg", g_home);
    if (FILE *f = fopen(path, "w")) {
        for (int i = 0; i < kNumGames; i++)
            if (g_fav[i]) fprintf(f, "fav = %s\n", kGames[i].id);
        fprintf(f, "music = %d\nsfx = %d\ntheme = %d\n", g_music ? 1 : 0, g_sfx ? 1 : 0, g_theme);
        if (last >= 0) fprintf(f, "last = %s\n", kGames[last].id);
        fclose(f);
    }
}
static void WriteFavLast() { WriteFav(g_last); }
static void SaveFavSoon() { // (written by the art thread, so that the menu does not wait for the card)
    if (g_artOn) g_cfgSoon = true; else WriteFav(g_last);
}
static void LoadDip(const Game &g, u8 *dip) {
    memcpy(dip, g.dip, 3);
    char path[128];
    snprintf(path, sizeof path, HP("/%s.dip"), g.romset);
    unsigned a, b, c;
    if (FILE *f = fopen(path, "r")) {
        if (fscanf(f, "%x %x %x", &a, &b, &c) == 3) {
            dip[0] = a;
            dip[1] = b;
            dip[2] = c;
        }
        fclose(f);
    }
}
static void SaveDip(const Game &g, const u8 *dip) {
    char path[128];
    snprintf(path, sizeof path, HP("/%s.dip"), g.romset);
    if (FILE *f = fopen(path, "w")) {
        fprintf(f, "%02X %02X %02X\n", dip[0], dip[1], dip[2]);
        fclose(f);
    }
}
// The names in the folders that say what is installed, read once each: asking the card for each game by itself walks the whole folder every
// time, which took longer with every game added
static std::vector<std::string> g_names[3]; // cps2/games, cps2/rom, cps2 itself
static void ReadNames() {
    static const char *dirs[3] = {"/games", "/rom", ""};
    for (int k = 0; k < 3; k++) {
        std::vector<std::string> &v = g_names[k];
        v.clear();
        if (DIR *d = opendir(HP(dirs[k]))) {
            while (const dirent *e = readdir(d)) {
                std::string n = e->d_name;
                for (char &c : n) if (c >= 'A' && c <= 'Z') c += 32; // (the card's names do not tell capitals apart)
                v.push_back(n);
            }
            closedir(d);
        }
        std::sort(v.begin(), v.end());
    }
}
static bool Named(int k, const char *a, const char *b = "") {
    std::string n = std::string(a) + b;
    for (char &c : n) if (c >= 'A' && c <= 'Z') c += 32;
    return std::binary_search(g_names[k].begin(), g_names[k].end(), n);
}
static bool Installed(int i) {
    if (!Named(0, kGames[i].id, ".dol")) return false;
    if (!strcmp(kGames[i].id, "mgba")) return true; // (the emulator's own menu finds the GBA ROMs on the card)
    if (!strcmp(kGames[i].id, "3sx")) { // (not a ROM set: the player's own disc file, copied to cps2/3sx/)
        struct stat st;
        return stat(HP("/3sx/SF33RD.AFS"), &st) == 0;
    }
    if (!strcmp(kGames[i].id, "aleste") || !strcmp(kGames[i].id, "metalgear") || !strcmp(kGames[i].id, "metalgear2") || !strcmp(kGames[i].id, "aleste2") || !strcmp(kGames[i].id, "mrghost")) { // (the player's own MSX ROM)
        return Named(1, kGames[i].id, ".rom");
    }
    if (!strcmp(kGames[i].id, "simpsons") || !strcmp(kGames[i].id, "tmnt") || !strcmp(kGames[i].id, "outrunners") || !strcmp(kGames[i].id, "segasonic")) { // (not a ROM folder: the asset pack made from the ROM set on a computer)
        return Named(2, kGames[i].id, ".assets");
    }
    // the game's ROM set has to be on the card too: a folder, or a .zip or .7z
    const char *ext[3] = {"", ".zip", ".7z"};
    for (int e = 0; e < 3; e++)
        if (Named(1, kGames[i].romset, ext[e])) return true;
    return false;
}

// ---------------------------------------------------------------- starting a game's program

#include "../bootdol.h"
static void *ArenaAlloc(u32 n) {
    u8 *p = (u8 *)(((u32)SYS_GetArena2Lo() + 31) & ~31u);
    if ((u32)p + n > (u32)SYS_GetArena2Hi()) return nullptr;
    SYS_SetArena2Lo(p + n);
    return p;
}

// ---------------------------------------------------------------- the screens

static std::vector<int> g_list;
static const int kTabs = 9;
static int g_tab; // 0 all, 1 CPS-1, 2 CPS-2, 3 CPS-3, 4 Konami, 5 Sega, 6 MSX/GBA, 7 Neo Geo, 8 favourites
static const int kRows = 7; // game rows on screen (the list's box runs from the snapshot window's top edge to its bottom)
static int g_sel, g_top;
static int g_installedCount;
static bool g_inst[kNumGames];
static unsigned g_frame;
// a name that does not fit slides to and fro inside its box (pausing at each end); one that fits is just drawn
static void TextSlide(float x, float y, float size, Col c, const char *s, float maxw) {
    const float over = TextW(s, size) - maxw;
    if (over <= 0) {
        Text(x, y, size, c, s);
        return;
    }
    const int hold = 50, run = (int)(over * 0.7f) + 1; // a pixel and a half a frame
    const int t = (int)(g_frame % (2 * (hold + run)));
    const int u = t < hold ? 0 : t < hold + run ? t - hold : t < 2 * hold + run ? run : 2 * (hold + run) - t;
    const float f = (float)g_rmode->efbHeight / 480.0f;
    GX_SetScissor((u32)x, (u32)(f * (y - 3)), (u32)maxw, (u32)(f * (size + 8)));
    Text(x - over * u / run, y, size, c, s);
    GX_SetScissor(0, 0, g_rmode->fbWidth, g_rmode->efbHeight);
}
static char g_toast[160];
static int g_toastT;

static void Rebuild(int keep = -1) {
    g_list.clear();
    for (int i = 0; i < kNumGames; i++) {
        static const int tabCps[kTabs] = {0, 1, 2, 5, 3, 4, 6, 8, 0}; // (the system each tab shows; 0: any)
        if (g_tab >= 1 && g_tab <= 7 && kGames[i].cps != tabCps[g_tab] && !(g_tab == 6 && kGames[i].cps == 7)) continue; // (the MSX tab holds the GBA emulator too)
        if (g_tab == 8 && !g_fav[i]) continue;
        if (!g_inst[i]) continue; // (a game that is not on the card is not listed)
        g_list.push_back(i);
    }
    std::stable_sort(g_list.begin(), g_list.end(), [](int a, int b) { return strcasecmp(kGames[a].name, kGames[b].name) < 0; }); // (alphabetical)
    g_sel = 0;
    for (size_t k = 0; k < g_list.size(); k++)
        if ((int)g_list[k] == keep) g_sel = (int)k;
    g_top = std::max(0, std::min(g_sel - 3, (int)g_list.size() - kRows));
}
static void Toast(const char *s) {
    snprintf(g_toast, sizeof g_toast, "%s", s);
    g_toastT = 600;
}

static const Col kMint = 0x00d285ff, kPink = 0xff3e8aff, kAmber = 0xffb703ff, kCyan = 0x00b4d8ff;
static const Col kAcc[6][2] = {{0x00d285ff, 0xff3e8aff}, {0xffb703ff, 0xef4444ff}, {0x00b4d8ff, 0xffb703ff},
                               {0xa855f7ff, 0x38bdf8ff}, {0x22c55eff, 0xeab308ff}, {0xf97316ff, 0x00d285ff}};
static const Col *Accent(int game) {
    unsigned h = 0;
    for (const char *p = kGames[game].id; *p; p++) h = h * 31 + (unsigned char)*p;
    return kAcc[h % 6];
}

static void Pill(float x, float y, const char *s, Col fill, Col text, float size = 11) {
    const float w = TextW(s, size) + 10;
    Panel(x, y, w, size + 8, fill, fill, 0, 3);
    Text(x + 5, y + 4, size, text, s);
}
static float PillW(const char *s, float size = 11) { return TextW(s, size) + 10; }
static float WPillW(const char *s, float size = 11) { return TextW(s, size) + 14; }

static int Buttons(const Game &g) {
    if (!strcmp(g.id, "cybots")) return 4;
    if (!strcmp(g.id, "pocket_fighter")) return 3;
    if (!strcmp(g.genre, "Fighting")) return 6;
    return 2;
}

// ---- Multi-Palette Theme System (Default 0: Crimson-Violet Core, matching the existing card look)
struct CabTheme {
    const char *name;
    bool light;
    Col bg0, bg1, shell;
    Col panel, panelT, panelB;
    Col sub, subB, div;
    Col ink, muted, row, rowT;
    Col act, actText, actSub;
    Col acc2, acc3;
};
static const CabTheme kThemes[kNumThemes] = {
    // 0: Crimson-Violet Core (Default)
    {"CRIMSON-VIOLET", false,
     0x26202eff, 0x110e16ff, 0x15121aff,
     0x201b27ff, 0x201b27cc, 0x4a2a5cff,
     0x2b2236ff, 0x683b80ff, 0x3e284dff,
     0xf3f1e8ff, 0xc2bec6ff, 0x251f2eff, 0xeae7dcff,
     0xe62e5cff, 0xffffffff, 0xffe4ebff,
     0xe2e0d4ff, 0x7e389eff},
    // 1: Tactical Titanium & Amber-Steel
    {"TACTICAL TITANIUM", true,
     0xffffffff, 0xe2e7eeff, 0xeaedf2ff,
     0xf8fafcff, 0xf8fafcd8, 0xcbd3deff,
     0xe6ebf1ff, 0xbcc6d4ff, 0xced6e2ff,
     0x0f141cff, 0x4b5565ff, 0xffffffff, 0x141b24ff,
     0xd95d00ff, 0xffffffff, 0xffedd5ff,
     0x1d4ed8ff, 0x0f766eff},
    // 2: Evangelion Unit-01
    {"EVANGELION 01", false,
     0x25193dff, 0x100a1cff, 0x140d21ff,
     0x1f1533ff, 0x1f1533cc, 0x482c75ff,
     0x2a1d45ff, 0x623e9eff, 0x3e2666ff,
     0xf3effaff, 0xb9a6dbff, 0x24183bff, 0xebe3f7ff,
     0x84f527ff, 0x0d1a03ff, 0x1c3607ff,
     0xff6a13ff, 0xa855f7ff},
    // 3: Volt Core
    {"VOLT CORE", false,
     0x2f3338ff, 0x16181aff, 0x1c1f22ff,
     0x2a2e33ff, 0x2a2e33cc, 0x4a5058ff,
     0x363b42ff, 0x5e656eff, 0x434850ff,
     0xf0f2f4ff, 0xb6bcc4ff, 0x30353bff, 0xe4e7ebff,
     0xb2e028ff, 0x141905ff, 0x263008ff,
     0xc7cdd4ff, 0x95bf1dff},
    // 4: Amethyst Core Dark
    {"AMETHYST DARK", false,
     0x1e2432ff, 0x0e1118ff, 0x12151eff,
     0x1a1f2cff, 0x1a1f2ccc, 0x353f57ff,
     0x232a3bff, 0x465370ff, 0x2e374dff,
     0xeef2f6ff, 0xaebad0ff, 0x1e2433ff, 0xe2e8f0ff,
     0xb86ce0ff, 0x12071aff, 0x291038ff,
     0x6bb4e6ff, 0xc8b8ebff},
    // Tactical Obsidian & Ember-Copper (:root default in astro_arcade_wii_multi_system_comp_frontend(4).html)
    {"TACTICAL OBSIDIAN", false,
     0x13171eff, 0x07080bff, 0x090b0fff,
     0x10141bff, 0x10141bcc, 0x242b38ff,
     0x171c26ff, 0x2c3545ff, 0x232a36ff,
     0xf1f5f9ff, 0x8b97a8ff, 0x141922ff, 0xe2e8f0ff,
     0xea580cff, 0xffffffff, 0xffedd5ff,
     0x38bdf8ff, 0x2dd4bfff},
    // Pastel Core Light (:root default in pastel_core_rose_berry_mint_jade_warm_ivory.html)
    {"PASTEL CORE LIGHT", true,
     0xf4f5ecff, 0xd1d4beff, 0xdcdfc9ff,
     0xf1f2e8ff, 0xf1f2e8d8, 0xb7bcafff,
     0xdfe2ceff, 0x9fa496ff, 0xc2c6b8ff,
     0x362a2eff, 0x5d5155ff, 0xf9faf4ff, 0x3a2e32ff,
     0xd95f89ff, 0xffffffff, 0xfff0f5ff,
     0x3ba882ff, 0xe68e80ff},
    // Pearl Core Dark (.theme-pearl-dark)
    {"PEARL CORE DARK", false,
     0x2d3135ff, 0x181a1cff, 0x1e2124ff,
     0x292c30ff, 0x292c30cc, 0x484d52ff,
     0x34383dff, 0x5a6066ff, 0x41464bff,
     0xf1f2e9ff, 0xc6c8baff, 0x2f3338ff, 0xe5e6d8ff,
     0xeb6e2bff, 0xffffffff, 0xfff4e8ff,
     0xe5e6d8ff, 0x9da093ff},
    // Pearl Core Light (.theme-pearl-light)
    {"PEARL CORE LIGHT", true,
     0xf3f4ebff, 0xd1d3c2ff, 0xdadcc9ff,
     0xeff0e6ff, 0xeff0e6d8, 0xb8bbb0ff,
     0xdcdecbff, 0xa5a89bff, 0xc2c5b8ff,
     0x2c2f31ff, 0x565b5eff, 0xf8f9f3ff, 0x34383bff,
     0xeb6e2bff, 0xffffffff, 0xfff4e8ff,
     0x4e5356ff, 0x797e75ff},
    // Hex Core Light (.theme-hex-light)
    {"HEX CORE LIGHT", true,
     0xf8fafcff, 0xd5dce4ff, 0xdfe5ecff,
     0xf4f6f9ff, 0xf4f6f9d8, 0xc2cbd6ff,
     0xe1e6edff, 0xb3bdc9ff, 0xc7d0dbff,
     0x16191eff, 0x49525eff, 0xffffffff, 0x1b2026ff,
     0xe86f24ff, 0xffffffff, 0xfff4c2ff,
     0x7ab317ff, 0x2b3038ff},
    // Hex Core Dark (.theme-hex-core)
    {"HEX CORE DARK", false,
     0x262b32ff, 0x111317ff, 0x15181cff,
     0x20242aff, 0x20242acc, 0x3d434dff,
     0x2b3038ff, 0x525a66ff, 0x383e47ff,
     0xf1f3f5ff, 0xb4bcc6ff, 0x252a31ff, 0xe6e9edff,
     0xa4d82aff, 0x121706ff, 0x222b0bff,
     0xe86f24ff, 0xd9dee4ff},
    // Solar Core (.theme-solar-core)
    {"SOLAR CORE", false,
     0x4f181fff, 0x240a0eff, 0x2b0c10ff,
     0x3e1218ff, 0x3e1218cc, 0x7a1a21ff,
     0x54171fff, 0x9e222aff, 0x6e181fff,
     0xfff8ebff, 0xf2cf7eff, 0x47151cff, 0xfdf2dcff,
     0xcde023ff, 0x240a0eff, 0x47151cff,
     0xdc6b19ff, 0xdfb21fff},
    // Nuclear Green (.theme-nuclear-green)
    {"NUCLEAR GREEN", false,
     0x0d1a0fff, 0x030704ff, 0x050a06ff,
     0x09120bff, 0x09120bcc, 0x19381eff,
     0x0f1f12ff, 0x24522bff, 0x18361cff,
     0xeaffecff, 0x78b882ff, 0x0c170eff, 0xd6ffd9ff,
     0x39ff14ff, 0x041205ff, 0x0b2b0dff,
     0x00f5d4ff, 0xd4ff00ff},
    // Papaya Dark (.theme-papaya-dark)
    {"PAPAYA DARK", false,
     0x22130bff, 0x0d0704ff, 0x110905ff,
     0x1b0f09ff, 0x1b0f09cc, 0x422515ff,
     0x26150cff, 0x57311cff, 0x3e2213ff,
     0xfff4eaff, 0xc99b7cff, 0x21120aff, 0xfce8d8ff,
     0xff6b22ff, 0x160902ff, 0x3b1704ff,
     0x2dd4a8ff, 0xffbe3bff},
    // Papaya Light (.theme-papaya-light)
    {"PAPAYA LIGHT", true,
     0xfffcf8ff, 0xf7e4cfff, 0xfdf0e2ff,
     0xffffffff, 0xffffffd8, 0xf0ccb0ff,
     0xfcead7ff, 0xe8bd96ff, 0xf0ceb0ff,
     0x2b1408ff, 0x824d31ff, 0xffffffff, 0x33180aff,
     0xf26419ff, 0xffffffff, 0xfff3e0ff,
     0x1e846bff, 0xf6ae2dff},
    // Multi-Color Neon (.theme-neon-multi)
    {"NEON MULTI", false,
     0x10162bff, 0x05070eff, 0x070a14ff,
     0x0d1224ff, 0x0d1224cc, 0x283259ff,
     0x141b36ff, 0x384478ff, 0x252f54ff,
     0xf8fafcff, 0xa5b4fcff, 0x11172eff, 0xeef2ffff,
     0x00e5ffff, 0x06101cff, 0x092638ff,
     0xff2aa1ff, 0xffd000ff},
    // Matcha Inverted (.theme-matcha-inverted)
    {"MATCHA DARK", false,
     0x142218ff, 0x070d09ff, 0x09100bff,
     0x111d15ff, 0x111d15cc, 0x26422eff,
     0x17271cff, 0x2f5239ff, 0x243e2cff,
     0xf2fbf4ff, 0x92b89bff, 0x15241aff, 0xe6f6eaff,
     0x6bc443ff, 0x09140bff, 0x122916ff,
     0x48b872ff, 0x9be15dff},
    // Crisp White & Matcha Green Tea (.theme-matcha-white)
    {"MATCHA WHITE", true,
     0xffffffff, 0xe8efe8ff, 0xf1f6f1ff,
     0xffffffff, 0xffffffd8, 0xcde0cdff,
     0xe7f0e7ff, 0xbcd4bcff, 0xcfe0cfff,
     0x122115ff, 0x4b694eff, 0xffffffff, 0x162819ff,
     0x5a9e38ff, 0xffffffff, 0xecfae3ff,
     0x2e7d4bff, 0x7cb342ff},
    // Infinity Gene Inverted Rose (.theme-infinity-rose)
    {"INFINITY ROSE", true,
     0xffffffff, 0xf5dfebff, 0xfae8f1ff,
     0xfff7fbff, 0xfff7fbd8, 0xe8bfd6ff,
     0xf6dfecff, 0xdfa8c7ff, 0xe7bdd4ff,
     0x1a0613ff, 0x6e3656ff, 0xffffffff, 0x220919ff,
     0xbe1255ff, 0xffffffff, 0xffd6e6ff,
     0x9d174dff, 0x7e22ceff},
    // Infinity Gene Dark (.theme-infinity-dark)
    {"INFINITY DARK", false,
     0x1a0d1aff, 0x080409ff, 0x0c060dff,
     0x140a15ff, 0x140a15cc, 0x382039ff,
     0x1e1020ff, 0x4a2b4dff, 0x351d37ff,
     0xf7ecf5ff, 0xb59ab2ff, 0x180c19ff, 0xebdcebff,
     0xe11d68ff, 0xffffffff, 0xffd6e6ff,
     0xff85b3ff, 0xa855f7ff},
    // Locked-In Black Mode (.theme-black)
    {"BLACK MODE", false,
     0x181c24ff, 0x0c0e12ff, 0x0f1217ff,
     0x151921ff, 0x151921cc, 0x272e39ff,
     0x1c222cff, 0x2d3542ff, 0x262d38ff,
     0xf1f5f9ff, 0x94a3b8ff, 0x1a2029ff, 0xe2e8f0ff,
     0x00b4e6ff, 0x06121aff, 0x0b2938ff,
     0x38bdf8ff, 0x2bc48aff},
    // Classic Cream Astro City (.theme-cream)
    {"CLASSIC CREAM", true,
     0xfaf8f4ff, 0xe4dfd3ff, 0xf1eee6ff,
     0xf6f4eeff, 0xf6f4eed8, 0xcec8bbff,
     0xe8e4daff, 0xcbc5b8ff, 0xd4cfc3ff,
     0x141619ff, 0x585e68ff, 0xffffffd9, 0x141619ff,
     0x141619ff, 0xffffffff, 0x9ca3afff,
     0x0284c7ff, 0x2bc48aff}
};
static inline const CabTheme &T() { return kThemes[(g_theme >= 0 && g_theme < kNumThemes) ? g_theme : 0]; }
static const Col kPink2 = 0xff5c85ff;
static const Col kBtnCyan = 0x00d8f5ff, kBtnPink = 0xff2aa1ff, kBtnYel = 0xffd000ff, kBtnNavy = 0x161e3dff, kBtnNavyB = 0x3d4d8fff;

// ---- flat, theme-harmonized buttons and badges. Roles: 0 primary (A / punch), 1 secondary (X / kick), 2 tertiary (Y, tabs), 3 system (Z, -, select)
struct BtnStyle { Col top, bot, border, text; };
static BtnStyle ThemeBtn(int role) {
    const CabTheme &th = T();
    Col base = th.act, txt = th.actText, bdr = 0;
    if (role == 1) {
        base = th.acc3;
        const int lum = (int)(((base >> 24) & 255) * 30 + ((base >> 16) & 255) * 59 + ((base >> 8) & 255) * 11) / 100;
        txt = lum > 150 ? 0x141905ff : 0xffffffff; // (bright accents: dark ink)
    } else if (role == 2) {
        base = th.acc2;
        txt = th.light ? 0xffffffff : 0x12141aff;
    } else if (role == 3) {
        return {th.sub, th.sub, th.subB, th.ink};
    }
    bdr = th.light ? Mix(base, 0x000000ff, 26) : Mix(base, 0xffffffff, 30);
    return {base, base, bdr, txt};
}
static void FlatBox(float x, float y, float w, float h, float r, Col fill, Col border) {
    r = std::min(r, std::min(w, h) * 0.5f - 1.0f); // (a corner radius that is half the box leaves no middle piece: its seams show)
    if (border & 255) {
        RoundFill(x, y, w, h, r, border, border);
        RoundFill(x + 2.0f, y + 2.0f, w - 4.0f, h - 4.0f, std::max(1.0f, r - 2.0f), fill, fill);
    } else {
        RoundFill(x, y, w, h, r, fill, fill);
    }
}
static void PillB(float x, float y, float w, float h, const char *s, Col fill, Col text, Col border, float size = 11) {
    const float r = (w <= h + 2.0f) ? std::min(12.0f, h * 0.5f) : (h > 20 ? 6.0f : 4.0f);
    FlatBox(x, y, w, h, r, fill, border);
    TextC(x + w / 2, y + (h - size) / 2 - 1, size, text, s);
}
static void PillRole(float x, float y, float w, float h, const char *s, int role, float size = 11) {
    const BtnStyle st = ThemeBtn(role);
    const float r = (w <= h + 2.0f) ? std::min(12.0f, h * 0.5f) : 6.0f;
    FlatBox(x, y, w, h, r, st.top, st.border);
    TextC(x + w / 2, y + (h - size) / 2 - 1, size, st.text, s);
}

// wii remote battery: 0..4 bars, -1 when no remote is connected on that channel
static int BatBars(int chan) {
    u32 type;
    if (WPAD_Probe(chan, &type) != WPAD_ERR_NONE) return -1;
    WPADData *d = WPAD_Data(chan);
    if (!d) return -1;
    int v = d->battery_level;
    int pct = v > 100 ? std::min(100, v * 100 / 200) : v;
    int bars = (pct + 12) / 25;
    return bars < 0 ? 0 : bars > 4 ? 4 : bars;
}
static void DrawBattery(float x, float y, const char *tag, int bars, Col barCol) {
    const CabTheme &th = T();
    Text(x, y + 2, 8, bars >= 0 ? th.ink : th.muted, tag);
    const float bx = x + 15;
    Panel(bx, y, 22, 12, th.panel, th.panel, th.panelB, 3);
    for (int i = 0; i < 4; i++) Rect(bx + 2.5f + i * 4.3f, y + 2.5f, 2.8f, 7, (bars >= 0 && i < bars) ? barCol : th.div);
    Rect(bx + 22, y + 4, 2, 4, th.muted);
}

// the console's network (for online play and the updater): started once in the background after the splash, polled each frame without
// waiting; shut down before a game starts (the game's program takes over all memory)
static int g_net;            // 0 not started, 1 connecting, 2 connected, 3 failed
static u32 g_netIp;          // the address the console was given (host order), when connected
static unsigned g_netAt;     // frame of the last start or failure
static int g_netTries;
static void NetStop() {
    if (g_net != 0) net_deinit();
    g_net = 0;
    g_netIp = 0;
    g_netTries = 0; // (so that it comes up again if the game did not start)
}
static void NetPoll() {
    if (g_net == 0 && g_frame > 30 && g_netTries < 3) { // (a few tries: the access point can take a moment)
        g_netTries++;
        g_netAt = g_frame;
        g_net = net_init_async(nullptr, nullptr) == 0 ? 1 : 3;
        if (g_net == 3) { net_deinit(); }
    } else if (g_net == 1) {
        const s32 st = net_get_status();
        if (st != -EBUSY) {
            g_netIp = st == 0 ? (u32)net_gethostip() : 0;
            g_net = g_netIp ? 2 : 3;
            g_netAt = g_frame;
            char nb[96];
            snprintf(nb, sizeof nb, "network: %s (status %d, address %u.%u.%u.%u)", g_net == 2 ? "connected" : "not connected", (int)st,
                     (g_netIp >> 24) & 255, (g_netIp >> 16) & 255, (g_netIp >> 8) & 255, g_netIp & 255);
            Log(nb);
            if (g_net == 3) net_deinit();
        }
    } else if (g_net == 3 && g_netTries < 3 && g_frame - g_netAt > 1800) { // (half a minute on: again)
        g_net = 0;
    }
}

// storage and network glyphs (left of the controller batteries): SD card, USB stick, Wi-Fi. SD and USB light up when that card or stick is
// mounted (looked at every couple of seconds, by ArtThread); Wi-Fi shows the network's real state (NetPoll)
static void DrawStatus() {
    const CabTheme &th = T();
    Panel(15, 18, 287, 30, th.sub, th.sub, th.subB, 7);
    const bool sdHome = !strcmp(g_dev, "sd:");
    // Wi-Fi: four rising bars, all lit when the console has an address; climbing while it connects; dim when it has none
    NetPoll();
    {
        const float x = 28, y = 27;
        const int lit = g_net == 2 ? 4 : g_net == 1 ? 1 + (int)((g_frame / 15) % 4) : 0;
        for (int i = 0; i < 4; i++) Rect(x + i * 5, y + 12 - (3 + i * 3), 3, 3 + i * 3, i < lit ? th.act : th.div);
        Text(x + 25, y + 3, 9, g_net == 2 ? th.ink : th.muted, g_net == 2 ? "ONLINE" : g_net == 1 ? "WI-FI..." : "OFFLINE");
    }
    // SD card: a card with its corner cut and contact lines
    {
        const float x = 108, y = 25;
        const Col c = g_hasSd ? th.act : th.div;
        Panel(x, y, 13, 17, c, c, th.panelB, 2);
        Rect(x + 8, y, 5, 3, th.sub); // the cut corner
        for (int i = 0; i < 3; i++) Rect(x + 3 + i * 3, y + 9, 2, 6, th.sub);
        Text(x + 19, y + 4, 9, g_hasSd ? th.ink : th.muted, sdHome && g_hasSd ? "SD IN USE" : "SD");
    }
    // USB stick: a plug with two pins on a body
    {
        const float x = 200, y = 28;
        const Col c = g_hasUsb ? th.act : th.div;
        Panel(x, y + 2, 9, 9, c, c, th.panelB, 2); // the plug
        Rect(x + 2, y + 4, 2, 5, th.sub);
        Rect(x + 5, y + 4, 2, 5, th.sub);
        Panel(x + 9, y, 14, 13, c, c, th.panelB, 3); // the body
        Text(x + 29, y + 2, 9, g_hasUsb ? th.ink : th.muted, !sdHome && g_hasUsb ? "USB IN USE" : "USB");
    }
}

static void DrawHeader() {
    const CabTheme &th = T();
    DrawStatus();
    // 4-player controller batteries + clock (right side)
    Panel(308, 18, 204, 30, th.sub, th.sub, th.subB, 7);
    DrawBattery(315, 27, "P1", BatBars(0), th.act);
    Rect(359, 25, 1, 14, th.div);
    DrawBattery(364, 27, "P2", BatBars(1), th.acc2);
    Rect(408, 25, 1, 14, th.div);
    DrawBattery(413, 27, "P3", BatBars(2), th.act);
    Rect(457, 25, 1, 14, th.div);
    DrawBattery(462, 27, "P4", BatBars(3), th.acc2);

    time_t t = time(nullptr);
    struct tm *tm = gmtime(&t);
    int hh = tm ? tm->tm_hour : 12, mm = tm ? tm->tm_min : 0;
    const bool pm = hh >= 12;
    hh = hh % 12 ? hh % 12 : 12;
    char ck[16];
    snprintf(ck, sizeof ck, "%02d:%02d", hh, mm);
    Panel(518, 18, 102, 30, th.sub, th.sub, th.subB, 7);
    {   // the time and AM/PM as one group, centred in the box (the digits are not all as wide, and the group sat to the left)
        const char *ap = pm ? "PM" : "AM";
        const float cw = TextW(ck, 14), aw = TextW(ap, 9), gap = 5;
        const float x0 = 518 + (102 - (cw + gap + aw)) / 2;
        Text(x0, 23, 14, th.ink, ck);
        Text(x0 + cw + gap, 26, 9, th.act, ap);
    }
}

static void DrawTabs() {
    const CabTheme &th = T();
    static const char *names[kTabs] = {"ALL", "CPS1", "CPS2", "CPS3", "KONAMI", "SEGA", "MSX/GBA", "NEO GEO", "FAV"};
    Panel(15, 66, 274, 336, th.panelT, th.panelT, th.panelB, 10); // (top and bottom edges as the snapshot window's and the box below it)
    // the tabs keep their size and run on past the box, where they are cut off (a part of one shows that there are more); the row glides
    // along as L and R move the choice, so that the chosen tab and a little of its neighbours show
    const float boxL = 23, boxW = 258, gap = 3, pad = 8, fs = 10, ty0 = 74, peek = 14;
    float tw[kTabs], tx[kTabs], total = 0;
    for (int i = 0; i < kTabs; i++) {
        tw[i] = TextW(names[i], fs) + 2 * pad;
        tx[i] = total;
        total += tw[i] + gap;
    }
    total -= gap;
    static float cur, want;
    {
        const float lo = tx[g_tab] - (g_tab > 0 ? peek : 0);                                   // (the chosen tab's left edge, with a bit of the one before)
        const float hi = tx[g_tab] + tw[g_tab] + (g_tab < kTabs - 1 ? peek : 0) - boxW;        // (its right edge, with a bit of the next)
        if (want > lo) want = lo;
        if (want < hi) want = hi;
        want = std::max(0.0f, std::min(want, std::max(0.0f, total - boxW)));
        const float d = want - cur;
        cur = std::fabs(d) < 0.4f ? want : cur + d * 0.22f; // (a short glide, about a quarter of a second)
    }
    const float f = (float)g_rmode->efbHeight / 480.0f;
    GX_SetScissor((u32)boxL, (u32)(f * (ty0 - 6)), (u32)boxW, (u32)(f * 34)); // (taller than the tabs: their border and glow reach past them; only the sides are cut)
    for (int i = 0; i < kTabs; i++) {
        const float x = boxL + tx[i] - cur;
        if (x + tw[i] < boxL || x > boxL + boxW) continue;
        const bool on = i == g_tab;
        Panel(x, ty0, tw[i], 22, on ? th.act : th.sub, on ? th.act : th.sub, on ? th.act : th.subB, 5);
        TextC(x + tw[i] / 2, ty0 + (22 - fs) / 2 - 1, fs, on ? th.actText : th.muted, names[i]);
    }
    GX_SetScissor(0, 0, g_rmode->fbWidth, g_rmode->efbHeight);
    Rect(23, 101, 258, 2, th.div);
    char b[24];
    snprintf(b, sizeof b, "%02d/%02d", g_list.empty() ? 0 : g_sel + 1, (int)g_list.size());
    TextR(281, 386, 10, th.muted, b);
}

static void DrawList() {
    const CabTheme &th = T();
    const float x = 23, y0 = 107, w = 250, rh = 37;
    if (g_list.empty()) {
        TextC(x + w / 2, y0 + 60, 13, th.rowT, "NO FAVOURITES YET");
        TextC(x + w / 2, y0 + 80, 11, th.muted, "PRESS Y ON A GAME");
        return;
    }
    for (int r = 0; r < kRows; r++) {
        const int k = g_top + r;
        if (k >= (int)g_list.size()) break;
        const int gi = g_list[k];
        const Game &g = kGames[gi];
        const bool on = k == g_sel;
        const float y = y0 + r * rh;
        if (on) Shadow(x + 3, y, w - 3, rh - 3, 0.55f, Alpha(th.act, 0x90)); // the selected row glows
        if (on) Panel(x + 3, y, w - 3, rh - 3, th.act, Mix(th.act, 0x000000ff, 30), 0xffedd599, 6);
        else Panel(x, y, w, rh - 3, th.row, th.row, th.panelB, 6);
        const float tx = on ? x + 9 : x + 6;
        const Col nameC = !g_inst[gi] ? (on ? Alpha(th.actText, 0x99) : th.muted) : on ? th.actText : th.rowT;
        if (on) TextSlide(tx, y + 4, 13, nameC, g.name, w - 88);
        else Text(tx, y + 4, 13, nameC, Fit(g.name, 13, w - 88).c_str());
        char sub[64];
        snprintf(sub, sizeof sub, "%s  %s", g.year ? std::to_string(g.year).c_str() : "----", g.genre);
        Text(tx, y + 19, 9, on ? th.actSub : th.muted, Fit(sub, 9, w - 88).c_str());
        const char *sys = g.cps == 8 ? "NEO GEO" : g.cps == 1 ? "CPS1" : g.cps == 3 ? "KONAMI" : g.cps == 4 ? "SEGA" : g.cps == 5 ? "CPS3" : g.cps == 7 ? "GBA" : g.cps == 6 ? "MSX2" : "CPS2";
        const float pw = PillW(sys, 9);
        Col pf, pt, pb;
        if (on) { pf = 0x1b1721ff; pt = 0xf3f1e8ff; pb = 0xffffff66; }
        else if (g.cps == 1) { pf = th.sub; pt = th.ink; pb = th.subB; }
        else { pf = Mix(th.sub, th.acc2, 42); pt = th.acc2; pb = Alpha(th.acc2, 0x77); }
        Panel(x + w - pw - 6, y + 4, pw, 17, pf, pf, pb, 3);
        Text(x + w - pw - 1, y + 8, 9, pt, sys);
        if (g_fav[gi]) Text(x + w - pw - 20, y + 5, 14, kBtnYel, "*");
        Rect(x + w - 14, y + 23, 7, 7, g_inst[gi] ? (on ? th.actText : th.act) : (on ? Alpha(th.actText, 0x44) : th.div));
    }
    if ((int)g_list.size() > kRows) {
        const float thH = rh * kRows * (float)kRows / g_list.size();
        const float ty = y0 + (rh * kRows - thH) * g_top / (g_list.size() - kRows);
        Rect(x + w + 3, ty, 4, thH, th.subB);
    }
}

static void DrawScreenBox(int gi) {
    const CabTheme &th = T();
    const float x = 304, y = 70, w = 317, h = 174;
    const Col *ac = Accent(gi);
    Panel(x - 4, y - 4, w + 8, h + 8, th.panelT, Alpha(th.shell, 0xcc), th.panelB, 10);
    Rect(x, y, w, h, 0x000000ff);
    if (g_shots > 0) {
        if (g_artNew) {
            g_artNew = false;
            g_artSince = g_frame;
        }
        // the pictures stay on the first for a second and a half after a game is chosen (90 frames), then change every 200 frames
        const unsigned held = g_frame - g_artSince;
        const unsigned t = held < 90 ? 0 : held - 90;
        const int phase = (t / 200) % g_shots;
        const int into = t % 200;
        ImageFit(*g_shot[phase], x, y, w, h);
        if (g_shots > 1 && into > 170) ImageFit(*g_shot[(phase + 1) % g_shots], x, y, w, h, (into - 170) * 255 / 30);
    } else {
        RectV(x, y, w, h, Mix(0x000000ff, ac[0], 50), Mix(0x000000ff, ac[1], 40));
        TextC(x + w / 2, y + h / 2 - 20, 22, 0xffffffdd, Fit(kGames[gi].name, 22, w - 20).c_str());
        char b[96];
        snprintf(b, sizeof b, "ADD ART: %s/art/%s/", g_home, kGames[gi].id);
        if (g_artKnown[gi] && FirstShot(gi) < 0) TextC(x + w / 2, y + h / 2 + 10, 10, 0xffffff99, b); // (not while its picture is on its way)
    }
    // (the game's logo is no longer drawn over the picture's corner)
    const Game &g = kGames[gi];
    Pill(x + 6, y + 6, g.cps == 8 ? "NEO GEO" : g.cps == 1 ? "CPS-1" : g.cps == 3 ? "KONAMI" : g.cps == 4 ? "SEGA" : g.cps == 5 ? "CPS-3" : g.cps == 7 ? "GBA" : g.cps == 6 ? "MSX2" : "CPS-2", th.act, th.actText, 10);
    char b[48];
    snprintf(b, sizeof b, "%s  %sP", g.year ? std::to_string(g.year).c_str() : "----", g.players);
    const float bw = PillW(b, 10);
    Pill(x + w - bw - 6, y + 6, b, 0x000000b0, 0xf3f1e8ff, 10);
    if (!g_inst[gi]) Pill(x + w - 98, y + h - 24, "NOT INSTALLED", 0xb91c1cff, 0xffffffff, 10);
}

static void Dot(float x, float y, const char *s, int role) {
    const BtnStyle st = ThemeBtn(role);
    FlatBox(x + 1, y + 1, 22, 22, 11, st.top, st.border);
    TextC(x + 12, y + 7, 9, st.text, s);
}
static void DrawCard(int gi) {
    const CabTheme &th = T();
    const float x = 300, y = 254, w = 325, h = 148;
    const Game &g = kGames[gi];
    Panel(x, y, w, h, th.panelT, th.panelT, th.panelB, 8);
    Text(x + 12, y + 9, 13, th.ink, Fit(g.name, 13, w - 130).c_str());
    PillB(x + w - 108, y + 7, 98, 18, "INST. CARD", th.acc2, th.light ? 0xffffffff : 0x1c1a03ff, 0, 9);
    Rect(x + 10, y + 29, w - 20, 2, th.div);
    char b[48];
    snprintf(b, sizeof b, "%s  *  %s  *  %sP", g.year ? std::to_string(g.year).c_str() : "----", g.cps == 8 ? "NEO GEO" : g.cps == 3 ? "KONAMI" : g.cps == 4 ? "SEGA" : g.cps == 5 ? "CPS3" : g.cps == 1 ? "CPS1" : g.cps == 7 ? "GBA" : g.cps == 6 ? "MSX2" : "CPS2", g.players);
    Text(x + 12, y + 35, 9, th.muted, b);
    const int nb = Buttons(g);
    const float dx = x + 10, dy = y + 54;
    Panel(dx, dy, nb == 6 ? 100 : 78, 66, th.sub, th.sub, th.subB, 6);
    if (nb == 6) {
        Dot(dx + 8, dy + 8, "LP", 0); Dot(dx + 38, dy + 8, "MP", 0); Dot(dx + 68, dy + 8, "HP", 0);
        Dot(dx + 8, dy + 34, "LK", 1); Dot(dx + 38, dy + 34, "MK", 1); Dot(dx + 68, dy + 34, "HK", 1);
    } else if (nb == 4) {
        Dot(dx + 10, dy + 8, "A", 0); Dot(dx + 42, dy + 8, "W", 1);
        Dot(dx + 10, dy + 34, "B", 2); Dot(dx + 42, dy + 34, "S", 3);
    } else if (nb == 3) {
        Dot(dx + 4, dy + 21, "P", 0); Dot(dx + 28, dy + 21, "K", 1); Dot(dx + 52, dy + 21, "S", 2);
    } else {
        Dot(dx + 10, dy + 21, "1", 0); Dot(dx + 42, dy + 21, "2", 1);
    }
    const float mx = nb == 6 ? x + 118 : x + 96;
    const float mw = x + w - 10 - mx;
    Wrap(mx, y + 55, mw, 10, 13, th.rowT, g.desc, 5); // (the description, as far as it fits; all of it under {x})
}

static void PromptPill(float &x, float y, const char *btn, const char *what, int role) {
    const CabTheme &th = T();
    const bool single = strlen(btn) == 1;
    const float pw = single ? 22.0f : std::max(28.0f, WPillW(btn, 10));
    PillRole(x, y - 1, pw, 22, btn, role, 10);
    x += pw + 6;
    Text(x, y + 4, 11, th.rowT, what);
    x += TextW(what, 11) + 13;
}
static void DrawFooter() {
    const CabTheme &th = T();
    Panel(10, 430, 620, 32, th.panelT, th.panelT, th.panelB, 8);
    float x = 22;
    const float y = 436;
    if (g_device == 2) {
        PromptPill(x, y, "A/2", "START", 0);
        PromptPill(x, y, "1", "DETAILS", 1);
        PromptPill(x, y, "+", "TAB", 2);
        PromptPill(x, y, "-", "OPTIONS", 3);
    } else if (Psx()) {
        PromptPill(x, y, "CIRCLE", "START", 0);
        PromptPill(x, y, "SQUARE", "DETAILS", 1);
        PromptPill(x, y, "TRIANGLE", "FAV", 2);
        PromptPill(x, y, "L1/R1", "TAB", 2);
        PromptPill(x, y, "SELECT", "OPTIONS", 3);
    } else if (g_device == 3) {
        PromptPill(x, y, "E", "START", 0);
        PromptPill(x, y, "A", "DETAILS", 1);
        PromptPill(x, y, "B", "FAV", 2);
        PromptPill(x, y, "C/F", "TAB", 2);
        PromptPill(x, y, "CREDIT", "OPTIONS", 3);
    } else {
        PromptPill(x, y, "A", "START", 0);
        PromptPill(x, y, "X", "DETAILS", 1);
        PromptPill(x, y, "Y", "FAV", 2);
        PromptPill(x, y, "L/R", "TAB", 2);
        PromptPill(x, y, g_device == 1 ? "-" : "Z", "OPTIONS", 3);
    }
    const char *vm = g_video == 0 ? "480i" : g_video == 1 ? "240p" : "480p";
    PillB(572, y, 48, 20, vm, th.sub, th.ink, th.subB, 11);
}

// games with an arranged soundtrack pack on the card: the pack's file (in the data folder), and what the pack is called
struct OstPack { const char *id, *file, *label; };
static const OstPack kOst[] = {
    {"ghouls", "ghouls_x68k_midi.cpk", "X68000 MIDI"},
    {"daimakair", "ghouls_x68k_midi.cpk", "X68000 MIDI"},
    {"ffex", "ffight_arrange.cpk", "ARRANGED"},
    {"dstlkcex", "vampire_ex.cpk", "ARRANGED"},
    {"nw2arr", "vampire_arrange.cpk", "ARRANGED"},
    {"vsav_arrange", "vampire_arrange.cpk", "ARRANGED"},
};
static const OstPack *OstFor(const Game &g) {
    for (const OstPack &o : kOst)
        if (!strcmp(o.id, g.id)) return &o;
    return nullptr;
}
static bool HasOst(int gi) {
    const OstPack *o = OstFor(kGames[gi]);
    if (!o) return false;
    char path[160];
    snprintf(path, sizeof path, "%s/%s", g_home, o->file);
    struct stat st;
    return stat(path, &st) == 0;
}
static int g_ostSel; // 0 the enhanced soundtrack, 1 the original arcade music (sd:/cps2/<rom set>.ost: the game reads it)
static void LoadOst(const Game &g) {
    char path[128];
    snprintf(path, sizeof path, HP("/%s.ost"), g.romset);
    int v;
    g_ostSel = 0;
    if (FILE *f = fopen(path, "r")) {
        if (fscanf(f, "%d", &v) == 1 && v == 1) g_ostSel = 1;
        fclose(f);
    }
}
static void SaveOst(const Game &g) {
    char path[128];
    snprintf(path, sizeof path, HP("/%s.ost"), g.romset);
    if (FILE *f = fopen(path, "w")) {
        fprintf(f, "%d\n", g_ostSel);
        fclose(f);
    }
}
static void DrawOst(int gi) {
    const CabTheme &th = T();
    const OstPack *o = OstFor(kGames[gi]);
    Dim(th.light ? 0x0f141cc0 : 0x000000c8);
    Panel(150, 160, 340, 170, th.panel, Mix(th.panel, th.shell, 128), th.act, 8);
    TextC(320, 174, 14, th.ink, "SOUNDTRACK");
    TextC(320, 194, 10, th.muted, Fit(kGames[gi].name, 10, 310).c_str());
    char b[48];
    for (int i = 0; i < 2; i++) {
        const bool on = g_ostSel == i;
        const float y = 214 + i * 40;
        Panel(176, y, 288, 32, on ? th.act : th.sub, on ? th.act : th.sub, on ? th.actText : th.subB, 6);
        if (i == 0) snprintf(b, sizeof b, "ENHANCED  (%s)", o ? o->label : "");
        else snprintf(b, sizeof b, "ORIGINAL ARCADE MUSIC");
        TextC(320, y + 10, 12, on ? th.actText : th.ink, b);
    }
    TextC(320, 304, 10, th.muted, H("{a}: PLAY   {b}: BACK"));
}

static void DrawMoves(int gi) {
    const CabTheme &th = T();
    const Game &g = kGames[gi];
    Dim(th.light ? 0x0f141cc0 : 0x000000c8);
    Panel(110, 84, 420, 300, th.panel, Mix(th.panel, th.shell, 128), th.act, 8);
    Pill(124, 96, g.cps == 8 ? "NEO GEO MVS HARDWARE" : g.cps == 1 ? "CPS-1 HARDWARE" : g.cps == 3 ? "KONAMI HARDWARE" : g.cps == 4 ? (!strcmp(g.id, "segasonic") ? "SEGA SYSTEM 32 HARDWARE" : "SEGA MULTI 32 HARDWARE") : g.cps == 5 ? "CPS-3 HARDWARE" : g.cps == 7 ? "GAME BOY ADVANCE EMULATOR" : g.cps == 6 ? "MSX2 HARDWARE" : "CPS-2 HARDWARE", th.act, th.actText, 10);
    char b[96];
    snprintf(b, sizeof b, "%s  (%s)", g.name, g.year ? std::to_string(g.year).c_str() : "----");
    Text(124, 116, 18, th.ink, Fit(b, 18, 392).c_str());
    Text(124, 140, 10, th.muted, g.cps == 8 ? "68000 @ 12MHz  *  Z80 + YM2610" : g.cps == 1 ? "68000  *  YM2151 + OKI MSM6295" : g.cps == 3 ? "053248 CPU  *  Z80 + YM2151 + K053260" : g.cps == 4 ? (!strcmp(g.id, "segasonic") ? "NEC V60  *  Z80 + 2 x YM3438 + RF5C68" : "NEC V70  *  Z80 + YM3438 + MultiPCM") : g.cps == 5 ? "SH-2 @ 25MHz  *  CPS-3 PCM sound" : g.cps == 7 ? "mGBA 0.10.5  *  ARM7TDMI @ 16.8MHz" : g.cps == 6 ? "Z80 @ 3.58MHz  *  V9938 + PSG" : "68000 @ 16MHz  *  Z80 + QSound");
    Wrap(124, 160, 392, 12, 16, th.rowT, g.desc, 12);
    TextC(320, 362, 10, th.muted, H("{b}: BACK"));
}

static int g_rot; // the open game's screen: 0 normal, 1 rotated right, 2 rotated left (sd:/cps2/<rom set>.rot)
static const char *kRotNames[3] = {"NORMAL", "ROTATE RIGHT", "ROTATE LEFT"};
static void LoadRot(const Game &g) {
    char path[128];
    snprintf(path, sizeof path, HP("/%s.rot"), g.romset);
    int v;
    g_rot = 0;
    if (FILE *f = fopen(path, "r")) {
        if (fscanf(f, "%d", &v) == 1 && v >= 0 && v <= 2) g_rot = v;
        fclose(f);
    }
}
static void SaveRot(const Game &g) {
    char path[128];
    snprintf(path, sizeof path, HP("/%s.rot"), g.romset);
    if (FILE *f = fopen(path, "w")) {
        fprintf(f, "%d\n", g_rot);
        fclose(f);
    }
}

// the USB devices the Wii sees (a pad on the Wii's USB port): listed when the settings open, and written to the log
static char g_usbInfo[120] = "USB: NOT SCANNED";
static usb_device_entry g_usbList[8] ATTRIBUTE_ALIGN(32);
static int g_usbCnt;
static void ScanUsb() {
    if (astropad::g_started) { snprintf(g_usbInfo, sizeof g_usbInfo, "USB: %s: %s", astropad::g_kind == 5 ? "PS1/PS2 ADAPTER" : astropad::g_kind ? "USB PAD" : "ASTRO CITY PAD", astropad::g_status); return; }
    static bool done;
    if (done) return; // once per run: scanning again (and closing USB) crashed the launcher
    done = true;
    g_usbInfo[0] = 0;
    u8 cnt = 0;
    if (USB_Initialize() < 0) {
        snprintf(g_usbInfo, sizeof g_usbInfo, "USB: NOT AVAILABLE");
        Log(g_usbInfo);
        return;
    }
    memset(g_usbList, 0, sizeof g_usbList);
    const s32 r = USB_GetDeviceList(g_usbList, 8, 0, &cnt);
    char b[160];
    snprintf(b, sizeof b, "USB scan: result %d, %d device(s)", (int)r, (int)cnt);
    Log(b);
    g_usbCnt = cnt;
    snprintf(g_usbInfo, sizeof b, "USB: %d DEVICE(S)", (int)cnt);
    for (int i = 0; i < cnt && i < 8; i++) {
        snprintf(b, sizeof b, "USB device %d: vid %04X pid %04X", i, g_usbList[i].vid, g_usbList[i].pid);
        Log(b);
        char t[24];
        snprintf(t, sizeof t, "  %04X:%04X", g_usbList[i].vid, g_usbList[i].pid);
        if (strlen(g_usbInfo) + strlen(t) < sizeof g_usbInfo) strcat(g_usbInfo, t);
    }
}
// player assignment: which controller is player 1..4 (sd:/cps2/players.cfg: "p1 = gc0", "p2 = cl1", "p3 = none"); the games read it
struct Slot { int kind, idx; }; // kind 0 none, 1 GameCube pad (port idx), 2 Classic Controller (Wii Remote slot idx), 3 Astro City pad
static Slot g_slot[4];
static void LoadAssign() {
    for (auto &x : g_slot) x = {0, 0};
    if (FILE *f = fopen(HP("/players.cfg"), "r")) {
        char line[64];
        while (fgets(line, sizeof line, f)) {
            int n = 0, idx = 0;
            char kind[8] = {};
            if (sscanf(line, "p%d = %2s%d", &n, kind, &idx) == 3 && n >= 1 && n <= 4) {
                if (!strcmp(kind, "gc")) g_slot[n - 1] = {1, idx};
                if (!strcmp(kind, "cl")) g_slot[n - 1] = {2, idx};
                if (!strcmp(kind, "as")) g_slot[n - 1] = {3, idx > 0 && idx < astropad::kPads ? idx : 0};
            }
        }
        fclose(f);
    }
}
static void SaveAssign() {
    bool any = false;
    for (auto &x : g_slot) any |= x.kind != 0;
    if (!any) { remove(HP("/players.cfg")); return; } // nothing assigned: the games use their default order
    if (FILE *f = fopen(HP("/players.cfg"), "w")) {
        for (int i = 0; i < 4; i++) {
            if (g_slot[i].kind == 1) fprintf(f, "p%d = gc%d\n", i + 1, g_slot[i].idx);
            else if (g_slot[i].kind == 2) fprintf(f, "p%d = cl%d\n", i + 1, g_slot[i].idx);
            else if (g_slot[i].kind == 3) fprintf(f, "p%d = as%d\n", i + 1, g_slot[i].idx);
            else fprintf(f, "p%d = none\n", i + 1);
        }
        fclose(f);
    }
}
static bool Assigned(int kind, int idx) {
    for (auto &x : g_slot) if (x.kind == kind && x.idx == idx) return true;
    return false;
}
// L+R (ZL+ZR on a Classic Controller) on a controller not yet assigned takes the next free player slot
static void AssignStep() {
    int next = -1;
    for (int i = 0; i < 4; i++) if (!g_slot[i].kind) { next = i; break; }
    if (next < 0) return;
    for (int a = 0; a < astropad::kPads; a++)
        if ((astropad::Bits(a) & (astropad::kB6 | astropad::kB3)) == (astropad::kB6 | astropad::kB3) && !Assigned(3, a)) { g_slot[next] = {3, a}; Sfx(5); return; }
    for (int c = 0; c < 4; c++) {
        if (PAD_ButtonsHeld(c) & PAD_TRIGGER_L && PAD_ButtonsHeld(c) & PAD_TRIGGER_R && !Assigned(1, c)) { g_slot[next] = {1, c}; Sfx(5); return; }
        u32 type;
        if (WPAD_Probe(c, &type) == WPAD_ERR_NONE && type == WPAD_EXP_CLASSIC) {
            const u32 w = WPAD_ButtonsHeld(c);
            if ((w & (WPAD_CLASSIC_BUTTON_FULL_L | WPAD_CLASSIC_BUTTON_ZL)) && (w & (WPAD_CLASSIC_BUTTON_FULL_R | WPAD_CLASSIC_BUTTON_ZR)) && !Assigned(2, c)) { g_slot[next] = {2, c}; Sfx(5); return; }
        }
    }
}
static void DrawAssign() {
    const CabTheme &th = T();
    Dim(th.light ? 0x0f141cd8 : 0x000000e0);
    Panel(90, 70, 460, 340, th.panel, Mix(th.panel, th.shell, 128), th.panelB, 10);
    Text(106, 82, 16, th.ink, "CONTROLLER ORDER");
    Text(106, 104, 10, th.muted, "PRESS L+R (ZL+ZR CLASSIC, BUTTONS C+F ASTRO PAD) ON EACH CONTROLLER, PLAYER 1 FIRST");
    int next = -1;
    for (int i = 0; i < 4; i++) if (!g_slot[i].kind) { next = i; break; }
    for (int i = 0; i < 4; i++) {
        const float y = 130 + i * 50;
        const bool on = i == next;
        Panel(106, y, 428, 42, on ? th.act : th.row, on ? Mix(th.act, 0x000000ff, 28) : th.sub, on ? th.act : th.subB, 8);
        char b[32];
        snprintf(b, sizeof b, "PLAYER %d", i + 1);
        Text(122, y + 13, 15, on ? th.actText : th.ink, b);
        const char *v;
        char t[40];
        if (g_slot[i].kind == 1) { snprintf(t, sizeof t, "GAMECUBE PAD %d", g_slot[i].idx + 1); v = t; }
        else if (g_slot[i].kind == 2) { snprintf(t, sizeof t, "CLASSIC CONTROLLER %d", g_slot[i].idx + 1); v = t; }
        else if (g_slot[i].kind == 3) { snprintf(t, sizeof t, astropad::g_pad[g_slot[i].idx].kind == 5 ? "PS1/PS2 PAD" : astropad::g_pad[g_slot[i].idx].kind ? "USB PAD %d" : "ASTRO CITY PAD %d", g_slot[i].idx + 1); v = t; }
        else v = on ? "PRESS L+R..." : "EMPTY";
        TextR(520, y + 14, 13, g_slot[i].kind ? (on ? th.actText : th.act) : (on ? th.actSub : th.muted), v);
    }
    Text(106, 342, 10, th.muted, "NOTHING ASSIGNED: THE GAMES USE THE DEFAULT ORDER (CLASSIC FIRST, THEN GAMECUBE).");
    Text(106, 386, 10, th.muted, H("{y}: CLEAR ALL    {x}: PAD TEST    {a} / {b}: SAVE AND BACK"));
}
// the Astro City pad (USB 0CA3:0027): see astropad.h
static char g_padMsg[80] = "NOT OPENED";
static void PadOpen() {}
static void PadPoll() {
    if (!astropad::g_found) snprintf(g_padMsg, sizeof g_padMsg, "PAD NOT FOUND (PLUG IT IN BEFORE STARTING)");
    else snprintf(g_padMsg, sizeof g_padMsg, "PAD OPEN: %d REPORTS", (int)astropad::g_reports);
}
static void DrawPadTest() {
    const CabTheme &th = T();
    Dim(th.light ? 0x0f141cd8 : 0x000000e0);
    Panel(90, 70, 460, 340, th.panel, Mix(th.panel, th.shell, 128), th.panelB, 10);
    Text(106, 82, 16, th.ink, "PAD TEST");
    Text(106, 104, 10, th.muted, "ASTRO CITY PAD (USB 0CA3:0027). PRESS BUTTONS TO SEE THEM.");
    Text(106, 130, 12, th.rowT, g_padMsg);
    char b[100], t[8];
    strcpy(b, "REPORT:");
    for (int i = 0; i < 8; i++) { snprintf(t, sizeof t, " %02X", astropad::g_raw[i]); strcat(b, t); }
    Text(106, 160, 16, th.ink, b);
    const unsigned v = astropad::Bits();
    snprintf(b, sizeof b, "%s%s%s%s  %s%s%s%s%s%s  %s%s", v & astropad::kUp ? "UP " : "", v & astropad::kDown ? "DOWN " : "", v & astropad::kLeft ? "LEFT " : "", v & astropad::kRight ? "RIGHT " : "",
             astropad::g_kind == 5 ? (v & astropad::kB4 ? "SQ " : "") : v & astropad::kB4 ? "A " : "", astropad::g_kind == 5 ? (v & astropad::kB5 ? "TRI " : "") : v & astropad::kB5 ? "B " : "", astropad::g_kind == 5 ? (v & astropad::kB6 ? "L1 " : "") : v & astropad::kB6 ? "C " : "",
             astropad::g_kind == 5 ? (v & astropad::kB1 ? "X " : "") : v & astropad::kB1 ? "D " : "", astropad::g_kind == 5 ? (v & astropad::kB2 ? "O " : "") : v & astropad::kB2 ? "E " : "", astropad::g_kind == 5 ? (v & astropad::kB3 ? "R1 " : "") : v & astropad::kB3 ? "F " : "",
             v & astropad::kStart ? "START " : "", v & astropad::kCoin ? (astropad::g_kind == 5 ? "SELECT" : "CREDIT") : "");
    Text(106, 200, 16, th.act, b);
    Text(106, 386, 10, th.muted, H("{b}: BACK"));
}
static int g_testSel;
static bool g_dipEdit;
static u8 g_dip[3];
static int g_dipRow;

static void DrawAlign() {
    const Col edge = 0xfde047ff, dim = 0x64748bff;
    Rect(0, 0, 640, 480, 0x000000ff);
    for (int i = 0; i < 640; i += 40) Rect(i, 0, i % 160 ? 2 : 3, 480, i % 160 ? 0x6b7280ff : 0xd1d5dbff); // (a grid of squares, the bigger ones brighter)
    for (int i = 0; i < 480; i += 40) Rect(0, i, 640, i % 160 ? 2 : 3, i % 160 ? 0x6b7280ff : 0xd1d5dbff);
    Rect(0, 0, 640, 4, edge); Rect(0, 476, 640, 4, edge);
    Rect(0, 0, 4, 480, edge); Rect(636, 0, 4, 480, edge);
    Rect(300, 239, 40, 2, dim); Rect(319, 220, 2, 40, dim);
    TextC(320, 150, 20, 0xffffffff, "SCREEN ALIGNMENT");
    TextC(320, 184, 12, 0x93c5fdff, "MOVE THE PICTURE UNTIL THE YELLOW BORDER SITS ON THE EDGE OF YOUR SCREEN");
    char b[48];
    snprintf(b, sizeof b, "ACROSS %+d     DOWN %+d", g_ax, g_ay);
    TextC(320, 280, 16, kAmber, b);
    TextC(320, 316, 11, 0x94a3b8ff, H("D-PAD: MOVE     {y}: RESET     {a} OR {b}: DONE"));
}

// ---- credits: the second page of the settings (R or + flips to it, B or R/L flips back)
static int g_testPage;   // 0 settings, 1 credits
static int g_credTop;    // first line shown
struct CreditLine { char kind; const char *txt; };   // 'h' heading, 't' text (wrapped to the panel), ' ' blank
static const CreditLine kCredits[] = {
    {'h', "ASTRO ARCADE"},
    {'t', "The Astro Arcade front end and its Wii builds: launcher, menus, settings and controllers."},
    {'t', "The CPS-1, CPS-2 and CPS+ ports to the Wii."},
    {'t', "The Simpsons and TMNT ports to the Wii."},
    {'t', "By Rob (Astro-Plane)."},
    {' ', ""},
    {'h', "ARCADE PATCHES (arcadepatches.com)"},
    {'t', "The fan patches behind the EX, MAX and Arranged games, and every other patched set from the site: Street Fighter Alpha EX, Alpha 2 EX and Alpha 3 MAX, Night Warriors 2 Arrange, Vampire Savior Arrange, Cyberbots EX and the rest."},
    {'t', "Alpha 3 MAX reconstruction kit: Steve Gordon."},
    {' ', ""},
    {'h', "THE ARCADE PORTS THIS IS BUILT ON"},
    {'t', "CPS recompiler and runtime (cps2recomp): Tommy McLeroy."},
    {'t', "Street Fighter III: 3rd Strike (3SX), from 3s-decomp: Crowded Street."},
    {' ', ""},
    {'h', "MGBA"},
    {'t', "Game Boy Advance emulation is mGBA 0.10.5 by endrift (Vicki Pfau) and contributors, run unchanged from the official Wii release (MPL 2.0)."},
    {'t', "mgba.io"},
    {' ', ""},
    {'h', "ARCADE ATAVISM"},
    {'t', "Final Fight Anniversary Edition (CPS-2) is the work of grego2d, Gnawtor and griefspammer of Arcade Atavism: QSound, three players, new palettes, no flicker and the settings screens are all theirs. You make its ROM yourself with their installer."},
    {'t', "patreon.com/arcade_atavism"},
    {' ', ""},
    {'h', "CHEVIMAN"},
    {'t', "The Simpsons, Teenage Mutant Ninja Turtles and Out Runners are cheviman's decompiled-to-C ports. Astro Arcade runs them on the Wii through big-endian builds of his code, so those games are his work."},
    {'t', "github.com/cheviman (simpsons-port, tmnt-port)"},
    {' ', ""},
    {'h', "THANKS TO"},
    {'t', "MAME: the CPS-2 cipher (Andreas Naive, Nicola Salmoria, Paul Leaman, Charles MacDonald) and its CPS-1 and CPS-2 hardware documentation."},
    {'t', "QSound: superctr and Valley Bell. YM2151: ymfm by Aaron Giles."},
    {'t', "CPS-2 timing: jotego (jtcps2) and Loic Petit's DL-1827 study."},
    {'t', "Cheat data: the RetroArch libretro-database (FBNeo)."},
    {'t', "Z80 core: superzazu (MIT)."},
    {'t', "Wii homebrew: devkitPro and libogc."},
    {' ', ""},
    {'h', "NOT AFFILIATED"},
    {'t', "Not affiliated with Capcom, Konami, Sega, Compile, Nintendo or any publisher. All games and characters belong to their owners. Bring your own ROMs."},
};
static const int kCreditCount = (int)(sizeof kCredits / sizeof kCredits[0]);
static const int kCreditRows = 16;
static const float kCreditW = 400;   // the text's width inside the panel
struct CreditRow { char kind; std::string txt; };
static std::vector<CreditRow> g_credRows;   // the lines wrapped once, on first use
static void BuildCredits() {
    g_credRows.clear();
    for (int i = 0; i < kCreditCount; i++) {
        const CreditLine &l = kCredits[i];
        if (l.kind != 't') { g_credRows.push_back({l.kind, l.txt}); continue; }
        std::string line, word;
        const std::string all = l.txt;
        for (size_t k = 0; k <= all.size(); k++) {
            if (k == all.size() || all[k] == ' ') {
                if (!word.empty()) {
                    const std::string tryLine = line.empty() ? word : line + " " + word;
                    if (!line.empty() && TextW(tryLine.c_str(), 10) > kCreditW) { g_credRows.push_back({'t', line}); line = word; }
                    else line = tryLine;
                    word.clear();
                }
            } else word += all[k];
        }
        if (!line.empty()) g_credRows.push_back({'t', line});
    }
}
static void DrawCredits() {
    const CabTheme &th = T();
    if (g_credRows.empty()) BuildCredits();
    const int n = (int)g_credRows.size();
    Dim(th.light ? 0x0f141cd0 : 0x000000d8);
    Panel(90, 70, 460, 340, th.panel, Mix(th.panel, th.shell, 128), th.panelB, 8);
    Text(106, 82, 16, th.ink, "CREDITS");
    TextR(534, 84, 10, th.muted, "PAGE 2 OF 2");
    if (g_credTop > n - kCreditRows) g_credTop = n - kCreditRows;
    if (g_credTop < 0) g_credTop = 0;
    for (int r = 0; r < kCreditRows && g_credTop + r < n; r++) {
        const CreditRow &l = g_credRows[g_credTop + r];
        const float y = 112 + r * 16.5f;
        if (l.kind == 'h') Text(106, y, 12, th.act, l.txt.c_str());
        else if (l.kind == 't') Text(118, y + 1, 10, th.ink, l.txt.c_str());
    }
    if (g_credTop > 0) TextR(534, 112, 12, th.muted, "^");
    if (g_credTop + kCreditRows < n) TextR(534, 366, 12, th.muted, "v");
    Text(106, 386, 10, th.muted, H("UP/DOWN: SCROLL    L / R / {b}: BACK TO SETTINGS"));
}

static int g_vidSel;
static void DrawTest(int gi) {
    if (g_testPage) { DrawCredits(); return; }
    const CabTheme &th = T();
    Dim(th.light ? 0x0f141cd0 : 0x000000d8);
    Panel(90, 70, 460, 340, th.panel, Mix(th.panel, th.shell, 128), th.panelB, 8);
    Text(106, 82, 16, th.ink, "SETTINGS");
    Text(106, 104, 10, th.muted, "SAVED TO sd:/cps2");
    static const char *items[9] = {"VIDEO", "GAME SETTINGS", "SCREEN (THIS GAME)", "ARCADE MENU (THIS GAME)", "CONTROLLER ORDER", "CABINET PALETTE", "UI SOUNDS", "MENU MUSIC", "SAVE & EXIT"};
    const char *vals[9] = {g_video == 0 ? "480i" : g_video == 1 ? "240p CRT" : "480p", "EDIT...", kRotNames[g_rot], "OPEN...", "SET UP...", th.name, g_sfx ? "ON" : "OFF", g_music ? "ON" : "OFF", ""};
    for (int i = 0; i < 9; i++) {
        const float y = 114 + i * 26;
        const bool on = i == g_testSel;
        Panel(106, y, 428, 23, on ? th.act : th.row, on ? Mix(th.act, 0x000000ff, 28) : th.sub, on ? th.act : th.subB, 5);
        char b[48];
        snprintf(b, sizeof b, "%d. %s", i + 1, items[i]);
        Text(118, y + 5, 13, on ? th.actText : th.ink, b);
        if (i < 8) {
            if (on && (i == 2 || i == 5 || i == 6 || i == 7)) Text(346, y + 7, 13, th.actSub, "<");
            TextC(450, y + 7, 13, on ? th.actText : th.act, vals[i]);
            if (on && (i == 2 || i == 5 || i == 6 || i == 7)) Text(536, y + 7, 13, th.actSub, ">");
        }
    }
    char b[96];
    snprintf(b, sizeof b, "OPTIONS FOR: %s", gi >= 0 ? kGames[gi].name : "NO GAME SELECTED");
    Text(106, 354, 10, th.muted, Fit(b, 10, 420).c_str());
    Text(106, 398, 9, th.muted, g_usbInfo);
    Text(106, 370, 10, th.muted, "R OR +: CREDITS (PAGE 2 OF 2)");
    Text(106, 386, 10, th.muted, H("UP/DOWN: ITEM    LEFT/RIGHT: CHANGE    {a}: SELECT    {b}: BACK"));
}
static void DrawVideo() {
    const CabTheme &th = T();
    Dim(th.light ? 0x0f141cd0 : 0x000000d8);
    Panel(90, 70, 460, 340, th.panel, Mix(th.panel, th.shell, 128), th.panelB, 8);
    Text(106, 82, 16, th.ink, "VIDEO");
    Text(106, 104, 10, th.muted, "SAVED TO sd:/cps2/cps2.cfg: ALL GAMES AND THIS FRONT END");
    static const char *items[5] = {"VIDEO OUTPUT", "PICTURE SCALING", "DEFLICKER (480i ONLY)", "SCREEN ALIGNMENT", "BACK"};
    static char alignTxt[24];
    snprintf(alignTxt, sizeof alignTxt, "X%+d  Y%+d", g_ax, g_ay);
    const char *vals[5] = {g_video == 0 ? "480i" : g_video == 1 ? "240p CRT" : "480p", g_sharp ? "SHARP PIXELS" : "SMOOTH", g_defl ? "ON" : "OFF", alignTxt, ""};
    for (int i = 0; i < 5; i++) {
        const float y = 116 + i * 29;
        const bool on = i == g_vidSel;
        Panel(106, y, 428, 26, on ? th.act : th.row, on ? Mix(th.act, 0x000000ff, 28) : th.sub, on ? th.act : th.subB, 5);
        char b[48];
        snprintf(b, sizeof b, "%d. %s", i + 1, items[i]);
        Text(118, y + 6, 13, on ? th.actText : th.ink, b);
        if (i < 4) {
            if (on && i < 3) Text(346, y + 9, 13, th.actSub, "<");
            TextC(450, y + 9, 13, on ? th.actText : th.act, vals[i]);
            if (on && i < 3) Text(536, y + 9, 13, th.actSub, ">");
        }
    }
    Text(106, 276, 10, th.muted, "240P CRT: NO FLICKER, SO DEFLICKER DOES NOTHING THERE. 480I: DEFLICKER SOFTENS THIN LINES.");
    Text(106, 292, 10, th.muted, "SCREEN ALIGNMENT: MOVE THE PICTURE UP, DOWN, LEFT OR RIGHT TO FIT YOUR CRT.");
    Text(106, 386, 10, th.muted, H("UP/DOWN: ITEM    LEFT/RIGHT: CHANGE    {a}: SELECT    {b}: BACK"));
}

// ---- the game's options (its DIP switches, by name) and presets
static int NCh(const Opt &o) { int n = 0; while (n < 16 && o.ch[n].label) n++; return n; }
static int OptVal(const Opt &o, const u8 *dip) { return (dip[o.bank] >> o.lo) & ((1 << (o.hi - o.lo + 1)) - 1); }
static void SetOpt(const Opt &o, u8 *dip, int v) {
    const int m = ((1 << (o.hi - o.lo + 1)) - 1) << o.lo;
    dip[o.bank] = (u8)((dip[o.bank] & ~m) | ((v << o.lo) & m));
}
static int OptIdx(const Opt &o, const u8 *dip) {
    const int v = OptVal(o, dip);
    for (int i = 0; i < NCh(o); i++)
        if (o.ch[i].value == v) return i;
    return -1;
}
static bool Has(const char *s, const char *t) {
    for (; *s; s++) {
        const char *a = s, *b = t;
        while (*a && *b && (*a | 32) == (*b | 32)) a++, b++;
        if (!*b) return true;
    }
    return false;
}
static int FindCh(const Opt &o, const char *a, const char *b = nullptr) {
    for (int i = 0; i < NCh(o); i++)
        if (Has(o.ch[i].label, a)) return i;
    if (b)
        for (int i = 0; i < NCh(o); i++)
            if (Has(o.ch[i].label, b)) return i;
    return -1;
}
static int MostLives(const Opt &o) {
    int best = 0;
    for (int i = 0; i < NCh(o); i++)
        if (atoi(o.ch[i].label) > atoi(o.ch[best].label)) best = i;
    return best;
}
static const char *kPresets[4] = {"STANDARD", "EASY", "MORE LIVES", "HARD"};
static void ApplyPreset(const Game &g, u8 *dip, int p) {
    memcpy(dip, g.dip, 3);
    for (int i = 0; i < g.nopts; i++) {
        const Opt &o = g.opts[i];
        int c = -1;
        if (p == 1 || p == 3) {
            if (Has(o.id, "difficulty")) c = p == 1 ? FindCh(o, "easiest", "easy") : FindCh(o, "hardest", "hard");
        }
        if (p == 1 || p == 2) {
            if (Has(o.id, "lives")) c = MostLives(o);
            if (Has(o.id, "continue")) c = FindCh(o, "yes");
        }
        if (c >= 0) SetOpt(o, dip, o.ch[c].value);
    }
}
static int g_preset;
// cheats (RetroArch's FBNeo cheat files): the ones switched on are written to sd:/cps2/<rom set>.cheats as "index address value" lines
static unsigned g_cheatOn;
static const CheatSet *CheatsOf(int gi) {
    for (int i = 0; i < kNumCheatSets; i++)
        if (!strcmp(kCheats[i].game, kGames[gi].id)) return &kCheats[i];
    return nullptr;
}
static void LoadCheats(int gi) {
    char path[128];
    snprintf(path, sizeof path, HP("/%s.cheats"), kGames[gi].romset);
    g_cheatOn = 0;
    if (FILE *f = fopen(path, "r")) {
        unsigned i, a, v;
        while (fscanf(f, "%u %u %u", &i, &a, &v) == 3)
            if (i < 16) g_cheatOn |= 1u << i;
        fclose(f);
    }
}
static void SaveCheats(int gi) {
    const CheatSet *cs = CheatsOf(gi);
    char path[128];
    snprintf(path, sizeof path, HP("/%s.cheats"), kGames[gi].romset);
    if (FILE *f = fopen(path, "w")) {
        if (cs)
            for (int i = 0; i < cs->n; i++)
                if (g_cheatOn & (1u << i)) fprintf(f, "%d %u %u\n", i, cs->c[i].addr, (unsigned)cs->c[i].value);
        fclose(f);
    }
}
static int g_dipTop;
static int DipRows(int gi) {
    const CheatSet *cs = CheatsOf(gi);
    return (kGames[gi].nopts ? kGames[gi].nopts + 1 : 0) + (cs ? cs->n : 0);
}

static void DrawDip(int gi) {
    const CabTheme &th = T();
    const Game &g = kGames[gi];
    Dim(th.light ? 0x0f141cd8 : 0x000000e0);
    Panel(90, 60, 460, 360, th.panel, Mix(th.panel, th.shell, 128), th.panelB, 10);
    Text(106, 72, 16, th.ink, "GAME SETTINGS");
    Text(106, 94, 11, th.muted, Fit(g.name, 11, 420).c_str());
    const CheatSet *cs = CheatsOf(gi);
    const int ndip = g.nopts ? g.nopts + 1 : 0, total = DipRows(gi);
    if (!total) {
        Wrap(106, 150, 420, 13, 18, th.rowT, "This game has no adjustable settings yet. It runs with its standard arcade settings.");
        TextC(320, 390, 10, th.muted, H("{b}: BACK"));
        return;
    }
    if (g_dipRow < g_dipTop) g_dipTop = g_dipRow;
    if (g_dipRow >= g_dipTop + 7) g_dipTop = g_dipRow - 6;
    for (int k = 0; k < 7 && g_dipTop + k < total; k++) {
        const int r = g_dipTop + k;
        const float y = 114 + k * 38;
        const bool on = r == g_dipRow;
        Panel(106, y, 428, 34, on ? th.act : th.row, on ? Mix(th.act, 0x000000ff, 28) : th.sub, on ? th.act : th.subB, 6);
        const bool cheat = r >= ndip;
        const char *name, *val;
        if (cheat) {
            const int ci = r - ndip;
            name = cs->c[ci].name;
            val = (g_cheatOn >> ci) & 1 ? "ON" : "OFF";
        } else if (r == 0) {
            name = "PRESET";
            val = kPresets[g_preset];
        } else {
            name = g.opts[r - 1].title;
            const int i = OptIdx(g.opts[r - 1], g_dip);
            val = i >= 0 ? g.opts[r - 1].ch[i].label : "CUSTOM";
        }
        Text(118, y + 10, 13, on ? th.actText : th.ink, Fit(name, 13, 250).c_str());
        if (on) {
            Text(396, y + 10, 13, th.actSub, "<");
            Text(516, y + 10, 13, th.actSub, ">");
        }
        const bool isOn = cheat && ((g_cheatOn >> (r - ndip)) & 1);
        Col vc = cheat ? (isOn ? (on ? th.actText : th.act) : (on ? th.actSub : th.muted)) : r == 0 ? (on ? th.actText : th.act) : (on ? th.actText : th.acc2);
        TextC(460, y + 10, 13, vc, Fit(val, 13, 100).c_str());
    }
    if (total > 7) {
        const float thH = 266.0f * 7 / total, ty = 114 + (266.0f - thH) * g_dipTop / (total - 7);
        Rect(538, ty, 4, thH, th.subB);
    }
    Text(106, 392, 10, th.muted, H("UP/DOWN: SETTING   LEFT/RIGHT: CHANGE   {b}: SAVE AND BACK"));
}

// the background: seven big soft orbs of the theme's colours drifting on their own paths (the mockup's fluid mesh swirl)
static void DrawSwirl() {
    const CabTheme &th = T();
    struct Orb { float cx, cy, rx, ry, sp, ph, rad, al; int ci; };
    static const Orb orbs[7] = {
        {0.22f, 0.25f, 0.22f, 0.18f, 0.0085f, 0.0f, 0.28f, 0.85f, 0}, {0.78f, 0.28f, 0.20f, 0.22f, -0.0072f, 1.3f, 0.30f, 0.82f, 1},
        {0.50f, 0.78f, 0.26f, 0.16f, 0.0078f, 2.6f, 0.30f, 0.85f, 2}, {0.18f, 0.74f, 0.18f, 0.20f, -0.0092f, 3.8f, 0.24f, 0.55f, 3},
        {0.82f, 0.72f, 0.20f, 0.20f, 0.0068f, 5.0f, 0.28f, 0.80f, 4}, {0.52f, 0.22f, 0.22f, 0.16f, -0.0080f, 1.9f, 0.26f, 0.78f, 1},
        {0.45f, 0.54f, 0.24f, 0.22f, 0.0095f, 4.2f, 0.25f, 0.82f, 5}};
    const Col pal[6] = {th.act, th.acc3, th.act, th.acc2, th.acc3, th.act};
    const float t = (float)g_frame;
    SetMode(1);
    BindTex(&g_orbTex);
    if (th.light) GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
    else GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_ONE, GX_LO_CLEAR); // added, like the mockup's "screen"
    GX_Begin(GX_QUADS, GX_VTXFMT0, 28);
    for (const Orb &o : orbs) {
        const float a = t * o.sp + o.ph;
        const float ox = (o.cx + cosf(a) * o.rx + sinf(a * 0.75f) * 0.07f) * 640.0f;
        const float oy = (o.cy + sinf(a * 1.2f) * o.ry + cosf(a * 0.65f) * 0.07f) * 480.0f;
        const float RX = 640.0f * o.rad * (1.15f + 0.18f * sinf(a * 1.5f)), RY = 640.0f * o.rad * (0.72f + 0.14f * cosf(a * 1.3f));
        const float cs = cosf(a * 0.8f), sn = sinf(a * 0.8f);
        const float gain = th.light ? 0.16f : 0.26f;
        const Col c = Alpha(pal[o.ci], (u32)(255.0f * o.al * gain));
        const float px[4] = {-RX, RX, RX, -RX}, py[4] = {-RY, -RY, RY, RY}, tu[4] = {0, 1, 1, 0}, tv[4] = {0, 0, 1, 1};
        for (int k = 0; k < 4; k++) V(ox + px[k] * cs - py[k] * sn, oy + px[k] * sn + py[k] * cs, c, tu[k], tv[k]);
    }
    GX_End();
    GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
}
static void DrawBackground() {
    const CabTheme &th = T();
    RectV(0, 0, 640, 480, th.bg0, th.bg1);
    DrawSwirl();
}

static void EndFrame() {
    GX_DrawDone();
    g_fb ^= 1;
    GX_CopyDisp(g_xfb[g_fb], GX_TRUE);
    GX_Flush();
    VIDEO_SetNextFramebuffer(g_xfb[g_fb]);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    g_frame++;
}

static void Loading(const char *name, bool again = true) {
    const CabTheme &th = T();
    DrawBackground();
    TextC(320, 200, 26, th.ink, "LOADING");
    TextC(320, 240, 16, th.act, Fit(name, 16, 560).c_str());
    EndFrame();
    // a second EndFrame without redrawing copies the cleared picture, so a loop that calls this again and again draws once per frame instead
    if (again) EndFrame();
}

// the disc drive's blue slot light, lit while the launcher is up: bit 5 of the console's GPIO output register (0xCD0000C0), the way WiiBrew's
// libwiilight does it. Delete this and its calls (SlotLed) to take it out.
static void SlotLed(bool on) {
    volatile u32 *gpio = (volatile u32 *)0xCD0000C0;
    if (on) *gpio |= 0x20; else *gpio &= ~0x20u;
}

static void Stage(u32 color) {
    static GXRModeObj *m;
    static void *x;
    if (!m) {
        VIDEO_Init();
        m = VIDEO_GetPreferredMode(nullptr);
        x = SYS_AllocateFramebuffer(m);
        VIDEO_Configure(m);
        VIDEO_SetNextFramebuffer(x);
        VIDEO_SetBlack(FALSE);
    }
    VIDEO_ClearFrameBuffer(m, x, color);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    VIDEO_WaitVSync();
}
// is IOS 58 installed on this console? (reloading an IOS that is not there leaves the system unusable)
static bool Ios58Present() {
    u32 n = 0;
    if (ES_GetNumTitles(&n) < 0 || n == 0 || n > 2048) return false;
    u64 *t = (u64 *)memalign(32, ((n * 8) + 31) & ~31u);
    if (!t) return false;
    bool found = false;
    if (ES_GetTitles(t, n) >= 0)
        for (u32 i = 0; i < n; i++)
            if (t[i] == 0x000000010000003AULL) found = true;
    free(t);
    return found;
}
// how the menu ran, for the log: written when it is left, not while it is up
static u32 g_mFrames, g_mWorst, g_mLate;
static u64 g_mSum;
static void MenuLog() {
    char b[200];
    snprintf(b, sizeof b, "menu: %u frames, %u us each, worst %u, %u late; pictures: %u read, longest %u ms, %u KB kept", g_mFrames, g_mFrames ? (u32)(g_mSum / g_mFrames) : 0, g_mWorst, g_mLate, g_picReads, g_picMsMax, g_picBytes >> 10);
    Log(b);
    g_mFrames = g_mWorst = g_mLate = 0;
    g_mSum = 0;
}
static void StartGame(int gi) {
    char path[128];
    ArtDown();
    MenuLog();
    WriteCfg();
    WriteFav(gi);
    snprintf(path, sizeof path, HP("/games/%s.dol"), kGames[gi].id);
    Loading(kGames[gi].name);
    Log(path);
    MusicStop();
    AudioDown();
    NetStop();
    SlotLed(false);
    astropad::Stop(); // (let the pad go before the game starts: a read left waiting would write into the game)
    g_hoXfb = VIDEO_GetCurrentFramebuffer();
    const char *err = BootDol(path, ArenaAlloc);
    AudioUp();
    if (IOS_GetVersion() == 58) astropad::Start(); // (the game did not start: the pad again)
    MusicStart();
    ArtUp();
    char b[160];
    snprintf(b, sizeof b, "COULD NOT START: %s", err);
    Log(b);
    Toast(b);
    VIDEO_SetBlack(FALSE);
}
int main() {
    const int iosWas = IOS_GetVersion(); // (IOS 58 has the USB 2.0 driver: if the channel started this on another IOS, it is reloaded, before the SD card is opened)
    int iosRet = 0;
    if (iosWas != 58 && Ios58Present()) iosRet = IOS_ReloadIOS(58);
    else if (iosWas != 58) iosRet = -999; // (IOS 58 is not installed: stay on the current IOS, USB pads may not work)
    Stage(COLOR_BLACK);
    fatInitDefault();
    InitHome();
    astropad::g_keepUsb = strcmp(g_dev, "usb:") == 0;
    g_hoLog = Log;
    g_hoUsbDown = astropad::UsbDown;
    Stage(COLOR_BLACK);
    mkdir(HP(""), 0777);
    { struct stat ls; if (stat(HP("/launcher.log"), &ls) == 0 && ls.st_size > 200 * 1024) { remove(HP("/launcher.old.log")); rename(HP("/launcher.log"), HP("/launcher.old.log")); } } // (a new one past 200 KB, the last one kept)
    Log("---- launcher start (build " __DATE__ " " __TIME__ ")");
    { char ib[96]; snprintf(ib, sizeof ib, "ios: started on %d, reload 58 -> %d, now %d", iosWas, iosRet, (int)IOS_GetVersion()); Log(ib); }
    CONF_Init();
    PAD_Init();
    WPAD_Init();
    Log("pads ok");
    // cps2/handoff.cfg: reload=0/1 (IOS reloaded before a game starts), deinit=0/1 (USB shut down once the game file is in memory)
    if (FILE *hf = fopen(HP("/handoff.cfg"), "r")) {
        char ln[64];
        while (fgets(ln, sizeof ln, hf)) {
            int v;
            if (sscanf(ln, "reload=%d", &v) == 1) g_hoReload = v;
            if (sscanf(ln, "deinit=%d", &v) == 1) g_hoDeinit = v;
        }
        fclose(hf);
    }
    GxInit();
    Log("gx ok");
    g_hoXfbBytes = (u32)g_rmode->fbWidth * g_rmode->xfbHeight * 2;
    Stage(COLOR_BLACK);
    mkdir(HP(""), 0777);
    mkdir(HP("/games"), 0777);
    mkdir(HP("/art"), 0777);
    ReadCfg();
    Loading("ASTRO ARCADE"); // (the splash: the same screen as when a game starts, shown while the rest is set up)
    const u64 up0 = gettime();
    // The network comes up here, on the splash, and not a second into browsing the list (where its start stalled the card and
    // USB reads for a moment): started now, waited for up to five seconds, the Wi-Fi glyph and the log taking it from NetPoll as before
    g_netTries = 1;
    g_netAt = g_frame;
    g_net = net_init_async(nullptr, nullptr) == 0 ? 1 : 3;
    if (g_net == 3) net_deinit();
    // (while it does: the menu music read into memory, and what is on the card)
    MusicPreload();
    const u64 up1 = gettime();
    ReadNames();
    for (int i = 0; i < kNumGames; i++) {
        g_inst[i] = Installed(i);
        g_installedCount += g_inst[i];
    }
    const u64 up2 = gettime();
    for (int w = 0; g_net == 1 && w < 150 && net_get_status() == -EBUSY; w++) Loading("ASTRO ARCADE", false);
    { char b[120]; snprintf(b, sizeof b, "start: music %u ms, %d games found in %u ms, network waited for %u ms", (u32)ticks_to_millisecs(up1 - up0), g_installedCount, (u32)ticks_to_millisecs(up2 - up1), (u32)ticks_to_millisecs(gettime() - up2)); Log(b); }
    if (IOS_GetVersion() == 58) astropad::Start(); // (the USB pad code needs IOS 58's USB 2.0 driver: on other IOSes, a Wii Mini, it is left alone)
    { char b[96]; snprintf(b, sizeof b, "astro pad: %s", astropad::g_status); Log(b); }
    { char b[200]; snprintf(b, sizeof b, "pad endpoints: %s -> using %02X/%d reports %d", astropad::g_epInfo, astropad::g_ep, astropad::g_epSize, (int)astropad::g_reports); Log(b); }
    ApplyAlign();
    ApplyDeflicker();
    Log("cfg ok");
    Rebuild(g_last);
    Log("list ok");
    SlotLed(true);
    atexit([] { NetStop(); SlotLed(false); }); // (leaving for the Homebrew Channel: the network is shut down first)
    AudioUp();
    MusicStart();
    ArtUp();
    int overlay = 0; // 0 none, 1 moves, 2 test
    bool quit = false;
    while (!quit) {
        const u64 f0 = gettime();
        { static bool once; if (astropad::g_found && !once) { once = true; char eb[160]; snprintf(eb, sizeof eb, "pad endpoints: %s -> using %02X/%d", astropad::g_epInfo, astropad::g_ep, astropad::g_epSize); Log(eb); } }
        { static int le; if (astropad::g_found && astropad::g_err != le) { le = astropad::g_err; char eb[96]; snprintf(eb, sizeof eb, "pad read error: %d (ok reads %d)", le, (int)astropad::g_okReads); Log(eb); } }
        {   // (calibration) every change of the pad's report goes in the log as "raw: ..."
            static unsigned char last[16]; static int n;
            if (astropad::g_found && memcmp(last, astropad::g_raw, 16) && n < 600) {
                memcpy(last, astropad::g_raw, 16); n++;
                char rb[96]; snprintf(rb, sizeof rb, "raw:"); for (int i = 0; i < 12; i++) { char t[8]; snprintf(t, sizeof t, " %02X", last[i]); strcat(rb, t); }
                Log(rb);
            }
        }
        if (astropad::Poll()) { char pb[96]; snprintf(pb, sizeof pb, "astro pad: %s", astropad::g_status); Log(pb); }
        const unsigned now = ReadPads();
        const unsigned p = Pressed(now);
        if (now & kQuit) break;
        const int gi = g_list.empty() ? -1 : g_list[g_sel];
        if (overlay == 0 && (p & kTest)) Sfx(7);
        else if (overlay == 0 && gi >= 0 && (p & kY) && g_device != 2) Sfx(9);
        else if (overlay == 0 && gi >= 0 && (p & (kA | kStartB))) Sfx(g_inst[gi] ? 8 : 4);
        else if (overlay == 2 && !g_dipEdit && ((p & (kB | kTest)) || ((p & kA) && g_testSel == 8))) Sfx(6);
        else if (p & (kUp | kDown | kLeft | kRight)) Sfx(0);
        else if (p & (kL | kR)) Sfx(3);
        else if (p & kA) Sfx(1);
        else if (p & kB) Sfx(2);
        if (overlay == 0 && gi >= 0 && g_inst[gi] && (p & (kA | kStartB)) && !HasOst(gi)) usleep(700000);
        if (overlay == 0) {
            if ((p & kDown) && !g_list.empty()) {
                g_sel = (g_sel + 1) % (int)g_list.size();
            }
            if ((p & kUp) && !g_list.empty()) {
                g_sel = (g_sel + (int)g_list.size() - 1) % (int)g_list.size();
            }
            if (g_sel < g_top) g_top = g_sel;
            if (g_sel > g_top + kRows - 1) g_top = g_sel - (kRows - 1);
            if (p & kR) {
                g_tab = (g_tab + 1) % kTabs;
                Rebuild();
            }
            if (p & kL) {
                g_tab = (g_tab + kTabs - 1) % kTabs;
                Rebuild();
            }
            if ((p & kRight) && !g_list.empty()) g_sel = std::min(g_sel + kRows, (int)g_list.size() - 1);
            if ((p & kLeft) && !g_list.empty()) g_sel = std::max(g_sel - kRows, 0);
            if (gi >= 0 && (p & kY) && g_device != 2) {
                g_fav[gi] = !g_fav[gi];
                SaveFavSoon();
                if (g_tab == 8) Rebuild();
            }
            if (gi >= 0 && (p & kX)) overlay = 1;
            if (p & kTest) {
                overlay = 2;
                ScanUsb();
                g_testSel = 0;
                g_testPage = 0;
                if (gi >= 0) LoadRot(kGames[gi]);
                g_dipEdit = false;
            }
            if (gi >= 0 && (p & (kA | kStartB))) {
                if (!g_inst[gi]) {
                    char b[160];
                    snprintf(b, sizeof b, "NOT INSTALLED: build it with  GAME=%s wii/build.sh", kGames[gi].id);
                    Toast(b);
                } else if (HasOst(gi)) {
                    LoadOst(kGames[gi]);
                    overlay = 7;
                } else {
                    StartGame(gi);
                }
            }
        } else if (overlay == 5) {
            if (p & kLeft) g_ax = std::max(g_ax - 1, -64);
            if (p & kRight) g_ax = std::min(g_ax + 1, 64);
            if (p & kUp) g_ay = std::max(g_ay - 1, -32);
            if (p & kDown) g_ay = std::min(g_ay + 1, 32);
            if (p & kY) { g_ax = 0; g_ay = 0; }
            ApplyAlign();
            if (p & (kA | kB | kTest)) {
                WriteCfg();
                overlay = 6;
            }
        } else if (overlay == 4) {
            PadOpen();
            PadPoll();
            if (p & kB) overlay = 3;
        } else if (overlay == 3) {
            AssignStep();
            if (p & kX) overlay = 4;
            if (p & kY) for (auto &x : g_slot) x = {0, 0};
            if (p & (kB | kA)) {
                SaveAssign();
                overlay = 2;
            }
        } else if (overlay == 1) {
            if (p & (kB | kX | kA)) overlay = 0;
        } else if (overlay == 2 && !g_dipEdit && g_testPage) {
            if (p & kDown) g_credTop++;
            if (p & kUp) g_credTop--;
            if (p & (kB | kA | kTest | kL | kR)) g_testPage = 0;
        } else if (overlay == 2 && !g_dipEdit) {
            if (p & kR) { g_testPage = 1; g_credTop = 0; }
            if (p & kDown) g_testSel = (g_testSel + 1) % 9;
            if (p & kUp) g_testSel = (g_testSel + 8) % 9;
            const int d = ((p & kRight) ? 1 : 0) - ((p & kLeft) ? 1 : 0);
            if (d) {
                if (g_testSel == 2) g_rot = (g_rot + 3 + d) % 3;
                if (g_testSel == 5) { g_theme = (g_theme + kNumThemes + d) % kNumThemes; SaveFavSoon(); }
                if (g_testSel == 6) { g_sfx = !g_sfx; SaveFavSoon(); }
                if (g_testSel == 7) { g_music = !g_music; g_mplay = g_music; SaveFavSoon(); }
            }
            if (p & kA) {
                if (g_testSel == 0) {
                    overlay = 6;
                    g_vidSel = 0;
                } else if (g_testSel == 1 && gi >= 0) {
                    LoadDip(kGames[gi], g_dip);
                    LoadCheats(gi);
                    g_dipTop = 0;
                    g_dipEdit = true;
                    g_dipRow = 0;
                    g_preset = 0;
                } else if (g_testSel == 2) {
                    g_rot = (g_rot + 1) % 3;
                } else if (g_testSel == 3 && gi >= 0) {
                    if (!g_inst[gi]) {
                        Toast("NOT INSTALLED");
                    } else {
                        // start the game with its board's test switch on: its own settings (NVRAM) menu
                        char path[128];
                        ArtDown();
                        MenuLog();
                        SaveRot(kGames[gi]);
                        WriteCfg();
                        WriteFav(gi);
                        if (FILE *tf = fopen(HP("/testmenu.flag"), "w")) { fputs("1\n", tf); fclose(tf); }
                        snprintf(path, sizeof path, HP("/games/%s.dol"), kGames[gi].id);
                        Loading(kGames[gi].name);
                        MusicStop();
                        AudioDown();
                        NetStop();
                        SlotLed(false);
                    astropad::Stop(); // (let the pad go before the game starts: a read left waiting would write into the game)
                        g_hoXfb = VIDEO_GetCurrentFramebuffer();
                        const char *err = BootDol(path, ArenaAlloc);
                        AudioUp();
                        if (IOS_GetVersion() == 58) astropad::Start(); // (the game did not start: the pad again)
                        MusicStart();
                        char b[160];
                        snprintf(b, sizeof b, "COULD NOT START: %s", err);
                        Log(b);
                        Toast(b);
                        remove(HP("/testmenu.flag"));
                        ArtUp();
                        VIDEO_SetBlack(FALSE);
                    }
                } else if (g_testSel == 4) {
                    overlay = 3;
                    LoadAssign();
                } else if (g_testSel == 5) {
                    g_theme = (g_theme + 1) % kNumThemes;
                    SaveFavSoon();
                } else if (g_testSel == 6) {
                    g_sfx = !g_sfx;
                    SaveFavSoon();
                } else if (g_testSel == 7) {
                    g_music = !g_music;
                    g_mplay = g_music;
                    SaveFavSoon();
                } else if (g_testSel == 8) {
                    if (gi >= 0) SaveRot(kGames[gi]);
                    WriteCfg();
                    overlay = 0;
                }
            }
            if (p & (kB | kTest)) {
                if (gi >= 0) SaveRot(kGames[gi]);
                WriteCfg();
                overlay = 0;
            }
        } else if (overlay == 7) {
            if (p & (kLeft | kRight | kUp | kDown)) g_ostSel = !g_ostSel;
            if (p & kB) overlay = 0;
            if ((p & (kA | kStartB)) && gi >= 0) {
                SaveOst(kGames[gi]);
                overlay = 0;
                usleep(400000);
                StartGame(gi);
            }
        } else if (overlay == 6) {
            if (p & kDown) g_vidSel = (g_vidSel + 1) % 5;
            if (p & kUp) g_vidSel = (g_vidSel + 4) % 5;
            const int d = ((p & kRight) ? 1 : 0) - ((p & kLeft) ? 1 : 0);
            if (d) {
                if (g_vidSel == 0) g_video = (g_video + 3 + d) % 3;
                if (g_vidSel == 1) g_sharp = !g_sharp;
                if (g_vidSel == 2) { g_defl = !g_defl; ApplyDeflicker(); }
            }
            if (p & kA) {
                if (g_vidSel == 0) g_video = (g_video + 1) % 3;
                else if (g_vidSel == 1) g_sharp = !g_sharp;
                else if (g_vidSel == 2) { g_defl = !g_defl; ApplyDeflicker(); }
                else if (g_vidSel == 3) overlay = 5;
                else { WriteCfg(); overlay = 2; }
            }
            if (p & (kB | kTest)) {
                WriteCfg();
                overlay = 2;
            }
        } else if (overlay == 2 && g_dipEdit && gi >= 0) {
            const Game &g = kGames[gi];
            const int rows = DipRows(gi), ndip = g.nopts ? g.nopts + 1 : 0;
            if (rows) {
                if (p & kUp) g_dipRow = (g_dipRow + rows - 1) % rows;
                if (p & kDown) g_dipRow = (g_dipRow + 1) % rows;
                const int d = ((p & (kRight | kA)) ? 1 : 0) - ((p & kLeft) ? 1 : 0);
                if (d && g_dipRow >= ndip) {
                    g_cheatOn ^= 1u << (g_dipRow - ndip);
                } else if (d && g_dipRow == 0) {
                    g_preset = (g_preset + 4 + d) % 4;
                    ApplyPreset(g, g_dip, g_preset);
                } else if (d) {
                    const Opt &o = g.opts[g_dipRow - 1];
                    const int n = NCh(o), i = OptIdx(o, g_dip);
                    SetOpt(o, g_dip, o.ch[i < 0 ? 0 : (i + n + d) % n].value);
                }
            }
            if (p & kB) {
                if (g.nopts) SaveDip(g, g_dip);
                SaveCheats(gi);
                g_dipEdit = false;
            }
        }

        ArtStep(overlay == 0 ? gi : g_artFor, g_list, g_sel);
        if (g_frame < 3) Log("frame start");

        DrawBackground();
        DrawHeader();
        DrawTabs();
        DrawList();
        if (gi >= 0) {
            DrawScreenBox(gi);
            DrawCard(gi);
        } else {
            const CabTheme &th = T();
            Panel(300, 66, 325, 182, th.panelT, th.panelT, th.panelB, 10);
            Panel(300, 254, 325, 148, th.panelT, th.panelT, th.panelB, 8);
            TextC(462, 150, 13, th.muted, "NO GAME SELECTED");
        }
        DrawFooter();
        if (overlay == 1 && gi >= 0) DrawMoves(gi);
        if (overlay == 7 && gi >= 0) DrawOst(gi);
        if (overlay == 3 || overlay == 4) {
            if (gi >= 0) DrawTest(gi);
            DrawAssign();
            if (overlay == 4) DrawPadTest();
        }
        if (overlay == 2) { // (also with no game chosen, on a tab with none: the menu is open either way)
            DrawTest(gi);
            if (g_dipEdit && gi >= 0) DrawDip(gi);
        }
        if (overlay == 6 && gi >= 0) {
            DrawTest(gi);
            DrawVideo();
        }
        if (overlay == 5) DrawAlign();
        if (g_toastT > 0) {
            g_toastT--;
            Panel(60, 372, 520, 26, 0x7f1d1dff, 0x450a0aff, 0xf87171ff, 5);
            TextC(320, 378, 12, 0xffffffff, Fit(g_toast, 12, 500).c_str());
        }
        if (g_frame < 3) Log("drawn");
        const u32 took = (u32)ticks_to_microsecs(gettime() - f0);
        EndFrame();
        if (g_frame > 60 && took < 400000) { // (not the wait when a game is chosen)
            g_mFrames++;
            g_mSum += took;
            g_mWorst = std::max(g_mWorst, took);
            g_mLate += took > 16000;
        }
        if (g_frame < 3) Log("presented");
    }
    ArtDown();
    MenuLog();
    return 0;
}
