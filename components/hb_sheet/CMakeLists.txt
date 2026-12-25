# hb_sheet — shared pure library: the cells, formulas and CSV of Sheet.
idf_component_register(
    SRCS "src/sheet.cpp" "src/formula.cpp" "src/csv.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
    PRIV_REQUIRES hb_expr
)
