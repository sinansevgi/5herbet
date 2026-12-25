#pragma once

// App and UI icons beyond LVGL's LV_SYMBOL_* set: Font Awesome 5 Free Solid
// (SIL OFL 1.1, assets/fonts/FontAwesome5-LICENSE.txt), converted by
// tools/gen-fonts.sh into hb_icons_18/22/28, the fallback of the Montserrat
// text font of the same size — so an icon inside text is drawn at the text's
// size. Use these strings like LV_SYMBOL_* in any theme font.

#define HB_ICON_AGENDA        "\xEF\x81\xB3"  // fa-calendar-alt U+F073
#define HB_ICON_TIME          "\xEF\x80\x97"  // fa-clock U+F017
#define HB_ICON_WORD          "\xEF\x96\xAD"  // fa-pen-nib U+F5AD
#define HB_ICON_LISTS         "\xEF\x91\xAD"  // fa-clipboard-list U+F46D
#define HB_ICON_HABITS        "\xEF\x93\x98"  // fa-seedling U+F4D8
#define HB_ICON_FILES         "\xEF\x81\xBB"  // fa-folder U+F07B
#define HB_ICON_FEEDS         "\xEF\x82\x9E"  // fa-rss U+F09E
#define HB_ICON_LISTEN        "\xEF\x80\xA5"  // fa-headphones U+F025
#define HB_ICON_CALC          "\xEF\x87\xAC"  // fa-calculator U+F1EC
#define HB_ICON_RECORD        "\xEF\x84\xB0"  // fa-microphone U+F130
#define HB_ICON_EXTRAS        "\xEF\x81\xBC"  // fa-folder-open U+F07C
#define HB_ICON_INTERNATIONAL "\xEF\x9E\xA2"  // fa-globe-europe U+F7A2
#define HB_ICON_UNDO          "\xEF\x83\xA2"  // fa-undo U+F0E2
#define HB_ICON_REDO          "\xEF\x80\x9E"  // fa-redo U+F01E
#define HB_ICON_BOOK          "\xEF\x80\xAD"  // fa-book U+F02D
#define HB_ICON_SHEET         "\xEF\x83\x8E"  // fa-table U+F0CE
#define HB_ICON_SSH           "\xEF\x84\xA0"  // fa-terminal U+F120
#define HB_ICON_MESSAGES      "\xEF\x82\x86"  // fa-comments U+F086
#define HB_ICON_IRC           "\xEF\x8A\x92"  // fa-hashtag U+F292

// The codepoints, for tools/gen-fonts.sh (keep in step with the list above).
// HB_ICON_CODEPOINTS 0xf073,0xf017,0xf5ad,0xf46d,0xf4d8,0xf07b,0xf09e,0xf025,0xf1ec,0xf130,0xf07c,0xf7a2,0xf0e2,0xf01e,0xf02d,0xf0ce,0xf120,0xf086,0xf292
