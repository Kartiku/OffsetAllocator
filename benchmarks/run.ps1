# Run using PowerShell 7 and clang++ on Windows. CSV goes to stdout.
param(
    [ValidateRange(1, 300)][int]$Samples = 15,
    [ValidateRange(0, 62)][int]$Cpu = 4,
    [ValidateSet(32, 16)][int]$Bits = 32,
    [string[]]$Versions = @('original', 'compact', 'current'),
    [switch]$Memory
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ("oa-bench-" + [guid]::NewGuid().ToString("N")))
$original = '3610a7377088b1e8c8f1525f458c96038a4e6fc0'
$compact = '3781e93826f0a521aae99829af8b377adfe14af9'
# Tree implementation from the preceding local benchmark.
$treeCpp = '051ffe4fc8cc9083b8584907d53d0b3bda40ea51'
$treeHpp = '95d2f7f6de2ef8e7fb0feead03fe997916bd279d'
$allVersions = [ordered]@{
    original = @("${original}:offsetAllocator.cpp", "${original}:offsetAllocator.hpp")
    tree     = @($treeCpp, $treeHpp)
    paged    = @('d31da0269886aff69b4417967eca53e19a140a5e', '293d9834d0994c37a3f17ce88d8634a86221a2f6')
    compact  = @("${compact}:offsetAllocator.cpp", "${compact}:offsetAllocator.hpp")
    current  = @()
}

foreach ($name in $Versions) {
    if (-not $allVersions.Contains($name)) {
        throw "Unknown version '$name'. Valid: $($allVersions.Keys -join ', ')"
    }
}

$driver = if ($Memory) { 'allocatorMemory.cpp' } else { 'allocatorBench.cpp' }
$commonFlags = @('-std=c++20', '-O3', '-march=native', '-DNDEBUG')
if ($Bits -eq 16) {
    $commonFlags += '-DUSE_16_BIT_NODE_INDICES'
}

$names = @($Versions)
foreach ($name in $names) {
    $dir = New-Item -ItemType Directory -Path (Join-Path $build $name)
    $index = 0
    foreach ($file in 'offsetAllocator.cpp', 'offsetAllocator.hpp') {
        $dest = Join-Path $dir $file
        $snapshot = Join-Path $PSScriptRoot "snapshots/$name/$file"
        if ($name -eq 'current') {
            Copy-Item -LiteralPath (Join-Path $root $file) -Destination $dest
        } elseif (Test-Path -LiteralPath $snapshot) {
            Copy-Item -LiteralPath $snapshot -Destination $dest
        } else {
            git -C $root cat-file blob $allVersions[$name][$index] | Set-Content -LiteralPath $dest -Encoding utf8NoBOM
            if ($LASTEXITCODE -ne 0) { throw "Cannot read $name $file" }
        }
        ++$index
    }
    $flags = @($commonFlags)
    if ($name -eq 'original' -and $Bits -eq 16) {
        $flags += '-Wno-narrowing'
        $flags += '-Wno-constant-conversion'
    }
    & clang++ @flags "-I$dir" "$dir/offsetAllocator.cpp" "$PSScriptRoot/$driver" -o "$dir/bench.exe"
    if ($LASTEXITCODE -ne 0) { throw "Build failed for $name" }
}

$process = Get-Process -Id $PID
$originalAffinity = $process.ProcessorAffinity
try {
    if ($Memory) {
        'version,scenario,pool_bytes,node_slots,heap_bytes,object_bytes,total_bytes,heap_allocs'
        foreach ($name in $names) {
            $lines = if ($name -eq 'original') {
                & "$build/$name/bench.exe"
            } else {
                & "$build/$name/bench.exe" exact
            }
            if ($LASTEXITCODE -ne 0) { throw "Measurement failed for $name" }
            foreach ($line in $lines) { "$name,$line" }
        }
        return
    }
    # Child processes inherit this mask. Rotate launch order every round.
    $process.ProcessorAffinity = [IntPtr]([long]1 -shl $Cpu)
    'sample,version,scenario,operation,operations,ns_per_op'
    for ($round = 0; $round -le $Samples; ++$round) {
        for ($i = 0; $i -lt $names.Count; ++$i) {
            $name = $names[($i + $round) % $names.Count]
            $lines = if ($name -eq 'original') {
                & "$build/$name/bench.exe" $Cpu
            } else {
                & "$build/$name/bench.exe" $Cpu exact
            }
            if ($LASTEXITCODE -ne 0) { throw "Benchmark failed for $name" }
            if ($round -gt 0) {
                foreach ($line in $lines) { "$round,$name,$line" }
            }
        }
    }
} finally {
    $process.ProcessorAffinity = $originalAffinity
    foreach ($name in $names) {
        $dir = Join-Path $build $name
        if (Test-Path -LiteralPath $dir) {
            Remove-Item -Recurse -Force -LiteralPath $dir
        }
    }
    if (Test-Path -LiteralPath $build.FullName) {
        Remove-Item -Recurse -Force -LiteralPath $build.FullName
    }
}
