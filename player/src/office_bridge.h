/**
 * @file player/src/office_bridge.h
 * @brief Single-session handoff between Moonlight's control worker and SDL's main thread.
 */
#pragma once

#include "../../src/office_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

  /** @brief Start with no acknowledgement before connecting or after stopping Moonlight. */
  void sl_office_reset(int enabled);
  /** @brief Return whether to request office mode in this connection's SDP. */
  int sl_office_requested(void);
  /** @brief Accept only one valid shape byte for an opted-in session. */
  void sl_office_receive(const unsigned char *data, int length);
  /** @brief Read the most recent reliable shape transition. */
  enum sl_cursor_shape sl_office_shape(void);

#ifdef __cplusplus
}
#endif
