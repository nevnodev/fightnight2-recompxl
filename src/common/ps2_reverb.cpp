// The PS2's reverb in place of the Xbox's (the reverb_sound setting): the Xbox version sends punches, the crowd and
// the other fight sounds to its DSP's I3DL2 reverb (modelled in the sdk, xdk/i3dl2_reverb.h); the PS2 version plays
// them through its sound chip's (SPU2) reverb, which sounds different and lighter.
//
// What the PS2 game sets, read from PCSX2 save states of the PS2 disc (2026-12-24): in every fight and in the sparring
// gym (Staples Center, a small arena, 65 Lower Flushing, the gym) both SPU2 cores run the chip's standard "Studio
// Large" preset with the effect volume at 0x1333, the same everywhere; the menus have the reverb off.
//
// The chip's reverb is built here from the public description of the PS1/PS2 sound processor's reverb (the
// "psx-spx" documents: same-side and cross-side reflections through one IIR, four combs, two all-pass filters, run at
// half the output rate), with Studio Large's registers. It is linear, so it is rendered once as an impulse response
// and played through the sdk's convolution (xdk/conv_reverb.h) at the PS2's own level (its effect volume, not the
// Xbox venue's), times the Arena reverb setting. Nothing is read from disk.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

#include "core/log.h"

namespace fn2 {

uint32_t reverb_sound = 1;  // the setting: 0 the Xbox's reverb, 1 the PS2's (an earlier build's PS2 modes 2..9: the PS2's)
extern const char* const kReverbSoundChoices[];
const char* const kReverbSoundChoices[] = {"Xbox", "PS2", nullptr};

namespace {

// Studio Large, as the game sets it (SPU2 core 0; offsets in samples of the reverb's work area, coefficients 1.15)
struct Preset {
    uint32_t apf1, apf2;                      // all-pass delays
    int16_t iir, comb[4], wall, apf_vol[2];   // volumes
    int16_t in;                               // input volume (both sides)
    uint32_t l_same, r_same, l_same_src, r_same_src;
    uint32_t l_diff, r_diff, l_diff_src, r_diff_src;
    uint32_t l_comb[4], r_comb[4];
    uint32_t l_apf[2], r_apf[2];
    uint32_t size;                            // the work area
};
constexpr Preset kStudioLarge = {
    0x38C, 0x2A4,
    0x6F60, {0x4FA8, int16_t(0xBCE0), 0x4510, int16_t(0xBEF0)}, int16_t(0xA680), {0x5680, 0x52C0},
    int16_t(0x8000),
    0x37EC, 0x2D60, 0x2D64, 0x2368,
    0x2364, 0x17A4, 0x17A8, 0x0C74,
    {0x3424, 0x2F64, 0x1FB0, 0x1BBC}, {0x28F0, 0x25CC, 0x12C0, 0x0F48},
    {0x0C70, 0x0550}, {0x08E0, 0x02A8},
    0x37F0,
};

// the reverb at the chip's reverb rate (24 kHz) for a stereo input, one sample pair at a time
class Spu2Reverb {
public:
    explicit Spu2Reverb(const Preset& p) : p_(p), buf_(p.size, 0.0) {}
    void Step(double in_l, double in_r, double& out_l, double& out_r) {
        auto at = [&](uint32_t off) -> double& { return buf_[(pos_ + off) % p_.size]; };
        auto prev = [&](uint32_t off) -> double { return buf_[(pos_ + off + p_.size - 1) % p_.size]; };
        const double vin = c(p_.in), iir = c(p_.iir), wall = c(p_.wall);
        const double l = in_l * vin, r = in_r * vin;
        // reflections: same side, and from the other side
        const double ls = (l + at(p_.l_same_src) * wall - prev(p_.l_same)) * iir + prev(p_.l_same);
        const double rs = (r + at(p_.r_same_src) * wall - prev(p_.r_same)) * iir + prev(p_.r_same);
        const double ld = (l + at(p_.r_diff_src) * wall - prev(p_.l_diff)) * iir + prev(p_.l_diff);
        const double rd = (r + at(p_.l_diff_src) * wall - prev(p_.r_diff)) * iir + prev(p_.r_diff);
        at(p_.l_same) = ls, at(p_.r_same) = rs, at(p_.l_diff) = ld, at(p_.r_diff) = rd;
        // the combs
        double lo = 0, ro = 0;
        for (int k = 0; k < 4; k++) lo += c(p_.comb[k]) * at(p_.l_comb[k]), ro += c(p_.comb[k]) * at(p_.r_comb[k]);
        // the all-pass filters
        for (int k = 0; k < 2; k++) {
            const uint32_t d = k ? p_.apf2 : p_.apf1;
            const double v = c(p_.apf_vol[k]);
            const double lx = at(p_.l_apf[k] + p_.size - d), rx = at(p_.r_apf[k] + p_.size - d);
            lo -= v * lx, ro -= v * rx;
            at(p_.l_apf[k]) = lo, at(p_.r_apf[k]) = ro;
            lo = lo * v + lx, ro = ro * v + rx;
        }
        out_l = lo, out_r = ro;
        pos_ = (pos_ + 1) % p_.size;
    }

private:
    static double c(int16_t v) { return v / 32768.0; }
    Preset p_;
    std::vector<double> buf_;
    uint32_t pos_ = 0;
};

std::vector<float> g_ir;  // Studio Large's response, 48 kHz stereo, made once
float g_gain = -1;        // its level as the PS2 plays it (the convolution takes the response at an energy of 1)
constexpr double kEffectVolume = 0x1333 / 32768.0;  // the effect volume the PS2 game sets (EVOL), the same everywhere
// 9 dB under it, by ear against PCSX2 (NevEd, 2026-12-24): the Xbox game sends its sounds to the reverb hotter than the PS2 fed its
// chip, so at the chip's own volume it came out stronger than the PS2 sounds
constexpr double kByEar = 0.354813;  // -9 dB
bool g_made = false;
std::mutex g_lock;

// the response: an impulse into the reverb at 24 kHz, its output brought up to 48 kHz (a windowed-sinc half-band
// interpolation, as the chip's own upsampling), cut where it has died away
void Make() {
    constexpr int kRate = 24000, kSeconds = 4;
    std::vector<double> l(kRate * kSeconds), r(kRate * kSeconds);
    Spu2Reverb rev(kStudioLarge);
    for (size_t i = 0; i < l.size(); i++) rev.Step(i == 0 ? 1.0 : 0.0, i == 0 ? 1.0 : 0.0, l[i], r[i]);
    constexpr int kTaps = 32;  // each side of the interpolation
    auto half = [&](const std::vector<double>& x, size_t i) {  // the sample between x[i] and x[i + 1]
        double s = 0;
        for (int k = -kTaps + 1; k <= kTaps; k++) {
            const long j = long(i) + k;
            if (j < 0 || j >= long(x.size())) continue;
            const double t = k - 0.5, w = 0.5 + 0.5 * std::cos(3.14159265358979 * t / kTaps);
            s += x[size_t(j)] * std::sin(3.14159265358979 * t) / (3.14159265358979 * t) * w;
        }
        return s;
    };
    std::vector<float> ir(l.size() * 4);
    for (size_t i = 0; i < l.size(); i++) {
        ir[i * 4] = float(l[i]), ir[i * 4 + 1] = float(r[i]);
        ir[i * 4 + 2] = float(half(l, i)), ir[i * 4 + 3] = float(half(r, i));
    }
    // cut 80 dB below the loudest point
    float peak = 0;
    for (float v : ir) peak = std::max(peak, std::fabs(v));
    size_t end = ir.size();
    while (end > 2 && std::fabs(ir[end - 1]) < peak * 1e-4f && std::fabs(ir[end - 2]) < peak * 1e-4f) end -= 2;
    ir.resize(end);
    // the PS2's level: the response as the chip makes it, at the game's effect volume (the louder side's energy, as
    // the convolution scales each side to 1)
    double e[2] = {0, 0};
    for (size_t i = 0; i + 1 < ir.size(); i += 2) e[0] += double(ir[i]) * ir[i], e[1] += double(ir[i + 1]) * ir[i + 1];
    g_gain = float(kEffectVolume * kByEar * std::sqrt(std::max(e[0], e[1])));
    g_ir = std::move(ir);
    LOGR("ps2 reverb: Studio Large, %.2f s, level %.3f", g_ir.size() / 2 / 48000.0, g_gain);
}

}  // namespace

// GameInfo::reverb_ir, on the audio thread: the PS2's response (1), or 0 for the Xbox's reverb
uint32_t ReverbIr(const float** lr, uint32_t* frames) {
    if (reverb_sound == 0) return 0;
    std::lock_guard<std::mutex> hold(g_lock);
    if (!g_made) g_made = true, Make();
    if (g_ir.empty()) return 0;
    *lr = g_ir.data();
    *frames = uint32_t(g_ir.size() / 2);
    return 1;
}

// GameInfo::reverb_ir_gain: the PS2's own level for its response (the Xbox venue's Room is left out)
float ReverbIrGain() {
    std::lock_guard<std::mutex> hold(g_lock);
    return reverb_sound ? g_gain : -1.0f;
}

}  // namespace fn2
