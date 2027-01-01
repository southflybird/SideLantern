/**
 * @file src/platform/windows/office_chroma.h
 * @brief Per-encoder low-priority refinement of stationary desktop tiles.
 */
#pragma once

#include "src/office_chroma_wire.h"
#include "src/office_pacing.h"

#include <d3d11.h>
#include <deque>
#include <wrl/client.h>

namespace stream {
  class congestion_controller_t;
}

namespace office::chroma {
  /** @brief Nonblocking extraction and bounded delivery on the NVENC worker only. */
  class sender {
  public:
    using clock = cadence::clock;  ///< Same clock as interactive priority.
    /** @brief Create the GPU scratch buffers once for a fixed-size 1:1 desktop. */
    bool start(ID3D11Device *device, unsigned width, unsigned height, bool linear, request_t request, std::shared_ptr<stream::congestion_controller_t> link);
    /** @brief Observe all changes since the previous converted capture, even across coalescing. */
    void observe(const std::vector<unsigned> &versions, clock::time_point now = clock::now());
    /** @brief Poll without waiting. The caller retains the captured image for the duration. */
    void refine(ID3D11DeviceContext *ctx, ID3D11ShaderResourceView *source, IDXGIKeyedMutex *mutex, bytes &frame, bool reset, clock::time_point now = clock::now());

  private:
    /** @brief Clear pending and previously delivered state on a new scene or keyframe. */
    void restart(clock::time_point now);
    /** @brief Schedule only tiles that have not yet been checked at their current revision. */
    void dispatch(ID3D11DeviceContext *ctx, ID3D11ShaderResourceView *source, IDXGIKeyedMutex *mutex, clock::time_point now);
    /** @brief Poll one staging resource without waiting for the GPU. */
    void collect(ID3D11DeviceContext *ctx);
    /** @brief Append one capped batch, splitting incompressible content for later frames. */
    void deliver(bytes &frame, clock::time_point now);

    template<class T>
    using ptr = Microsoft::WRL::ComPtr<T>;  ///< Encoder-device GPU resource.
    ptr<ID3D11ComputeShader> shader;  ///< Select sharp chromatic edges.
    ptr<ID3D11Buffer> mask, output, staging;  ///< Tile requests, packed results and CPU readback.
    ptr<ID3D11ShaderResourceView> requests;  ///< Read-only mask.
    ptr<ID3D11UnorderedAccessView> results;  ///< Packed GPU output.
    unsigned columns = 0, rows = 0;  ///< Visible tile grid.
    request_t session;  ///< Input priority.
    std::shared_ptr<stream::congestion_controller_t> congestion;  ///< Recent loss and RTT.
    std::vector<unsigned> seen, pending, submitted, sent, selected;  ///< Capture revisions and per-tile state.
    std::vector<clock::time_point> stable;  ///< Earliest safe sampling time for each tile.

    /** @brief Check the revision again just before transmission, including after a later dispatch. */
    struct candidate {
      tile pixels;  ///< Original 10-bit chroma.
      unsigned version;  ///< Capture revision when sampled.
    };

    std::deque<candidate> ready;  ///< New edits take priority over older background detail.
    update delta;  ///< Invalidation metadata for the next picture.
    clock::time_point quiet {}, next {}, probe {};  ///< Scene, payload and GPU rate limits.
    bool busy = false, scan = false, active = false;  ///< Staging ownership, work and remote cache.
  };
}  // namespace office::chroma
