> **[自用魔改分支说明]** 本仓库为个人魔改分支，请优先阅读 [.agents/rules/custom-fork.md](.agents/rules/custom-fork.md)（含本机 MSYS2 路径、双远程 Git 同步流程、单文件编译部署与无显示器虚拟屏改造规范）。

## 自用分支默认场景（两台机器之间远程编程）

- **连接方向**：主控端 `DESKTOP-DKG5ITG`（2020 款 MacBook Pro，运行 Windows 10，EasyTier `10.144.144.1`，免密 SSH `ssh dingbao@10.144.144.1`）通过 SideLantern 连接被控端本机 `BIRD-PC`（Windows 11，EasyTier `10.144.144.2:47989`，无实体显示器，使用 SideLanternVDD 虚拟主屏）。默认按这对机器排查，无需用户重复描述。用户可能正依赖该连接工作，排查优先只读，重启服务、替换程序或切屏前先确认断连时机。
- **路径**：两端安装在 `C:\Program Files\SideLantern`。本机正式服务配置为 `C:\ProgramData\SideLantern\host\config\sunshine.conf`（需管理员权限），勿误改用户目录中的旧副本。客户端查看 `%LOCALAPPDATA%\SideLantern\client-state.json` 的 `streamSettings` 和同目录下的 `logs\player.log`，实际协商以最近一次会话日志为准。
- **客户端基线**（用户最近更新）：3840×2160、60 FPS、HEVC/H.265、HDR 关、主显示器、全屏、绝对鼠标、捕获系统快捷键开。双向剪贴板、主机同时播放声音、性能浮层均关，麦克风按主机需求自动开启。局域网 **20 Mbps**，远程（Tailscale）30 Mbps。系统级 EasyTier P2P 直连曾实测走 `route=manual`、D3D11VA 硬解，勿仅凭跨网就套用 Tailscale 档。早期截图中的 40 Mbps 和相对鼠标已过时，原版切到绝对模式会出现双光标跟随。
- **自用办公模式**：Windows 新版播放器沿用绝对鼠标入口，以 `x-sidelantern-office:1` 协商。本机服务在交互用户会话中启动独立的 `sunshine.exe --office-wgc-worker`，经共享 GPU 纹理接收无指针 WGC 画面，正常桌面无需依赖 DXGI 指针标志。安全桌面或 WGC 不可用时保留 DXGI 兼容路径。两条路径都用 GPU 统计 16×16 像素变化块。办公模式静态默认 2 FPS，微小变化约 5 FPS，小范围更新约 12 FPS，交互及大变化仍按请求帧率处理。仅当播放器额外声明 `x-sidelantern-office-fec:1` 且链路健康时才降低小帧纠错下限。客户端按主机形状消息显示本地指针。相对模式保持原有行为。仅在工作区编译、测试不代表已安装，排查时先区分两端正式程序和工作区版本。
- **优化目标**：日常办公、写代码和选字优先保持 4K 文字清晰，鼠标尽量像 Windows RDP 一样跟手。用 `D:\ReactWailsGo\HomeBeacon` 中对端 `10.144.144.1` 的上传曲线比较相同工作负载，目标是小范围变化时平均约 300 KB/s。原截图瞬时 642 KB/s、5 分钟均值 318 KB/s。分别看静止、移鼠标、打字和滚动，区分瞬时峰值、区间均值与视频请求码率。

> 以下为上游原版 `AGENTS.md` 内容（保持原样以减少后续合并冲突）：

## SideLantern Worker Skills

- Implementation & local verification: [.agents/skills/worker-dev-conventions/SKILL.md](.agents/skills/worker-dev-conventions/SKILL.md)
- Read-only PR blind review: [.agents/skills/pr-blind-review/SKILL.md](.agents/skills/pr-blind-review/SKILL.md)

## Build and tests

On Windows we use msys2 and ucrt64 to compile.
Prefix Windows build and test commands with `C:\msys64\msys2_shell.cmd -defterm -here -no-start -ucrt64 -c`.

Prefix build directories with `cmake-build-`.

The test executable is named `test_sunshine` and will be located inside the `tests` directory within
the build directory.

The project uses gtest as a test framework.

Sunshine tests must include `tests/tests_common.h` using the appropriate relative path, rather than including
`<gtest/gtest.h>` directly. The common header provides GoogleTest through the shared test support and makes
`TEST` use `BaseTest`, including its output capture and shared setup/teardown.

Group test headers first under `// test includes`, followed by `// standard includes`, `// lib includes`, and
`// local includes`, with a blank line between groups. Put shared test helpers in the test group, and omit empty
groups. Keep platform-specific headers and their group comments inside the appropriate preprocessor guards.
When a test depends on a particular include order, preserve that order and explain the dependency in a comment;
do not move the common header ahead of headers whose first-include behavior is being tested.

Add or update regression tests for new or modified source-code methods and behavior.
Target 100% coverage on changed source code.

The regression-test requirement does not apply to build-system files, such as CMake scripts and dependency configuration.
Validate build-system changes with appropriate configuration, build, and lint checks.
Do not add dedicated build-system regression-test projects or fixtures for these changes.

## Python tooling and formatting

From the repository root, run `uv sync --locked` to create or refresh `.venv` from `pyproject.toml` and `uv.lock`.
Re-run it after switching branches or changing either file or the `third-party/lizardbyte-common` submodule.
After changing dependency declarations or the submodule revision, run `uv lock` before syncing.

After native code changes, run `uv run --locked lb-update-clang-format` from the repository root. The command is
provided by `third-party/lizardbyte-common`; inspect the resulting diff for unrelated formatting changes.

## Code style and documentation

When adding localization do not update any language other than `en`. This also means to exclude en-US or other variants.

Always add or update doxygen documentation.

The project requires that everything be documented in doxygen or the build will fail.

Primary doxygen comments should be done like so:

```cpp
  /**
   * @brief Describe the function, structure, etc.
   *
   * @param my_param Describe the parameter.
   * @return Describe the return.
   */
```

Inline doxygen comments should use `///< ...` instead of `/**< ... */`.

Always follow the style guidelines defined in .clang-format for c/c++ code.

Do not add decorative separator comments, including dashed banners that label groups of tests. Use descriptive
test names and code structure to show the grouping instead.

## Issues and pull requests

When asked to create an issue or pull request, use the templates provided by the LizardByte/.github repo or
SunshineStream/Sunshine repo, with the Sunshine templates taking precedence if both exist. At the end of the issue
or pull request body, add an attribution naming the AI agent, model, and thinking level used to generate it.
Repeat that attribution in a separate comment on the created issue or pull request. For example:

```
> This issue was generated by ChatGPT 6 Sol, extra high thinking level
```

When asked to create an issue, do only enough investigation to verify and accurately describe the problem unless the
user also asks for an investigation. Keep the issue concise: state the observed behavior, expected behavior, and
reproduction steps or evidence when available. Do not include an exhaustive root-cause analysis or implementation
plan in the issue. This limit applies only to creating issues; investigate or fix issues fully when asked.

## Code Review Rules

Check new and modified tests for the common-header and include-group conventions above. Request
`tests_common.h` instead of direct GoogleTest includes, and ensure shared test helpers are in the test include
group. Verify any documented include-order dependency before asking the author to reorder headers.

Report concrete issues introduced by the change that the contributor can address. For each finding, explain the
triggering condition, impact, and a practical fix; point to the relevant code or test. Keep workflow status separate
from code findings.

If GitHub Actions workflows are queued for maintainer approval, or a dependent check times out before its job can run,
do not leave an inline comment, request changes, or ask the contributor to run the workflows. The maintainer controls
approval. If the missing results materially limit the review, mention that once in the review summary as a verification
limit for the maintainer. Review actual failed checks for change-related problems when their logs are available.

For pull request reviews, verify the current PR head and mergeability against its target branch. If conflicts are
confirmed, tell the author in the review summary that the PR needs to be rebased and the conflicts resolved before
merging. Do not infer conflicts from an unknown or pending mergeability status.

When approving a pull request, the approval itself is sufficient. Do not add a comment solely to accompany it.
