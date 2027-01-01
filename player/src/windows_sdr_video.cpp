/**
 * @file player/src/windows_sdr_video.cpp
 * @brief Convert SDR P010 to linear RGB before SDL can interpret the samples as PQ.
 */
#include "windows_sdr_video.h"

#include <d3dcompiler.h>

namespace sidelantern::player {
  using Microsoft::WRL::ComPtr;

  namespace {
    // P010 uses the most significant ten bits. HEVC chroma location 0 is left
    // aligned and vertically centered. Keep the luma sample exactly on its pixel.
    constexpr char convert_sdr[] = R"(
      Texture2D<float> luma : register(t0);
      Texture2D<float2> chroma : register(t1);
      Texture2D<uint> detail : register(t2);
      SamplerState bilinear : register(s0);
      RWTexture2D<float4> outputRGB : register(u0);
      [numthreads(16, 16, 1)]
      void main(uint3 pos : SV_DispatchThreadID) {
        uint w, h;
        luma.GetDimensions(w, h);
        if (pos.x >= w || pos.y >= h) return;
        // UV texel centers are at (2*i, 2*j + 0.5) in luma pixel indices.
        float2 coord = (float2(pos.xy) + float2(1.0, 0.5)) / float2(w, h);
        float y = luma.Load(int3(pos.xy, 0)) * (65535.0 / 65472.0);
        float2 uv = (chroma.SampleLevel(bilinear, coord, 0) * 65535.0 - 32768.0) / 65472.0;
        uint patch = detail.Load(int3(pos.xy,0));
        if (patch & 0x80000000u)
          uv = (float2(patch & 1023u, (patch >> 10) & 1023u) - 512.0) / 1023.0;
        float3 rgb = saturate(y + float3(1.5748 * uv.y, -0.187324 * uv.x - 0.468124 * uv.y, 1.8556 * uv.x));
        float3 linearRGB = (rgb <= 0.04045) ? rgb / 12.92 : pow((rgb + 0.055) / 1.055, 2.4);
        outputRGB[pos.xy] = float4(linearRGB, 1);
      }
    )";
  }  // namespace

  bool WindowsSdrVideo::prepare(SDL_Renderer *renderer) {
    reset();
    const auto props = SDL_GetRendererProperties(renderer);
    device_ = static_cast<ID3D11Device *>(SDL_GetPointerProperty(props, SDL_PROP_RENDERER_D3D11_DEVICE_POINTER, nullptr));
    if (!device_ || SDL_GetNumberProperty(props, SDL_PROP_RENDERER_OUTPUT_COLORSPACE_NUMBER, 0) != SDL_COLORSPACE_SRGB_LINEAR) {
      return false;
    }
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> error;
    if (FAILED(D3DCompile(convert_sdr, sizeof(convert_sdr) - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error))) {
      return SDL_SetError("SDR shader: %s", error ? static_cast<const char *>(error->GetBufferPointer()) : "compile failed");
    }
    D3D11_SAMPLER_DESC sampler {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    return SUCCEEDED(device_->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader_)) &&
           SUCCEEDED(device_->CreateSamplerState(&sampler, &sampler_));
  }

  bool WindowsSdrVideo::resize(SDL_Renderer *renderer, int width, int height) {
    if (rgb_ && rgb_->w == width && rgb_->h == height) {
      return true;
    }
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11UnorderedAccessView> target;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture)) || FAILED(device_->CreateUnorderedAccessView(texture.Get(), nullptr, &target))) {
      return SDL_SetError("Cannot create FP16 SDR output");
    }
    const auto props = SDL_CreateProperties();
    if (!props) {
      return false;
    }
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_RGBA64_FLOAT);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, SDL_COLORSPACE_SRGB_LINEAR);
    SDL_SetFloatProperty(props, SDL_PROP_TEXTURE_CREATE_HDR_HEADROOM_FLOAT, 1.0f);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, width);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, height);
    SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_D3D11_TEXTURE_POINTER, texture.Get());
    auto *wrapped = SDL_CreateTextureWithProperties(renderer, props);
    SDL_DestroyProperties(props);
    if (!wrapped) {
      return false;
    }
    if (rgb_) {
      SDL_DestroyTexture(rgb_);
    }
    rgb_ = wrapped;
    target_ = target;
    planes_ = {};
    return true;
  }

  WindowsSdrVideo::Planes *WindowsSdrVideo::views(ID3D11Texture2D *source) {
    for (auto &entry : planes_) {
      if (entry.source == source) {
        return &entry;
      }
    }
    auto &entry = planes_[next_++ % planes_.size()];
    entry = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC desc {};
    desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    desc.Texture2D.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R16_UNORM;
    if (FAILED(device_->CreateShaderResourceView(source, &desc, &entry.y))) {
      return nullptr;
    }
    desc.Format = DXGI_FORMAT_R16G16_UNORM;
    if (FAILED(device_->CreateShaderResourceView(source, &desc, &entry.uv))) {
      return nullptr;
    }
    entry.source = source;
    return &entry;
  }

  SDL_Texture *WindowsSdrVideo::convert(SDL_Renderer *renderer, SDL_Texture *source, const ChromaPicture *picture, unsigned width, unsigned height) {
    if (!shader_ || !sampler_ || !SDL_FlushRenderer(renderer) || !resize(renderer, source->w, source->h)) {
      return nullptr;
    }
    auto *texture = static_cast<ID3D11Texture2D *>(SDL_GetPointerProperty(SDL_GetTextureProperties(source), SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER, nullptr));
    auto *input = texture ? views(texture) : nullptr;
    if (!input) {
      SDL_SetError("Cannot read P010 planes");
      return nullptr;
    }
    ComPtr<ID3D11DeviceContext> ctx;
    device_->GetImmediateContext(&ctx);
    // SDL caches PS bindings across draws. Restore the previous SRV after writing the target.
    ComPtr<ID3D11ShaderResourceView> previous;
    ctx->PSGetShaderResources(0, 1, &previous);
    ID3D11ShaderResourceView *empty[3] {};
    ID3D11ShaderResourceView *inputs[] {input->y.Get(), input->uv.Get(), overlay_.apply(ctx.Get(), width, height, picture)};
    ID3D11UnorderedAccessView *none = nullptr;
    ID3D11SamplerState *no_sampler = nullptr;
    ctx->PSSetShaderResources(0, 1, empty);
    ctx->CSSetShader(shader_.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 3, inputs);
    ctx->CSSetSamplers(0, 1, sampler_.GetAddressOf());
    ctx->CSSetUnorderedAccessViews(0, 1, target_.GetAddressOf(), nullptr);
    ctx->Dispatch((source->w + 15) / 16, (source->h + 15) / 16, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
    ctx->CSSetShaderResources(0, 3, empty);
    ctx->CSSetSamplers(0, 1, &no_sampler);
    ctx->CSSetShader(nullptr, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, previous.GetAddressOf());
    return rgb_;
  }

  void WindowsSdrVideo::reset() {
    if (rgb_) {
      SDL_DestroyTexture(rgb_);
      rgb_ = nullptr;
    }
    planes_ = {};
    target_.Reset();
    overlay_ = {};
    sampler_.Reset();
    shader_.Reset();
    device_.Reset();
  }
}  // namespace sidelantern::player
