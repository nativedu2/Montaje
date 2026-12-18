// Sound card output: WinMM waveOut on Windows, ALSA on Linux. A thread pulls blocks from a callback.
#pragma once
#include <atomic>
#include <functional>
#include <thread>
#include <vector>

namespace mj {

class AudioOut {
public:
    using Fill = std::function<void(float *interleavedStereo, int frames)>;
    AudioOut() = default;
    ~AudioOut();
    // Starts playing; `fill` is called from the audio thread. Returns false when no device could be opened.
    bool start(int sampleRate, Fill fill);
    void stop();
    bool running() const { return running_; }
    // Sample frames that have actually come out of the speakers since start() (or an estimate without a device).
    long long played() const;
    int rate() const { return rate_; }

private:
    void loop();
    Fill fill_;
    std::thread th_;
    std::atomic<bool> running_{false}, quit_{false};
    std::atomic<long long> written_{0};
    int rate_ = 48000;
    void *handle_ = nullptr;
    void *event_ = nullptr;
    long long startNs_ = 0;
    bool device_ = false;
};

}  // namespace mj
