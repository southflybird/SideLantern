/**
 * @file src/office_page.h
 * @brief Give sparse desktop page transitions one sharper picture and a bounded idle refresh.
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace office {
  /** @brief Per-encoder state. Real capture always wins over a scheduled repeat. */
  class page_refresh {
  public:
    using clock = std::chrono::steady_clock;  ///< Use monotonic time across capture and encoding.

    /** @brief Avoid consulting congestion state for ordinary idle waits. */
    bool pending() const {
      return remaining != 0;
    }

    /** @brief Suppress extra traffic on loss, ABR backoff, manual changes and recovery frames. */
    void cancel() {
      remaining = 0;
      boost = false;
    }

    /** @brief Shorten only the next idle wait, keeping the requested frame interval as a floor. */
    template<class Duration>
    Duration wait(Duration normal, int fps, clock::time_point now = clock::now()) const {
      if (!remaining || now >= expires || fps <= 0) {
        return normal;
      }
      const auto delay = std::chrono::milliseconds((std::max) (remaining == 2 ? 55 : 35, (1000 + fps - 1) / fps));
      return (std::min) (normal, std::chrono::duration_cast<Duration>(delay));
    }

    /** @brief Detect an isolated page change. Repeated motion cannot renew the two-frame budget. */
    void observe(unsigned tiles, unsigned width, unsigned height, bool healthy, clock::time_point now = clock::now()) {
      using namespace std::chrono_literals;
      const auto total = ((width + 15u) / 16u) * ((height + 15u) / 16u);
      const bool large = total && tiles >= 128 && static_cast<std::uint64_t>(tiles) * 20 >= total;
      const bool isolated = large && now >= next && now >= quiet;
      if (large) {
        quiet = now + 250ms;
      }
      if (!healthy || now >= expires) {
        cancel();
      }
      if (healthy && isolated) {
        boost = true;
        remaining = 2;
        expires = now + 350ms;
        next = now + 1500ms;
      }
    }

    /** @brief Account for one idle repeat before encoding it. */
    void repeat() {
      if (remaining) {
        --remaining;
      }
    }

    /** @brief Consume the first-picture request once, even when NVENC rejects the override. */
    bool take_boost() {
      const bool result = boost;
      boost = false;
      return result;
    }

  private:
    clock::time_point quiet {}, next {}, expires {};  ///< Motion gate, rate limit and deadline.
    int remaining = 0;  ///< Remaining early idle refreshes.
    bool boost = false;  ///< Only for the current converted picture.
  };
}  // namespace office
