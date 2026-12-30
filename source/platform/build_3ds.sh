#!/bin/bash
# build_3ds.sh GAME ROM OUTDIR -> <Name>.3dsx and <Name>.cia        (GAME = a folder in games/)
# Needs devkitPro (3ds-dev), makerom and bannertool. The ROM is only read to generate C; it is not packed.
set -e
cd "$(dirname "$0")/.."; R=$PWD; G=games/$1; ROM=$2; mkdir -p "$3"; O=$(cd "$3" && pwd)
. $G/game.conf
export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM
export PATH=$DEVKITARM/bin:$DEVKITPRO/tools/bin:$PATH
OPENDSP=${OPENDSP:-$R/opendsp}
mkdir -p $O/obj $O/rc; 
python3 tools/recomp.py "$ROM" $O/rc.new $G/entries.txt
# only what changed is compiled again
for f in $O/rc.new/rc_*.c; do b=$(basename $f .c); cmp -s $f $O/rc/$b.c && [ $O/obj/$b.o -nt runtime/gba.h ] || { cp $f $O/rc/$b.c; rm -f $O/obj/$b.o; }; done
ARCH="-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft"
CF="-O2 $ARCH -mword-relocations -ffunction-sections -fdata-sections -fno-strict-aliasing -D__3DS__ -Iruntime -I$G -I$DEVKITPRO/libctru/include -I$OPENDSP/include"
for f in $O/rc/rc_*.c; do [ -f $O/obj/$(basename $f .c).o ] || echo "-w -c $f -o $O/obj/$(basename $f .c).o"; done > $O/jobs
PN=$G/panel.c; [ -f $PN ] || PN=runtime/panel_none.c      # the game's own pages for the bottom screen
for f in runtime/{cpu,gba,apu,ppu,font,panel,main_3ds}.c $PN; do o=$(basename $f .c); [ $f = $PN ] && o=game_panel; echo "-Wall -Wno-unused-function -Wno-unused-variable -c $f -o $O/obj/$o.o"; done >> $O/jobs
xargs -P 4 -L 1 arm-none-eabi-gcc $CF $EXTRA < $O/jobs
arm-none-eabi-gcc -specs=3dsx.specs -g $ARCH -Wl,--gc-sections -Wl,-Map,$O/$NAME.map $O/obj/*.o \
  -L$OPENDSP/lib -lopendsp -L$DEVKITPRO/libctru/lib -lcitro2d -lcitro3d -lctru -lm -o $O/$NAME.elf
bannertool makesmdh -s "$TITLE" -l "$TITLE" -p "$AUTHOR" -i $G/art/icon.png -o $O/icon.smdh >/dev/null
bannertool makebanner -i $G/art/banner.png -a ${CHIME:-platform/chime.wav} -o $O/banner.bnr >/dev/null
3dsxtool $O/$NAME.elf $O/$NAME.3dsx --smdh=$O/icon.smdh
sed -e "s/@TITLE@/${NAME:0:16}/" -e "s/@PRODUCT@/$PRODUCT/" -e "s/@UNIQUEID@/$UNIQUEID/" platform/template.rsf > $O/app.rsf
makerom -f cia -o $O/$NAME.cia -elf $O/$NAME.elf -rsf $O/app.rsf -icon $O/icon.smdh -banner $O/banner.bnr -exefslogo -target t
ls -la $O/$NAME.cia $O/$NAME.3dsx
