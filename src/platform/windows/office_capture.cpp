/**
 * @file src/platform/windows/office_capture.cpp
 * @brief Launch a user-session WGC worker with a private keyed GPU surface and bounded lifetime.
 */
#include "office_capture.h"

#include "misc.h"
#include "office_worker.h"
#include "src/logging.h"

#include <array>
#include <filesystem>
#include <string>
#include <userenv.h>
#include <vector>
#include <wrl/client.h>

namespace office {
  namespace {
    using namespace std::chrono_literals;
    using Microsoft::WRL::ComPtr;

    /** @brief Close an owned Windows kernel handle. */
    struct closer {
      void operator()(HANDLE value) const {
        CloseHandle(value);
      }
    };

    using handle = std::unique_ptr<void, closer>;  ///< Exclusive handle ownership.

    /** @brief Attribute list limited to one job and three private IPC handles. */
    struct attributes {
      std::vector<std::byte> bytes;  ///< Storage sized by Windows.
      LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;  ///< Initialized list or null.

      /** @brief Tie the worker to its job before scheduling the first instruction. */
      bool init(HANDLE &job, std::array<HANDLE, 3> &ipc) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
        bytes.resize(size);
        auto raw = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if (!InitializeProcThreadAttributeList(raw, 2, 0, &size)) {
          return false;
        }
        list = raw;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof(job), nullptr, nullptr) &&
               UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, ipc.data(), sizeof(ipc), nullptr, nullptr);
      }

      ~attributes() {
        if (list) {
          DeleteProcThreadAttributeList(list);
        }
      }
    };

    /** @brief Launch the installed host in worker mode, using only the interactive user's environment. */
    HANDLE launch(HANDLE job, HMONITOR monitor, std::array<HANDLE, 3> ipc) {
      DWORD session {};
      if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) || !session || session != WTSGetActiveConsoleSessionId()) {
        SetLastError(ERROR_NO_SUCH_LOGON_SESSION);
        return nullptr;
      }
      const bool system = platf::is_running_as_system();
      handle token(system ? platf::retrieve_users_token(false) : nullptr);
      if (system && !token) {
        return nullptr;
      }
      std::wstring path(32768, L'\0');
      const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
      if (!length || length >= path.size()) {
        return nullptr;
      }
      path.resize(length);
#ifdef SUNSHINE_TESTS
      path = (std::filesystem::path(path).parent_path().parent_path() / L"sunshine.exe").wstring();
#endif
      const auto directory = std::filesystem::path(path).parent_path().wstring();
      std::wstring command = L"\"" + path + L"\" ";
      command.append(worker_switch, worker_switch + sizeof(worker_switch) - 1);
      command += L" " + std::to_wstring(reinterpret_cast<std::uintptr_t>(monitor));
      for (const auto raw : ipc) {
        command += L" " + std::to_wstring(reinterpret_cast<std::uintptr_t>(raw));
      }
      attributes attrs;
      if (!attrs.init(job, ipc)) {
        return nullptr;
      }
      STARTUPINFOEXW startup {};
      startup.StartupInfo.cb = sizeof(startup);
      wchar_t desktop[] = L"winsta0\\default";
      startup.StartupInfo.lpDesktop = desktop;
      startup.lpAttributeList = attrs.list;
      PROCESS_INFORMATION process {};
      constexpr DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
      void *environment = nullptr;
      if (system && !CreateEnvironmentBlock(&environment, token.get(), FALSE)) {
        return nullptr;
      }
      const BOOL ok = system ?
                        CreateProcessAsUserW(token.get(), path.c_str(), command.data(), nullptr, nullptr, TRUE, flags, environment, directory.c_str(), &startup.StartupInfo, &process) :
                        CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, TRUE, flags, nullptr, directory.c_str(), &startup.StartupInfo, &process);
      const auto error = GetLastError();
      if (environment) {
        DestroyEnvironmentBlock(environment);
      }
      if (!ok) {
        SetLastError(error);
        return nullptr;
      }
      CloseHandle(process.hThread);
      return process.hProcess;
    }
  }  // namespace

  bool default_desktop() {
    const auto desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop) {
      return false;
    }
    wchar_t name[128] {};
    DWORD size {};
    const bool normal = GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &size) && _wcsicmp(name, L"Default") == 0;
    CloseDesktop(desktop);
    return normal;
  }

  /** @brief Handles stay private to the service except during the explicitly restricted spawn. */
  struct user_capture::state {
    handle job, process, stop, heartbeat;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<IDXGIKeyedMutex> mutex;
    bool first = false;  ///< First key already held by the startup handshake.
    bool locked = false;  ///< Release only once per acquired image.
    std::chrono::steady_clock::time_point last_alive {}, check_desktop {};
  };

  user_capture::user_capture():
      data(std::make_unique<state>()) {}

  user_capture::~user_capture() {
    if (data->process) {
      SetEvent(data->stop.get());
      release();
      if (WaitForSingleObject(data->process.get(), 600) != WAIT_OBJECT_0) {
        data->job.reset();
        WaitForSingleObject(data->process.get(), 500);
      }
    }
  }

  DWORD user_capture::pid() const {
    return data->process ? GetProcessId(data->process.get()) : 0;
  }

  bool user_capture::start(ID3D11Device *device, HMONITOR monitor, unsigned width, unsigned height, DXGI_FORMAT format) {
    if (data->process || !device || !monitor || !width || !height || !default_desktop()) {
      return false;
    }
    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ComPtr<IDXGIResource1> resource;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &data->texture)) || FAILED(data->texture.As(&resource)) || FAILED(data->texture.As(&data->mutex))) {
      BOOST_LOG(warning) << "Office WGC shared GPU surface unavailable";
      return false;
    }
    data->job.reset(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!data->job || !SetInformationJobObject(data->job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
      return false;
    }
    SECURITY_ATTRIBUTES security {sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    data->stop.reset(CreateEventW(&security, TRUE, FALSE, nullptr));
    data->heartbeat.reset(CreateEventW(&security, FALSE, FALSE, nullptr));
    HANDLE raw = nullptr;
    if (!data->stop || !data->heartbeat || FAILED(resource->CreateSharedHandle(&security, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &raw))) {
      BOOST_LOG(warning) << "Office WGC shared handle unavailable";
      return false;
    }
    handle shared(raw);
    data->process.reset(launch(data->job.get(), monitor, {raw, data->stop.get(), data->heartbeat.get()}));
    const auto error = GetLastError();
    shared.reset();
    SetHandleInformation(data->stop.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(data->heartbeat.get(), HANDLE_FLAG_INHERIT, 0);
    if (!data->process) {
      BOOST_LOG(warning) << "Office WGC user process creation failed: " << error;
      return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + 4s;
    do {
      const auto status = data->mutex->AcquireSync(1, 50);
      if (status == S_OK) {
        data->locked = data->first = true;
        data->last_alive = std::chrono::steady_clock::now();
        BOOST_LOG(info) << "Office WGC user worker ready, pid=" << pid() << ", " << width << "x" << height;
        return true;
      }
      if (status != WAIT_TIMEOUT || WaitForSingleObject(data->process.get(), 0) != WAIT_TIMEOUT) {
        break;
      }
    } while (std::chrono::steady_clock::now() < deadline);
    DWORD code {};
    GetExitCodeProcess(data->process.get(), &code);
    BOOST_LOG(warning) << "Office WGC first frame unavailable, worker status=" << code;
    return false;
  }

  HRESULT user_capture::acquire(std::chrono::milliseconds timeout, ID3D11Texture2D **out) {
    if (!data->process || !out || WaitForSingleObject(data->process.get(), 0) != WAIT_TIMEOUT) {
      return E_FAIL;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= data->check_desktop) {
      data->check_desktop = now + 200ms;
      if (!default_desktop()) {
        return E_FAIL;
      }
    }
    if (WaitForSingleObject(data->heartbeat.get(), 0) == WAIT_OBJECT_0) {
      data->last_alive = now;
    } else if (now - data->last_alive > 4s) {
      return E_FAIL;
    }
    if (!data->first) {
      if (FAILED(release())) {
        return E_FAIL;
      }
      const auto status = data->mutex->AcquireSync(1, static_cast<DWORD>(timeout.count()));
      if (status != S_OK) {
        return status == WAIT_TIMEOUT ? S_FALSE : E_FAIL;
      }
    }
    data->first = false;
    data->locked = true;
    return data->texture.CopyTo(out);
  }

  HRESULT user_capture::release() {
    if (!data->locked) {
      return S_OK;
    }
    data->locked = data->first = false;
    return data->mutex->ReleaseSync(0);
  }
}  // namespace office
