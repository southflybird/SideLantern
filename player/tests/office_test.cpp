/**
 * @file player/tests/office_test.cpp
 * @brief Exercise the compiled Moonlight SDP generator and SDL cursor metadata path offline.
 */
#include "office_cursor.h"
#include "stream_config.h"

#include <cstdlib>
#include <string>
#include <winsock2.h>

// Narrow declarations for private C globals used by the real SDP generator. This test
// runs last and never starts a streaming connection or sends a packet.
extern "C" {
  extern struct sockaddr_storage RemoteAddr;
  extern int AppVersionQuad[4];
  extern STREAM_CONFIGURATION StreamConfig;
  extern int NegotiatedVideoFormat;
  extern uint16_t VideoPortNumber;
  char *getSdpPayloadForStreamConfig(int rtspClientVersion, int *length);
}

namespace {
  /** @brief Check visibility, shape caching, focus loss and teardown on the SDL main thread. */
  bool native_pointer() {
    using namespace sidelantern::player;
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      return false;
    }
    SDL_Window *window = SDL_CreateWindow("office-pointer-test", 64, 64, SDL_WINDOW_HIDDEN);
    OfficeCursor cursor;
    cursor.update(true);
    bool ok = window && !SDL_CursorVisible();
    const unsigned char text = SL_TEXT;
    const unsigned char hidden = SL_HIDDEN;
    sl_office_receive(&text, 1);
    cursor.update(true);
    auto *ibeam = SDL_GetCursor();
    ok = ok && SDL_CursorVisible() && ibeam && ibeam != SDL_GetDefaultCursor();
    cursor.update(false);
    ok = ok && SDL_CursorVisible() && SDL_GetCursor() == SDL_GetDefaultCursor();
    cursor.update(true);
    ok = ok && SDL_GetCursor() == ibeam;
    sl_office_receive(&hidden, 1);
    cursor.update(true);
    ok = ok && !SDL_CursorVisible();
    cursor.reset();
    ok = ok && SDL_CursorVisible() && SDL_GetCursor() == SDL_GetDefaultCursor();
    if (window) {
      SDL_DestroyWindow(window);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return ok;
  }

  /** @brief Build a real session announcement for the local 4K HEVC profile. */
  std::string announcement(bool absolute) {
    using namespace sidelantern::player;
    StartCommand cmd;
    cmd.host_address = "127.0.0.1";
    cmd.width = 3840;
    cmd.height = 2160;
    cmd.fps = 60;
    cmd.bitrate_kbps = 20000;
    cmd.codec = "hevc";
    cmd.mouse_mode = absolute ? "absolute" : "relative";
    populate_stream_configuration(cmd, StreamConfig);
    sl_office_reset(cmd.mouse_mode == "absolute");
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = -1;
    VideoPortNumber = 47998;
    RemoteAddr.ss_family = AF_INET;
    NegotiatedVideoFormat = VIDEO_FORMAT_H265;
    int length = 0;
    char *payload = getSdpPayloadForStreamConfig(14, &length);
    if (!payload) {
      return {};
    }
    const std::string result(payload, length);
    std::free(payload);
    return result;
  }
}  // namespace

/** @brief Check wire opt-in, invalid input, system shapes, fallback and session reset. */
bool test_office_cursor() {
  using namespace sidelantern::player;
  const auto sdp = announcement(true);
  if (sdp.find("a=x-sidelantern-office:1") == std::string::npos || sdp.find("a=x-nv-video[0].maxFPS:60") == std::string::npos || sdp.find("a=x-nv-video[0].clientViewportWd:3840") == std::string::npos || sdp.find("a=x-nv-video[0].clientViewportHt:2160") == std::string::npos || sdp.find("a=x-ml-video.configuredBitrateKbps:20000") == std::string::npos || sdp.find("a=x-nv-general.useReliableUdp:13") == std::string::npos || sl_office_shape() != SL_VIDEO_CURSOR) {
    return false;
  }
  if (!native_pointer()) {
    return false;
  }
  for (unsigned char value = SL_HIDDEN; value < SL_SHAPE_COUNT; ++value) {
    sl_office_receive(&value, 1);
    if (sl_office_shape() != value) {
      return false;
    }
  }
  const unsigned char invalid = 255;
  const unsigned char hidden = SL_HIDDEN;
  sl_office_receive(&invalid, 1);
  sl_office_receive(nullptr, 1);
  sl_office_receive(&hidden, 0);
  sl_office_receive(&hidden, 2);
  if (sl_office_shape() != SL_HAND || system_cursor(SL_TEXT) != SDL_SYSTEM_CURSOR_TEXT || system_cursor(SL_HAND) != SDL_SYSTEM_CURSOR_POINTER || system_cursor(SL_NS) != SDL_SYSTEM_CURSOR_NS_RESIZE || system_cursor(SL_HIDDEN) != SDL_SYSTEM_CURSOR_DEFAULT) {
    return false;
  }
  const unsigned char fallback = SL_VIDEO_CURSOR;
  sl_office_receive(&fallback, 1);
  if (sl_office_shape() != SL_VIDEO_CURSOR) {
    return false;
  }
  sl_office_receive(&hidden, 1);
  const auto legacy = announcement(false);
  sl_office_receive(&hidden, 1);
  return sdp.find("a=x-sidelantern-office-fec:1") != std::string::npos && !legacy.empty() && legacy.find(SL_OFFICE_ATTRIBUTE) == std::string::npos &&
         !sl_office_requested() && sl_office_shape() == SL_VIDEO_CURSOR;
}
