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

// Whether host code at `code` starts with kEntryNop (a build with patch_entry), or with a jump entry_patch_host wrote there.
bool entry_patchable(const void* code);

// Redirects each patch's function: its entry no-op (or a jump an earlier call wrote there) becomes a jump to `fn`. Indirect calls
// reach `fn` through that jump (the function table keeps the original). All or nothing: if any function is not registered or has
// no entry no-op (a build without patch_entry, a native routine), nothing is written and each is named in *problems (one line
// each). Returns how many were redirected. Not thread safe: call before guest threads start.
size_t entry_patch_apply(const EntryPatch* patches, size_t count, std::string* problems = nullptr);

// Redirect host function `from` (which must be entry_patchable) to `to`. Also the test hook.
bool entry_patch_host(void* from, const void* to);

}  // namespace nxrt
