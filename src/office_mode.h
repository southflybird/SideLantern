/**
 * @file src/office_mode.h
 * @brief Session-local office streaming policy, independent of global input state.
 */
#pragma once

#include "office_wire.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string_view>

namespace office {
  /** @brief Shared by one connection's capture, control and encoder workers. */
  struct session_state {
    std::atomic_bool local {false};  ///< The output has confirmed an independent pointer.
    std::atomic<std::int64_t> input_until {0};  ///< End of interactive priority in steady-clock milliseconds.
    unsigned buttons = 0;  ///< Held mouse buttons, used only by the input handler.
    bool small_fec = false;  ///< Peer accepts a lower minimum for small deltas, fixed before worker startup.
    bool sdr = false;  ///< Both endpoints agreed to full-range Rec. 709 HEVC without HDR.
    bool chroma = false;  ///< Accept version 1 static chroma updates.
  };

  /** @brief A missing request preserves the existing Moonlight stream. */
  using request_t = std::shared_ptr<session_state>;

  /** @brief Negotiate the exact version over the existing protected control transport. */
  inline request_t negotiate(std::string_view version, int control_protocol, std::string_view fec = {}, std::string_view sdr = {}, std::string_view chroma = {}) {
    if (version == SL_OFFICE_VERSION && control_protocol == 13) {
      auto state = std::make_shared<session_state>();
      state->small_fec = fec == "1";
      state->sdr = sdr == "1";
      state->chroma = state->sdr && chroma == "1";
      return state;
    }
    return {};
  }

  /** @brief Limit idle refresh only. A real image wakes the encoder immediately. */
  inline double minimum_fps(double configured, int fps, bool requested, bool manual) {
    const double normal = configured > 0 ? configured : fps / 2;
    if (requested) {
      return std::clamp(configured > 0 ? configured : 2.0, 1.0, static_cast<double>((std::min) (2, (std::max) (1, fps))));
    }
    return manual ? std::clamp(normal, 1.0, static_cast<double>(fps)) : normal;
  }

  /** @brief Rate-limit native cursor queries and resend a failed transition on the next poll. */
  class cursor_sender {
  public:
    /** @brief Sample at most once per 8 ms. Only changes use the reliable channel. */
    template<class Sample, class Send>
    void update(std::chrono::steady_clock::time_point now, bool active, Sample sample, Send send) {
      if (now < next) {
        return;
      }
      next = now + std::chrono::milliseconds(8);
      const auto shape = active ? sample() : SL_VIDEO_CURSOR;
      if (shape != previous && send(shape)) {
        previous = shape;
      }
    }

  private:
    std::chrono::steady_clock::time_point next {};  ///< Earliest next shape sample.
    sl_cursor_shape previous = SL_VIDEO_CURSOR;  ///< Last successfully queued shape.
  };
}  // namespace office
