/**
 * @file src/platform/windows/office_worker.cpp
 * @brief Capture WGC textures on the signed-in desktop with no host services or network endpoints.
 */
#include "office_worker.h"

#include "display.h"
#include "misc.h"
#include "office_capture.h"

#include <charconv>
#include <string_view>
#include <winrt/windows.foundation.h>

namespace office {
  namespace {
    using Microsoft::WRL::ComPtr;
    using namespace std::chrono_literals;

    /** @brief Parse a handle value passed through the restricted inheritance list. */
    HANDLE inherited(std::string_view value) {
      std::uintptr_t handle {};
      const auto end = value.data() + value.size();
      const auto parsed = std::from_chars(value.data(), end, handle);
      if (parsed.ec != std::errc {} || parsed.ptr != end || handle == 0) {
        return nullptr;
      }
      return reinterpret_cast<HANDLE>(handle);
    }

    /** @brief Match the exact session-local monitor, including indirect virtual outputs. */
    ComPtr<IDXGIAdapter1> find_adapter(HMONITOR monitor) {
      ComPtr<IDXGIFactory1> factory;
      if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return {};
      }
      ComPtr<IDXGIAdapter1> adapter;
      for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf())); ++i) {
        ComPtr<IDXGIOutput> output;
        for (UINT j = 0; SUCCEEDED(adapter->EnumOutputs(j, output.ReleaseAndGetAddressOf())); ++j) {
          DXGI_OUTPUT_DESC desc {};
          if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop && desc.Monitor == monitor) {
            return adapter;
          }
        }
      }
      return {};
    }

    /** @brief Write only after acquiring key zero. Key one publishes a complete GPU copy. */
    int pump(HMONITOR monitor, HANDLE surface, HANDLE stop, HANDLE heartbeat) {
      auto adapter = find_adapter(monitor);
      if (!adapter) {
        return 11;
      }
      ComPtr<ID3D11Device> device;
      ComPtr<ID3D11DeviceContext> context;
      if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) {
        return 12;
      }
      ComPtr<ID3D11Device1> device1;
      ComPtr<ID3D11Texture2D> target;
      ComPtr<IDXGIKeyedMutex> mutex;
      if (FAILED(device.As(&device1)) || FAILED(device1->OpenSharedResource1(surface, IID_PPV_ARGS(&target))) || FAILED(target.As(&mutex))) {
        return 13;
      }
      D3D11_TEXTURE2D_DESC expected {};
      target->GetDesc(&expected);
      platf::dxgi::wgc_capture_t capture;
      if (capture.start(device.Get(), monitor, expected.Format, true)) {
        return 14;
      }
      while (WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
        if (!SetEvent(heartbeat)) {
          return 15;
        }
        ComPtr<ID3D11Texture2D> frame;
        std::uint64_t time {};
        const auto status = capture.next_frame(100ms, &frame, time);
        if (status == platf::capture_e::timeout) {
          continue;
        }
        if (status != platf::capture_e::ok || !frame) {
          return 16;
        }
        D3D11_TEXTURE2D_DESC desc {};
        frame->GetDesc(&desc);
        if (desc.Width != expected.Width || desc.Height != expected.Height || desc.Format != expected.Format) {
          return 17;
        }
        // Keep the final change even if the encoder was briefly stalled.
        HRESULT result;
        while ((result = mutex->AcquireSync(0, 100)) == WAIT_TIMEOUT) {
          if (WaitForSingleObject(stop, 0) != WAIT_TIMEOUT || !SetEvent(heartbeat)) {
            return 0;
          }
        }
        if (result != S_OK) {
          return 18;
        }
        context->CopyResource(target.Get(), frame.Get());
        if (mutex->ReleaseSync(1) != S_OK) {
          return 19;
        }
      }
      return 0;
    }
  }  // namespace

  int run_worker(int argc, char **argv) {
    if (argc != 6 || platf::is_running_as_system()) {
      return 10;
    }
    const auto monitor = reinterpret_cast<HMONITOR>(inherited(argv[2]));
    const auto surface = inherited(argv[3]);
    const auto stop = inherited(argv[4]);
    const auto heartbeat = inherited(argv[5]);
    DWORD flags {};
    if (!monitor || !surface || !stop || !heartbeat || !GetHandleInformation(stop, &flags) || !GetHandleInformation(heartbeat, &flags)) {
      return 10;
    }
    try {
      SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      const auto status = pump(monitor, surface, stop, heartbeat);
      winrt::uninit_apartment();
      return status;
    } catch (const winrt::hresult_error &e) {
      return e.code().value;
    } catch (...) {
      return 20;
    }
  }
}  // namespace office
