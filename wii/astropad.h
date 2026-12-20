// The Astro City Mini pad (USB 0CA3:0027): a HID pad whose 8-byte reports arrive on interrupt endpoint 0x81.
// Report: [0] 01, [1] 7F, [2] 7F, [3] left/right axis (00 left, FF right), [4] up/down axis (00 up, FF down),
// [5] D (40), E (20), A (80), B (10) and a hat nibble that rests at 0F, [6] F (02), C (01), start (20), select (10).
// kB1..kB6 are D E F (the bottom row), A B C (the top row), in the order they were pressed in the pad test.
// Start() opens it and reads it on a thread; Bits() is the latest state.
#pragma once
#include <gccore.h>
#include <malloc.h>
#include <ogc/lwp.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/usb.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace astropad {
enum { kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kB1 = 16, kB2 = 32, kB3 = 64, kB4 = 128, kB5 = 256, kB6 = 512, kStart = 1024, kCoin = 2048, kHome = 4096 };
// Two pads at most (the first two that are found). Everything with the old g_ names is the first pad's, as before; the
// second is g_pad[1] (Found(1), Bits(1)).
struct Pad {
    s32 fd = -1;
    int pid = 0;
    int epOut = 0x01;
    volatile int err = 0; // the last read that failed
    volatile int okReads = 0;
    int ep = 0x81, epSize = 64; // the interrupt IN endpoint (read from the device's descriptors)
    char epInfo[96] = {};
    int kind = 0; // 0 = Astro City Mini, 1 = 8BitDo Pro 2 (D-input switch position, USB 2DC8:3010), 2.. the others
    bool found = false;
    volatile bool run = false;
    volatile unsigned bits = 0;
    volatile int reports = 0;
    unsigned char raw[16] = {};
    lwp_t thr = 0;
    s32 deviceId = -1;
};
enum { kPads = 2 };
static Pad g_pad[kPads];
static s32 &g_fd = g_pad[0].fd;
static int &g_pid = g_pad[0].pid;
static int &g_epOut = g_pad[0].epOut;
static volatile int &g_err = g_pad[0].err;
static volatile int &g_okReads = g_pad[0].okReads;
static int &g_ep = g_pad[0].ep;
static int &g_epSize = g_pad[0].epSize;
static char (&g_epInfo)[96] = g_pad[0].epInfo;
static int &g_kind = g_pad[0].kind;
static bool &g_found = g_pad[0].found;
static volatile unsigned &g_bits = g_pad[0].bits;
static volatile int &g_reports = g_pad[0].reports;
static unsigned char (&g_raw)[16] = g_pad[0].raw;
static bool g_started;
static usb_device_entry g_list[8] ATTRIBUTE_ALIGN(32);

// 8BitDo Pro 2, D-input (from its HID descriptor): report ID 03, then [1] hat (low nibble, 0 up .. 7 up-left, 8+ none),
// [2] [3] left stick X Y, [4] [5] right stick, [6] [7] triggers, [8] [9] 16 buttons (bit n = button n+1), [10] battery.
// Buttons (SDL's table for this pad): idx1 south, idx0 east, idx4 west, idx3 north, idx6 L1, idx7 R1, idx8 L2, idx9 R2, idx10 select, idx11 start.
static unsigned DecodePro2(const unsigned char *r) {
    unsigned b = 0;
    const unsigned h = r[1] & 0x0F;
    if (h == 7 || h == 0 || h == 1) b |= kUp;
    if (h >= 1 && h <= 3) b |= kRight;
    if (h >= 3 && h <= 5) b |= kDown;
    if (h >= 5 && h <= 7) b |= kLeft;
    if (r[2] < 0x40) b |= kLeft;
    if (r[2] > 0xC0) b |= kRight;
    if (r[3] < 0x40) b |= kUp;
    if (r[3] > 0xC0) b |= kDown;
    const unsigned bt = r[8] | (r[9] << 8);
    if (bt & (1u << 1)) b |= kB1;                 // south: bottom row, 1st
    if (bt & (1u << 0)) b |= kB2;                 // east: bottom row, 2nd
    if (bt & ((1u << 7) | (1u << 9))) b |= kB3;   // R1, R2: bottom row, 3rd
    if (bt & (1u << 4)) b |= kB4;                 // west: top row, 1st
    if (bt & (1u << 3)) b |= kB5;                 // north: top row, 2nd
    if (bt & ((1u << 6) | (1u << 8))) b |= kB6;   // L1, L2: top row, 3rd
    if (bt & (1u << 11)) b |= kStart;
    if (bt & (1u << 10)) b |= kCoin;
    if (bt & (1u << 12)) b |= kHome;              // the Home (guide) button
    return b;
}
// Xbox 360 style pad (USB 045E:028E: the 8BitDo M30 2.4G receiver in X mode): 20-byte reports, [0] 00, [1] 14, [2] d-pad (1 2 4 8),
// start 10, back 20, [3] LB 01, RB 02, guide 04, A 10, B 20, X 40, Y 80, [4] [5] triggers, [6][7] left stick X, [8][9] left stick Y (signed 16, up is positive).
static unsigned DecodeXin(const unsigned char *r) {
    unsigned b = 0;
    if (r[2] & 1) b |= kUp;
    if (r[2] & 2) b |= kDown;
    if (r[2] & 4) b |= kLeft;
    if (r[2] & 8) b |= kRight;
    const int lx = (s16)(r[6] | (r[7] << 8)), ly = (s16)(r[8] | (r[9] << 8));
    if (lx < -16000) b |= kLeft;
    if (lx > 16000) b |= kRight;
    if (ly > 16000) b |= kUp;
    if (ly < -16000) b |= kDown;
    if (r[3] & 0x10) b |= kB1;            // A: bottom row, 1st
    if (r[3] & 0x20) b |= kB2;            // B: bottom row, 2nd
    if ((r[3] & 0x02) || r[5] > 0x80) b |= kB3; // RB, RT: bottom row, 3rd
    if (r[3] & 0x40) b |= kB4;            // X: top row, 1st
    if (r[3] & 0x80) b |= kB5;            // Y: top row, 2nd
    if ((r[3] & 0x01) || r[4] > 0x80) b |= kB6; // LB, LT: top row, 3rd
    if (r[2] & 0x10) b |= kStart;
    if (r[2] & 0x20) b |= kCoin;
    if (r[3] & 0x04) b |= kHome;
    return b;
}
// Nintendo Switch Pro Controller protocol (USB 057E:2009: a Pro Controller, or the 8BitDo M30 in its Switch mode): after the handshake
// the pad sends 64-byte reports, [0] 30, [3] Y 01 X 02 B 04 A 08 SR 10 SL 20 R 40 ZR 80, [4] minus 01 plus 02 home 10, [5] down 01 up 02 right 04 left 08 L 40 ZL 80,
// [6..8] left stick (two 12-bit values, 2048 in the middle).
static unsigned DecodeSwitch(const unsigned char *r) {
    unsigned b = 0;
    if (r[5] & 0x02) b |= kUp;
    if (r[5] & 0x01) b |= kDown;
    if (r[5] & 0x08) b |= kLeft;
    if (r[5] & 0x04) b |= kRight;
    const int lx = r[6] | ((r[7] & 0x0F) << 8), ly = (r[7] >> 4) | (r[8] << 4);
    if (lx < 2048 - 700) b |= kLeft;
    if (lx > 2048 + 700) b |= kRight;
    if (ly > 2048 + 700) b |= kUp;
    if (ly < 2048 - 700) b |= kDown;
    if (r[3] & 0x04) b |= kB1;                       // B (south): bottom row, 1st
    if (r[3] & 0x08) b |= kB2;                       // A (east): bottom row, 2nd
    if ((r[3] & 0x40) || (r[3] & 0x80)) b |= kB3;    // R, ZR: bottom row, 3rd
    if (r[3] & 0x02) b |= kB4;                       // X (north): top row, 1st
    if (r[3] & 0x01) b |= kB5;                       // Y (west): top row, 2nd
    if ((r[5] & 0x40) || (r[5] & 0x80)) b |= kB6;    // L, ZL: top row, 3rd
    if (r[4] & 0x02) b |= kStart;                    // plus
    if (r[4] & 0x01) b |= kCoin;                     // minus
    if (r[4] & 0x10) b |= kHome;
    return b;
}
// HORI Pokken pad (USB 0F0D:0092), 8-byte reports, no report ID: [0][1] 13 buttons (bit 0 Y, 1 B, 2 A, 3 X, 4 L, 5 R, 6 ZL, 7 ZR, 8 minus, 9 plus, 12 home),
// [2] hat (low nibble, 0 up .. 7 up-left, 8 and up none), [3]..[6] sticks (it has none, in practice).
static unsigned DecodePokken(const unsigned char *r) {
    unsigned b = 0;
    const unsigned h = r[2] & 0x0F;
    if (h == 7 || h == 0 || h == 1) b |= kUp;
    if (h >= 1 && h <= 3) b |= kRight;
    if (h >= 3 && h <= 5) b |= kDown;
    if (h >= 5 && h <= 7) b |= kLeft;
    const unsigned bt = r[0] | (r[1] << 8);
    if (bt & (1u << 1)) b |= kB1;                          // B: bottom row, 1st
    if (bt & (1u << 2)) b |= kB2;                          // A: bottom row, 2nd
    if (bt & (1u << 5)) b |= kB3;                          // R: bottom row, 3rd (ZR is not used)
    if (bt & (1u << 3)) b |= kB4;                          // X: top row, 1st
    if (bt & (1u << 0)) b |= kB5;                          // Y: top row, 2nd
    if (bt & (1u << 4)) b |= kB6;                          // L: top row, 3rd
    if (bt & (1u << 9)) b |= kStart;                       // plus
    if (bt & (1u << 8)) b |= kCoin;                        // minus
    if (bt & ((1u << 6) | (1u << 12))) b |= kHome;        // ZL (and the Home button) = Home
    return b;
}
// PlayStation 1/2 to USB adapter, "Twin USB Joystick" (USB 0810:0001): 8-byte reports, [0] is the port (1 or 2), [1]..[4] axes (Z Rz X Y, 80 in the middle),
// [5] low nibble hat (0 up .. 7 up-left, 8 and up none), [5] high nibble and [6] 12 buttons (button n is bit n-1), [7] vendor.
// Only port 1 is read. First guess at the buttons (calibrate with the log): 1 triangle, 2 circle, 3 cross, 4 square, 5 L2, 6 R2, 7 L1, 8 R1, 9 select, 10 start.
static unsigned DecodePsx(const unsigned char *r) {
    unsigned b = 0;
    const unsigned h = r[5] & 0x0F;
    if (h == 7 || h == 0 || h == 1) b |= kUp;
    if (h >= 1 && h <= 3) b |= kRight;
    if (h >= 3 && h <= 5) b |= kDown;
    if (h >= 5 && h <= 7) b |= kLeft;
    if (r[3] < 0x40) b |= kLeft;
    if (r[3] > 0xC0) b |= kRight;
    if (r[4] < 0x40) b |= kUp;
    if (r[4] > 0xC0) b |= kDown;
    const unsigned bt = (r[5] >> 4) | (r[6] << 4);
    if (bt & (1u << 2)) b |= kB1;                      // cross: bottom row, 1st
    if (bt & (1u << 1)) b |= kB2;                      // circle: bottom row, 2nd
    if (bt & (1u << 7)) b |= kB3;                      // R1: bottom row, 3rd
    if (bt & (1u << 3)) b |= kB4;                      // square: top row, 1st
    if (bt & (1u << 0)) b |= kB5;                      // triangle: top row, 2nd
    if (bt & (1u << 6)) b |= kB6;                      // L1: top row, 3rd
    if (bt & (1u << 9)) b |= kStart;
    if (bt & (1u << 8)) b |= kCoin;
    return b;
}
// HORI pad in Switch mode (USB 0F0D:0202): 8-byte reports, no report ID: [0][1] 14 buttons (Y B A X L R ZL ZR minus plus L3 R3 home capture, bit 0..13),
// [2] hat (low nibble, 8 and up = none), [3] [4] left stick X Y (80 in the middle), [5] [6] right stick.
static unsigned DecodeHori(const unsigned char *r) {
    unsigned b = 0;
    const unsigned h = r[2] & 0x0F;
    if (h == 7 || h == 0 || h == 1) b |= kUp;
    if (h >= 1 && h <= 3) b |= kRight;
    if (h >= 3 && h <= 5) b |= kDown;
    if (h >= 5 && h <= 7) b |= kLeft;
    if (r[3] < 0x40) b |= kLeft;
    if (r[3] > 0xC0) b |= kRight;
    if (r[4] < 0x40) b |= kUp;
    if (r[4] > 0xC0) b |= kDown;
    const unsigned bt = r[0] | (r[1] << 8);
    if (bt & (1u << 1)) b |= kB1;                          // B: bottom row, 1st
    if (bt & (1u << 2)) b |= kB2;                          // A: bottom row, 2nd
    if (bt & ((1u << 5) | (1u << 7))) b |= kB3;            // R, ZR: bottom row, 3rd
    if (bt & (1u << 3)) b |= kB4;                          // X: top row, 1st
    if (bt & (1u << 0)) b |= kB5;                          // Y: top row, 2nd
    if (bt & ((1u << 4) | (1u << 6))) b |= kB6;            // L, ZL: top row, 3rd
    if (bt & (1u << 9)) b |= kStart;                       // plus
    if (bt & (1u << 8)) b |= kCoin;                        // minus
    if (bt & (1u << 12)) b |= kHome;
    return b;
}
// Xbox One / Series pad (USB 045E:0B12, 02EA, 02FF), wired: it sends nothing until it gets the "power on" packet 05 20 00 01 00. Input packets:
// [0] 20, [3] length, [4] menu 04 view 08 A 10 B 20 X 40 Y 80, [5] up 01 down 02 left 04 right 08 LB 10 RB 20, [6][7] LT, [8][9] RT, [10][11] left stick X, [12][13] left stick Y (signed 16).
static unsigned DecodeXone(const unsigned char *r) {
    unsigned b = 0;
    if (r[5] & 1) b |= kUp;
    if (r[5] & 2) b |= kDown;
    if (r[5] & 4) b |= kLeft;
    if (r[5] & 8) b |= kRight;
    const int lx = (s16)(r[10] | (r[11] << 8)), ly = (s16)(r[12] | (r[13] << 8));
    if (lx < -16000) b |= kLeft;
    if (lx > 16000) b |= kRight;
    if (ly > 16000) b |= kUp;
    if (ly < -16000) b |= kDown;
    if (r[4] & 0x10) b |= kB1;                       // A: bottom row, 1st
    if (r[4] & 0x20) b |= kB2;                       // B: bottom row, 2nd
    if ((r[5] & 0x20) || (r[8] | r[9])) b |= kB3;    // RB, RT: bottom row, 3rd
    if (r[4] & 0x40) b |= kB4;                       // X: top row, 1st
    if (r[4] & 0x80) b |= kB5;                       // Y: top row, 2nd
    if ((r[5] & 0x10) || (r[6] | r[7])) b |= kB6;    // LB, LT: top row, 3rd
    if (r[4] & 0x04) b |= kStart;                    // menu
    if (r[4] & 0x08) b |= kCoin;                     // view
    return b;
}
static unsigned Decode(int kind, const unsigned char *r) {
    if (kind == 7) return DecodeXone(r);
    if (kind == 6) return DecodeHori(r);
    if (kind == 5) return DecodePsx(r);
    if (kind == 4) return DecodePokken(r);
    if (kind == 3) return DecodeSwitch(r);
    if (kind == 2) return DecodeXin(r);
    if (kind == 1) return DecodePro2(r);
    unsigned b = 0;
    if (r[3] < 0x40) b |= kLeft;
    if (r[3] > 0xC0) b |= kRight;
    if (r[4] < 0x40) b |= kUp;
    if (r[4] > 0xC0) b |= kDown;
    if (r[5] & 0x40) b |= kB1;
    if (r[5] & 0x20) b |= kB2;
    if (r[6] & 0x02) b |= kB3;
    if (r[5] & 0x80) b |= kB4;
    if (r[5] & 0x10) b |= kB5;
    if (r[6] & 0x01) b |= kB6;
    if (r[6] & 0x20) b |= kStart;
    if (r[6] & 0x10) b |= kCoin;
    return b;
}
static void *Thread(void *arg) {
    Pad &p = *static_cast<Pad *>(arg);
    unsigned char *buf = (unsigned char *)memalign(32, 64);
    if (p.kind == 3) { // the Pro Controller will not send anything until it is talked to
        static const unsigned char hs[5][2] = {{0x80, 0x01}, {0x80, 0x02}, {0x80, 0x03}, {0x80, 0x02}, {0x80, 0x04}};
        for (int i = 0; i < 5 && p.run; i++) {
            memset(buf, 0, 64);
            buf[0] = hs[i][0]; buf[1] = hs[i][1];
            USB_WriteIntrMsg(p.fd, (u8)p.epOut, 64, buf);
            usleep(150000); // (the answers are read, and logged, by the loop below)
        }
        // output report 01: rumble off, sub-command 03 (input report mode) = 30 (the full, standard report)
        memset(buf, 0, 64);
        buf[0] = 0x01; buf[2] = 0x00; buf[3] = 0x01; buf[4] = 0x40; buf[5] = 0x40; buf[6] = 0x00; buf[7] = 0x01; buf[8] = 0x40; buf[9] = 0x40;
        buf[10] = 0x03; buf[11] = 0x30;
        USB_WriteIntrMsg(p.fd, (u8)p.epOut, 64, buf);
    }
    if (p.kind == 7) { // (the Xbox One pad stays silent until it is told to start)
        memset(buf, 0, 64);
        for (int i = 0; i < 4; i++) {
            buf[0] = 0x05; buf[1] = 0x20; buf[2] = (u8)i; buf[3] = 0x01; buf[4] = 0x00;
            USB_WriteIntrMsg(p.fd, (u8)p.epOut, 5, buf);
            usleep(100000);
        }
    }
    const int kind = p.kind;
    while (p.run && p.fd >= 0) {
        memset(buf, 0, 64);
        const s32 r = USB_ReadIntrMsg(p.fd, (u8)p.ep, (u16)p.epSize, buf);
        if (r < 0) p.err = r; else p.okReads = p.okReads + 1;
        if (r > 0 && kind >= 1) memcpy(p.raw, buf, 16); // (so the log shows what the pad says, whatever it is)
        if (r >= 7 && (kind == 0 || (kind == 1 && buf[0] == 3 && r >= 10) || (kind == 2 && r >= 14 && buf[0] == 0 && buf[1] == 0x14) || (kind == 3 && r >= 12 && buf[0] == 0x30) || (kind == 4 && r >= 8) || (kind == 5 && r >= 7 && buf[0] == 1) || (kind == 6 && r >= 8) || (kind == 7 && r >= 14 && buf[0] == 0x20))) {
            memcpy(p.raw, buf, 16);
            p.bits = Decode(kind, buf);
            p.reports = p.reports + 1;
        } else {
            usleep(20000);
        }
    }
    free(buf);
    return nullptr;
}
static char g_status[64] = "not started";
static char g_status2[64] = "not started"; // (the second pad's)
static bool g_usbUp;
static unsigned g_lastTry, g_startMs;
// Opens the first of the listed devices that is a pad and is not one already open, into slot `slot`; false if there is none.
static bool OpenInto(int slot, int cnt, char *status, size_t statusSize) {
    Pad &p = g_pad[slot];
    for (int i = 0; i < cnt && i < 8; i++) {
        bool taken = false;
        for (int o = 0; o < kPads; o++) if (o != slot && g_pad[o].found && g_pad[o].deviceId == g_list[i].device_id) taken = true;
        if (taken) continue;
        const bool astro = g_list[i].vid == 0x0CA3 && g_list[i].pid == 0x0027;
        const bool pro2 = g_list[i].vid == 0x2DC8; // the Pro 2 (3010), and any other 8BitDo (the M30 2.4G receiver) as a test
        const bool xin = (g_list[i].vid == 0x045E && g_list[i].pid == 0x028E) || (g_list[i].vid == 0x0F0D && g_list[i].pid == 0x01E0); // (+ the HORI pad in PC mode) // (an Xbox 360 pad, or the M30 receiver in X mode)
        const bool sw = g_list[i].vid == 0x057E && g_list[i].pid == 0x2009; // (a Switch Pro Controller, or the M30 in Switch mode)
        const bool pk = g_list[i].vid == 0x0F0D && g_list[i].pid == 0x0092; // (the HORI Pokken pad)
        const bool psx = g_list[i].vid == 0x0810 && g_list[i].pid == 0x0001; // (the PlayStation adapter)
        const bool hori = (g_list[i].vid == 0x0F0D && g_list[i].pid == 0x0202) || (g_list[i].vid == 0x20D6 && g_list[i].pid == 0xA710); // (the HORI pad in Switch mode, and the Mayflash Magic-NS: the same 8-byte report)
        const bool xone = g_list[i].vid == 0x045E && (g_list[i].pid == 0x0B12 || g_list[i].pid == 0x02EA || g_list[i].pid == 0x02FF); // (Xbox Series / One S / One)
        if (!astro && !pro2 && !xin && !sw && !pk && !psx && !hori && !xone) continue;
        p.kind = xone ? 7 : hori ? 6 : psx ? 5 : pk ? 4 : sw ? 3 : xin ? 2 : pro2 ? 1 : 0;
        p.pid = g_list[i].pid;
        const s32 ro = USB_OpenDevice(g_list[i].device_id, g_list[i].vid, g_list[i].pid, &p.fd);
        if (ro < 0) { p.fd = -1; snprintf(status, statusSize, "open failed (%d)", (int)ro); return false; }
        p.deviceId = g_list[i].device_id;
        p.ep = 0x81; p.epSize = 64; p.epOut = 0x01;
        if (p.kind == 7) { p.ep = 0x82; p.epSize = 64; p.epOut = 0x02; } // (the Series pad's endpoints, if its descriptors cannot be read)
        snprintf(p.epInfo, sizeof p.epInfo, "no descriptors");
        {
            usb_devdesc dd;
            bool picked = false, pickedOut = false;
            if (USB_GetDescriptors(p.fd, &dd) >= 0) {
                p.epInfo[0] = 0;
                for (int c = 0; c < dd.bNumConfigurations && dd.configurations; c++)
                    for (int n = 0; n < dd.configurations[c].bNumInterfaces; n++) {
                        const usb_interfacedesc &id = dd.configurations[c].interfaces[n];
                        for (int e = 0; e < id.bNumEndpoints; e++) {
                            const usb_endpointdesc &ed = id.endpoints[e];
                            char t[32]; snprintf(t, sizeof t, "if%d ep%02X a%d s%d; ", (int)id.bInterfaceNumber, ed.bEndpointAddress, ed.bmAttributes, ed.wMaxPacketSize);
                            if (strlen(p.epInfo) + strlen(t) < sizeof p.epInfo) strcat(p.epInfo, t);
                            if (p.kind >= 1 && !pickedOut && !(ed.bEndpointAddress & 0x80) && (ed.bmAttributes & 3) == 3) { pickedOut = true; p.epOut = ed.bEndpointAddress; }
                            if (p.kind >= 1 && !picked && (ed.bEndpointAddress & 0x80) && (ed.bmAttributes & 3) == 3) { picked = true; p.ep = ed.bEndpointAddress; p.epSize = ed.wMaxPacketSize; }
                        }
                    }
                USB_FreeDescriptors(&dd);
            }
        }
        p.bits = 0;
        p.run = true;
        p.found = LWP_CreateThread(&p.thr, Thread, &p, nullptr, 16384, 64) == 0;
        snprintf(status, statusSize, p.found ? (p.kind ? "ready 8BitDo %04X" : "ready") : "thread failed", p.pid);
        return p.found;
    }
    return false;
}
// One look for the pads among the USB devices (it takes IOS a moment after USB_Initialize to see what is plugged in, so
// this is tried again, by Poll(), until the first pad shows up, and for a few seconds more for a second).
static bool TryOnce() {
    u8 cnt = 0;
    memset(g_list, 0, sizeof g_list);
    const s32 rl = USB_GetDeviceList(g_list, 8, 0, &cnt);
    if (rl < 0) { snprintf(g_status, sizeof g_status, "device list failed (%d)", (int)rl); return false; }
    bool any = false;
    if (!g_pad[0].found) any = OpenInto(0, cnt, g_status, sizeof g_status);
    if (g_pad[0].found && !g_pad[1].found) {
        if (OpenInto(1, cnt, g_status2, sizeof g_status2)) any = true;
        else snprintf(g_status2, sizeof g_status2, "none");
    }
    if (!g_pad[0].found) {
        if (cnt > 0) snprintf(g_status, sizeof g_status, "not found (%d: %04X:%04X)", (int)cnt, g_list[0].vid, g_list[0].pid);
        else snprintf(g_status, sizeof g_status, "not found (0 devices)");
    }
    return any;
}
static bool Start() {
    if (g_started) return g_pad[0].found;
    g_started = true;
    const s32 ri = USB_Initialize();
    if (ri < 0) { snprintf(g_status, sizeof g_status, "usb init failed (%d)", (int)ri); return false; }
    g_usbUp = true;
    g_startMs = (unsigned)ticks_to_millisecs(gettime());
    TryOnce();
    return g_pad[0].found;
}
// call every frame: until the first pad is found, looks again every two seconds (so it can also be plugged in later); a
// second one is looked for the same way during the first twenty seconds
static bool Poll() { // true when what g_status says has changed (so it can be logged)
    if (!g_started || !g_usbUp) return false;
    const unsigned now = (unsigned)ticks_to_millisecs(gettime());
    const bool wantFirst = !g_pad[0].found && g_pad[0].fd < 0;
    const bool wantSecond = g_pad[0].found && !g_pad[1].found && g_pad[1].fd < 0 && now - g_startMs < 20000;
    if (!wantFirst && !wantSecond) return false;
    if (now - g_lastTry < 2000) return false;
    g_lastTry = now;
    char before[128];
    memcpy(before, g_status, 64);
    memcpy(before + 64, g_status2, 64);
    TryOnce();
    return memcmp(before, g_status, 64) != 0 || memcmp(before + 64, g_status2, 64) != 0;
}
// before another program is started: let the pads go
static bool g_keepUsb = false; // set when the data lives on a USB stick: USB_Deinitialize() would drop the stick too
static void Stop() {
    for (int i = 0; i < kPads; i++) {
        g_pad[i].run = false;
        g_pad[i].bits = 0;
        g_pad[i].found = false; // (Poll() opens it again if the program that was to start does not)
    }
    for (int i = 0; i < kPads; i++) {
        if (g_pad[i].fd >= 0) {
            s32 fd = g_pad[i].fd;
            g_pad[i].fd = -1;
            g_pad[i].deviceId = -1;
            USB_CloseDevice(&fd);
            usleep(50000);
        }
    }
    // the USB manager handle too: left open, the next program to start sees no devices at all
    if (g_usbUp && !g_keepUsb) {
        USB_Deinitialize();
        g_usbUp = false;
        g_started = false;
        usleep(50000);
    }
}
static void UsbDown() { if (g_usbUp) { USB_Deinitialize(); g_usbUp = false; g_started = false; } }
static bool Found(int i = 0) { return i >= 0 && i < kPads && g_pad[i].found; }
static unsigned Bits(int i = 0) { return Found(i) ? g_pad[i].bits : 0; }
} // namespace astropad
