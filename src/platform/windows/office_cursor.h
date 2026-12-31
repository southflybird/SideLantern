/**
 * @file src/platform/windows/office_cursor.h
 * @brief Read the visible Windows system pointer without injecting input.
 */
#pragma once

#include "../../office_wire.h"

#include <array>
#include <optional>
#include <windows.h>

namespace office {
  /** @brief An inaccessible desktop supplies no evidence of a cursor embedded in the video. */
  inline std::optional<bool> cursor_showing() {
    CURSORINFO info {};
    info.cbSize = sizeof(info);
    if (!GetCursorInfo(&info)) {
      return std::nullopt;
    }
    return (info.flags & CURSOR_SHOWING) != 0;
  }

  /** @brief Look up shared system handles. Custom application cursors use a regular arrow. */
  inline sl_cursor_shape system_shape(HCURSOR cursor) {
    static const std::array<HCURSOR, SL_SHAPE_COUNT - SL_ARROW> cursors {
      LoadCursor(nullptr, IDC_ARROW),
      LoadCursor(nullptr, IDC_IBEAM),
      LoadCursor(nullptr, IDC_WAIT),
      LoadCursor(nullptr, IDC_CROSS),
      LoadCursor(nullptr, IDC_APPSTARTING),
      LoadCursor(nullptr, IDC_SIZENWSE),
      LoadCursor(nullptr, IDC_SIZENESW),
      LoadCursor(nullptr, IDC_SIZEWE),
      LoadCursor(nullptr, IDC_SIZENS),
      LoadCursor(nullptr, IDC_SIZEALL),
      LoadCursor(nullptr, IDC_NO),
      LoadCursor(nullptr, IDC_HAND)
    };
    for (size_t i = 0; i < cursors.size(); ++i) {
      if (cursors[i] && cursors[i] == cursor) {
        return static_cast<sl_cursor_shape>(SL_ARROW + i);
      }
    }
    return SL_ARROW;
  }

  /** @brief Do not leave the operator without a pointer when switching secure desktops. */
  inline sl_cursor_shape current_shape() {
    CURSORINFO info {};
    info.cbSize = sizeof(info);
    if (!GetCursorInfo(&info)) {
      return SL_ARROW;
    }
    return (info.flags & CURSOR_SHOWING) ? system_shape(info.hCursor) : SL_HIDDEN;
  }
}  // namespace office
