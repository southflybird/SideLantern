/**
 * @file player/tests/office_test.cpp
 * @brief Exercise the compiled Moonlight SDP generator and SDL cursor metadata path offline.
 */
#include "office_cursor.h"
#include "player_app.h"
#include "stream_config.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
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
  /** @brief Validate corrected, retained and invalidated colors at a single white/red transition. */
  bool verify_chroma(SDL_Renderer *renderer, sidelantern::player::WindowsSdrVideo &converter, SDL_Texture *texture, const sidelantern::player::DecodedFrame &frame) {
    using namespace sidelantern::player;
    if (!frame.chroma || frame.chroma->delta.patches.empty() || frame.chroma->number != 1) {
      return false;
    }
    const SDL_FRect crop {2912, 0, 320, 180};
    const SDL_Rect sample {159, 90, 1, 1};
    auto check = [&](const ChromaPicture &picture, int expected) {
      auto *rgb = converter.convert(renderer, texture, &picture, frame.width, frame.height);
      if (!rgb || !SDL_RenderTexture(renderer, rgb, &crop, nullptr)) {
        return false;
      }
      std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> raw(SDL_RenderReadPixels(renderer, &sample), SDL_DestroySurface);
      std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> pixel(raw ? SDL_ConvertSurface(raw.get(), SDL_PIXELFORMAT_RGBA32) : nullptr, SDL_DestroySurface);
      Uint8 r, g, b, a;
      if (!pixel || !SDL_ReadSurfacePixel(pixel.get(), 0, 0, &r, &g, &b, &a)) {
        return false;
      }
      std::fprintf(stderr, "Chroma frame %u RGB %d %d %d\n", picture.number, r, g, b);
      return r >= 250 && std::abs(g - expected) <= 6 && std::abs(b - expected) <= 6;
    };
    auto again = *frame.chroma;
    again.number = 4;
    return check(*frame.chroma, 255) && check({2, {}}, 255) &&
           check({3, {false, {5 * 240 + 191}, {}}}, 228) && check(again, 255) && check({6, {}}, 228);
  }

  /** @brief Decode the host's synthetic 4K IDR and check the actual SDR shader output. */
  bool readback_sdr(SDL_Renderer *renderer, const char *path) {
    using namespace sidelantern::player;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size <= 0 || size > 4 * 1024 * 1024) {
      return false;
    }
    std::string bytes(static_cast<size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
      return false;
    }
    const auto suffix = std::getenv("SL_TEST_CHROMA_SEI");
    if (suffix) {
      std::ifstream sei(suffix, std::ios::binary | std::ios::ate);
      const auto count = sei.tellg();
      if (count <= 0 || count > static_cast<std::streamoff>(office::chroma::max_bytes)) {
        return false;
      }
      sei.seekg(0);
      const auto offset = bytes.size();
      bytes.resize(offset + static_cast<size_t>(count) + 127, '\0');
      if (!sei.read(bytes.data() + offset, static_cast<std::streamsize>(count))) {
        return false;
      }
      sl_office_reset(1, 1, 1);
      STREAM_CONFIGURATION config {};
      config.colorSpace = COLORSPACE_REC_709;
      int format = VIDEO_FORMAT_H265;
      sl_office_select_sdr(SL_OFFICE_SDR_OFFER "\n" SL_CHROMA_OFFER, SCM_HEVC_MAIN10, &config, &format);
    }
    auto presenter = std::make_shared<WindowsD3D11Presenter>();
    std::string error;
    if (!presenter->initialize(renderer, error) || !presenter->supports_hevc_main10(3840, 2160) || presenter->supports_hevc_main10(0, 2160)) {
      std::fprintf(stderr, "Main10 device check failed: %s\n", error.c_str());
      return false;
    }
    VideoDecoder decoder;
    decoder.set_d3d11_presenter(presenter);
    decoder.set_zero_copy_enabled(true);
    LENTRY entry {};
    entry.data = bytes.data();
    entry.length = static_cast<int>(bytes.size());
    DECODE_UNIT unit {};
    unit.frameNumber = 1;
    unit.frameType = FRAME_TYPE_IDR;
    unit.fullLength = entry.length;
    unit.bufferList = &entry;
    DecodedFrame frame;
    if (decoder.setup(VIDEO_FORMAT_H265_MAIN10, 3840, 2160, 60) != 0 || decoder.submit_decode_unit(&unit) != DR_OK || !decoder.consume_latest_frame(frame) || !frame.has_d3d11_slot() || frame.format != FramePixelFormat::P010 || !frame.full_range || frame.is_pq_hdr || frame.color_matrix != FrameColorMatrix::BT709) {
      std::fprintf(stderr, "Expected zero-copy P010, full-range BT.709 SDR\n");
      return false;
    }
    const auto acquired = presenter->acquire_sdl_texture(renderer, frame.d3d11_slot_index(), frame.d3d11_slot_generation(), frame.coded_width, frame.coded_height, frame.format, select_video_colorspace(frame, false));
    WindowsSdrVideo converter;
    auto *rgb = acquired.texture && converter.prepare(renderer) ? converter.convert(renderer, acquired.texture) : nullptr;
    if (!rgb || !SDL_RenderTexture(renderer, rgb, nullptr, nullptr) || converter.convert(renderer, acquired.texture) != rgb || !SDL_RenderTexture(renderer, rgb, nullptr, nullptr)) {
      std::fprintf(stderr, "P010 render failed: %s %s\n", acquired.error.c_str(), SDL_GetError());
      converter.reset();
      return false;
    }
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> linear(SDL_RenderReadPixels(renderer, nullptr), SDL_DestroySurface);
    // Sample the white/red boundary at native scale. Left-sited chroma is
    // interpolated on the last white pixel and fully red on the first red pixel.
    const SDL_FRect crop {2912, 0, 320, 180};
    const SDL_Rect boundary {159, 90, 2, 1};
    const bool drawn = SDL_RenderTexture(renderer, rgb, &crop, nullptr);
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> edge(drawn ? SDL_RenderReadPixels(renderer, &boundary) : nullptr, SDL_DestroySurface);
    const bool corrected = !suffix || verify_chroma(renderer, converter, acquired.texture, frame);
    converter.reset();
    if (!corrected || !linear || linear->format != SDL_PIXELFORMAT_RGBA64_FLOAT || !edge) {
      return false;
    }
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_ConvertSurface(linear.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!image) {
      return false;
    }
    constexpr std::array<int, 5> levels {0, 16, 128, 255, 255};
    bool ok = true;
    for (int i = 0; i < 5; ++i) {
      Uint8 r, g, b, a;
      if (!SDL_ReadSurfacePixel(image.get(), (2 * i + 1) * image->w / 10, image->h / 2, &r, &g, &b, &a)) {
        return false;
      }
      std::fprintf(stderr, "SDR bar %d RGB %d %d %d\n", i, r, g, b);
      const auto gb = i == 4 ? 0 : levels[i];
      ok = ok && std::abs(r - levels[i]) <= 4 && std::abs(g - gb) <= 4 && std::abs(b - gb) <= 4;
    }
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> pixels(SDL_ConvertSurface(edge.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    for (int i = 0; i < 2; ++i) {
      Uint8 r, g, b, a;
      if (!pixels || !SDL_ReadSurfacePixel(pixels.get(), i, 0, &r, &g, &b, &a)) {
        return false;
      }
      std::fprintf(stderr, "SDR edge %d RGB %d %d %d\n", i, r, g, b);
      const auto gb = i ? 0 : 228;
      ok = ok && r >= 250 && std::abs(g - gb) <= 6 && std::abs(b - gb) <= 6;
    }
    return ok;
  }

  /** @brief Use a hidden D3D11 window, never a production stream or desktop screenshot. */
  bool gpu_sdr(const char *path) {
    SDL_SetHint(SDL_HINT_RENDER_DIRECT3D_THREADSAFE, "1");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      return false;
    }
    SDL_Window *window = SDL_CreateWindow("office-sdr-readback", 320, 180, SDL_WINDOW_HIDDEN);
    const auto props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, window);
    SDL_SetStringProperty(props, SDL_PROP_RENDERER_CREATE_NAME_STRING, "direct3d11");
    SDL_SetNumberProperty(props, SDL_PROP_RENDERER_CREATE_OUTPUT_COLORSPACE_NUMBER, SDL_COLORSPACE_SRGB_LINEAR);
    SDL_Renderer *renderer = window ? SDL_CreateRendererWithProperties(props) : nullptr;
    SDL_DestroyProperties(props);
    const bool ok = renderer && readback_sdr(renderer, path);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return ok;
  }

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
  std::string announcement(bool absolute, const char *offer = "", bool main10 = true, int caps = SCM_HEVC_MAIN10, bool hdr = false) {
    using namespace sidelantern::player;
    StartCommand cmd;
    cmd.host_address = "127.0.0.1";
    cmd.width = 3840;
    cmd.height = 2160;
    cmd.fps = 60;
    cmd.bitrate_kbps = 20000;
    cmd.codec = "hevc";
    cmd.mouse_mode = absolute ? "absolute" : "relative";
    cmd.hdr = hdr;
    cmd.server_codec_mode_support = caps;
    populate_stream_configuration(cmd, StreamConfig);
    sl_office_reset(cmd.mouse_mode == "absolute", !cmd.hdr, main10);
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = -1;
    VideoPortNumber = 47998;
    RemoteAddr.ss_family = AF_INET;
    NegotiatedVideoFormat = hdr ? VIDEO_FORMAT_H265_MAIN10 : VIDEO_FORMAT_H265;
    sl_office_select_sdr(offer, caps, &StreamConfig, &NegotiatedVideoFormat);
    int length = 0;
    char *payload = getSdpPayloadForStreamConfig(14, &length);
    if (!payload) {
      return {};
    }
    const std::string result(payload, length);
    std::free(payload);
    return result;
  }

  /** @brief Exercise actual Moonlight SDP fields for Rec. 709 full range, fallback and HDR isolation. */
  bool office_video() {
    constexpr auto offer = "sprop-parameter-sets=AAAAAU\n" SL_OFFICE_SDR_OFFER "\r\n" SL_CHROMA_OFFER "\r\n";
    for (auto legacy : {SL_OFFICE_SDR_OFFER, SL_OFFICE_SDR_OFFER "\n" SL_CHROMA_OFFER "0", SL_CHROMA_OFFER}) {
      if (announcement(true, legacy).find(SL_CHROMA_ATTRIBUTE) != std::string::npos || sl_chroma_requested()) {
        return false;
      }
    }
    for (bool hw : {false, true}) {
      for (int caps : {SCM_HEVC, SCM_HEVC | SCM_HEVC_MAIN10}) {
        const auto sdp = announcement(true, offer, hw, caps);
        const bool ten = hw && (caps & SCM_HEVC_MAIN10);
        if ((sdp.find(SL_CHROMA_OFFER) != std::string::npos) != ten || sl_chroma_requested() != ten) {
          return false;
        }
        if (sdp.find(SL_OFFICE_SDR_OFFER) == std::string::npos || sdp.find("a=x-nv-video[0].encoderCscMode:3") == std::string::npos || sdp.find(ten ? "dynamicRangeMode:1" : "dynamicRangeMode:0") == std::string::npos || NegotiatedVideoFormat != (ten ? VIDEO_FORMAT_H265_MAIN10 : VIDEO_FORMAT_H265) || !(StreamConfig.supportedVideoFormats & NegotiatedVideoFormat)) {
          return false;
        }
      }
    }
    for (const auto *invalid : {"", "x" SL_OFFICE_SDR_OFFER, SL_OFFICE_SDR_OFFER "0"}) {
      const auto sdp = announcement(true, invalid);
      if (sdp.find(SL_OFFICE_SDR_ATTRIBUTE) != std::string::npos || sdp.find("encoderCscMode:2") == std::string::npos || NegotiatedVideoFormat != VIDEO_FORMAT_H265) {
        return false;
      }
    }
    const auto hdr = announcement(true, offer, true, SCM_HEVC_MAIN10, true);
    if (hdr.find("encoderCscMode:4") == std::string::npos || hdr.find(SL_OFFICE_SDR_ATTRIBUTE) != std::string::npos) {
      return false;
    }
    const auto relative = announcement(false, offer);
    return relative.find("encoderCscMode:2") != std::string::npos && relative.find(SL_OFFICE_SDR_ATTRIBUTE) == std::string::npos;
  }
}  // namespace

/** @brief Isolated GPU test entry for a client running an independent, live session. */
bool test_office_sdr_readback(const char *path) {
  return gpu_sdr(path);
}

/** @brief Check wire opt-in, invalid input, system shapes, fallback and session reset. */
bool test_office_cursor() {
  using namespace sidelantern::player;
  if (const auto *path = std::getenv("SL_TEST_OFFICE_SDR_FRAME"); path && !test_office_sdr_readback(path)) {
    return false;
  }
  if (!office_video()) {
    return false;
  }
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
