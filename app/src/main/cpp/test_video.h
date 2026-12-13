#pragma once

#include <android/native_window.h>

#include <atomic>
#include <string>
#include <thread>

class VideoDecoder;

// Debug source: plays a local mp4 (H.264/HEVC) through the same VideoDecoder and surface
// swapchain as the PS5 stream, looping at the file's frame timing. Lets the decode ->
// surface -> quad path be checked without a console. Enabled with test_video=<file> in
// xrconsole.conf (path relative to the app's files dir).
class TestVideoSource {
public:
    ~TestVideoSource() { Stop(); }

    bool Start(const std::string& path, VideoDecoder& decoder, ANativeWindow* window);
    void Stop();
    bool running() const { return running_; }

private:
    void FeedLoop(VideoDecoder* decoder);

    int fd_ = -1;
    struct AMediaExtractor* extractor_ = nullptr;
    std::thread thread_;
    std::atomic<bool> running_{false};
};
