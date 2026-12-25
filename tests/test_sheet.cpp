// The sheet: references, formulas, recalculation, undo and CSV
// (docs/apps/sheet.md R1-R9).

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "harness.h"
#include "hb_sheet.h"

using namespace hb::sheet;

static std::string s(std::string_view t) { return std::string(t); }
static void type(Sheet &sh, const char *cell, const char *text, bool comma = false)
{
    Pos p;
    CHECK(parsePos(cell, &p));
    sh.set(p.row, p.col, canonical(text, comma));
}
static std::string see(const Sheet &sh, const char *cell, bool comma = false)
{
    Pos p;
    CHECK(parsePos(cell, &p));
    return s(sh.display(p.row, p.col, comma));
}
static std::string in(const Sheet &sh, const char *cell)
{
    Pos p;
    CHECK(parsePos(cell, &p));
    return s(sh.input(p.row, p.col));
}
static Range rng(const char *a, const char *b)
{
    Pos p, q;
    CHECK(parsePos(a, &p) && parsePos(b, &q));
    return between(p, q);
}
// The value of one formula in an otherwise given sheet.
static std::string f(Sheet &sh, const char *formula)
{
    type(sh, "Z999", formula);
    return see(sh, "Z999");
}

TEST(sheet_refs_parse)
{
    Pos p;
    CHECK(parsePos("A1", &p) && p.row == 0 && p.col == 0);
    CHECK(parsePos("$z$999", &p) && p.row == 998 && p.col == 25);
    for (const char *bad : {"A0", "A1000", "AA1", "A", "1", "", "A1B", "$", "A1 ", "A$"}) CHECK(!parsePos(bad, &p));
    CHECK_EQ(s(canonical("=sum(a1..a9)", false)), std::string("=SUM(A1:A9)"));
    CHECK_EQ(s(canonical("+b1*2", false)), std::string("=B1*2"));
    CHECK_EQ(s(canonical("=b1\\2", false)), std::string("=B1/2"));
    CHECK_EQ(s(canonical("=\"it is\"&a1", false)), std::string("=\"it is\"&A1"));
    CHECK_EQ(s(canonical("+5", false)), std::string("5"));
    CHECK_EQ(s(canonical("007", false)), std::string("007"));
    // Decimals with a comma: arguments with ';'.
    CHECK_EQ(s(canonical("12,5", true)), std::string("12.5"));
    CHECK_EQ(s(canonical("=round(a1*1,18;2)", true)), std::string("=ROUND(A1*1.18,2)"));
    CHECK_EQ(s(shown("=ROUND(A1*1.18,2)", true)), std::string("=ROUND(A1*1,18;2)"));
    CHECK_EQ(s(shown("12.5", true)), std::string("12,5"));
    CHECK_EQ(s(shown("v1.2, new", true)), std::string("v1.2, new"));
    size_t i = 0, e = 0;
    RefTok r;
    CHECK(!nextRef("=1E5+LOG2(8)&\"A1\"", &i, &e, &r));  // none of these is a cell
    CHECK(nextRef("=2*$B$3:C9", &i, &e, &r) && r.range && r.absRowA && r.absColA && !r.absRowB);
}

TEST(sheet_numbers_and_text)
{
    double v;
    CHECK(parseNumber("12.5", &v) && v == 12.5);
    CHECK(parseNumber("-.5", &v) && v == -0.5);
    CHECK(parseNumber("12%", &v) && std::fabs(v - 0.12) < 1e-15);
    CHECK(parseNumber("1e3", &v) && v == 1000);
    CHECK(parseNumber("0.5", &v) && parseNumber("0", &v));
    for (const char *t : {"007", "+905551234567", "1234567890123456", "12a", "", "-", ".", "1.2.3", "1e", "1e9999", "%"})
        CHECK(!parseNumber(t, &v));
    Sheet sh;
    type(sh, "A1", "12000.5");
    sh.setFormat(rng("A1", "A1"), Format::Thousands);
    CHECK_EQ(see(sh, "A1"), std::string("12 000.5"));
    CHECK_EQ(see(sh, "A1", true), std::string("12 000,5"));
    sh.setFormat(rng("A1", "A1"), Format::Two);
    CHECK_EQ(see(sh, "A1"), std::string("12000.50"));
    type(sh, "A2", "12.5%");
    CHECK_EQ(see(sh, "A2"), std::string("12.5%"));
    type(sh, "A3", "=A2*2");
    CHECK_EQ(see(sh, "A3"), std::string("0.25"));
    sh.setFormat(rng("A3", "A3"), Format::Percent);
    CHECK_EQ(see(sh, "A3"), std::string("25%"));
    type(sh, "A4", "-1234567");
    sh.setFormat(rng("A4", "A4"), Format::Thousands);
    CHECK_EQ(see(sh, "A4"), std::string("-1 234 567"));
}

TEST(sheet_formulas)
{
    Sheet sh;
    type(sh, "B1", "12000");
    type(sh, "B2", "6450");
    type(sh, "B3", "1200");
    type(sh, "A1", "Rent");
    CHECK_EQ(f(sh, "=SUM(B1:B3)"), std::string("19650"));
    CHECK_EQ(f(sh, "=sum(b3..b1, 50, b9)"), std::string("19700"));
    CHECK_EQ(f(sh, "=AVERAGE(B1:B3)"), std::string("6550"));
    CHECK_EQ(f(sh, "=MAX(B1:B3)-MIN(B1:B3)"), std::string("10800"));
    CHECK_EQ(f(sh, "=COUNT(A1:B9)"), std::string("3"));
    CHECK_EQ(f(sh, "=COUNTA(A1:B9)"), std::string("4"));
    CHECK_EQ(f(sh, "=ROUND(B1/7,2)"), std::string("1714.29"));
    CHECK_EQ(f(sh, "=ROUND(1.005,2)"), std::string("1.01"));
    CHECK_EQ(f(sh, "=ROUND(-2.5)"), std::string("-3"));
    CHECK_EQ(f(sh, "=ROUND(1250,-2)"), std::string("1300"));
    CHECK_EQ(f(sh, "=INT(-1.5)"), std::string("-2"));
    CHECK_EQ(f(sh, "=ABS(B3-B2)"), std::string("5250"));
    CHECK_EQ(f(sh, "=MOD(-7,3)"), std::string("2"));
    CHECK_EQ(f(sh, "=IF(B1>B2,\"rent\",\"food\")"), std::string("rent"));
    CHECK_EQ(f(sh, "=IF(AND(B1>1,NOT(B2>1)),1,IF(OR(B3=1200,FALSE),2,3))"), std::string("2"));
    CHECK_EQ(f(sh, "=A1&\": \"&B1"), std::string("Rent: 12000"));
    CHECK_EQ(f(sh, "=\"say \"\"hi\"\"\""), std::string("say \"hi\""));
    CHECK_EQ(f(sh, "=A1=\"RENT\""), std::string("TRUE"));
    CHECK_EQ(f(sh, "=1<=1"), std::string("TRUE"));
    CHECK_EQ(f(sh, "=1<>1"), std::string("FALSE"));
    CHECK_EQ(f(sh, "=A1"), std::string("Rent"));
    CHECK_EQ(f(sh, "=C5"), std::string("0"));
    CHECK_EQ(f(sh, "=sqrt(16)+2(3+1)"), std::string("12"));
    CHECK_EQ(f(sh, "=ROUND(SIN(PI()/2)*100)"), std::string("100"));
    CHECK_EQ(f(sh, "=$B$1*2"), std::string("24000"));
    // As Excel and LibreOffice, not as Calc.
    CHECK_EQ(f(sh, "=200+10%"), std::string("200.1"));
    CHECK_EQ(f(sh, "=-2^2"), std::string("4"));
    CHECK_EQ(f(sh, "=2^3^2"), std::string("64"));
    CHECK_EQ(f(sh, "=3-2^2"), std::string("-1"));
    CHECK_EQ(f(sh, "=2^-1"), std::string("0.5"));
}

TEST(sheet_errors)
{
    Sheet sh;
    type(sh, "A1", "text");
    CHECK_EQ(f(sh, "=1/0"), std::string("#DIV/0!"));
    CHECK_EQ(f(sh, "=AVERAGE(C1:C9)"), std::string("#DIV/0!"));
    CHECK_EQ(f(sh, "=A1*2"), std::string("#VALUE!"));
    CHECK_EQ(f(sh, "=NOPE(1)"), std::string("#NAME?"));
    CHECK_EQ(f(sh, "=nope+1"), std::string("#NAME?"));
    CHECK_EQ(f(sh, "=#REF!+1"), std::string("#REF!"));
    for (const char *bad : {"=(1+2", "=1+2)", "=1+", "=\"open", "=SUM()", "=IF(1)", "=A1:B2", "==", "=)("})
        CHECK_EQ(f(sh, bad), std::string("#VALUE!"));
    // An error is a value: it spreads, but IF may leave it aside.
    type(sh, "B1", "=1/0");
    CHECK_EQ(f(sh, "=SUM(B1:B2)"), std::string("#DIV/0!"));
    CHECK_EQ(f(sh, "=IF(B2=0,0,1/B2)"), std::string("0"));
    CHECK_EQ(f(sh, "=IF(B2=0,0,(1/B2))"), std::string("0"));
    CHECK_EQ(f(sh, "=COUNT(B1:B2)"), std::string("0"));
    std::string deep = "=";
    for (int i = 0; i < 240; ++i) deep += '(';
    deep += '1';
    for (int i = 0; i < 240; ++i) deep += ')';
    CHECK_EQ(f(sh, deep.c_str()), std::string("1"));
}

TEST(sheet_recalc_order)
{
    Sheet sh;
    type(sh, "A1", "=B1+1");  // before what it uses
    type(sh, "B1", "=C1*2");
    type(sh, "C1", "5");
    CHECK_EQ(see(sh, "A1"), std::string("11"));
    type(sh, "C1", "6");
    CHECK_EQ(see(sh, "A1"), std::string("13"));
    // A column 999 deep, each on the one below: no recursion.
    char cell[24], text[24];
    for (int r = 1; r < 999; ++r) {
        snprintf(cell, sizeof cell, "D%d", r);
        snprintf(text, sizeof text, "=D%d+1", r + 1);
        type(sh, cell, text);
    }
    type(sh, "D999", "1");
    CHECK_EQ(see(sh, "D1"), std::string("999"));
}

TEST(sheet_cycle)
{
    Sheet sh;
    Pos where;
    CHECK(!sh.cycle(&where));
    type(sh, "A1", "=A2+1");
    type(sh, "A2", "=A3");
    type(sh, "A3", "=SUM(A1:A2)");
    type(sh, "B1", "=2+2");
    for (const char *c : {"A1", "A2", "A3"}) CHECK_EQ(see(sh, c), std::string("#CYCLE"));
    CHECK_EQ(see(sh, "B1"), std::string("4"));
    CHECK(sh.cycle(&where));
    type(sh, "A3", "1");
    CHECK(!sh.cycle(&where));
    CHECK_EQ(see(sh, "A1"), std::string("2"));
    type(sh, "C1", "=C1");
    CHECK_EQ(see(sh, "C1"), std::string("#CYCLE"));
}

TEST(sheet_fill_adjust)
{
    Sheet sh;
    type(sh, "A1", "10");
    type(sh, "A2", "20");
    type(sh, "A3", "30");
    type(sh, "D1", "2");
    type(sh, "B1", "=A1*$D$1");
    sh.fillDown(rng("B1", "B3"));
    CHECK_EQ(in(sh, "B3"), std::string("=A3*$D$1"));
    CHECK_EQ(see(sh, "B3"), std::string("60"));
    sh.fillDown(rng("B4", "B4"));  // one row: the one above
    CHECK_EQ(in(sh, "B4"), std::string("=A4*$D$1"));
    const Sheet::Block b = sh.copy(rng("B1", "B2"));
    CHECK(sh.paste(b, rng("C5", "C5"), false));
    CHECK_EQ(in(sh, "C6"), std::string("=B6*$D$1"));
    CHECK(sh.paste(b, rng("E1", "E1"), true));  // a cut keeps its references
    CHECK_EQ(in(sh, "E2"), std::string("=A2*$D$1"));
    CHECK(sh.paste(sh.copy(rng("B1", "B1")), rng("A9", "A9"), false));
    CHECK_EQ(in(sh, "A9"), std::string("=#REF!*$D$1"));  // left of column A
    CHECK(!sh.paste(b, rng("A999", "A999"), false));
    CHECK(sh.pasteText("a\t1,5\r\nb\t=D1*2\n", {19, 0}, true));
    CHECK_EQ(see(sh, "B20"), std::string("1.5"));
    CHECK_EQ(see(sh, "B21"), std::string("4"));
    CHECK_EQ(s(sh.asText(rng("A20", "B21"), false)), std::string("a\t1.5\nb\t4"));
}

TEST(sheet_insert_delete_refs)
{
    Sheet sh;
    for (int i = 1; i <= 5; ++i) {
        char c[24], v[24];
        snprintf(c, sizeof c, "A%d", i);
        snprintf(v, sizeof v, "%d", i);
        type(sh, c, v);
    }
    type(sh, "B1", "=SUM(A2:A4)");
    type(sh, "B2", "=$A$5+A1");
    CHECK(sh.insertRows(2, 2));  // before row 3
    CHECK_EQ(in(sh, "B1"), std::string("=SUM(A2:A6)"));
    CHECK_EQ(in(sh, "B2"), std::string("=$A$7+A1"));
    CHECK_EQ(see(sh, "B1"), std::string("9"));
    sh.deleteRows(2, 2);
    CHECK_EQ(in(sh, "B1"), std::string("=SUM(A2:A4)"));
    sh.deleteRows(3, 2);  // rows 4 and 5: the range shrinks, $A$5 is gone
    CHECK_EQ(in(sh, "B1"), std::string("=SUM(A2:A3)"));
    CHECK_EQ(in(sh, "B2"), std::string("=#REF!+A1"));
    CHECK_EQ(see(sh, "B2"), std::string("#REF!"));
    sh.setWidth(0, 200);
    CHECK(sh.insertCols(0, 1));
    CHECK_EQ(in(sh, "C1"), std::string("=SUM(B2:B3)"));
    CHECK_EQ(sh.width(1), 200);
    sh.deleteCols(0, 1);
    CHECK_EQ(in(sh, "B1"), std::string("=SUM(A2:A3)"));
    CHECK_EQ(sh.width(0), 200);
    type(sh, "Z999", "x");
    CHECK(!sh.insertRows(0, 1));  // nothing falls off the end
    CHECK(!sh.insertCols(0, 1));
}

TEST(sheet_sort)
{
    Sheet sh;
    sh.loadCsv("name,n\nb,2\n,\na,10\nc,x\nd,=B2*2\n");
    sh.sortRows(1, 5, 1, false);
    CHECK_EQ(s(sh.asText(rng("A1", "A6"), false)), std::string("name\nb\nd\na\nc\n"));
    CHECK_EQ(in(sh, "B3"), std::string("=#REF!*2"));  // moved 3 rows up, so its B2 is above the sheet
    Pos p;
    CHECK(sh.undo(&p));
    CHECK_EQ(in(sh, "B6"), std::string("=B2*2"));
    sh.sortRows(1, 5, 0, true);
    CHECK_EQ(s(sh.asText(rng("A2", "A6"), false)), std::string("d\nc\nb\na\n"));
}

TEST(sheet_csv_roundtrip)
{
    Sheet sh;
    type(sh, "A1", "a, b");
    type(sh, "B1", "say \"hi\"");
    type(sh, "C2", "=SUM(A3:A4)*1.5");
    type(sh, "A3", "007");
    type(sh, "A4", "12.50");
    type(sh, "D4", "=ROUND(A4,1)&\"; ok\"");
    sh.set(4, 0, "two\nlines");
    const std::string csv = s(sh.toCsv());
    CHECK_EQ(csv, std::string("\"a, b\",\"say \"\"hi\"\"\",,\r\n,,=SUM(A3:A4)*1.5,\r\n007,,,\r\n"
                              "12.50,,,\"=ROUND(A4,1)&\"\"; ok\"\"\"\r\n\"two\nlines\",,,\r\n"));
    Sheet again;
    const LoadInfo info = again.loadCsv(csv);
    CHECK(!info.cut && !info.badUtf8 && !again.modified());
    CHECK_EQ(s(again.toCsv()), csv);
    CHECK_EQ(see(again, "D4"), std::string("12.5; ok"));
    // The side file.
    sh.setFormat(rng("A3", "A4"), Format::Two);
    sh.setFormat(rng("C1", "C1"), Format::Percent);
    sh.setWidth(2, 210);
    sh.setFrozen(true, false);
    CHECK(sh.sideNeeded() && !again.sideNeeded());
    const hb::json::Text side = sh.toSide();
    CHECK(again.loadSide(side.get()));
    CHECK(again.frozenRow && !again.frozenCol);
    CHECK_EQ(again.width(2), 210);
    CHECK_EQ(see(again, "A4"), std::string("12.50"));
    CHECK(again.at(0, 2) && again.at(0, 2)->format == Format::Percent);
    CHECK(!again.modified());
    CHECK(!again.loadSide("{broken"));
}

TEST(sheet_csv_from_excel)
{
    Sheet sh;
    const LoadInfo info = sh.loadCsv("\xEF\xBB\xBF" "Ad;Tutar;Tel\r\n\"\xC3\x87i\xC3\xA7""ek; g\xC3\xBCl\";12,5;+905551234567\r\nSu;1.250,00\r\n");
    CHECK_EQ(info.separator, ';');
    CHECK_EQ(see(sh, "A2"), std::string("\xC3\x87i\xC3\xA7""ek; g\xC3\xBCl"));
    CHECK(sh.value(1, 1).kind == Kind::Number && sh.value(1, 1).num == 12.5);
    CHECK(sh.value(1, 2).kind == Kind::Text);
    CHECK_EQ(see(sh, "C3"), std::string());  // a short row
    CHECK_EQ(sh.usedRows(), 3);
    CHECK_EQ(sh.loadCsv("a\tb\n1\t2").separator, '\t');
    CHECK_EQ(see(sh, "B2"), std::string("2"));
    CHECK(sh.loadCsv("\xC7i").badUtf8);
}

TEST(sheet_limits)
{
    std::string wide;
    for (int i = 0; i < 27; ++i) wide += i ? ",1" : "1";
    Sheet sh;
    CHECK(sh.loadCsv(wide).cut);
    std::string tall;
    for (int i = 0; i < 999; ++i) tall += "1\n";
    CHECK(!sh.loadCsv(tall).cut);
    CHECK_EQ(sh.usedRows(), 999);
    CHECK_EQ(sh.usedCols(), 1);
    CHECK(sh.loadCsv(tall + "1\n").cut);
    CHECK(sh.loadCsv(std::string(kMaxInput + 1, 'x')).cut);
    // A running total down the whole sheet works; sums of everything in every
    // row do not hang the device.
    sh.loadCsv(tall);
    type(sh, "B1", "=SUM(A$1:A1)");
    sh.fillDown(rng("B1", "B999"));
    CHECK_EQ(see(sh, "B999"), std::string("999"));
    CHECK(!sh.tooHeavy());
    type(sh, "C1", "=SUM(A$1:B$999)");
    sh.fillDown(rng("C1", "C999"));
    CHECK(sh.tooHeavy());
    Pos p;
    CHECK(sh.undo(&p));
    CHECK(!sh.tooHeavy());
    CHECK_EQ(see(sh, "C1"), std::string("500499"));  // 999 + 1 + 2 + ... + 999
}

TEST(sheet_undo)
{
    Sheet sh;
    Pos p;
    CHECK(!sh.undo(&p));
    type(sh, "A1", "1");
    type(sh, "A2", "=A1*2");
    const uint32_t saved = sh.state();
    sh.markSaved(saved);
    sh.clearCells(rng("A1", "B9"));
    CHECK_EQ(see(sh, "A2"), std::string());
    CHECK(sh.modified());
    CHECK(sh.undo(&p));
    CHECK_EQ(see(sh, "A2"), std::string("2"));
    CHECK(!sh.modified());  // back to what is on the card
    CHECK(sh.redo(&p));
    CHECK_EQ(see(sh, "A1"), std::string());
    CHECK(!sh.redo(&p));
    CHECK(sh.undo(&p));
    type(sh, "A1", "5");
    CHECK(!sh.redo(&p));
    type(sh, "A1", "5");  // no change, no step
    for (int i = 0; i < 60; ++i) type(sh, "C1", i % 2 ? "x" : "y");
    int n = 0;
    while (sh.undo(&p)) ++n;
    CHECK_EQ(n, kUndo);
    CHECK_EQ(s(sh.sumAbove(2, 0)), std::string("=SUM(A1:A2)"));
    CHECK_EQ(s(sh.sumAbove(0, 0)), std::string());
    CHECK_EQ(sh.stats(rng("A1", "C2")).numbers, 2);
}
