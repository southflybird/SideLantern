/**
 * @file src/office_pacing.h
 * @brief Combine small updates before conversion while retaining the last real image.
 */
#pragma once

#include "office_mode.h"

namespace office {
  /** @brief Steady-clock milliseconds shared by the input handler and encoder. */
  inline std::int64_t ticks(std::chrono::steady_clock::time_point now) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
  }

  /** @brief Per-encoder deadlines for small, non-interactive desktop changes. */
  class cadence {
  public:
    using clock = std::chrono::steady_clock;  ///< Monotonic scheduling clock.

    /** @brief Do not slow full updates, input, or unmeasured captures. */
    static std::chrono::milliseconds interval(unsigned changed, unsigned width, unsigned height) {
      const auto total = ((width + 15u) / 16u) * ((height + 15u) / 16u);
      if (!changed || changed * 50u > total) {
        return std::chrono::milliseconds(0);
      }
      return std::chrono::milliseconds(changed <= 16u ? 200 : 83);
    }

    /** @brief Keep the latest small update until its deadline, even when capture goes idle. */
    template<class Images, class Duration, class Urgent>
    auto next(Images &images, Duration timeout, const request_t &request, Urgent urgent) {
      const auto end = clock::now() + std::chrono::duration_cast<clock::duration>(timeout);
      auto image = images.pop(timeout);
      if (!request || !image) {
        return image;
      }
      auto due = end;
      while (image && !urgent()) {
        const auto now = clock::now();
        due = (std::min) (due, last + interval(image->changed_tiles, image->width, image->height));
        if (now >= due || ticks(now) < request->input_until.load()) {
          break;
        }
        auto newer = images.pop(due - now);
        if (!newer) {
          break;
        }
        image = std::move(newer);
      }
      last = clock::now();
      return image;
    }

  private:
    clock::time_point last {};  ///< Last forwarded real update, independent of idle encoder refresh.
  };
}  // namespace office
