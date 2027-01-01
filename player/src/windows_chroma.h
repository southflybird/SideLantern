/**
 * @file player/src/windows_chroma.h
 * @brief Keep chroma corrections synchronized with one decoded Main10 picture.
 */
#pragma once

#include "../../src/office_chroma_wire.h"

#include <d3d11.h>
#include <memory>
#include <wrl/client.h>

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace sidelantern::player {
  /** @brief Picture identity and any updates carried in its suffix SEI. */
  struct ChromaPicture {
    unsigned number;  ///< Host frame index, independent of the decoder output counter.
    office::chroma::update delta;  ///< Mandatory invalidations followed by optional replacements.
  };

  /** @brief Remove our suffix before D3D11VA and bind it to FFmpeg's output frame. */
  void attach_chroma(AVPacket *packet, unsigned number, bool idr);

  /** @brief Render-thread tile cache, reset across discontinuities and renderer changes. */
  class ChromaOverlay {
  public:
    /** @brief Apply an update exactly once and return the optional texture for this picture. */
    ID3D11ShaderResourceView *apply(ID3D11DeviceContext *ctx, unsigned width, unsigned height, const ChromaPicture *picture);

  private:
    /** @brief Lazy GPU allocation after the first actual patch. */
    bool allocate(ID3D11DeviceContext *ctx, unsigned width, unsigned height);

    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;  ///< Full-resolution Cb/Cr plus validity bit.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view_;  ///< Read in the existing SDR conversion pass.
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> clear_;  ///< Fast invalidation for scene changes.
    unsigned previous_ = 0;  ///< Most recent host frame actually rendered.
    unsigned width_ = 0, height_ = 0;  ///< Visible geometry, excluding D3D padding.
    bool active_ = false;  ///< Bind only when some corrections can be visible.
  };
}  // namespace sidelantern::player
