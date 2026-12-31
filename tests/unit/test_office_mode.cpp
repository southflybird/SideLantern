/**
 * @file tests/unit/test_office_mode.cpp
 * @brief Verify office stream negotiation, cursor transitions and real GPU frame equality.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <chrono>
#include <cstdlib>
#include <vector>

// local includes
#include "src/office_mode.h"

#ifdef _WIN32
  // platform includes
  #include <d3d11.h>
  #include <wrl/client.h>

  // local includes
  #include "src/platform/windows/office_cursor.h"
  #include "src/platform/windows/office_frames.h"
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
  EXPECT_FALSE(first->load());
  first->store(true);
  EXPECT_FALSE(second->load());
}

TEST(OfficeMode, LimitsOnlyIdleFpsAndPreservesLegacyDefaults) {
  EXPECT_EQ(office::minimum_fps(0, 60, true, true), 5);
  EXPECT_EQ(office::minimum_fps(30, 60, true, false), 5);
  EXPECT_EQ(office::minimum_fps(0, 120, true, false), 5);
  EXPECT_EQ(office::minimum_fps(2, 60, true, false), 2);
  EXPECT_EQ(office::minimum_fps(0, 3, true, false), 3);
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

#ifdef _WIN32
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
  ASSERT_TRUE(display->cursor_free);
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

TEST(OfficeMode, HardwareComparisonDetectsSinglePixelChangesAndSkipsStatic4K) {
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
  ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)));
  for (const auto width : {3840u, 37u}) {
    office::frame_filter filter;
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
      EXPECT_TRUE(filter.duplicate(context.Get(), texture.Get()));
    }
  }
}
#endif
