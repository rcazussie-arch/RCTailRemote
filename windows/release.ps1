[CmdletBinding()]
param(
    [ValidateSet('x64')][string]$Architecture='x64',
    [string]$Version='1.4.14',
    [string]$Cache=(Join-Path $env:LOCALAPPDATA 'RCTailRemoteBuild'),
    [string]$OutputDir=(Join-Path (Split-Path $PSScriptRoot -Parent) 'dist'),
    [string]$SignThumbprint=$env:SIGN_THUMBPRINT,
    [switch]$LocalTestSign,
    [string]$SignTimestampServer=$(if ($env:SIGN_TIMESTAMP_SERVER) { $env:SIGN_TIMESTAMP_SERVER } else { 'http://timestamp.sectigo.com' }),
    [switch]$SkipBuild
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent

if ($LocalTestSign -and $SignThumbprint) { throw 'Choose either local test signing or a release certificate.' }
if (!$LocalTestSign -and !$SignThumbprint) {
    throw 'Release signing certificate required. Supply -SignThumbprint or use -LocalTestSign for private testing.'
}
if (!$LocalTestSign) {
    $SignThumbprint = ($SignThumbprint -replace '\s','').ToUpperInvariant()
    if ($SignThumbprint -notmatch '^[A-F0-9]{40}$') { throw 'Invalid certificate thumbprint.' }
    $cert = Get-Item -LiteralPath "Cert:\CurrentUser\My\$SignThumbprint" -ErrorAction Stop
    if (!$cert.HasPrivateKey -or $cert.Subject -eq $cert.Issuer -or
        $cert.NotAfter -le (Get-Date) -or $cert.NotBefore -gt (Get-Date)) {
        throw 'Release builds require a valid CA-issued code signing certificate with a private key.'
    }
    $chain = [Security.Cryptography.X509Certificates.X509Chain]::new()
    try {
        $chain.ChainPolicy.ApplicationPolicy.Add([Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.3')) | Out-Null
        if (!$chain.Build($cert)) { throw 'Code signing certificate chain validation failed.' }
        $issuer = $chain.ChainElements[$chain.ChainElements.Count - 1].Certificate
        if (!(Test-Path -LiteralPath "Cert:\LocalMachine\AuthRoot\$($issuer.Thumbprint)")) {
            throw 'Release signing requires a publicly trusted Windows AuthRoot certificate.'
        }
    } finally { $chain.Dispose() }
    if (!$SignTimestampServer) { throw 'Release signing requires a timestamp server.' }
}
$suffix = if ($LocalTestSign) { '-local-test' } else { '' }

$signToolPath=$null
if ($SignThumbprint -or $LocalTestSign) {
    $cmd=Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        $signToolPath=$cmd.Source
    } else {
        $sdkTool=Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter 'signtool.exe' -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\' } |
            Sort-Object FullName -Descending |
            Select-Object -First 1
        if ($sdkTool) { $signToolPath=$sdkTool.FullName }
    }
    if (-not $signToolPath) {
        throw "SignThumbprint was provided, but signtool.exe was not found in PATH or Windows 10 SDK."
    }
}

function Invoke-CodeSign([string]$FilePath) {
    if ($LocalTestSign) {
        & $signToolPath sign /fd sha256 /f $testPfx /p $testPassword $FilePath
        if ($LASTEXITCODE -ne 0) { throw "Local signing failed for $FilePath" }
        Assert-TestSignature $FilePath $testCert.Thumbprint
        return
    }
    Write-Host "Signing $FilePath..."
    & $signToolPath sign /v /as /fd sha256 /sha1 $SignThumbprint /tr $SignTimestampServer /td sha256 $FilePath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool sign failed for $FilePath (exit $LASTEXITCODE)"
    }
    & $signToolPath verify /pa /all /tw /v $FilePath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool verify failed for $FilePath (exit $LASTEXITCODE)"
    }
}

# A local test certificate is intentionally untrusted. Verify the pinned signer,
# signed content and SHA-256 PE image digest without changing machine trust.
function Assert-TestSignature([string]$FilePath, [string]$Thumbprint) {
    $data = [IO.File]::ReadAllBytes($FilePath)
    $pe = [BitConverter]::ToInt32($data, 60)
    $opt = $pe + 24
    if ([BitConverter]::ToUInt16($data, $opt) -ne 0x20b) { throw 'Expected PE32+.' }
    $checksum = $opt + 64
    $directory = $opt + 112 + 32
    $offset = [BitConverter]::ToInt32($data, $directory)
    $size = [BitConverter]::ToInt32($data, ($directory+4))
    if ($offset -le $directory+8 -or $size -lt 9 -or $offset+$size -ne $data.Length) {
        throw 'Missing or invalid PE certificate table.'
    }
    $cms = [Security.Cryptography.Pkcs.SignedCms]::new()
    $cms.Decode([byte[]]$data[($offset+8)..($data.Length-1)])
    $cms.CheckSignature($true)
    if ($cms.SignerInfos.Count -ne 1 -or $cms.SignerInfos[0].Certificate.Thumbprint -ne $Thumbprint) {
        throw 'Unexpected test signer.'
    }
    $hash = [Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
    try {
        $hash.AppendData($data, 0, $checksum)
        $hash.AppendData($data, ($checksum+4), ($directory-$checksum-4))
        $hash.AppendData($data, ($directory+8), ($offset-$directory-8))
        $digest = $hash.GetHashAndReset()
    } finally { $hash.Dispose() }
    $content = $cms.ContentInfo.Content
    if ($cms.ContentInfo.ContentType.Value -ne '1.3.6.1.4.1.311.2.1.4' -or $content.Length -lt 34 -or
        $content[-34] -ne 4 -or $content[-33] -ne 32 -or
        [BitConverter]::ToString($digest) -ne [BitConverter]::ToString($content, ($content.Length-32))) {
        throw "Signed image digest mismatch for $FilePath"
    }
    Write-Host "Verified local test signature on $([IO.Path]::GetFileName($FilePath))"
}

if ($SkipBuild) {
    $out=Join-Path (Resolve-Path $Cache).Path "build-$Architecture\Release"
} else {
    $buildArgs=@{ Architecture=$Architecture; Version=$Version; Cache=$Cache }
    $out=(& "$PSScriptRoot/build.ps1" @buildArgs | Select-Object -Last 1)
}
$exePath=Join-Path $out 'RCTailRemote.exe'
if (!(Test-Path -LiteralPath $exePath)) {
    throw "Release binaries not found in $out"
}
$expectedVer=($Version -replace '^[vV]','')
if ($expectedVer -match '^(\d+\.\d+\.\d+)') {
    $numericVer=$Matches[1]
    $actualVer=(Get-Item -LiteralPath $exePath).VersionInfo.FileVersion
    if (-not $actualVer -or ($actualVer -ne $numericVer -and -not $actualVer.StartsWith("$numericVer."))) {
        throw "RCTailRemote.exe FileVersion mismatch: expected $numericVer, got '$actualVer'"
    }
}

New-Item -ItemType Directory -Force $OutputDir | Out-Null
$stage=Join-Path ([System.IO.Path]::GetTempPath()) ("RCTailRemote-stage-" + [System.Guid]::NewGuid().ToString('N'))
$bundle=Join-Path $stage 'RCTailRemote'
New-Item -ItemType Directory -Force $bundle | Out-Null
$testCert = $null
$testKey = $null
$testPfx = $null
try {
    if ($LocalTestSign) {
        $testKey = [Security.Cryptography.RSA]::Create(3072)
        $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new(
            'CN=RCTailRemote Local Test Only', $testKey, [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.RSASignaturePadding]::Pkcs1)
        $usages = [Security.Cryptography.OidCollection]::new()
        $null = $usages.Add([Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.3'))
        $request.CertificateExtensions.Add([Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($usages, $true))
        $now = [DateTimeOffset]::UtcNow
        $testCert = $request.CreateSelfSigned($now.AddMinutes(-5), $now.AddDays(7))
        $testPassword = [Convert]::ToBase64String([Security.Cryptography.RandomNumberGenerator]::GetBytes(32))
        $testPfx = Join-Path $stage 'local-test.pfx'
        [IO.File]::WriteAllBytes($testPfx, $testCert.Export([Security.Cryptography.X509Certificates.X509ContentType]::Pfx, $testPassword))
    }
    $required=@('RCTailRemote.exe','rctailremote.com')
    foreach($name in $required){
        $src=Join-Path $out $name
        if(!(Test-Path -LiteralPath $src)){ throw "Missing required release file: $src" }
        $dst=Join-Path $bundle $name
        Copy-Item -LiteralPath $src -Destination $dst -Force
        Invoke-CodeSign $dst
    }
    Copy-Item -LiteralPath (Join-Path $out 'Web') -Destination (Join-Path $bundle 'Web') -Recurse -Force
    $stagedIcon180 = Join-Path $bundle 'Web\icon-180.png'
    if (Test-Path -LiteralPath $stagedIcon180) { Remove-Item -LiteralPath $stagedIcon180 -Force }
    # AGPL-3.0 section 13: link remote users to the exact source of this build (macOS: scripts/set-source-link.py).
    $sourcePage = Join-Path $bundle 'Web\index.html'
    $sourceCommit = (& git -C $root rev-parse HEAD) -join ''
    if ($LASTEXITCODE -ne 0 -or $sourceCommit -notmatch '^[0-9a-f]{40}$') { throw 'Release packages must be built from a git checkout so their source link names a commit.' }
    if (& git -C $root status --porcelain) { Write-Warning 'Uncommitted changes are not in the linked commit; do not distribute this build.' }
    $sourceHtml = [IO.File]::ReadAllText($sourcePage)
    $sourceLink = [regex]'(class="sourceLink" href="https://github\.com/[\w.-]+/[\w.-]+)"'
    if ($sourceLink.Matches($sourceHtml).Count -ne 1) { throw "Expected one source link in $sourcePage" }
    [IO.File]::WriteAllText($sourcePage, $sourceLink.Replace($sourceHtml, ('$1/tree/' + $sourceCommit + '"')), (New-Object Text.UTF8Encoding $false))
    $minifyScript = Join-Path $root 'scripts\minify-web.py'
    $pythonExe = $null
    $pythonArgs = @()
    foreach ($cand in @(
        @{ Name = 'py'; Args = @('-3') },
        @{ Name = 'python'; Args = @() },
        @{ Name = 'python3'; Args = @() }
    )) {
        $cmd = Get-Command $cand.Name -ErrorAction SilentlyContinue
        if (-not $cmd) { continue }
        try {
            & $cmd.Source @($cand.Args) -c "import sys; raise SystemExit(0 if sys.version_info[0] == 3 else 1)" 2>$null | Out-Null
            if ($LASTEXITCODE -eq 0) {
                $pythonExe = $cmd.Source
                $pythonArgs = $cand.Args
                break
            }
        } catch {
            continue
        }
    }
    # Without Python 3 the packaging steps fall back to scripts/package-windows.mjs (Node.js + Windows bsdtar).
    $pkgScript = Join-Path $root 'scripts\package-windows.mjs'
    $nodeExe = $null
    if (-not $pythonExe) {
        $nodeCmd = Get-Command node.exe -ErrorAction SilentlyContinue
        if ($nodeCmd -and (Test-Path -LiteralPath $pkgScript)) { $nodeExe = $nodeCmd.Source }
        else { throw "Python 3 or Node.js (with scripts/package-windows.mjs) is required to minify Web assets and package Windows release artifacts." }
    }
    if ($pythonExe) {
        if (Test-Path -LiteralPath $minifyScript) {
            & $pythonExe @pythonArgs $minifyScript (Join-Path $bundle 'Web')
            if ($LASTEXITCODE -ne 0) { throw 'Web asset minification failed' }
        }
    } else {
        & $nodeExe $pkgScript minify (Join-Path $bundle 'Web')
        if ($LASTEXITCODE -ne 0) { throw 'Web asset minification failed' }
    }
    foreach($doc in @('LICENSE','NOTICE.md','THIRD_PARTY_LICENSES.md')){
        $src=Join-Path $root $doc
        if(Test-Path -LiteralPath $src){ Copy-Item -LiteralPath $src -Destination $bundle -Force }
    }
    Copy-Item -LiteralPath (Join-Path $root 'macos\Packaging\Connection-Guide.txt') -Destination $bundle -Force
    $zipPath=Join-Path (Resolve-Path $OutputDir).Path "RCTailRemote-$Version-windows-$Architecture$suffix.zip"
    if(Test-Path -LiteralPath $zipPath){ Remove-Item -LiteralPath $zipPath -Force }
    if ($pythonExe) {
        $zipScript = @'
import os, struct, sys, zipfile, zlib

root, dst = sys.argv[1], sys.argv[2]
base = os.path.dirname(root)
files = [
    (os.path.join(dp, fn), os.path.relpath(os.path.join(dp, fn), base).replace("\\", "/"))
    for dp, _, fs in os.walk(root)
    for fn in sorted(fs)
]

zopfli_raw = None
try:
    import zopfli.zlib as _zz
    zopfli_raw = lambda b: _zz.compress(b, numiterations=5)[2:-4]
except Exception:
    try:
        import zopfli.deflate as _zd
        zopfli_raw = lambda b: _zd.compress(b, numiterations=5)
    except Exception:
        zopfli_raw = None

if zopfli_raw is None:
    with zipfile.ZipFile(dst, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for full, arc in files:
            z.write(full, arc)
else:
    entries = []
    with open(dst, "wb") as out:
        for full, arc in files:
            with open(full, "rb") as f:
                data = f.read()
            zi = zipfile.ZipInfo.from_file(full, arc)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.CRC = zlib.crc32(data) & 0xFFFFFFFF
            zi.file_size = len(data)
            comp = zopfli_raw(data)
            zi.compress_size = len(comp)
            zi.header_offset = out.tell()
            out.write(zi.FileHeader(zip64=False))
            out.write(comp)
            entries.append(zi)
        cd_offset = out.tell()
        for zi in entries:
            fname = zi.filename.encode("utf-8") if zi.flag_bits & 0x800 else zi.filename.encode("cp437")
            dt = zi.date_time
            dosdate = (dt[0] - 1980) << 9 | dt[1] << 5 | dt[2]
            dostime = dt[3] << 11 | dt[4] << 5 | (dt[5] // 2)
            out.write(struct.pack(
                "<4sHHHHHHIIIHHHHHII",
                b"PK\x01\x02", (zi.create_system << 8) | zi.create_version, zi.extract_version,
                zi.flag_bits, zi.compress_type, dostime, dosdate,
                zi.CRC, zi.compress_size, zi.file_size,
                len(fname), len(zi.extra), len(zi.comment),
                0, zi.internal_attr, zi.external_attr, zi.header_offset
            ))
            out.write(fname + zi.extra + zi.comment)
        cd_size = out.tell() - cd_offset
        out.write(struct.pack("<4sHHHHIIH", b"PK\x05\x06", 0, 0, len(entries), len(entries), cd_size, cd_offset, 0))
    with zipfile.ZipFile(dst, "r") as z:
        bad = z.testzip()
        if bad is not None:
            raise RuntimeError(f"ZIP integrity check failed on {bad}")
'@
        & $pythonExe @pythonArgs -c $zipScript $bundle $zipPath
        if ($LASTEXITCODE -ne 0) { throw "Failed to create ZIP archive at $zipPath" }
    } elseif ($nodeExe) {
        & $nodeExe $pkgScript zip $bundle $zipPath
        if ($LASTEXITCODE -ne 0) { throw "Failed to create ZIP archive at $zipPath" }
    } else {
        Compress-Archive -Path $bundle -DestinationPath $zipPath -CompressionLevel Optimal
    }
    Write-Output $zipPath

    $setupSrc=Join-Path $out 'RCTailRemote.Setup.exe'
    if(Test-Path -LiteralPath $setupSrc){
        $setupPath=Join-Path (Resolve-Path $OutputDir).Path "RCTailRemote-$Version-windows-$Architecture$suffix-setup.exe"
        $setupStage=Join-Path $stage 'setup.exe'
        Copy-Item -LiteralPath $setupSrc -Destination $setupStage -Force
        if (-not ('RCTailRemoteResEmbed' -as [type])) {
            Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class RCTailRemoteResEmbed {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr BeginUpdateResourceW(string pFileName, bool bDeleteExistingResources);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr lpType, IntPtr lpName, ushort wLanguage, byte[] lpData, uint cbData);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool EndUpdateResourceW(IntPtr hUpdate, bool fDiscard);
}
"@
        }
        $lzmaPath=Join-Path $stage 'payload.trl1'
        $rawTarPath = Join-Path $stage 'payload.tar'
        if ($pythonExe) {
        $lzmaScript = @'
import hashlib, io, lzma, os, struct, sys, tarfile

bundle_dir, dst_path = sys.argv[1], sys.argv[2]
base_dir = os.path.dirname(bundle_dir)

files = []
for dp, _, fs in os.walk(bundle_dir):
    for fn in fs:
        full = os.path.join(dp, fn)
        arc = os.path.relpath(full, base_dir).replace("\\", "/")
        if len(arc.encode("utf-8")) >= 100:
            raise RuntimeError(f"Staged tar path exceeds ustar 99-byte limit: {arc!r}")
        ext = os.path.splitext(fn)[1].lower()
        is_pe = ext in (".exe", ".com", ".dll")
        files.append((0 if is_pe else 1, ext, arc, full))

files.sort(key=lambda item: (item[0], item[1], item[2]))

tar_buf = io.BytesIO()
with tarfile.open(fileobj=tar_buf, mode="w", format=tarfile.USTAR_FORMAT) as tf:
    for _, _, arc, full in files:
        with open(full, "rb") as f:
            data = f.read()
        ti = tarfile.TarInfo(name=arc)
        ti.size = len(data)
        ti.mode = 0o644
        ti.uid = 0
        ti.gid = 0
        ti.uname = ""
        ti.gname = ""
        ti.mtime = 0
        tf.addfile(ti, io.BytesIO(data))

raw = tar_buf.getvalue()
if not raw or len(raw) > 128 * 1024 * 1024:
    raise RuntimeError(f"Invalid payload.tar size: {len(raw)}")
raw_sha256 = hashlib.sha256(raw).hexdigest()

lc, lp, pb = 3, 0, 1
dict_size = 16 * 1024 * 1024
filters = [
    {"id": lzma.FILTER_X86},
    {"id": lzma.FILTER_LZMA1, "preset": 9 | lzma.PRESET_EXTREME, "lc": lc, "lp": lp, "pb": pb, "dict_size": dict_size},
]
comp = lzma.compress(raw, format=lzma.FORMAT_RAW, filters=filters)
decomp = lzma.decompress(comp, format=lzma.FORMAT_RAW, filters=filters)
if hashlib.sha256(decomp).hexdigest() != raw_sha256 or decomp != raw:
    raise RuntimeError("LZMA1+BCJ round-trip SHA-256 verification failed")

prop = lc + lp * 9 + pb * 45
header = struct.pack("<4sBIQ", b"TRL1", prop, dict_size, len(raw))
with open(dst_path, "wb") as f:
    f.write(header)
    f.write(comp)
'@
        & $pythonExe @pythonArgs -c $lzmaScript $bundle $lzmaPath
        if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $lzmaPath)) {
            throw "Failed to build and compress solid tar payload with BCJ x86 + LZMA1"
        }
        } else {
            & $nodeExe $pkgScript trl1 $bundle $lzmaPath --raw-out $rawTarPath
            if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $lzmaPath)) { throw 'Failed to build and compress solid tar payload with BCJ x86 + LZMA1' }
            $verifier = Join-Path $out 'test_lzma_bcj.exe'
            if (Test-Path -LiteralPath $verifier) {
                & $verifier --verify-trl1 $lzmaPath $rawTarPath
                if ($LASTEXITCODE -ne 0) { throw 'TRL1 payload round-trip verification failed' }
            } else { Write-Warning 'test_lzma_bcj.exe not built (-UnitTests); payload round-trip not verified.' }
        }
        $payloadBytes=[System.IO.File]::ReadAllBytes($lzmaPath)
        $hUpd=[RCTailRemoteResEmbed]::BeginUpdateResourceW($setupStage, $false)
        if ($hUpd -eq [IntPtr]::Zero) {
            throw "BeginUpdateResourceW failed for $setupStage (err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
        }
        $ok=[RCTailRemoteResEmbed]::UpdateResourceW($hUpd, [IntPtr]10, [IntPtr]201, 0, $payloadBytes, [uint32]$payloadBytes.Length)
        if (-not $ok) {
            [void][RCTailRemoteResEmbed]::EndUpdateResourceW($hUpd, $true)
            throw "UpdateResourceW failed for $setupStage (err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
        }
        if (-not [RCTailRemoteResEmbed]::EndUpdateResourceW($hUpd, $false)) {
            throw "EndUpdateResourceW failed for $setupStage (err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
        }
        Invoke-CodeSign $setupStage
        Move-Item -LiteralPath $setupStage -Destination $setupPath -Force
        Write-Output $setupPath
    }

    $binBytes = (Get-Item -LiteralPath (Join-Path $bundle 'RCTailRemote.exe')).Length
    $webBytes = ((Get-ChildItem -LiteralPath (Join-Path $bundle 'Web') -File -Recurse | Measure-Object -Property Length -Sum).Sum)
    if ($null -eq $webBytes) { $webBytes = 0 }
    $installerBytes = if ($setupPath -and (Test-Path -LiteralPath $setupPath)) { (Get-Item -LiteralPath $setupPath).Length } else { 0 }
    $budgetLimit = 500000
    $budgetStatus = if ($installerBytes -lt $budgetLimit) {
        "PASS ($($budgetLimit - $installerBytes) B under 500 KB)"
    } else {
        "FAIL ($($installerBytes - $budgetLimit) B at/over 500 KB)"
    }
    Write-Host "Size ledger (Windows):"
    Write-Host ("  Binary:                {0} B ({1:F1} KB)" -f $binBytes, ($binBytes / 1000.0))
    Write-Host ("  Web assets:            {0} B ({1:F1} KB)" -f $webBytes, ($webBytes / 1000.0))
    Write-Host ("  Installer (setup.exe): {0} B ({1:F1} KB)" -f $installerBytes, ($installerBytes / 1000.0))
    Write-Host ("  Budget (< 500 KB):     {0}" -f $budgetStatus)
    if ($installerBytes -ge $budgetLimit) {
        Write-Host "::warning::Windows setup.exe is $installerBytes bytes (>= $budgetLimit B soft guideline)."
    }
} finally {
    if ($testCert) { $testCert.Dispose() }
    if ($testKey) { $testKey.Dispose() }
    if ($testPfx -and (Test-Path -LiteralPath $testPfx)) { Remove-Item -LiteralPath $testPfx -Force }
    Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
}
