// NOT ORIGINAL - the client's reading of the host's clock stamps. See net_stamps.h.

#include "engine/net/net_stamps.h"

namespace net::stamps {

namespace {
constexpr uint32_t kStampSpan = 0x10000; // (stamps are 16-bit on the wire)
constexpr uint8_t kRunFar = 1;
constexpr uint8_t kRunLate = 2;

// `stamp` added to the run of its kind; true when the run is long enough to be believed (the run starts again).
bool extend_run(Run& run, uint8_t kind, uint16_t stamp)
{
    const auto step = static_cast<uint16_t>(stamp - run.last);
    if (run.kind == kind && step >= 1 && step <= kRunStep) {
        ++run.count;
    } else {
        run.kind = kind;
        run.count = 1;
    }
    run.last = stamp;
    if (run.count >= kConfirmRun) {
        run = Run{};
        return true;
    }
    return false;
}
} // namespace

Outcome track(uint32_t& newest, Run& run, uint16_t stamp)
{
    if (newest == 0) {
        newest = stamp;
        return {};
    }
    const uint32_t ahead = (stamp - newest) & (kStampSpan - 1);
    if (ahead == 0) {
        return {.result = Result::kRepeat};
    }
    if (ahead <= kAheadLimit) {
        newest = stamp;
        run = Run{};
        return {.result = Result::kFresh, .skipped = ahead - 1};
    }
    const uint32_t behind = kStampSpan - ahead;
    const bool late = behind <= kWindow;
    if (extend_run(run, late ? kRunLate : kRunFar, stamp)) {
        newest = stamp; // (a run confirmed: the real clock is there)
        return {};
    }
    return {.result = late ? Result::kLate : Result::kFarAhead};
}

} // namespace net::stamps
