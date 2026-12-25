# hb_sound — shared pure audio maths (docs/apps/record.md): WAV headers,
# the 48 kHz <-> 16 kHz filters, levels, memo names. Pure; listed in
# tests/CMakeLists.txt too. I2S, tasks and files live in the hb_audio service.
idf_component_register(
    SRCS "src/wav.cpp" "src/dsp.cpp" "src/mp3.cpp"
    INCLUDE_DIRS "include"
)
