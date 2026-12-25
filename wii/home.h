// where the data lives: sd:/cps2, or usb:/cps2 when the program was started with everything on a USB stick (no SD card, or none with a cps2 folder)
#pragma once
#include <sys/stat.h>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <fat.h>
#include <ogc/usbstorage.h>
static char g_home[16] = "sd:/cps2";
static char g_dev[8] = "sd:";
static void InitHome() {
    // the USB stick can take several seconds to spin up, and fatInitDefault() tries to mount it only once (a Wii Mini has no SD slot, so the stick is all there is):
    // poll for ~12 s and, while "usb:" is not there, ask for the mount again (250 ms steps)
    struct stat st;
    for (int tries = 0; tries < 48; tries++) {
        if (stat("sd:/cps2", &st) == 0) return;
        if (stat("usb:/cps2", &st) == 0) {
            strcpy(g_home, "usb:/cps2");
            strcpy(g_dev, "usb:");
            return;
        }
        if (tries >= 4 && (tries & 3) == 0 && stat("usb:/", &st) != 0) fatMountSimple("usb", &__io_usbstorage);   // (not mounted yet: try again about once a second)
        usleep(250000);
    }
    if (stat("sd:/", &st) != 0 && stat("usb:/", &st) == 0) { strcpy(g_home, "usb:/cps2"); strcpy(g_dev, "usb:"); }   // no SD card at all (a Wii Mini) but a stick: use it even without a cps2 folder, so that the log can be written there
}
// a path under the data folder (the last 8 results stay valid)
static const char *HP(const char *tail) {
    static char b[8][112];
    static int i;
    i = (i + 1) & 7;
    snprintf(b[i], sizeof b[i], "%s%s", g_home, tail);
    return b[i];
}
static const char *BootDolPath() {
    static char b[48];
    snprintf(b, sizeof b, "%s/apps/cps2/boot.dol", g_dev);
    return b;
}
