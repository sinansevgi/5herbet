# hb_usb — the USB-A port's one owner: a flash drive, its folders, copies to
# and from the card (docs/apps/usb-drives.md). copy_plan.cpp is pure.
idf_component_register(
    SRCS "src/usb.cpp" "src/copy_plan.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json hb_store
    PRIV_REQUIRES hb_board usb usb_host_msc fatfs vfs heap freertos esp_timer log
)
