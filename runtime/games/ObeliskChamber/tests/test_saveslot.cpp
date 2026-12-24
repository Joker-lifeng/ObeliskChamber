// SPDX-License-Identifier: GPL-3.0-or-later
// Save slots (ObeliskChamber_saveslot.cpp): where a Save goes when the slot picked cannot take it. Small folders made here; no game files.
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "ObeliskChamber_game.h"
#include "test_framework.h"

NXTEST_GROUP(fefw_saveslot)

namespace stdfs = std::filesystem;
using namespace nxrt::games::ObeliskChamber;

namespace {

struct TempDir {
    stdfs::path p;
    explicit TempDir(const char* tag) {
        p = stdfs::temp_directory_path() / (std::string("nxrt_slot_") + tag + "_" + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        stdfs::remove_all(p, ec);
        stdfs::create_directories(p, ec);
    }
    ~TempDir() {
        std::error_code ec;
        stdfs::remove_all(p, ec);
    }
};

void write_file(const stdfs::path& f, const std::string& text) {
    std::error_code ec;
    stdfs::create_directories(f.parent_path(), ec);
    std::ofstream(f, std::ios::binary | std::ios::trunc) << text;
}

std::string read_file(const stdfs::path& f) {
    std::ifstream in(f, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

// The New Slot row is the lowest free folder. When the save cannot move there, that folder still looks free: the save goes to the next
// free one, and the slot in use (which the player chose to keep) is not saved over (outside review, Dec 2026).
NXTEST(save_to_new_slot_that_fails_goes_to_the_next_free_slot) {
    TempDir t("newslot");
    write_file(t.p / "000" / "Auto", "slot 000");
    stdfs::create_directories(t.p / "001");                    // free (no Auto), the New Slot row
    // 001 cannot be set aside: its .bak folder holds a file another program keeps open without sharing, so it can't be cleared
    write_file(t.p / "001.bak" / "held", "x");
    HANDLE h = CreateFileW((t.p / "001.bak" / "held").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    const std::u8string root = t.p.u8string();
    const std::string landed = saveslot_save_to_for_tests(std::string(root.begin(), root.end()), "000", "001");
    CloseHandle(h);
    CHECK_EQ(landed, std::string("002"));
    CHECK_EQ(read_file(t.p / "002" / "Auto"), std::string("slot 000"));   // a copy of the save, which the game's write then updates
    CHECK(!stdfs::exists(t.p / "001" / "Auto"));
}

// A slot picked that takes the save: the save goes there.
NXTEST(save_to_picked_slot) {
    TempDir t("picked");
    write_file(t.p / "000" / "Auto", "slot 000");
    write_file(t.p / "001" / "Auto", "slot 001");
    const std::u8string root = t.p.u8string();
    CHECK_EQ(saveslot_save_to_for_tests(std::string(root.begin(), root.end()), "000", "001"), std::string("001"));
    CHECK_EQ(read_file(t.p / "001" / "Auto"), std::string("slot 000"));
    CHECK_EQ(read_file(t.p / "001.bak" / "Auto"), std::string("slot 001"));   // the slot saved over keeps its old save beside it
}

// Dedicated auto slot: manual Save snapshots the committed "auto" folder to the picked slot while keeping "auto" active,
// so subsequent auto-saves overwrite only "auto" and never clobber the manual checkpoint.
NXTEST(dedicated_auto_manual_save_keeps_auto_active) {
    TempDir t("ded_save");
    write_file(t.p / "auto" / "Auto", "story 1");
    write_file(t.p / "auto" / "hero.txt", "HeroA\n");
    write_file(t.p / "auto" / "note.txt", "auto note\n");
    write_file(t.p / "002" / "Auto", "old slot 002");
    const std::u8string root = t.p.u8string();
    std::string active;
    const std::string landed =
        saveslot_dedicated_save_for_tests(std::string(root.begin(), root.end()), "002", "story 2 start", &active);
    CHECK_EQ(landed, std::string("002"));
    CHECK_EQ(active, std::string("auto"));                                           // active stays "auto", not "002"
    CHECK_EQ(read_file(t.p / "auto" / "Auto"), std::string("story 2 start"));
    CHECK_EQ(read_file(t.p / "002" / "Auto"), std::string("story 2 start"));         // manual checkpoint captured
    CHECK_EQ(read_file(t.p / "002" / "hero.txt"), std::string("HeroA\n"));           // hero name preserved
    CHECK(!stdfs::exists(t.p / "002" / "note.txt"));                                 // note is per-slot, not copied
    CHECK_EQ(read_file(t.p / "002.bak" / "Auto"), std::string("old slot 002"));      // previous 002 backed up
}

// Dedicated auto slot: if the picked manual slot cannot be replaced (e.g. its .bak is locked), the snapshot falls back to the
// next free numbered slot while "auto" stays active.
NXTEST(dedicated_auto_save_fallback_to_next_free) {
    TempDir t("ded_fallback");
    write_file(t.p / "auto" / "Auto", "story 2");
    stdfs::create_directories(t.p / "000");
    write_file(t.p / "000.bak" / "held", "x");
    HANDLE h = CreateFileW((t.p / "000.bak" / "held").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    const std::u8string root = t.p.u8string();
    std::string active;
    const std::string landed = saveslot_dedicated_save_for_tests(std::string(root.begin(), root.end()), "000", "story 2 updated", &active);
    CloseHandle(h);
    CHECK_EQ(landed, std::string("001"));
    CHECK_EQ(active, std::string("auto"));
    CHECK_EQ(read_file(t.p / "001" / "Auto"), std::string("story 2 updated"));
    CHECK(!stdfs::exists(t.p / "000" / "Auto"));
}

// Dedicated auto slot: loading a manual slot clones it into "auto" (backing up the old "auto" to auto.bak) and leaves the manual
// slot untouched so subsequent auto-saves cannot overwrite it.
NXTEST(dedicated_auto_load_clones_without_modifying_manual_slot) {
    TempDir t("ded_load");
    write_file(t.p / "auto" / "Auto", "wrong choice autosave");
    write_file(t.p / "002" / "Auto", "story 2 start");
    write_file(t.p / "002" / "note.txt", "before branch\n");
    write_file(t.p / "002" / "hero.txt", "HeroB\n");
    const std::u8string root = t.p.u8string();
    std::string active;
    CHECK(saveslot_dedicated_load_for_tests(std::string(root.begin(), root.end()), "002", &active));
    CHECK_EQ(active, std::string("auto"));
    CHECK_EQ(read_file(t.p / "auto" / "Auto"), std::string("story 2 start"));
    CHECK_EQ(read_file(t.p / "auto" / "hero.txt"), std::string("HeroB\n"));
    CHECK(!stdfs::exists(t.p / "auto" / "note.txt"));
    CHECK_EQ(read_file(t.p / "auto.bak" / "Auto"), std::string("wrong choice autosave"));
    CHECK_EQ(read_file(t.p / "002" / "Auto"), std::string("story 2 start"));
    CHECK_EQ(read_file(t.p / "002" / "note.txt"), std::string("before branch\n"));
}

// Dedicated auto slot: first launch after upgrading seeds "auto" from the previous save_slot without touching the source slot.
NXTEST(dedicated_auto_upgrade_seeds_from_existing_slot) {
    TempDir t("ded_seed");
    write_file(t.p / "000" / "Auto", "slot 000");
    write_file(t.p / "002" / "Auto", "slot 002 latest");
    write_file(t.p / "002" / "note.txt", "my checkpoint\n");
    const std::u8string root = t.p.u8string();
    CHECK_EQ(saveslot_dedicated_seed_for_tests(std::string(root.begin(), root.end()), "002"), std::string("auto"));
    CHECK_EQ(read_file(t.p / "auto" / "Auto"), std::string("slot 002 latest"));
    CHECK(!stdfs::exists(t.p / "auto" / "note.txt"));
    CHECK_EQ(read_file(t.p / "002" / "Auto"), std::string("slot 002 latest"));
    CHECK_EQ(read_file(t.p / "002" / "note.txt"), std::string("my checkpoint\n"));
}

// Dedicated auto slot: backing out of New Game restores the stashed "auto" folder; writing a new save archives the old one.
NXTEST(dedicated_auto_newgame_stash_restore_and_archive) {
    TempDir t("ded_ng");
    write_file(t.p / "auto" / "Auto", "previous auto");
    const std::u8string root = t.p.u8string();
    CHECK(saveslot_dedicated_newgame_cancel_for_tests(std::string(root.begin(), root.end()), false));
    CHECK_EQ(read_file(t.p / "auto" / "Auto"), std::string("previous auto"));
    CHECK(!stdfs::exists(t.p / "auto.before_new"));
    CHECK(saveslot_dedicated_newgame_cancel_for_tests(std::string(root.begin(), root.end()), true));
    CHECK_EQ(read_file(t.p / "auto" / "Auto"), std::string("new game save"));
    CHECK_EQ(read_file(t.p / "auto.old-1" / "Auto"), std::string("previous auto"));
}

namespace {

void write_save_header(const stdfs::path& f, int route, int part, int chapter, int ph, int pm, int ps, int year, int month, int day, int hour,
                       int minute, int second) {
    std::string b(0x60, '\0');
    b[0] = static_cast<char>(0xdd);
    b[1] = static_cast<char>(0xbc);
    b[2] = static_cast<char>(0xef);
    b[3] = static_cast<char>(0xcd);
    b[0x28] = static_cast<char>(route);
    b[0x29] = static_cast<char>(part);
    b[0x2a] = static_cast<char>(chapter);
    b[0x54] = static_cast<char>(ph & 0xff);
    b[0x55] = static_cast<char>((ph >> 8) & 0xff);
    b[0x56] = static_cast<char>(pm);
    b[0x57] = static_cast<char>(ps);
    b[0x58] = static_cast<char>(year & 0xff);
    b[0x59] = static_cast<char>((year >> 8) & 0xff);
    b[0x5a] = static_cast<char>(month);
    b[0x5b] = static_cast<char>(day);
    b[0x5c] = static_cast<char>(hour);
    b[0x5d] = static_cast<char>(minute);
    b[0x5e] = static_cast<char>(second);
    write_file(f, b);
}

}  // namespace

// Both Save and Load lists pin "auto" first (when dedicated_auto_slot is on) and sort manual slots newest-first by header timestamp
// (including seconds), then play time, then slot number.
NXTEST(list_order_newest_first_with_auto_pinned) {
    TempDir t("sort_newest");
    write_save_header(t.p / "auto" / "Auto", 1, 1, 4, 8, 45, 18, 2026, 12, 24, 23, 43, 10);
    write_save_header(t.p / "000" / "Auto", 1, 1, 4, 7, 56, 2, 2026, 12, 24, 22, 10, 5);
    write_save_header(t.p / "001" / "Auto", 1, 1, 3, 6, 55, 6, 2026, 12, 24, 21, 5, 0);
    write_save_header(t.p / "002" / "Auto", 1, 1, 4, 8, 45, 18, 2026, 12, 24, 23, 43, 25);
    write_save_header(t.p / "003" / "Auto", 1, 1, 4, 7, 56, 39, 2026, 12, 24, 22, 10, 30);
    // Same second tie-breaker: play time descending (005 beats 004).
    write_save_header(t.p / "004" / "Auto", 1, 1, 4, 7, 0, 0, 2026, 12, 24, 22, 0, 0);
    write_save_header(t.p / "005" / "Auto", 1, 1, 4, 7, 5, 0, 2026, 12, 24, 22, 0, 0);
    const std::u8string root = t.p.u8string();
    const std::string r(root.begin(), root.end());
    CHECK_EQ(saveslot_list_order_for_tests(r, true), std::string("auto,002,003,000,005,004,001"));
    CHECK_EQ(saveslot_list_order_for_tests(r, false), std::string("002,003,000,005,004,001"));
}

// Row value includes chapter, play time, and zero-padded saved date/time separated by a middle dot.
NXTEST(describe_includes_saved_datetime) {
    TempDir t("desc_dt");
    write_save_header(t.p / "002" / "Auto", 1, 1, 4, 8, 45, 18, 2026, 12, 24, 23, 5, 9);
    const std::u8string root = t.p.u8string();
    CHECK_EQ(saveslot_describe_for_tests(std::string(root.begin(), root.end()), "002"), std::string("Ch. 1-4  8:45:18  \xC2\xB7  12/24 23:05"));
}
