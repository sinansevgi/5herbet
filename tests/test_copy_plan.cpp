// Copies between a USB drive and the card (docs/apps/usb-drives.md §7).

#include <cstdio>
#include <string>

#include "harness.h"
#include "hb_copy_plan.h"

using namespace hb::copyplan;

static std::string s(std::string_view t) { return std::string(t); }

TEST(copy_plan_files_and_folders)
{
    Plan p;
    CHECK(add(&p, "/usb/Trip", "/sd/Home/Pictures", true, 0));
    CHECK(add(&p, "/usb/Trip/a.jpg", "/sd/Home/Pictures/Trip", false, 1000));
    CHECK(add(&p, "/usb/map.img", "/sd/Home/Maps", false, 500000000));
    CHECK_EQ(p.files, 2);
    CHECK_EQ(p.folders, 1);
    CHECK_EQ(p.bytes, (uint64_t)500001000);
    CHECK_EQ(s(p.items[1].to), std::string("/sd/Home/Pictures/Trip/a.jpg"));
    CHECK(!add(&p, std::string("/usb/") + std::string(300, 'x'), "/sd/Home", false, 1) && p.tooLong);
    Plan many;
    for (size_t i = 0; i < kMaxItems; ++i) CHECK(add(&many, "/usb/f", "/sd/Home", false, 1));
    CHECK(!add(&many, "/usb/f", "/sd/Home", false, 1) && many.tooMany);
}

TEST(copy_plan_space_check)
{
    Plan p;
    add(&p, "/usb/a", "/sd/Home", false, 1);  // a cluster
    CHECK_EQ(needs(p), (uint64_t)32768);
    add(&p, "/usb/b", "/sd/Home", false, 32769);
    add(&p, "/usb/d", "/sd/Home", true, 0);
    CHECK_EQ(needs(p), (uint64_t)32768 * 4);
    add(&p, "/usb/e", "/sd/Home", false, 0);
    CHECK_EQ(needs(p), (uint64_t)32768 * 4);
    add(&p, "/usb/big", "/sd/Home", false, 4294967295ull);  // no 32-bit wrap
    CHECK(needs(p) > 4294967295ull);
}

TEST(copy_plan_clash_rules)
{
    CHECK_EQ(s(otherName("notes.txt", 2)), std::string("notes (2).txt"));
    CHECK_EQ(s(otherName("a.tar.gz", 3)), std::string("a.tar (3).gz"));
    CHECK_EQ(s(otherName("Maps", 2)), std::string("Maps (2)"));
    CHECK_EQ(s(otherName(".profile", 2)), std::string(".profile (2)"));
}

TEST(copy_plan_refuses_app_data_target)
{
    CHECK(allowedTarget("/sd/Home/Maps"));
    CHECK(allowedTarget("/usb"));
    CHECK(allowedTarget("/usb/x/y"));
    for (const char *bad : {"/sd/5herbet", "/sd/5herbet/agenda", "/sd", "/sd/Homework", "/usbx", "/", "",
                            "/sd/Home/../5herbet", "/usb/../sd/5herbet", "/sd/Home/./a"})
        CHECK(!allowedTarget(bad));
    CHECK_EQ(s(folderFor("Velo.IMG", false)), std::string("/sd/Home/Maps"));
    CHECK_EQ(s(folderFor("a.jpg", false)), std::string("/sd/Home/Pictures"));
    CHECK_EQ(s(folderFor("a.xyz", false)), std::string("/sd/Home/Downloads"));
    CHECK_EQ(s(folderFor("Maps.img", true)), std::string("/sd/Home/Downloads"));
}

TEST(copy_plan_progress)
{
    char b[128];
    progressText(b, sizeof b, "map.img", true, 214ull << 20, 496ull << 20, 60000);
    CHECK_EQ(std::string(b), std::string("Copying map.img to the card - 214 MB of 496 MB, 1 min left"));
    progressText(b, sizeof b, "map.img", false, 0, 496ull << 20, 10);
    CHECK_EQ(std::string(b), std::string("Copying map.img to the USB drive - 0 KB of 496 MB"));
    progressText(b, sizeof b, "a", true, 90, 100, 9000);
    CHECK_EQ(std::string(b), std::string("Copying a to the card - 1 KB of 1 KB, 2 s left"));
    sizeText(2040109466ull, b, sizeof b);
    CHECK_EQ(std::string(b), std::string("1.8 GB"));
}
