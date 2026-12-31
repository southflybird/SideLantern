/**
 * @file player/src/office_bridge.c
 * @brief Negotiate office video and transfer cursor metadata without SDL on the network worker.
 */
#include "office_bridge.h"

#include <stdatomic.h>
#include <string.h>

static atomic_int requested;  ///< Set before starting the connection worker.
static atomic_int shape;  ///< Latest shape for the SDL thread.
static atomic_int sdr_depth;  ///< Zero disables SDR negotiation for HDR and relative mouse sessions.

void sl_office_reset(int enabled, int sdr, int main10) {
  atomic_store(&shape, SL_VIDEO_CURSOR);
  atomic_store(&sdr_depth, enabled && sdr ? (main10 ? 10 : 8) : 0);
  atomic_store(&requested, enabled);
}

void sl_office_select_sdr(const char *offer, int server_codecs, PSTREAM_CONFIGURATION config, int *format) {
  const int depth = atomic_load(&sdr_depth);
  if (!depth || *format != VIDEO_FORMAT_H265 || config->colorSpace != COLORSPACE_REC_709) {
    return;
  }
  const char *line = strstr(offer, SL_OFFICE_SDR_OFFER);
  if (!line || (line != offer && line[-1] != '\n')) {
    return;
  }
  const char end = line[sizeof(SL_OFFICE_SDR_OFFER) - 1];
  if (end != '\n' && end != '\r' && end != '\0') {
    return;
  }
  config->colorRange = COLOR_RANGE_FULL;
  if (depth == 10 && (server_codecs & SCM_HEVC_MAIN10)) {
    config->supportedVideoFormats |= VIDEO_FORMAT_H265_MAIN10;
    *format = VIDEO_FORMAT_H265_MAIN10;
  }
}

int sl_office_requested(void) {
  return atomic_load(&requested);
}

void sl_office_receive(const unsigned char *data, int length) {
  if (sl_office_requested() && length == 1 && data && data[0] < SL_SHAPE_COUNT) {
    atomic_store(&shape, data[0]);
  }
}

enum sl_cursor_shape sl_office_shape(void) {
  return (enum sl_cursor_shape) atomic_load(&shape);
}
