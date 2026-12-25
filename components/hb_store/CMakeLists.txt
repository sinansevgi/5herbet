# hb_store — the SD-card file service (PROJECT.md §7). recovery.cpp and names.cpp are pure
# and host-tested; store.cpp is file I/O only.
idf_component_register(
    SRCS "src/store.cpp" "src/recovery.cpp" "src/names.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES hb_board heap freertos log vfs fatfs
)
