// SPDX-License-Identifier: GPL-3.0-or-later
// Entry patches (include/nxrt/entry_patch.h): a function compiled with a 5-byte entry no-op runs its replacement after the patch,
// through a direct jump or a far one; one without the no-op is refused.
#include "test_framework.h"

#include "nxrt/dispatch.h"
#include "nxrt/entry_patch.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

NXTEST_GROUP(entry_patch)

namespace {

#if defined(__clang__)
#define NX_PATCHABLE __attribute__((patchable_function_entry(5), noinline))
#else
#define NX_PATCHABLE __declspec(noinline)
#endif

extern "C" NX_PATCHABLE void entry_patch_orig(::Ctx* c) { c->x[0] = 1; }
extern "C" NX_PATCHABLE void entry_patch_orig2(::Ctx* c) { c->x[0] = 2; }
extern "C" __declspec(noinline) void entry_patch_plain(::Ctx* c) { c->x[0] = 3; }
extern "C" __declspec(noinline) void entry_patch_new(::Ctx* c) { c->x[0] = 42; }

using Fn = void (*)(::Ctx*);
Fn volatile g_orig = entry_patch_orig;    // through a pointer, so the call is not resolved at compile time
Fn volatile g_orig2 = entry_patch_orig2;
Fn volatile g_plain = entry_patch_plain;

}  // namespace

NXTEST(nop_bytes) {
#if defined(__clang__)
    CHECK(std::memcmp(reinterpret_cast<const void*>(entry_patch_orig), nxrt::kEntryNop, 5) == 0);
#endif
    CHECK(!nxrt::entry_patchable(reinterpret_cast<const void*>(entry_patch_new)) ||
          std::memcmp(reinterpret_cast<const void*>(entry_patch_new), nxrt::kEntryNop, 5) != 0);
}

#if defined(_WIN32) && defined(__clang__)
NXTEST(direct_and_registered) {
    ::Ctx c{};
    g_orig(&c);
    CHECK_EQ(c.x[0], uint64_t(1));
    const uint64_t guest = 0x7100F00000ull;
    nxrt::fn_register(guest, entry_patch_orig);
    nxrt::EntryPatch p{guest, entry_patch_new};
    std::string why;
    CHECK_EQ(nxrt::entry_patch_apply(&p, 1, &why), size_t(1));
    CHECK(why.empty());
    g_orig(&c);
    CHECK_EQ(c.x[0], uint64_t(42));
    CHECK(nxrt::fn_lookup(guest) == entry_patch_orig);   // indirect calls go through the patched original
    c.x[0] = 0;
    nxrt::fn_lookup(guest)(&c);
    CHECK_EQ(c.x[0], uint64_t(42));
    CHECK(nxrt::entry_patchable(reinterpret_cast<const void*>(entry_patch_orig)));   // a later patch set may replace the jump
}

NXTEST(far_target) {
    // a copy of entry_patch_new's code far_page from the exe: a page allocated high in the address space
    void* far_page = VirtualAlloc(reinterpret_cast<void*>(0x7FF000000000ull), 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!far_page) far_page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    CHECK(far_page != nullptr);
    if (!far_page) return;
    // mov qword ptr [rcx + offsetof(Ctx, x)], 7 ; ret
    const uint32_t off = static_cast<uint32_t>(offsetof(::Ctx, x));
    uint8_t code[12] = {0x48, 0xC7, 0x81};
    std::memcpy(code + 3, &off, 4);
    const uint32_t seven = 7;
    std::memcpy(code + 7, &seven, 4);
    code[11] = 0xC3;
    std::memcpy(far_page, code, sizeof(code));
    CHECK(nxrt::entry_patch_host(reinterpret_cast<void*>(entry_patch_orig2), far_page));
    ::Ctx c{};
    g_orig2(&c);
    CHECK_EQ(c.x[0], uint64_t(7));
}

NXTEST(refuses_without_nop) {
    const uint64_t guest = 0x7100F00100ull;
    nxrt::fn_register(guest, entry_patch_plain);
    nxrt::EntryPatch p{guest, entry_patch_new};
    std::string why;
    CHECK_EQ(nxrt::entry_patch_apply(&p, 1, &why), size_t(0));
    CHECK(why.find("patch_entry") != std::string::npos);
    ::Ctx c{};
    g_plain(&c);
    CHECK_EQ(c.x[0], uint64_t(3));
    nxrt::EntryPatch q{0x7100F00200ull, entry_patch_new};
    CHECK_EQ(nxrt::entry_patch_apply(&q, 1, &why), size_t(0));
}

extern "C" NX_PATCHABLE void entry_patch_orig3(::Ctx* c) { c->x[0] = 5; }
Fn volatile g_orig3 = entry_patch_orig3;

NXTEST(all_or_nothing) {
    const uint64_t good = 0x7100F00300ull, bad = 0x7100F00400ull;
    nxrt::fn_register(good, entry_patch_orig3);
    nxrt::fn_register(bad, entry_patch_plain);
    const nxrt::EntryPatch ps[2] = {{good, entry_patch_new}, {bad, entry_patch_new}};
    std::string why;
    CHECK_EQ(nxrt::entry_patch_apply(ps, 2, &why), size_t(0));
    ::Ctx c{};
    g_orig3(&c);
    CHECK_EQ(c.x[0], uint64_t(5));       // the patchable one was left alone too
}
#endif
