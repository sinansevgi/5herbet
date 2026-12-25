# hb_app_books — Books, an EPUB reader (docs/apps/books.md): the screens
# (books_app.cpp), the worker that reads, unpacks and lays out
# (books_worker.cpp), the places (books_store.cpp). What a book is: hb_book.
idf_component_register(
    SRCS "src/books_app.cpp" "src/books_worker.cpp" "src/books_store.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_book hb_json hb_image hb_imaging hb_input hb_store hb_alerts hb_time lvgl__lvgl freertos esp_rom esp_timer heap log
)
