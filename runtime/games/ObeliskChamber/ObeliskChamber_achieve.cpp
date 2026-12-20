// SPDX-License-Identifier: GPL-3.0-or-later
// Fire Emblem: Fortune's Weave: achievements in RecompLauncher ([fefw] achievements, default on).
//
// Uses Recomp Achievements by Ripalda (github.com/elripalda/RecompAchievements, runtime/third_party/recomp_achievements; its own license,
// which lets open-source games use it under their own licence; rcheevos and cJSON inside it are MIT). The library talks to RecompLauncher
// over the pipe named in RL_SESSION, which RecompLauncher sets when it starts the game (through our launcher's --play). Started any other
// way, every call returns at once and nothing is sent. RL_ACH_TEST=<list.json> runs the library's Test Mode instead: every event is written
// to rl_achievements_test.log with its achievement's title.
//
// The runtime only sends event names; the list on RecompLauncher's side maps them to achievements, points and titles. This file sends the
// story events, read from the save's own files (the slot in use, ObeliskChamber_saveslot.cpp), so it needs no game addresses:
//   Chapter_<route>_<part>_<chapter>    the game writes one per chapter it saves in (Chapter_Kai_1_6: Cai's path, Part 1, chapter 6)
//   part1_start                         a Part 1 chapter file of any of the four lords' routes
//   part1_clear_<lord>                  a chapter file of that lord's route in Part 2 or later (the first one marks the end of their Part 1)
//   part2_start, part3_start            a chapter file of Part 2 / Part 3
//   all_paths                           part1_clear_ of all four lords
//   hours_100                           Auto's header says 100 hours or more
// Route codes (the game's own short names, as the save's file names use them): Kai = Cai, Dit = Dietrich, Seo = Theodora, Led = Leda.
// Ism (the hero) is the prologue's. The now-playing line comes from the newest chapter file and Auto's play time.
//
// When the slot in use changes (the first look at the save, a Load, Continue on another slot, New Game), what that slot already holds is
// sent as "earlier" after rl_ach_save_loaded: RecompLauncher keeps those, never as Ranked. After that, a chapter file that appears while
// playing is sent live. The files are looked at only after the game writes to its save (a few seconds later, when the journalled save has
// committed them, and again later), never every frame. Needs [fefw] save_slots (default on): without it the save folder is not known here
// and only the library itself runs.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "ObeliskChamber_game.h"

#include "nxrt/config.h"
#include "nxrt/log.h"

#include "rl_achievements.h"

namespace nxrt::games::ObeliskChamber {

namespace {
namespace stdfs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr const char* kTag = "fefw.achieve";
constexpr auto kLookAfter = std::chrono::seconds(3);      // after a write: the commit renames the files into the folder
constexpr auto kLookAgain = std::chrono::seconds(20);     // and once more, for a commit that came late

struct Lord {
    const char* code;   // in the save's file names
    const char* key;    // in the event names
    const char* name;   // in the now-playing line
};
constexpr Lord kLords[] = {{"Kai", "cai", "Cai"}, {"Dit", "dietrich", "Dietrich"}, {"Seo", "theodora", "Theodora"}, {"Led", "leda", "Leda"}};

bool g_on = false;
bool g_noted_no_dir = false;
std::string g_dir;                       // the slot folder the events so far came from
std::set<std::string> g_sent;            // events sent this session (earlier or live)
uint64_t g_writes_seen = 0;
Clock::time_point g_look_at{}, g_look_again_at{};
bool g_look = false, g_look_again = false;

struct Chapter {
    std::string code;
    int part = 0, chapter = 0;
    stdfs::file_time_type when{};
};

// "Chapter_Kai_1_6" -> Kai, 1, 6
bool parse_chapter(const std::string& name, Chapter* out) {
    char code[16] = {};
    int part = 0, chapter = 0;
    char tail = 0;
    if (std::sscanf(name.c_str(), "Chapter_%15[A-Za-z]_%d_%d%c", code, &part, &chapter, &tail) != 3) return false;
    out->code = code, out->part = part, out->chapter = chapter;
    return true;
}

const Lord* lord_of(const std::string& code) {
    for (const Lord& l : kLords)
        if (code == l.code) return &l;
    return nullptr;
}

std::string utf8(const stdfs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

// The events a slot's files show, and the now-playing line.
std::set<std::string> events_of(const std::string& dir, std::string* presence) {
    std::set<std::string> ev;
    std::error_code ec;
    const stdfs::path root(std::u8string(dir.begin(), dir.end()));
    std::vector<Chapter> chapters;
    for (stdfs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = utf8(it->path().filename());
        Chapter c;
        if (!parse_chapter(name, &c)) continue;
        c.when = it->last_write_time(ec);
        chapters.push_back(c);
    }
    bool cleared[4] = {};
    for (const Chapter& c : chapters) {
        const Lord* l = lord_of(c.code);
        if (c.part == 2) ev.insert("part2_start");
        if (c.part == 3) ev.insert("part3_start");
        if (!l) continue;
        if (c.part == 1) ev.insert("part1_start");
        if (c.part >= 2) {
            ev.insert(std::string("part1_clear_") + l->key);
            cleared[l - kLords] = true;
        }
    }
    if (std::all_of(std::begin(cleared), std::end(cleared), [](bool b) { return b; })) ev.insert("all_paths");

    SaveHeader auto_h;
    const bool have_auto = saveslot_header(utf8(root / "Auto"), &auto_h);
    if (have_auto && auto_h.hours >= 100) ev.insert("hours_100");

    if (presence) {
        presence->clear();
        const auto newest = std::max_element(chapters.begin(), chapters.end(), [](const Chapter& a, const Chapter& b) { return a.when < b.when; });
        if (newest != chapters.end()) {
            char buf[96];
            const Lord* l = lord_of(newest->code);
            if (newest->part == 0) std::snprintf(buf, sizeof buf, "Prologue");
            else if (l) std::snprintf(buf, sizeof buf, "%s's path, Part %d chapter %d", l->name, newest->part, newest->chapter);
            else std::snprintf(buf, sizeof buf, "Part %d chapter %d", newest->part, newest->chapter);
            *presence = buf;
            if (have_auto) {
                std::snprintf(buf, sizeof buf, ", %d:%02d played", auto_h.hours, auto_h.minutes);
                *presence += buf;
            }
        }
    }
    return ev;
}

void send(const std::string& name, bool earlier) {
    if (!g_sent.insert(name).second) return;
    if (earlier) rl_ach_event_earlier(name.c_str());
    else rl_ach_event(name.c_str());
    NXLOG_I(kTag, "achievement event %s%s", name.c_str(), earlier ? " (already in the save)" : "");
}

void look(bool baseline) {
    std::string presence;
    const std::set<std::string> ev = events_of(g_dir, &presence);
    if (baseline) rl_ach_save_loaded();
    for (const std::string& e : ev) send(e, baseline);
    if (!presence.empty()) rl_ach_presence(presence.c_str());
}
}  // namespace

void achieve_install() {
    g_on = config_get_bool("fefw", "achievements", true);
    if (!g_on) return;
    rl_ach_set_info("obeliskchamber", nullptr);
    const int connected = rl_ach_init("", nullptr, nullptr);
    NXLOG_I(kTag, "achievements: %s ([fefw] achievements)", connected ? "connected to RecompLauncher" : "on; RecompLauncher did not start this game, so nothing is sent");
}

void achieve_frame() {
    if (!g_on) return;
    rl_ach_frame();
    const std::string dir = saveslot_dir();
    if (dir.empty()) {
        if (!g_noted_no_dir && !config_get_bool("fefw", "save_slots", true)) {
            g_noted_no_dir = true;
            NXLOG_I(kTag, "achievements: story events need [fefw] save_slots");
        }
        return;
    }
    const Clock::time_point now = Clock::now();
    if (dir != g_dir) {      // another slot, or the first look: what it holds was earned before
        g_dir = dir;
        g_writes_seen = saveslot_writes();
        g_look = g_look_again = false;
        look(true);
        return;
    }
    const uint64_t w = saveslot_writes();
    if (w != g_writes_seen) {
        g_writes_seen = w;
        g_look = g_look_again = true;
        g_look_at = now + kLookAfter, g_look_again_at = now + kLookAgain;
    }
    if (g_look && now >= g_look_at) {
        g_look = false;
        look(false);
    }
    if (g_look_again && now >= g_look_again_at) {
        g_look_again = false;
        look(false);
    }
}

void achieve_remove() {
    if (!g_on) return;
    rl_ach_shutdown();
    g_on = false;
}

}  // namespace nxrt::games::ObeliskChamber
