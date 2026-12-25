# hb_app_ssh — the hosts list and the terminal (docs/apps/ssh.md).
idf_component_register(
    SRCS "src/ssh_app.cpp" "fonts/term_mono_18.c" "fonts/term_mono_22.c" "fonts/term_mono_28.c"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_ssh hb_term hb_json hb_input hb_net hb_settings hb_store hb_time lvgl__lvgl esp_timer log
)
