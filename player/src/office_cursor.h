/**
 * @file player/src/office_cursor.h
 * @brief Windows native pointer presentation independent of video frames.
 */
#pragma once

#include "office_bridge.h"

#include <array>
#include <cstdio>
#include <SDL3/SDL.h>

namespace sidelantern::player {
  /** @brief Translate system shapes, keeping unknown shapes usable. */
  inline SDL_SystemCursor system_cursor(sl_cursor_shape shape) {
    constexpr std::array<SDL_SystemCursor, SL_SHAPE_COUNT - SL_ARROW> shapes {
      SDL_SYSTEM_CURSOR_DEFAULT,
      SDL_SYSTEM_CURSOR_TEXT,
      SDL_SYSTEM_CURSOR_WAIT,
      SDL_SYSTEM_CURSOR_CROSSHAIR,
      SDL_SYSTEM_CURSOR_PROGRESS,
      SDL_SYSTEM_CURSOR_NWSE_RESIZE,
      SDL_SYSTEM_CURSOR_NESW_RESIZE,
      SDL_SYSTEM_CURSOR_EW_RESIZE,
      SDL_SYSTEM_CURSOR_NS_RESIZE,
      SDL_SYSTEM_CURSOR_MOVE,
      SDL_SYSTEM_CURSOR_NOT_ALLOWED,
      SDL_SYSTEM_CURSOR_POINTER
    };
    return shape >= SL_ARROW && shape < SL_SHAPE_COUNT ? shapes[shape - SL_ARROW] : SDL_SYSTEM_CURSOR_DEFAULT;
  }

  /** @brief Own system cursors on the SDL main thread for one stream. */
  class OfficeCursor {
  public:
    /** @brief Restore the desktop arrow outside the stream and hide duplicates until acknowledgement. */
    void update(bool inside) {
      const auto remote = sl_office_shape();
      if (const bool active = remote != SL_VIDEO_CURSOR; active != active_) {
        active_ = active;
        std::fprintf(stderr, "[player] office cursor=%s\n", active ? "local" : "video");
      }
      const auto shape = inside ? remote : SL_ARROW;
      if (shape == applied_) {
        return;
      }
      applied_ = shape;
      if (shape == SL_VIDEO_CURSOR || shape == SL_HIDDEN) {
        SDL_HideCursor();
        return;
      }
      SDL_Cursor *cursor = SDL_GetDefaultCursor();
      if (shape != SL_ARROW) {
        auto &cached = cursors_[shape];
        if (!cached) {
          cached = SDL_CreateSystemCursor(system_cursor(shape));
        }
        if (cached) {
          cursor = cached;
        }
      }
      SDL_SetCursor(cursor);
      SDL_ShowCursor();
    }

    /** @brief Free all cached cursors before SDL destroys its video subsystem. */
    void reset() {
      SDL_SetCursor(SDL_GetDefaultCursor());
      SDL_ShowCursor();
      for (auto &cursor : cursors_) {
        if (cursor) {
          SDL_DestroyCursor(cursor);
          cursor = nullptr;
        }
      }
      applied_ = SL_SHAPE_COUNT;
      active_ = false;
    }

  private:
    bool active_ = false;  ///< Last acknowledged capture mode for diagnostics.
    sl_cursor_shape applied_ = SL_SHAPE_COUNT;  ///< Sentinel forces the first refresh.
    std::array<SDL_Cursor *, SL_SHAPE_COUNT> cursors_ {};  ///< Lazily created system cursor handles.
  };
}  // namespace sidelantern::player
