# hb_chat — conversations of Mesh and IRC (docs/apps/mesh.md, irc.md): what is
# kept, unread, delivery, the log's lines, who is near: chat.cpp, pure
# (tests/test_chat.cpp). log.cpp: the files.
idf_component_register(
    SRCS "src/chat.cpp" "src/log.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
    PRIV_REQUIRES hb_store hb_alerts hb_time freertos log
)
