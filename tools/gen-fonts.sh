#!/usr/bin/env bash
# Regenerate the icon fonts in components/hb_shell/fonts/ from assets/fonts/.
# The generated C is committed: fonts then sit in flash at no RAM cost and a
# build needs no Node.js. Re-run after changing hb_icons.h.
#
#   tools/gen-fonts.sh
#
# Text is LVGL's built-in Montserrat (DECISIONS 2026-10-17), which already
# carries every LV_SYMBOL_*; these fonts hold only our extra icons and are
# each text size's fallback.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
src="$root/assets/fonts"
out="$root/components/hb_shell/fonts"
if command -v npx >/dev/null; then conv=(npx -y lv_font_conv@1.5.3); else conv=(bunx lv_font_conv@1.5.3); fi
mkdir -p "$out"

gen() {  # name file size range
    "${conv[@]}" --font "$src/$2" --size "$3" --bpp 4 --format lvgl --range "$4" \
        --no-compress --lv-include lvgl.h -o "$out/$1.c"
    echo "  $1.c"
}

echo "fonts -> $out"

# Icons (DECISIONS 2026-10-17): Font Awesome 5 Free (SIL OFL 1.1,
# assets/fonts/FontAwesome5-LICENSE.txt; the file LVGL ships for its own
# symbols). Only ours (hb_icons.h): Montserrat already has LVGL's symbols.
hb_syms="$(grep -o 'HB_ICON_CODEPOINTS .*' "$root/components/hb_shell/include/hb_icons.h" | cut -d' ' -f2)"
for size in 18 22 28; do
    gen "hb_icons_$size" FontAwesome5-Free.woff "$size" "$hb_syms"
done

# Text beyond ASCII (DECISIONS 2026-12-21): LVGL's Montserrat has ASCII and
# ° only, so typographic quotes and dashes, Latin-1 and Latin Extended-A
# (ü, ğ, ş, ı, é, ø ...) showed as boxes. Montserrat Medium — the file LVGL
# builds its own from (SIL OFL 1.1, assets/fonts/Montserrat-OFL.txt) — at
# every text size, chained between Montserrat and the icons.
text_range="0xA0-0xAF,0xB1-0x17F,0x2010-0x2027,0x2030-0x203A,0x20AC,0x2122,0x2212"
for size in 18 22 28 36 48; do
    gen "hb_text_$size" Montserrat-Medium.ttf "$size" "$text_range"
done

# Bold, italic and code faces for running text (DECISIONS 2026-10-18; Word's,
# in the shell for Books too since 2026-12-25): the built-in Montserrat has one
# weight, no italic and no monospace. Bold: Montserrat Bold (SIL OFL 1.1, from
# LVGL's own repo, assets/fonts/Montserrat-OFL.txt). Italic: Noto Sans Italic
# (OFL, assets/fonts/NotoSans-OFL.txt). Both with the letters of $text_range.
# Code: DejaVu Sans Mono (Bitstream Vera licence, assets/fonts/DejaVu-LICENSE.txt).
for size in 18 22 28 36; do
    gen "hb_bold_$size" Montserrat-Bold.ttf "$size" "0x20-0x7E,0xB0,$text_range,0x2192"
    gen "hb_italic_$size" NotoSans-Italic.ttf "$size" "0x20-0x7E,0xB0,${text_range%,0x2212}"  # no arrow, no minus
done
for size in 18 22 28; do
    gen "hb_mono_$size" DejaVuSansMono.ttf "$size" "0x20-0x7E,0xB0,0xB6,0xB7,0x2022,0x2192"
done

# Greek, arrows, mathematics and box drawing, behind every text
# font (DECISIONS 2026-12-25 "Books"): DejaVu Sans Mono has them all, and in
# code they keep its columns.
symbol_range="0x391-0x3D6,0x2070-0x209C,0x2102-0x2135,0x2190-0x21FF,0x2200-0x22C5,0x2308-0x230B,0x2500-0x25CF,0x2605-0x2606,0x2660-0x2666,0x2713-0x2717,0x27E8-0x27E9,0xFFFD"
for size in 18 22 28 36; do
    gen "hb_symbols_$size" DejaVuSansMono.ttf "$size" "$symbol_range"
done

# The terminal's face (docs/apps/ssh.md): DejaVu Sans Mono with what programs
# draw their screens with: Latin letters, arrows, lines, blocks and a few marks.
tout="$root/components/hb_app_ssh/fonts"
mkdir -p "$tout"
term_range="0x20-0x7E,0xA0-0x17F,0x2010-0x2027,0x20AC,0x2190-0x2195,0x2212,0x2500-0x259F,0x25A0,0x25AA,0x25B2,0x25B6,0x25BC,0x25C0,0x25C6,0x25CB,0x25CF,0x2713,0x2717"
for size in 18 22 28; do
    "${conv[@]}" --font "$src/DejaVuSansMono.ttf" --size "$size" --bpp 4 --format lvgl --range "$term_range" \
        --no-compress --lv-include lvgl.h -o "$tout/term_mono_$size.c"
    echo "  term_mono_$size.c"
done
