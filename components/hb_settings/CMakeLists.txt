idf_component_register(
    SRCS "src/settings.cpp" "src/settings_table.cpp" "src/pin_policy.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nvs_flash log
)
