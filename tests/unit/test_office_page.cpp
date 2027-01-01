/**
 * @file tests/unit/test_office_page.cpp
 * @brief Measure Main10 page transitions with an optional synthetic desktop fixture.
 */
// test includes
#include "../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <chrono>
  #include <cstdlib>
  #include <filesystem>
  #include <fstream>
  #include <vector>

  // lib includes
  #include <d3d11.h>
  #include <wrl/client.h>

  // local includes
  #include "src/nvenc/nvenc_config.h"
  #include "src/nvenc/nvenc_dynamic_factory.h"
  #include "src/office_page.h"
  #include "src/video.h"

namespace {
  using Microsoft::WRL::ComPtr;

  TEST(OfficePage, RestoresIdleRateAndNeverRepeatsDuringMotion) {
    using namespace std::chrono_literals;
    const auto t = office::page_refresh::clock::now();
    office::page_refresh page;
    EXPECT_EQ(page.wait(500ms, 60, t), 500ms);
    page.observe(1619, 3840, 2160, true, t);
    EXPECT_FALSE(page.take_boost());
    page.observe(1620, 3840, 2160, true, t);
    EXPECT_TRUE(page.take_boost());
    EXPECT_FALSE(page.take_boost());
    EXPECT_EQ(page.wait(500ms, 60, t), 55ms);
    EXPECT_EQ(page.wait(20ms, 60, t), 20ms);
    EXPECT_EQ(page.wait(500ms, 10, t), 100ms);
    page.repeat();
    EXPECT_EQ(page.wait(500ms, 60, t + 55ms), 35ms);
    page.repeat();
    EXPECT_FALSE(page.pending());
    EXPECT_EQ(page.wait(500ms, 60, t + 90ms), 500ms);
    for (int i = 1; i < 50; ++i) {
      page.observe(5000, 3840, 2160, true, t + 50ms * i);
      EXPECT_FALSE(page.take_boost());
    }
    page.observe(5000, 3840, 2160, false, t + 3s);
    EXPECT_FALSE(page.take_boost());
    page.observe(5000, 3840, 2160, true, t + 3100ms);
    EXPECT_FALSE(page.take_boost());
    page.observe(5000, 3840, 2160, true, t + 4s);
    EXPECT_TRUE(page.take_boost());
    EXPECT_EQ(page.wait(500ms, 60, t + 4350ms), 500ms);
    page.cancel();
    EXPECT_FALSE(page.pending());
    page.observe(5000, 3840, 2160, true, t + 5s);
    EXPECT_FALSE(page.take_boost());
  }

  TEST(OfficePage, BoundsSinglePictureBudgetAndRespectsHostCeiling) {
    const auto rc = nvenc::compute_nvenc_page_rc(20000, 0, 60, 30, true);
    EXPECT_TRUE(rc.active);
    EXPECT_FALSE(rc.apply_min_qp);
    EXPECT_EQ(rc.average_bitrate_bps, 80000000u);
    EXPECT_LE(rc.vbv_buffer_size_bits, 220u * 1024 * 8);
    EXPECT_EQ(nvenc::compute_nvenc_page_rc(20000, 30000, 60, 30, true).average_bitrate_bps, 30000000u);
    EXPECT_LE(nvenc::compute_nvenc_page_rc(20000, 0, 30, 30, true).vbv_buffer_size_bits, 220u * 1024 * 8);
    EXPECT_FALSE(nvenc::compute_nvenc_page_rc(20000, 20000, 60, 30, true).active);
    EXPECT_FALSE(nvenc::compute_nvenc_page_rc(20000, 0, 60, 30, false).active);
    EXPECT_FALSE(nvenc::compute_nvenc_page_rc(20000, 0, 0, 30, true).active);
    EXPECT_FALSE(nvenc::compute_nvenc_page_rc(80000, 0, 60, 30, true).active);
  }

  /** @brief Compare identical cuts without connecting to or capturing a user's desktop. */
  TEST(OfficePage, EncodesSyntheticPageOnHardware) {
    const auto path = std::getenv("SL_TEST_OFFICE_PAGE");
    if (!path) {
      GTEST_SKIP() << "Set SL_TEST_OFFICE_PAGE to a fresh folder with a synthetic 4K P010 page";
    }
    const std::filesystem::path dir(path);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ASSERT_EQ(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), S_OK);
    auto factory = nvenc::nvenc_dynamic_factory::get();
    ASSERT_TRUE(factory);
    video::config_t client {};
    client.width = 3840;
    client.height = 2160;
    client.framerate = 60;
    client.bitrate = 20000;
    client.slicesPerFrame = 1;
    client.videoFormat = 1;
    client.encoderCscMode = 3;
    client.dynamicRange = 1;
    client.office_cursor = office::negotiate("1", 13, "1", "1", "1");
    auto color = video::colorspace_from_client_config(client, false);
    std::vector<std::uint16_t> page(3840 * 2160 * 3 / 2);
    std::ifstream input(dir / "page.p010", std::ios::binary);
    ASSERT_TRUE(input.read(reinterpret_cast<char *>(page.data()), page.size() * sizeof(page[0])));
    std::vector<std::uint16_t> blank(page.size(), 512u << 6);
    std::fill_n(blank.begin(), 3840 * 2160, 980u << 6);
    for (bool enabled : {false, true}) {
      const std::string name = enabled ? "boost" : "steady";
      const auto output = dir / (name + ".hevc");
      ASSERT_FALSE(std::filesystem::exists(output));
      std::ofstream file(output, std::ios::binary);
      auto encoder = factory->create_nvenc_d3d11_native(device.Get());
      ASSERT_TRUE(encoder);
      nvenc::nvenc_config config {};
      config.vbv_percentage_increase_explicit = true;
      config.vbv_percentage_increase = 30;
      ASSERT_TRUE(encoder->create_encoder(config, client, color, platf::pix_fmt_e::p010));
      auto texture = encoder->get_input_texture();
      ASSERT_NE(texture, nullptr);
      for (int i = 1; i <= 16; ++i) {
        if (i == 1 || i == 9) {
          context->UpdateSubresource(texture, 0, nullptr, i == 1 ? blank.data() : page.data(), 3840 * 2, 0);
        }
        auto frame = encoder->encode_frame(i, i == 1, false, enabled && i == 9);
        ASSERT_FALSE(frame.data.empty());
        EXPECT_EQ(frame.idr, i == 1);
        ASSERT_TRUE(file.write(reinterpret_cast<const char *>(frame.data.data()), frame.data.size()));
        if (i >= 9) {
          RecordProperty("cut_" + name + "_" + std::to_string(i), std::to_string(frame.data.size()));
        }
      }
    }
  }
}  // namespace
#endif
