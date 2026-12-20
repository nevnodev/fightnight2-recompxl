// The PS2's reverb in place of the Xbox's (the reverb_sound setting): the Xbox version sends punches, the crowd and
// the other fight sounds to its DSP's I3DL2 reverb (modelled in the sdk, xdk/i3dl2_reverb.h); the PS2 version played
// them through its sound chip's (SPU2) reverb, which sounds different. Recordings of the SPU2's reverb modes (impulse
// responses, "SFG_PS2_<Mode>.wav", 48 kHz stereo, from SoundFontGuy's free "PS2 Reverb" pack: not ours to ship, the
// player adds them) in a "ps2 reverb" folder beside the game are played instead (xdk/conv_reverb.h), at the level the
// game sets for the venue. A missing file leaves the Xbox's.
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/log.h"

namespace fn2 {

uint32_t reverb_sound = 0;  // the setting: 0 the Xbox's, then the PS2's modes in kReverbFiles' order
extern const char* const kReverbSoundChoices[];
const char* const kReverbSoundChoices[] = {"Xbox",          "PS2 Room",  "PS2 Studio A", "PS2 Studio B",
                                           "PS2 Studio C",  "PS2 Hall",  "PS2 Large Hall", "PS2 Space",
                                           "PS2 Pipe",      "PS2 Delay", nullptr};

namespace {
const char* const kReverbFiles[] = {nullptr,    "Room", "Studio_A",   "Studio_B", "Studio_C",
                                    "Hall",     "Large_Hall", "Space", "Pipe",     "Delay"};
constexpr uint32_t kChoices = sizeof(kReverbFiles) / sizeof(kReverbFiles[0]);

std::vector<float> g_ir[kChoices];  // loaded once each, kept: the mixer reads the current one
bool g_tried[kChoices];
std::mutex g_lock;

uint32_t Le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

// a PCM .wav (16, 24 or 32 bit, or float) as interleaved stereo at 48 kHz (a mono one on both sides; another rate
// resampled linearly)
bool ReadWav(const std::filesystem::path& path, std::vector<float>& lr) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 44 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) return false;
    uint32_t fmt = 0, ch = 0, rate = 0, bits = 0;
    const uint8_t* data = nullptr;
    size_t bytes = 0;
    for (size_t at = 12; at + 8 <= d.size();) {
        const uint32_t len = Le32(&d[at + 4]);
        if (!std::memcmp(&d[at], "fmt ", 4) && len >= 16) {
            fmt = d[at + 8] | d[at + 9] << 8;
            ch = d[at + 10] | d[at + 11] << 8;
            rate = Le32(&d[at + 12]);
            bits = d[at + 22] | d[at + 23] << 8;
            if (fmt == 0xFFFE && len >= 40) fmt = d[at + 32] | d[at + 33] << 8;  // the extensible form's subformat
        } else if (!std::memcmp(&d[at], "data", 4)) {
            data = &d[at + 8];
            bytes = std::min<size_t>(len, d.size() - at - 8);
        }
        at += 8 + len + (len & 1);
    }
    if (!data || !ch || !rate || (fmt != 1 && fmt != 3) || bits % 8) return false;
    const uint32_t step = bits / 8 * ch;
    const size_t frames = bytes / step;
    auto sample = [&](size_t i, uint32_t c) -> float {
        const uint8_t* p = data + i * step + c * (bits / 8);
        if (fmt == 3 && bits == 32) {
            float v;
            std::memcpy(&v, p, 4);
            return v;
        }
        if (bits == 16) return int16_t(p[0] | p[1] << 8) / 32768.0f;
        if (bits == 24) return float(int32_t(uint32_t(p[0]) << 8 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 24) >> 8) / 8388608.0f;
        if (bits == 32) return float(int32_t(Le32(p))) / 2147483648.0f;
        return 0;
    };
    const double ratio = double(rate) / 48000.0;
    const size_t out = size_t(frames / ratio);
    lr.assign(out * 2, 0.0f);
    for (size_t i = 0; i < out; i++) {
        const double at = i * ratio;
        const size_t a = size_t(at), b = std::min(a + 1, frames - 1);
        const float t = float(at - a);
        for (uint32_t c = 0; c < 2; c++) {
            const uint32_t from = std::min(c, ch - 1);
            lr[i * 2 + c] = sample(a, from) + (sample(b, from) - sample(a, from)) * t;
        }
    }
    return out > 0;
}

std::filesystem::path Folder() {
    std::error_code ec;
    for (const char* name : {"ps2 reverb", "ps2-reverb", "SoundFontGuy PS2 Reverb"})
        if (std::filesystem::is_directory(app::ExeDir() / name, ec)) return app::ExeDir() / name;
    return {};
}
}  // namespace

// GameInfo::reverb_ir, on the audio thread: the chosen PS2 mode's response (choice + 1 as its number), or 0
uint32_t ReverbIr(const float** lr, uint32_t* frames) {
    const uint32_t choice = reverb_sound < kChoices ? reverb_sound : 0;
    if (!choice) return 0;
    std::lock_guard<std::mutex> hold(g_lock);
    if (!g_tried[choice]) {
        g_tried[choice] = true;
        const std::filesystem::path dir = Folder();
        const std::string file = std::string("SFG_PS2_") + kReverbFiles[choice] + ".wav";
        if (dir.empty() || !ReadWav(dir / file, g_ir[choice])) {
            g_ir[choice].clear();
            LOGR("ps2 reverb: %s not found (a \"ps2 reverb\" folder beside the game): the Xbox's reverb plays", file.c_str());
        } else {
            LOGR("ps2 reverb: %s, %.2f s", file.c_str(), g_ir[choice].size() / 2 / 48000.0);
        }
    }
    if (g_ir[choice].empty()) return 0;
    *lr = g_ir[choice].data();
    *frames = uint32_t(g_ir[choice].size() / 2);
    return choice + 1;
}

}  // namespace fn2
