# hb_web_apps — Web desk's page and requests (docs/apps/web-apps.md).
# web_api.cpp and tar.cpp are pure and host-tested; the others are glue.
idf_component_register(
    SRCS "src/web_apps.cpp" "src/backup.cpp" "src/web_api.cpp" "src/tar.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_time hb_sheet hb_json
    PRIV_REQUIRES hb_web hb_settings hb_store hb_alerts esp_http_server esp_system freertos heap log
)

# The page: its CSS and JS put in, gzip-compressed (tools/webpage.py).
idf_build_get_property(python PYTHON)
set(page ${CMAKE_CURRENT_BINARY_DIR}/desk.gz)
set(parts ${COMPONENT_DIR}/page/desk.css ${COMPONENT_DIR}/page/desk.js)
add_custom_command(OUTPUT ${page}
    COMMAND ${python} ${PROJECT_DIR}/tools/webpage.py ${COMPONENT_DIR}/page/desk.html ${page} ${parts}
    DEPENDS ${COMPONENT_DIR}/page/desk.html ${parts} ${PROJECT_DIR}/tools/webpage.py VERBATIM)
target_add_binary_data(${COMPONENT_LIB} ${page} BINARY)
