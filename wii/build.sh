#!/bin/bash
# Build for a real Wii.
#   wii/build.sh                    the launcher: apps/cps2/boot.dol (the Homebrew Channel entry)
#   GAME=ffight wii/build.sh        a game: cps2/games/ffight.dol (the launcher starts it)
# Output goes to ~/cps2-wii/wii-sd and to the SD card "WII SD" when it is plugged in.
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}; export DEVKITPPC=${DEVKITPPC:-$DEVKITPRO/devkitPPC}
cd "$(dirname "$0")" || exit 1
STAGE="$HOME/cps2-wii/wii-sd"; SD="/Volumes/WII SD"
if [ -z "$GAME" ]; then
  make -C launcher -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc)" > /tmp/cps2build.log 2>&1 || { grep -m3 -B2 -A12 -E 'error|Error' /tmp/cps2build.log | cut -c1-260; echo "BUILD FAILED (log: /tmp/cps2build.log)"; exit 1; }
  tail -1 /tmp/cps2build.log
  OUT="$STAGE/apps/cps2"; mkdir -p "$OUT"
  cp build-launcher/boot.dol "$OUT/boot.dol"
  cp launcher/icon.png "$OUT/icon.png"
  cat > "$OUT/meta.xml" <<X
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<app version="1">
  <name>Astro Arcade</name>
  <coder>Rob</coder>
  <version>1.0</version>
  <release_date>$(date +%Y%m%d)</release_date>
  <short_description>Multi-system decomp frontend</short_description>
  <long_description>A multi-board arcade front end for the Wii. Each game is statically recompiled to run natively on the PowerPC, from your own ROM sets, in true 240p (or 480i/480p) with no frame skipping.

Per-game settings, presets and cheats, screen rotation, controller order for up to four players. Today: Capcom CPS-1 and CPS-2. More boards to come.

Games: /cps2/games/ID.dol
ROMs: /cps2/rom/SET
Log: /cps2/cps2.log</long_description>
</app>
X
  echo "built launcher: $OUT/boot.dol"
  mkdir -p "$STAGE/cps2"; [ -f launcher/theme.pcm ] && cp launcher/theme.pcm "$STAGE/cps2/theme.pcm"
  if [ -d "$SD" ]; then mkdir -p "$SD/apps/cps2" "$SD/cps2" && { [ ! -f launcher/theme.pcm ] || cp launcher/theme.pcm "$SD/cps2/theme.pcm"; } && cp "$OUT"/* "$SD/apps/cps2/" && echo "copied to WII SD (apps/cps2)"; else echo "WII SD not plugged in: copy $OUT to the card's apps folder"; fi
else
  make GAME="$GAME" -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc)" OPT="${OPT:--O2}" > /tmp/cps2build.log 2>&1 || { grep -m3 -B2 -A12 -E 'error|Error' /tmp/cps2build.log | cut -c1-260; echo "BUILD FAILED (log: /tmp/cps2build.log)"; exit 1; }
  tail -1 /tmp/cps2build.log
  python3 - "build-$GAME/boot.dol" <<'PY' || { echo "TOO BIG FOR THE WII: not copied. Build with  OPT=-Os GAME=$GAME bash wii/build.sh"; exit 1; }
import struct,sys
d=open(sys.argv[1],'rb').read()
adr=struct.unpack('>18I',d[72:144]); sz=struct.unpack('>18I',d[144:216])
bss,bsz=struct.unpack('>II',d[216:224])
end=max([a+n for a,n in zip(adr,sz) if n]+[bss+bsz]); lim=0x81800000
print("dol %d bytes, ends at %08x (limit %08x)"%(len(d),end,lim))
sys.exit(0 if end<=lim-0x20000 else 1)
PY
  mkdir -p "$STAGE/cps2/games"; cp build-"$GAME"/boot.dol "$STAGE/cps2/games/$GAME.dol"
  echo "built game: $STAGE/cps2/games/$GAME.dol"
  if [ -d "$SD" ]; then mkdir -p "$SD/cps2/games" && cp build-"$GAME"/boot.dol "$SD/cps2/games/$GAME.dol" && echo "copied to WII SD (cps2/games/$GAME.dol)"; else echo "WII SD not plugged in"; fi
fi
