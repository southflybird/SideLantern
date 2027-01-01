/**
 * @file src/platform/windows/office_chroma.cpp
 * @brief Deferred desktop chroma extraction.
 */
#include "office_chroma.h"

#include "src/stream_congestion.h"

#include <d3dcompiler.h>
#include <numeric>

namespace office::chroma {
  namespace {
    using namespace std::chrono_literals;
    constexpr unsigned capacity = 2048;  ///< Limit a busy desktop to two MiB of staging per pass.
    constexpr unsigned strong_edge = 0x80000000u;  ///< GPU ranking hint, stripped before transmission.
    // Test both sides of each 16x16 boundary. Use the same FP16 transfer as
    // convert_linear_base.hlsl and carry actual Cb/Cr, never replacement RGB.
    constexpr char kernel[] = R"(
      Texture2D<float4> image : register(t0);
      Buffer<uint> requested : register(t1);
      RWBuffer<uint> outputUV : register(u0);
      groupshared uint edge;
      groupshared uint slot;
      float2 chroma(uint2 p) {
        float3 x = saturate(image.Load(int3(p, 0)).rgb);
        #ifdef LINEAR_RGB
        x = x < 0.0031308 ? 12.92 * x : 1.13005 * sqrt(max(0,x - 0.00228)) - 0.13448 * x + 0.005719;
        #endif
        float y = dot(x, float3(0.2126,0.7152,0.0722));
        return (x.br - y) / float2(1.8556, 1.5748);
      }
      [numthreads(16,16,1)]
      void main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint i : SV_GroupIndex) {
        uint entry = requested[group.y * 2048 + group.x];
        if (!entry) return;
        uint id = entry - 1;
        uint w,h;
        image.GetDimensions(w,h);
        uint cols = (w+15)/16;
        uint2 pos = uint2(id % cols, id / cols) * 16 + local.xy;
        if (!i) { edge = 0; slot = 0; }
        GroupMemoryBarrierWithGroupSync();
        uint2 last = uint2(w-1,h-1);
        uint2 p = min(pos.xy,last);
        float2 uv = chroma(p);
        float2 diff = max(abs(uv - chroma(min(p + uint2(1,0), last))),
                          abs(uv - chroma(min(p + uint2(0,1), last))));
        if ((p.x & 15) == 0 && p.x) diff = max(diff,abs(uv-chroma(p-uint2(1,0))));
        if ((p.y & 15) == 0 && p.y) diff = max(diff,abs(uv-chroma(p-uint2(0,1))));
        if ((local.x == 0 || local.x == 15) && (local.y == 0 || local.y == 15)) {
          int2 offset = int2(local.x ? 1 : -1, local.y ? 1 : -1);
          uint2 across = clamp(int2(p) + offset, int2(0,0), int2(last));
          diff = max(diff, abs(uv - chroma(across)));
        }
        if (any(diff > 0.035)) InterlockedOr(edge, any(diff > 0.18) ? 0x80000001u : 1u);
        GroupMemoryBarrierWithGroupSync();
        if (!i && edge) {
          uint n, size;
          outputUV.GetDimensions(size);
          InterlockedAdd(outputUV[0],1,n);
          if (n < (size-1)/257) {
            slot = 1+n*257;
            outputUV[slot] = id | (edge & 0x80000000u);
          }
        }
        GroupMemoryBarrierWithGroupSync();
        if (slot) {
          uint2 code = uint2(clamp(round(uv*1023+512),0,1023));
          outputUV[slot+1+i] = 0x80000000u | code.x | (code.y << 10);
        }
      }
    )";
  }  // namespace

  bool sender::start(ID3D11Device *device, unsigned width, unsigned height, bool linear, request_t request, std::shared_ptr<stream::congestion_controller_t> link) {
    if (!device || !width || !height || width > 8192 || height > 8192 || !request || !link) {
      return false;
    }
    session = std::move(request);
    congestion = std::move(link);
    columns = (width + 15) / 16;
    rows = (height + 15) / 16;
    pending.resize(columns * rows);
    sent.resize(pending.size());
    stable.resize(pending.size());
    selected.resize(((pending.size() + capacity - 1) / capacity) * capacity);
    ranked.reserve(capacity);
    order.resize(pending.size());
    distance.resize(pending.size());
    std::iota(order.begin(), order.end(), 0u);
    for (auto id : order) {
      const auto x = static_cast<int>(2 * (id % columns) + 1) - static_cast<int>(columns);
      const auto y = static_cast<int>(2 * (id / columns) + 1) - static_cast<int>(rows);
      distance[id] = x * x + y * y;
    }
    std::sort(order.begin(), order.end(), [&](unsigned a, unsigned b) {
      return distance[a] < distance[b];
    });
    const D3D_SHADER_MACRO macros[] {{"LINEAR_RGB", "1"}, {}};
    ptr<ID3DBlob> code;
    ptr<ID3DBlob> error;
    if (FAILED(D3DCompile(kernel, sizeof(kernel) - 1, nullptr, linear ? macros : nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error)) || FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))) {
      return false;
    }
    D3D11_BUFFER_DESC b {};
    b.ByteWidth = static_cast<UINT>(selected.size() * sizeof(unsigned));
    b.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SHADER_RESOURCE_VIEW_DESC srv {};
    srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srv.Format = DXGI_FORMAT_R32_UINT;
    srv.Buffer.NumElements = static_cast<UINT>(selected.size());
    if (FAILED(device->CreateBuffer(&b, nullptr, &mask)) || FAILED(device->CreateShaderResourceView(mask.Get(), &srv, &requests))) {
      return false;
    }
    if (selected.size() > capacity) {
      srv.Buffer.FirstElement = capacity;
      srv.Buffer.NumElements -= capacity;
      if (FAILED(device->CreateShaderResourceView(mask.Get(), &srv, &remainder))) {
        return false;
      }
    }
    b.ByteWidth = sizeof(unsigned) + sizeof(tile) * capacity;
    b.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    D3D11_UNORDERED_ACCESS_VIEW_DESC view {};
    view.Format = DXGI_FORMAT_R32_UINT;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = b.ByteWidth / sizeof(unsigned);
    if (FAILED(device->CreateBuffer(&b, nullptr, &output)) || FAILED(device->CreateUnorderedAccessView(output.Get(), &view, &results))) {
      return false;
    }
    b.BindFlags = 0;
    b.Usage = D3D11_USAGE_STAGING;
    b.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(device->CreateBuffer(&b, nullptr, &staging));
  }

  void sender::restart(clock::time_point now) {
    delta.clear |= active;
    delta.dirty.clear();
    active = false;
    ready.clear();
    std::replace(sent.begin(), sent.end(), applied, restore);
    std::fill(pending.begin(), pending.end(), check);
    scan = true;
    quiet = now + 220ms;
  }

  void sender::mark_neighbors(unsigned id) {
    const unsigned x = id % columns;
    const unsigned y = id / columns;
    const auto left = x ? x - 1 : 0;
    const auto right = (std::min) (columns - 1, x + 1);
    for (unsigned row = y ? y - 1 : 0; row <= (std::min) (rows - 1, y + 1); ++row) {
      for (unsigned col = left; col <= right; ++col) {
        const auto neighbor = row * columns + col;
        if (sent[neighbor] != applied && pending[neighbor] == idle) {
          pending[neighbor] = check;
          stable[neighbor] = stable[id];
        }
      }
    }
  }

  void sender::observe(const std::vector<unsigned> &versions, clock::time_point now) {
    if (versions.size() != pending.size() || seen.size() != versions.size()) {
      restart(now);
      std::fill(sent.begin(), sent.end(), absent);
      seen = versions;
      return;
    }
    unsigned count = 0;
    for (unsigned i = 0; i < versions.size(); ++i) {
      if (seen[i] == versions[i]) {
        continue;
      }
      ++count;
      if (sent[i] == applied) {
        // The wire limit applies to stale patches, not all changed desktop pixels.
        if (delta.dirty.size() == max_dirty) {
          restart(now);
        } else {
          delta.dirty.push_back(i);
        }
      }
      sent[i] = absent;
      pending[i] = changed;
      stable[i] = now + 220ms;
      scan = true;
    }
    if (count > max_dirty) {
      quiet = now + 220ms;
    }
    seen = versions;
  }

  void sender::dispatch(ID3D11DeviceContext *ctx, ID3D11ShaderResourceView *source, IDXGIKeyedMutex *mutex, clock::time_point now) {
    probe = now + 250ms;
    unsigned count = 0;
    bool deferred = false;
    for (unsigned id = 0; id < pending.size(); ++id) {
      if (pending[id] == changed) {
        mark_neighbors(id);
        pending[id] = check;
      }
    }
    unsigned restored = 0;
    for (auto id : order) {
      if (pending[id] != check) {
        continue;
      }
      if (now >= stable[id]) {
        selected[count++] = id + 1;
        if (sent[id] == restore) {
          std::swap(selected[restored++], selected[count - 1]);
        }
      } else {
        deferred = true;
      }
    }
    if (!count || !source || (mutex && mutex->AcquireSync(0, 0) != S_OK)) {
      return;
    }
    const unsigned padded = ((count + capacity - 1) / capacity) * capacity;
    std::fill(selected.begin() + count, selected.begin() + padded, 0u);
    const D3D11_BOX request_range {0, 0, 0, static_cast<UINT>(padded * sizeof(unsigned)), 1, 1};
    ctx->UpdateSubresource(mask.Get(), 0, &request_range, selected.data(), 0, 0);
    constexpr UINT zero[4] {};
    ctx->ClearUnorderedAccessViewUint(results.Get(), zero);
    ID3D11ShaderResourceView *inputs[] {source, requests.Get()};
    ctx->CSSetShader(shader.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 2, inputs);
    ctx->CSSetUnorderedAccessViews(0, 1, results.GetAddressOf(), nullptr);
    // Reserve the first pass for previously corrected and central details.
    ctx->Dispatch((std::min) (count, capacity), 1, 1);
    if (count > capacity) {
      ctx->CSSetShaderResources(1, 1, remainder.GetAddressOf());
      ctx->Dispatch(capacity, padded / capacity - 1, 1);
    }
    ID3D11ShaderResourceView *empty[2] {};
    ID3D11UnorderedAccessView *none = nullptr;
    ctx->CSSetShaderResources(0, 2, empty);
    ctx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
    ctx->CSSetShader(nullptr, nullptr, 0);
    if (mutex) {
      mutex->ReleaseSync(0);
    }
    const auto size = static_cast<UINT>(sizeof(unsigned) + sizeof(tile) * (std::min) (count, capacity));
    const D3D11_BOX range {0, 0, 0, size, 1, 1};
    ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, output.Get(), 0, &range);
    ctx->Flush();
    submitted = seen;
    for (unsigned i = 0; i < count; ++i) {
      pending[selected[i] - 1] = idle;
    }
    busy = true;
    scan = deferred;
  }

  void sender::collect(ID3D11DeviceContext *ctx) {
    D3D11_MAPPED_SUBRESOURCE mapped {};
    auto status = ctx->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (status == DXGI_ERROR_WAS_STILL_DRAWING) {
      return;
    }
    busy = false;
    if (FAILED(status)) {
      return;
    }
    const auto data = static_cast<const unsigned *>(mapped.pData);
    const auto count = (std::min) (data[0], capacity);
    ranked.clear();
    for (unsigned i = 0; i < count; ++i) {
      const auto offset = 1 + 257 * i;
      const auto tag = data[offset];
      const auto id = tag & ~strong_edge;
      if (id < seen.size() && pending[id] == idle && submitted[id] == seen[id]) {
        // Keep nearby tile IDs together within each contrast/distance band for compression.
        const auto band = (~tag & strong_edge) | (sent[id] == restore ? 0u : 0x40000000u) | (distance[id] / 256);
        ranked.emplace_back((static_cast<std::uint64_t>(band) << 32) | id, offset);
      }
    }
    std::sort(ranked.rbegin(), ranked.rend());
    for (const auto &entry : ranked) {
      tile item;
      std::memcpy(&item, data + entry.second, sizeof(item));
      item.id &= ~strong_edge;
      if (ready.size() == capacity) {
        const auto &evicted = ready.back();
        if (evicted.version == seen[evicted.pixels.id]) {
          pending[evicted.pixels.id] = idle;
        }
        ready.pop_back();
      }
      pending[item.id] = queued;
      ready.push_front({item, submitted[item.id]});
    }
    ctx->Unmap(staging.Get(), 0);
  }

  void sender::deliver(bytes &frame, clock::time_point now) {
    while (!ready.empty() && delta.patches.size() < max_tiles) {
      auto &item = ready.front();
      if (item.version == seen[item.pixels.id]) {
        pending[item.pixels.id] = idle;
        delta.patches.push_back(item.pixels);
      }
      ready.pop_front();
    }
    while (!delta.patches.empty()) {
      auto payload = encode(delta);
      if (!payload.empty()) {
        for (auto &item : delta.patches) {
          sent[item.id] = applied;
        }
        active = true;
        frame.insert(frame.end(), payload.begin(), payload.end());
        next = now + 500ms;
        delta = {};
        return;
      }
      const auto keep = delta.patches.size() / 2;
      while (delta.patches.size() > keep) {
        if (keep) {
          const auto &item = delta.patches.back();
          pending[item.id] = queued;
          ready.push_front({item, seen[item.id]});
        }
        delta.patches.pop_back();
      }
    }
  }

  void sender::refine(ID3D11DeviceContext *ctx, ID3D11ShaderResourceView *source, IDXGIKeyedMutex *mutex, bytes &frame, bool reset, clock::time_point now) {
    if (reset) {
      restart(now);
    }
    if (!delta.clear && delta.dirty.empty() && !busy && !scan && ready.empty()) {
      return;
    }
    // At 20 Mbps the 4K encoder may keep sending ~42 kB even for an idle repeat.
    constexpr size_t large_frame = 64 * 1024;
    if (seen.size() == pending.size() && now >= quiet && now >= next && ticks(now) >= session->input_until.load() && frame.size() < large_frame && congestion->office_link_ready(now, 2s)) {
      if (busy) {
        collect(ctx);
      }
      if (!ready.empty()) {
        deliver(frame, now);
      }
      if (!busy && scan && now >= probe) {
        dispatch(ctx, source, mutex, now);
      }
    }
    // Invalidations are mandatory even when input or loss suspends optional work.
    if (delta.clear || !delta.dirty.empty()) {
      auto payload = encode(delta);
      frame.insert(frame.end(), payload.begin(), payload.end());
      delta = {};
    }
  }
}  // namespace office::chroma
