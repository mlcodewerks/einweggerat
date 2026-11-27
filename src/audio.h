#pragma once
#include "common.h"
#include "dsp_chain.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
class Audio {
  public:
    ~Audio() { stop(); }
    void start(double rate);
    void stop();
    void clear();
    void set_playback_enabled(bool enabled);
    void begin_frame();
    bool buffer_status(double fps, unsigned &occupancy, bool &underrun_likely);
    size_t push(const int16_t *samples, size_t frames);
    double queued_seconds();
    std::string error();
    bool running() const { return active; }
    dsp_chain dsp;
    std::atomic<uint64_t> underruns{0}, underrun_events{0}, dropped{0}, producer_timeouts{0};

  private:
    std::mutex lifecycle_mutex, producer_mutex, mutex;
    std::condition_variable space_available;
    std::thread thread;
    HANDLE wake_event = nullptr;
    std::vector<int16_t> ring, processed;
    size_t read_pos = 0, queued = 0, reserve = 0, max_reserve = 0;
    double source_rate = 48000, step = 1, phase = 0;
    unsigned stream_rate = 48000, fade_remaining = 0;
    int16_t last_sample[2]{};
    bool playback_enabled = true, playback_started = false, starved = false;
    uint64_t generation = 0, dsp_generation = 0;
    std::chrono::steady_clock::time_point frame_deadline{};
    std::string last_error;
    std::atomic<bool> active{false};
    void stop_worker();
    void clear_queue();
    void render_pcm(int16_t *output, size_t frames);
    void worker(std::promise<void> ready);
};
