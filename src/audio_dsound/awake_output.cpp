// NOT ORIGINAL - the playback device woken ahead: see awake_output.h.
#include "audio_dsound/awake_output.h"

#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>

#include <future>
#include <memory>
#include <thread>

#include "base/core/raw_view.h"
#include "base/util/com_ptr.h"
#include "platform/startup_timeline.h"

namespace audio::dsound {

namespace {

// The default playback device's stream started with nothing in it but silence; false when any step fails (no device: the
// game's own sounds then find that out for themselves).
bool start_silence(util::ComPtr<IAudioClient>* client)
{
    constexpr REFERENCE_TIME kBufferTime = 1000000; // (a tenth of a second, in 100 ns)
    util::ComPtr<IMMDeviceEnumerator> devices;
    util::ComPtr<IMMDevice> device;
    util::ComPtr<IAudioRenderClient> render;
    WAVEFORMATEX* format = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                raw::as<void*>(devices.put()))) ||
        FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, device.put())) ||
        FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, raw::as<void*>(client->put()))) ||
        FAILED((*client)->GetMixFormat(&format))) {
        return false;
    }
    const HRESULT made = (*client)->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kBufferTime, 0, format, nullptr);
    CoTaskMemFree(format);
    UINT32 frames = 0;
    BYTE* samples = nullptr;
    return SUCCEEDED(made) && SUCCEEDED((*client)->GetBufferSize(&frames)) &&
           SUCCEEDED((*client)->GetService(__uuidof(IAudioRenderClient), raw::as<void*>(render.put()))) &&
           SUCCEEDED(render->GetBuffer(frames, &samples)) &&
           SUCCEEDED(render->ReleaseBuffer(frames, AUDCLNT_BUFFERFLAGS_SILENT)) && SUCCEEDED((*client)->Start());
}

} // namespace

// The thread owns the stream: made, kept and let go of on it (COM set up for it alone).
struct AwakeOutput::Stream {
    std::promise<void> over;
    std::thread thread;
};

AwakeOutput::AwakeOutput() : stream_(std::make_unique<Stream>())
{
    stream_->thread = std::thread([over = stream_->over.get_future()] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            util::ComPtr<IAudioClient> client;
            if (start_silence(&client)) {
                startup_timeline::mark("the playback device awake (on its thread)");
                over.wait();
                client->Stop();
            }
        }
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
    });
}

AwakeOutput::~AwakeOutput()
{
    stream_->over.set_value();
    stream_->thread.join();
}

} // namespace audio::dsound
