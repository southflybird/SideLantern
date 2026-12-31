/**
 * @file src/platform/windows/office_pointer.h
 * @brief Distinguish application cursor hiding from a persistent software cursor.
 */
#pragma once

#include <chrono>
#include <optional>

namespace office {
  /** @brief Track one desktop duplication output. Never enable on an unproven output. */
  class pointer_plane {
  public:
    /** @brief Require a visible OS cursor and repeated contrary DXGI evidence before falling back. */
    template<class Query>
    bool update(bool changed, bool visible, Query query, std::chrono::steady_clock::time_point now) {
      if (changed) {
        independent = visible;
        if (visible) {
          local = true;
          suspect.reset();
        }
      }
      if (local && !independent) {
        if (!query().value_or(false)) {
          suspect.reset();
        } else if (!suspect) {
          suspect = now;
        } else if (now - *suspect >= std::chrono::milliseconds(100)) {
          local = false;
          suspect.reset();
        }
      }
      return local;
    }

  private:
    bool independent = false;  ///< Latest valid pointer-plane metadata.
    bool local = false;  ///< A visible independent pointer was confirmed on this output.
    std::optional<std::chrono::steady_clock::time_point> suspect;  ///< First observation of conflicting visibility.
  };
}  // namespace office
