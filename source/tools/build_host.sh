#!/bin/bash
# build_host.sh ROM RCDIR OUT ENTRIES   env PANEL (panel.c), EXTRA (more .c files), OPT
set -e; cd "$(dirname "$0")/.."
python3 -I tools/recomp.py "$1" $2 $4
P=${PANEL:-runtime/panel_none.c}; mkdir -p $2/o
ls $2/*.c runtime/{cpu,gba,apu,ppu,font,panel,main_host}.c $P $EXTRA | xargs -P 4 -I{} sh -c 'o='$2'/o/$(basename {} .c).o; [ {} = '$P' ] && o='$2'/o/game_panel.o; gcc ${OPT:--O1} -g -D_GNU_SOURCE -w -fno-strict-aliasing -Iruntime -I$(dirname '$P') -c {} -o $o'
gcc $2/o/*.o -lm -o $3
