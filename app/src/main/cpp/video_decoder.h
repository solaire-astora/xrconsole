#pragma once

#include <android/native_window.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>

// H.264/HEVC decoder that renders straight into the OpenXR surface swapchain's window.
//  - Prefers Qualcomm's dedicated low-latency decoder instance (the default instance
//    on the headset does not advertise the "low-latency" feature).
//  - Renders only the newest decoded frame: the compositor consumes surface buffers in
//    order, one per frame, so any backlog would become latency.
class VideoDecoder {
public:
    ~VideoDecoder() { Stop(); }

    // `csd_source`: optional track format to copy csd-0/csd-1 from (test video from mp4).
    // The PS5 stream carries its parameter sets in-band, so it passes nullptr.
    bool Start(ANativeWindow* window, bool h265, int width, int height, AMediaFormat* csd_source = nullptr);
    void Stop();

    // Called from chiaki's video receiver thread with one access unit.
    bool PushSample(const uint8_t* buf, size_t size);

    uint64_t frames_rendered() const { return rendered_.load(); }
    uint64_t frames_dropped() const { return dropped_.load(); }

private:
    void OutputLoop();

    std::mutex mutex_;  // guards codec_ against Stop() for the input side
    AMediaCodec* codec_ = nullptr;
    std::thread output_thread_;
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> rendered_{0};
    std::atomic<uint64_t> dropped_{0};
};
