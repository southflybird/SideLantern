/**
 * @file player/src/windows_chroma.cpp
 * @brief Apply source chroma without copying, stalling or modifying decoder surfaces.
 */
#include "windows_chroma.h"

#include <cstdio>

namespace sidelantern::player {
  void attach_chroma(AVPacket *packet, unsigned number, bool idr) {
    size_t length = packet->size;
    auto delta = office::chroma::extract(packet->data, length);
    if (length != static_cast<size_t>(packet->size)) {
      packet->size = static_cast<int>(length);
      std::memset(packet->data + length, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    }
    delta.clear |= idr;
    auto owner = new std::shared_ptr<ChromaPicture>(std::make_shared<ChromaPicture>(ChromaPicture {number, std::move(delta)}));
    packet->opaque_ref = av_buffer_create(reinterpret_cast<uint8_t *>(owner), sizeof(*owner), [](void *ptr, uint8_t *) {
      delete static_cast<std::shared_ptr<ChromaPicture> *>(ptr);
    },
                                          owner,
                                          AV_BUFFER_FLAG_READONLY);
    if (!packet->opaque_ref) {
      delete owner;
    }
  }

  bool ChromaOverlay::allocate(ID3D11DeviceContext *ctx, unsigned width, unsigned height) {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    ctx->GetDevice(&device);
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R32_UINT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture_)) || FAILED(device->CreateShaderResourceView(texture_.Get(), nullptr, &view_)) || FAILED(device->CreateUnorderedAccessView(texture_.Get(), nullptr, &clear_))) {
      *this = {};
      return false;
    }
    width_ = width;
    height_ = height;
    std::fprintf(stderr, "player] office static chroma active %ux%u\n", width, height);
    return true;
  }

  ID3D11ShaderResourceView *ChromaOverlay::apply(ID3D11DeviceContext *ctx, unsigned width, unsigned height, const ChromaPicture *picture) {
    if (!picture || !width || !height || width > 8192 || height > 8192) {
      *this = {};
      return nullptr;
    }
    if (texture_ && (width != width_ || height != height_)) {
      *this = {};
    }
    if (previous_ && previous_ == picture->number) {
      return active_ ? view_.Get() : nullptr;
    }
    const auto &delta = picture->delta;
    const bool reset = delta.clear || picture->number != previous_ + 1 || !texture_;
    previous_ = picture->number;
    if (!texture_ && (delta.patches.empty() || !allocate(ctx, width, height))) {
      return nullptr;
    }
    constexpr unsigned blank[256] {};
    const unsigned cols = (width + 15) / 16;
    auto upload = [&](unsigned id, const unsigned *uv) {
      if (id >= cols * ((height + 15) / 16)) {
        return;
      }
      const unsigned x = id % cols * 16;
      const unsigned y = id / cols * 16;
      D3D11_BOX box {x, y, 0, (std::min) (x + 16, width), (std::min) (y + 16, height), 1};
      ctx->UpdateSubresource(texture_.Get(), 0, &box, uv, 16 * sizeof(unsigned), 0);
    };
    if (reset) {
      ctx->ClearUnorderedAccessViewUint(clear_.Get(), blank);
      active_ = false;
    } else {
      for (auto id : delta.dirty) {
        upload(id, blank);
      }
    }
    for (const auto &patch : delta.patches) {
      upload(patch.id, patch.uv);
      active_ = true;
    }
    return active_ ? view_.Get() : nullptr;
  }
}  // namespace sidelantern::player
