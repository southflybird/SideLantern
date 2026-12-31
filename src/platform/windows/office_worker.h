/**
 * @file src/platform/windows/office_worker.h
 * @brief Private entry point for the interactive Windows Graphics Capture process.
 */
#pragma once

namespace office {
  inline constexpr char worker_switch[] = "--office-wgc-worker";  ///< Bypass host initialization for capture only.

  /** @brief Validate the inherited IPC handles and capture one monitor without the cursor. */
  int run_worker(int argc, char **argv);
}  // namespace office
