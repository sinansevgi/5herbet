# hb_chat_ui — what the chat apps (Mesh, IRC) share on screen: the typing line
# with its on-screen keyboard, names made showable, times.
idf_component_register(
    SRCS "src/chat_ui.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell hb_input
    PRIV_REQUIRES hb_time lvgl__lvgl
)
