/**
 * @file tests/unit/test_office_chroma.cpp
 * @brief Exercise incremental chroma recovery without streaming or saving desktop pixels.
 */
// test includes
#include "../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <algorithm>
  #include <chrono>
  #include <cstdlib>
  #include <thread>

  // lib includes
  #include <wrl/client.h>

  // local includes
  #include "src/nvenc/nvenc_encoder.h"
  #include "src/platform/windows/office_chroma.h"
  #include "src/stream_congestion.h"
  #include "src/video.h"

namespace platf::dxgi {
  /** @brief Compile the same D3D11 conversion shaders used by the host. */
  int init();
}  // namespace platf::dxgi

namespace {
  using namespace std::chrono_literals;
  using namespace office::chroma;

  TEST(OfficeChroma, RequiresMutualMain10Sdr) {
    video::config_t c {};
    c.width = 3840;
    c.height = 2160;
    c.videoFormat = 1;
    c.encoderCscMode = 3;
    c.dynamicRange = 1;
    for (auto v : {"", "10", "0"}) {
      c.office_cursor = office::negotiate("1", 13, "1", "1", v);
      EXPECT_FALSE(c.static_chroma());
    }
    c.office_cursor = office::negotiate("1", 13, "", "1", "1");
    EXPECT_TRUE(c.static_chroma());
    c.dynamicRange = 0;
    EXPECT_FALSE(c.static_chroma());
    c.dynamicRange = 1;
    c.encoderCscMode = 4;
    EXPECT_FALSE(c.static_chroma());
  }

  TEST(OfficeChroma, StripsOnlyMatchingSuffixAndBoundsDecompression) {
    update source {true, {0, 1, 2, 3, 65536}, {}};
    source.patches.resize(max_tiles);
    source.patches.back().uv[255] = 0x800fffffu;
    auto payload = encode(source);
    ASSERT_FALSE(payload.empty());
    EXPECT_LE(payload.size(), max_bytes);
    bytes frame {0, 0, 1, 2, 1, 0x80};
    auto base = frame.size();
    frame.insert(frame.end(), payload.begin(), payload.end());
    frame.resize(frame.size() + 1408);
    auto length = frame.size();
    auto result = extract(frame.data(), length);
    EXPECT_EQ(length, base);
    EXPECT_TRUE(result.clear);
    EXPECT_EQ(result.dirty, source.dirty);
    ASSERT_EQ(result.patches.size(), max_tiles);
    EXPECT_EQ(result.patches.back().uv[255], 0x800fffffu);
    auto marker = std::search(frame.begin(), frame.end(), uuid.begin(), uuid.end());
    ASSERT_NE(marker, frame.end());
    marker[18] = 255;
    length = frame.size();
    auto malformed = extract(frame.data(), length);
    EXPECT_TRUE(malformed.clear);
    EXPECT_TRUE(malformed.patches.empty());
    marker[0] ^= 1;
    length = frame.size();
    EXPECT_FALSE(extract(frame.data(), length).clear);
    EXPECT_EQ(length, frame.size());
    source.patches.resize(max_tiles + 1);
    EXPECT_TRUE(encode(source).empty());
    source.patches.clear();
    source.dirty.resize(max_dirty + 1);
    EXPECT_TRUE(encode(source).empty());
  }

  TEST(OfficeChroma, OnlyStationaryColorEdgesAreDeliveredAndChangedTilesExpireImmediately) {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ASSERT_EQ(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &ctx), S_OK);
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = 3840;
    desc.Height = 2160;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> source;
    ASSERT_EQ(device->CreateTexture2D(&desc, nullptr, &image), S_OK);
    ASSERT_EQ(device->CreateRenderTargetView(image.Get(), nullptr, &target), S_OK);
    ASSERT_EQ(device->CreateShaderResourceView(image.Get(), nullptr, &source), S_OK);
    constexpr float white[] {1, 1, 1, 1};
    ctx->ClearRenderTargetView(target.Get(), white);
    // White/red interface at x=3072, exactly on a tile boundary at sample row 90.
    std::vector<uint16_t> red(4 * 16 * 16);
    for (size_t i = 0; i < red.size(); i += 4) {
      red[i] = 0x3c00;
    }
    D3D11_BOX box {3072, 80, 0, 3088, 96, 1};
    ctx->UpdateSubresource(image.Get(), 0, &box, red.data(), 128, 0);
    const auto t = sender::clock::now();
    auto request = office::negotiate("1", 13, "", "1", "1");
    auto link = std::make_shared<stream::congestion_controller_t>(20000, 0, t - 4s);
    sender tx;
    ASSERT_TRUE(tx.start(device.Get(), 3840, 2160, true, request, link));
    std::vector<unsigned> revisions(240 * 135);
    tx.observe(revisions, t);
    bytes frame;
    auto poll = [&](auto now) {
      tx.refine(ctx.Get(), source.Get(), nullptr, frame, false, now);
    };
    poll(t + 300ms);
    EXPECT_TRUE(frame.empty());
    link->on_rtt_sample(10, t + 300ms);
    request->input_until = office::ticks(t + 500ms);
    poll(t + 400ms);
    EXPECT_TRUE(frame.empty());
    poll(t + 500ms);
    EXPECT_TRUE(frame.empty());
    for (int i = 0; i < 500 && frame.empty(); ++i) {
      std::this_thread::sleep_for(1ms);
      poll(t + 520ms);
    }
    ASSERT_FALSE(frame.empty());
    auto size = frame.size();
    auto result = extract(frame.data(), size);
    EXPECT_EQ(size, 0u);
    ASSERT_EQ(result.patches.size(), 9u);
    constexpr unsigned left = 5 * 240 + 191;
    const auto white_tile = std::find_if(result.patches.begin(), result.patches.end(), [](auto &item) {
      return item.id == left;
    });
    ASSERT_NE(white_tile, result.patches.end());
    EXPECT_EQ(white_tile->uv[175], 0x80080200u);
    if (const auto path = std::getenv("SL_TEST_CHROMA_SEI")) {
      auto file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
      ASSERT_NE(file, INVALID_HANDLE_VALUE);
      DWORD written {};
      EXPECT_TRUE(WriteFile(file, frame.data(), static_cast<DWORD>(frame.size()), &written, nullptr));
      CloseHandle(file);
      EXPECT_EQ(written, frame.size());
    }
    frame.clear();
    poll(t + 1100ms);
    EXPECT_TRUE(frame.empty());
    link->on_frame_fec_status(t + 1100ms);
    revisions[left] += 2;
    tx.observe(revisions, t + 1110ms);
    poll(t + 1110ms);
    size = frame.size();
    EXPECT_EQ(extract(frame.data(), size).dirty, std::vector<unsigned> {left});
    frame.clear();
    for (auto &value : revisions) {
      ++value;
    }
    tx.observe(revisions, t + 1120ms);
    poll(t + 1120ms);
    size = frame.size();
    const auto expired = extract(frame.data(), size);
    EXPECT_FALSE(expired.clear);
    EXPECT_EQ(expired.dirty.size(), 8u);
  }

  TEST(OfficeChroma, CapsDenseBatchesRejectsStaleReadbackAndPausesForLoss) {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ASSERT_EQ(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &ctx), S_OK);
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = 320;
    desc.Height = 128;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned> pixels(desc.Width * desc.Height);
    for (unsigned i = 0; i < pixels.size(); ++i) {
      pixels[i] = i % 2 ? 0xff0000u : 0x0000ffu;
    }
    D3D11_SUBRESOURCE_DATA data {pixels.data(), desc.Width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> source;
    ASSERT_EQ(device->CreateTexture2D(&desc, &data, &texture), S_OK);
    ASSERT_EQ(device->CreateShaderResourceView(texture.Get(), nullptr, &source), S_OK);
    const auto t = sender::clock::now();
    auto request = office::negotiate("1", 13, "", "1", "1");
    auto link = std::make_shared<stream::congestion_controller_t>(20000, 0, t - 3s);
    sender tx;
    ASSERT_TRUE(tx.start(device.Get(), desc.Width, desc.Height, false, request, link));
    std::vector<unsigned> versions(160);
    tx.observe(versions, t);
    link->on_rtt_sample(10, t);
    auto poll = [&](auto when) {
      // Repeated 4K P-frames can remain near the encoder's 42 kB VBV target.
      bytes frame(42000, 1);
      tx.refine(ctx.Get(), source.Get(), nullptr, frame, false, when);
      EXPECT_LE(frame.size(), 42000u + max_bytes);
      auto length = frame.size();
      auto result = extract(frame.data(), length);
      EXPECT_EQ(length, 42000u);
      return result;
    };
    EXPECT_TRUE(poll(t + 100ms).patches.empty());
    EXPECT_TRUE(poll(t + 300ms).patches.empty());
    ++versions.front();
    tx.observe(versions, t + 301ms);
    update first;
    for (int i = 0; i < 500 && first.patches.empty(); ++i) {
      std::this_thread::sleep_for(1ms);
      first = poll(t + 305ms);
    }
    ASSERT_EQ(first.patches.size(), max_tiles);
    for (const auto &patch : first.patches) {
      EXPECT_NE(patch.id, 0u);
    }
    EXPECT_TRUE(poll(t + 804ms).patches.empty());
    link->on_frame_fec_status(t + 805ms);
    EXPECT_TRUE(poll(t + 806ms).patches.empty());
    link->on_rtt_sample(10, t + 2805ms);
    EXPECT_FALSE(poll(t + 2805ms).patches.empty());
  }

  /** @brief Exercise a partial edit and saturated scroll backlog on a real 4K GPU surface. */
  TEST(OfficeChroma, RestoresBoundaryNeighborsAndPrioritizesDetailsAfterScrolling) {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ASSERT_EQ(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &ctx), S_OK);
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = 3840;
    desc.Height = 2160;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned> pixels(desc.Width * desc.Height, 0xffffffu);
    D3D11_SUBRESOURCE_DATA data {pixels.data(), desc.Width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> source;
    ASSERT_EQ(device->CreateTexture2D(&desc, &data, &texture), S_OK);
    ASSERT_EQ(device->CreateShaderResourceView(texture.Get(), nullptr, &source), S_OK);
    const auto t = sender::clock::now();
    auto request = office::negotiate("1", 13, "", "1", "1");
    auto link = std::make_shared<stream::congestion_controller_t>(20000, 0, t - 3s);
    sender tx;
    ASSERT_TRUE(tx.start(device.Get(), desc.Width, desc.Height, false, request, link));
    constexpr unsigned cols = 240;
    constexpr unsigned center = 52 * cols + 107;
    std::vector<unsigned> versions(cols * 135);
    size_t traffic = 0;
    long long max_us = 0;
    auto poll = [&](int ms) {
      auto now = t + std::chrono::milliseconds(ms);
      link->on_rtt_sample(10, now);
      bytes frame(42000, 1);
      const auto start = sender::clock::now();
      tx.refine(ctx.Get(), source.Get(), nullptr, frame, false, now);
      max_us = (std::max) (max_us, std::chrono::duration_cast<std::chrono::microseconds>(sender::clock::now() - start).count());
      size_t length = frame.size();
      EXPECT_LE(length, 42000u + max_bytes);
      traffic += length - 42000;
      auto result = extract(frame.data(), length);
      EXPECT_EQ(length, 42000u);
      return result;
    };
    auto has = [](const update &batch, unsigned id) {
      return std::any_of(batch.patches.begin(), batch.patches.end(), [id](const auto &patch) {
        return patch.id == id;
      });
    };
    auto drain = [&](int ms) {
      // Only the test waits for the GPU. Use a single logical time per idle frame.
      update batch;
      for (int attempt = 0; attempt < 100 && batch.patches.empty(); ++attempt) {
        std::this_thread::sleep_for(1ms);
        batch = poll(ms);
      }
      return batch;
    };
    tx.observe(versions, t);
    poll(500);
    EXPECT_TRUE(drain(1000).patches.empty());

    D3D11_BOX box {107 * 16, 52 * 16, 0, 108 * 16, 53 * 16, 1};
    std::vector<unsigned> red(256, 0xff0000u);
    ctx->UpdateSubresource(texture.Get(), 0, &box, red.data(), 64, 0);
    ++versions[center];
    tx.observe(versions, t + 1100ms);
    poll(1500);
    const auto edit = drain(2000);
    EXPECT_TRUE(has(edit, center));
    for (auto id : {center - 1, center + 1, center - cols, center + cols, center - cols - 1, center + cols + 1}) {
      EXPECT_TRUE(has(edit, id)) << id;
    }

    // An unrelated large edit must not erase the already corrected red square.
    for (unsigned i = 0; i < 160; ++i) {
      ++versions[i];
    }
    tx.observe(versions, t + 2100ms);
    EXPECT_FALSE(poll(2100).clear);

    // Dense colored lines below the sample exceed the staging capacity.
    constexpr unsigned top = 62;
    box = {0, top * 16, 0, desc.Width, (top + 12) * 16, 1};
    auto draw_lines = [&](unsigned color) {
      for (unsigned y = box.top; y < box.bottom; ++y) {
        for (unsigned x = 16 * 24; x < 16 * 216; x += 4) {
          pixels[y * desc.Width + x] = color;
        }
      }
      ctx->UpdateSubresource(texture.Get(), 0, &box, pixels.data() + box.top * desc.Width, desc.Width * 4, 0);
    };
    draw_lines(0x307878u);
    for (auto &v : versions) {
      ++v;
    }
    tx.observe(versions, t + 2200ms);
    poll(2200);
    EXPECT_TRUE(poll(2700).patches.empty());
    const auto first = drain(3200);
    EXPECT_TRUE(has(first, center));
    EXPECT_TRUE(has(first, center - 1));
    EXPECT_TRUE(poll(3699).patches.empty());
    unsigned sent_count = 0;
    for (int i = 1; i < 5; ++i) {
      sent_count += poll(3200 + 500 * i).patches.size();
    }
    EXPECT_GT(sent_count, max_dirty);
    // Keep the square stationary while a scroll creates stronger competing edges.
    draw_lines(0xff0000u);
    for (unsigned id = top * cols; id < (top + 12) * cols; ++id) {
      ++versions[id];
    }
    tx.observe(versions, t + 5300ms);
    EXPECT_TRUE(poll(5300).clear);
    EXPECT_TRUE(poll(5800).patches.empty());
    const auto restored = drain(6300);
    EXPECT_TRUE(has(restored, center));
    EXPECT_TRUE(has(restored, center - 1));
    RecordProperty("bytes_added", std::to_string(traffic));
    RecordProperty("max_host_us", std::to_string(max_us));
  }

  /** @brief Measure a single stationary desktop in memory without saving or forwarding a single pixel. */
  TEST(OfficeChroma, LiveMain10ConversionAndIdleRefinement) {
    if (!std::getenv("SL_TEST_OFFICE_CHROMA_LIVE")) {
      GTEST_SKIP() << "Requires a 4K desktop with colored text and NVENC";
    }
    ASSERT_EQ(platf::dxgi::init(), 0);
    video::config_t c {};
    c.width = 3840;
    c.height = 2160;
    c.framerate = 60;
    c.bitrate = 20000;
    c.slicesPerFrame = 1;
    c.videoFormat = 1;
    c.dynamicRange = 1;
    c.encoderCscMode = 3;
    c.office_cursor = office::negotiate("1", 13, "1", "1", "1");
    c.congestion = std::make_shared<stream::congestion_controller_t>(20000, 0, sender::clock::now() - 4s);
    auto display = platf::display(platf::mem_type_e::dxgi, {}, c);
    ASSERT_TRUE(display);
    std::shared_ptr<platf::img_t> captured;
    const auto deadline = sender::clock::now() + 3s;
    bool cursor = false;
    auto status = display->capture([&](std::shared_ptr<platf::img_t> &&image, bool updated) {
      if (updated && image) {
        captured = std::move(image);
      }
      return !captured && sender::clock::now() < deadline;
    },
                                   [&](std::shared_ptr<platf::img_t> &image) {
                                     image = display->alloc_img();
                                     return !!image;
                                   },
                                   &cursor);
    ASSERT_EQ(status, platf::capture_e::ok);
    ASSERT_TRUE(captured);
    auto encoder = display->make_nvenc_encode_device(platf::pix_fmt_e::p010);
    ASSERT_TRUE(encoder);
    encoder->colorspace = video::colorspace_from_client_config(c, false);
    ASSERT_TRUE(encoder->init_encoder(c, encoder->colorspace));
    ASSERT_EQ(encoder->convert(*captured), 0);
    unsigned long long bytes_added = 0, tiles = 0;
    long long max_us = 0;
    for (unsigned index = 1; index <= 10; ++index) {
      if (index > 1) {
        std::this_thread::sleep_for(500ms);
      }
      c.congestion->on_rtt_sample(10);
      auto frame = encoder->nvenc->encode_frame(index, index == 1);
      ASSERT_FALSE(frame.data.empty());
      const auto base = frame.data.size();
      RecordProperty("encoded_" + std::to_string(index), std::to_string(base));
      auto start = sender::clock::now();
      encoder->refine(frame.data, frame.idr);
      max_us = (std::max) (max_us, std::chrono::duration_cast<std::chrono::microseconds>(sender::clock::now() - start).count());
      EXPECT_LE(frame.data.size() - base, max_bytes);
      bytes_added += frame.data.size() - base;
      auto length = frame.data.size();
      tiles += extract(frame.data.data(), length).patches.size();
      EXPECT_EQ(length, base);
    }
    RecordProperty("bytes_added", std::to_string(bytes_added));
    RecordProperty("tiles", std::to_string(tiles));
    RecordProperty("max_host_us", std::to_string(max_us));
    EXPECT_GT(tiles, 0u);
  }
}  // namespace
#endif
