// SPDX-License-Identifier: GPL-3.0-or-later
// Entry patches (include/nxrt/entry_patch.h): a lifted function's 5-byte entry no-op becomes `jmp rel32` to its new copy, or to a
// 14-byte `jmp [rip+0]; .quad target` placed within 2 GiB of it when the copy is further away (a DLL can load anywhere).
#include "nxrt/entry_patch.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "nxrt/dispatch.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace nxrt {

const uint8_t kEntryNop[5] = {0x0F, 0x1F, 0x44, 0x00, 0x08};

namespace {

constexpr size_t kFarJump = 14;                 // FF 25 00000000 + 8-byte target
constexpr int64_t kReach = 0x7FFF0000;          // what a rel32 reaches, with room for the instruction's own length

bool in_reach(uintptr_t from_next, uintptr_t to) {
    int64_t d = static_cast<int64_t>(to) - static_cast<int64_t>(from_next);
    return d > -kReach && d < kReach;
}

// Blocks of far jumps, each within reach of the code that uses it.
struct Block {
    uint8_t* base = nullptr;
    size_t used = 0, size = 0;
};
std::vector<Block> g_blocks;
std::mutex g_lock;

#ifdef _WIN32
uint8_t* alloc_near(uintptr_t at, size_t size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    const uintptr_t lo = at > static_cast<uintptr_t>(kReach) ? at - kReach + gran : gran;
    const uintptr_t hi = at + kReach - size - gran;
    // walk outwards from the code, one free region at a time
    for (uintptr_t step = 0; step < static_cast<uintptr_t>(kReach); step += gran) {
        for (int side = 0; side < 2; ++side) {
            uintptr_t want = side ? at + step : at - step;
            if (want < lo || want > hi) continue;
            want &= ~(gran - 1);
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery(reinterpret_cast<void*>(want), &mbi, sizeof(mbi)) || mbi.State != MEM_FREE) continue;
            void* p = VirtualAlloc(reinterpret_cast<void*>(want), size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (p) return static_cast<uint8_t*>(p);
        }
    }
    return nullptr;
}

bool write_code(void* at, const void* bytes, size_t n) {
    DWORD old = 0;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(at, bytes, n);
    DWORD ignored = 0;
    VirtualProtect(at, n, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}
#else
uint8_t* alloc_near(uintptr_t, size_t) { return nullptr; }
bool write_code(void*, const void*, size_t) { return false; }
#endif

// A far jump to `to` that a rel32 at `from_next` reaches, or nullptr.
uint8_t* far_jump(uintptr_t from_next, const void* to) {
    Block* b = nullptr;
    for (Block& x : g_blocks) {
        if (x.used + kFarJump <= x.size && in_reach(from_next, reinterpret_cast<uintptr_t>(x.base + x.used))) {
            b = &x;
            break;
        }
    }
    if (!b) {
        const size_t size = 64 * 1024;
        uint8_t* p = alloc_near(from_next, size);
        if (!p) return nullptr;
        g_blocks.push_back(Block{p, 0, size});
        b = &g_blocks.back();
    }
    uint8_t* j = b->base + b->used;
    const uint8_t head[6] = {0xFF, 0x25, 0, 0, 0, 0};
    std::memcpy(j, head, 6);
    const uint64_t target = reinterpret_cast<uint64_t>(to);
    std::memcpy(j + 6, &target, 8);
    b->used += kFarJump;
    return j;
}

}  // namespace

bool entry_patchable(const void* code) {
    const uint8_t* p = static_cast<const uint8_t*>(code);
    return p && (std::memcmp(p, kEntryNop, 5) == 0 || p[0] == 0xE9);
}

bool entry_patch_host(void* from, const void* to) {
    if (!from || !to || !entry_patchable(from)) return false;
    std::lock_guard<std::mutex> lk(g_lock);
    const uintptr_t next = reinterpret_cast<uintptr_t>(from) + 5;
    uintptr_t dest = reinterpret_cast<uintptr_t>(to);
    if (!in_reach(next, dest)) {
        uint8_t* j = far_jump(next, to);
        if (!j) return false;
        dest = reinterpret_cast<uintptr_t>(j);
    }
    uint8_t jmp[5] = {0xE9};
    const int32_t rel = static_cast<int32_t>(static_cast<int64_t>(dest) - static_cast<int64_t>(next));
    std::memcpy(jmp + 1, &rel, 4);
    return write_code(from, jmp, 5);
}

size_t entry_patch_apply(const EntryPatch* patches, size_t count, std::string* problems) {
    size_t done = 0;
    for (size_t i = 0; i < count; ++i) {
        const EntryPatch& p = patches[i];
        char line[160];
        GuestFn old = fn_lookup(p.guest);
        if (!old || !p.fn) {
            std::snprintf(line, sizeof(line), "0x%llx: no lifted function there\n", static_cast<unsigned long long>(p.guest));
        } else if (!entry_patchable(reinterpret_cast<const void*>(old))) {
            std::snprintf(line, sizeof(line), "0x%llx: built without patch_entry (no entry no-op)\n",
                          static_cast<unsigned long long>(p.guest));
        } else if (!entry_patch_host(reinterpret_cast<void*>(old), reinterpret_cast<const void*>(p.fn))) {
            std::snprintf(line, sizeof(line), "0x%llx: the jump could not be written\n", static_cast<unsigned long long>(p.guest));
        } else {
            fn_register(p.guest, p.fn);
            ++done;
            continue;
        }
        if (problems) *problems += line;
    }
    return done;
}

}  // namespace nxrt
