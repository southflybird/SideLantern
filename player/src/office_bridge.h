/**
 * @file player/src/office_bridge.h
 * @brief Single-session handoff between Moonlight's control worker and SDL's main thread.
 */
#pragma once

#include "../../src/office_wire.h"

#include <Limelight.h>

#ifdef __cplusplus
extern "C" {
#endif

  /** @brief Reset the cursor and record the local SDR hardware limit before starting Moonlight. */
  void sl_office_reset(int enabled, int sdr, int main10);
  /** @brief Upgrade only mutually opted-in SDR HEVC sessions after Moonlight chooses the codec. */
  void sl_office_select_sdr(const char *offer, int server_codecs, PSTREAM_CONFIGURATION config, int *format);
  /** @brief Return whether to request office mode in this connection's SDP. */
  int sl_office_requested(void);
  /** @brief Whether this connection negotiated Main10 SDR chroma updates. */
  int sl_chroma_requested(void);
  /** @brief Accept only one valid shape byte for an opted-in session. */
  void sl_office_receive(const unsigned char *data, int length);
  /** @brief Read the most recent reliable shape transition. */
  enum sl_cursor_shape sl_office_shape(void);

#ifdef __cplusplus
}
#endif
