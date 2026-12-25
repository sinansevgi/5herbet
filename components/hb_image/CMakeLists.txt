# hb_image — the picture domain (docs/apps/pictures.md). Pure; listed in
# tests/CMakeLists.txt too. Decoding lives in the hb_imaging service.
idf_component_register(
    SRCS "src/image.cpp"
    INCLUDE_DIRS "include"
)
