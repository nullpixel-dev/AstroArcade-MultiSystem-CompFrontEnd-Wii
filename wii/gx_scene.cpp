// SPDX-License-Identifier: GPL-3.0-only
// The Wii's GX drawing a video/gxscene.h scene: the quads as 4-bit tile atlases through palette (TLUT) slots, drawn into
// the top left 384x224 of the EFB, then copied to a texture the main loop scales to the screen.
//   depth (6 bits of scale, so every value is a whole number of steps): a scroll quad writes 2 * its priority; an object's
//   colour pass passes where 2 * level - 1 is above it (level > priority); its claim writes 63 whatever is there.
//   the depth test comes after the texture (late Z) so a transparent pen (alpha 0) writes neither colour nor depth.
#include <gccore.h>
#include <malloc.h>
#include <ogc/cache.h>
#include <string.h>

#include "video/gxscene.h"

using namespace cps2recomp::gx;

namespace {
enum { kSlots = 16, kMaxLoads = 2048, kDepthScale = 64 };
GXTexObj g_atlas[3][kSlots];
GXTlutObj g_tlut[kSlots];
uint16_t *g_pal; // kMaxLoads palette lines of 16 entries, a fresh one for every TLUT load of a frame (loads are read later by the GPU)
int g_loads;
int g_resident[kSlots]; // the palette line in each slot, -1: none
int g_nextSlot;
bool g_ready;

inline uint16_t To555(uint32_t c, bool transparent) {
    if (transparent) {
        return 0;
    }
    return static_cast<uint16_t>(0x8000 | (((c >> 3) & 0x1F) << 10) | (((c >> 11) & 0x1F) << 5) | ((c >> 19) & 0x1F));
}

void Vertex(float x, float y, float z, float u, float v) {
    GX_Position3f32(x, y, z);
    GX_TexCoord2f32(u, v);
}

// z: depth steps 0-63 (larger is farther in GX's eye space, which is what the depth value follows)
void Rect(const Quad &q, int z) {
    const float zz = -static_cast<float>(z);
    const float k = 1.0f / kAtlas;
    int ox, oy;
    TileCache::Origin(static_cast<UnitClass>(q.cls), q.slot, ox, oy);
    const float u0 = (ox + q.u0) * k, u1 = (ox + q.u1) * k, v0 = (oy + q.v0) * k, v1 = (oy + q.v1) * k;
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
    Vertex(q.x0, q.y0, zz, u0, v0);
    Vertex(q.x1, q.y0, zz, u1, v0);
    Vertex(q.x1, q.y1, zz, u1, v1);
    Vertex(q.x0, q.y1, zz, u0, v1);
    GX_End();
}
} // namespace

void GxSceneInit(const TileCache &cache) {
    g_pal = static_cast<uint16_t *>(memalign(32, kMaxLoads * 32));
    memset(g_pal, 0, kMaxLoads * 32);
    for (int c = 0; c < 3; c++) {
        for (int s = 0; s < kSlots; s++) {
            GX_InitTexObjCI(&g_atlas[c][s], const_cast<uint8_t *>(cache.Atlas(static_cast<UnitClass>(c))), kAtlas, kAtlas, GX_TF_CI4, GX_CLAMP, GX_CLAMP, GX_FALSE, GX_TLUT0 + s);
            GX_InitTexObjFilterMode(&g_atlas[c][s], GX_NEAR, GX_NEAR);
        }
    }
    for (int c = 0; c < 3; c++) {
        // (the whole atlas is the GPU's to read from the first frame: make memory current)
        DCFlushRange(const_cast<uint8_t *>(cache.Atlas(static_cast<UnitClass>(c))), kAtlas * kAtlas / 2);
    }
    g_ready = true;
}

// Draws `scene` into the EFB's top left kW x kH and copies it to `texbuf` (RGB565, 384x224, 32-byte aligned).
// `fbW`, `efbH`: the screen's size, to put the state for the main loop's scaled quad back.
void GxSceneRender(const Scene &scene, TileCache &cache, const uint32_t *palette, void *texbuf, int fbW, int efbH, int yOff) {
    if (!g_ready) {
        return;
    }
    // the atlas bytes the CPU has written since: out of the data cache
    for (int c = 0; c < 3; c++) {
        const uint8_t *atlas = cache.Atlas(static_cast<UnitClass>(c));
        const int size = TileCache::Size(static_cast<UnitClass>(c));
        for (int slot : cache.fresh[c]) {
            int ox, oy;
            TileCache::Origin(static_cast<UnitClass>(c), slot, ox, oy);
            for (int by = oy; by < oy + size; by += 8) {
                // (a row of 8x8 blocks: 32 bytes each, size / 8 of them)
                const uint8_t *p = atlas + ((by >> 3) * (kAtlas / 8) + (ox >> 3)) * 32;
                DCFlushRange(const_cast<uint8_t *>(p), (size / 8) * 32);
            }
        }
    }
    GX_InvalidateTexAll();

    // state for the scene
    Mtx44 proj;
    guOrtho(proj, 0, kH, 0, kW, 0, kDepthScale);
    GX_LoadProjectionMtx(proj, GX_ORTHOGRAPHIC);
    GX_SetViewport(0, yOff, kW, kH, 0, 1);
    GX_SetScissor(0, yOff, kW, kH);
    GX_SetZCompLoc(GX_FALSE);
    GX_SetAlphaCompare(GX_GREATER, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);

    // the backdrop: a quad of its colour, depth 0
    {
        const GXColor back = {static_cast<u8>(scene.backdrop & 0xFF), static_cast<u8>((scene.backdrop >> 8) & 0xFF), static_cast<u8>((scene.backdrop >> 16) & 0xFF), 255};
        GX_SetNumChans(1);
        GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_REG, GX_LIGHTNULL, GX_DF_NONE, GX_AF_NONE);
        GX_SetChanMatColor(GX_COLOR0A0, back);
        GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
        GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
        GX_SetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
        GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
        GX_SetColorUpdate(GX_TRUE);
        GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        Vertex(0, 0, 0, 0, 0);
        Vertex(kW, 0, 0, 0, 0);
        Vertex(kW, kH, 0, 0, 0);
        Vertex(0, kH, 0, 0, 0);
        GX_End();
        GX_SetNumChans(0);
        GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
        GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);
        GX_SetAlphaCompare(GX_GREATER, 0, GX_AOP_AND, GX_ALWAYS, 0);
    }

    for (int s = 0; s < kSlots; s++) {
        g_resident[s] = -1;
    }
    g_nextSlot = 0;
    g_loads = 0;
    int lastCls = -1, lastSlot = -1, mode = -1; // mode: 0 scroll, 1 colour pass, 2 claim
    for (const Quad &q : scene.quads) {
        // the palette line in a slot
        const int key = q.kind == kHigh ? 0x10000 + q.mask : q.line; // (a high pass's palette is its mask's pens opaque, the rest clear)
        int slot = -1;
        for (int s = 0; s < kSlots; s++) {
            if (g_resident[s] == key) {
                slot = s;
                break;
            }
        }
        if (slot < 0) {
            if (g_loads >= kMaxLoads) {
                continue;
            }
            slot = g_nextSlot;
            g_nextSlot = (g_nextSlot + 1) % kSlots;
            uint16_t *entries = g_pal + g_loads++ * 16;
            for (int i = 0; i < 16; i++) {
                if (q.kind == kHigh) {
                    entries[i] = ((q.mask >> i) & 1) && i != 15 ? 0xFFFF : 0;
                } else {
                    entries[i] = To555(palette[q.line * 16 + i], i == 15);
                }
            }
            DCFlushRange(entries, 32);
            GX_InitTlutObj(&g_tlut[slot], entries, GX_TL_RGB5A3, 16);
            GX_LoadTlut(&g_tlut[slot], GX_TLUT0 + slot);
            g_resident[slot] = key;
            lastSlot = -1; // (the texture object points at the slot: load it again)
        }
        if (lastCls != q.cls || lastSlot != slot) {
            GX_LoadTexObj(&g_atlas[q.cls][slot], GX_TEXMAP0);
            lastCls = q.cls;
            lastSlot = slot;
        }
        if (q.kind == kScroll) {
            if (mode != 0) {
                GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
                GX_SetColorUpdate(GX_TRUE);
                mode = 0;
            }
            Rect(q, q.z * 2);
        } else if (q.kind == kHigh) {
            if (mode != 2) {
                GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
                GX_SetColorUpdate(GX_FALSE);
                mode = 2;
            }
            Rect(q, 2);
        } else {
            if (q.kind == kColour) {
                if (mode != 1) {
                    GX_SetZMode(GX_TRUE, GX_GREATER, GX_FALSE);
                    GX_SetColorUpdate(GX_TRUE);
                    mode = 1;
                }
                Rect(q, q.z * 2 - 1);
            }
            if (mode != 2) {
                GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
                GX_SetColorUpdate(GX_FALSE);
                mode = 2;
            }
            Rect(q, kDepthScale - 1);
        }
    }

    // to the texture
    GX_SetColorUpdate(GX_TRUE);
    GX_SetTexCopySrc(0, yOff, kW, kH);
    GX_SetTexCopyDst(kW, kH, GX_TF_RGB565, GX_FALSE);
    GX_CopyTex(texbuf, GX_TRUE); // (and clear what was drawn: a rotated picture does not cover the screen, and the scene would show beside it)
    GX_PixModeSync();

    // the state the main loop's scaled quad is drawn in
    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GX_SetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GX_SetViewport(0, 0, fbW, efbH, 0, 1);
    GX_SetScissor(0, 0, fbW, efbH);
    Mtx44 full;
    guOrtho(full, 0, efbH, 0, fbW, 0, 1);
    GX_LoadProjectionMtx(full, GX_ORTHOGRAPHIC);
    GX_InvalidateTexAll();
}
