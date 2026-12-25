# hb_listen — the Listen domain (docs/apps/listen.md): pure rules for the
# Music folder (what plays, track order, titles, times). Pure; listed in
# tests/CMakeLists.txt too. Playback is hb_audio's, the screen hb_app_listen's.
idf_component_register(
    SRCS "src/music.cpp"
    INCLUDE_DIRS "include"
)
