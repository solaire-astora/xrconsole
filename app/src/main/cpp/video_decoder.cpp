#include "video_decoder.h"

#include <media/NdkMediaFormat.h>

#include <cstring>
#include <ctime>

#include "log.h"

namespace {

int64_t NowUs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

}  // namespace

bool VideoDecoder::Start(ANativeWindow* window, bool h265, int width, int height, AMediaFormat* csd_source) {
    Stop();
    std::lock_guard<std::mutex> lock(mutex_);

    const char* mime = h265 ? "video/hevc" : "video/avc";
    const char* low_latency_name = h265 ? "c2.qti.hevc.decoder.low_latency" : "c2.qti.avc.decoder.low_latency";
    codec_ = AMediaCodec_createCodecByName(low_latency_name);
    if (codec_) {
        LOGI("video decoder: %s", low_latency_name);
    } else {
        LOGW("video decoder: %s unavailable, falling back to default %s decoder", low_latency_name, mime);
        codec_ = AMediaCodec_createDecoderByType(mime);
    }
    if (!codec_) {
        LOGE("video decoder: no decoder for %s", mime);
        return false;
    }

    AMediaFormat* format = AMediaFormat_new();
    AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, height);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, 2 * 1024 * 1024);
    AMediaFormat_setInt32(format, "low-latency", 1);                            // MediaFormat.KEY_LOW_LATENCY
    AMediaFormat_setInt32(format, "vendor.qti-ext-dec-low-latency.enable", 1);  // Qualcomm Codec2 vendor key
    AMediaFormat_setInt32(format, "priority", 0);                               // realtime
    if (csd_source) {
        for (const char* key : {"csd-0", "csd-1"}) {
            void* data = nullptr;
            size_t size = 0;
            if (AMediaFormat_getBuffer(csd_source, key, &data, &size)) AMediaFormat_setBuffer(format, key, data, size);
        }
    }

    media_status_t status = AMediaCodec_configure(codec_, format, window, nullptr, 0);
    AMediaFormat_delete(format);
    if (status == AMEDIA_OK) status = AMediaCodec_start(codec_);
    if (status != AMEDIA_OK) {
        LOGE("video decoder: configure/start failed: %d", static_cast<int>(status));
        AMediaCodec_delete(codec_);
        codec_ = nullptr;
        return false;
    }

    rendered_ = 0;
    dropped_ = 0;
    running_ = true;
    output_thread_ = std::thread(&VideoDecoder::OutputLoop, this);
    LOGI("video decoder: started %dx%d %s", width, height, mime);
    return true;
}

void VideoDecoder::Stop() {
    running_ = false;
    if (output_thread_.joinable()) output_thread_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    if (!codec_) return;
    AMediaCodec_stop(codec_);
    AMediaCodec_delete(codec_);  // disconnects from the window, so EGL can draw into it again
    codec_ = nullptr;
    LOGI("video decoder: stopped (rendered %llu, dropped %llu)",
         static_cast<unsigned long long>(rendered_.load()), static_cast<unsigned long long>(dropped_.load()));
}

bool VideoDecoder::PushSample(const uint8_t* buf, size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!codec_ || !running_) return false;
    const int64_t pts = NowUs();
    while (size > 0) {
        const ssize_t index = AMediaCodec_dequeueInputBuffer(codec_, 10000);
        if (index < 0) {
            LOGW("video decoder: no input buffer available");
            return false;
        }
        size_t capacity = 0;
        uint8_t* dst = AMediaCodec_getInputBuffer(codec_, static_cast<size_t>(index), &capacity);
        const size_t chunk = size < capacity ? size : capacity;
        std::memcpy(dst, buf, chunk);
        AMediaCodec_queueInputBuffer(codec_, static_cast<size_t>(index), 0, chunk, static_cast<uint64_t>(pts), 0);
        buf += chunk;
        size -= chunk;
    }
    return true;
}

void VideoDecoder::OutputLoop() {
    while (running_) {
        AMediaCodecBufferInfo info{};
        ssize_t index = AMediaCodec_dequeueOutputBuffer(codec_, &info, 20000);
        if (index < 0) continue;  // try again later / format changed / buffers changed

        // Skip to the newest frame that is already decoded.
        for (;;) {
            AMediaCodecBufferInfo next_info{};
            const ssize_t next = AMediaCodec_dequeueOutputBuffer(codec_, &next_info, 0);
            if (next < 0) break;
            AMediaCodec_releaseOutputBuffer(codec_, static_cast<size_t>(index), false);
            ++dropped_;
            index = next;
            info = next_info;
        }

        const bool render = info.size > 0;
        AMediaCodec_releaseOutputBuffer(codec_, static_cast<size_t>(index), render);
        if (render) ++rendered_;
        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) break;
    }
}
