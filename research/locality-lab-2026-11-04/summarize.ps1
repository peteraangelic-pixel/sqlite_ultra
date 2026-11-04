param([Parameter(Mandatory=$true)][string]$ResultsDirectory)
$ErrorActionPreference = 'Stop'
$culture = [Globalization.CultureInfo]::InvariantCulture
function Number($s) { [double]::Parse($s, $culture) }
function Median($values) {
    $v = @($values | Sort-Object)
    if ($v.Count % 2) { return $v[[int][math]::Floor($v.Count / 2)] }
    return ($v[$v.Count/2-1] + $v[$v.Count/2]) / 2
}
$dir = (Resolve-Path -LiteralPath $ResultsDirectory).Path
$rows = @(Import-Csv (Join-Path $dir 'raw.csv'))
if ($rows.Count -eq 0) { throw 'No measurements' }
if (@($rows | Where-Object valid -ne '1').Count) { throw 'Invalid benchmark outputs' }
$summary = foreach ($g in ($rows | Group-Object suite,kernel,source_bytes,passes,rounds,stage_bytes,mode)) {
    $r = $g.Group[0]
    $base = @($rows | Where-Object { $_.suite -eq $r.suite -and $_.kernel -eq $r.kernel -and $_.source_bytes -eq $r.source_bytes -and $_.passes -eq $r.passes -and $_.rounds -eq $r.rounds -and $_.stage_bytes -eq $r.stage_bytes -and $_.mode -eq 'direct' })
    $ratios = foreach ($sample in $g.Group) {
        $pair = @($base | Where-Object seed -eq $sample.seed)
        if ($pair.Count -eq 1) { (Number $pair[0].wall_ms) / (Number $sample.wall_ms) }
    }
    $times = @($g.Group.wall_ms | ForEach-Object { Number $_ } | Sort-Object)
    [pscustomobject]@{
        Suite=$r.suite; Kernel=$r.kernel; SourceMiB=(Number $r.source_bytes)/1MB
        HotMiB=(Number $r.hot_bytes)/1MB; Passes=[int]$r.passes; Rounds=[int]$r.rounds
        StageKiB=(Number $r.stage_bytes)/1KB; Mode=$r.mode; N=$g.Count
        ActualStageKiB=if ($r.PSObject.Properties.Name -contains 'actual_stage_bytes') { (Number $r.actual_stage_bytes)/1KB } else { '' }
        MedianMs=Median $times; MinMs=$times[0]; MaxMs=$times[-1]
        MedianPackMs=Median @($g.Group.pack_ms | ForEach-Object { Number $_ })
        MedianComputeMs=Median @($g.Group.compute_ms | ForEach-Object { Number $_ })
        MedianUserMs=Median @($g.Group.user_ms | ForEach-Object { Number $_ })
        MedianKernelMs=Median @($g.Group.kernel_ms | ForEach-Object { Number $_ })
        PairedSpeedup=if (@($ratios).Count) { Median @($ratios) } else { '' }
    }
}
$summary | Export-Csv (Join-Path $dir 'summary.csv') -NoTypeInformation -Encoding UTF8
$summary | Sort-Object Suite,Kernel,SourceMiB,Passes,Rounds,StageKiB,Mode | Format-Table Suite,Kernel,SourceMiB,Passes,Rounds,StageKiB,Mode,MedianMs,PairedSpeedup -AutoSize
Write-Output "Validated $($rows.Count) measured samples across $($summary.Count) result groups."
