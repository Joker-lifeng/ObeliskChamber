// SPDX-License-Identifier: GPL-3.0-or-later
// [audio] positional (off by default; first stage of positional audio): where each 3D sound's renderer voices are. The game side
// (game-build/fefw/src/fefw_hle.cpp, after nn::atk's per-frame sound update) reports, for each voice of a 3D sound, its nn::audio voice id
// (the slot our updater reads it into), the voice's node id and the sound's position in the listener's space, through the two exports
// below. This file keeps the latest report per voice id; the renderer matches it against the voice's NodeId, which the game changes each
// time it acquires a voice slot, so a report left from an earlier sound in the same slot is told apart. For now only a debug log uses it
// (log_status: every 2 s, how many playing voices have a matching report); the game's audio is unchanged.
#pragma once
#include <cstdint>

#include "state.h"

extern "C" {
int nx_audio_pos3d_on(void);                                                        // [audio] positional, read once
void nx_audio_pos3d_put(uint32_t id, uint32_t node_id, float x, float y, float z);  // a voice's latest position (ids >= kMaxVoices dropped)
}

namespace nxrt::audio_native::positional {

inline constexpr uint32_t kMaxVoices = 1024;

struct Report {
    uint32_t node_id;
    float x, y, z;       // listener space: x right, y up, -z ahead
    int64_t age_ms;      // since the game reported it
};

bool enabled();
bool get(uint32_t id, Report& out);       // false: never reported, or being written at this moment
void log_status(VoiceContext& voices, int64_t& next_ms);   // with the switch on: the 2 s debug line (inside a session's update; next_ms is
                                                           // that session's own, under its lock)

}  // namespace nxrt::audio_native::positional
