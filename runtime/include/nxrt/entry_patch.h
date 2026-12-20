// SPDX-License-Identifier: GPL-3.0-or-later
// Entry patches: send calls of a lifted function to a new copy of it (a mod patch build's DLL) by overwriting the 5-byte no-op that
// a build with build_options.json "patch_entry" puts at every lifted function's start (-fpatchable-function-entry=5) with a jump.
// Done once at launch, before any guest thread runs: no check on any call afterwards. The technique is Windows hotpatching's and
// Linux ftrace's; the jump to a far DLL goes through a 14-byte absolute jump placed within 2 GiB of the patched code (as hook
// libraries such as MinHook place theirs; the idea only, none of their code).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "nxrt/abi.h"

namespace nxrt {

struct EntryPatch {
    uint64_t guest;   // the lifted function's guest address (as registered by its module's function table)
    GuestFn fn;       // its new copy
};

// The bytes -fpatchable-function-entry=5 puts at a function's start (clang/LLVM on x86-64: `nopl 0x8(%rax,%rax)`).
extern const uint8_t kEntryNop[5];

// Whether host code at `code` starts with kEntryNop (a build with patch_entry), or already with an entry jump (patched before).
bool entry_patchable(const void* code);

// Redirects each patch's function: its entry no-op becomes a jump to `fn`, and `fn` is registered for indirect calls (fn_register).
// A function that is not registered, or whose code has no entry no-op, is left alone and named in *problems (one line each).
// Returns how many were redirected. Not thread safe: call before guest threads start.
size_t entry_patch_apply(const EntryPatch* patches, size_t count, std::string* problems = nullptr);

// Test hook: redirect host function `from` (which must start with kEntryNop or an earlier entry jump) to `to`.
bool entry_patch_host(void* from, const void* to);

}  // namespace nxrt
