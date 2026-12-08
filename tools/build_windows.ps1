param(
    [Parameter(Mandatory)] [string] $LlvmMingw,
    [Parameter(Mandatory)] [string] $Msys,
    [switch] $Test,
    [switch] $Rebuild
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$compiler = Join-Path (Resolve-Path -LiteralPath $LlvmMingw).Path 'bin'
$unix = Join-Path (Resolve-Path -LiteralPath $Msys).Path 'usr\bin'
$savedPath = $env:Path

function Get-EngineSource {
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) { return }
    $revision = & git -C $root rev-parse --verify HEAD 2>$null
    if ($LASTEXITCODE -ne 0) { return }
    $untracked = & git -C $root ls-files --others --exclude-standard -- engine/openbgi
    if ($LASTEXITCODE -ne 0 -or $untracked) { return }
    $changes = & git -C $root diff --no-ext-diff --binary HEAD -- engine/openbgi
    if ($LASTEXITCODE -ne 0) { return }
    return @{ revision = $revision; changes = ($changes -join "`n") }
}

Push-Location (Join-Path $root 'engine\openbgi')
$lock = $null
try {
    $env:Path = "$compiler;$unix;$savedPath"
    $bin = (New-Item -ItemType Directory -Path 'bin' -Force).FullName
    $lock = [IO.File]::Open((Join-Path $bin 'bgi.build.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $source = Get-EngineSource
    $binaryPath = 'bin/bgi.exe'
    $receiptPath = 'bin/bgi.build.json'
    $previous = (Get-Item -LiteralPath $binaryPath -ErrorAction SilentlyContinue).LastWriteTimeUtc
    $make = if ($Rebuild) { 'make -B' } else { 'make' }
    $build = "$make -j8 PLATFORM=win32 CC=i686-w64-mingw32-clang VORBIS=stb PYTHON=python all"
    if ($Test) {
        $checks = @('codec', 'text', 'snd', 'games', 'chaptermenu', 'atomic_save', 'database', 'mobile_viewport', 'keyboard')
        $targets = ($checks | ForEach-Object { "bin/test_$_.exe" }) -join ' '
        $build += (' {0} && for check in {1}; do ./bin/test_$check.exe || exit; done' -f $targets, ($checks -join ' '))
    }
    & (Join-Path $unix 'bash.exe') -c $build
    if ($LASTEXITCODE) { throw 'Windows engine build or test failed.' }
    $binary = Get-Item -LiteralPath $binaryPath
    $receipt = @{
        sha256 = (Get-FileHash -LiteralPath $binaryPath -Algorithm SHA256).Hash.ToLowerInvariant()
        built = $binary.LastWriteTimeUtc.ToString('o')
    }
    $after = Get-EngineSource
    $linked = ($previous -ne $binary.LastWriteTimeUtc)
    if ($linked -and $source -and $after -and $source.revision -ceq $after.revision -and $source.changes -ceq $after.changes) {
        $receipt.revision = $source.revision
        $receipt.dirty = [bool] $source.changes
    }
    if (-not $linked -and (Test-Path -LiteralPath $receiptPath)) { return }
    $receipt | ConvertTo-Json | Set-Content -LiteralPath 'bin/bgi.build.pending' -Encoding UTF8
    Move-Item -LiteralPath 'bin/bgi.build.pending' -Destination $receiptPath -Force
} finally {
    if ($lock) { $lock.Dispose() }
    Pop-Location
    $env:Path = $savedPath
}
