/**
 * @file src/platform/windows/office_frames.cpp
 * @brief Count changed desktop tiles on the GPU without hashing or sampling text.
 */
#include "office_frames.h"

#include "src/logging.h"

#include <d3dcompiler.h>
#include <utility>

namespace office {
  namespace {
    // Loads outside the edge of a texture yield zero for both inputs. Reduce changes
    // per tile so a full-screen scroll doesn't contend on a single global atomic.
    constexpr char kernel[] = R"(
      Texture2D<float4> before : register(t0);
      Texture2D<float4> after : register(t1);
      RWBuffer<uint> changed : register(u0);
      groupshared uint tile;
      [numthreads(16, 16, 1)]
      void main(uint3 pos : SV_DispatchThreadID, uint index : SV_GroupIndex) {
        if (index == 0) tile = 0;
        GroupMemoryBarrierWithGroupSync();
        if (any(before.Load(int3(pos.xy, 0)).rgb != after.Load(int3(pos.xy, 0)).rgb)) {
          InterlockedOr(tile, 1);
        }
        GroupMemoryBarrierWithGroupSync();
        if (index == 0 && tile != 0) {
          InterlockedAdd(changed[0], 1);
          #ifdef TRACK
          uint w, h;
          after.GetDimensions(w, h);
          uint id = (pos.y / 16) * ((w + 15) / 16) + pos.x / 16;
          InterlockedOr(changed[1 + id / 32], 1u << (id % 32));
          #endif
        }
      }
    )";
  }  // namespace

  bool frame_filter::initialize(ID3D11Device *device, D3D11_TEXTURE2D_DESC desc) {
    Microsoft::WRL::ComPtr<ID3DBlob> code;
    Microsoft::WRL::ComPtr<ID3DBlob> error;
    const D3D_SHADER_MACRO macros[] {{"TRACK", "1"}, {}};
    if (FAILED(D3DCompile(kernel, sizeof(kernel) - 1, nullptr, track ? macros : nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error))) {
      if (error) {
        BOOST_LOG(warning) << static_cast<const char *>(error->GetBufferPointer());
      }
      return false;
    }
    if (FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))) {
      return false;
    }
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;
    for (auto *slot : {&previous, &current}) {
      if (FAILED(device->CreateTexture2D(&desc, nullptr, &slot->texture)) || FAILED(device->CreateShaderResourceView(slot->texture.Get(), nullptr, &slot->view))) {
        return false;
      }
    }
    D3D11_BUFFER_DESC buffer {};
    if (track) {
      revisions.resize(((desc.Width + 15) / 16) * ((desc.Height + 15) / 16));
    }
    buffer.ByteWidth = static_cast<UINT>(sizeof(UINT) * (1 + (revisions.size() + 31) / 32));
    buffer.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    D3D11_UNORDERED_ACCESS_VIEW_DESC view {};
    view.Format = DXGI_FORMAT_R32_UINT;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = buffer.ByteWidth / sizeof(UINT);
    if (FAILED(device->CreateBuffer(&buffer, nullptr, &flag)) || FAILED(device->CreateUnorderedAccessView(flag.Get(), &view, &output))) {
      return false;
    }
    buffer.BindFlags = 0;
    buffer.Usage = D3D11_USAGE_STAGING;
    buffer.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &result));
  }

  bool frame_filter::duplicate(ID3D11DeviceContext *context, ID3D11Texture2D *frame) {
    tiles = 0;
    if (disabled) {
      return false;
    }
    D3D11_TEXTURE2D_DESC desc;
    frame->GetDesc(&desc);
    if (!shader) {
      Microsoft::WRL::ComPtr<ID3D11Device> device;
      context->GetDevice(&device);
      if (!initialize(device.Get(), desc)) {
        BOOST_LOG(warning) << "Office frame comparison unavailable, forwarding every capture";
        revisions.clear();
        disabled = true;
        return false;
      }
      context->CopyResource(previous.texture.Get(), frame);
      return false;
    }
    context->CopyResource(current.texture.Get(), frame);
    constexpr UINT zero[4] {};
    context->ClearUnorderedAccessViewUint(output.Get(), zero);
    ID3D11ShaderResourceView *views[] {previous.view.Get(), current.view.Get()};
    context->CSSetShader(shader.Get(), nullptr, 0);
    context->CSSetShaderResources(0, 2, views);
    context->CSSetUnorderedAccessViews(0, 1, output.GetAddressOf(), nullptr);
    context->Dispatch((desc.Width + 15) / 16, (desc.Height + 15) / 16, 1);
    ID3D11ShaderResourceView *empty[2] {};
    ID3D11UnorderedAccessView *unbound = nullptr;
    context->CSSetShaderResources(0, 2, empty);
    context->CSSetUnorderedAccessViews(0, 1, &unbound, nullptr);
    context->CSSetShader(nullptr, nullptr, 0);
    context->CopyResource(result.Get(), flag.Get());
    D3D11_MAPPED_SUBRESOURCE mapped {};
    if (FAILED(context->Map(result.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
      BOOST_LOG(warning) << "Office frame comparison readback failed, forwarding every capture";
      revisions.clear();
      disabled = true;
      return false;
    }
    tiles = *static_cast<const UINT *>(mapped.pData);
    if (tiles) {
      auto bits = static_cast<const UINT *>(mapped.pData) + 1;
      for (size_t i = 0; i < revisions.size(); ++i) {
        revisions[i] += (bits[i / 32] >> (i % 32)) & 1u;
      }
    }
    context->Unmap(result.Get(), 0);
    std::swap(previous, current);
    return tiles == 0;
  }
}  // namespace office
