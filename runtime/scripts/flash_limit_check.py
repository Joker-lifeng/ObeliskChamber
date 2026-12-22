# Runs test pictures through the bright-flash limiter's state update (FLASH_LIMIT_COMP in gen_extras_shaders.py): the GLSL of the update is
# plain enough to compile as C++, so this checks the shader's own text. Needs g++ or clang++. Run: python -I scripts/flash_limit_check.py
import os, re, runpy, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
glsl = runpy.run_path(os.path.join(here, "gen_extras_shaders.py"))["FLASH_LIMIT_COMP"]
state = re.search(r"buffer FlashState \{(.*?)\} st;", glsl, re.S).group(1)
update = glsl[glsl.index("// --- the update"):].rstrip()
update = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", update)

CPP = r"""
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
using std::min; using std::max; using std::exp;
static float clamp(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static struct { %s } st;
static struct { struct { float x, y, z, w; } p, q; } pc;
static float s_l[144], s_r[144];
static void update() {
%s
static int bad = 0;
// at(t, tile) sets the tile's light and red; want: 1 = the picture must be dimmed (gain under 0.7), 0 = never (gain over 0.98)
using At = std::function<void(float, int, float&, float&)>;
static void run(const char* name, float seconds, At at, int want_on, int want_strong) {
    for (int fps : {30, 60, 120}) for (int strong = 0; strong < 2; ++strong) {
        float low = 1.0f, dimmed = 0.0f;
        for (int f = 0; f < int(seconds * fps); ++f) {
            for (int k = 0; k < 144; ++k) { s_l[k] = 0; s_r[k] = 0; at(float(f) / fps, k, s_l[k], s_r[k]); }
            pc.p = {f ? 1.0f / fps : 0.0f, 203.0f, float(strong), f ? 0.0f : 2.0f};
            pc.q = {1.0f, 1.0f, 0.0f, 0.0f};
            update();
            low = min(low, st.gain);
            if (st.gain < 0.98f) dimmed += 1.0f / fps;
        }
        const int want = strong ? want_strong : want_on;
        const bool ok = want ? low < 0.7f : low > 0.98f;
        bad += !ok;
        printf("%%-4s %%-46s %%3d fps %%-6s lowest gain %%.2f, dimmed %%.2f s\n", ok ? "ok" : "BAD", name, fps, strong ? "strong" : "on", low, dimmed);
    }
}
static float hash(int k, int seed) { unsigned h = unsigned(k * 7919 + seed * 104729); h ^= h >> 7; h *= 2654435761u; h ^= h >> 15; return (h & 1023) / 1023.0f; }
// a picture of the given mean light with contrast, different for each seed
static float scene(int k, int seed, float mean) { return mean * (0.3f + 1.4f * hash(k, seed)); }
int main() {
    auto phase = [](float t, float hz) { return std::fmod(t * hz, 1.0f) < 0.5f; };
    run("steady picture", 3, [](float, int k, float& l, float&) { l = scene(k, 1, 0.4f); }, 0, 0);
    run("cut to a brighter scene", 4, [](float t, int k, float& l, float&) { l = t < 2 ? scene(k, 1, 0.25f) : scene(k, 2, 0.45f); }, 0, 0);
    run("cuts every 0.8 s, dark and bright scenes", 6, [](float t, int k, float& l, float&) { int n = int(t / 0.8f); l = scene(k, n, n %% 2 ? 0.45f : 0.25f); }, 0, 0);
    run("something dark covers the view for 0.3 s", 4, [](float t, int k, float& l, float&) { l = t > 2 && t < 2.3f ? 0.02f : scene(k, 1, 0.4f); }, 0, 0);
    run("something dark covers the view for 1 s", 5, [](float t, int k, float& l, float&) { l = t > 2 && t < 3 ? 0.02f : scene(k, 1, 0.4f); }, 0, 0);
    run("dark cover, then another scene", 5, [](float t, int k, float& l, float&) { l = t < 2 ? scene(k, 1, 0.3f) : t < 2.5f ? 0.02f : scene(k, 2, 0.4f); }, 0, 0);
    run("fade to black, 1 s black, fade in over 0.4 s", 6, [](float t, int k, float& l, float&) { float f = t < 2 ? 1 : t < 2.4f ? (2.4f - t) / 0.4f : t < 3.4f ? 0 : min(1.0f, (t - 3.4f) / 0.4f); l = f * scene(k, t < 3 ? 1 : 2, 0.4f); }, 0, 0);
    run("camera turns fast (new tiles all the time)", 5, [](float t, int k, float& l, float&) { int s = int(t * 6); float f = t * 6 - s; l = (1 - f) * scene(k + s, 3, 0.4f) + f * scene(k + s + 1, 3, 0.4f); }, 0, 0);
    for (float d : {0.1f, 0.2f, 0.3f}) run("a bright edge crosses the view once", 4, [d](float t, int k, float& l, float&) { l = t > 2 && (t - 2) / d * 16 > k %% 16 ? 0.6f : 0.15f; }, 0, 0);
    run("whip turn to a brighter scene, 0.2 s", 4, [](float t, int k, float& l, float&) { float x = clamp((t - 2) / 0.2f, 0, 1) * 16; l = k %% 16 < x ? scene(k, 2, 0.4f) : scene(k, 1, 0.15f); }, 0, 0);
    run("an explosion grows over 0.25 s (not white)", 4, [](float t, int k, float& l, float&) { float x = float(k %% 16) - 7.5f, y = float(k / 16) - 4, q = t > 2 && t < 2.8f ? min(1.0f, (t - 2) / 0.25f) * 7 : 0; l = x * x + y * y < q * q ? 0.6f : 0.12f; }, 0, 0);
    run("cut from dark to bright", 4, [](float t, int k, float& l, float&) { l = t < 2 ? scene(k, 1, 0.1f) : scene(k, 2, 0.4f); }, 0, 0);
    run("something dark covers the view for 3 s", 7, [](float t, int k, float& l, float&) { l = t > 2 && t < 5 ? 0.02f : scene(k, 1, 0.4f); }, 0, 0);
    run("dark cover twice within a second", 5, [](float t, int k, float& l, float&) { l = (t > 2 && t < 2.3f) || (t > 2.6f && t < 2.8f) ? 0.02f : scene(k, 1, 0.4f); }, 0, 0);
    run("white flash on a third, 1 s after a cut to dark", 5, [](float t, int k, float& l, float&) { l = t < 2 ? scene(k, 1, 0.45f) : scene(k, 2, 0.15f); if (t > 3 && t < 3.15f && k < 48) l = 0.95f; }, 0, 1);
    run("white strobe, 3 a second", 5, [&](float t, int k, float& l, float&) { l = t > 1 && phase(t, 3) ? 0.95f : scene(k, 1, 0.2f); }, 1, 1);
    run("a red panel over 15%% of the screen", 4, [](float t, int k, float& l, float& r) { l = scene(k, 1, 0.3f); if (t > 2 && k < 21) l = 0.21f, r = 1; }, 0, 0);
    run("one white flash, 0.15 s", 4, [](float t, int k, float& l, float&) { l = t > 2 && t < 2.15f ? 0.95f : scene(k, 1, 0.2f); }, 0, 1);
    run("white strobe, 5 a second", 4, [&](float t, int k, float& l, float&) { l = t > 1 && phase(t, 5) ? 0.95f : scene(k, 1, 0.2f); }, 1, 1);
    run("white strobe, 10 a second, a third of the screen", 4, [&](float t, int k, float& l, float&) { l = t > 1 && k < 48 && phase(t, 10) ? 0.95f : scene(k, 1, 0.2f); }, 1, 1);
    run("picture and its negative, 6 a second", 4, [&](float t, int k, float& l, float&) { l = scene(k, 1, 0.5f); if (t > 1 && phase(t, 6)) l = 1 - l; }, 1, 1);
    run("red strobe, 5 a second", 4, [&](float t, int, float& l, float& r) { bool on = t > 1 && phase(t, 5); l = on ? 0.21f : 0.15f; r = on ? 1.0f : 0.0f; }, 1, 1);
    run("red strobe over a mid grey picture, 5 a second", 4, [&](float t, int, float& l, float& r) { bool on = t > 1 && phase(t, 5); l = on ? 0.21f : 0.5f; r = on ? 1.0f : 0.0f; }, 1, 1);
    printf(bad ? "%%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
}
"""

cxx = shutil.which("g++") or shutil.which("clang++")
if not cxx:
    sys.exit("no g++ or clang++ found")
with tempfile.TemporaryDirectory() as tmp:
    src, exe = os.path.join(tmp, "check.cpp"), os.path.join(tmp, "check.exe")
    with open(src, "w", newline="\n") as f:
        f.write(CPP % (state, update))
    subprocess.run([cxx, "-std=c++17", "-O1", "-o", exe, src], check=True)
    sys.exit(subprocess.run([exe]).returncode)
