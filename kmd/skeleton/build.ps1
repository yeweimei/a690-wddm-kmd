#requires -Version 5.1
<#
.SYNOPSIS
    Build the Phase 0 A690 KMD ARM64 KMDF skeleton with the WDK/SDK NuGet
    packages and the MSVC ARM64 cross compiler.

.DESCRIPTION
    Downloads (unless already present) these public NuGet packages:
      - microsoft.windows.wdk.arm64 / 10.0.26100.6584
      - microsoft.windows.sdk.cpp   / 10.0.26100.6584
    compiles a690kmd.c to a690kmd.sys (ARM64, KMDF 1.35), stamps the INF
    template for arm64 and (optionally) signs and catalogs the package.

    No private credentials are needed for the default unsigned build.
    Use -TestSign to create/reuse a local self-signed test certificate.

.EXAMPLE
    pwsh -File .\kmd\skeleton\build.ps1

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\kmd\skeleton\build.ps1 -TestSign
#>
[CmdletBinding()]
param(
    [string]$OutDir = (Join-Path $PSScriptRoot 'out'),
    [string]$PackagesDir = (Join-Path $PSScriptRoot '.nuget'),
    [string]$WdkVersion = '10.0.26100.6584',
    [string]$KitVersion = '10.0.26100.0',
    [string]$MsvcBin = '',
    [string]$PfxPath = '',
    [string]$PfxPassword = '',
    [switch]$TestSign,
    [switch]$SkipDownload,
    [switch]$SkipCatalog,
    [string]$InfVerifPath = ''
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

function Ensure-NuGetPackage {
    param(
        [Parameter(Mandatory = $true)][string]$Id,
        [Parameter(Mandatory = $true)][string]$Version,
        [Parameter(Mandatory = $true)][string]$RootDir
    )

    $pkgDir = Join-Path $RootDir "$Id.$Version"
    $contentDir = Join-Path $pkgDir 'c'
    if (Test-Path -LiteralPath $contentDir) {
        return $pkgDir
    }
    if ($SkipDownload) {
        throw "NuGet package $Id $Version is not extracted at $pkgDir and -SkipDownload was specified."
    }

    $lowerId = $Id.ToLowerInvariant()
    $url = "https://api.nuget.org/v3-flatcontainer/$lowerId/$Version/$lowerId.$Version.nupkg"
    $nupkg = Join-Path $RootDir "$lowerId.$Version.nupkg"

    New-Item -ItemType Directory -Force -Path $RootDir | Out-Null
    if (Test-Path -LiteralPath $pkgDir) {
        Remove-Item -LiteralPath $pkgDir -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null

    Write-Host "Downloading $url"
    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    } catch {
        # Older/newer runtimes may already have a suitable default.
    }
    Invoke-WebRequest -Uri $url -OutFile $nupkg -UseBasicParsing

    try {
        try {
            Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop
        } catch {
            try {
                Add-Type -AssemblyName System.IO.Compression.ZipFile -ErrorAction Stop
            } catch {
                # PowerShell 7 / .NET already has System.IO.Compression.ZipFile loaded.
            }
        }
        [System.IO.Compression.ZipFile]::ExtractToDirectory($nupkg, $pkgDir)
    } finally {
        if (Test-Path -LiteralPath $nupkg) {
            Remove-Item -LiteralPath $nupkg -Force
        }
    }

    if (-not (Test-Path -LiteralPath $contentDir)) {
        throw "Extracted package $Id $Version does not contain the expected 'c' directory: $pkgDir"
    }
    return $pkgDir
}

function Resolve-MsvcBin {
    param([string]$Preferred)

    if ($Preferred) {
        $cl = Join-Path $Preferred 'cl.exe'
        if (-not (Test-Path -LiteralPath $cl)) {
            throw "cl.exe was not found in -MsvcBin '$Preferred'."
        }
        return (Resolve-Path -LiteralPath $Preferred).Path
    }

    $roots = @(
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\MSVC',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Tools\MSVC',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC',
        'C:\Program Files\Microsoft Visual Studio\2022\Preview\VC\Tools\MSVC',
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC'
    )

    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $found = & $vswhere -all -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.ARM64 -property installationPath 2>$null
        foreach ($installPath in @($found)) {
            if ($installPath -and (Test-Path -LiteralPath $installPath)) {
                $roots += (Join-Path $installPath 'VC\Tools\MSVC')
            }
        }
    }

    foreach ($root in $roots) {
        if (-not (Test-Path -LiteralPath $root)) {
            continue
        }
        $dirs = @(Get-ChildItem -LiteralPath $root -Directory |
            Where-Object { $_.Name -match '^\d+(\.\d+)+$' } |
            Sort-Object -Property @{ Expression = { [version]$_.Name } } -Descending)
        foreach ($dir in $dirs) {
            foreach ($hostArch in @('Hostx64', 'Hostarm64')) {
                $bin = Join-Path $dir.FullName "bin\$hostArch\arm64"
                if (Test-Path -LiteralPath (Join-Path $bin 'cl.exe')) {
                    return $bin
                }
            }
        }
    }

    throw @"
No MSVC ARM64 cross compiler was found (Hostx64\arm64\cl.exe).
Install Visual Studio 2022 Build Tools with:
  Microsoft.VisualStudio.Workload.VCTools
  Microsoft.VisualStudio.Component.VC.Tools.ARM64
or pass -MsvcBin pointing at the ...\VC\Tools\MSVC\<ver>\bin\Hostx64\arm64 directory.
"@
}

if ([string]::IsNullOrWhiteSpace($OutDir)) { throw 'OutDir must not be empty.' }
if ([string]::IsNullOrWhiteSpace($PackagesDir)) { throw 'PackagesDir must not be empty.' }

$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
$PackagesDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($PackagesDir)
$objDir = Join-Path $OutDir 'obj'
$pkgDir = Join-Path $OutDir 'package'

# Optional local test-signing certificate.  Never used by CI.
if ($TestSign -and [string]::IsNullOrWhiteSpace($PfxPath)) {
    $signDir = Join-Path $OutDir 'test-signing'
    $PfxPath = Join-Path $signDir 'a690kmd-test.pfx'
    $cerPath = Join-Path $signDir 'a690kmd-test.cer'
    if ([string]::IsNullOrWhiteSpace($PfxPassword)) {
        $PfxPassword = 'a690kmd-test'
    }
    if (-not (Test-Path -LiteralPath $PfxPath)) {
        Write-Host 'Creating local self-signed test certificate (CN=A690 KMD Test Signing)...'
        New-Item -ItemType Directory -Force -Path $signDir | Out-Null
        $cert = New-SelfSignedCertificate `
            -Type CodeSigningCert `
            -Subject 'CN=A690 KMD Test Signing' `
            -FriendlyName 'A690 KMD Test Signing' `
            -CertStoreLocation 'Cert:\CurrentUser\My' `
            -KeyExportPolicy Exportable `
            -NotAfter (Get-Date).AddYears(2)
        $securePwd = ConvertTo-SecureString -String $PfxPassword -Force -AsPlainText
        Export-PfxCertificate -Cert $cert -FilePath $PfxPath -Password $securePwd | Out-Null
        Export-Certificate -Cert $cert -FilePath $cerPath | Out-Null
        Write-Host "Exported test certificate: $cerPath"
    } else {
        Write-Host "Reusing existing test certificate PFX: $PfxPath"
    }
}

$wdkPkg = Ensure-NuGetPackage -Id 'microsoft.windows.wdk.arm64' -Version $WdkVersion -RootDir $PackagesDir
$sdkPkg = Ensure-NuGetPackage -Id 'microsoft.windows.sdk.cpp' -Version $WdkVersion -RootDir $PackagesDir
$wdk = Join-Path $wdkPkg 'c'
$sdk = Join-Path $sdkPkg 'c'

$wdkInclude = Join-Path $wdk "Include\$KitVersion"
$sdkInclude = Join-Path $sdk "Include\$KitVersion"
$wdkLib = Join-Path $wdk "Lib\$KitVersion\km\ARM64"
$wdfInclude = Join-Path $wdk 'Include\wdf\kmdf\1.35'
$wdfLib = Join-Path $wdk 'Lib\wdf\kmdf\ARM64\1.35'

$requiredPaths = @(
    (Join-Path $wdkInclude 'km'),
    (Join-Path $wdkInclude 'km\crt'),
    (Join-Path $wdkInclude 'shared'),
    (Join-Path $sdkInclude 'shared'),
    $wdfInclude,
    $wdkLib,
    $wdfLib,
    (Join-Path $wdkLib 'ntoskrnl.lib'),
    (Join-Path $wdfLib 'wdfdriverentry.lib'),
    (Join-Path $wdfLib 'wdfldr.lib')
)
foreach ($p in $requiredPaths) {
    if (-not (Test-Path -LiteralPath $p)) {
        throw "Required WDK/SDK path is missing: $p (check WdkVersion/KitVersion)."
    }
}

$msvcBinResolved = Resolve-MsvcBin -Preferred $MsvcBin
$cl = Join-Path $msvcBinResolved 'cl.exe'
$link = Join-Path $msvcBinResolved 'link.exe'
if (-not (Test-Path -LiteralPath $link)) {
    throw "link.exe was not found next to cl.exe in $msvcBinResolved."
}

New-Item -ItemType Directory -Force -Path $objDir, $pkgDir | Out-Null

$defs = @(
    '_ARM64_', 'ARM64', '_WIN64', 'STD_CALL', 'CONDITION_HANDLING=1', 'NT_INST=0',
    'WIN32=100', '_NT1X_=100', 'WINNT=1', '_WIN32_WINNT=0x0A00', 'WINVER=0x0A00',
    'NTDDI_VERSION=0x0A000008', 'POOL_NX_OPTIN=1', '_USE_DECLSPECS_FOR_SAL=1',
    'DXGKDDI_INTERFACE_VERSION=0xF003'
)
$inc = @(
    (Join-Path $wdkInclude 'km'),
    (Join-Path $wdkInclude 'km\crt'),
    (Join-Path $wdkInclude 'shared'),
    (Join-Path $sdkInclude 'shared'),
    $wdfInclude
)

$pdb = Join-Path $OutDir 'a690kmd.pdb'
$clArgs = @(
    '/nologo', '/c', '/kernel', '/Zi', '/W4', '/WX', '/O2', '/Oy-', '/GS-', '/Gy', '/GF',
    '/Zp8', '/Zc:wchar_t-', '/Zc:forScope', '/Zc:inline', '/fp:precise',
    '/wd4146', '/wd4214', '/wd4201', '/wd4324', '/FS'
) + ($defs | ForEach-Object { "/D$_" }) + ($inc | ForEach-Object { "/I$_" })

$sources = @('a690kmd.c', 'a690_smmu.c', 'a690_gmu.c', 'a690_disp.c', 'a690_dpu.c', 'a690_dsi.c')
$objs = @()
foreach ($src in $sources) {
    $name = [IO.Path]::GetFileNameWithoutExtension($src)
    $obj = Join-Path $objDir "$name.obj"
    $objPdb = Join-Path $objDir "$name.pdb"
    Write-Host "Compiling $src with $cl"
    & $cl @clArgs "/Fd$objPdb" "/Fo$obj" (Join-Path $PSScriptRoot $src)
    if ($LASTEXITCODE -ne 0) {
        throw "cl.exe failed on $src with exit code $LASTEXITCODE"
    }
    $objs += $obj
}

$sysPath = Join-Path $pkgDir 'a690kmd.sys'
$linkArgs = @(
    '/nologo', '/DRIVER', '/SUBSYSTEM:NATIVE,10.00', '/ENTRY:DriverEntry',
    '/MACHINE:ARM64', '/NODEFAULTLIB', '/INCREMENTAL:NO', '/RELEASE', '/OPT:REF',
    '/OPT:ICF', '/DEBUG', '/MERGE:_TEXT=.text', '/MERGE:_PAGE=PAGE',
    '/SECTION:INIT,d',
    '/IGNORE:4198,4010,4037,4039,4065,4070,4078,4087,4089,4221,4108,4088,4218,4235',
    "/LIBPATH:$wdkLib", "/LIBPATH:$wdfLib",
    "/OUT:$sysPath", "/PDB:$pdb", "/MAP:$(Join-Path $OutDir 'a690kmd.map')"
) + $objs + @(
    'BufferOverflowFastFailK.lib', 'ntoskrnl.lib', 'hal.lib', 'displib.lib', 'ntstrsafe.lib', 'libcntpr.lib'
)

Write-Host "Linking $sysPath"
& $link @linkArgs
if ($LASTEXITCODE -ne 0) {
    throw "link.exe failed with exit code $LASTEXITCODE"
}
if (-not (Test-Path -LiteralPath $sysPath)) {
    throw "Linker did not produce $sysPath"
}


# ---------------------------------------------------------------------------
# Minimal UMD (a690umd.dll): D3D10/11 user-mode display driver skeleton
# ---------------------------------------------------------------------------
$umdSrc = Join-Path $PSScriptRoot '..\..\umd\minimal\a690umd.c'
$umdRc  = Join-Path $PSScriptRoot '..\..\umd\minimal\a690umd.rc'
$umdObj = Join-Path $objDir 'a690umd.obj'
$umdRes = Join-Path $objDir 'a690umd.res'

$sdkUmLibArm64 = ''
$umdLibCandidates = @()
if (${env:ProgramFiles(x86)}) {
    $umdLibCandidates += (Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\Lib\$KitVersion\um\arm64")
}
if ($env:WindowsSdkDir) {
    $umdLibCandidates += (Join-Path $env:WindowsSdkDir "Lib\$KitVersion\um\arm64")
}
foreach ($cand in $umdLibCandidates) {
    if ($cand -and (Test-Path -LiteralPath (Join-Path $cand 'kernel32.lib'))) { $sdkUmLibArm64 = $cand; break }
}
if (-not $sdkUmLibArm64) {
    throw "Windows SDK um\arm64 import libs (kernel32.lib) not found; need Windows SDK $KitVersion with ARM64 support."
}

$msvcInclude = Join-Path (Split-Path (Split-Path (Split-Path $msvcBinResolved -Parent) -Parent) -Parent) 'include'
$umdInc = @(
    $msvcInclude,
    (Join-Path $wdkInclude 'um'),
    (Join-Path $wdkInclude 'shared'),
    (Join-Path $sdkInclude 'um'),
    (Join-Path $sdkInclude 'shared'),
    (Join-Path $sdkInclude 'ucrt')
)
$umdClArgs = @('/nologo', '/c', '/O2', '/W4', '/GS-', '/GF', '/Gy', '/Zp8', '/Zc:wchar_t-') + ($umdInc | ForEach-Object { "/I$_" })
Write-Host "Compiling a690umd.c with $cl"
& $cl @umdClArgs "/Fo$umdObj" $umdSrc
if ($LASTEXITCODE -ne 0) {
    throw "cl.exe failed on a690umd.c with exit code $LASTEXITCODE"
}

$rcExe = Join-Path $sdk "bin\$KitVersion\x86\rc.exe"
if (-not (Test-Path -LiteralPath $rcExe)) {
    throw "rc.exe was not found: $rcExe"
}
Write-Host "Compiling a690umd.rc"
$rcIncArgs = @(
    "/I$(Join-Path $sdkInclude 'um')",
    "/I$(Join-Path $sdkInclude 'shared')",
    "/I$(Join-Path $wdkInclude 'shared')"
)
& $rcExe /nologo @rcIncArgs /fo $umdRes $umdRc
if ($LASTEXITCODE -ne 0) {
    throw "rc.exe failed on a690umd.rc with exit code $LASTEXITCODE"
}

$umdPath = Join-Path $pkgDir 'a690umd.dll'
$umdLinkArgs = @(
    '/nologo', '/DLL', '/MACHINE:ARM64', '/NODEFAULTLIB', '/ENTRY:DllMain',
    '/OPT:REF', '/INCREMENTAL:NO', "/OUT:$umdPath",
    "/LIBPATH:$sdkUmLibArm64"
)
Write-Host "Linking $umdPath"
& $link @umdLinkArgs $umdObj $umdRes kernel32.lib user32.lib
if ($LASTEXITCODE -ne 0) {
    throw "link.exe failed on a690umd.dll with exit code $LASTEXITCODE"
}
if (-not (Test-Path -LiteralPath $umdPath)) {
    throw "Linker did not produce $umdPath"
}

# Stamp the INF template for ARM64.
$infTemplate = Join-Path $PSScriptRoot 'a690kmd.inf'
$infPath = Join-Path $pkgDir 'a690kmd.inf'
$infText = [IO.File]::ReadAllText($infTemplate)
if (-not $infText.Contains('$ARCH$')) {
    throw "INF template does not contain the `$ARCH`$ placeholder: $infTemplate"
}
$infText = $infText.Replace('$ARCH$', 'arm64')
[IO.File]::WriteAllText($infPath, $infText, [Text.Encoding]::ASCII)

# Optional signing (sys must be signed before the catalog is hashed).
$signtool = ''
if (-not [string]::IsNullOrWhiteSpace($PfxPath)) {
    $PfxPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($PfxPath)
    if (-not (Test-Path -LiteralPath $PfxPath)) {
        throw "PFX file not found: $PfxPath"
    }
    $candidates = @(
        (Join-Path $sdk "bin\$KitVersion\x64\signtool.exe"),
        (Join-Path $sdk "bin\$KitVersion\arm64\signtool.exe")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate) {
            $signtool = $candidate
            break
        }
    }
    if (-not $signtool) {
        throw "signtool.exe was not found in the SDK package ($sdk\bin\$KitVersion)."
    }

    $signArgs = @('sign', '/fd', 'SHA256', '/f', $PfxPath)
    if (-not [string]::IsNullOrWhiteSpace($PfxPassword)) {
        $signArgs += @('/p', $PfxPassword)
    }
    Write-Host "Signing $sysPath"
    & $signtool @signArgs $sysPath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool failed on a690kmd.sys (exit $LASTEXITCODE)"
    }
    Write-Host "Signing $umdPath"
    & $signtool @signArgs $umdPath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool failed on a690umd.dll (exit $LASTEXITCODE)"
    }
}

# InfVerif is optional: the ARM64 WDK package's infverif.exe only runs on an
# ARM64 host.  On x64 hosts pass -InfVerifPath to an x64 infverif.exe if needed.
$isArm64Host = ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') -or ($env:PROCESSOR_ARCHITEW6432 -eq 'ARM64')
$resolvedInfVerif = $InfVerifPath
if (-not $resolvedInfVerif -and $isArm64Host) {
    $autoInfVerif = Join-Path $wdk "tools\$KitVersion\ARM64\infverif.exe"
    if (Test-Path -LiteralPath $autoInfVerif) {
        $resolvedInfVerif = $autoInfVerif
    }
}
if ($resolvedInfVerif) {
    if (-not (Test-Path -LiteralPath $resolvedInfVerif)) {
        throw "InfVerif executable not found: $resolvedInfVerif"
    }
    Write-Host "Running InfVerif on $infPath"
    & $resolvedInfVerif /w $infPath
    if ($LASTEXITCODE -ne 0) {
        throw "InfVerif rejected a690kmd.inf (exit $LASTEXITCODE)"
    }
} else {
    Write-Host 'Skipping InfVerif (ARM64-host tool not available on this host).'
}

if (-not $SkipCatalog) {
    $inf2cat = Join-Path $wdk "bin\$KitVersion\x86\Inf2Cat.exe"
    if (-not (Test-Path -LiteralPath $inf2cat)) {
        throw "Inf2Cat.exe was not found: $inf2cat"
    }
    $catPath = Join-Path $pkgDir 'a690kmd.cat'
    if (Test-Path -LiteralPath $catPath) {
        Remove-Item -LiteralPath $catPath -Force
    }
    Write-Host "Generating catalog in $pkgDir"
    & $inf2cat "/driver:$pkgDir" '/os:10_GE_ARM64' '/uselocaltime'
    if ($LASTEXITCODE -ne 0) {
        throw "Inf2Cat failed with exit code $LASTEXITCODE"
    }
    if (-not (Test-Path -LiteralPath $catPath)) {
        throw "Inf2Cat did not produce $catPath"
    }
    if ($signtool) {
        $signArgs = @('sign', '/fd', 'SHA256', '/f', $PfxPath)
        if (-not [string]::IsNullOrWhiteSpace($PfxPassword)) {
            $signArgs += @('/p', $PfxPassword)
        }
        Write-Host "Signing $catPath"
        & $signtool @signArgs $catPath
        if ($LASTEXITCODE -ne 0) {
            throw "signtool failed on a690kmd.cat (exit $LASTEXITCODE)"
        }
    }
}

Write-Host ''
Write-Host "Build outputs in $pkgDir :"
Get-ChildItem -LiteralPath $pkgDir | ForEach-Object {
    $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
    '{0,-16} {1,9} {2}' -f $_.Name, $_.Length, $hash
}
