# SideLantern 自用魔改分支项目规则与开发记忆

> 本文件是 `D:\ReactWailsGo\SideLantern`（`southflybird/SideLantern`）的长期项目记忆。每次新开对话请优先遵循本文件与仓库根目录 [AGENTS.md](../../AGENTS.md) 中的约定；如与上游规则冲突（如 MSYS2 路径、自用分支策略），以本文件为准。

---

## 1. 项目定位与 Git 双远程同步铁律

- **项目定位**：基于开源项目 [Xu-Perry/SideLantern](https://github.com/Xu-Perry/SideLantern) 的**个人自用魔改分支**，核心目标是为无物理显示器的 `BIRD-PC` 实现“无显示器时自动通过 `SideLanternVDD` 创建并接管虚拟主屏串流”。
- **双远程仓库结构**：
  - `upstream`：`https://github.com/Xu-Perry/SideLantern.git`（原作者上游，**只读拉取**，禁止推送）
  - `origin`：`https://github.com/southflybird/SideLantern.git`（个人 GitHub Fork，用于云端备份与跨机同步）
- **分支纪律**：
  - **`master` 分支永远保持 100% 纯净上游代码**，严禁在 `master` 上提交任何自定义改动。
  - 所有自用魔改（含本规则文件）一律提交在 **`custom/headless-vdd`** 分支上。
  - 每个自定义提交保持小而专注，便于后续 rebase 升级。
- **同步上游升级标准流程**：
  1. `git fetch upstream`
  2. `git checkout master`；`git merge --ff-only upstream/master`；`git push origin master`
  3. `git checkout custom/headless-vdd`；`git rebase master`（如遇冲突，对照两边意图合并后跑单元测试）
  4. 按第 4 节命令同步更新 Windows 必需的 8 个核心子模块
  5. 重编 `sunshine.exe` 并验证通过后，再 `git push --force-with-lease origin custom/headless-vdd`
- **Antigravity 协作注意**：在本项目中新建对话请始终选择 **Local mode（本地模式）**，不要选 `New worktree mode`（避免子模块为空及 C++ 编译缓存失效）。

---

## 2. 本机运行环境与工具链基线（BIRD-PC）

- **定位**：纯 Windows 11 本机个人自用，无需兼容 macOS / Linux / 低配电脑。
- **硬件配置**：
  - CPU：**AMD Ryzen 9 5950X**（16 核 32 线程）
  - GPU：**NVIDIA GeForce RTX 5070 Ti**（16 GB VRAM，Blackwell **`sm_120`** 架构）
  - 内存：**128 GB RAM**
- **终端与 Shell**：**Windows PowerShell 5.1**（严禁使用 `&&`、`||`、`rm -rf`、`head -n` 等 bash 专有语法；多条命令用 `;` 分隔并检查 `$LASTEXITCODE`）。
- **MSYS2 UCRT64 真实路径**（⚠️ 上游 `AGENTS.md` 硬编码的 `C:\msys64` 在本机**不存在**！）：
  - 本机路径：`C:\Users\dingb\AppData\Local\Programs\msys64`
  - Windows C++ 编译与测试命令统一前缀：
    ```powershell
    C:\Users\dingb\AppData\Local\Programs\msys64\msys2_shell.cmd -defterm -here -no-start -ucrt64 -c "<command>"
    ```
  - 首次编译前需确认已安装 `cmake`、`ninja`、`ccache`、`pkgconf`、`boost`、`cppwinrt`、`curl-winssl`、`miniupnpc`、`MinHook`、`nlohmann-json`、`libvpl`（注意：新版 MSYS2 中 `onevpl` 已更名为 `libvpl`）、`openssl`、`opus`、`sdl3`、`toolchain` 等 UCRT64 依赖包；若需离线编译静态 FFmpeg，另需安装 `diffutils`、`make`、`patch`、`tar`、`mingw-w64-ucrt-x86_64-meson`、`mingw-w64-ucrt-x86_64-nasm`。
- **国内网络镜像优先**：MSYS2 `pacman` 优先清华/阿里云镜像，Python/uv 优先阿里云 PyPI 镜像，HuggingFace 优先 `hf-mirror.com`，GitHub 下载失败可回退代理镜像。

---

## 3. 单文件编译与安全部署规则（严禁乱动已装驱动）

- **本机已安装的正式版 SideLantern**：
  - 安装目录：`C:\Program Files\SideLantern`（版本基线：`0.0.6-rc.6`，NSIS 安装器已锁定 ACL，普通用户只读）
  - 后台守护服务：`SideLanternService`（运行 `C:\Program Files\SideLantern\resources\engine\sunshine.exe`）
  - 虚拟显示驱动：`SideLanternVDD`（已签名安装就绪，`ProbeVirtualDisplay.exe` 返回 `present 1 / driver sidelantern-vdd`）
- **只编核心 `sunshine.exe`**：
  - 除非用户明确要求，**严禁**重新编译/重签 `SideLanternVDD` 驱动或重打全量 NSIS 安装包（否则会产生新临时证书导致本机驱动校验冲突）。
  - 所有 CMake 构建目录统一放在 `cmake-build-ucrt64`（满足上游 `cmake-build-` 前缀要求），仅编译 `sunshine` 与 `test_sunshine`：
    ```bash
    cmake -B cmake-build-ucrt64 -G Ninja -S . -DCMAKE_BUILD_TYPE=Release -DBUILD_DOCS=OFF -DBUILD_TESTS=ON -DBUILD_WERROR=ON -DSUNSHINE_ENABLE_TRAY=OFF -DSUNSHINE_BUILD_WIX_PACKAGE=OFF -DSUNSHINE_ASSETS_DIR=assets
    ninja -C cmake-build-ucrt64 sunshine test_sunshine
    ```
  - **本机离线静态 FFmpeg 注意**：BIRD-PC 上 `release-assets.githubusercontent.com` 被解析到 `::1`，CMake 自动下载预编译 FFmpeg 会失败。可改用仓库自带脚本 `./scripts/build-trimmed-ffmpeg.sh --profile sunshine --cache-dir cmake-build-ucrt64/ffmpeg-cache --work-dir cmake-build-ucrt64/ffmpeg-work --output-dir cmake-build-ucrt64/trimmed-ffmpeg --jobs 32` 本地编出 `ffmpeg-sunshine`（`opus-1.6.1.tar.gz` 可从 `https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz` 预下载到缓存目录），配置时传入 `-DFFMPEG_PREPARED_BINARIES="D:/ReactWailsGo/SideLantern/cmake-build-ucrt64/trimmed-ffmpeg/ffmpeg-sunshine"`。
  - **纯静态单文件**：编出的 `cmake-build-ucrt64/sunshine.exe` 仅依赖 Windows 系统 DLL，可直接单文件备份替换正式版。
- **测试与部署边界**：
  - **调试阶段**：优先使用开发共存端口 **`48989`** 独立启动测试实例，避免影响正式服务（端口 `47989`）。
  - **两个实测防呆坑**：
    1. SideLantern 已移除 Sunshine 原版 `assets/web/` 网页前端，浏览器打开 `:48990` / `:47990` 必然白屏；独立测试配对需用 `--creds` + `POST /api/pin`，或直接备份替换正式版 `sunshine.exe` 复用既有配对与服务权限。
    2. Windows PowerShell 5.1 的 `Set-Content -Encoding UTF8` 会写入 UTF-8 BOM，导致 `sunshine.conf` 第一行（如 `port = 48989`）解析失败并静默回退默认端口；写配置文件务必使用无 BOM 编码（如 ASCII 或 `[System.Text.UTF8Encoding]::new($false)`）。
  - **部署阶段**：以管理员权限停止 `SideLanternService` → 首次备份原版 `sunshine.exe` 为 `sunshine.exe.bak` → 覆盖新版 `resources\engine\sunshine.exe` → 启动 `SideLanternService`。
  - **禁止点击软件内自动更新（Updater）**：否则会把魔改版 `sunshine.exe` 覆盖回官方原版；升级外壳/驱动时应先装新版安装包，再覆盖同步重编后的魔改 `sunshine.exe`。

---

## 4. Windows 必需的 8 个核心子模块（禁止全量 `--recursive` 拉全部 19 个）

上游仓库共有 19 个子模块，包含大量 iOS / Linux / Wayland 仓库。本机仅需初始化以下 **8 个 Windows 核心子模块**：

- `third-party/build-deps`
- `third-party/libdisplaydevice`
- `third-party/libvirtualhid`
- `third-party/lizardbyte-common`
- `third-party/moonlight-common-c`
- `third-party/Simple-Web-Server`
- `third-party/nvapi`
- `third-party/ViGEmClient`

浅拉取命令（单个失败时仅对该子模块去掉 `--depth 1` 重试）：

```powershell
git submodule update --init --recursive --depth 1 -- third-party/build-deps third-party/libdisplaydevice third-party/libvirtualhid third-party/lizardbyte-common third-party/moonlight-common-c third-party/Simple-Web-Server third-party/nvapi third-party/ViGEmClient
```

---

## 5. 上游 C++ 硬约束

- **编译警告即错误**：CI / 本地构建默认开启 `-DBUILD_WERROR=ON`。
- **强制 Doxygen 注释**：所有新增或修改的函数、结构体、字段必须配齐 Doxygen 注释（块注释 `/** @brief ... */`，行内注释 `///< ...`），否则构建可能失败。
- **单元测试规范**：测试文件通过相对路径 `#include "tests/tests_common.h"`（严禁直接 `#include <gtest/gtest.h>`），按 `// test includes`、`// standard includes`、`// lib includes`、`// local includes` 分组排列头文件；修改行为时同步补充/更新 `tests/unit/test_display_device.cpp` 等回归测试，并运行 `test_sunshine.exe`。
- **兼容性底线**：保持对原版 Moonlight 客户端、常规带物理显示器场景以及 `SideLanternVDD` 多屏共存模式的完全兼容。

---

## 6. 第二阶段「无物理显示器直连虚拟屏」魔改范围与边界坑

- **核心修改点**（主要集中在 `src/display_device.cpp`，必要时配合 `src/nvhttp.cpp` 与 `tests/unit/test_display_device.cpp`）：
  1. **`select_stream_display()` 零主屏放行**：当 `primary == devices.end()`（无物理活动主屏）且 `virtual_targets` 包含 `SIDELANTERN_VDD_DEVICE_ID` 时，不再直接拦截返回 `primary_display_unavailable` / `secondary_display_unavailable`，允许 `extend` / `secondary` / `primary` 走 `SIDELANTERN_VDD_DEVICE_ID`（`needs_activation = true`）。
  2. **空拓扑激活（`SetDisplayConfig`）**：当前无任何活动显示器时，调用 `IOCTL_ADD_VIRTUAL_DISPLAY` 挂载 `SideLanternVDD` 后直接以单屏主拓扑 `{{real_id}}` 激活并应用分辨率/刷新率，而不是依赖现有活动拓扑扩展。
  3. **断流清理与保活**：在 `teardown_sidelantern_vdd_session` / `can_safely_remove_active_sidelantern_vdd_unlocked` / `flush_pending_revert` 中正确处理“无物理显示器可恢复”的情况，防止卸载保护死锁或重启后无屏锁屏态无法接管。
- **第二阶段落地状态（已完成并实测通过）**：
  - 无显示器直连 `SideLanternVDD`（含空拓扑 `activate_headless_single_display`、零主屏 `select_stream_display` 放行、锁屏门控绕过、`active_primary_vdd_key` 与真无头安全卸载 `allow_sole_when_headless`，以及原版 Moonlight 省略模式自动走无头 `primary`）已实现并提交。
  - 顺手修复上游 Windows 隐藏死锁：`promote_secondary_display_unlocked()` 持有非递归 `DD_DATA.mutex` 调用 `enumerate_mttvdd_targets()` 会自死锁，已拆出 `enumerate_mttvdd_targets_unlocked()`（`*Display*:*Nvhttp*:*NVHttp*` 共 245/245 单测通过）。
  - **串流调优**：当前双机配置与目标见根目录 [AGENTS.md](../../AGENTS.md)。历史体验为 4K 30 FPS 鼠标发飘、120 FPS 更跟手。正式配置在 `C:\ProgramData\SideLantern\host\config\sunshine.conf`。NVENC 路径中 `minimum_fps_target = 0` 默认按请求帧率一半保底（60 FPS 时约 30 FPS）。只有缺少新画面时降低至 5~10 才能减少重复编码，不能限制持续更新的帧率。先核对实际配置和日志，再对比同场景流量。
  - **当前已知产品限制**：SideLantern 剪贴板同步（v1）仅支持纯 UTF-8 文本（最大 1 MiB），不支持图片/富文本/文件粘贴。
- **已知 OS 边界坑（魔改也无法绕过 Windows 自身机制）**：
  - 挂着 Windows RDP（3389 / `rdp-tcp#0`）期间，RDP 会接管桌面图形上下文，`sunshine.exe` 运行在 Console 会话中看不到 RDP 桌面；用完 RDP 仍需管理员执行 `tscon 1 /dest:console` 将会话交回本地控制台。
  - 若以后接入实体显示器，行为必须自动回到正常有屏逻辑。

---

## 7. 测试环境与沟通约定

- **EasyTier 组网测试节点**（系统级 EasyTier）：
  - 被控端（本机）：`BIRD-PC`，EasyTier IP `10.144.144.2`（目前无物理显示器）
  - 主控端（测试机）：`DESKTOP-DKG5ITG`，EasyTier IP `10.144.144.1`，支持免密 SSH：`ssh dingbao@10.144.144.1`
- **沟通风格**：用户为编程小白，解释方案、报错原因、Git 概念和改动影响时请使用**通俗直白的中文**，少堆砌生僻术语；涉及较大改动或存在多种取舍时先说明影响并征得确认。

## 8. 双机办公串流的构建和核验

- 默认双机、客户端设置和目标见 [AGENTS.md](../../AGENTS.md)。办公模式需要同时更新主机 `sunshine.exe` 和主控端 `sidelantern-player.exe`。无需重编外壳或驱动。用户要求只编译测试时，两个安装目录和现有服务保持原样。
- 主机沿用第 3 节的构建目录。播放器使用独立的 FFmpeg player 配置，不能用主机的精简编码库代替。以下每条命令均通过第 2 节的 MSYS2 UCRT64 入口在仓库根执行，第一条仅在缺少该依赖或更新 FFmpeg 时运行。

```text
./scripts/build-trimmed-ffmpeg.sh --profile player --cache-dir cmake-build-ucrt64/ffmpeg-cache --work-dir cmake-build-ucrt64/ffmpeg-player-work --output-dir cmake-build-ucrt64/trimmed-ffmpeg --jobs 18
cmake -S player -B cmake-build-ucrt64/cmake-build-player -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DSUNSHINE_FFMPEG_DIR=D:/ReactWailsGo/SideLantern/cmake-build-ucrt64/trimmed-ffmpeg/ffmpeg-player
ninja -C cmake-build-ucrt64/cmake-build-player sidelantern-player test_sidelantern_player
ctest --test-dir cmake-build-ucrt64/cmake-build-player --output-on-failure
```

- `player/cmake/office.cmake` 仅在构建目录为固定版本的 Moonlight 生成协商和接收代码。升级子模块时需核对两个插入点及控制消息结构，保持子模块本身干净。
- 主机在 `cmake-build-ucrt64/tests` 下执行 `SL_TEST_OFFICE_WORKER=1 SL_TEST_OFFICE_CAPTURE=1 SL_TEST_OFFICE_DXGI=1 ./test_sunshine.exe --gtest_filter=OfficeMode.*:ClientAuthorizationTest.*` 可对现有桌面进行不落盘的采集验证。用户正在远程工作时，注意原有 `MouseInputs/MouseHIDTest.*` 会真实移动鼠标。
- 本机 LocalSystem 直接调用 WGC 曾报 `0x80070424`。办公串流时应看到两个 `sunshine.exe`，主进程负责串流和编码，交互用户进程 `--office-wgc-worker` 负责无指针 WGC 和共享 GPU 纹理，随采集会话退出。只需部署同一份主机程序。主机日志应依次出现 `Office WGC user worker ready` 和 `Office mode: cursor-free WGC capture`。确认最新一轮播放器日志有 `office cursor=local`，仅看到主机的最低帧率日志不能证明已开启本地指针。主机无法排除指针时使用视频内指针，避免双光标。标准形状在客户端本地切换，自定义光标暂以箭头显示。鼠标移动不依赖视频往返，点击结果、光标形状变化仍受网络延迟影响。
- 查看上传速率须区分保底和实际帧率。完全相同的画面可跳过。变化块占比不超过 2% 时合并更新，至多 16 块按 200 ms、其余按 83 ms 调度，保留最后一帧。打字、滚轮、按键拖动后 180 ms 内优先交互。300 KB/s 是典型办公负载的测试目标，未做限速。
- 双端协商小帧纠错后，10 秒无损且 RTT 样本新鲜、正常时，普通预测帧最多 6 个数据包且原百分比只需 1 个校验包，才允许将最低校验包数由 2 调到 1。关键帧、恢复帧、丢包或收到客户端逐帧纠错反馈时保留原策略。其余会话不降低纠错下限。
- 正常桌面 WGC 确认禁用视频指针并收到首帧后保持本地模式。安全桌面临时改走 DXGI，返回普通桌面后重新初始化 WGC。仅在 DXGI 兼容路径上，独立指针确认后，应用主动隐藏时保留本地模式，独立指针消失且系统持续报告可见至少 100 ms 后才允许切回视频鼠标。更换显示输出时重新确认。
