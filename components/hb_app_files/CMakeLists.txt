# hb_app_files — Files (docs/apps/files.md). files_model.cpp is pure and
# listed in tests/CMakeLists.txt too.
idf_component_register(
    SRCS "src/files.cpp" "src/files_model.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_input hb_store hb_usb hb_json lvgl__lvgl log
)
