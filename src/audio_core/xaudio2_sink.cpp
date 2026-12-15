// Copyright 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar)
// Refer to the license.txt file included.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>
#include <windows.h>
#include <xaudio2.h>
#include "audio_core/audio_types.h"
#include "audio_core/xaudio2_sink.h"
#include "common/logging/log.h"

#pragma comment(lib, "xaudio2.lib")

namespace AudioCore {

void (*g_gv_sound_log)(const char*) = nullptr;

struct XAudio2Sink::Impl {
    IXAudio2* xa = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SourceVoice* voice = nullptr;
    std::thread feeder;
    std::atomic_bool quit{false};
    std::mutex cb_lock;
    std::function<void(s16*, std::size_t)> cb;
    static constexpr int kBuffers = 4;
    std::size_t frames = 0;
    std::vector<s16> bufs[kBuffers];
};

XAudio2Sink::XAudio2Sink(std::string) : impl(std::make_unique<Impl>()) {
    Impl* m = impl.get();
    if (FAILED(XAudio2Create(&m->xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
        FAILED(m->xa->CreateMasteringVoice(&m->master))) {
        LOG_CRITICAL(Audio_Sink, "XAudio2 could not start: no sound");
        return;
    }
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = native_sample_rate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = native_sample_rate * 4;
    if (FAILED(m->xa->CreateSourceVoice(&m->voice, &wf))) {
        LOG_CRITICAL(Audio_Sink, "XAudio2 has no voice: no sound");
        return;
    }
    m->frames = native_sample_rate / 200; // 5 ms a buffer, at most 3 queued
    for (auto& b : m->bufs) {
        b.assign(m->frames * 2, 0);
    }
    m->voice->Start();
    m->feeder = std::thread([m] {
        int next = 0;
        auto report = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        int submitted = 0;
        while (!m->quit) {
            XAUDIO2_VOICE_STATE st{};
            m->voice->GetState(&st, 0);
            if (std::chrono::steady_clock::now() >= report) {
                // every 10 s (first after 3 s): is the sound being played (samples played grows)?
                report = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                const std::string line = fmt::format("sound: {} buffers sent, {} queued, {} samples played, callback {}",
                                                     submitted, st.BuffersQueued, st.SamplesPlayed,
                                                     m->cb ? "set" : "not set");
                LOG_INFO(Audio_Sink, "{}", line);
                if (g_gv_sound_log) {
                    g_gv_sound_log(line.c_str());
                }
            }
            if (st.BuffersQueued < Impl::kBuffers - 1) {
                auto& b = m->bufs[next];
                {
                    std::lock_guard lock{m->cb_lock};
                    if (m->cb) {
                        m->cb(b.data(), m->frames);
                    } else {
                        std::fill(b.begin(), b.end(), s16{0});
                    }
                }
                // a log line now and then with the loudest sample, so a log shows the sound is real (not silence)
                static int count = 0, peak = 0;
                for (const s16 v : b) {
                    peak = std::max(peak, std::abs(static_cast<int>(v)));
                }
                if (++count == 2000 || count % 20000 == 0) {
                    const std::string line =
                        fmt::format("sound: {} buffers so far, peak level {} of 32767", count, peak);
                    LOG_INFO(Audio_Sink, "{}", line);
                    if (g_gv_sound_log) {
                        g_gv_sound_log(line.c_str());
                    }
                    peak = 0;
                }
                XAUDIO2_BUFFER xb{};
                xb.AudioBytes = static_cast<UINT32>(b.size() * sizeof(s16));
                xb.pAudioData = reinterpret_cast<const BYTE*>(b.data());
                m->voice->SubmitSourceBuffer(&xb);
                submitted++;
                next = (next + 1) % Impl::kBuffers;
            } else {
                Sleep(1);
            }
        }
    });
    LOG_INFO(Audio_Sink, "XAudio2 sound started, {} Hz", native_sample_rate);
}

XAudio2Sink::~XAudio2Sink() {
    Impl* m = impl.get();
    m->quit = true;
    if (m->feeder.joinable()) {
        m->feeder.join();
    }
    if (m->voice) {
        m->voice->Stop();
        m->voice->DestroyVoice();
    }
    if (m->master) {
        m->master->DestroyVoice();
    }
    if (m->xa) {
        m->xa->Release();
    }
}

unsigned int XAudio2Sink::GetNativeSampleRate() const {
    return native_sample_rate;
}

void XAudio2Sink::SetCallback(std::function<void(s16*, std::size_t)> cb) {
    std::lock_guard lock{impl->cb_lock};
    impl->cb = std::move(cb);
}

std::vector<std::string> ListXAudio2SinkDevices() {
    return {"default"};
}

} // namespace AudioCore
