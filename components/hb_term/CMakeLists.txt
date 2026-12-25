# hb_term — a terminal's screen and keys (docs/apps/ssh.md R1-R4). Pure.
idf_component_register(
    SRCS "src/term.cpp" "src/term_keys.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json hb_input
)
