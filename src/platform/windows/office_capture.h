/**
 * @file src/platform/windows/office_capture.h
 * @brief Bounded, GPU-only handoff between the interactive user and the service.
 */
#pragma once

#include <chrono>
#include <d3d11_1.h>
#include <memory>

namespace office {
  /** @brief Check the active desktop before starting an interactive capture. */
  bool default_desktop();

  /** @brief One private job, worker and keyed GPU texture per office capture pool. */
  class user_capture {
  public:
    /** @brief Start with no process or shared resources. */
    user_capture();
    /** @brief Signal stop, then close the kill-on-close job after a bounded wait. */
    ~user_capture();

    /** @brief Wait for a real cursor-free frame before reporting success. */
    bool start(ID3D11Device *device, HMONITOR monitor, unsigned width, unsigned height, DXGI_FORMAT format);
    /** @brief Return S_OK with a locked texture, S_FALSE on timeout, or a failure to request reinitialization. */
    HRESULT acquire(std::chrono::milliseconds timeout, ID3D11Texture2D **out);
    /** @brief Return the write key after all GPU reads have been submitted. */
    HRESULT release();
    /** @brief Return the launched process ID for lifecycle tests and diagnostics. */
    DWORD pid() const;

  private:
    struct state;
    std::unique_ptr<state> data;  ///< Handle ownership and watchdog state.
  };
}  // namespace office
