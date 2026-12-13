// SPDX-License-Identifier: GPL-3.0-or-later
// [audio] positional: the per-voice table of 3D sound positions the game side reports, and the renderer's debug check of it
// (positional.h).
#include "positional.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>

#include "audio_log.h"
#include "nxrt/config.h"

namespace nxrt::audio_native::positional {
namespace {

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// One voice's latest report behind a sequence count: odd while a writer fills it. A writer takes the slot by moving the count from even to
// odd (so two reporting threads never interleave), a reader keeps what it read only when the count was even and unchanged around it.
struct Slot {
    std::atomic<uint32_t> seq{0};
    std::atomic<uint32_t> node_id{0};
    std::atomic<float> x{0}, y{0}, z{0};
    std::atomic<int64_t> ms{0};
};
std::array<Slot, kMaxVoices> g_slots;

bool read_on() {
    const bool v = nxrt::config_get_bool("audio", "positional", false);
    if (v) AN_LOG_I("audio", "[audio] positional = 1: 3D sound voices reported (debug line every 2 s)");
    return v;
}

}  // namespace

bool enabled() {
    static const bool on = read_on();
    return on;
}

bool get(uint32_t id, Report& out) {
    if (id >= kMaxVoices) return false;
    const Slot& s = g_slots[id];
    const uint32_t a = s.seq.load(std::memory_order_acquire);
    if (a == 0 || (a & 1)) return false;
    out.node_id = s.node_id.load(std::memory_order_relaxed);
    out.x = s.x.load(std::memory_order_relaxed);
    out.y = s.y.load(std::memory_order_relaxed);
    out.z = s.z.load(std::memory_order_relaxed);
    const int64_t ms = s.ms.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (s.seq.load(std::memory_order_relaxed) != a) return false;
    out.age_ms = now_ms() - ms;
    return true;
}

void log_status(VoiceContext& voices, int64_t& next_ms) {
    const int64_t now = now_ms();
    if (now < next_ms) return;
    next_ms = now + 2000;
    unsigned in_use = 0, reported = 0, matched = 0, stale = 0, shown = 0;
    char samples[3][256] = {};
    for (uint32_t i = 0; i < voices.GetCount(); i++) {
        VoiceInfo& v = voices.GetState(static_cast<int32_t>(i));
        if (!v.InUse) continue;
        in_use++;
        Report r;
        if (v.Id < 0 || !get(static_cast<uint32_t>(v.Id), r) || r.age_ms > 1000) continue;   // a 3D report from the last second
        reported++;
        if (r.node_id != static_cast<uint32_t>(v.NodeId)) {
            stale++;
            continue;
        }
        if (v.PlayState != ar::server::PlayState::Started) continue;
        matched++;
        if (shown < 3) {
            char mix[160] = "splitter";
            if (v.SplitterId == ar::Constants::UnusedSplitterId && v.ChannelsCount >= 1) {
                const auto& m = voices.GetChannelResource(v.ChannelResourceIds[0]).Mix;
                std::snprintf(mix, sizeof mix, "mix %.3f %.3f %.3f %.3f %.3f %.3f", m[0], m[1], m[2], m[3], m[4], m[5]);
            }
            std::snprintf(samples[shown], sizeof samples[shown], " | id %d (%.1f, %.1f, %.1f) age %lld ms dest %d %s", v.Id, r.x, r.y,
                          r.z, static_cast<long long>(r.age_ms), v.MixId, mix);
            shown++;
        }
    }
    AN_LOG_I("audio", "positional: voices in use %u, with a 3D report %u: matched and playing %u, stale (node id differs) %u%s%s%s", in_use,
             reported, matched, stale, samples[0], samples[1], samples[2]);
}

}  // namespace nxrt::audio_native::positional

extern "C" int nx_audio_pos3d_on(void) { return nxrt::audio_native::positional::enabled() ? 1 : 0; }

extern "C" void nx_audio_pos3d_put(uint32_t id, uint32_t node_id, float x, float y, float z) {
    using namespace nxrt::audio_native::positional;
    if (id >= kMaxVoices) return;
    Slot& s = g_slots[id];
    uint32_t a = s.seq.load(std::memory_order_relaxed);
    if ((a & 1) || !s.seq.compare_exchange_strong(a, a + 1, std::memory_order_acquire)) return;   // another writer: skip this report
    std::atomic_thread_fence(std::memory_order_release);   // the odd count is seen before any field changes
    s.node_id.store(node_id, std::memory_order_relaxed);
    s.x.store(x, std::memory_order_relaxed);
    s.y.store(y, std::memory_order_relaxed);
    s.z.store(z, std::memory_order_relaxed);
    s.ms.store(now_ms(), std::memory_order_relaxed);
    s.seq.store(a + 2, std::memory_order_release);
}
