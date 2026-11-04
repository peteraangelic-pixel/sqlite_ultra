param([string]$OutputFile = (Join-Path $PSScriptRoot 'assembly-audit.txt'))
$ErrorActionPreference = 'Stop'
$env:PATH = 'C:\msys64\mingw64\bin;' + $env:PATH
$lines = & 'C:\msys64\mingw64\bin\objdump.exe' -d -C (Join-Path $PSScriptRoot 'locality_bench.exe')
if ($LASTEXITCODE -ne 0) { throw 'Disassembly failed' }
$bodies = @{}
$name = ''
foreach ($line in $lines) {
    if ($line -match '^[0-9a-f]+ <(.+)>:$') {
        $name = $Matches[1]
        if ($name -match '^double calc') { $bodies[$name] = [System.Collections.Generic.List[string]]::new() }
    } elseif ($bodies.ContainsKey($name)) { $bodies[$name].Add($line) }
}
$report = [System.Collections.Generic.List[string]]::new()
$report.Add('Explicit-instruction audit; build disables loop/SLP auto-vectorization and FMA contraction.')
foreach ($entry in ($bodies.GetEnumerator() | Sort-Object Name)) {
    $report.Add('')
    $report.Add($entry.Key)
    $hits = @($entry.Value | Select-String -Pattern '\b(v?paddd|v?pslld|v?psrld|v?addps|v?mulps|v?addpd|v?mulpd|addss|mulss|addsd|mulsd|emms)\b')
    foreach ($hit in ($hits | Select-Object -First 12)) { $report.Add($hit.ToString()) }
}
$report | Set-Content -LiteralPath $OutputFile -Encoding UTF8
Write-Output "Saved instruction audit: $OutputFile"
