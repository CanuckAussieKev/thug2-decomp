#pragma once

// NOT ORIGINAL - (round FASTBOOT) the playback device woken ahead. The first sound a run plays starts Windows' audio
// stream, and with the device asleep DirectSound's Play holds the game's thread - and every other DirectSound call of the
// process - for a second and more: the front end's first screen waited for its own sound. A silent stream of our own
// (WASAPI, shared mode), begun on a thread when the output is opened, has the device running by then.
#include <memory>

namespace audio::dsound {

class AwakeOutput {
public:
    AwakeOutput();
    AwakeOutput(const AwakeOutput&) = delete;
    AwakeOutput& operator=(const AwakeOutput&) = delete;
    AwakeOutput(AwakeOutput&&) = delete;
    AwakeOutput& operator=(AwakeOutput&&) = delete;
    ~AwakeOutput(); // (the stream stopped: waits for its start, if it is still under way)

private:
    struct Stream;
    std::unique_ptr<Stream> stream_;
};

} // namespace audio::dsound
