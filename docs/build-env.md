# A690 KMD 构建环境说明（WDK 10.0.26100 / ARM64）

- 日期：2026-12-16
- 适用范围：Phase 0 最小 KMD 骨架（`kmd/skeleton/`）与 CI（`.github/workflows/kmd-build.yml`）
- 结论：**推荐且已写入脚本的路线 = VS 2022 MSVC ARM64 交叉编译器 + WDK/SDK NuGet 包**；本地 Windows 与 GitHub Actions `windows-latest` 共用同一套 `build.ps1`，不依赖本机安装 WDK/MSI，也不需要任何私有凭据（测试签名证书只在本机 `-TestSign` 时生成，CI 只产出未签名包）。

---

## 1. 组件与版本（已在 NuGet 上核对）

| 组件 | 包 ID / 来源 | 版本 | 大小 | 用途 |
|---|---|---|---|---|
| WDK ARM64 | NuGet `microsoft.windows.wdk.arm64` | `10.0.26100.6584` | 45,983,131 B（约 44 MiB） | Kernel 头文件、ARM64 KM 库、WDF 1.35 头/库、Inf2Cat、ARM64 devcon/infverif |
| Windows SDK C++ | NuGet `microsoft.windows.sdk.cpp` | `10.0.26100.6584` | 160,036,542 B（约 153 MiB） | 共享头文件（`shared`）、`signtool.exe`（x64/arm64）等 |
| MSVC ARM64 交叉编译器 | VS 2022 Build Tools 组件 `Microsoft.VisualStudio.Component.VC.Tools.ARM64`（随 `Microsoft.VisualStudio.Workload.VCTools`） | VS 2022 17.14.x（GitHub 镜像当前） | — | `cl.exe`、`link.exe`、`armasm64.exe`（`Hostx64\arm64` 或 `Hostarm64\arm64`） |
| Kit 版本 | — | `10.0.26100.0` | — | 头文件/库子目录版本号（`Include\10.0.26100.0`、`Lib\10.0.26100.0`） |

说明：

- 版本与参考实现 `WOA-AT-ELISH/gpu-kmd/build.ps1` 一致（`10.0.26100.6584` / `10.0.26100.0`）。
- NuGet 上 `microsoft.windows.wdk.arm64` 的 26100 系列最高为 `10.0.26100.6584`（另有 `10.0.28000.*` 新系列，本阶段不采用，避免偏离 26100 基线）。
- 两个包的下载地址（直接 flat-container 路径，脚本使用同一 URL）：
  - `https://api.nuget.org/v3-flatcontainer/microsoft.windows.wdk.arm64/10.0.26100.6584/microsoft.windows.wdk.arm64.10.0.26100.6584.nupkg`
  - `https://api.nuget.org/v3-flatcontainer/microsoft.windows.sdk.cpp/10.0.26100.6584/microsoft.windows.sdk.cpp.10.0.26100.6584.nupkg`
- 访问 `api.nuget.org` 时可能 302 跳转到 `nuget.azure.cn`（本机实测如此）；`Invoke-WebRequest` / `curl -L` 会自动跟随。
- nupkg 本质是 zip，解压后的关键路径（已实际解包核对）：
  - WDK：
    - `c/Include/10.0.26100.0/km`、`c/Include/10.0.26100.0/km/crt`、`c/Include/10.0.26100.0/shared`
    - `c/Include/wdf/kmdf/1.35`（`wdf.h` 等）
    - `c/Lib/10.0.26100.0/km/ARM64`（`ntoskrnl.lib`、`hal.lib`、`BufferOverflowFastFailK.lib` 等）
    - `c/Lib/wdf/kmdf/ARM64/1.35`（`wdfdriverentry.lib`、`wdfldr.lib`）
    - `c/bin/10.0.26100.0/x86/Inf2Cat.exe`（**实测 PE machine = 0x8664，x64 可执行文件**，可在 `windows-latest` 运行）
    - `c/bin/10.0.26100.0/x64/stampinf.exe`
    - `c/tools/10.0.26100.0/ARM64/devcon.exe`、`infverif.exe`（ARM64 工具，用于 ARM64 目标机 / ARM64 宿主）
  - SDK：
    - `c/Include/10.0.26100.0/shared`
    - `c/bin/10.0.26100.0/x64/signtool.exe`（及 `arm64/signtool.exe`）

---

## 2. 本地 Windows 获取方式

### 2.1 安装 VS 2022 Build Tools（MSVC ARM64 交叉编译器）

方式 A（在线安装器，管理员）：

```powershell
vs_BuildTools.exe --quiet --wait --norestart --nocache `
  --add Microsoft.VisualStudio.Workload.VCTools `
  --add Microsoft.VisualStudio.Component.VC.Tools.ARM64 `
  --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64
```

方式 B（winget）：

```powershell
winget install Microsoft.VisualStudio.2022.BuildTools --override `
  "--quiet --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.Tools.ARM64"
```

安装后确认存在（`build.ps1` 会自动在 `Enterprise/Professional/Community/Preview/BuildTools` 以及 `vswhere` 结果中查找最高版本）：

```
C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\<ver>\Hostx64\arm64\cl.exe
C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\<ver>\Hostx64\arm64\link.exe
```

也可以用 `-MsvcBin <dir>` 显式指定该 `...\Hostx64\arm64` 目录。

> 2026-12-16 只读探测：当前测试机 MateBook（Windows 11 ARM64 10.0.29728）上**没有**安装 VS Build Tools（`C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools` 不存在）和 WDK（`Windows Kits\10\Include\10.0.26100.0\km` 不存在）。因此建议优先用 GitHub Actions 构建，或在测试机上安装上述组件后再本地构建。探测过程未安装/修改任何驱动。

### 2.2 获取 WDK / SDK NuGet 包

`kmd/skeleton/build.ps1` 默认会自动下载并解压到 `kmd/skeleton/.nuget/`（已在 `kmd/skeleton/.gitignore` 忽略）。手动预取（离线/缓存）方式：

```powershell
$dst = 'C:\kmd-nuget'
New-Item -ItemType Directory -Force $dst | Out-Null

curl.exe -L -o "$dst\wdk.zip" `
  https://api.nuget.org/v3-flatcontainer/microsoft.windows.wdk.arm64/10.0.26100.6584/microsoft.windows.wdk.arm64.10.0.26100.6584.nupkg
curl.exe -L -o "$dst\sdk.zip" `
  https://api.nuget.org/v3-flatcontainer/microsoft.windows.sdk.cpp/10.0.26100.6584/microsoft.windows.sdk.cpp.10.0.26100.6584.nupkg

Expand-Archive "$dst\wdk.zip" -DestinationPath "$dst\microsoft.windows.wdk.arm64.10.0.26100.6584"
Expand-Archive "$dst\sdk.zip" -DestinationPath "$dst\microsoft.windows.sdk.cpp.10.0.26100.6584"
```

然后构建时传入 `-PackagesDir $dst`（并可加 `-SkipDownload` 禁止联网下载）。若用 NuGet CLI，也可 `nuget install microsoft.windows.wdk.arm64 -Version 10.0.26100.6584 -OutputDirectory ...`（解压布局需与上面一致，即包根下有 `c/`）。

### 2.3 构建骨架

在仓库根目录：

```powershell
# 未签名构建（与 CI 相同）
powershell -ExecutionPolicy Bypass -File .\kmd\skeleton\build.ps1

# 本地测试签名构建（生成/复用 out\test-signing\a690kmd-test.pfx/.cer）
powershell -ExecutionPolicy Bypass -File .\kmd\skeleton\build.ps1 -TestSign
```

产物：`kmd/skeleton/out/package/{a690kmd.sys,a690kmd.inf,a690kmd.cat}`。

`build.ps1` 的编译/链接参数要点：

- `cl /c /kernel /Zi /W4 /WX /O2 ...`，宏：`_ARM64_ ARM64 _WIN64 ... NTDDI_VERSION=0x0A000008 POOL_NX_OPTIN=1 _KERNEL_MODE=1`
- 包含顺序：WDK `km`、`km\crt`、`shared`、SDK `shared`、WDF `Include\wdf\kmdf\1.35`
- 链接：`/DRIVER /SUBSYSTEM:NATIVE,10.00 /ENTRY:FxDriverEntry /MACHINE:ARM64 /NODEFAULTLIB`，库：`BufferOverflowFastFailK.lib ntoskrnl.lib hal.lib wdfdriverentry.lib wdfldr.lib`
- INF：由模板 `a690kmd.inf` 替换 `$ARCH$ -> arm64` 后写入 package；`Inf2Cat /driver:<package> /os:10_GE_ARM64 /uselocaltime`
- 签名（仅在提供 PFX 或 `-TestSign` 时）：先签 `.sys`，再生成 `.cat`，再签 `.cat`（顺序不能反，否则 catalog 哈希不匹配）
- `InfVerif`：可选项；WDK ARM64 包内的 `infverif.exe` 是 ARM64 程序，只能在 ARM64 宿主自动运行；x64 宿主可用 `-InfVerifPath` 指定 x64 版 WDK 的 `infverif.exe`

---

## 3. GitHub Actions `windows-latest` 获取方式

`.github/workflows/kmd-build.yml` 的做法：

1. `runs-on: windows-latest`；`permissions: contents: read`；不使用任何 secrets/私有凭据。
2. 直接用预装的 VS 2022 Enterprise MSVC ARM64 工具链。`actions/runner-images` 的 Windows 2022/2025 镜像说明中均列出 `Microsoft.VisualStudio.Component.VC.Tools.ARM64`，安装路径为 `C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\MSVC\<ver>`；`build.ps1` 会优先发现该路径。
3. 不依赖 runner 上预装 WDK：由 `build.ps1` 按第 1 节 URL 从 NuGet 下载/解压到 `%RUNNER_TEMP%\kmd-wdk`，用 `actions/cache@v4`（key `kmd-wdk-windows-10.0.26100.6584`）缓存，节省后续构建时间。
4. 构建后校验：三个文件存在且非空、`.sys` 是合法 PE 且 machine = `0xAA64`、`.inf` 已含 `NTarm64` 且不再含 `$ARCH$`。
5. `actions/upload-artifact@v4` 上传 `a690kmd-arm64-skeleton`（`a690kmd.sys/.inf/.cat`，保留 14 天）。CI 产物为**未签名**包，仅作构建验证/下载；安装前需在本机走测试签名（见 `kmd/skeleton/README.md`）。

触发条件：`push` / `pull_request`（路径限定 `kmd/skeleton/**` 与本 workflow）、`workflow_dispatch`。

---

## 4. 骨架设计说明（Phase 0）

- 驱动类型：最小 KMDF 1.35 驱动（`WdfDriverCreate` + 最小 `EvtDeviceAdd`），不注册 Dxgkrnl/WDDM DDI、不获取 ACPI 资源、不读写 GPU 寄存器、不加载固件。
- INF：绑定到根枚举测试设备 `ROOT\A690KMD`（`Class=System`），**不会**绑定到 `ACPI\VEN_QCOM&DEV_0636`，因此不会替换 `qcdxkm8280.sys` 或影响显示/GPU 栈。模板里以注释形式记录了 Phase 1 切换到 ACPI 硬件 ID 的方式与风险。
- 选择 KMDF 而不是纯 WDM，是为了让骨架经 PnP 管理器加载/卸载时行为正常（纯 WDM 若没有 `AddDevice` 在根设备上不够完整）；同时验证 WDF 头文件/库路径可用。
- 测试签名/安装/卸载命令见 `kmd/skeleton/README.md`。

---

## 5. 验证状态

**已验证（本 Linux 工作区静态/外部检查）：**

- [x] NuGet 包 ID、版本 `10.0.26100.6584`、下载 URL 可用性与文件大小（curl/NuGet flat-container）。
- [x] 实际下载并解包 WDK ARM64 与 SDK C++ 包，核对第 1 节列出的头文件、库、工具路径真实存在。
- [x] `Inf2Cat.exe`（`c/bin/10.0.26100.0/x86/`）PE machine = `0x8664`（x64，可在 `windows-latest` 运行）；`infverif.exe` 位于 ARM64 工具目录（ARM64 程序）。
- [x] GitHub `actions/runner-images` Windows 2022/2025 说明中包含 `Microsoft.VisualStudio.Component.VC.Tools.ARM64`。
- [x] `.github/workflows/kmd-build.yml` 可被 YAML 解析器解析，steps/job 结构完整。
- [x] `build.ps1` 通过 `tree-sitter-powershell` 语法解析（无 ERROR 节点；本工作区无 PowerShell 运行时，未实际执行脚本）。
- [x] 测试机只读探测结果：无 VS Build Tools / WDK；未安装或修改任何驱动。

**未验证（需要在 Windows 环境执行）：**

- [ ] 在 Windows 上真实执行 `build.ps1` 的 `cl.exe`/`link.exe` 编译链接（本 Linux 工作区无 Windows 工具链，无法运行 `cl.exe`/`link.exe`）。
- [ ] `Inf2Cat` 对本 INF 的实际接受结果，以及可选 `InfVerif` 检查。
- [ ] GitHub Actions 实际运行（`windows-latest` 上 MSVC/Hostx64\arm64 路径与 NuGet 下载）。
- [ ] 测试签名证书生成、签名、`devcon install` 安装、加载/卸载，以及确认 vendor 驱动未被替换（需在测试机进行，且按约束本次未在 MateBook 上安装/修改任何驱动）。

建议下一步：把当前提交推到 GitHub 触发 `kmd-build`，确认产物 `a690kmd.sys` 的 ARM64 PE 校验通过后，再在测试机按 `kmd/skeleton/README.md` 做测试签名安装验证。
