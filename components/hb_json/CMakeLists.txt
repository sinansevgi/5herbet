# hb_json — shared pure library over IDF's cJSON (`json` component).
idf_component_register(
    SRCS "src/json.cpp" "src/json_psram.cpp"
    INCLUDE_DIRS "include"
    REQUIRES json
    PRIV_REQUIRES heap
)
