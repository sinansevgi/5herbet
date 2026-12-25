# hb_irc — IRC (docs/apps/irc.md). irc_proto.cpp and irc_lists.cpp are
# pure and host-tested; irc.cpp holds the connections on one worker.
idf_component_register(
    SRCS "src/irc_proto.cpp" "src/irc_lists.cpp" "src/irc.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
    PRIV_REQUIRES hb_net esp-tls mbedtls lwip heap freertos esp_timer log
)
