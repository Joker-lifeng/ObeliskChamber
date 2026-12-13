// SPDX-License-Identifier: GPL-3.0-or-later
// Fire Emblem: Fortune's Weave, a debug probe for the Continue-load audio crash ([fefw] atk_rx_trace, off by default). The crash is a call
// to 0x0 on the sound thread (return address 0x2a8ce8): a started voice is mixed while its output receiver (voice +384, with the type at
// +392) is NULL. With [memory] unmapped_access = zero the vtable read through NULL returns 0 and the virtual call goes to 0 (on the console
// it would fault at that read). The probe is an entry hook on the voice's SetOutputReceiver (0x2a8b00: x0 = the voice, x1 = the receiver,
// x2 = the type; main.sites). Each call that sets NULL is logged with the thread, the voice, its started flag (+217) and dirty bits (+232)
// and the guest return addresses (x30, then two frames up through x29); the voice is then watched, and the next call that gives it a
// receiver is logged too. A crash report's x2 is voice +268, so the voice that crashed can be found among the logged ones.
// Nothing changes for the game: the hook always lets the function run.
#include <windows.h>

#include <atomic>
#include <cstdint>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"

namespace nxrt::games::ObeliskChamber {

namespace {

constexpr const char* kTag = "fefw.atkrx";
constexpr uint64_t kSetOutputReceiver = 0x2a8b00;   // MultiVoice::SetOutputReceiver(voice, receiver, type) (entry hook in main.sites)
constexpr int kMaxLines = 2000;                     // log lines in all; the probe then goes quiet (the hook stays and does nothing)
constexpr int kWatch = 64;                          // voices left with a NULL receiver, waiting for a non-NULL one

std::atomic<int> g_lines{0};
std::atomic<uint64_t> g_watch[kWatch];

// n bytes of guest memory; never faults (the probe runs on game threads during loads, when pages come and go).
bool peek(uint64_t addr, void* out, size_t n) {
    SIZE_T got = 0;
    return addr && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(addr)), out, n, &got) && got == n;
}

bool take_line() { return g_lines.fetch_add(1, std::memory_order_relaxed) < kMaxLines; }

int hook_set_receiver(::Ctx* c, uint64_t, void*) {
    const uint64_t voice = c->x[0], rx = c->x[1], type = c->x[2];
    if (rx == 0) {
        if (!take_line()) return 0;
        uint8_t started = 0xff;
        uint32_t dirty = 0xffffffffu;
        peek(voice + 217, &started, 1);
        peek(voice + 232, &dirty, 4);
        uint64_t fp = c->x[29], up1 = 0, up2 = 0, fp1 = 0;
        if (peek(fp + 8, &up1, 8) && peek(fp, &fp1, 8)) peek(fp1 + 8, &up2, 8);
        NXLOG_I(kTag, "voice 0x%llx receiver NULL (type %llu) started=%u dirty=0x%x, called from 0x%llx <- 0x%llx <- 0x%llx",
                static_cast<unsigned long long>(voice), static_cast<unsigned long long>(type), static_cast<unsigned>(started), dirty,
                static_cast<unsigned long long>(c->x[30]), static_cast<unsigned long long>(up1), static_cast<unsigned long long>(up2));
        for (auto& w : g_watch) {
            uint64_t z = 0;
            if (w.load(std::memory_order_relaxed) == voice) return 0;
            if (w.compare_exchange_strong(z, voice, std::memory_order_relaxed)) return 0;
        }
        return 0;
    }
    for (auto& w : g_watch) {
        uint64_t v = voice;
        if (w.load(std::memory_order_relaxed) != voice || !w.compare_exchange_strong(v, 0, std::memory_order_relaxed)) continue;
        if (take_line())
            NXLOG_I(kTag, "voice 0x%llx receiver 0x%llx (type %llu), called from 0x%llx", static_cast<unsigned long long>(voice),
                    static_cast<unsigned long long>(rx), static_cast<unsigned long long>(type), static_cast<unsigned long long>(c->x[30]));
        break;
    }
    return 0;
}

}  // namespace

void atkprobe_start(uint64_t base) {
    if (!config_get_bool("fefw", "atk_rx_trace", false)) return;
    if (hook_add_entry(base + kSetOutputReceiver, &hook_set_receiver))
        NXLOG_I(kTag, "[fefw] atk_rx_trace on: voices given a NULL audio output receiver are logged");
}

}  // namespace nxrt::games::ObeliskChamber
