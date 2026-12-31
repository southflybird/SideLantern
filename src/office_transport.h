/**
 * @file src/office_transport.h
 * @brief Office input priority and opt-in per-frame parity limits.
 */
#pragma once

#include "compat/moonlight.h"
#include "office_pacing.h"
#include "stream_congestion.h"

#include <cstring>
#include <span>

namespace office {
  /** @brief Extend interactive priority for typing, scrolling, clicks and button-held motion only. */
  inline void observe_input(const request_t &request, std::span<const std::uint8_t> payload, cadence::clock::time_point now = cadence::clock::now()) {
    if (!request || payload.size() < sizeof(NV_INPUT_HEADER)) {
      return;
    }
    NV_INPUT_HEADER header {};
    std::memcpy(&header, payload.data(), sizeof(header));
    // Magic is little endian; office capture is only negotiated on Windows.
    switch (header.magic) {
      case MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5:
      case MOUSE_BUTTON_UP_EVENT_MAGIC_GEN5:
        {
          if (payload.size() < sizeof(NV_MOUSE_BUTTON_PACKET)) {
            return;
          }
          const auto button = payload[offsetof(NV_MOUSE_BUTTON_PACKET, button)];
          if (button < 1 || button > 5) {
            return;
          }
          const unsigned bit = 1u << button;
          if (header.magic == MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5) {
            request->buttons |= bit;
          } else {
            request->buttons &= ~bit;
          }
          break;
        }
      case MOUSE_MOVE_ABS_MAGIC:
      case MOUSE_MOVE_REL_MAGIC_GEN5:
        if (!request->buttons) {
          return;
        }
        break;
      case SCROLL_MAGIC_GEN5:
      case SS_HSCROLL_MAGIC:
      case KEY_DOWN_EVENT_MAGIC:
      case KEY_UP_EVENT_MAGIC:
      case UTF8_TEXT_EVENT_MAGIC:
        break;
      default:
        return;
    }
    request->input_until.store(ticks(now) + 180);
  }

  /** @brief Use exactly the same negotiated floor for pacing estimates and Reed-Solomon encoding. */
  inline int parity_floor(int minimum, const request_t &request, int frame_type, std::size_t data_packets, int percentage, const stream::congestion_controller_t *link, cadence::clock::time_point now = cadence::clock::now()) {
    if (request && request->small_fec && minimum == 2 && frame_type == 1 && data_packets > 0 && data_packets <= 6 && percentage > 0 && data_packets * percentage <= 100 && link && link->allow_office_parity_reduction(now)) {
      return 1;
    }
    return minimum;
  }
}  // namespace office
