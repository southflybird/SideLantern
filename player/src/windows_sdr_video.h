/**
 * @file player/src/windows_sdr_video.h
 * @brief Keep SDR Main10 frames out of SDL's HDR-only D3D11 P010 shader.
 */
#pragma once

#include "windows_chroma.h"

#include <array>
#include <d3d11.h>
#include <SDL3/SDL.h>
#include <wrl/client.h>

namespace sidelantern::player {
  /** @brief Main-thread GPU converter for full-range Rec. 709 P010 desktop frames. */
  class WindowsSdrVideo {
  public:
    /** @brief Compile once before advertising Main10 and check the linear SDR output. */
    bool prepare(SDL_Renderer *renderer);
    /** @brief Convert a decoded texture without mapping GPU memory to the CPU. */
    SDL_Texture *convert(SDL_Renderer *renderer, SDL_Texture *source, const ChromaPicture *picture = nullptr, unsigned width = 0, unsigned height = 0);
    /** @brief Release SDL and D3D11 resources before destroying the renderer. */
    void reset();

  private:
    /** @brief Create the linear RGB target when the decoded surface dimensions change. */
    bool resize(SDL_Renderer *renderer, int width, int height);

    /** @brief Paired views of one cached P010 surface. */
    struct Planes {
      ID3D11Texture2D *source = nullptr;  ///< Identity retained by the two views.
      Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> y;  ///< Luma.
      Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> uv;  ///< Interleaved chroma.
    };

    /** @brief Reuse plane views as the decoder rotates through its surface ring. */
    Planes *views(ID3D11Texture2D *source);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;  ///< Device shared by SDL and FFmpeg.
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader_;  ///< P010 to linear sRGB.
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;  ///< Left-sited 4:2:0 interpolation.
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> target_;  ///< FP16 output.
    std::array<Planes, 3> planes_ {};  ///< Bounded cache matching the shared texture ring.
    size_t next_ = 0;  ///< Next cache replacement.
    SDL_Texture *rgb_ = nullptr;  ///< Owned SDL wrapper of the FP16 output.
    ChromaOverlay overlay_;  ///< Sparse repairs in visible desktop coordinates.
  };
}  // namespace sidelantern::player
