#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

#include <jni.h>

#include "nnsdk_export.hpp"

namespace octopath0::nn::hid {

constexpr uint32_t kNpadIdNo1      = 0u;
constexpr uint32_t kNpadIdHandheld = 0x20u;
constexpr uint32_t kMaxTouchPoints = 16u;
constexpr int32_t  kStickMax       = 32767;
constexpr int32_t  kStickMin       = -32768;

constexpr uint32_t kNpadStyleFullKey  = 1u << 0;
constexpr uint32_t kNpadStyleHandheld = 1u << 1;

constexpr uint64_t kNpadAttributeConnected = 1ULL << 0;
constexpr uint64_t kNpadAttributeIsWired   = 1ULL << 1;

struct AnalogStickState {
    int32_t x = 0;
    int32_t y = 0;
};

struct NpadFullKeyState {
    int64_t          sampling_number = 0;
    uint64_t         buttons         = 0;
    AnalogStickState analog_stick_l{};
    AnalogStickState analog_stick_r{};
    uint64_t         attributes      = 0;
};

using NpadHandheldState = NpadFullKeyState;

struct TouchState {
    int64_t  delta_time = 0;
    uint32_t attributes = 0;
    int32_t  finger_id  = 0;
    int32_t  x          = 0;
    int32_t  y          = 0;
    int32_t  diameter_x = 0;
    int32_t  diameter_y = 0;
    int32_t  rotation   = 0;
};

template <size_t N>
struct TouchScreenState {
    int64_t    sampling_number = 0;
    int32_t    count           = 0;
    int32_t    reserved        = 0;
    TouchState touches[N]{};
};

namespace {

std::mutex g_hid_mutex;
std::mutex g_touch_mutex;

uint32_t g_supported_styles = kNpadStyleFullKey | kNpadStyleHandheld;
uint64_t g_overlay_buttons  = 0u;
uint64_t g_gamepad_buttons  = 0u;
float    g_overlay_lx       = 0.0f;
float    g_overlay_ly       = 0.0f;
float    g_gamepad_lx       = 0.0f;
float    g_gamepad_ly       = 0.0f;
float    g_gamepad_rx       = 0.0f;
float    g_gamepad_ry       = 0.0f;
int64_t  g_npad_sampling    = 0;

TouchScreenState<kMaxTouchPoints> g_touch_state{};
int64_t g_touch_sampling = 0;

inline int32_t float_axis_to_stick(float value) noexcept {
    const float clamped = std::clamp(value, -1.0f, 1.0f);
    if (clamped >= 0.0f) {
        return static_cast<int32_t>(clamped * static_cast<float>(kStickMax));
    }
    return static_cast<int32_t>(clamped * static_cast<float>(-kStickMin));
}

inline NpadFullKeyState build_combined_state_locked() noexcept {
    NpadFullKeyState out{};
    out.sampling_number = ++g_npad_sampling;
    out.buttons         = g_overlay_buttons | g_gamepad_buttons;

    const float lx = (std::abs(g_gamepad_lx) >= std::abs(g_overlay_lx)) ? g_gamepad_lx : g_overlay_lx;
    const float ly = (std::abs(g_gamepad_ly) >= std::abs(g_overlay_ly)) ? g_gamepad_ly : g_overlay_ly;

    out.analog_stick_l.x = float_axis_to_stick(lx);
    out.analog_stick_l.y = float_axis_to_stick(ly);
    out.analog_stick_r.x = float_axis_to_stick(g_gamepad_rx);
    out.analog_stick_r.y = float_axis_to_stick(g_gamepad_ry);
    out.attributes       = kNpadAttributeConnected | kNpadAttributeIsWired;
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// API nn::hid Npad & Gamepad
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API void InitializeNpad() noexcept {
    std::lock_guard<std::mutex> lock(g_hid_mutex);
    g_npad_sampling = 0;
}

OCTOPATH0_NNSDK_API void SetSupportedNpadStyleSet(uint32_t style_set) noexcept {
    std::lock_guard<std::mutex> lock(g_hid_mutex);
    g_supported_styles = style_set;
}

OCTOPATH0_NNSDK_API uint32_t GetNpadStyleSet(uint32_t npad_id) noexcept {
    std::lock_guard<std::mutex> lock(g_hid_mutex);
    if (npad_id == kNpadIdHandheld && (g_supported_styles & kNpadStyleHandheld) != 0u) {
        return kNpadStyleHandheld;
    }
    if (npad_id == kNpadIdNo1 && (g_supported_styles & kNpadStyleFullKey) != 0u) {
        return kNpadStyleFullKey;
    }
    return 0u;
}

OCTOPATH0_NNSDK_API void SetSupportedNpadIdType(const uint32_t* /*ids*/, size_t /*count*/) noexcept {
    // Mendukung player 1 (No1) dan mode Handheld
}

OCTOPATH0_NNSDK_API void GetNpadState(NpadFullKeyState* out_state, uint32_t npad_id) noexcept {
    if (out_state == nullptr) {
        return;
    }
    if (npad_id != kNpadIdNo1 && npad_id != kNpadIdHandheld) {
        *out_state = NpadFullKeyState{};
        return;
    }
    std::lock_guard<std::mutex> lock(g_hid_mutex);
    *out_state = build_combined_state_locked();
}

OCTOPATH0_NNSDK_API int32_t GetNpadStates(
    NpadFullKeyState* out_states,
    int32_t           count,
    uint32_t          npad_id
) noexcept {
    if (out_states == nullptr || count <= 0) {
        return 0;
    }
    GetNpadState(&out_states[0], npad_id);
    return 1;
}

// ---------------------------------------------------------------------------
// API nn::hid Touch Screen
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API void InitializeTouchScreen() noexcept {
    std::lock_guard<std::mutex> lock(g_touch_mutex);
    g_touch_state    = TouchScreenState<kMaxTouchPoints>{};
    g_touch_sampling = 0;
}

OCTOPATH0_NNSDK_API void GetTouchScreenState(TouchScreenState<kMaxTouchPoints>* out_state) noexcept {
    if (out_state == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_touch_mutex);
    *out_state = g_touch_state;
}

OCTOPATH0_NNSDK_API void UpdateTouchPoint(
    int32_t finger_id,
    bool    active,
    int32_t x,
    int32_t y,
    int32_t diameter
) noexcept {
    std::lock_guard<std::mutex> lock(g_touch_mutex);
    g_touch_state.sampling_number = ++g_touch_sampling;

    int32_t found = -1;
    for (int32_t i = 0; i < g_touch_state.count; ++i) {
        if (g_touch_state.touches[i].finger_id == finger_id) {
            found = i;
            break;
        }
    }

    if (!active) {
        if (found >= 0) {
            for (int32_t i = found; i + 1 < g_touch_state.count; ++i) {
                g_touch_state.touches[i] = g_touch_state.touches[i + 1];
            }
            --g_touch_state.count;
            g_touch_state.touches[g_touch_state.count] = TouchState{};
        }
        return;
    }

    if (found < 0) {
        if (g_touch_state.count >= static_cast<int32_t>(kMaxTouchPoints)) {
            return;
        }
        found = g_touch_state.count++;
    }

    TouchState& ts = g_touch_state.touches[found];
    ts.attributes = 1u;
    ts.finger_id  = finger_id;
    ts.x          = std::max(0, x);
    ts.y          = std::max(0, y);
    ts.diameter_x = std::max(1, diameter);
    ts.diameter_y = std::max(1, diameter);
}

OCTOPATH0_NNSDK_API void ClearAllTouchPoints() noexcept {
    std::lock_guard<std::mutex> lock(g_touch_mutex);
    g_touch_state.sampling_number = ++g_touch_sampling;
    g_touch_state.count           = 0;
    std::memset(g_touch_state.touches, 0, sizeof(g_touch_state.touches));
}

// ---------------------------------------------------------------------------
// Setter internal untuk Android ControllerOverlay & Gamepad InputEvent
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API void UpdateOverlayInput(uint64_t buttons_mask, float stick_x, float stick_y) noexcept {
    std::lock_guard<std::mutex> lock(g_hid_mutex);
    g_overlay_buttons = buttons_mask;
    g_overlay_lx      = stick_x;
    g_overlay_ly      = stick_y;
}

OCTOPATH0_NNSDK_API void UpdateGamepadInput(
    uint64_t buttons_mask,
    float    left_x,
    float    left_y,
    float    right_x,
    float    right_y
) noexcept {
    std::lock_guard<std::mutex> lock(g_hid_mutex);
    g_gamepad_buttons = buttons_mask;
    g_gamepad_lx      = left_x;
    g_gamepad_ly      = left_y;
    g_gamepad_rx      = right_x;
    g_gamepad_ry      = right_y;
}

} // namespace octopath0::nn::hid

// ---------------------------------------------------------------------------
// Bridge JNI untuk ControllerOverlay.java
// ---------------------------------------------------------------------------
extern "C" {

JNIEXPORT void JNICALL
Java_com_octopath0_mali_ControllerOverlay_nativeUpdateOverlayState(
    JNIEnv* /*env*/,
    jclass  /*clazz*/,
    jlong   buttons_mask,
    jfloat  stick_x,
    jfloat  stick_y
) {
    octopath0::nn::hid::UpdateOverlayInput(
        static_cast<uint64_t>(buttons_mask),
        stick_x,
        stick_y
    );
}

JNIEXPORT void JNICALL
Java_com_octopath0_mali_ControllerOverlay_nativeUpdateTouchPoint(
    JNIEnv*  /*env*/,
    jclass   /*clazz*/,
    jint     finger_id,
    jboolean active,
    jint     x,
    jint     y,
    jint     diameter
) {
    octopath0::nn::hid::UpdateTouchPoint(
        finger_id,
        active == JNI_TRUE,
        x,
        y,
        diameter
    );
}

} // extern "C"
