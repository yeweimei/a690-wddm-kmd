<#
.SYNOPSIS
    Lightweight, read-only GPU device inventory for MateBook E Go 2023 (Adreno 690).

.DESCRIPTION
    Prints a text/Markdown inventory to stdout. Writes NO files, copies no driver
    packages, makes no changes to drivers, registry, or Vulkan files.

    Covers: OS/security state, GPU PnP ID and resources, driver/INF versions,
    DriverStore package list, firmware/base files with sizes, UMD/KMD versions,
    and current Vulkan ICD state (Turnip + stock).

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\collect-inventory.ps1
.EXAMPLE
    ssh matebook 'powershell -NoProfile -ExecutionPolicy Bypass -File C:\Users\huawei\collect-inventory.ps1'
#>
[CmdletBinding()]
param(
    [string]$GpuInstanceId = 'ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0'
)

$ErrorActionPreference = 'Continue'

function Section([string]$t) { Write-Output ""; Write-Output "## $t" }

Write-Output "# Device inventory $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss K')"
Write-Output ""
Write-Output "- Host: $env:COMPUTERNAME"
Write-Output ("- OS: {0} {1} ({2})" -f (Get-CimInstance Win32_OperatingSystem).Caption, (Get-CimInstance Win32_OperatingSystem).Version, (Get-CimInstance Win32_OperatingSystem).OSArchitecture)
$sb = 'unknown'; try { $sb = (Confirm-SecureBootUEFI).ToString() } catch { $sb = "error: $($_.Exception.Message)" }
Write-Output "- SecureBoot: $sb"
$ts = ((& bcdedit.exe /enum '{current}' 2>&1 | Out-String) -split "`r?`n" | Where-Object { $_ -match 'testsigning|nointegritychecks' } | Out-String).Trim()
Write-Output "- BCD: $(if ($ts) { $ts -replace '\s+', ' ' } else { '(testsigning not set)' })"

Section 'GPU PnP'
Get-CimInstance Win32_PnPEntity -Filter "PNPClass='Display'" |
    Where-Object { $_.PNPDeviceID -eq $GpuInstanceId } |
    Select-Object Name, PNPDeviceID, Service, Status, Problem | Format-List | Out-String -Width 220
Get-CimInstance Win32_VideoController | Where-Object { $_.PNPDeviceID -eq $GpuInstanceId } |
    Select-Object Name, DriverVersion, DriverDate, InfFilename, InfSection, VideoProcessor,
        CurrentHorizontalResolution, CurrentVerticalResolution, CurrentRefreshRate, MaxRefreshRate | Format-List | Out-String -Width 220
Write-Output '### PnP resources (pnputil)'
& pnputil.exe /enum-devices /instanceid "$GpuInstanceId" /resources 2>&1 | Out-String -Width 220

Section 'DriverStore packages'
Get-ChildItem 'C:\Windows\System32\DriverStore\FileRepository' -Directory -Filter 'qcdx*' -ErrorAction SilentlyContinue |
    ForEach-Object {
        $files = Get-ChildItem -LiteralPath $_.FullName -Recurse -File -ErrorAction SilentlyContinue
        Write-Output ("- {0}  files={1}  totalMB={2:N1}  lastWrite={3}" -f $_.Name, $files.Count, (($files | Measure-Object Length -Sum).Sum / 1MB), $_.LastWriteTime)
    }

Section 'Driver / KMD / UMD versions'
$pkg = Join-Path $env:SystemRoot 'System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc'
foreach ($n in @('qcdxkm8280.sys','libgsluser.dll','libgsluser_ocl26.dll','qcdx11arm64xum.dll','qcdx12arm64xum8280.dll','qcvkarm64xum.dll','qcvkarm64xcompiler.dll')) {
    $p = Join-Path $pkg $n
    if (Test-Path -LiteralPath $p) {
        $f = Get-Item -LiteralPath $p
        Write-Output ("- {0}: size={1} version={2} modified={3:o}" -f $n, $f.Length, $f.VersionInfo.FileVersion, $f.LastWriteTime)
    }
}

Section 'Firmware / base files'
foreach ($p in @(
    (Join-Path $pkg 'qcdxkmbase8280.bin'),
    (Join-Path $pkg 'qcdxkmbase8280_54.bin'),
    (Join-Path $pkg 'qcdxkmbase8280_75.bin'),
    (Join-Path $pkg 'qcdxkmsuc8280.mbn'),
    (Join-Path $pkg 'qcvss8280.mbn'),
    (Join-Path $pkg 'qcdxwsaum.img'),
    'C:\Windows\System32\DriverStore\FileRepository\qcdxext_qrd8280.inf_arm64_f0650b625834e609\qcdxkmext8280_QRD.bin'
)) {
    if (Test-Path -LiteralPath $p) {
        $f = Get-Item -LiteralPath $p
        Write-Output ("- {0}  size={1}  modified={2:o}" -f $f.FullName, $f.Length, $f.LastWriteTime)
    }
}

Section 'Vulkan registry / ICD state'
foreach ($sub in 'Drivers','ImplicitLayers','ExplicitLayers') {
    $key = Get-ItemProperty "HKLM:\SOFTWARE\Khronos\Vulkan\$sub" -ErrorAction SilentlyContinue
    Write-Output "[$sub]"
    if ($key) { $key.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } | ForEach-Object { Write-Output ("  {0} = {1}" -f $_.Name, $_.Value) } } else { Write-Output '  (missing)' }
}
$displayKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\0001'
$dk = Get-ItemProperty $displayKey -ErrorAction SilentlyContinue
if ($dk) {
    Write-Output ("- Class key VulkanDriverName: {0}" -f $dk.VulkanDriverName)
    Write-Output ("- Class key OpenCLDriverName: {0}" -f $dk.OpenCLDriverName)
}
foreach ($d in @('C:\Program Files\Turnip\vulkan','C:\Windows\System32\qcom_vk_stock','C:\qcvk')) {
    Write-Output "# $d"
    Get-ChildItem -LiteralPath $d -File -ErrorAction SilentlyContinue |
        Sort-Object Name | ForEach-Object { Write-Output ("  {0}  size={1}  modified={2:o}" -f $_.Name, $_.Length, $_.LastWriteTime) }
}
foreach ($j in @('C:\Program Files\Turnip\vulkan\turnip_icd.json','C:\Windows\System32\qcom_vk_stock\qcvk_icd_arm64x.json','C:\qcvk\qcvk_icd_arm64x.json')) {
    if (Test-Path -LiteralPath $j) { Write-Output "## $j"; Get-Content -LiteralPath $j -Raw }
}
