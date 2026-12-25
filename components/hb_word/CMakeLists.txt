# hb_word — the writing domain (docs/apps/word.md): text buffer, undo,
# Markdown classes, syntax colouring, task lines, journal. All pure; listed by
# hand in tests/CMakeLists.txt too. No platform half: documents are read and
# written by hb_app_word through hb_store.
idf_component_register(
    SRCS "src/text.cpp" "src/markdown.cpp" "src/syntax.cpp" "src/tasks.cpp" "src/table.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
)
