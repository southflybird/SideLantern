/**
 * @file tests/unit/test_office_mode.cpp
 * @brief Verify office stream negotiation, cursor transitions and real GPU frame equality.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

// lib includes
#include <rs.h>

// local includes
#include "src/office_mode.h"
#include "src/office_transport.h"

#ifdef _WIN32
  // platform includes
  #include <d3d11.h>
  #include <wrl/client.h>

  // local includes
  #include "src/config.h"
  #include "src/nvenc/nvenc_config.h"
  #include "src/nvenc/nvenc_dynamic_factory.h"
  #include "src/platform/windows/office_capture.h"
  #include "src/platform/windows/office_cursor.h"
  #include "src/platform/windows/office_frames.h"
  #include "src/platform/windows/office_pointer.h"
  #include "src/platform/windows/office_worker.h"
  #include "src/utility.h"
  #include "src/video.h"
#endif

TEST(OfficeMode, IsolatesClientsAndRequiresExactVersionAndReliableProtocol) {
  EXPECT_FALSE(office::negotiate("", 13));
  EXPECT_FALSE(office::negotiate("10", 13));
  EXPECT_FALSE(office::negotiate("1", 1));
  auto first = office::negotiate("1", 13);
  auto second = office::negotiate("1", 13);
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_FALSE(first->local.load());
  first->local.store(true);
  EXPECT_FALSE(second->local.load());
  EXPECT_FALSE(first->small_fec);
  EXPECT_FALSE(office::negotiate("1", 13, "10")->small_fec);
  EXPECT_TRUE(office::negotiate("1", 13, "1")->small_fec);
}

TEST(OfficeMode, LimitsOnlyIdleFpsAndPreservesLegacyDefaults) {
  EXPECT_EQ(office::minimum_fps(0, 60, true, true), 2);
  EXPECT_EQ(office::minimum_fps(30, 60, true, false), 2);
  EXPECT_EQ(office::minimum_fps(0, 120, true, false), 2);
  EXPECT_EQ(office::minimum_fps(2, 60, true, false), 2);
  EXPECT_EQ(office::minimum_fps(0, 1, true, false), 1);
  EXPECT_EQ(office::minimum_fps(0, 60, false, false), 30);
  EXPECT_EQ(office::minimum_fps(0, 120, false, true), 60);
  EXPECT_EQ(office::minimum_fps(80, 60, false, true), 60);
  EXPECT_EQ(office::minimum_fps(80, 60, false, false), 80);
}

TEST(OfficeMode, SendsOnlyChangesRetriesFailuresAndRevokesOnFallback) {
  using namespace std::chrono_literals;
  office::cursor_sender sender;
  const auto start = std::chrono::steady_clock::now();
  int samples = 0;
  auto shape = SL_TEXT;
  const auto sample = [&]() {
    ++samples;
    return shape;
  };
  std::vector<sl_cursor_shape> seen;
  const auto send = [&](sl_cursor_shape next) {
    seen.push_back(next);
    return seen.size() != 1;
  };
  sender.update(start, false, sample, send);
  EXPECT_EQ(samples, 0);
  EXPECT_TRUE(seen.empty());
  sender.update(start + 8ms, true, sample, send);
  sender.update(start + 9ms, true, sample, send);
  EXPECT_EQ(samples, 1);
  sender.update(start + 16ms, true, sample, send);
  sender.update(start + 24ms, true, sample, send);
  shape = SL_HIDDEN;
  sender.update(start + 32ms, true, sample, send);
  sender.update(start + 40ms, false, sample, send);
  EXPECT_EQ(seen, (std::vector<sl_cursor_shape> {SL_TEXT, SL_TEXT, SL_HIDDEN, SL_VIDEO_CURSOR}));
}

TEST(OfficeMode, SmallFramesRetainParityAndRespectFeedback) {
  using namespace std::chrono_literals;
  const auto start = office::cadence::clock::now();
  stream::congestion_controller_t link(20000, 0, start);
  const auto request = office::negotiate("1", 13, "1");
  EXPECT_FALSE(link.allow_office_parity_reduction(start + 10s));
  link.on_rtt_sample(17, start + 9s);
  EXPECT_FALSE(link.allow_office_parity_reduction(start + 9s));
  const auto t = start + 10s;
  EXPECT_EQ(office::parity_floor(2, request, 1, 1, 20, &link, t), 1);
  EXPECT_EQ(office::parity_floor(2, request, 1, 5, 20, &link, t), 1);
  EXPECT_EQ(office::parity_floor(2, request, 1, 6, 20, &link, t), 2);
  EXPECT_EQ(office::parity_floor(2, request, 1, 7, 10, &link, t), 2);
  EXPECT_EQ(office::parity_floor(2, request, 1, 1, 0, &link, t), 2);
  EXPECT_EQ(office::parity_floor(2, request, 2, 1, 20, &link, t), 2);
  EXPECT_EQ(office::parity_floor(2, request, 5, 1, 20, &link, t), 2);
  EXPECT_EQ(office::parity_floor(3, request, 1, 1, 20, &link, t), 3);
  EXPECT_EQ(office::parity_floor(2, {}, 1, 1, 20, &link, t), 2);
  EXPECT_EQ(office::parity_floor(2, office::negotiate("1", 13), 1, 1, 20, &link, t), 2);
  EXPECT_EQ(office::parity_floor(2, request, 1, 1, 20, nullptr, t), 2);
  EXPECT_FALSE(link.allow_office_parity_reduction(t + 2s));
  link.on_rtt_sample(70, t + 2s);
  EXPECT_FALSE(link.allow_office_parity_reduction(t + 2s));
  link.on_rtt_sample(17, t + 3s);
  link.on_frame_fec_status(t + 3s);
  EXPECT_FALSE(link.allow_office_parity_reduction(t + 3s));
  link.on_rtt_sample(17, t + 13s);
  EXPECT_TRUE(link.allow_office_parity_reduction(t + 13s));
  link.on_loss_stats(1, 1000, t + 13s);
  EXPECT_FALSE(link.allow_office_parity_reduction(t + 13s));
}

/** @brief Exercise actual Moonlight Reed-Solomon recovery over every eligible packet count. */
TEST(OfficeMode, RecoversEverySingleMissingDataPacketAtReducedParity) {
  using namespace std::chrono_literals;
  const auto start = office::cadence::clock::now();
  stream::congestion_controller_t link(20000, 0, start);
  link.on_rtt_sample(17, start + 10s);
  const auto request = office::negotiate("1", 13, "1");
  constexpr int bytes = 1408;
  for (int count = 1; count <= 6; ++count) {
    const auto parity = office::parity_floor(2, request, 1, count, 10, &link, start + 10s);
    ASSERT_EQ(parity, 1);
    std::unique_ptr<reed_solomon, decltype(&reed_solomon_release)> codec(reed_solomon_new(count, parity), reed_solomon_release);
    ASSERT_TRUE(codec);
    std::array<std::array<std::uint8_t, bytes>, 7> data {};
    std::array<std::uint8_t *, 7> pointers {};
    for (int i = 0; i < count + parity; ++i) {
      pointers[i] = data[i].data();
      for (int j = 0; j < bytes; ++j) {
        data[i][j] = static_cast<std::uint8_t>(31 * i + j);
      }
    }
    ASSERT_EQ(reed_solomon_encode(codec.get(), pointers.data(), count + parity, bytes), 0);
    for (int missing = 0; missing < count; ++missing) {
      const auto expected = data[missing];
      data[missing].fill(0);
      std::array<std::uint8_t, 7> marks {};
      marks[missing] = 1;
      ASSERT_EQ(reed_solomon_decode(codec.get(), pointers.data(), marks.data(), count + parity, bytes), 0);
      EXPECT_EQ(data[missing], expected);
    }
  }
}

TEST(OfficeMode, BoostsOnlyInteractiveInputOnItsOwnSession) {
  using namespace std::chrono_literals;
  auto state = office::negotiate("1", 13);
  const auto t = office::cadence::clock::now();
  const auto event = [&](std::uint32_t magic, unsigned char button = 1) {
    NV_MOUSE_BUTTON_PACKET packet {};
    packet.header.magic = magic;
    packet.button = button;
    std::array<std::uint8_t, sizeof(packet)> bytes {};
    std::memcpy(bytes.data(), &packet, sizeof(packet));
    state->input_until.store(0);
    office::observe_input(state, bytes, t);
    return state->input_until.load() == office::ticks(t) + 180;
  };
  office::observe_input(state, {}, t);
  EXPECT_FALSE(event(0xffffffffu));
  EXPECT_FALSE(event(MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5, 0));
  EXPECT_FALSE(event(MOUSE_MOVE_ABS_MAGIC));
  EXPECT_TRUE(event(MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5));
  EXPECT_TRUE(event(MOUSE_MOVE_ABS_MAGIC));
  EXPECT_TRUE(event(MOUSE_BUTTON_UP_EVENT_MAGIC_GEN5));
  EXPECT_FALSE(event(MOUSE_MOVE_REL_MAGIC_GEN5));
  EXPECT_TRUE(event(KEY_DOWN_EVENT_MAGIC));
  EXPECT_TRUE(event(KEY_UP_EVENT_MAGIC));
  EXPECT_TRUE(event(UTF8_TEXT_EVENT_MAGIC));
  EXPECT_TRUE(event(SCROLL_MAGIC_GEN5));
  EXPECT_TRUE(event(SS_HSCROLL_MAGIC));
  EXPECT_EQ(office::negotiate("1", 13)->input_until.load(), 0);
}

#ifdef _WIN32
TEST(OfficeMode, CombinesTinyChangesWithoutLosingFinalPixels) {
  using namespace std::chrono_literals;
  using office::cadence;
  EXPECT_EQ(cadence::interval(0, 3840, 2160), 0ms);
  EXPECT_EQ(cadence::interval(16, 3840, 2160), 200ms);
  EXPECT_EQ(cadence::interval(17, 3840, 2160), 83ms);
  EXPECT_EQ(cadence::interval(648, 3840, 2160), 83ms);
  EXPECT_EQ(cadence::interval(649, 3840, 2160), 0ms);
  const auto request = office::negotiate("1", 13);
  cadence rate;
  safe::event_t<std::shared_ptr<platf::img_t>> images;
  const auto tiny = std::make_shared<platf::img_t>();
  tiny->width = 3840;
  tiny->height = 2160;
  tiny->changed_tiles = 1;
  const auto full = std::make_shared<platf::img_t>();
  const auto normal = [] {
    return false;
  };
  images.raise(tiny);
  EXPECT_EQ(rate.next(images, 500ms, request, normal), tiny);
  images.raise(tiny);
  bool injected = false;
  EXPECT_EQ(rate.next(images, 500ms, request, [&] {
    if (!injected) {
      images.raise(full);
      injected = true;
    }
    return false;
  }),
            full);
  images.raise(tiny);
  EXPECT_EQ(rate.next(images, 10ms, request, normal), tiny);
  images.raise(tiny);
  request->input_until.store(office::ticks(cadence::clock::now() + 1s));
  EXPECT_EQ(rate.next(images, 500ms, request, normal), tiny);
  images.raise(tiny);
  EXPECT_EQ(rate.next(images, 500ms, {}, normal), tiny);
  EXPECT_FALSE(rate.next(images, 0ms, request, normal));
}

TEST(OfficeMode, KeepsLocalPlaneWhileHiddenAndDebouncesConflictingEvidence) {
  using namespace std::chrono_literals;
  office::pointer_plane plane;
  const auto t = std::chrono::steady_clock::now();
  std::optional<bool> showing = true;
  const auto query = [&] {
    return showing;
  };
  EXPECT_FALSE(plane.update(false, true, query, t));
  EXPECT_FALSE(plane.update(true, false, query, t));
  EXPECT_TRUE(plane.update(true, true, query, t));
  showing = false;
  EXPECT_TRUE(plane.update(true, false, query, t + 10ms));
  EXPECT_TRUE(plane.update(false, false, query, t + 10s));
  showing = std::nullopt;
  EXPECT_TRUE(plane.update(false, false, query, t + 20s));
  showing = true;
  EXPECT_TRUE(plane.update(false, false, query, t + 21s));
  EXPECT_TRUE(plane.update(false, false, query, t + 21s + 99ms));
  EXPECT_TRUE(plane.update(true, true, query, t + 22s));
  EXPECT_TRUE(plane.update(true, false, query, t + 23s));
  EXPECT_FALSE(plane.update(false, false, query, t + 23s + 100ms));
  EXPECT_TRUE(plane.update(true, true, query, t + 24s));
}

TEST(OfficeMode, FullRangeHevcKeepsSdrAtBothDepthsEvenOnAnHdrOutput) {
  video::config_t client {};
  client.videoFormat = 1;
  client.encoderCscMode = 3;
  EXPECT_FALSE(client.office_sdr());
  for (const auto version : {"", "10", "0"}) {
    client.office_cursor = office::negotiate("1", 13, "1", version);
    EXPECT_FALSE(client.office_sdr());
  }
  client.office_cursor = office::negotiate("1", 13, "1", "1");
  ASSERT_TRUE(client.office_sdr());
  for (int depth : {0, 1}) {
    client.dynamicRange = depth;
    for (bool hdr : {false, true}) {
      const auto color = video::colorspace_from_client_config(client, hdr);
      EXPECT_EQ(color.colorspace, video::colorspace_e::rec709);
      EXPECT_TRUE(color.full_range);
      EXPECT_FALSE(video::colorspace_is_hdr(color));
      EXPECT_EQ(color.bit_depth, depth ? 10U : 8U);
    }
  }
  client.videoFormat = 0;
  EXPECT_FALSE(client.office_sdr());
  client.videoFormat = 1;
  client.chromaSamplingType = 1;
  EXPECT_FALSE(client.office_sdr());
  client.chromaSamplingType = 0;
  client.encoderCscMode = 4;
  EXPECT_FALSE(client.office_sdr());
  EXPECT_TRUE(video::colorspace_is_hdr(video::colorspace_from_client_config(client, true)));
}

TEST(OfficeMode, TextQualityKeepsExplicitEncoderChoices) {
  nvenc::nvenc_config settings {};
  const auto automatic = nvenc::resolve_effective_nvenc_config(settings, {}, 20000, true);
  EXPECT_EQ(automatic.quality_preset, 5);
  EXPECT_EQ(automatic.two_pass, nvenc::nvenc_two_pass::full_resolution);
  EXPECT_TRUE(automatic.adaptive_quantization);
  EXPECT_EQ(automatic.vbv_percentage_increase, 30);
  settings.quality_preset_explicit = true;
  settings.quality_preset = 4;
  settings.adaptive_quantization_explicit = true;
  const auto custom = nvenc::resolve_effective_nvenc_config(settings, {}, 20000, true);
  EXPECT_EQ(custom.quality_preset, 4);
  EXPECT_FALSE(custom.adaptive_quantization);
  EXPECT_EQ(custom.two_pass, nvenc::nvenc_two_pass::full_resolution);
  settings.encoding_quality_preset = nvenc::nvenc_quality_profile::low_latency;
  EXPECT_EQ(nvenc::resolve_effective_nvenc_config(settings, {}, 20000, true).two_pass, nvenc::nvenc_two_pass::quarter_resolution);
}

/** @brief Export one synthetic SDR IDR for the companion player's optional GPU readback test. */
TEST(OfficeMode, EncodesFullRangeMain10BarsWithNativeNvenc) {
  const auto path = std::getenv("SL_TEST_OFFICE_SDR_FRAME");
  if (!path) {
    GTEST_SKIP() << "Set SL_TEST_OFFICE_SDR_FRAME to an unused test output path";
  }
  using Microsoft::WRL::ComPtr;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ASSERT_EQ(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), S_OK);
  auto factory = nvenc::nvenc_dynamic_factory::get();
  ASSERT_TRUE(factory);
  auto encoder = factory->create_nvenc_d3d11_native(device.Get());
  ASSERT_TRUE(encoder);
  video::config_t client {};
  client.width = 3840;
  client.height = 2160;
  client.framerate = 60;
  client.bitrate = 20000;
  client.slicesPerFrame = 1;
  client.videoFormat = 1;
  client.encoderCscMode = 3;
  client.dynamicRange = 1;
  client.office_cursor = office::negotiate("1", 13, "1", "1");
  const auto color = video::colorspace_from_client_config(client, false);
  ASSERT_TRUE(encoder->create_encoder({}, client, color, platf::pix_fmt_e::p010));
  auto texture = encoder->get_input_texture();
  ASSERT_NE(texture, nullptr);
  D3D11_TEXTURE2D_DESC desc {};
  texture->GetDesc(&desc);
  ASSERT_EQ(desc.Format, DXGI_FORMAT_P010);
  ASSERT_EQ(desc.Width, 3840u);
  ASSERT_EQ(desc.Height, 2160u);
  // P010 stores the ten most significant bits. Use black, near-black, gray, white and Rec.709 red.
  constexpr std::array<unsigned, 5> luma {0, 64, 512, 1023, 217};
  std::vector<std::uint16_t> bars(desc.Width * desc.Height * 3 / 2, 512u << 6);
  for (unsigned y = 0; y < desc.Height; ++y) {
    for (unsigned x = 0; x < desc.Width; ++x) {
      bars[y * desc.Width + x] = static_cast<std::uint16_t>(luma[x / 768] << 6);
    }
  }
  for (unsigned y = desc.Height; y < desc.Height * 3 / 2; ++y) {
    for (unsigned x = 3072; x < desc.Width; x += 2) {
      bars[y * desc.Width + x] = 395u << 6;
      bars[y * desc.Width + x + 1] = 1023u << 6;
    }
  }
  context->UpdateSubresource(texture, 0, nullptr, bars.data(), desc.Width * 2, 0);
  const auto frame = encoder->encode_frame(1, true);
  ASSERT_TRUE(frame.idr);
  ASSERT_FALSE(frame.data.empty());
  const auto file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  ASSERT_NE(file, INVALID_HANDLE_VALUE);
  auto close = util::fail_guard([&] {
    CloseHandle(file);
  });
  DWORD written = 0;
  ASSERT_TRUE(WriteFile(file, frame.data.data(), static_cast<DWORD>(frame.data.size()), &written, nullptr));
  EXPECT_EQ(written, frame.data.size());
}

TEST(OfficeMode, MapsWindowsSharedHandlesWithoutMovingThePointer) {
  EXPECT_EQ(office::system_shape(nullptr), SL_ARROW);
  EXPECT_EQ(office::system_shape(LoadCursor(nullptr, IDC_IBEAM)), SL_TEXT);
  EXPECT_EQ(office::system_shape(LoadCursor(nullptr, IDC_HAND)), SL_HAND);
  EXPECT_EQ(office::system_shape(LoadCursor(nullptr, IDC_SIZEWE)), SL_EW);
  EXPECT_EQ(office::system_shape(LoadCursor(nullptr, IDC_SIZENESW)), SL_NESW);
  EXPECT_LT(office::current_shape(), SL_SHAPE_COUNT);
}

/** @brief Opt-in smoke test of the active monitor. Never switch modes or persist pixels. */
TEST(OfficeMode, CapturesExistingDisplayWithoutPointer) {
  if (!std::getenv("SL_TEST_OFFICE_CAPTURE")) {
    GTEST_SKIP() << "Requires an interactive Windows desktop";
  }
  video::config_t config {};
  config.width = 3840;
  config.height = 2160;
  config.framerate = 60;
  config.office_cursor = office::negotiate("1", 13);
  auto display = platf::display(platf::mem_type_e::dxgi, {}, config);
  ASSERT_TRUE(display);
  ASSERT_TRUE(display->cursor_free.load());
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  bool captured = false;
  bool legacy_cursor_enabled = true;
  const auto status = display->capture(
    [&](std::shared_ptr<platf::img_t> &&image, bool updated) {
      if (updated && image) {
        captured = true;
        EXPECT_EQ(image->width, display->width);
        EXPECT_EQ(image->height, display->height);
      }
      return !captured && std::chrono::steady_clock::now() < deadline;
    },
    [&](std::shared_ptr<platf::img_t> &image) {
      image = display->alloc_img();
      return !!image;
    },
    &legacy_cursor_enabled
  );
  EXPECT_EQ(status, platf::capture_e::ok);
  EXPECT_TRUE(captured);
  EXPECT_TRUE(legacy_cursor_enabled);
}

/** @brief Exercise the service capture path on a virtual output with a separate visible pointer. */
TEST(OfficeMode, DesktopDuplicationDetectsSeparatePointerOnLiveOutput) {
  if (!std::getenv("SL_TEST_OFFICE_DXGI")) {
    GTEST_SKIP() << "Requires an interactive display with a hardware pointer";
  }
  const auto original = config::video.capture;
  auto restore = util::fail_guard([&] {
    config::video.capture = original;
  });
  config::video.capture = "ddx";
  video::config_t request {};
  request.width = 3840;
  request.height = 2160;
  request.framerate = 60;
  request.office_cursor = office::negotiate("1", 13);
  auto display = platf::display(platf::mem_type_e::dxgi, {}, request);
  ASSERT_TRUE(display);
  ASSERT_FALSE(display->cursor_free.load());
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  bool captured = false;
  bool separate = false;
  bool legacy_cursor_enabled = true;
  const auto status = display->capture(
    [&](std::shared_ptr<platf::img_t> &&image, bool updated) {
      if (updated && image) {
        captured = true;
        EXPECT_EQ(image->width, display->width);
        EXPECT_EQ(image->height, display->height);
      }
      separate |= display->cursor_free.load();
      return !(captured && separate) && std::chrono::steady_clock::now() < deadline;
    },
    [&](std::shared_ptr<platf::img_t> &image) {
      image = display->alloc_img();
      return !!image;
    },
    &legacy_cursor_enabled
  );
  EXPECT_EQ(status, platf::capture_e::ok);
  EXPECT_TRUE(captured);
  EXPECT_TRUE(separate);
  EXPECT_TRUE(legacy_cursor_enabled);
}

/** @brief Worker commands without inherited IPC resources never start a second server. */
TEST(OfficeMode, RejectsInvalidWorkerArgumentsAndMissingResources) {
  EXPECT_NE(office::run_worker(0, nullptr), 0);
  char bad[] = "44bad";
  char *args[] {bad, bad, bad, bad, bad, bad};
  EXPECT_NE(office::run_worker(6, args), 0);
  office::user_capture bridge;
  EXPECT_FALSE(bridge.start(nullptr, nullptr, 0, 0, DXGI_FORMAT_UNKNOWN));
  EXPECT_EQ(bridge.pid(), 0u);
  EXPECT_TRUE(FAILED(bridge.acquire(std::chrono::milliseconds(0), nullptr)));
  EXPECT_EQ(bridge.release(), S_OK);
}

/** @brief Run the actual host executable as a child and exercise shared texture keys and cleanup. */
TEST(OfficeMode, InteractiveWorkerTransfersDesktopFramesAndExits) {
  if (!std::getenv("SL_TEST_OFFICE_WORKER")) {
    GTEST_SKIP() << "Requires built sunshine.exe and an interactive desktop";
  }
  using namespace std::chrono_literals;
  using Microsoft::WRL::ComPtr;
  ASSERT_TRUE(office::default_desktop());
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ASSERT_EQ(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), S_OK);
  ComPtr<IDXGIDevice> dxgi;
  ComPtr<IDXGIAdapter> adapter;
  ComPtr<IDXGIOutput> output;
  ASSERT_EQ(device.As(&dxgi), S_OK);
  ASSERT_EQ(dxgi->GetAdapter(&adapter), S_OK);
  ASSERT_EQ(adapter->EnumOutputs(0, &output), S_OK);
  DXGI_OUTPUT_DESC monitor {};
  ASSERT_EQ(output->GetDesc(&monitor), S_OK);
  const auto &rect = monitor.DesktopCoordinates;
  const auto width = static_cast<unsigned>(rect.right - rect.left);
  const auto height = static_cast<unsigned>(rect.bottom - rect.top);
  for (const bool simulate_exit : {false, true}) {
    HANDLE process = nullptr;
    auto close = util::fail_guard([&] {
      if (process) {
        CloseHandle(process);
      }
    });
    {
      office::user_capture bridge;
      const auto format = simulate_exit ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;
      ASSERT_TRUE(bridge.start(device.Get(), monitor.Monitor, width, height, format));
      ASSERT_NE(bridge.pid(), 0u);
      ASSERT_NE(bridge.pid(), GetCurrentProcessId());
      process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, bridge.pid());
      ASSERT_TRUE(process);
      office::frame_filter pixels;
      ComPtr<ID3D11Texture2D> texture;
      ASSERT_EQ(bridge.acquire(0ms, &texture), S_OK);
      D3D11_TEXTURE2D_DESC desc {};
      texture->GetDesc(&desc);
      EXPECT_EQ(desc.Width, width);
      EXPECT_EQ(desc.Height, height);
      EXPECT_EQ(desc.Format, format);
      EXPECT_NE(desc.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, 0u);
      EXPECT_FALSE(pixels.duplicate(context.Get(), texture.Get()));
      EXPECT_TRUE(pixels.duplicate(context.Get(), texture.Get()));
      ASSERT_EQ(bridge.release(), S_OK);
      ASSERT_EQ(bridge.release(), S_OK);
      texture.Reset();
      if (simulate_exit) {
        ASSERT_TRUE(TerminateProcess(process, 21));
        ASSERT_EQ(WaitForSingleObject(process, 2000), WAIT_OBJECT_0);
        EXPECT_TRUE(FAILED(bridge.acquire(100ms, &texture)));
      } else {
        const auto result = bridge.acquire(500ms, &texture);
        ASSERT_TRUE(result == S_OK || result == S_FALSE);
        EXPECT_EQ(bridge.release(), S_OK);
      }
    }
    EXPECT_EQ(WaitForSingleObject(process, 1000), WAIT_OBJECT_0);
    DWORD code {};
    ASSERT_TRUE(GetExitCodeProcess(process, &code));
    EXPECT_EQ(code, simulate_exit ? 21u : 0u);
  }
}

TEST(OfficeMode, HardwareComparisonDetectsSinglePixelChangesAndSkipsStatic4K) {
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
  ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)));
  for (const auto width : {3840u, 37u}) {
    office::frame_filter filter;
    filter.track = true;
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = width;
    desc.Height = width == 3840 ? 2160 : 19;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)));
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
    ASSERT_TRUE(SUCCEEDED(device->CreateRenderTargetView(texture.Get(), nullptr, &view)));
    constexpr float black[4] {};
    context->ClearRenderTargetView(view.Get(), black);
    EXPECT_FALSE(filter.duplicate(context.Get(), texture.Get()));
    EXPECT_EQ(filter.changed_tiles(), 0u);
    EXPECT_TRUE(filter.duplicate(context.Get(), texture.Get()));
    if (width == 3840) {
      for (int i = 0; i < 60; ++i) {
        ASSERT_TRUE(filter.duplicate(context.Get(), texture.Get()));
      }
    }
    const D3D11_BOX corner {width - 1, desc.Height - 1, 0, width, desc.Height, 1};
    for (const UINT pixel : {1u, 0x100u, 0x10000u, 0u}) {
      context->UpdateSubresource(texture.Get(), 0, &corner, &pixel, 4, 0);
      EXPECT_FALSE(filter.duplicate(context.Get(), texture.Get()));
      EXPECT_EQ(filter.changed_tiles(), 1u);
      EXPECT_TRUE(filter.duplicate(context.Get(), texture.Get()));
      EXPECT_EQ(filter.changed_tiles(), 0u);
    }
    constexpr float white[] {1, 1, 1, 1};
    context->ClearRenderTargetView(view.Get(), white);
    EXPECT_FALSE(filter.duplicate(context.Get(), texture.Get()));
    EXPECT_EQ(filter.changed_tiles(), ((width + 15) / 16) * ((desc.Height + 15) / 16));
    ASSERT_EQ(filter.revisions.size(), filter.changed_tiles());
    EXPECT_EQ(filter.revisions.front(), 1u);
    EXPECT_EQ(filter.revisions.back(), 5u);
  }
}
#endif
