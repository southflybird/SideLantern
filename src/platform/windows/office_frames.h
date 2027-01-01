/**
 * @file src/platform/windows/office_frames.h
 * @brief Pixel comparison for virtual displays which present an unchanged desktop repeatedly.
 */
#pragma once

#include <d3d11.h>
#include <vector>
#include <wrl/client.h>

namespace office {
  /** @brief Single capture-thread GPU resources. Recreated with every DXGI or WGC display. */
  class frame_filter {
  public:
    /** @brief Compare RGB pixels, optionally recording changed coordinates in the same readback. */
    bool duplicate(ID3D11DeviceContext *context, ID3D11Texture2D *frame);

    /** @brief Enable before the first capture for negotiated static chroma. */
    bool track = false;
    /** @brief Exact per-tile revisions survive frame coalescing and dropped captures. */
    std::vector<unsigned> revisions;

    /** @brief Number of changed 16x16 tiles in the last comparison, zero for an unknown result. */
    unsigned changed_tiles() const {
      return tiles;
    }

  private:
    /** @brief Allocate typed texture views, a change flag and a CPU-readable copy of the flag. */
    bool initialize(ID3D11Device *device, D3D11_TEXTURE2D_DESC desc);

    /** @brief Keep a private comparison image independent of the WGC frame pool. */
    struct image {
      Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;  ///< Private GPU copy.
      Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;  ///< Compute shader input.
    };

    image previous;  ///< Last captured desktop.
    image current;  ///< Incoming desktop scratch texture.
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader;  ///< Pixel equality kernel.
    unsigned tiles = 0;  ///< Last GPU reduction, read on the capture thread only.
    Microsoft::WRL::ComPtr<ID3D11Buffer> flag;  ///< GPU count of changed tiles.
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> output;  ///< Writable GPU flag.
    Microsoft::WRL::ComPtr<ID3D11Buffer> result;  ///< Staging buffer for count and optional dirty bitset.
    bool disabled = false;  ///< Never suppress frames after a GPU error.
  };
}  // namespace office
