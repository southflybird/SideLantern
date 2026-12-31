/**
 * @file player/src/office_bridge.c
 * @brief Transfer cursor metadata without calling SDL on the network worker.
 */
#include "office_bridge.h"

#include <stdatomic.h>

static atomic_int requested;  ///< Set before starting the connection worker.
static atomic_int shape;  ///< Latest shape for the SDL thread.

void sl_office_reset(int enabled) {
  atomic_store(&shape, SL_VIDEO_CURSOR);
  atomic_store(&requested, enabled);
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
