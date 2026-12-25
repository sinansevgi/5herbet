// hb_listen music: what plays, the order, titles, times, folders.

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "harness.h"
#include "hb_music.h"

using namespace hb::listen::music;

TEST(music_playable)
{
    CHECK(playable("01 Song.mp3"));
    CHECK(playable("LOUD.MP3"));
    CHECK(playable("memo.Wav"));
    CHECK(!playable(".hidden.mp3"));
    CHECK(!playable("cover.jpg"));
    CHECK(!playable("song.m4a"));  // AAC comes later
    CHECK(!playable(".mp3"));
    CHECK(!playable("mp3"));
    // .mid only when the Unit Synth is on (docs/units/synth.md §4).
    CHECK(!playable("Song.mid"));
}

TEST(music_natural_order)
{
    std::vector<std::string> v = {"10 Outro.mp3", "2 Intro.mp3", "01 Start.mp3", "Disc 10", "disc 2",
                                  "b.mp3",        "A.mp3",       "a.mp3",        "track", "track 1"};
    std::sort(v.begin(), v.end(), [](const std::string &a, const std::string &b) {
        return naturalCompare(a.c_str(), b.c_str()) < 0;
    });
    const char *want[] = {"01 Start.mp3", "2 Intro.mp3", "10 Outro.mp3", "A.mp3", "a.mp3",
                          "b.mp3",        "disc 2",      "Disc 10",      "track", "track 1"};
    for (size_t i = 0; i < v.size(); ++i) CHECK_EQ(v[i], std::string(want[i]));
    CHECK_EQ(naturalCompare("x", "x"), 0);
    CHECK(naturalCompare("007", "7") < 0);  // equal numbers: the bytes decide ('0' < '7'), so the order is total
    CHECK(naturalCompare("7", "007") > 0);
}

TEST(music_title_and_time)
{
    char t[64];
    title("01 Song.mp3", t, sizeof t);
    CHECK_EQ(std::string(t), "01 Song");
    title("no extension", t, sizeof t);
    CHECK_EQ(std::string(t), "no extension");
    title("a.b.wav", t, sizeof t);
    CHECK_EQ(std::string(t), "a.b");
    formatTime(245000, false, t, sizeof t);
    CHECK_EQ(std::string(t), "4:05");
    formatTime(3723000, false, t, sizeof t);
    CHECK_EQ(std::string(t), "1:02:03");
    formatTime(245999, true, t, sizeof t);
    CHECK_EQ(std::string(t), "~4:05");
    formatTime(0, true, t, sizeof t);
    CHECK_EQ(std::string(t), "--:--");
    formatTime(0, false, t, sizeof t);
    CHECK_EQ(std::string(t), "0:00");
}

TEST(music_parent)
{
    char p[64];
    const char *root = "/sd/Home/Music";
    CHECK(parent("/sd/Home/Music/Albums/X", root, p, sizeof p));
    CHECK_EQ(std::string(p), "/sd/Home/Music/Albums");
    CHECK(parent("/sd/Home/Music/Albums", root, p, sizeof p));
    CHECK_EQ(std::string(p), root);
    CHECK(!parent(root, root, p, sizeof p));
    CHECK(!parent("/sd/Home/MusicBox/x", root, p, sizeof p));
    CHECK(!parent("/sd/Home", root, p, sizeof p));
}
