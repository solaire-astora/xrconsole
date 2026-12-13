#include "test_video.h"

#include <fcntl.h>
#include <media/NdkMediaExtractor.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <vector>

#include "log.h"
#include "video_decoder.h"

bool TestVideoSource::Start(const std::string& path, VideoDecoder& decoder, ANativeWindow* window) {
    Stop();
    fd_ = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) {
        LOGE("test video: cannot open %s", path.c_str());
        return false;
    }
    struct stat st {};
    fstat(fd_, &st);
    extractor_ = AMediaExtractor_new();
    if (AMediaExtractor_setDataSourceFd(extractor_, fd_, 0, st.st_size) != AMEDIA_OK) {
        LOGE("test video: extractor failed for %s", path.c_str());
        Stop();
        return false;
    }

    AMediaFormat* track_format = nullptr;
    const size_t tracks = AMediaExtractor_getTrackCount(extractor_);
    for (size_t i = 0; i < tracks; ++i) {
        AMediaFormat* format = AMediaExtractor_getTrackFormat(extractor_, i);
        const char* mime = nullptr;
        if (AMediaFormat_getString(format, AMEDIAFORMAT_KEY_MIME, &mime) &&
            (std::strcmp(mime, "video/avc") == 0 || std::strcmp(mime, "video/hevc") == 0)) {
            AMediaExtractor_selectTrack(extractor_, i);
            track_format = format;
            break;
        }
        AMediaFormat_delete(format);
    }
    if (!track_format) {
        LOGE("test video: no H.264/HEVC track in %s", path.c_str());
        Stop();
        return false;
    }

    const char* mime_ptr = nullptr;
    int32_t width = 1920, height = 1080;
    AMediaFormat_getString(track_format, AMEDIAFORMAT_KEY_MIME, &mime_ptr);
    AMediaFormat_getInt32(track_format, AMEDIAFORMAT_KEY_WIDTH, &width);
    AMediaFormat_getInt32(track_format, AMEDIAFORMAT_KEY_HEIGHT, &height);
    const std::string mime = mime_ptr;  // owned by track_format, which is deleted below
    const bool h265 = mime == "video/hevc";
    const bool ok = decoder.Start(window, h265, width, height, track_format);
    AMediaFormat_delete(track_format);
    if (!ok) {
        Stop();
        return false;
    }
    running_ = true;
    thread_ = std::thread(&TestVideoSource::FeedLoop, this, &decoder);
    LOGI("test video: playing %s (%dx%d %s)", path.c_str(), width, height, mime.c_str());
    return true;
}

void TestVideoSource::Stop() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    if (extractor_) AMediaExtractor_delete(extractor_);
    extractor_ = nullptr;
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
}

void TestVideoSource::FeedLoop(VideoDecoder* decoder) {
    using Clock = std::chrono::steady_clock;
    std::vector<uint8_t> buf(4 * 1024 * 1024);
    Clock::time_point loop_start = Clock::now();
    while (running_) {
        const ssize_t size = AMediaExtractor_readSampleData(extractor_, buf.data(), buf.size());
        if (size < 0) {  // end of file: loop
            AMediaExtractor_seekTo(extractor_, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
            loop_start = Clock::now();
            continue;
        }
        const int64_t pts_us = AMediaExtractor_getSampleTime(extractor_);
        std::this_thread::sleep_until(loop_start + std::chrono::microseconds(pts_us));
        decoder->PushSample(buf.data(), static_cast<size_t>(size));
        AMediaExtractor_advance(extractor_);
    }
}
