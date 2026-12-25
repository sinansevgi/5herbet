# hb_net — the network machine service (PROJECT.md §4.1). wifi_list.cpp and
# fetch_rules.cpp are pure and host-tested; net.cpp and fetch.cpp are glue.
idf_component_register(
    SRCS "src/net.cpp" "src/wifi_list.cpp" "src/fetch.cpp" "src/fetch_rules.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
    PRIV_REQUIRES hb_board hb_settings hb_store esp_wifi esp_netif esp_event lwip heap freertos log mbedtls esp_timer esp_http_client
                  espressif__esp_hosted espressif__esp_wifi_remote
)
