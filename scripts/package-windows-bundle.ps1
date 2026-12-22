# Build the Windows release assets so they start on a machine that has never
# seen this checkout.
#
# Windows loads a DLL from the directory containing the executable, then
# System32, the Windows directory, the current directory, and PATH. It does
# not look in a sibling lib directory. Every shipped exe and DLL therefore
# lives in bin/. The set of DLLs is the import closure of those binaries:
# each non-system import must exist in bin/ under the name in the import
# table. GMP is linked into the executables. The VC++ runtime is copied from
# the MSVC redist and is part of the closure. The zip is launched from an empty
# directory with a PATH that contains only the system directories.
# ListSignFiles reports the six chiavdf executables for
# Chia-Network/actions/sign/azure-windows; the VC++ runtime and the FTDI DLLs
# keep their vendor signatures. Package verifies every shipped
# Authenticode signature, requires a timestamp and the expected Chia signer for
# our signed files, and accepts the vendor chain for the remaining DLLs.
#
# BuildInstaller turns the signed bundle and the staged FTDI CDM driver into a
# machine-scope Inno Setup installer. The installer puts all six tools on the
# system PATH and stages ftdibus.inf/ftdiport.inf with pnputil, so one winget
# install covers both software timelords and ASIC hosts. The portable zip
# remains available for users who cannot elevate. The installer actions live in
# windows-installer.ps1; FinalizeInstaller, VerifyInstaller, and TestInstaller
# cover the installer's signature, signed hash/stable alias, and an
# install/reinstall/uninstall smoke test.
#
# EXPECTED_SIGNER_SUBJECT (regex) and EXPECTED_SIGNER_THUMBPRINT optionally pin
# the publisher for our signed files. When both are unset, the subject must
# contain "Chia Network" (the Artifact Signing certificate profile).
# EXPECTED_VENDOR_SUBJECT optionally pins the vendor DLLs; the default accepts
# Microsoft and FTDI signatures.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Assemble', 'ListSignFiles', 'Package', 'BuildInstaller', 'FinalizeInstaller', 'VerifyInstaller', 'TestInstaller')]
    [string]$Action
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot 'windows-pe.ps1')
. (Join-Path $PSScriptRoot 'windows-ftdi-driver.ps1')
. (Join-Path $PSScriptRoot 'windows-installer.ps1')

$RepoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$InstallerScript = Join-Path $RepoRoot 'installer/windows/chiavdf.iss'

$BundleExes = @(
    'vdf_client.exe',
    'vdf_bench.exe',
    'hw_vdf_client.exe',
    'emu_hw_vdf_client.exe',
    'hw_test.exe',
    'emu_hw_test.exe'
)

# Paths under licenses/ in the zip and the install directory.
$BundleLicenses = @(
    'LICENSE',
    'gmp/COPYING.LESSERv3',
    'gcc/COPYING.RUNTIME',
    'mingw-w64/COPYING.MinGW-w64-runtime.txt'
)

$DllSourceDirs = @(
    (Join-Path $RepoRoot 'src/hw/libft4222')
)

# Windows DLLs the loader finds in System32. The VC++ 2015-2022 runtime is
# intentionally absent: a zip that does not carry it fails the closure.
$SystemDllNames = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($name in @(
        'advapi32.dll', 'bcrypt.dll', 'bcryptprimitives.dll', 'cabinet.dll', 'cfgmgr32.dll',
        'combase.dll', 'crypt32.dll', 'cryptbase.dll', 'dbghelp.dll', 'dnsapi.dll',
        'gdi32.dll', 'imagehlp.dll', 'imm32.dll', 'iphlpapi.dll', 'kernel32.dll',
        'kernelbase.dll', 'msvcrt.dll', 'mswsock.dll', 'normaliz.dll', 'nsi.dll',
        'ntdll.dll', 'ole32.dll', 'oleaut32.dll', 'powrprof.dll', 'profapi.dll',
        'psapi.dll', 'rpcrt4.dll', 'sechost.dll', 'secur32.dll', 'setupapi.dll',
        'shell32.dll', 'shlwapi.dll', 'sspicli.dll', 'ucrtbase.dll', 'user32.dll',
        'userenv.dll', 'version.dll', 'winmm.dll', 'wintrust.dll', 'wldap32.dll',
        'ws2_32.dll', 'wsock32.dll'
    )) {
    [void]$SystemDllNames.Add($name)
}

function Require-Text {
    param([Parameter(Mandatory = $true)][string]$Name)
    $value = [Environment]::GetEnvironmentVariable($Name)
    if ([string]::IsNullOrWhiteSpace($value)) {
        throw "$Name is required."
    }
    return $value.Trim()
}

function Require-Flag {
    param([Parameter(Mandatory = $true)][string]$Name)
    $value = [Environment]::GetEnvironmentVariable($Name)
    if ($value -ne 'true' -and $value -ne 'false') {
        throw "$Name must be 'true' or 'false' (got '$value')."
    }
    return $value -eq 'true'
}

function Get-BundlePaths {
    param([Parameter(Mandatory = $true)][string]$Version)
    if ($Version -notmatch '^[A-Za-z0-9][A-Za-z0-9._+-]*$') {
        throw "INSTALLER_VERSION is not safe to use as a directory name: $Version"
    }
    $baseName = "chiavdf-$Version-windows-amd64"
    $distDir = Join-Path $RepoRoot 'dist/windows'
    $bundleRoot = Join-Path $distDir $baseName
    $setupName = "$baseName-setup"
    [pscustomobject]@{
        BaseName         = $baseName
        DistDir          = $distDir
        BundleRoot       = $bundleRoot
        BinDir           = Join-Path $bundleRoot 'bin'
        LicensesDir      = Join-Path $bundleRoot 'licenses'
        AssetPath        = Join-Path $distDir "$baseName.zip"
        WingetAssetPath  = Join-Path $distDir 'chiavdf-win64.zip'
        DriverDir        = Join-Path $RepoRoot 'src/hw/libft4222/driver'
        InstallerScript  = $InstallerScript
        SetupBaseName    = $setupName
        SetupPath        = Join-Path $distDir "$setupName.exe"
        WingetSetupPath  = Join-Path $distDir 'chiavdf-win64-setup.exe'
    }
}

function Test-VcRuntimeName {
    param([Parameter(Mandatory = $true)][string]$Leaf)
    return $Leaf -match '^(?i)(?:vcruntime140|msvcp140|concrt140|vccorlib140)(?:_[0-9a-z]+)*\.dll$'
}

function Test-SystemDllName {
    param([Parameter(Mandatory = $true)][string]$Leaf)
    if (Test-VcRuntimeName $Leaf) {
        return $false
    }
    if ($Leaf -like 'api-ms-win-*' -or $Leaf -like 'ext-ms-*') {
        return $true
    }
    return $SystemDllNames.Contains($Leaf)
}

function Get-DllCandidates {
    $map = [System.Collections.Generic.Dictionary[string, System.IO.FileInfo]]::new(
        [System.StringComparer]::OrdinalIgnoreCase
    )
    foreach ($dir in $DllSourceDirs) {
        if (-not (Test-Path -LiteralPath $dir -PathType Container)) {
            throw "DLL source directory is missing: $dir"
        }
        $dlls = @(Get-ChildItem -LiteralPath $dir -Filter '*.dll' -File)
        if ($dlls.Count -eq 0) {
            throw "DLL source directory contains no DLLs: $dir"
        }
        foreach ($dll in $dlls) {
            Assert-NativeAmd64Dll $dll.FullName | Out-Null
            if ($map.ContainsKey($dll.Name)) {
                throw "Duplicate runtime DLL name: $($dll.Name)"
            }
            $map.Add($dll.Name, $dll)
        }
    }
    return $map
}

function Get-MsvcCrtDirectory {
    $roots = [System.Collections.Generic.List[string]]::new()
    if (-not [string]::IsNullOrWhiteSpace($env:VCToolsRedistDir)) {
        $roots.Add($env:VCToolsRedistDir.Trim())
    }
    $programFilesX86 = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
    if (-not [string]::IsNullOrWhiteSpace($programFilesX86)) {
        $vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
    } else {
        $vswhere = $null
    }
    if ($vswhere -and (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
        $installs = @(& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)
        foreach ($install in $installs) {
            if (-not [string]::IsNullOrWhiteSpace($install)) {
                $roots.Add((Join-Path $install.Trim() 'VC\Redist\MSVC'))
            }
        }
    }
    foreach ($root in $roots) {
        if (-not (Test-Path -LiteralPath $root -PathType Container)) {
            continue
        }
        $match = @(Get-ChildItem -LiteralPath $root -Recurse -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue |
                Where-Object {
                    $_.FullName -match '[\\/]x64[\\/]Microsoft\.VC\d+\.CRT$' -and
                    (Test-Path -LiteralPath (Join-Path $_.FullName 'vcruntime140.dll') -PathType Leaf)
                } |
                Sort-Object FullName -Descending |
                Select-Object -First 1)
        if ($match.Count -eq 1) {
            return $match[0].FullName
        }
    }
    throw 'MSVC x64 CRT redist directory was not found. Refusing to copy the VC++ runtime from System32.'
}

function Find-CrtDll {
    param(
        [Parameter(Mandatory = $true)][string]$CrtDirectory,
        [Parameter(Mandatory = $true)][string]$Leaf
    )
    $match = @(Get-ChildItem -LiteralPath $CrtDirectory -File | Where-Object { $_.Name -eq $Leaf })
    if ($match.Count -ne 1) {
        throw "MSVC redist directory $CrtDirectory does not contain $Leaf. Refusing to take it from System32."
    }
    return $match[0].FullName
}

function Get-RequiredRuntimeDlls {
    param([Parameter(Mandatory = $true)][string[]]$ExePaths)
    $candidates = Get-DllCandidates
    $crtDirectory = Get-MsvcCrtDirectory
    $required = [System.Collections.Generic.List[object]]::new()
    $seen = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    $queue = [System.Collections.Generic.Queue[string]]::new()
    $contributedDirs = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($exe in $ExePaths) {
        if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) {
            throw "Missing expected binary: $exe"
        }
        $queue.Enqueue((Resolve-Path -LiteralPath $exe).Path)
    }

    $scanSiblings = $true
    while ($queue.Count -gt 0 -or $scanSiblings) {
        if ($queue.Count -eq 0) {
            $scanSiblings = $false
            foreach ($candidate in @($candidates.Values)) {
                $dir = [System.IO.Path]::GetDirectoryName($candidate.FullName)
                if ($contributedDirs.Contains($dir) -and $seen.Add($candidate.Name)) {
                    $required.Add([pscustomobject]@{ Name = $candidate.Name; Source = $candidate.FullName })
                    $queue.Enqueue($candidate.FullName)
                    $scanSiblings = $true
                }
            }
            continue
        }

        $image = Assert-NativeAmd64Dll $queue.Dequeue()
        foreach ($import in @($image.Imports)) {
            if ([string]::IsNullOrWhiteSpace($import)) {
                continue
            }
            $leaf = [System.IO.Path]::GetFileName($import)
            if ([string]::IsNullOrWhiteSpace($leaf)) {
                throw "Empty import name in $($image.Path)"
            }
            if ((Test-SystemDllName $leaf) -or -not $seen.Add($leaf)) {
                continue
            }
            if (Test-VcRuntimeName $leaf) {
                $source = Find-CrtDll $crtDirectory $leaf
                Assert-NativeAmd64Dll $source | Out-Null
            } elseif ($candidates.ContainsKey($leaf)) {
                $source = $candidates[$leaf].FullName
                [void]$contributedDirs.Add([System.IO.Path]::GetDirectoryName($source))
            } else {
                throw "$($image.Path) imports $leaf, which is not in the Windows runtime set."
            }
            $required.Add([pscustomobject]@{ Name = $leaf; Source = $source })
            $queue.Enqueue($source)
        }
    }
    return @($required.ToArray())
}

function Get-BuildExePaths {
    return @($BundleExes | ForEach-Object { Join-Path $RepoRoot (Join-Path 'build' $_) })
}

function Assert-BundleRoot {
    param(
        [Parameter(Mandatory = $true)][string]$BundleRoot,
        [Parameter(Mandatory = $true)][string[]]$DllNames
    )
    if (-not (Test-Path -LiteralPath $BundleRoot -PathType Container)) {
        throw "Bundle directory is missing: $BundleRoot"
    }
    $children = @(Get-ChildItem -LiteralPath $BundleRoot -Force)
    $directories = @($children | Where-Object { $_.PSIsContainer })
    $strayFiles = @($children | Where-Object { -not $_.PSIsContainer })
    $directoryNames = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
    foreach ($directory in $directories) { [void]$directoryNames.Add($directory.Name) }
    if ($strayFiles.Count -ne 0 -or $directories.Count -ne 2 -or -not $directoryNames.SetEquals([string[]]@('bin', 'licenses'))) {
        $found = @($children | ForEach-Object { $_.Name } | Sort-Object) -join ', '
        throw "Windows bundle must contain only bin/ and licenses/. Found: $found"
    }
    foreach ($license in $BundleLicenses) {
        if (-not (Test-Path -LiteralPath (Join-Path $BundleRoot "licenses/$license") -PathType Leaf)) {
            throw "Windows bundle is missing licenses/$license"
        }
    }
    $binFiles = @(Get-ChildItem -LiteralPath (Join-Path $BundleRoot 'bin') -Force)
    $nested = @($binFiles | Where-Object { $_.PSIsContainer })
    if ($nested.Count -gt 0) {
        throw "bin/ must be a flat directory. Nested entries: $($nested.Name -join ', ')"
    }
    $actual = @($binFiles | ForEach-Object { $_.Name })
    $expected = @($BundleExes + $DllNames)
    $missing = @($expected | Where-Object { $actual -cnotcontains $_ })
    $extra = @($actual | Where-Object { $expected -cnotcontains $_ })
    if ($actual.Count -ne (@($BundleExes).Count + @($DllNames).Count) -or
        $actual.Count -ne $expected.Count -or
        $missing.Count -gt 0 -or
        $extra.Count -gt 0) {
        $details = @()
        if ($missing.Count -gt 0) { $details += "missing $($missing -join ', ')" }
        if ($extra.Count -gt 0) { $details += "extra $($extra -join ', ')" }
        if ($details.Count -eq 0) { $details += "file count $($actual.Count)" }
        throw "bin/ does not match the shipped set ($($details -join '; '))."
    }
}

function Copy-BundlePayload {
    param(
        [Parameter(Mandatory = $true)][string]$BinDir,
        [Parameter(Mandatory = $true)]$Dlls
    )
    foreach ($exe in $BundleExes) {
        $source = Join-Path $RepoRoot (Join-Path 'build' $exe)
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
            throw "Missing expected binary: $source"
        }
        Copy-Item -LiteralPath $source -Destination (Join-Path $BinDir $exe) -Force
    }
    foreach ($dll in @($Dlls)) {
        Copy-Item -LiteralPath $dll.Source -Destination (Join-Path $BinDir $dll.Name) -Force
    }
}

function Assert-ImportClosure {
    param([Parameter(Mandatory = $true)][string]$BinDir)
    $files = @(Get-ChildItem -LiteralPath $BinDir -File -Force)
    foreach ($file in $files) {
        $image = Assert-NativeAmd64Dll $file.FullName
        foreach ($import in @($image.Imports)) {
            $leaf = [System.IO.Path]::GetFileName($import)
            if ([string]::IsNullOrWhiteSpace($leaf) -or (Test-SystemDllName $leaf)) {
                continue
            }
            $present = @($files | Where-Object { $_.Name -ceq $leaf })
            if ($present.Count -ne 1) {
                throw "$($file.Name) imports $leaf, which is not in bin/ under that name."
            }
        }
    }
}

function Get-ShippedBinaries {
    param([Parameter(Mandatory = $true)][string]$BinDir)
    $binaries = @(Get-ChildItem -LiteralPath $BinDir -File -Force | Sort-Object Name)
    if ($binaries.Count -eq 0) {
        throw "bin/ has no files: $BinDir"
    }
    $unexpected = @($binaries | Where-Object { $_.Extension -notin '.exe', '.dll' } | ForEach-Object { $_.Name })
    if ($unexpected.Count -gt 0) {
        throw "Refusing to sign or publish a non-binary in bin/: $($unexpected -join ', ')"
    }
    return $binaries
}

function Get-BinariesWeSign {
    param([Parameter(Mandatory = $true)][string]$BinDir)
    $paths = [System.Collections.Generic.List[string]]::new()
    foreach ($exe in $BundleExes) {
        $path = Join-Path $BinDir $exe
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "Missing expected binary to sign: $path"
        }
        $paths.Add($path)
    }
    return @($paths.ToArray())
}

function Assert-Authenticode {
    param(
        [string]$BinDir,
        [string]$Path
    )
    if (([string]::IsNullOrWhiteSpace($BinDir) -and [string]::IsNullOrWhiteSpace($Path)) -or
        (-not [string]::IsNullOrWhiteSpace($BinDir) -and -not [string]::IsNullOrWhiteSpace($Path))) {
        throw 'Specify exactly one of -BinDir or -Path.'
    }
    $expectedSubject = [Environment]::GetEnvironmentVariable('EXPECTED_SIGNER_SUBJECT')
    $expectedThumbprint = [Environment]::GetEnvironmentVariable('EXPECTED_SIGNER_THUMBPRINT')
    $expectedVendorSubject = [Environment]::GetEnvironmentVariable('EXPECTED_VENDOR_SUBJECT')
    if ([string]::IsNullOrWhiteSpace($expectedSubject) -and [string]::IsNullOrWhiteSpace($expectedThumbprint)) {
        $expectedSubject = '(?i)Chia ?Network'
    }
    if ([string]::IsNullOrWhiteSpace($expectedVendorSubject)) {
        $expectedVendorSubject = '(?i)Microsoft|FTDI|Future Technology'
    }
    if (-not [string]::IsNullOrWhiteSpace($Path)) {
        if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
            throw "Signed file does not exist: $Path"
        }
        $binaries = @(Get-Item -LiteralPath $Path)
        $signedNames = @([System.IO.Path]::GetFileName($Path))
    } else {
        $binaries = @(Get-ShippedBinaries $BinDir)
        $signedNames = @(Get-BinariesWeSign -BinDir $BinDir | ForEach-Object { [System.IO.Path]::GetFileName($_) })
    }
    foreach ($binary in $binaries) {
        $signature = Get-AuthenticodeSignature -LiteralPath $binary.FullName
        if ($signature.Status -ne [System.Management.Automation.SignatureStatus]::Valid) {
            throw "$($binary.Name) has no valid Authenticode signature: $($signature.StatusMessage)"
        }
        if ($null -eq $signature.SignerCertificate) {
            throw "$($binary.Name) has no signer certificate."
        }
        if ($signedNames -contains $binary.Name) {
            if ($null -eq $signature.TimeStamperCertificate) {
                throw "$($binary.Name) has no timestamp."
            }
            if (-not [string]::IsNullOrWhiteSpace($expectedThumbprint)) {
                $actual = ($signature.SignerCertificate.Thumbprint -replace '\s', '').ToUpperInvariant()
                $wanted = ($expectedThumbprint -replace '\s', '').ToUpperInvariant()
                if ($actual -ne $wanted) {
                    throw "$($binary.Name) signer thumbprint $actual does not match $wanted."
                }
            }
            if (-not [string]::IsNullOrWhiteSpace($expectedSubject) -and
                $signature.SignerCertificate.Subject -notmatch $expectedSubject) {
                throw "$($binary.Name) signer subject '$($signature.SignerCertificate.Subject)' does not match '$expectedSubject'."
            }
        } elseif ($signature.SignerCertificate.Subject -notmatch $expectedVendorSubject) {
            throw "$($binary.Name) vendor signer '$($signature.SignerCertificate.Subject)' does not match '$expectedVendorSubject'."
        }
    }
}

function Get-SystemOnlyPath {
    $systemRoot = [Environment]::GetEnvironmentVariable('SystemRoot')
    if ([string]::IsNullOrWhiteSpace($systemRoot)) {
        throw 'SystemRoot is not set. Refusing to launch shipped binaries with an implicit PATH.'
    }
    $systemRootFull = [System.IO.Path]::GetFullPath($systemRoot)
    $system32 = [System.IO.Path]::GetFullPath((Join-Path $systemRootFull 'System32'))
    if (-not (Test-Path -LiteralPath $system32 -PathType Container)) {
        throw "System32 is missing: $system32"
    }
    return "$system32;$systemRootFull"
}

function Assert-SystemOnlyPath {
    param(
        [Parameter(Mandatory = $true)][string]$PathValue,
        [Parameter(Mandatory = $true)][string[]]$ForbiddenRoots
    )
    $systemOnly = Get-SystemOnlyPath
    if (-not [string]::Equals($PathValue, $systemOnly, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Child PATH is not limited to the system directories. Stored PATH=$PathValue"
    }
    $entries = @($PathValue -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
    if ($entries.Count -ne 2) {
        throw "Launch PATH must contain only System32 and the Windows directory. PATH=$PathValue"
    }
    foreach ($entry in $entries) {
        $full = [System.IO.Path]::GetFullPath($entry)
        foreach ($root in $ForbiddenRoots) {
            if ([string]::IsNullOrWhiteSpace($root) -or -not (Test-Path -LiteralPath $root)) {
                throw "Refusing to launch because a PATH exclusion ($root) is missing."
            }
            $rootFull = [System.IO.Path]::GetFullPath($root).TrimEnd('\')
            $prefix = $rootFull + '\'
            if ($full.Equals($rootFull, [System.StringComparison]::OrdinalIgnoreCase) -or
                $full.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)) {
                throw "Launch PATH includes '$full', which is inside '$rootFull'. A missing DLL would be hidden."
            }
        }
    }
}

function Enable-FailFastLoaderErrors {
    if (-not ('ChiavdfLoaderErrors' -as [type])) {
        Add-Type -Namespace ChiavdfLoaderErrors -Name Native -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll", SetLastError = true)]
public static extern uint SetErrorMode(uint uMode);
'@
    }
    # Missing DLLs must fail the process. A modal loader dialog would hang CI.
    $semFailCriticalErrors = 0x0001
    $semNoGpFaultErrorBox = 0x0002
    $semNoOpenFileErrorBox = 0x8000
    [void][ChiavdfLoaderErrors.Native]::SetErrorMode(
        $semFailCriticalErrors -bor $semNoGpFaultErrorBox -bor $semNoOpenFileErrorBox
    )
}

function Invoke-VersionProbe {
    param(
        [Parameter(Mandatory = $true)][string]$ExePath,
        [Parameter(Mandatory = $true)][string]$WorkDir,
        [Parameter(Mandatory = $true)][string[]]$ForbiddenRoots
    )
    $leaf = [System.IO.Path]::GetFileName($ExePath)
    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $ExePath
    $psi.Arguments = '--version'
    $psi.WorkingDirectory = $WorkDir
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.EnvironmentVariables['Path'] = Get-SystemOnlyPath
    $storedPath = $psi.EnvironmentVariables['Path']
    Assert-SystemOnlyPath -PathValue $storedPath -ForbiddenRoots $ForbiddenRoots

    Write-Host "Launching $leaf --version"
    Write-Host "  exe: $ExePath"
    Write-Host "  cwd: $WorkDir"
    Write-Host "  PATH: $storedPath"

    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $psi
    try {
        if (-not $process.Start()) {
            throw "Failed to start $leaf"
        }
    } catch {
        throw "Failed to start ${leaf}: $($_.Exception.Message)"
    }
    $stdoutTask = $process.StandardOutput.ReadToEndAsync()
    $stderrTask = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(120000)) {
        try { $process.Kill() } catch { }
        throw "$leaf did not exit within 120 seconds. A missing DLL may be waiting on a loader dialog."
    }
    $process.WaitForExit()
    $stdout = $stdoutTask.Result
    $stderr = $stderrTask.Result
    if ($process.ExitCode -ne 0) {
        throw @"
$leaf --version failed with exit code $($process.ExitCode).
stdout:
$stdout
stderr:
$stderr
"@
    }
    if ($stdout -notmatch ('(?m)' + [regex]::Escape($leaf) + ' \S+')) {
        throw @"
$leaf --version exited 0 but did not print a version line.
stdout:
$stdout
stderr:
$stderr
"@
    }
    Write-Host ($stdout.Trim())
}

function New-ProbeDirectory {
    $parent = [Environment]::GetEnvironmentVariable('RUNNER_TEMP')
    if ([string]::IsNullOrWhiteSpace($parent)) {
        $parent = [System.IO.Path]::GetTempPath()
    }
    $dir = Join-Path $parent ('chiavdf-winzip-' + [guid]::NewGuid().ToString('n'))
    New-Item -ItemType Directory -Path $dir | Out-Null
    return (Resolve-Path -LiteralPath $dir).Path
}

function Assert-ZipRoot {
    param(
        [Parameter(Mandatory = $true)][string]$ExtractDir,
        [Parameter(Mandatory = $true)][string]$BaseName
    )
    $top = @(Get-ChildItem -LiteralPath $ExtractDir -Force)
    if ($top.Count -ne 1 -or -not $top[0].PSIsContainer -or $top[0].Name -ne $BaseName) {
        $found = @($top | ForEach-Object { $_.Name }) -join ', '
        throw "Zip root must be exactly $BaseName. Found: $found"
    }
    return $top[0].FullName
}

function Publish-ReleaseAlias {
    param(
        [Parameter(Mandatory = $true)][string]$SourcePath,
        [Parameter(Mandatory = $true)][string]$AliasPath,
        [Parameter(Mandatory = $true)][bool]$IsRelease,
        [Parameter(Mandatory = $true)][string]$Hash,
        [Parameter(Mandatory = $true)][string]$MismatchMessage
    )
    if (-not $IsRelease) {
        Remove-Item -LiteralPath $AliasPath -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath "$AliasPath.sha256" -Force -ErrorAction SilentlyContinue
        return
    }
    Copy-Item -LiteralPath $SourcePath -Destination $AliasPath -Force
    Set-Content -LiteralPath "$AliasPath.sha256" -Value $Hash -NoNewline
    $aliasHash = (Get-FileHash -LiteralPath $AliasPath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($aliasHash -ne $Hash) {
        throw $MismatchMessage
    }
}

function Publish-BundleZip {
    param(
        [Parameter(Mandatory = $true)]$Paths,
        [Parameter(Mandatory = $true)][bool]$IsRelease
    )
    New-Item -ItemType Directory -Force -Path $Paths.DistDir | Out-Null
    if (Test-Path -LiteralPath $Paths.AssetPath) {
        Remove-Item -LiteralPath $Paths.AssetPath -Force
    }
    Push-Location $Paths.DistDir
    try {
        Compress-Archive -Path $Paths.BaseName -DestinationPath "$($Paths.BaseName).zip" -Force
    } finally {
        Pop-Location
    }
    if (-not (Test-Path -LiteralPath $Paths.AssetPath -PathType Leaf)) {
        throw "Windows zip was not created: $($Paths.AssetPath)"
    }
    $hash = (Get-FileHash -LiteralPath $Paths.AssetPath -Algorithm SHA256).Hash.ToLowerInvariant()
    Set-Content -LiteralPath "$($Paths.AssetPath).sha256" -Value $hash -NoNewline
    Publish-ReleaseAlias -SourcePath $Paths.AssetPath -AliasPath $Paths.WingetAssetPath `
        -IsRelease $IsRelease -Hash $hash `
        -MismatchMessage 'chiavdf-win64.zip does not match the versioned Windows zip.'
}

function Invoke-ExtractedZip {
    param(
        [Parameter(Mandatory = $true)]$Paths,
        [Parameter(Mandatory = $true)][string[]]$DllNames,
        [Parameter(Mandatory = $true)][bool]$RequireSignatures
    )
    $tempRoot = New-ProbeDirectory
    try {
        $extractDir = Join-Path $tempRoot 'extract'
        $workDir = Join-Path $tempRoot 'cwd'
        New-Item -ItemType Directory -Path $extractDir, $workDir | Out-Null
        Expand-Archive -LiteralPath $Paths.AssetPath -DestinationPath $extractDir
        $bundleRoot = Assert-ZipRoot -ExtractDir $extractDir -BaseName $Paths.BaseName
        Assert-BundleRoot -BundleRoot $bundleRoot -DllNames $DllNames
        $binDir = Join-Path $bundleRoot 'bin'
        Assert-ImportClosure -BinDir $binDir
        if ($RequireSignatures) {
            Assert-Authenticode -BinDir $binDir
        }
        Enable-FailFastLoaderErrors
        $forbidden = @(
            $RepoRoot, $extractDir, $bundleRoot, $binDir, $workDir, $Paths.BundleRoot, $Paths.DistDir
        )
        foreach ($exe in $BundleExes) {
            Invoke-VersionProbe -ExePath (Join-Path $binDir $exe) -WorkDir $workDir -ForbiddenRoots $forbidden
        }
    } finally {
        if (Test-Path -LiteralPath $tempRoot) {
            Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

function Invoke-Assemble {
    $paths = Get-BundlePaths (Require-Text 'INSTALLER_VERSION')
    if (Test-Path -LiteralPath $paths.BundleRoot) {
        Remove-Item -LiteralPath $paths.BundleRoot -Recurse -Force
    }
    New-Item -ItemType Directory -Path $paths.BinDir | Out-Null
    $dlls = @(Get-RequiredRuntimeDlls (Get-BuildExePaths))
    Copy-BundlePayload -BinDir $paths.BinDir -Dlls $dlls
    Copy-Item -LiteralPath (Join-Path $RepoRoot 'licenses') -Destination $paths.LicensesDir -Recurse
    Copy-Item -LiteralPath (Join-Path $RepoRoot 'LICENSE') -Destination $paths.LicensesDir
    $dllNames = @($dlls | ForEach-Object { $_.Name })
    Assert-BundleRoot -BundleRoot $paths.BundleRoot -DllNames $dllNames
    Assert-ImportClosure -BinDir $paths.BinDir
    Write-Host "Assembled $($paths.BundleRoot)"
}

function Get-RuntimeDllNames {
    return @((Get-RequiredRuntimeDlls (Get-BuildExePaths)) | ForEach-Object { $_.Name })
}

function Invoke-ListSignFiles {
    $paths = Get-BundlePaths (Require-Text 'INSTALLER_VERSION')
    Assert-BundleRoot -BundleRoot $paths.BundleRoot -DllNames (Get-RuntimeDllNames)
    Assert-ImportClosure -BinDir $paths.BinDir
    return @(Get-BinariesWeSign -BinDir $paths.BinDir)
}

function Invoke-Package {
    $paths = Get-BundlePaths (Require-Text 'INSTALLER_VERSION')
    $dllNames = Get-RuntimeDllNames
    Assert-BundleRoot -BundleRoot $paths.BundleRoot -DllNames $dllNames
    Assert-ImportClosure -BinDir $paths.BinDir
    Publish-BundleZip -Paths $paths -IsRelease (Require-Flag 'IS_RELEASE')
    Invoke-ExtractedZip -Paths $paths -DllNames $dllNames -RequireSignatures (Require-Flag 'REQUIRE_SIGNATURES')
    Write-Host "Verified $($paths.AssetPath)"
}

if ($MyInvocation.InvocationName -ne '.') {
    switch ($Action) {
        'Assemble' { Invoke-Assemble }
        'ListSignFiles' { Invoke-ListSignFiles }
        'Package' { Invoke-Package }
        'BuildInstaller' { Invoke-BuildInstaller }
        'FinalizeInstaller' { Invoke-FinalizeInstaller }
        'VerifyInstaller' { Invoke-VerifyInstaller }
        'TestInstaller' { Invoke-TestInstaller }
    }
}
