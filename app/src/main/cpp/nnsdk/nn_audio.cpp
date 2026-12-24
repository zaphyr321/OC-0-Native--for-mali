#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include <aaudio/AAudio.h>
#include <android/log.h>

#include "nnsdk_export.hpp"

namespace octopath0::nn::audio {

using Result = uint32_t;
constexpr Result kResultSuccess    = 0x0u;
constexpr Result kResultInvalidArg = 0xE001u;
constexpr Result kResultAudioError = 0xE100u;

constexpr uint32_t kDefaultSampleRate = 48000u;
constexpr uint32_t kDefaultChannels   = 2u;
constexpr size_t   kRingBufferFrames  = 16384u; // ~340 ms headroom @ 48 kHz

struct AudioOutBuffer {
    void*  buffer_ptr  = nullptr;
    size_t buffer_size = 0u;
    size_t data_size   = 0u;
    size_t data_offset = 0u;
};

namespace {

constexpr const char* kLogTag = "Octopath0NNAudio";

struct AudioBackendState {
    AAudioStream*         stream      = nullptr;
    uint32_t              sample_rate = kDefaultSampleRate;
    uint32_t              channels    = kDefaultChannels;
    std::atomic<float>    volume{1.0f};
    std::atomic<bool>     running{false};

    // Ring buffer PCM int16 interleaved
    std::mutex            ring_mutex;
    std::vector<int16_t>  ring_samples;
    size_t                read_pos  = 0u;
    size_t                write_pos = 0u;
    size_t                queued    = 0u;

    // Antrian buffer yang telah selesai dikonsumsi (untuk GetReleasedAudioOutBuffer)
    std::vector<AudioOutBuffer*> released_buffers;
};

AudioBackendState g_audio;

aaudio_data_callback_result_t audio_data_callback(
    AAudioStream* /*stream*/,
    void*         user_data,
    void*         audio_data,
    int32_t       num_frames
) noexcept {
    auto* state = static_cast<AudioBackendState*>(user_data);
    if (state == nullptr || audio_data == nullptr || num_frames <= 0) {
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    const size_t samples_needed = static_cast<size_t>(num_frames) * state->channels;
    auto* out = static_cast<int16_t*>(audio_data);
    const float vol = state->volume.load(std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(state->ring_mutex);
    const size_t cap = state->ring_samples.size();
    const size_t avail = std::min(samples_needed, state->queued);

    for (size_t i = 0; i < avail; ++i) {
        const float scaled = static_cast<float>(state->ring_samples[state->read_pos]) * vol;
        out[i] = static_cast<int16_t>(std::clamp(scaled, -32768.0f, 32767.0f));
        state->read_pos = (state->read_pos + 1u) % cap;
    }
    state->queued -= avail;

    // Isi sisa dengan silence saat underrun agar tidak terdengar glitch/pop
    if (avail < samples_needed) {
        std::memset(out + avail, 0, (samples_needed - avail) * sizeof(int16_t));
    }

    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void audio_error_callback(
    AAudioStream* /*stream*/,
    void*         user_data,
    aaudio_result_t error
) noexcept {
    __android_log_print(ANDROID_LOG_WARN, kLogTag,
                        "AAudio error callback: %s (%d)",
                        AAudio_convertResultToText(error),
                        static_cast<int>(error));
    if (user_data != nullptr && error == AAUDIO_ERROR_DISCONNECTED) {
        static_cast<AudioBackendState*>(user_data)->running.store(false, std::memory_order_relaxed);
    }
}

} // namespace

// ---------------------------------------------------------------------------
// API nn::audio berbasis Android AAudio
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API bool InitializeAudioRenderer(uint32_t sample_rate, uint32_t channels) {
    if (g_audio.stream != nullptr) {
        return true;
    }

    g_audio.sample_rate = (sample_rate > 0u) ? sample_rate : kDefaultSampleRate;
    g_audio.channels    = (channels > 0u) ? channels : kDefaultChannels;

    {
        std::lock_guard<std::mutex> lock(g_audio.ring_mutex);
        g_audio.ring_samples.assign(kRingBufferFrames * g_audio.channels, 0);
        g_audio.read_pos  = 0u;
        g_audio.write_pos = 0u;
        g_audio.queued    = 0u;
        g_audio.released_buffers.clear();
    }

    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t res = AAudio_createStreamBuilder(&builder);
    if (res != AAUDIO_OK || builder == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "AAudio_createStreamBuilder gagal: %s",
                            AAudio_convertResultToText(res));
        return false;
    }

    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSampleRate(builder, static_cast<int32_t>(g_audio.sample_rate));
    AAudioStreamBuilder_setChannelCount(builder, static_cast<int32_t>(g_audio.channels));
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
    AAudioStreamBuilder_setDataCallback(builder, audio_data_callback, &g_audio);
    AAudioStreamBuilder_setErrorCallback(builder, audio_error_callback, &g_audio);

    res = AAudioStreamBuilder_openStream(builder, &g_audio.stream);
    AAudioStreamBuilder_delete(builder);

    if (res != AAUDIO_OK || g_audio.stream == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "AAudioStreamBuilder_openStream gagal: %s",
                            AAudio_convertResultToText(res));
        g_audio.stream = nullptr;
        return false;
    }

    const int32_t actual_rate = AAudioStream_getSampleRate(g_audio.stream);
    const int32_t actual_ch   = AAudioStream_getChannelCount(g_audio.stream);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "AAudio stream terbuka: %d Hz, %d ch (low-latency).",
                        actual_rate, actual_ch);
    return true;
}

OCTOPATH0_NNSDK_API Result StartAudioOut() noexcept {
    if (g_audio.stream == nullptr) {
        if (!InitializeAudioRenderer(g_audio.sample_rate, g_audio.channels)) {
            return kResultAudioError;
        }
    }
    if (g_audio.running.load(std::memory_order_relaxed)) {
        return kResultSuccess;
    }

    const aaudio_result_t res = AAudioStream_requestStart(g_audio.stream);
    if (res != AAUDIO_OK) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "AAudioStream_requestStart gagal: %s",
                            AAudio_convertResultToText(res));
        return kResultAudioError;
    }
    g_audio.running.store(true, std::memory_order_relaxed);
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API Result StopAudioOut() noexcept {
    if (g_audio.stream == nullptr) {
        return kResultSuccess;
    }
    AAudioStream_requestStop(g_audio.stream);
    g_audio.running.store(false, std::memory_order_relaxed);
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API void CloseAudioOut() noexcept {
    if (g_audio.stream != nullptr) {
        StopAudioOut();
        AAudioStream_close(g_audio.stream);
        g_audio.stream = nullptr;
    }
    std::lock_guard<std::mutex> lock(g_audio.ring_mutex);
    g_audio.ring_samples.clear();
    g_audio.released_buffers.clear();
    g_audio.read_pos  = 0u;
    g_audio.write_pos = 0u;
    g_audio.queued    = 0u;
}

OCTOPATH0_NNSDK_API Result AppendAudioOutBuffer(AudioOutBuffer* buffer) {
    if (buffer == nullptr || buffer->buffer_ptr == nullptr || buffer->data_size == 0u) {
        return kResultInvalidArg;
    }

    const auto* src_bytes = static_cast<const uint8_t*>(buffer->buffer_ptr) + buffer->data_offset;
    const size_t sample_count = buffer->data_size / sizeof(int16_t);
    const auto* src = reinterpret_cast<const int16_t*>(src_bytes);

    std::lock_guard<std::mutex> lock(g_audio.ring_mutex);
    const size_t cap = g_audio.ring_samples.size();
    if (cap == 0u) {
        return kResultAudioError;
    }

    const size_t free_space = cap - g_audio.queued;
    const size_t to_write   = std::min(sample_count, free_space);
    for (size_t i = 0; i < to_write; ++i) {
        g_audio.ring_samples[g_audio.write_pos] = src[i];
        g_audio.write_pos = (g_audio.write_pos + 1u) % cap;
    }
    g_audio.queued += to_write;
    g_audio.released_buffers.push_back(buffer);
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API AudioOutBuffer* GetReleasedAudioOutBuffer() noexcept {
    std::lock_guard<std::mutex> lock(g_audio.ring_mutex);
    if (g_audio.released_buffers.empty()) {
        return nullptr;
    }
    AudioOutBuffer* buf = g_audio.released_buffers.front();
    g_audio.released_buffers.erase(g_audio.released_buffers.begin());
    return buf;
}

OCTOPATH0_NNSDK_API void SetAudioOutVolume(float volume) noexcept {
    g_audio.volume.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

OCTOPATH0_NNSDK_API float GetAudioOutVolume() noexcept {
    return g_audio.volume.load(std::memory_order_relaxed);
}

} // namespace octopath0::nn::audio
