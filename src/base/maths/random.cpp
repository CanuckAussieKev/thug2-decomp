#include <cstdint>

#include "base/maths/random.h"

namespace maths {

namespace {

// State of one random stream. The original keeps the two streams in globals at 0x00690FC8-0x00690FDC.
struct RandomState {
    uint32_t add;
    uint32_t mul;
    uint32_t value;
};

RandomState& stream1()
{
    static RandomState stream1{};
    return stream1;
}
RandomState& stream2()
{
    static RandomState stream2{};
    return stream2;
}

constexpr uint32_t kInitialMul = 0x12B9B0A1;
constexpr uint32_t kInitialAdd = 0x0AA2FB3F;
constexpr int kAddStep = 0x10101010;
constexpr int kSampleMask = 0xFFFF; // a stream's sample is its low 16 bits
constexpr int kSampleBits = 16;
constexpr float kSpreadScale = 0.0002F; // 1 / 5000: the centred sample's range to +/-1
constexpr int kSpreadSamples = 10000;   // signed_spread's sample range

// Advance a stream and return its new 16-bit sample.
uint32_t get_next(RandomState& state)
{
    state.value = (state.mul * state.value) + state.add;
    auto v = static_cast<int32_t>(state.value);
    state.mul = (state.mul ^ state.value) + static_cast<uint32_t>(v >> 4);
    state.add = state.add - kAddStep + static_cast<uint32_t>(v >> 3);
    return state.value & kSampleMask;
}

int scale_tool(uint32_t sample, int limit)
{
    return static_cast<int>(sample * static_cast<uint32_t>(limit)) >> kSampleBits;
}

} // namespace

namespace {
SeedListener& seed_listener()
{
    static SeedListener listener = nullptr;
    return listener;
}
} // namespace

void set_seed_listener(SeedListener listener) { seed_listener() = listener; }

// 0x00403DA0
void seed_random(uint32_t seed)
{
    stream1() = {.add = kInitialAdd, .mul = kInitialMul, .value = seed};
    stream2() = {.add = kInitialAdd, .mul = kInitialMul, .value = seed};
    if (const SeedListener listener = seed_listener()) { // NOT ORIGINAL (random.h set_seed_listener)
        listener(seed);
    }
}

namespace {
DrawListener& draw_listener()
{
    static DrawListener listener = nullptr;
    return listener;
}

StreamRouter& stream_router()
{
    static StreamRouter router = nullptr;
    return router;
}

StreamRouter& keyed_router()
{
    static StreamRouter router = nullptr;
    return router;
}

// NOT ORIGINAL (random.h set_keyed_router / set_stream_router) - stream `which` (0 the first, 1 the second) of the
// streams the keyed router or the router gives the code drawing now: advanced and its sample returned (true; `keyed`
// set when the keyed router gave them), or false - the game's stream draws
bool routed_sample(int which, uint32_t* sample, bool* keyed)
{
    const StreamRouter keyer = keyed_router();
    RandomStreams* own = keyer != nullptr ? keyer() : nullptr;
    *keyed = own != nullptr;
    if (own == nullptr) {
        const StreamRouter router = stream_router();
        own = router != nullptr ? router() : nullptr;
    }
    if (own == nullptr) {
        return false;
    }
    const auto at = static_cast<std::size_t>(which) * 3U;
    RandomState state{.add = (*own)[at], .mul = (*own)[at + 1], .value = (*own)[at + 2]};
    *sample = get_next(state);
    (*own)[at] = state.add;
    (*own)[at + 1] = state.mul;
    (*own)[at + 2] = state.value;
    return true;
}
} // namespace

void set_draw_listener(DrawListener listener) { draw_listener() = listener; }
void set_stream_router(StreamRouter router) { stream_router() = router; }
void set_keyed_router(StreamRouter router) { keyed_router() = router; }

// 0x00403DE0
int rnd(int limit)
{
    uint32_t sample = 0;
    bool keyed = false;
    if (routed_sample(0, &sample, &keyed)) { // NOT ORIGINAL (random.h set_keyed_router / set_stream_router)
        const int result = scale_tool(sample, limit);
        if (const DrawListener listener = draw_listener(); keyed && listener != nullptr) {
            listener(0, limit, result);
        }
        return result;
    }
    const int result = scale_tool(get_next(stream1()), limit);
    if (const DrawListener listener = draw_listener()) { // NOT ORIGINAL (random.h)
        listener(0, limit, result);
    }
    return result;
}

// 0x00403E30
int roll_side_stream(int limit)
{
    uint32_t sample = 0;
    bool keyed = false;
    if (routed_sample(1, &sample, &keyed)) { // NOT ORIGINAL (random.h set_keyed_router / set_stream_router)
        const int result = scale_tool(sample, limit);
        if (const DrawListener listener = draw_listener(); keyed && listener != nullptr) {
            listener(1, limit, result);
        }
        return result;
    }
    const int result = scale_tool(get_next(stream2()), limit);
    if (const DrawListener listener = draw_listener()) { // NOT ORIGINAL (random.h)
        listener(1, limit, result);
    }
    return result;
}

// 0x00403E80
float signed_spread(float range) { return static_cast<float>(plus_or_minus_exact(range)); }

// (0x00403E80's result as the x87 leaves it in ST0, not stored)
X87 plus_or_minus_exact(float range)
{
    // A sample in [0, 10000), centred on 0 and scaled so that +/-5000 maps to +/-range.
    uint32_t routed = 0;
    int sample = 0;
    bool keyed = false;
    if (routed_sample(0, &routed, &keyed)) { // NOT ORIGINAL (random.h set_keyed_router / set_stream_router)
        sample = scale_tool(routed, kSpreadSamples);
        if (const DrawListener listener = draw_listener(); keyed && listener != nullptr) {
            listener(0, kSpreadSamples, sample);
        }
    } else {
        sample = scale_tool(get_next(stream1()), kSpreadSamples);
        if (const DrawListener listener = draw_listener()) { // NOT ORIGINAL (random.h)
            listener(0, kSpreadSamples, sample);
        }
    }
    const X87 centred = X87(sample) - 5000.0F;
    return centred * range * kSpreadScale;
}

RandomStreams random_streams()
{
    return {stream1().add, stream1().mul, stream1().value, stream2().add, stream2().mul, stream2().value};
}

void set_random_streams(const RandomStreams& streams)
{
    const auto& [add1, mul1, value1, add2, mul2, value2] = streams;
    stream1() = {.add = add1, .mul = mul1, .value = value1};
    stream2() = {.add = add2, .mul = mul2, .value = value2};
}

RandomStreams seeded_streams(uint32_t seed)
{
    return {kInitialAdd, kInitialMul, seed, kInitialAdd, kInitialMul, seed};
}

OwnStreams::OwnStreams(RandomStreams& own)
    : own_(&own), game_(random_streams()), listener_(draw_listener()), router_(stream_router()), keyed_(keyed_router())
{
    set_random_streams(own);
    draw_listener() = nullptr;
    stream_router() = nullptr; // (round PHYS19: its own streams, whoever draws)
    keyed_router() = nullptr;
}

OwnStreams::~OwnStreams()
{
    *own_ = random_streams();
    set_random_streams(game_);
    draw_listener() = listener_;
    stream_router() = router_;
    keyed_router() = keyed_;
}

} // namespace maths
