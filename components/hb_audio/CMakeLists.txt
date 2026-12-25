# hb_audio — the audio service (docs/apps/record.md): the one writer to the
# speaker (a stream with tones mixed in) and memo capture. Platform only;
# the maths is hb_sound's.
idf_component_register(
    SRCS "src/output.cpp" "src/capture.cpp" "src/wavfile.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_sound
    PRIV_REQUIRES hb_board hb_store freertos log heap esp_timer espressif__esp_audio_codec
)
