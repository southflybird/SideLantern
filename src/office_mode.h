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
  /** @brief Presence requests office capture. Only an initialized cursor-free backend sets it true. */
  using request_t = std::shared_ptr<std::atomic_bool>;

  /** @brief Negotiate the exact version over the existing protected control transport. */
  inline request_t negotiate(std::string_view version, int control_protocol) {
    if (version == SL_OFFICE_VERSION && control_protocol == 13) {
      return std::make_shared<std::atomic_bool>(false);
    }
    return {};
  }

  /** @brief Limit idle refresh only. A real image wakes the encoder immediately. */
  inline double minimum_fps(double configured, int fps, bool requested, bool manual) {
    const double normal = configured > 0 ? configured : fps / 2;
    if (requested) {
      return std::clamp(configured > 0 ? configured : 5.0, 1.0, static_cast<double>((std::min) (5, (std::max) (1, fps))));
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
