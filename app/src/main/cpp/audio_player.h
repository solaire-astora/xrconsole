#pragma once

#include <aaudio/AAudio.h>
#include <chiaki/audioreceiver.h>
#include <media/NdkMediaCodec.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

// Decodes the console's Opus stream with MediaCodec and plays it through AAudio.
class AudioPlayer {
public:
    ~AudioPlayer() { Stop(); }

    void GetSink(ChiakiAudioSink* sink);
    void Stop();

private:
    static void HeaderCb(ChiakiAudioHeader* header, void* user);
    static void FrameCb(uint8_t* buf, size_t buf_size, void* user);
    void OnHeader(const ChiakiAudioHeader& header);
    void OnFrame(const uint8_t* buf, size_t size);
    void StopLocked();
    void OutputLoop();

    std::mutex mutex_;
    AMediaCodec* codec_ = nullptr;
    AAudioStream* stream_ = nullptr;
    std::thread output_thread_;
    std::atomic<bool> running_{false};
    int channels_ = 2;
    int rate_ = 48000;
    int64_t pts_us_ = 0;
};
