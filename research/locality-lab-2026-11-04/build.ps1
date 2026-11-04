$ErrorActionPreference = 'Stop'
$compiler = 'C:\msys64\mingw64\bin\g++.exe'
$env:PATH = (Split-Path $compiler) + ';' + $env:PATH
Push-Location $PSScriptRoot
try {
    & $compiler -std=c++17 -O3 -g -fno-tree-vectorize -fno-tree-slp-vectorize -ffp-contract=off -Wall -Wextra -static -pthread locality_bench.cpp -o locality_bench.exe
    if ($LASTEXITCODE -ne 0) { throw 'Benchmark compilation failed' }
} finally {
    Pop-Location
}
