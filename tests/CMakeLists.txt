# Host tests for the pure halves of the domains (docs/PROJECT.md §4.1, §9).
# No ESP-IDF here: if a source needs esp_*, FreeRTOS or LVGL, it is not pure.
cmake_minimum_required(VERSION 3.16)
project(hbtests C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(HB_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

set(COMPONENTS ${CMAKE_CURRENT_SOURCE_DIR}/../components)

# cJSON is ESP-IDF's own (components/json), pure C: compiled from the IDF tree.
if(DEFINED ENV{IDF_PATH})
    set(IDF_DIR $ENV{IDF_PATH})
else()
    set(IDF_DIR $ENV{HOME}/.espressif/v5.5.6/esp-idf)
endif()
set(CJSON_DIR ${IDF_DIR}/components/json/cJSON)
if(NOT EXISTS ${CJSON_DIR}/cJSON.c)
    message(FATAL_ERROR "cJSON not found at ${CJSON_DIR}: set IDF_PATH")
endif()

# Test files and the pure sources they cover are listed by hand.
add_executable(hbtests
    main.cpp
    test_harness.cpp
    test_keymap.cpp
    test_palette.cpp
    test_settings.cpp
    test_pin.cpp
    test_zones.cpp
    test_clock.cpp
    test_store.cpp
    test_zone_convert.cpp
    test_calendar.cpp
    test_tz.cpp
    test_recur.cpp
    test_schedule.cpp
    test_remind.cpp
    test_bar_model.cpp
    test_agenda.cpp
    test_cities.cpp
    test_timers.cpp
    test_dash_model.cpp
    test_text.cpp
    test_markdown.cpp
    test_syntax.cpp
    test_tasks.cpp
    test_table.cpp
    test_files_model.cpp
    test_open.cpp
    test_image.cpp
    test_sound.cpp
    test_mp3.cpp
    test_music.cpp
    test_keys_list.cpp
    test_attach.cpp
    test_power.cpp
    test_feed.cpp
    test_fetch_rules.cpp
    test_feed_store.cpp
    test_feed_view.cpp
    test_feed_sync.cpp
    test_web.cpp
    test_web_api.cpp
    test_tar.cpp
    ${COMPONENTS}/hb_web_apps/src/tar.cpp
    ${COMPONENTS}/hb_web_apps/src/web_api.cpp
    test_expr.cpp
    test_calc.cpp
    test_sheet.cpp
    test_copy_plan.cpp
    test_term.cpp
    test_ssh_hosts.cpp
    test_book.cpp
    ${COMPONENTS}/hb_book/src/zip.cpp
    ${COMPONENTS}/hb_book/src/epub.cpp
    ${COMPONENTS}/hb_book/src/book_text.cpp
    ${COMPONENTS}/hb_book/src/book_pages.cpp
    ${COMPONENTS}/hb_book/src/book_places.cpp
    test_irc.cpp
    ${COMPONENTS}/hb_irc/src/irc_proto.cpp
    ${COMPONENTS}/hb_irc/src/irc_lists.cpp
    test_chat.cpp
    ${COMPONENTS}/hb_chat/src/chat.cpp
    ${COMPONENTS}/hb_ssh/src/ssh_hosts.cpp
    ${COMPONENTS}/hb_term/src/term.cpp
    ${COMPONENTS}/hb_term/src/term_keys.cpp
    ${COMPONENTS}/hb_usb/src/copy_plan.cpp
    ${COMPONENTS}/hb_sheet/src/sheet.cpp
    ${COMPONENTS}/hb_sheet/src/formula.cpp
    ${COMPONENTS}/hb_sheet/src/csv.cpp
    ${COMPONENTS}/hb_app_calc/src/calc_tape.cpp
    ${COMPONENTS}/hb_expr/src/expr.cpp
    ${COMPONENTS}/hb_net/src/fetch_rules.cpp
    ${COMPONENTS}/hb_feed/src/xml.cpp
    ${COMPONENTS}/hb_feed/src/feed.cpp
    ${COMPONENTS}/hb_feed/src/feed_store.cpp
    ${COMPONENTS}/hb_feed/src/feed_view.cpp
    ${COMPONENTS}/hb_feed/src/feed_sync.cpp
    ${COMPONENTS}/hb_input/src/keymap.cpp
    ${COMPONENTS}/hb_shell/src/palette.cpp
    ${COMPONENTS}/hb_settings/src/settings_table.cpp
    ${COMPONENTS}/hb_settings/src/pin_policy.cpp
    ${COMPONENTS}/hb_shell/src/bar_model.cpp
    ${COMPONENTS}/hb_shell/src/open.cpp
    ${COMPONENTS}/hb_shell/src/keys_list.cpp
    ${COMPONENTS}/hb_image/src/image.cpp
    ${COMPONENTS}/hb_sound/src/wav.cpp
    ${COMPONENTS}/hb_sound/src/dsp.cpp
    ${COMPONENTS}/hb_sound/src/mp3.cpp
    ${COMPONENTS}/hb_listen/src/music.cpp
    ${COMPONENTS}/hb_app_system/src/dash_model.cpp
    ${COMPONENTS}/hb_app_files/src/files_model.cpp
    ${COMPONENTS}/hb_time/src/zones.cpp
    ${COMPONENTS}/hb_time/src/zones_table.cpp
    ${COMPONENTS}/hb_time/src/clock_trust.cpp
    ${COMPONENTS}/hb_time/src/format.cpp
    ${COMPONENTS}/hb_time/src/zone_convert.cpp
    ${COMPONENTS}/hb_time/src/calendar.cpp
    ${COMPONENTS}/hb_time/src/tz.cpp
    ${COMPONENTS}/hb_time/src/recur.cpp
    ${COMPONENTS}/hb_time/src/schedule.cpp
    ${COMPONENTS}/hb_time/src/remind.cpp
    ${COMPONENTS}/hb_time/src/habits.cpp
    ${COMPONENTS}/hb_time/src/draft.cpp
    ${COMPONENTS}/hb_time/src/agenda_query.cpp
    ${COMPONENTS}/hb_time/src/attach.cpp
    ${COMPONENTS}/hb_time/src/cities.cpp
    ${COMPONENTS}/hb_time/src/cities_table.cpp
    ${COMPONENTS}/hb_time/src/worldmap_table.cpp
    ${COMPONENTS}/hb_time/src/geo.cpp
    ${COMPONENTS}/hb_time/src/timers.cpp
    ${COMPONENTS}/hb_time/src/power_plan.cpp
    ${COMPONENTS}/hb_word/src/text.cpp
    ${COMPONENTS}/hb_word/src/markdown.cpp
    ${COMPONENTS}/hb_word/src/syntax.cpp
    ${COMPONENTS}/hb_word/src/tasks.cpp
    ${COMPONENTS}/hb_word/src/table.cpp
    ${COMPONENTS}/hb_json/src/json.cpp
    ${COMPONENTS}/hb_store/src/recovery.cpp
    ${COMPONENTS}/hb_store/src/names.cpp
    ${COMPONENTS}/hb_web/src/web_rules.cpp
    ${COMPONENTS}/hb_net/src/wifi_list.cpp
    ${CJSON_DIR}/cJSON.c
)

target_include_directories(hbtests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${COMPONENTS}/hb_input/include
    ${COMPONENTS}/hb_shell/include
    ${COMPONENTS}/hb_settings/include
    ${COMPONENTS}/hb_time/include
    ${COMPONENTS}/hb_word/include
    ${COMPONENTS}/hb_image/include
    ${COMPONENTS}/hb_sound/include
    ${COMPONENTS}/hb_listen/include
    ${COMPONENTS}/hb_feed/include
    ${COMPONENTS}/hb_json/include
    ${COMPONENTS}/hb_store/include
    ${COMPONENTS}/hb_net/include
    ${COMPONENTS}/hb_web/include
    ${COMPONENTS}/hb_web_apps/include
    ${COMPONENTS}/hb_expr/include
    ${COMPONENTS}/hb_sheet/include
    ${COMPONENTS}/hb_usb/include
    ${COMPONENTS}/hb_term/include
    ${COMPONENTS}/hb_ssh/include
    ${COMPONENTS}/hb_irc/include
    ${COMPONENTS}/hb_chat/include
    ${COMPONENTS}/hb_book/include
    ${COMPONENTS}/hb_app_calc/src
    ${COMPONENTS}/hb_app_system/src
    ${COMPONENTS}/hb_app_files/src
    ${CJSON_DIR}
)
target_compile_options(hbtests PRIVATE -Wall -Wextra -Werror -g -O1 ${HB_SANITIZE})
# zlib stands in for the chip's ROM inflate (test_book.cpp).
find_package(ZLIB REQUIRED)
target_link_libraries(hbtests PRIVATE ZLIB::ZLIB)
target_link_options(hbtests PRIVATE ${HB_SANITIZE})
