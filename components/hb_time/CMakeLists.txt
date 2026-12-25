# hb_time — the time domain (PROJECT.md §8). Pure files (zones, clock_trust,
# format, zone_convert, calendar, tz, recur, schedule, remind, habits, draft, agenda_query, attach, power_plan) are listed by
# hand in tests/CMakeLists.txt too; clock.cpp and schedule_store.cpp are the
# platform half and hold no logic.
idf_component_register(
    SRCS "src/zones.cpp" "src/zones_table.cpp" "src/clock_trust.cpp" "src/format.cpp" "src/zone_convert.cpp"
         "src/calendar.cpp" "src/tz.cpp" "src/recur.cpp" "src/schedule.cpp" "src/remind.cpp"
         "src/habits.cpp" "src/draft.cpp" "src/agenda_query.cpp" "src/attach.cpp"
         "src/cities.cpp" "src/cities_table.cpp" "src/worldmap_table.cpp" "src/geo.cpp" "src/timers.cpp" "src/power_plan.cpp"
         "src/clock.cpp" "src/schedule_store.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
    PRIV_REQUIRES hb_alerts hb_board hb_settings hb_store esp_timer esp_hw_support freertos log
)

# The clock's floor: nothing earlier than this build is accepted (DECISIONS
# 2026-10-17). Refreshed when CMake configures, so it is at most as old as the
# last configure — an older floor only accepts more, never less.
string(TIMESTAMP HB_BUILD_EPOCH "%s" UTC)
target_compile_definitions(${COMPONENT_LIB} PRIVATE HB_BUILD_EPOCH=${HB_BUILD_EPOCH}LL)
