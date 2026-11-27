#include "audio.h"
#include <audioclient.h>
#include <avrt.h>
#include <cmath>
#include <mmdeviceapi.h>

namespace {
constexpr size_t channels = 2;
constexpr unsigned fade_frames = 64;
constexpr double rate_delta = 0.005;
constexpr auto write_budget = std::chrono::milliseconds(250);
using Clock = std::chrono::steady_clock;
}

void Audio::start(double new_rate) {
    if (!std::isfinite(new_rate) || new_rate < 8000 || new_rate > 384000)
        throw std::runtime_error("Unsupported audio rate");

    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
    const bool was_active = active;
    if (was_active && source_rate == new_rate)
        return;

    // Keep the power-of-two FIFO sizing and reserve durations used by wtweg.
    size_t capacity = 1;
    while (capacity <= size_t(std::ceil(new_rate * 0.256)))
        capacity *= 2;
    std::vector<int16_t> replacement(capacity * channels);
    stop_worker();

    try {
        {
            std::lock_guard<std::mutex> producer_lock(producer_mutex);
            dsp.reset(float(new_rate));
            std::lock_guard<std::mutex> lock(mutex);
            source_rate = new_rate;
            stream_rate = unsigned(std::lround(new_rate));
            ring = std::move(replacement);
            reserve = size_t(std::ceil(source_rate * 0.160));
            max_reserve = size_t(std::ceil(source_rate * 0.192));
            clear_queue();
            dsp_generation = generation;
            if (!was_active) {
                underruns = 0;
                underrun_events = 0;
                dropped = 0;
                producer_timeouts = 0;
            }
            wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!wake_event)
                throw std::runtime_error("Cannot create WASAPI wake event");
        }
        std::promise<void> ready;
        auto result = ready.get_future();
        thread = std::thread(&Audio::worker, this, std::move(ready));
        result.get();
    } catch (...) {
        stop_worker();
        throw;
    }
}

void Audio::stop() {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
    stop_worker();
}

void Audio::stop_worker() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        active = false;
        clear_queue();
    }
    space_available.notify_all();
    if (thread.joinable())
        thread.join();
    std::lock_guard<std::mutex> producer_lock(producer_mutex);
    std::lock_guard<std::mutex> lock(mutex);
    if (wake_event)
        CloseHandle(wake_event);
    wake_event = nullptr;
}

void Audio::clear_queue() {
    queued = read_pos = 0;
    playback_started = starved = false;
    frame_deadline = {};
    step = source_rate / stream_rate;
    phase = 0;
    fade_remaining = fade_frames;
    last_sample[0] = last_sample[1] = 0;
    // Cancel writes in progress and tell the worker to flush the endpoint buffer.
    ++generation;
    if (wake_event)
        SetEvent(wake_event);
}

void Audio::clear() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        clear_queue();
    }
    space_available.notify_all();
}

void Audio::set_playback_enabled(bool enabled) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (enabled == playback_enabled)
            return;
        playback_enabled = enabled;
        clear_queue();
    }
    space_available.notify_all();
}

void Audio::begin_frame() {
    std::lock_guard<std::mutex> lock(mutex);
    if (!active || !playback_enabled)
        return;
    frame_deadline = Clock::now() + write_budget;
    // Compare free space with half the actual FIFO. The resampler advances
    // in source frames per output frame, the inverse of the correction ratio.
    const double direction = 1.0 - 2.0 * queued / (ring.size() / channels);
    const double correction = playback_started ? 1.0 + rate_delta * direction : 1.0;
    step = (source_rate / stream_rate) / correction;
}

bool Audio::buffer_status(double fps, unsigned &occupancy, bool &underrun_likely) {
    std::lock_guard<std::mutex> lock(mutex);
    const bool enabled = active && playback_enabled;
    occupancy = enabled ? unsigned(100 * queued / (ring.size() / channels)) : 0;
    underrun_likely = enabled && (!playback_started || starved || (fps > 0 && queued < source_rate / fps));
    return enabled;
}

std::string Audio::error() {
    std::lock_guard<std::mutex> lock(mutex);
    return last_error;
}

double Audio::queued_seconds() {
    std::lock_guard<std::mutex> lock(mutex);
    return queued / source_rate;
}

size_t Audio::push(const int16_t *samples, size_t frames) {
    if (!samples || !frames || frames > std::numeric_limits<size_t>::max() / (channels * sizeof(int16_t)))
        return frames;

    std::lock_guard<std::mutex> producer_lock(producer_mutex);
    std::unique_lock<std::mutex> lock(mutex);
    if (!active || !playback_enabled)
        return frames;
    const auto write_generation = generation;
    const auto rate = source_rate;
    auto deadline = Clock::now() + write_budget;
    if (frame_deadline != Clock::time_point{})
        deadline = std::min(deadline, frame_deadline);
    lock.unlock();

    if (dsp_generation != write_generation) {
        dsp.reset(float(rate));
        dsp_generation = write_generation;
    }
    dsp.process(samples, frames, processed);

    lock.lock();
    const size_t capacity = ring.size() / channels;
    const size_t wanted = processed.size() / channels;
    for (size_t offset = 0; offset < wanted;) {
        if (!space_available.wait_until(lock, deadline, [&] {
                return !active || generation != write_generation || queued < capacity;
            })) {
            ++producer_timeouts;
            dropped += wanted - offset;
            break;
        }
        if (!active || generation != write_generation)
            break;
        const size_t write_pos = (read_pos + queued) & (capacity - 1);
        const size_t take = std::min({wanted - offset, capacity - queued, capacity - write_pos});
        std::copy_n(processed.data() + offset * channels, take * channels, ring.data() + write_pos * channels);
        queued += take;
        offset += take;
        if (!playback_started && queued >= reserve)
            SetEvent(wake_event);
    }
    return frames;
}

void Audio::render_pcm(int16_t *output, size_t frames) {
    // WASAPI handles endpoint format conversion. This near-unity interpolation
    // preserves fractional core rates and lets the FIFO correct clock drift.
    const size_t mask = ring.size() / channels - 1;
    if (starved && queued >= reserve / 2)
        starved = false;

    size_t played = 0;
    for (; played < frames && queued; ++played) {
        const size_t next = queued > 1 ? (read_pos + 1) & mask : read_pos;
        for (size_t channel = 0; channel < channels; ++channel) {
            const int first = ring[read_pos * channels + channel];
            const int second = ring[next * channels + channel];
            int sample = int(std::lround(first + (second - first) * phase));
            if (fade_remaining)
                sample = sample * int(fade_frames - fade_remaining) / int(fade_frames);
            output[played * channels + channel] = last_sample[channel] = int16_t(sample);
        }
        if (fade_remaining)
            --fade_remaining;
        phase += step;
        const auto advance = size_t(phase);
        phase -= advance;
        const size_t consumed = std::min(advance, queued);
        read_pos = (read_pos + consumed) & mask;
        queued -= consumed;
    }
    if (played == frames)
        return;

    underruns += frames - played;
    if (!starved) {
        ++underrun_events;
        starved = true;
        reserve = max_reserve;
    }
    const size_t tail = std::min<size_t>(fade_frames, frames - played);
    for (size_t i = 0; i < tail; ++i)
        for (size_t channel = 0; channel < channels; ++channel)
            output[(played + i) * channels + channel] =
                int16_t(int(last_sample[channel]) * int(tail - i - 1) / int(tail));
    std::fill(output + (played + tail) * channels, output + frames * channels, int16_t(0));
    last_sample[0] = last_sample[1] = 0;
    fade_remaining = fade_frames;
    phase = 0;
}

void Audio::worker(std::promise<void> ready) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HANDLE event = nullptr, priority = nullptr;
    bool signalled = false;
    try {
        check(com, "Initialize WASAPI COM");
        ComPtr<IMMDeviceEnumerator> enumerator;
        check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)),
              "WASAPI enumerator");
        ComPtr<IMMDevice> endpoint;
        check(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint), "Default audio endpoint");
        ComPtr<IAudioClient> client;
        check(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                 reinterpret_cast<void **>(client.GetAddressOf())),
              "WASAPI client");
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = channels;
        format.nSamplesPerSec = stream_rate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = channels * sizeof(int16_t);
        format.nAvgBytesPerSec = stream_rate * format.nBlockAlign;
        check(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                 AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                     AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                 0, 0, &format, nullptr),
              "WASAPI shared PCM stream");
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event)
            throw std::runtime_error("WASAPI event creation failed");
        check(client->SetEventHandle(event), "WASAPI event handle");
        ComPtr<IAudioRenderClient> render;
        check(client->GetService(IID_PPV_ARGS(&render)), "WASAPI render service");
        UINT32 capacity = 0;
        check(client->GetBufferSize(&capacity), "WASAPI buffer size");
        DWORD task = 0;
        priority = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        uint64_t device_generation;
        {
            std::lock_guard<std::mutex> lock(mutex);
            device_generation = generation;
            last_error.clear();
            active = true;
        }
        ready.set_value();
        signalled = true;

        HANDLE handles[] = {wake_event, event};
        bool started = false;
        for (;;) {
            if (WaitForMultipleObjects(2, handles, FALSE, started ? 2000 : INFINITE) == WAIT_FAILED)
                throw std::runtime_error("WASAPI event wait failed");
            std::unique_lock<std::mutex> lock(mutex);
            if (!active)
                break;
            if (device_generation != generation) {
                if (started) {
                    check(client->Stop(), "Stop WASAPI for flush");
                    check(client->Reset(), "Flush WASAPI");
                    started = false;
                }
                device_generation = generation;
            }
            if (!playback_enabled || (!started && queued < reserve))
                continue;

            UINT32 padding = 0;
            if (started)
                check(client->GetCurrentPadding(&padding), "WASAPI padding");
            const UINT32 available = capacity - std::min(capacity, padding);
            if (!available)
                continue;
            BYTE *output = nullptr;
            check(render->GetBuffer(available, &output), "WASAPI buffer");
            render_pcm(reinterpret_cast<int16_t *>(output), available);
            check(render->ReleaseBuffer(available, 0), "WASAPI submit");
            if (!started) {
                ResetEvent(event);
                check(client->Start(), "Start WASAPI");
                started = playback_started = true;
            }
            lock.unlock();
            space_available.notify_one();
        }
        if (started)
            client->Stop();
    } catch (const std::exception &failure) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            last_error = failure.what();
            active = false;
            clear_queue();
        }
        space_available.notify_all();
        if (!signalled)
            ready.set_exception(std::current_exception());
    }
    if (priority)
        AvRevertMmThreadCharacteristics(priority);
    if (event)
        CloseHandle(event);
    if (SUCCEEDED(com))
        CoUninitialize();
}
