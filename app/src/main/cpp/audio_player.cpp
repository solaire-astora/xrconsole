#include "audio_player.h"

#include <media/NdkMediaFormat.h>

#include <cstring>

#include "log.h"

namespace {

// Keep at most this much audio queued in AAudio; drop decoded audio beyond it so the
// sound does not drift behind the picture.
constexpr int kMaxQueuedMs = 80;

void PutLe64(uint8_t* out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(v >> (8 * i));
}

}  // namespace

void AudioPlayer::GetSink(ChiakiAudioSink* sink) {
    std::memset(sink, 0, sizeof(*sink));
    sink->user = this;
    sink->header_cb = &AudioPlayer::HeaderCb;
    sink->frame_cb = &AudioPlayer::FrameCb;
}

void AudioPlayer::HeaderCb(ChiakiAudioHeader* header, void* user) {
    static_cast<AudioPlayer*>(user)->OnHeader(*header);
}

void AudioPlayer::FrameCb(uint8_t* buf, size_t buf_size, void* user) {
    static_cast<AudioPlayer*>(user)->OnFrame(buf, buf_size);
}

void AudioPlayer::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    StopLocked();
}

void AudioPlayer::StopLocked() {
    running_ = false;
    if (output_thread_.joinable()) output_thread_.join();
    if (codec_) {
        AMediaCodec_stop(codec_);
        AMediaCodec_delete(codec_);
        codec_ = nullptr;
    }
    if (stream_) {
        AAudioStream_requestStop(stream_);
        AAudioStream_close(stream_);
        stream_ = nullptr;
    }
}

void AudioPlayer::OnHeader(const ChiakiAudioHeader& header) {
    std::lock_guard<std::mutex> lock(mutex_);
    StopLocked();
    channels_ = header.channels;
    rate_ = static_cast<int>(header.rate);
    LOGI("audio: %d ch, %d Hz, frame size %u", channels_, rate_, header.frame_size);

    // Opus codec-specific data: OpusHead, then codec delay and seek pre-roll in ns.
    uint8_t opus_head[19] = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd'};
    opus_head[8] = 1;  // version
    opus_head[9] = static_cast<uint8_t>(channels_);
    const uint16_t pre_skip = 3840;
    opus_head[10] = pre_skip & 0xff;
    opus_head[11] = pre_skip >> 8;
    for (int i = 0; i < 4; ++i) opus_head[12 + i] = static_cast<uint8_t>(header.rate >> (8 * i));
    uint8_t codec_delay[8];
    uint8_t seek_preroll[8];
    PutLe64(codec_delay, 0);
    PutLe64(seek_preroll, 0);

    codec_ = AMediaCodec_createDecoderByType("audio/opus");
    if (!codec_) {
        LOGE("audio: no Opus decoder");
        return;
    }
    AMediaFormat* format = AMediaFormat_new();
    AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, "audio/opus");
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_CHANNEL_COUNT, channels_);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_SAMPLE_RATE, rate_);
    AMediaFormat_setBuffer(format, "csd-0", opus_head, sizeof(opus_head));
    AMediaFormat_setBuffer(format, "csd-1", codec_delay, sizeof(codec_delay));
    AMediaFormat_setBuffer(format, "csd-2", seek_preroll, sizeof(seek_preroll));
    media_status_t status = AMediaCodec_configure(codec_, format, nullptr, nullptr, 0);
    AMediaFormat_delete(format);
    if (status == AMEDIA_OK) status = AMediaCodec_start(codec_);
    if (status != AMEDIA_OK) {
        LOGE("audio: Opus decoder configure/start failed: %d", static_cast<int>(status));
        AMediaCodec_delete(codec_);
        codec_ = nullptr;
        return;
    }

    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) {
        LOGE("audio: AAudio_createStreamBuilder failed");
        StopLocked();
        return;
    }
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(builder, channels_);
    AAudioStreamBuilder_setSampleRate(builder, rate_);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    const aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream_);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK) {
        LOGE("audio: openStream failed: %s", AAudio_convertResultToText(result));
        stream_ = nullptr;
        StopLocked();
        return;
    }
    AAudioStream_requestStart(stream_);

    pts_us_ = 0;
    running_ = true;
    output_thread_ = std::thread(&AudioPlayer::OutputLoop, this);
}

void AudioPlayer::OnFrame(const uint8_t* buf, size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!codec_ || !running_) return;
    const ssize_t index = AMediaCodec_dequeueInputBuffer(codec_, 10000);
    if (index < 0) return;  // decoder busy: drop this packet rather than block the receiver
    size_t capacity = 0;
    uint8_t* dst = AMediaCodec_getInputBuffer(codec_, static_cast<size_t>(index), &capacity);
    const size_t n = size < capacity ? size : capacity;
    std::memcpy(dst, buf, n);
    AMediaCodec_queueInputBuffer(codec_, static_cast<size_t>(index), 0, n, static_cast<uint64_t>(pts_us_), 0);
    pts_us_ += 10000;  // PS5 sends 10 ms Opus frames; only needs to increase monotonically
}

void AudioPlayer::OutputLoop() {
    const int64_t max_queued_frames = static_cast<int64_t>(rate_) * kMaxQueuedMs / 1000;
    const int bytes_per_frame = channels_ * static_cast<int>(sizeof(int16_t));
    while (running_) {
        AMediaCodecBufferInfo info{};
        const ssize_t index = AMediaCodec_dequeueOutputBuffer(codec_, &info, 20000);
        if (index < 0) continue;
        size_t capacity = 0;
        uint8_t* pcm = AMediaCodec_getOutputBuffer(codec_, static_cast<size_t>(index), &capacity);
        const int32_t frames = info.size / bytes_per_frame;
        if (pcm && frames > 0 && stream_) {
            const int64_t queued = AAudioStream_getFramesWritten(stream_) - AAudioStream_getFramesRead(stream_);
            if (queued < max_queued_frames) {
                AAudioStream_write(stream_, pcm + info.offset, frames, 0);
            }
        }
        AMediaCodec_releaseOutputBuffer(codec_, static_cast<size_t>(index), false);
    }
}
