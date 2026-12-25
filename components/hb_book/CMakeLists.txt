# hb_book — an EPUB's insides (docs/apps/books.md): the zip, the structure, a
# chapter's text, its pages, the reading places. A shared pure lib below the
# domains, listed in tests/CMakeLists.txt too. The XML scanner and the
# entities are hb_feed's.
idf_component_register(
    SRCS "src/zip.cpp" "src/epub.cpp" "src/book_text.cpp" "src/book_pages.cpp" "src/book_places.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
    PRIV_REQUIRES hb_feed
)
