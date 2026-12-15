<#
.SYNOPSIS
    Read-only device asset backup for HUAWEI MateBook E Go 2023 (SC8280XP / Adreno 690).

.DESCRIPTION
    Collects, WITHOUT modifying the system:
      * GPU PnP/ACPI resources, driver binding and versions
      * DriverStore packages matching qcdx8280* (plus qcdxext_qrd8280* dependency)
      * Registry exports (Display class, QCDX service, Khronos Vulkan, PnP enum key)
      * Vulkan ICD configuration and file hashes (Turnip / stock Qualcomm ICD)
      * Secure Boot / testsigning / WinRE / restore-point state

    Files larger than -MaxCopyBytes (default 20 MB) are hashed and recorded in the
    manifest but NOT copied.

    The script only writes under -OutputDir. It never installs/removes drivers,
    changes registry values, or modifies Vulkan files. Run elevated (Administrator)
    so DriverStore files can be read and reg.exe exports work.

.PARAMETER OutputDir
    Base output directory. A timestamped subfolder `matebook-<yyyyMMdd-HHmmss>` is created.
    Defaults to repo `device-dump/` when the script sits in tools/device/, else
    `%USERPROFILE%\a690-device-backup`.

.PARAMETER MaxCopyBytes
    Files larger than this are recorded (path/size/SHA256) but not copied. Default 20 MB.

.PARAMETER GpuInstanceId
    PnP instance ID of the Adreno GPU.

.PARAMETER DriverStorePatterns
    DriverStore FileRepository directory name patterns to back up.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\backup-device.ps1
.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\backup-device.ps1 -OutputDir D:\device-dump
#>
[CmdletBinding()]
param(
    [string]$OutputDir = '',
    [long]$MaxCopyBytes = 20MB,
    [string]$GpuInstanceId = 'ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0',
    [string[]]$DriverStorePatterns = @('qcdx8280*', 'qcdxext_qrd8280*')
)

$ErrorActionPreference = 'Continue'
$script:ToolVersion = '1.0'

# ---------------------------------------------------------------- helpers
function Ensure-Dir([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -ItemType Directory -Path $Path -Force | Out-Null
    }
}

function Write-Utf8([string]$Path, [string]$Text) {
    $dir = Split-Path -Parent $Path
    if ($dir) { Ensure-Dir $dir }
    # UTF8 without BOM works in PS 5.1 via .NET
    [System.IO.File]::WriteAllText($Path, $Text, (New-Object System.Text.UTF8Encoding($false)))
}

function Get-Sha256OrEmpty([string]$Path) {
    try { return (Get-FileHash -Algorithm SHA256 -LiteralPath $Path -ErrorAction Stop).Hash.ToLower() }
    catch { return '' }
}

function Get-FileVer([string]$Path) {
    try { return [System.Diagnostics.FileVersionInfo]::GetVersionInfo($Path).FileVersion }
    catch { return '' }
}

function Export-RegKey([string]$Key, [string]$OutFile) {
    $dir = Split-Path -Parent $OutFile
    if ($dir) { Ensure-Dir $dir }
    $out = & reg.exe export $Key $OutFile /y 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        Write-Utf8 ($OutFile + '.error.txt') ("reg export failed for $Key`n$out")
        Write-Warning "reg export failed: $Key"
    }
}

function Is-Admin {
    try {
        $id = [Security.Principal.WindowsIdentity]::GetCurrent()
        $p = New-Object Security.Principal.WindowsPrincipal($id)
        return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch { return $false }
}

# ---------------------------------------------------------------- setup
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $repoDump = Join-Path $PSScriptRoot '..\..\device-dump'
    if (Test-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\device-dump')) {
        $OutputDir = (Resolve-Path $repoDump).Path
    } else {
        $OutputDir = Join-Path $env:USERPROFILE 'a690-device-backup'
    }
}
Ensure-Dir $OutputDir

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$root  = Join-Path $OutputDir ("matebook-$stamp")
Ensure-Dir $root
foreach ($sub in 'host','pnp','registry','driverstore','vulkan') {
    Ensure-Dir (Join-Path $root $sub)
}

$admin = Is-Admin
if (-not $admin) {
    Write-Warning 'Not running as Administrator: DriverStore reads and reg exports may fail; results will be partial.'
}

Write-Host "[*] Backup root: $root"
Write-Host "[*] Max copy size: $MaxCopyBytes bytes; admin=$admin"

# ---------------------------------------------------------------- 1. host / security state
$os = Get-CimInstance Win32_OperatingSystem
$cs = Get-CimInstance Win32_ComputerSystem
$secureBoot = 'unknown'
try { $secureBoot = (Confirm-SecureBootUEFI).ToString() } catch { $secureBoot = "error: $($_.Exception.Message)" }

$bcd = (& bcdedit.exe /enum '{current}' 2>&1 | Out-String)
$reagent = (& reagentc.exe /info 2>&1 | Out-String)
$restorePoints = ''
try {
    $rp = Get-ComputerRestorePoint -ErrorAction Stop
    if ($rp) { $restorePoints = ($rp | Format-Table -AutoSize | Out-String -Width 200) } else { $restorePoints = '(no restore points)' }
} catch { $restorePoints = "(Get-ComputerRestorePoint failed: $($_.Exception.Message))" }

$disks = ''
try {
    $disks = (Get-PSDrive -PSProvider FileSystem | Select-Object Name,
        @{n='UsedGB';e={[math]::Round($_.Used/1GB,2)}},
        @{n='FreeGB';e={[math]::Round($_.Free/1GB,2)}}, Root | Format-Table -AutoSize | Out-String -Width 160)
} catch {}

$hostInfo = @"
Hostname           : $env:COMPUTERNAME
User               : $env:USERNAME
Collected          : $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss K')
Tool               : backup-device.ps1 v$ToolVersion
Admin              : $admin
PowerShell         : $($PSVersionTable.PSVersion)
OS                 : $($os.Caption)
Version            : $($os.Version) (Build $($os.BuildNumber))
Architecture       : $($os.OSArchitecture)
SystemManufacturer : $($cs.Manufacturer)
SystemModel        : $($cs.Model)
SecureBoot         : $secureBoot
---- bcdedit /enum {current} ----
$bcd
---- reagentc /info ----
$reagent
---- System Restore points ----
$restorePoints
---- Disks ----
$disks
"@
Write-Utf8 (Join-Path $root 'host\host-info.txt') $hostInfo
Write-Utf8 (Join-Path $root 'host\bcd.txt') $bcd
Write-Utf8 (Join-Path $root 'host\reagentc.txt') $reagent

try {
    $pnputilDrivers = (& pnputil.exe /enum-drivers 2>&1 | Out-String)
    Write-Utf8 (Join-Path $root 'host\pnputil-enum-drivers.txt') $pnputilDrivers
} catch {}

# ---------------------------------------------------------------- 2. PnP / ACPI resources
$sections = New-Object System.Collections.Generic.List[string]
$sections.Add('==== Win32_PnPEntity (Display) ====')
$sections.Add((Get-CimInstance Win32_PnPEntity -Filter "PNPClass='Display'" -ErrorAction SilentlyContinue | Format-List * | Out-String -Width 220))
$sections.Add('==== Win32_VideoController ====')
$sections.Add((Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | Format-List * | Out-String -Width 220))
$sections.Add('==== Win32_PnPSignedDriver (GPU) ====')
$sections.Add((Get-CimInstance Win32_PnPSignedDriver -ErrorAction SilentlyContinue |
    Where-Object { $_.DeviceID -eq $GpuInstanceId } | Format-List * | Out-String -Width 220))
$sections.Add('==== Get-PnpDeviceProperty (all) ====')
$devProps = $null
try {
    $devProps = Get-PnpDeviceProperty -InstanceId $GpuInstanceId -ErrorAction Stop
    foreach ($p in $devProps) {
        $val = ''
        try { $val = ($p.Data -join ',') } catch { $val = [string]$p.Data }
        $sections.Add(("{0} = {1}" -f $p.KeyName, $val))
    }
} catch { $sections.Add("Get-PnpDeviceProperty failed: $($_.Exception.Message)") }
$sections.Add('==== pnputil /enum-devices /resources ====')
$sections.Add((& pnputil.exe /enum-devices /instanceid "$GpuInstanceId" /resources 2>&1 | Out-String))
$sections.Add('==== pnputil /enum-devices ====')
$sections.Add((& pnputil.exe /enum-devices /instanceid "$GpuInstanceId" 2>&1 | Out-String))
$sections.Add('==== Win32_PnPAllocatedResource (GPU) ====')
try {
    $alloc = Get-CimInstance Win32_PnPAllocatedResource -ErrorAction SilentlyContinue |
        Where-Object { $_.Dependent.DeviceID -eq $GpuInstanceId }
    if ($alloc) {
        foreach ($a in $alloc) { $sections.Add(($a.Antecedent | Out-String).Trim()) }
    } else { $sections.Add('(none via CIM filter)') }
} catch { $sections.Add("Win32_PnPAllocatedResource failed: $($_.Exception.Message)") }
Write-Utf8 (Join-Path $root 'pnp\gpu-pnp.txt') ($sections -join "`r`n")

Export-RegKey "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0" (Join-Path $root 'pnp\gpu-enum.reg')

# ---------------------------------------------------------------- 3. Registry exports
Export-RegKey 'HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}' (Join-Path $root 'registry\display-class.reg')
Export-RegKey 'HKLM\SYSTEM\CurrentControlSet\Services\QCDX' (Join-Path $root 'registry\qcdx-service.reg')
Export-RegKey 'HKLM\SOFTWARE\Khronos\Vulkan' (Join-Path $root 'registry\vulkan-khronos.reg')

$vkState = New-Object System.Collections.Generic.List[string]
$vkState.Add('==== HKLM\SOFTWARE\Khronos\Vulkan ====')
foreach ($sub in 'Drivers','ImplicitLayers','ExplicitLayers') {
    $p = Get-ItemProperty "HKLM:\SOFTWARE\Khronos\Vulkan\$sub" -ErrorAction SilentlyContinue
    $vkState.Add("[$sub]")
    if ($p) {
        $p.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } |
            Sort-Object Name | ForEach-Object { $vkState.Add(("{0} = {1}" -f $_.Name, $_.Value)) }
    } else { $vkState.Add('(key missing)') }
}
Write-Utf8 (Join-Path $root 'registry\vulkan-khronos-state.txt') ($vkState -join "`r`n")

# ---------------------------------------------------------------- 4. DriverStore packages
$repo = Join-Path $env:SystemRoot 'System32\DriverStore\FileRepository'
$manifestRows = New-Object System.Collections.Generic.List[object]
$pkgSummaries = New-Object System.Collections.Generic.List[object]

$packages = @()
foreach ($pat in $DriverStorePatterns) {
    $packages += Get-ChildItem -LiteralPath $repo -Directory -Filter $pat -ErrorAction SilentlyContinue
}
$packages = $packages | Sort-Object FullName -Unique

foreach ($pkg in $packages) {
    $pkgName = $pkg.Name
    $pkgRoot = Join-Path $root ("driverstore\$pkgName")
    Ensure-Dir $pkgRoot
    $files = Get-ChildItem -LiteralPath $pkg.FullName -Recurse -File -ErrorAction SilentlyContinue
    $copiedCount = 0; $copiedBytes = 0; $largeCount = 0
    foreach ($f in $files) {
        $rel = $f.FullName.Substring($pkg.FullName.Length).TrimStart('\')
        $sha = Get-Sha256OrEmpty $f.FullName
        $copied = $false
        $note = ''
        if ($f.Length -gt $MaxCopyBytes) {
            $note = 'hash-only (>MaxCopyBytes)'
            $largeCount++
        } else {
            $dest = Join-Path $pkgRoot $rel
            $destDir = Split-Path -Parent $dest
            if ($destDir) { Ensure-Dir $destDir }
            try {
                Copy-Item -LiteralPath $f.FullName -Destination $dest -Force -ErrorAction Stop
                $copied = $true
                $copiedCount++
                $copiedBytes += $f.Length
            } catch {
                $note = "copy failed: $($_.Exception.Message)"
            }
        }
        $manifestRows.Add([pscustomobject]@{
            package         = $pkgName
            relative_path   = $rel
            source_path     = $f.FullName
            size_bytes      = $f.Length
            last_write_time = $f.LastWriteTime.ToString('o')
            file_version    = Get-FileVer $f.FullName
            sha256          = $sha
            copied          = $copied
            note            = $note
        })
    }
    $pkgSummaries.Add([pscustomobject]@{
        package      = $pkgName
        path         = $pkg.FullName
        files        = $files.Count
        total_bytes  = ($files | Measure-Object Length -Sum).Sum
        copied_files = $copiedCount
        copied_bytes = $copiedBytes
        large_files  = $largeCount
    })
    Write-Host ("[*] {0}: {1} files, copied {2}, large(hash-only) {3}" -f $pkgName, $files.Count, $copiedCount, $largeCount)
}

$filesCsv = Join-Path $root 'driverstore-files.csv'
$manifestRows | Export-Csv -LiteralPath $filesCsv -NoTypeInformation -Encoding UTF8
$pkgCsv = Join-Path $root 'driverstore-packages.csv'
$pkgSummaries | Export-Csv -LiteralPath $pkgCsv -NoTypeInformation -Encoding UTF8

# ---------------------------------------------------------------- 5. Vulkan / Turnip state
$vkFiles = New-Object System.Collections.Generic.List[object]

function Add-VkFile {
    param([string]$SourcePath, [string]$RelDest, [bool]$CopyAllowed)
    if (-not (Test-Path -LiteralPath $SourcePath)) { return }
    $f = Get-Item -LiteralPath $SourcePath -ErrorAction SilentlyContinue
    if (-not $f -or $f.PSIsContainer) { return }
    $copied = $false
    $note = ''
    if (-not $CopyAllowed) {
        $note = 'hash-only (no copy requested)'
    } elseif ($f.Length -gt $MaxCopyBytes) {
        $note = 'hash-only (>MaxCopyBytes)'
    } else {
        $dest = Join-Path $root (Join-Path 'vulkan' $RelDest)
        $destDir = Split-Path -Parent $dest
        if ($destDir) { Ensure-Dir $destDir }
        try { Copy-Item -LiteralPath $f.FullName -Destination $dest -Force -ErrorAction Stop; $copied = $true }
        catch { $note = "copy failed: $($_.Exception.Message)" }
    }
    $vkFiles.Add([pscustomobject]@{
        source_path = $f.FullName
        saved_as    = if ($copied) { "vulkan\$RelDest" } else { '' }
        size_bytes  = $f.Length
        last_write_time = $f.LastWriteTime.ToString('o')
        file_version = Get-FileVer $f.FullName
        sha256      = Get-Sha256OrEmpty $f.FullName
        copied      = $copied
        note        = $note
    })
}

# Turnip install tree (vulkan subfolder fully; other dirs only hash)
$turnipRoot = 'C:\Program Files\Turnip'
if (Test-Path -LiteralPath $turnipRoot) {
    Get-ChildItem -LiteralPath $turnipRoot -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object {
        $rel = $_.FullName.Substring($turnipRoot.Length).TrimStart('\')
        $isVulkanSub = $rel -like 'vulkan\*'
        Add-VkFile -SourcePath $_.FullName -RelDest ("turnip\" + $rel) -CopyAllowed $isVulkanSub
    }
}

# Stock / alternate Qualcomm Vulkan ICD files (hash; copy small config files)
$extraDirs = @(
    'C:\Windows\System32\qcom_vk_stock',
    'C:\qcvk'
)
foreach ($d in $extraDirs) {
    if (Test-Path -LiteralPath $d) {
        Get-ChildItem -LiteralPath $d -File -ErrorAction SilentlyContinue | ForEach-Object {
            $prefix = ($d -replace '[:\\]', '_').TrimStart('_')
            $ext = $_.Extension.ToLowerInvariant()
            $copy = ($ext -eq '.json')
            Add-VkFile -SourcePath $_.FullName -RelDest ("icd\" + $prefix + "\" + $_.Name) -CopyAllowed $copy
        }
    }
}

# Vulkan loader / tools in System32 (hash only)
foreach ($p in @(
    (Join-Path $env:SystemRoot 'System32\vulkan-1.dll'),
    (Join-Path $env:SystemRoot 'System32\vulkaninfo.exe')
)) {
    if (Test-Path -LiteralPath $p) {
        Add-VkFile -SourcePath $p -RelDest ('system32\' + (Split-Path -Leaf $p)) -CopyAllowed $false
    }
}

$vkCsv = Join-Path $root 'vulkan-files.csv'
$vkFiles | Export-Csv -LiteralPath $vkCsv -NoTypeInformation -Encoding UTF8

# Text summary of key Vulkan config
$vkSummary = New-Object System.Collections.Generic.List[string]
foreach ($j in @(
    'C:\Program Files\Turnip\vulkan\turnip_icd.json',
    'C:\Windows\System32\qcom_vk_stock\qcvk_icd_arm64x.json',
    'C:\qcvk\qcvk_icd_arm64x.json'
)) {
    if (Test-Path -LiteralPath $j) {
        $vkSummary.Add("---- $j ----")
        $vkSummary.Add((Get-Content -LiteralPath $j -Raw -ErrorAction SilentlyContinue))
    }
}
Write-Utf8 (Join-Path $root 'vulkan\icd-json-dump.txt') ($vkSummary -join "`r`n")

# ---------------------------------------------------------------- 6. Manifest
$manifest = [pscustomobject]@{
    tool              = "backup-device.ps1 v$ToolVersion"
    collected_at      = (Get-Date).ToString('o')
    computer          = $env:COMPUTERNAME
    os                = "$($os.Caption) $($os.Version) $($os.OSArchitecture)"
    secure_boot       = $secureBoot
    admin             = $admin
    gpu_instance_id   = $GpuInstanceId
    max_copy_bytes    = $MaxCopyBytes
    output_root       = $root
    driverstore_packages = $pkgSummaries
    driverstore_total_files = $manifestRows.Count
    driverstore_copied_files = ($manifestRows | Where-Object { $_.copied }).Count
    driverstore_copied_bytes = ($manifestRows | Where-Object { $_.copied } | Measure-Object size_bytes -Sum).Sum
    driverstore_large_files = @($manifestRows | Where-Object { -not $_.copied } | Select-Object package, relative_path, source_path, size_bytes, sha256, note)
    vulkan_files      = $vkFiles
    files             = [pscustomobject]@{
        driverstore_csv = 'driverstore-files.csv'
        packages_csv    = 'driverstore-packages.csv'
        vulkan_csv      = 'vulkan-files.csv'
        pnp             = 'pnp\gpu-pnp.txt'
        pnp_reg         = 'pnp\gpu-enum.reg'
        registry        = @('registry\display-class.reg','registry\qcdx-service.reg','registry\vulkan-khronos.reg','registry\vulkan-khronos-state.txt')
        host            = @('host\host-info.txt','host\bcd.txt','host\reagentc.txt','host\pnputil-enum-drivers.txt')
    }
}
$manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $root 'manifest.json') -Encoding UTF8

# ---------------------------------------------------------------- 7. Integrity self-check
$checks = New-Object System.Collections.Generic.List[string]
$checks.Add("backup root: $root")
$checks.Add("driverstore copied files: $(($manifestRows | Where-Object { $_.copied }).Count)")
$checks.Add("driverstore large/hash-only files: $(($manifestRows | Where-Object { -not $_.copied }).Count)")
$checks.Add("vulkan files hashed: $($vkFiles.Count)")
$missing = @()
foreach ($row in $manifestRows) {
    if ($row.copied) {
        $dest = Join-Path $root ("driverstore\{0}\{1}" -f $row.package, $row.relative_path)
        if (-not (Test-Path -LiteralPath $dest)) { $missing += $dest }
    }
}
if ($missing.Count -eq 0) { $checks.Add('copy verification: OK (all copied files present)') }
else { $checks.Add("copy verification: MISSING $($missing.Count) files"); $missing | ForEach-Object { $checks.Add("  $_") } }
Write-Utf8 (Join-Path $root 'backup-check.txt') ($checks -join "`r`n")

Write-Host '[+] Backup complete.'
Write-Host "[+] Manifest: $(Join-Path $root 'manifest.json')"
$checks | ForEach-Object { Write-Host "    $_" }
