#!/bin/sh
# tools/wm_render_check.sh [разрешение] [зёрна fuzz...] — проверка отрисовки WM на хосте.
#
# Собирает tools/wm_render_test.c (настоящие wm.c и графический стек + заглушки
# приложений и железа) в двух вариантах из ОДНОГО кода:
#   эталон    -DPROSHIVKA_WM_FULL_REDRAW -DPROSHIVKA_GFX_NO_DIFF_PRESENT (полная перерисовка кадра)
#   проверяемый — обычная сборка (учёт повреждений, вывод только изменившихся пикселей)
# и сравнивает хеш каждого кадра на сценариях и случайных сериях ввода (fuzz);
# заодно стенд проверяет, что видеопамять после шага равна заднему буферу.
set -e
cd "$(dirname "$0")/.."
r=${1:-800x600}; [ $# -gt 0 ] && shift; seeds=${*:-1 2 3}
W=${r%x*}; H=${r#*x}; out=build/wm_render_check; mkdir -p $out
INC="-Ihal -Ifs -Ishell -Iapps -Inet -Inet/ssh -Igui -Iarch/x86 -Iarch/x86_64 -Iboot/limine"
SRCS="gui/gfxfb.c gui/hal_gfx.c gui/window.c gui/wallpaper.c gui/wallpaper_320x200.c gui/wallpaper_640x480.c gui/wallpaper_800x600.c gui/gconsole.c gui/font.c gui/font8x8.c gui/font_data.c gui/cursor.c gui/palette.c gui/icon.c gui/icon_data.c gui/wm_tile.c gui/wm_conf.c gui/settings_app.c"
cc="${HOSTCC:-gcc} -std=gnu11 -O2 -w -DPROSHIVKA_GUI_W=$W -DPROSHIVKA_GUI_H=$H $INC tools/wm_render_test.c $SRCS"
$cc -DPROSHIVKA_WM_FULL_REDRAW -DPROSHIVKA_GFX_NO_DIFF_PRESENT -o $out/ref
$cc -o $out/new
bad=0
for s in type tiling multi mouse settings float $(for n in $seeds; do echo fuzz$n ffuzz$n; done); do
    $out/ref $s $r hash > $out/ref.txt 2>/dev/null
    $out/new $s $r hash > $out/new.txt 2> $out/err.txt
    if ! cmp -s $out/ref.txt $out/new.txt || grep -q "FB !=" $out/err.txt; then
        echo "РАСХОЖДЕНИЕ: $s $r: $(diff $out/ref.txt $out/new.txt | head -1)"; bad=1
    fi
done
[ $bad = 0 ] && echo "wm_render_check $r: все кадры совпадают с полной перерисовкой"
exit $bad
