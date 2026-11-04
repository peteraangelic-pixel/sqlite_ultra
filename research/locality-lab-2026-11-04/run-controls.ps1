param(
    [int]$Repetitions = 5,
    [string]$OutputDirectory = ('controls-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)
$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot 'locality_bench.exe'
$output = Join-Path $PSScriptRoot $OutputDirectory
New-Item -ItemType Directory -Path $output -Force | Out-Null
$csv = Join-Path $output 'raw.csv'
if (Test-Path -LiteralPath $csv) { throw 'Choose a new output directory.' }
$log = Join-Path $output 'execution.log'
& $exe --info 2> (Join-Path $output 'hardware.txt')
if ($LASTEXITCODE -ne 0) { throw 'Hardware detection failed' }
$jobs = [System.Collections.Generic.List[object]]::new()
foreach ($k in @('q16_scalar','f32_avx','f64_avx')) {
    foreach ($p in @(1,8)) {
        foreach ($r in @(1,32)) {
            $jobs.Add([pscustomobject]@{Suite='helper_controls'; Kernel=$k; Bytes=268435456; Passes=$p; Rounds=$r; Stage=262144; Modes='direct,prefetch,pack,tiled,pipeline_1,pipeline_2,pipeline_smt,pipeline_helper_smt,direct_2,direct_3'})
        }
    }
}
foreach ($k in @('q16_scalar','f32_avx')) {
    foreach ($p in @(1,8)) {
        $jobs.Add([pscustomobject]@{Suite='whole_record'; Kernel=$k; Bytes=1073741824; Passes=$p; Rounds=1; Stage=262144; Modes='direct,linear,prefetch,pack,packed_only,gather_full,full_only'})
    }
}
foreach ($p in @(1,8)) {
    $jobs.Add([pscustomobject]@{Suite='chain_controls'; Kernel='q16_scalar'; Bytes=134217728; Passes=$p; Rounds=1; Stage=262144; Modes='direct,indexed_two_lines,dependent,pack,pack_chain'})
}
foreach ($stage in @(32768,262144,2097152,67108864,268435456)) {
    foreach ($p in @(1,8)) {
        $jobs.Add([pscustomobject]@{Suite='staging_controls'; Kernel='f32_avx'; Bytes=1073741824; Passes=$p; Rounds=1; Stage=$stage; Modes='direct,prefetch,tiled,pipeline_1,pipeline_2,pipeline_smt,pipeline_helper_smt,direct_2,direct_3'})
    }
}
$elapsed = [Diagnostics.Stopwatch]::StartNew()
$index=0
foreach ($job in $jobs) {
    $index++
    Write-Output "[$index/$($jobs.Count)] $($job.Suite) $($job.Kernel) passes=$($job.Passes) rounds=$($job.Rounds) stage=$($job.Stage)"
    $argsList=@('--suite',$job.Suite,'--kernel',$job.Kernel,'--bytes',"$($job.Bytes)",'--passes',"$($job.Passes)",'--rounds',"$($job.Rounds)",'--stage',"$($job.Stage)",'--reps',"$Repetitions",'--modes',$job.Modes,'--out',$csv)
    & $exe @argsList 2>> $log
    if ($LASTEXITCODE -ne 0) { throw "Benchmark failed (exit $LASTEXITCODE); see $log" }
}
$elapsed.Stop()
Write-Output "Completed $($jobs.Count) control cases in $([math]::Round($elapsed.Elapsed.TotalSeconds,2)) s. Results: $csv"
