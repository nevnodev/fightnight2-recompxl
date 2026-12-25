// Voice chat between the two players of a session (LAN PLAY, or a fight hosted or joined on a server), from the moment
// the session links (controller select) until it ends (the lobby, or the title). Nothing about it is the game's own:
//   the microphone: SDL's default recording device, mono 16-bit at 16 kHz (SDL converts from the device's format);
//   the sound coding: IMA ADPCM, 4 bits a sample (64 kbit/s), each 20 ms packet carrying its own coder state, so a
//     lost or late packet costs only its own 20 ms;
//   the way: the session's own socket and path (netplay.cpp sends the packets queued here with its own, and hands
//     over the ones that come in), so a relayed session relays its voice too and the server needs nothing new;
//   playing: SDL's default playback device, a stream of its own beside the game's sound, started once 60 ms are in
//     (some packets come late) and left to run dry between talks.
// Settings (game_info.cpp): voice_chat (push to talk on the ` key, open mic, or off) and voice_volume. The microphone
// is opened only while a session is on.
// Testing without people: FN2_VOICE_MIC_FILE=a .wav (16-bit PCM, 16 kHz mono) is sent as the microphone, at its
// own pace, from the session's start (open mic, whatever the setting); FN2_VOICE_DUMP=a .wav keeps what came in, and
// the log gives how late each burst came (the two copies share the PC's clock).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <SDL3/SDL.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "core/log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern void Speak(const char* utf8);  // access.cpp

namespace fn2 {
uint32_t voice_chat = 0;    // 0 push to talk, 1 open mic, 2 off
uint32_t voice_volume = 0;  // kVolumes
extern const char* const kVoiceChatChoices[] = {"Push to talk (the ` key)", "Open mic", "Off", nullptr};
extern const char* const kVoiceVolumeChoices[] = {"100%", "150%", "200%", "50%", "75%", nullptr};
namespace net {
bool VoiceLive();  // netplay.cpp: a session is on
}

namespace voice {
namespace {
constexpr uint32_t kMagic = 0x4356324E;  // "N2VC"
constexpr int kRate = 16000;
constexpr int kFrame = 320;  // 20 ms
constexpr float kVolumes[] = {1.0f, 1.5f, 2.0f, 0.5f, 0.75f};

#pragma pack(push, 1)
struct Head {
    uint32_t magic;
    uint16_t seq;
    uint16_t samples;
    uint64_t sent_ms;  // the sender's wall clock, ms
    int16_t predictor;
    uint8_t index, pad;
};
#pragma pack(pop)
constexpr int kPacket = int(sizeof(Head)) + kFrame / 2;

// IMA ADPCM (the Interactive Multimedia Association's 1992 recommendation): 4 bits a sample against a predictor
const int16_t kStep[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,
                           25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,
                           88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,
                           307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,
                           1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,
                           3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487,
                           12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
const int8_t kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
struct Adpcm {
    int predictor = 0, index = 0;
};
int Clamp16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }
int Decode4(Adpcm& s, int code) {
    const int step = kStep[s.index];
    int diff = step >> 3;
    if (code & 4) diff += step;
    if (code & 2) diff += step >> 1;
    if (code & 1) diff += step >> 2;
    s.predictor = Clamp16(code & 8 ? s.predictor - diff : s.predictor + diff);
    s.index = std::clamp(s.index + kIndex[code], 0, 88);
    return s.predictor;
}
int Encode4(Adpcm& s, int sample) {
    int diff = sample - s.predictor;
    int code = 0;
    if (diff < 0) code = 8, diff = -diff;
    int step = kStep[s.index];
    if (diff >= step) code |= 4, diff -= step;
    step >>= 1;
    if (diff >= step) code |= 2, diff -= step;
    step >>= 1;
    if (diff >= step) code |= 1;
    Decode4(s, code);  // the encoder follows the decoder's state
    return code;
}

uint64_t WallMs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count());
}

std::mutex g_lock;
std::deque<std::vector<uint8_t>> g_out;  // packets for netplay to send
std::atomic<bool> g_started{false};
Adpcm g_enc;
uint16_t g_seq = 0;

// what came in: played on a stream of our own
SDL_AudioStream* g_play = nullptr;
bool g_playing = false;
uint16_t g_last_seq = 0;
bool g_any_in = false;
FILE* g_dump = nullptr;
uint32_t g_dump_bytes = 0;
uint64_t g_burst_late = 0, g_burst_n = 0;
uint64_t g_last_in_ms = 0;
std::atomic<uint64_t> g_heard_ms{0};  // the last voice from the other player (the talking note)

void DumpHeader(FILE* f, uint32_t data) {
    const uint32_t rate = kRate, byte_rate = kRate * 2, fmt_len = 16, riff = 36 + data;
    const uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    std::fseek(f, 0, SEEK_SET);
    std::fwrite("RIFF", 1, 4, f), std::fwrite(&riff, 4, 1, f), std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmt_len, 4, 1, f), std::fwrite(&pcm, 2, 1, f), std::fwrite(&ch, 2, 1, f), std::fwrite(&rate, 4, 1, f);
    std::fwrite(&byte_rate, 4, 1, f), std::fwrite(&align, 2, 1, f), std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f), std::fwrite(&data, 4, 1, f);
    std::fseek(f, 0, SEEK_END);
}

// a .wav's 16-bit samples (FN2_VOICE_MIC_FILE): its first channel, at its own rate (16 kHz expected)
std::vector<int16_t> ReadWav(const char* path) {
    std::vector<int16_t> out;
    FILE* f = std::fopen(path, "rb");
    if (!f) return out;
    std::vector<uint8_t> b;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    std::fclose(f);
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4)) return out;
    uint16_t channels = 1, bits = 16;
    uint32_t rate = kRate;
    for (size_t at = 12; at + 8 <= b.size();) {
        uint32_t len;
        std::memcpy(&len, b.data() + at + 4, 4);
        const uint8_t* body = b.data() + at + 8;
        if (!std::memcmp(b.data() + at, "fmt ", 4) && len >= 16) {
            std::memcpy(&channels, body + 2, 2), std::memcpy(&rate, body + 4, 4), std::memcpy(&bits, body + 14, 2);
        } else if (!std::memcmp(b.data() + at, "data", 4) && bits == 16 && channels) {
            const size_t frames = std::min<size_t>(len, b.size() - at - 8) / (2u * channels);
            out.resize(frames);
            for (size_t i = 0; i < frames; i++) std::memcpy(&out[i], body + i * 2u * channels, 2);
            if (rate != kRate) LOGR("voice: %s is %u Hz, sent as 16000", path, rate);
            break;
        }
        at += 8 + len + (len & 1);
    }
    return out;
}

bool TalkKey() {
#ifdef _WIN32
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (pid != GetCurrentProcessId()) return false;
    return (GetAsyncKeyState(VK_OEM_3) & 0x8000) != 0;  // the ` (tilde) key, left of 1
#else
    const bool* keys = SDL_GetKeyboardState(nullptr);
    return keys && keys[SDL_SCANCODE_GRAVE];
#endif
}

void Queue(const int16_t* pcm) {
    std::vector<uint8_t> p(kPacket);
    Head h{};
    h.magic = kMagic;
    h.seq = g_seq++;
    h.samples = kFrame;
    h.sent_ms = WallMs();
    h.predictor = int16_t(g_enc.predictor);
    h.index = uint8_t(g_enc.index);
    std::memcpy(p.data(), &h, sizeof h);
    uint8_t* d = p.data() + sizeof h;
    for (int i = 0; i < kFrame; i += 2)
        d[i / 2] = uint8_t(Encode4(g_enc, pcm[i]) | Encode4(g_enc, pcm[i + 1]) << 4);
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_out.size() < 50) g_out.push_back(std::move(p));  // a stalled game drops the oldest talk rather than piling up
}

// the microphone's thread: opened while a session is on, 20 ms frames out while talking
void Run() {
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        LOGR("voice: SDL audio failed: %s", SDL_GetError());
        return;
    }
    const char* file = std::getenv("FN2_VOICE_MIC_FILE");
    bool live = false;
    SDL_AudioStream* mic = nullptr;
    std::vector<int16_t> clip, pending;
    size_t clip_at = 0;
    auto clip_t0 = std::chrono::steady_clock::now();
    bool sending = false;
    int hang = 0;
    float noise = 300.0f;  // open mic: the room's level, followed slowly
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const bool on = net::VoiceLive() && voice_chat != 2;
        if (on != live) {
            live = on;
            if (on) {
                g_enc = Adpcm{};
                pending.clear();
                if (file) {
                    clip = ReadWav(file);
                    clip_at = 0;
                    clip_t0 = std::chrono::steady_clock::now();
                    LOGR("voice: session on: the clip %s (%zu samples) as the microphone", file, clip.size());
                } else {
                    SDL_AudioSpec spec{SDL_AUDIO_S16, 1, kRate};
                    mic = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, nullptr, nullptr);
                    if (mic) SDL_ResumeAudioStreamDevice(mic);
                    LOGR("voice: session on: microphone %s", mic ? "open" : SDL_GetError());
                }
                if (!file && !mic) Speak("Voice chat: no microphone found. You can still hear the other player.");
                else if (voice_chat == 0 && !file) Speak("Voice chat on. Hold the tilde key, left of 1, to talk.");
                else Speak("Voice chat on, open mic.");
            } else {
                if (mic) SDL_DestroyAudioStream(mic);
                mic = nullptr;
                clip.clear();
                g_any_in = false;  // the next session's player counts from their own start
                LOGR("voice: session off: microphone closed (%llu talks came in, %llu ms late on average)",
                     (unsigned long long)g_burst_n, (unsigned long long)(g_burst_n ? g_burst_late / g_burst_n : 0));
            }
        }
        if (!live) continue;
        // this round's samples
        if (file) {
            const auto due = size_t(std::chrono::duration<double>(std::chrono::steady_clock::now() - clip_t0).count() * kRate);
            while (clip_at < clip.size() && clip_at < due) pending.push_back(clip[clip_at++]);
        } else if (mic) {
            int16_t buf[1600];
            int got;
            while ((got = SDL_GetAudioStreamData(mic, buf, sizeof buf)) > 0)
                pending.insert(pending.end(), buf, buf + got / 2);
        }
        while (pending.size() >= size_t(kFrame)) {
            const int16_t* fr = pending.data();
            bool talk;
            if (file) {
                talk = true;
            } else if (voice_chat == 0) {
                talk = TalkKey();
            } else {  // open mic: louder than the room for a moment, then 400 ms more after it falls
                double sum = 0;
                for (int i = 0; i < kFrame; i++) sum += double(fr[i]) * fr[i];
                const float rms = float(std::sqrt(sum / kFrame));
                if (rms < noise * 2) noise = noise * 0.98f + rms * 0.02f;
                if (rms > std::max(noise * 3.0f, 250.0f)) hang = 20;
                talk = hang > 0;
                if (hang > 0) hang--;
            }
            if (talk && !sending) g_enc = Adpcm{};  // a new talk starts from silence
            sending = talk;
            if (talk) Queue(fr);
            pending.erase(pending.begin(), pending.begin() + kFrame);
        }
    }
}
}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    std::thread(Run).detach();
}

bool TakeOutgoing(std::vector<uint8_t>& p) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_out.empty()) return false;
    p = std::move(g_out.front());
    g_out.pop_front();
    return true;
}

bool IsVoice(const void* p, int n) {
    uint32_t m;
    if (n < int(sizeof m)) return false;
    std::memcpy(&m, p, sizeof m);
    return m == kMagic;
}

// netplay's receive (the game thread): one packet from the other player
void Incoming(const void* data, int n) {
    if (n != kPacket || voice_chat == 2) return;
    Head h;
    std::memcpy(&h, data, sizeof h);
    if (h.samples != kFrame || h.index > 88) return;
    const uint64_t now = WallMs();
    if (g_any_in && int16_t(h.seq - g_last_seq) <= 0) return;  // late or twice: dropped
    const bool burst = !g_any_in || now - g_last_in_ms > 200;
    g_any_in = true;
    g_last_seq = h.seq;
    g_last_in_ms = now;
    g_heard_ms = now;
    static const bool quiet = std::getenv("FN2_VOICE_NO_PLAY") != nullptr;  // testing: kept in the dump only
    if (!g_play && !quiet) {
        SDL_AudioSpec spec{SDL_AUDIO_S16, 1, kRate};
        g_play = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        LOGR("voice: playing: %s", g_play ? "on its own stream" : SDL_GetError());
        if (!g_play) return;
    }
    int16_t pcm[kFrame];
    Adpcm s;
    s.predictor = h.predictor, s.index = h.index;
    const uint8_t* d = static_cast<const uint8_t*>(data) + sizeof h;
    const float vol = kVolumes[voice_volume < 5 ? voice_volume : 0];
    for (int i = 0; i < kFrame; i += 2) {
        pcm[i] = int16_t(Clamp16(int(Decode4(s, d[i / 2] & 15) * vol)));
        pcm[i + 1] = int16_t(Clamp16(int(Decode4(s, d[i / 2] >> 4) * vol)));
    }
    const int queued = g_play ? SDL_GetAudioStreamQueued(g_play) : 0;
    if (g_play && queued <= 0 && g_playing) {  // ran dry since the last talk: wait for 60 ms again
        SDL_PauseAudioStreamDevice(g_play);
        g_playing = false;
    }
    if (g_play) SDL_PutAudioStreamData(g_play, pcm, sizeof pcm);
    if (g_play && !g_playing && SDL_GetAudioStreamQueued(g_play) >= 3 * int(sizeof pcm)) {
        SDL_ResumeAudioStreamDevice(g_play);
        g_playing = true;
    }
    if (burst) {
        g_burst_n++;
        g_burst_late += now - h.sent_ms;
        LOGR("voice: a talk comes in, %lld ms after it was sent (talk %llu)", (long long)(now - h.sent_ms),
             (unsigned long long)g_burst_n);
    }
    if (const char* path = std::getenv("FN2_VOICE_DUMP")) {
        if (!g_dump && (g_dump = std::fopen(path, "wb"))) DumpHeader(g_dump, 0);
        if (g_dump) {
            // placed by its number, so the dump lines up with the clip; a lost packet stays silence
            static int first = -1;
            if (first < 0) first = h.seq;
            const uint32_t at = uint32_t(uint16_t(h.seq - first)) * kFrame * 2;
            if (at > g_dump_bytes) {
                std::vector<int16_t> z((at - g_dump_bytes) / 2);
                std::fwrite(z.data(), 2, z.size(), g_dump);
                g_dump_bytes = at;
            }
            if (at < g_dump_bytes) std::fseek(g_dump, 44 + at, SEEK_SET);
            static uint64_t worst = 0;
            if (now - h.sent_ms > worst) worst = now - h.sent_ms, LOGR("voice: the latest packet yet: %llu ms", (unsigned long long)worst);
            std::fwrite(pcm, 2, kFrame, g_dump);
            g_dump_bytes = std::max<uint32_t>(g_dump_bytes, at + sizeof pcm);
            DumpHeader(g_dump, g_dump_bytes);
            std::fflush(g_dump);
        }
    }
}
}  // namespace voice
}  // namespace fn2
