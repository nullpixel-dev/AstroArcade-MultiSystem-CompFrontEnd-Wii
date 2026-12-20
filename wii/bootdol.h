// SPDX-License-Identifier: GPL-3.0-only
// Starts another DOL from the SD card (shared by the launcher and the games, which return to the launcher this way).
#pragma once
#include <ogc/usbstorage.h>
#include <fat.h>
#include <sys/stat.h>
#include <fat.h>
#include <gccore.h>
#include <malloc.h>
#include <ogc/audio.h>
#include <ogc/cache.h>
#include <wiiuse/wpad.h>
#include <cstdio>
#include <cstring>

struct Seg { u32 src, dst, len; };
struct Job { u32 n; Seg seg[18]; u32 bss, bssLen, entry; u32 xfb, xfbWords, bad; };

// Runs from MEM2 (copied there), so that the program it loads can take over all of MEM1. Leaf code, no calls, nothing
// that needs its own address: it is copied byte for byte.
extern "C" __attribute__((noinline, noreturn, optimize("no-tree-loop-distribute-patterns", "O1"))) void BootStub(Job *j) {
    for (u32 s = 0; s < j->n; s++) {
        volatile u32 *d = (volatile u32 *)j->seg[s].dst;
        const volatile u32 *p = (const volatile u32 *)j->seg[s].src;
        const u32 words = (j->seg[s].len + 3) / 4;
        for (u32 i = 0; i < words; i++) d[i] = p[i];
        for (u32 a = j->seg[s].dst & ~31u; a < j->seg[s].dst + j->seg[s].len; a += 32) asm volatile("dcbf 0,%0 ; sync ; icbi 0,%0" ::"r"(a));
    }
    volatile u32 *b = (volatile u32 *)j->bss;
    for (u32 i = 0; i < j->bssLen / 4; i++) b[i] = 0;
    for (u32 a = j->bss & ~31u; a < j->bss + j->bssLen; a += 32) asm volatile("dcbf 0,%0 ; sync ; icbi 0,%0" ::"r"(a));
    asm volatile("sync ; isync");
    // the whole instruction cache dropped (HID0 ICFI), then every copied word read back from memory and compared with the image
    asm volatile("mfspr 3,1008 ; ori 3,3,0x0800 ; mtspr 1008,3 ; isync" ::: "r3");
    u32 bad = 0;
    for (u32 s = 0; s < j->n; s++) {
        const volatile u32 *d = (const volatile u32 *)j->seg[s].dst;
        const volatile u32 *p = (const volatile u32 *)j->seg[s].src;
        const u32 words = j->seg[s].len / 4;
        for (u32 i = 0; i < words; i++)
            if (d[i] != p[i]) bad++;
    }
    j->bad = bad;
    if (bad && j->xfb) { // the copy is wrong: the screen goes red and it stops here (nothing wrong may be started)
        volatile u32 *x = (volatile u32 *)j->xfb;
        for (u32 i = 0; i < j->xfbWords; i++) x[i] = 0x4C544CFFu;
        for (u32 a = j->xfb & ~31u; a < j->xfb + j->xfbWords * 4; a += 32) asm volatile("dcbf 0,%0" ::"r"(a));
        asm volatile("sync");
        for (;;) {
        }
    }
    ((void (*)())j->entry)();
    for (;;) {
    }
}

// the launcher's options for the hand-over (from cps2/handoff.cfg) and a way to write its log and to let go of USB
static int g_hoReload = 0, g_hoDeinit = 1; // (deinit=1: USB let go once the next program is in memory, or that program cannot mount the stick)
static void (*g_hoLog)(const char *) = nullptr;
static void (*g_hoUsbDown)() = nullptr;
static void *g_hoXfb = nullptr;
static u32 g_hoXfbBytes = 0;
static void HoLog(const char *fmt, u32 a = 0, u32 b = 0, u32 c = 0, u32 d = 0) {
    if (!g_hoLog) return;
    char m[160];
    snprintf(m, sizeof m, fmt, a, b, c, d);
    g_hoLog(m);
}
// alloc: where the image goes. It must not be in the memory the new program loads into (MEM1 below 0x81800000 or so).
static const char *BootDol(const char *path, void *(*alloc)(u32 size)) {
    FILE *f = fopen(path, "rb");
    if (!f) return "program not found";
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0x100 || size > 40 * 1024 * 1024) {
        fclose(f);
        return "bad program file";
    }
    u8 *img = (u8 *)alloc((u32)size + 4096);
    if (!img) {
        fclose(f);
        return "no memory";
    }
    if (fread(img, 1, size, f) != (size_t)size) {
        fclose(f);
        return "read error";
    }
    fclose(f);
    const u32 *h = (const u32 *)img;
    Job *job = (Job *)(img + size + 1024);
    job->n = 0;
    for (int i = 0; i < 18; i++) {
        const u32 off = h[i], addr = h[18 + i], len = h[36 + i];
        if (!len || !addr) continue;
        job->seg[job->n++] = {(u32)(img + off), addr, len};
    }
    job->bss = h[54];
    job->bssLen = h[55];
    job->entry = h[56];
    {
        u32 sum = 0;
        for (u32 s2 = 0; s2 < job->n; s2++) { const u32 *q = (const u32 *)job->seg[s2].src; for (u32 i = 0; i < job->seg[s2].len / 4; i++) sum += q[i] * (i | 1); }
        HoLog("hand-over: ios %u, image %08x size %u, %u segments", (u32)IOS_GetVersion(), (u32)img, (u32)size, job->n);
        HoLog("hand-over: entry %08x, bss %08x len %u, image sum %08x", job->entry, job->bss, job->bssLen, sum);
        for (u32 s2 = 0; s2 < job->n; s2++) HoLog("hand-over: seg %u: %08x len %u (from %08x)", s2, job->seg[s2].dst, job->seg[s2].len, job->seg[s2].src);
        HoLog("hand-over: arena1 %08x-%08x, arena2 %08x-%08x", (u32)SYS_GetArena1Lo(), (u32)SYS_GetArena1Hi(), (u32)SYS_GetArena2Lo(), (u32)SYS_GetArena2Hi());
        HoLog("hand-over: options reload=%u deinit=%u", (u32)g_hoReload, (u32)g_hoDeinit);
    }
    job->xfb = (u32)g_hoXfb;
    job->xfbWords = g_hoXfbBytes / 4;
    job->bad = 0;
    // the stub, in MEM2 beside the image
    u8 *stub = (u8 *)((u32)(img + size + 2048 + 31) & ~31u);
    memcpy(stub, (const void *)BootStub, 1536);
    DCFlushRange(img, (u32)size + 4096);
    DCFlushRange(stub, 1536);
    ICInvalidateRange(stub, 1536);
    GX_Flush();
    GX_DrawDone();
    AUDIO_RegisterDMACallback(nullptr);
    AUDIO_StopDMA();
    VIDEO_WaitVSync();
    WPAD_Shutdown();
    fatUnmount("sd");
    { struct stat ust; if (stat("usb:/", &ust) == 0) { fatUnmount("usb"); __io_usbstorage.shutdown(); } }   // the stick (a Wii Mini has no SD): let go of it
    if (g_hoDeinit) { if (g_hoUsbDown) g_hoUsbDown(); else USB_Deinitialize(); }
    if (g_hoReload) { const int iosNow = IOS_GetVersion(); if (iosNow > 0) IOS_ReloadIOS(iosNow); }
    IRQ_Disable();
    ((void (*)(Job *))stub)(job);
    return "returned";
}

