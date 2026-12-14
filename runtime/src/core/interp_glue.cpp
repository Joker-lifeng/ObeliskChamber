// SPDX-License-Identifier: GPL-3.0-or-later
// [mods] interp_fallback: guest code with no lifted function runs in the guest interpreter (core/interp/interp.h) instead of
// stopping the game. dispatch_call asks interp_fallback() before it traps on an address that is not a known function.
//
// Only addresses inside a loaded module's image are run (a mod's code: a return point of a call it makes by hand, a routine of a
// table, code it placed in .data or after a module's text). Anything else (a freed object's vtable, address 0) still traps as
// before. Each address the interpreter is entered at is logged once, so a mod's log shows which of its code was not lifted.
#include "core/interp/interp.h"

#include <mutex>
#include <unordered_set>

#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/module.h"

namespace nxrt {
namespace {

bool known(uint64_t addr) { return fn_lookup(addr) != nullptr || hle_is_thunk(addr); }

bool readable(uint64_t addr) { return module_at(addr) != nullptr; }

void fail(const char* what, uint64_t pc, uint32_t word) {
    if (word)
        NXLOG_E("interp", "%s: 0x%08x at 0x%llx", what, word, static_cast<unsigned long long>(pc));
    trap(what, pc);
}

void entered(uint64_t addr) {
    static std::mutex lock;
    static std::unordered_set<uint64_t> seen;
    std::lock_guard<std::mutex> lk(lock);
    if (seen.size() < 4096 && seen.insert(addr).second) {
        const Module* m = module_at(addr);
        NXLOG_W("interp", "running guest code at 0x%llx (%s+0x%llx) in the interpreter: no lifted function starts there",
                static_cast<unsigned long long>(addr), m ? m->name().c_str() : "?",
                static_cast<unsigned long long>(m ? addr - m->base() : 0));
    }
}

const nxi::Host kHost = {known, dispatch_call, readable, fail, entered};

}  // namespace

bool interp_fallback(::Ctx* c, uint64_t addr) {
    static const bool on = config_get_bool("mods", "interp_fallback", true);
    if (!on || !readable(addr)) return false;
    nxi::run(c, addr, kHost);
    return true;
}

}  // namespace nxrt
