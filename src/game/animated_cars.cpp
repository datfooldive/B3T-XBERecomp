#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app/app.h"
#include "audio/audio.h"
#include "common/options.h"
#include "core/log.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

X86_EXTERN_FUNC(__imp__sub_0019A3E0);
X86_EXTERN_FUNC(__imp__sub_0019A7C0);
X86_EXTERN_FUNC(__imp__sub_001AE340);
X86_EXTERN_FUNC(__imp__sub_001AE6F0);

namespace {

using ::kernel::R32;
using ::kernel::W32;

constexpr char kMagic[] = "B3TANIM1";
constexpr uint32_t kMagicBytes = 8;
constexpr uint32_t kLods = 4;
constexpr uint32_t kClips = 4;
constexpr uint32_t kFrames = 16;
constexpr uint32_t kKeyBytes = 10;
constexpr uint32_t kVertexBytes = 24;

constexpr uint32_t kCars = 0x0073A1D0;
struct CarGroup {
    uint32_t first;
    uint32_t bytes;
    uint32_t count;
};
constexpr std::array<CarGroup, 3> kCarGroups = {{{kCars, 0x27E0, 2}, {0x0073F190, 0x2470, 5}, {0x0074A7C0, 0x1AB0, 6}}};
constexpr uint32_t kMaxCars = 13;
constexpr uint32_t kCarList = 0x0073A1A8;
constexpr uint32_t kCarSide = 0x10;
constexpr uint32_t kCarUp = 0x20;
constexpr uint32_t kCarFront = 0x30;
constexpr uint32_t kCarPosition = 0x40;
constexpr uint32_t kCarModel = 0x50;
constexpr uint32_t kCarLoadState = 0x1978;
constexpr uint32_t kCarLoaded = 0x17;

constexpr uint32_t kModelLods = 0x4C;
constexpr uint32_t kModelTag = 0x8DA80;
constexpr uint32_t kModelBytes = 0x90000;
constexpr uint32_t kBoundsMax = 0xE80;
constexpr uint32_t kBoundsMin = 0xE90;
constexpr uint32_t kWheelCount = 0x0D;
constexpr uint32_t kWheelZ = 0xB38;
constexpr uint32_t kFrontWheelZ = 0xBF8;

constexpr float kGround = -0.31f;
constexpr float kLeanPerAcceleration = 0.02f;
constexpr float kMaxLean = 0.42f;

constexpr float kStepLoudness = 0.35f;
constexpr float kStepSoftness = 0.25f;

constexpr float kShadowHalfWidth = 0.42f;
constexpr float kShadowHalfLength = 0.60f;
constexpr float kShadowInnerLength = 0.30f;

float RF(uint32_t va) { return std::bit_cast<float>(R32(va)); }
void WF(uint32_t va, float v) { W32(va, std::bit_cast<uint32_t>(v)); }

struct Lod {
    uint32_t model;
    uint32_t vertices;
    uint32_t count;
    size_t keys;
};

struct Step {
    std::vector<float> samples;
    uint32_t kind = 0;
};

struct Steps {
    uint32_t rate = 0;
    std::vector<Step> all;
};

struct Animation {
    Steps steps;
    float scale = 0;
    std::array<float, 3> offset{};
    std::array<Lod, kLods> lods{};
    std::vector<uint8_t> data;
};

struct CarState {
    uint32_t model = 0;
    std::chrono::steady_clock::time_point time{};
    std::array<float, 3> position{};
    std::array<float, 3> front{};
    float speed = 0;
    float lean = 0;
    float idle_phase = 0;
    float run_phase = 0;
    uint32_t clip = 0;
    std::array<float, kClips> weights{1, 0, 0, 0};
};

std::array<CarState, kMaxCars> g_states;

struct PlayingStep {
    const Step* step;
    double position;
    double rate;
    float gain;
};

std::mutex g_steps_lock;
std::vector<PlayingStep> g_playing;

void MixSteps(float* out, uint32_t frames) {
    std::lock_guard<std::mutex> lock(g_steps_lock);
    for (PlayingStep& p : g_playing) {
        const std::vector<float>& samples = p.step->samples;
        for (uint32_t i = 0; i < frames; ++i) {
            const size_t at = size_t(p.position);
            if (at + 1 >= samples.size()) break;
            const float mix = float(p.position - double(at));
            const float x = (samples[at] + (samples[at + 1] - samples[at]) * mix) * p.gain;
            out[size_t(i) * audio::kChannels] += x;
            out[size_t(i) * audio::kChannels + 1] += x;
            p.position += p.rate;
        }
    }
    std::erase_if(g_playing, [](const PlayingStep& p) {
        return size_t(p.position) + 1 >= p.step->samples.size();
    });
}

void PlayStep(const Steps& steps, bool walking, float gain) {
    static uint32_t count = 0;
    std::vector<const Step*> choices;
    for (const Step& step : steps.all)
        if ((step.kind == 1) == walking) choices.push_back(&step);
    if (choices.empty()) return;
    ++count;
    constexpr float kPitches[] = {1.0f, 0.95f, 1.04f, 0.98f, 1.07f};
    const double rate = double(steps.rate) / audio::kRate * kPitches[count % std::size(kPitches)];
    std::lock_guard<std::mutex> lock(g_steps_lock);
    if (g_playing.size() < 16) g_playing.push_back({choices[count % choices.size()], 0.0, rate, gain});
}

void LoadSteps(const std::filesystem::path& path, Steps& out) {
    std::ifstream file(path, std::ios::binary);
    char magic[8];
    uint32_t head[2];
    if (!file.read(magic, sizeof(magic)) || std::memcmp(magic, "B3TSTEP1", sizeof(magic))) return;
    if (!file.read(reinterpret_cast<char*>(head), sizeof(head)) || head[1] > 64) return;
    std::vector<std::array<uint32_t, 2>> entries(head[1]);
    if (!file.read(reinterpret_cast<char*>(entries.data()), std::streamsize(entries.size() * 8))) return;
    std::vector<Step> all;
    for (const auto& [samples, kind] : entries) {
        if (samples > 1u << 20) return;
        std::vector<int16_t> pcm(samples);
        if (!file.read(reinterpret_cast<char*>(pcm.data()), std::streamsize(samples * 2))) return;
        Step& step = all.emplace_back();
        step.kind = kind;
        float low = 0.0f;
        for (int16_t x : pcm) {
            low += (float(x) / 32768.0f - low) * kStepSoftness;
            step.samples.push_back(low);
        }
    }
    out.rate = head[0];
    out.all = std::move(all);
    audio::g_extra_mix = MixSteps;
}

std::unique_ptr<Animation> Load(const std::string& name) {
    std::ifstream file(app::ExeDir() / "mods" / name, std::ios::binary | std::ios::ate);
    if (!file) return nullptr;
    auto a = std::make_unique<Animation>();
    a->data.resize(size_t(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(a->data.data()), std::streamsize(a->data.size()));

    constexpr size_t kHeader = kMagicBytes + 7 * 4;
    size_t at = kHeader + kLods * 12;
    if (!file || a->data.size() < at || std::memcmp(a->data.data(), kMagic, kMagicBytes)) return nullptr;
    uint32_t head[3];
    std::memcpy(head, &a->data[kMagicBytes], sizeof(head));
    if (head[0] != kLods || head[1] != kClips || head[2] != kFrames) return nullptr;
    std::memcpy(&a->scale, &a->data[kMagicBytes + 12], 4);
    std::memcpy(a->offset.data(), &a->data[kMagicBytes + 16], 12);
    for (uint32_t i = 0; i < kLods; ++i) {
        Lod& lod = a->lods[i];
        std::memcpy(&lod, &a->data[kHeader + i * 12], 12);
        lod.keys = at;
        if (lod.count > 0x10000 || lod.vertices > kModelBytes ||
            lod.count * kVertexBytes > kModelBytes - lod.vertices)
            return nullptr;
        at += size_t(lod.count) * kKeyBytes * kFrames * kClips;
    }
    if (at != a->data.size()) return nullptr;
    LoadSteps((app::ExeDir() / "mods" / name).replace_extension(".steps"), a->steps);
    return a;
}

const Animation* Find(const uint8_t* base, uint32_t model) {
    using namespace ::mem;
    const uint32_t offset = model - (model >= kWriteCombineBase ? kWriteCombineBase : kContiguousBase);
    if (model < kContiguousBase || offset > kPhysicalSize - kModelBytes) return nullptr;
    if (std::memcmp(base + model + kModelTag, kMagic, kMagicBytes)) return nullptr;
    const char* tag = reinterpret_cast<const char*>(base + model + kModelTag + kMagicBytes);
    const std::string name(tag, strnlen(tag, 56));
    if (name.empty() || name.find("..") != std::string::npos || name.find(':') != std::string::npos ||
        name[0] == '/' || name[0] == '\\')
        return nullptr;

    static std::map<std::string, std::unique_ptr<Animation>> loaded;
    auto [it, added] = loaded.try_emplace(name);
    if (added) {
        it->second = Load(name);
        LOGR("mods: animation %s %s, %u footsteps", name.c_str(), it->second ? "loaded" : "not usable",
             it->second ? uint32_t(it->second->steps.all.size()) : 0u);
    }
    const Animation* a = it->second.get();
    if (!a) return nullptr;
    for (uint32_t i = 0; i < kLods; ++i)
        if (R32(model + kModelLods + i * 4) != model + a->lods[i].model) return nullptr;
    return a;
}

uint32_t PickClip(uint32_t current, float speed) {
    constexpr float kUp[] = {0.6f, 5.0f, 27.0f};
    constexpr float kDown[] = {0.3f, 4.0f, 23.0f};
    while (current < kClips - 1 && speed > kUp[current]) ++current;
    while (current > 0 && speed < kDown[current - 1]) --current;
    return current;
}

float CyclesPerSecond(float speed) {
    if (speed < 5.0f) return 0.5f + 0.1f * speed;
    return std::min(1.3f + (speed - 5.0f) * 0.02f, 2.5f);
}

bool Passed(float from, float to, float mark) {
    const float a = from - mark - std::floor(from - mark);
    return a + (to - from) >= 1.0f || a + (to - from) < 0.0f;
}

void Footsteps(const Animation& a, const CarState& s, uint32_t car, float turn) {
    if (s.clip == 0 || RF(car + kCarUp + 4) < 0.7f) return;
    const bool walking = s.clip == 1;
    const float first = (walking ? 4.5f : 7.3f) / float(kFrames);
    if (!Passed(s.run_phase, s.run_phase + turn, first) &&
        !Passed(s.run_phase, s.run_phase + turn, first + 0.5f))
        return;
    float d = 0.0f;
    for (uint32_t i = 0; i < 12; i += 4) {
        const float x = RF(car + kCarPosition + i) - RF(kCars + kCarPosition + i);
        d += x * x;
    }
    const float distance = std::sqrt(d) / 8.0f;
    const float gain = float(std::min(game::g_options.footstep_volume, 100u)) / 100.0f * kStepLoudness *
                       (walking ? 0.6f : 1.0f) / (1.0f + distance * distance);
    if (gain > 0.01f) PlayStep(a.steps, walking, gain);
}

bool Advance(const Animation& a, CarState& s, uint32_t car, uint32_t model) {
    const auto now = std::chrono::steady_clock::now();
    const std::array<float, 3> p = {RF(car + kCarPosition), RF(car + kCarPosition + 4),
                                    RF(car + kCarPosition + 8)};
    const std::array<float, 3> front = {RF(car + kCarFront), RF(car + kCarFront + 4),
                                        RF(car + kCarFront + 8)};
    if (s.model != model) {
        s = CarState{};
        s.model = model;
        s.time = now;
        s.position = p;
        s.front = front;
        return true;
    }

    const float dt = std::chrono::duration<float>(now - s.time).count();
    const std::array<float, 3> d = {p[0] - s.position[0], p[1] - s.position[1], p[2] - s.position[2]};
    const float moved = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (dt < 0.002f || (moved == 0.0f && s.speed > 3.0f)) return false;
    s.time = now;
    s.position = p;

    const float step = std::min(dt, 0.1f);
    if (!(moved < 20.0f))
        s.speed = 0.0f;
    else if (dt < 0.25f)
        s.speed += (moved / dt - s.speed) * std::min(step * 8.0f, 1.0f);

    const float direction = d[0] * front[0] + d[1] * front[1] + d[2] * front[2] < 0.0f ? -1.0f : 1.0f;
    float sideways = 0.0f;
    for (uint32_t i = 0; i < 3; ++i) sideways += (front[i] - s.front[i]) * RF(car + kCarSide + i * 4);
    s.front = front;
    const float acceleration = dt < 0.25f ? sideways / dt * s.speed * direction : 0.0f;
    const float lean = std::clamp(acceleration * kLeanPerAcceleration, -kMaxLean, kMaxLean);
    s.lean += (lean - s.lean) * std::min(step * 6.0f, 1.0f);

    const float turn = step * CyclesPerSecond(s.speed) * direction;
    Footsteps(a, s, car, turn);
    s.run_phase += turn;
    s.run_phase -= std::floor(s.run_phase);
    s.idle_phase += step * 0.35f;
    s.idle_phase -= std::floor(s.idle_phase);

    s.clip = PickClip(s.clip, s.speed);
    float total = 0.0f;
    for (uint32_t i = 0; i < kClips; ++i) {
        const float target = i == s.clip ? 1.0f : 0.0f;
        const float limit = step * 5.0f;
        s.weights[i] += std::clamp(target - s.weights[i], -limit, limit);
        total += s.weights[i];
    }
    for (float& w : s.weights) w /= total;
    return true;
}

void Pose(uint8_t* base, const Animation& a, const CarState& s) {
    struct Key {
        size_t frame;
        float weight;
    };
    std::array<Key, kClips * 2> keys;
    uint32_t key_count = 0;
    for (uint32_t c = 0; c < kClips; ++c) {
        if (s.weights[c] < 0.001f) continue;
        const float t = (c == 0 ? s.idle_phase : s.run_phase) * float(kFrames);
        const uint32_t f = uint32_t(t) % kFrames;
        const float mix = t - std::floor(t);
        keys[key_count++] = {size_t(c) * kFrames + f, s.weights[c] * (1.0f - mix)};
        keys[key_count++] = {size_t(c) * kFrames + (f + 1) % kFrames, s.weights[c] * mix};
    }

    const float lean_sin = std::sin(s.lean);
    const float lean_cos = std::cos(s.lean);
    for (const Lod& lod : a.lods) {
        uint8_t* out = base + s.model + lod.vertices;
        for (uint32_t v = 0; v < lod.count; ++v, out += kVertexBytes) {
            float p[3] = {};
            float n[3] = {};
            for (uint32_t k = 0; k < key_count; ++k) {
                const uint8_t* in = &a.data[lod.keys + (keys[k].frame * lod.count + v) * kKeyBytes];
                int16_t q[3];
                std::memcpy(q, in, sizeof(q));
                for (int i = 0; i < 3; ++i) {
                    p[i] += float(q[i]) * keys[k].weight;
                    n[i] += float(int8_t(in[6 + i])) * keys[k].weight;
                }
            }
            for (int i = 0; i < 3; ++i) p[i] = p[i] * a.scale + a.offset[i];
            const float height = p[1] - kGround;
            p[1] = kGround + height * lean_cos - p[0] * lean_sin;
            p[0] = p[0] * lean_cos + height * lean_sin;
            const float up = n[1];
            n[1] = up * lean_cos - n[0] * lean_sin;
            n[0] = n[0] * lean_cos + up * lean_sin;
            const float inverse = 1.0f / std::max(std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), 1e-3f);
            const uint32_t normal = (uint32_t(int32_t(n[0] * inverse * 1023.0f)) & 0x7FF) |
                                    (uint32_t(int32_t(n[1] * inverse * 1023.0f)) & 0x7FF) << 11 |
                                    (uint32_t(int32_t(n[2] * inverse * 511.0f)) & 0x3FF) << 22;
            std::memcpy(out, p, sizeof(p));
            std::memcpy(out + sizeof(p), &normal, sizeof(normal));
        }
    }
}

void AnimateCars(uint8_t* base) {
    uint32_t index = 0;
    for (const CarGroup& group : kCarGroups) {
        for (uint32_t i = 0; i < group.count; ++i) {
            CarState& state = g_states[index++];
            const uint32_t car = group.first + i * group.bytes;
            const uint32_t model = R32(car + kCarModel);
            const Animation* a = R32(car + kCarLoadState) == kCarLoaded ? Find(base, model) : nullptr;
            if (!a)
                state.model = 0;
            else if (Advance(*a, state, car, model))
                Pose(base, *a, state);
        }
    }
}

class SmallShadow {
public:
    SmallShadow(const uint8_t* base, uint32_t model) {
        if (!Find(base, model)) return;
        Set(model + kBoundsMax, kShadowHalfWidth);
        Set(model + kBoundsMax + 8, kShadowHalfLength);
        Set(model + kBoundsMin, -kShadowHalfWidth);
        Set(model + kBoundsMin + 8, -kShadowHalfLength);
        Set(model + kFrontWheelZ, kShadowInnerLength);
        Set(model + kWheelZ + uint32_t(base[model + kWheelCount]) * 0x40, -kShadowInnerLength);
    }
    ~SmallShadow() {
        while (count_) {
            --count_;
            W32(saved_[count_].va, saved_[count_].value);
        }
    }
    SmallShadow(const SmallShadow&) = delete;
    SmallShadow& operator=(const SmallShadow&) = delete;

private:
    struct Saved {
        uint32_t va;
        uint32_t value;
    };
    void Set(uint32_t va, float v) {
        saved_[count_++] = {va, R32(va)};
        WF(va, v);
    }
    std::array<Saved, 6> saved_;
    uint32_t count_ = 0;
};

}

X86_FUNC(sub_001AE340) {
    AnimateCars(base);
    __imp__sub_001AE340(ctx, base);
}

X86_FUNC(sub_001AE6F0) {
    AnimateCars(base);
    __imp__sub_001AE6F0(ctx, base);
}

X86_FUNC(sub_0019A7C0) {
    SmallShadow shadow(base, R32(ctx.eax + 0x40));
    __imp__sub_0019A7C0(ctx, base);
}

X86_FUNC(sub_0019A3E0) {
    SmallShadow shadow(base, R32(R32(kCarList + ctx.ecx * 4) + kCarModel));
    __imp__sub_0019A3E0(ctx, base);
}
