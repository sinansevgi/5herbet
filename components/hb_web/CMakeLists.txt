# hb_web — Web access, a file server for /sd/Home (docs/apps/web.md).
# web_rules.cpp is pure and host-tested; web.cpp is glue; the page is embedded.
idf_component_register(
    SRCS "src/web.cpp" "src/web_rules.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES hb_alerts hb_net hb_settings hb_store esp_http_server esp_timer esp_hw_support esp_rom heap freertos log
)

# The page, gzip-compressed (tools/webpage.py).
idf_build_get_property(python PYTHON)
set(page ${CMAKE_CURRENT_BINARY_DIR}/web_page.gz)
add_custom_command(OUTPUT ${page}
    COMMAND ${python} ${PROJECT_DIR}/tools/webpage.py ${COMPONENT_DIR}/src/web_page.html ${page}
    DEPENDS ${COMPONENT_DIR}/src/web_page.html ${PROJECT_DIR}/tools/webpage.py VERBATIM)
target_add_binary_data(${COMPONENT_LIB} ${page} BINARY)
