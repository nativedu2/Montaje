#include "AudioOut.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#elif defined(MJ_ALSA)
#include <alsa/asoundlib.h>
#endif

namespace mj {

static long long nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static constexpr int BLOCK = 1024, NBUF = 4;

AudioOut::~AudioOut() { stop(); }

bool AudioOut::start(int sampleRate, Fill fill) {
    stop();
    fill_ = std::move(fill);
    rate_ = sampleRate;
    written_ = 0;
    quit_ = false;
    device_ = false;
#ifdef _WIN32
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = DWORD(sampleRate);
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * 4;
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT h = nullptr;
    if (waveOutOpen(&h, WAVE_MAPPER, &wf, DWORD_PTR(ev), 0, CALLBACK_EVENT) == MMSYSERR_NOERROR) {
        handle_ = h;
        event_ = ev;
        device_ = true;
    } else {
        CloseHandle(ev);
    }
#elif defined(MJ_ALSA)
    snd_pcm_t *pcm = nullptr;
    if (snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) == 0) {
        if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, unsigned(sampleRate), 1,
                               80000) == 0) {
            handle_ = pcm;
            device_ = true;
        } else {
            snd_pcm_close(pcm);
        }
    }
#endif
    startNs_ = nowNs();
    running_ = true;
    th_ = std::thread([this] { loop(); });
    return device_;
}

void AudioOut::stop() {
    if (!running_ && !th_.joinable()) return;
    quit_ = true;
#ifdef _WIN32
    if (event_) SetEvent(HANDLE(event_));
#endif
    if (th_.joinable()) th_.join();
#ifdef _WIN32
    if (handle_) {
        waveOutReset(HWAVEOUT(handle_));
        waveOutClose(HWAVEOUT(handle_));
    }
    if (event_) CloseHandle(HANDLE(event_));
    event_ = nullptr;
#elif defined(MJ_ALSA)
    if (handle_) {
        snd_pcm_drop(static_cast<snd_pcm_t *>(handle_));
        snd_pcm_close(static_cast<snd_pcm_t *>(handle_));
    }
#endif
    handle_ = nullptr;
    running_ = false;
}

static void toS16(const float *in, int16_t *out, int n) {
    for (int i = 0; i < n; ++i) out[i] = int16_t(std::lround(std::clamp(in[i], -1.0f, 1.0f) * 32767.0f));
}

void AudioOut::loop() {
    std::vector<float> f(BLOCK * 2);
    if (!device_) {
        // No sound card: keep the clock running in real time so video playback still works.
        while (!quit_) {
            long long due = (nowNs() - startNs_) * rate_ / 1000000000LL;
            while (written_ < due + BLOCK) {
                fill_(f.data(), BLOCK);
                written_ += BLOCK;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return;
    }
#ifdef _WIN32
    HWAVEOUT h = HWAVEOUT(handle_);
    std::vector<std::vector<int16_t>> bufs(NBUF, std::vector<int16_t>(BLOCK * 2));
    std::vector<WAVEHDR> hdr(NBUF);
    for (int i = 0; i < NBUF; ++i) {
        hdr[size_t(i)] = {};
        hdr[size_t(i)].lpData = reinterpret_cast<LPSTR>(bufs[size_t(i)].data());
        hdr[size_t(i)].dwBufferLength = BLOCK * 4;
        waveOutPrepareHeader(h, &hdr[size_t(i)], sizeof(WAVEHDR));
        hdr[size_t(i)].dwFlags |= WHDR_DONE;
    }
    while (!quit_) {
        for (int i = 0; i < NBUF && !quit_; ++i) {
            auto &hd = hdr[size_t(i)];
            if (!(hd.dwFlags & WHDR_DONE)) continue;
            fill_(f.data(), BLOCK);
            toS16(f.data(), bufs[size_t(i)].data(), BLOCK * 2);
            hd.dwFlags &= ~DWORD(WHDR_DONE);
            waveOutWrite(h, &hd, sizeof(WAVEHDR));
            written_ += BLOCK;
        }
        WaitForSingleObject(HANDLE(event_), 50);
    }
    waveOutReset(h);
    for (auto &hd : hdr) waveOutUnprepareHeader(h, &hd, sizeof(WAVEHDR));
#elif defined(MJ_ALSA)
    auto *pcm = static_cast<snd_pcm_t *>(handle_);
    std::vector<int16_t> s(BLOCK * 2);
    while (!quit_) {
        fill_(f.data(), BLOCK);
        toS16(f.data(), s.data(), BLOCK * 2);
        int off = 0;
        while (off < BLOCK && !quit_) {
            snd_pcm_sframes_t r = snd_pcm_writei(pcm, s.data() + off * 2, snd_pcm_uframes_t(BLOCK - off));
            if (r < 0) r = snd_pcm_recover(pcm, int(r), 1) < 0 ? -1 : 0;
            if (r < 0) {
                quit_ = true;
                break;
            }
            off += int(r);
        }
        written_ += BLOCK;
    }
#endif
}

long long AudioOut::played() const {
    if (!running_) return written_;
#ifdef _WIN32
    if (device_ && handle_) {
        MMTIME t{};
        t.wType = TIME_SAMPLES;
        if (waveOutGetPosition(HWAVEOUT(handle_), &t, sizeof t) == MMSYSERR_NOERROR && t.wType == TIME_SAMPLES) return t.u.sample;
    }
#elif defined(MJ_ALSA)
    if (device_ && handle_) {
        snd_pcm_sframes_t d = 0;
        if (snd_pcm_delay(static_cast<snd_pcm_t *>(handle_), &d) == 0) return std::max(0LL, written_.load() - (long long)d);
    }
#endif
    if (!device_) return (nowNs() - startNs_) * rate_ / 1000000000LL;
    return std::max(0LL, written_.load() - BLOCK * NBUF);
}

}  // namespace mj
