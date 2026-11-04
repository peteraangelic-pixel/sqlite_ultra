param(
    [ValidateSet('Smoke', 'Full')][string]$Plan = 'Full',
    [int]$Repetitions = 5,
    [string]$OutputDirectory = ('results-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)
$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot 'locality_bench.exe'
$output = Join-Path $PSScriptRoot $OutputDirectory
New-Item -ItemType Directory -Path $output -Force | Out-Null
$csv = Join-Path $output 'raw.csv'
if (Test-Path -LiteralPath $csv) { throw 'Choose a new output directory; existing evidence will not be overwritten.' }
$log = Join-Path $output 'execution.log'
& $exe --info 2> (Join-Path $output 'hardware.txt')
if ($LASTEXITCODE -ne 0) { throw 'Hardware detection failed' }
$kernels = @('q16_scalar','q16_mmx','q16_sse2','q16_avx2','f32_scalar','f32_sse','f32_avx','f64_scalar','f64_sse2','f64_avx')
$jobs = [System.Collections.Generic.List[object]]::new()
function Add-Case($Suite, $Kernel, [long]$Bytes, $Passes, $Rounds, $Modes, [long]$Stage = 262144) {
    $jobs.Add([pscustomobject]@{Suite=$Suite; Kernel=$Kernel; Bytes=$Bytes; Passes=$Passes; Rounds=$Rounds; Modes=$Modes; Stage=$Stage})
}
if ($Plan -eq 'Smoke') {
    foreach ($k in $kernels) {
        Add-Case 'smoke' $k 262144 2 3 'direct,linear,prefetch,pack,packed_only,dependent,pack_chain,tiled,pipeline_1,pipeline_2,pipeline_smt,pipeline_helper_smt,direct_2,direct_3,gather_full,full_only,indexed_two_lines'
    }
} else {
    foreach ($k in @('q16_scalar','f64_scalar')) {
        foreach ($bytes in @(32768,524288,8388608,134217728,1073741824)) {
            foreach ($p in @(1,8)) {
                Add-Case 'locality' $k $bytes $p 1 'direct,linear,prefetch,pack,packed_only,dependent,pack_chain'
            }
        }
    }
    foreach ($k in $kernels) {
        foreach ($r in @(1,32)) {
            Add-Case 'isa' $k 134217728 1 $r 'direct,linear,prefetch,pack,packed_only'
        }
        Add-Case 'isa_reuse' $k 134217728 8 1 'direct,pack,packed_only'
    }
    foreach ($k in @('q16_scalar','f32_avx','f64_avx')) {
        foreach ($p in @(1,8)) {
            foreach ($r in @(1,32)) {
                Add-Case 'helpers' $k 268435456 $p $r 'direct,direct_2,direct_3,pack,tiled,pipeline_1,pipeline_2,pipeline_smt' 262144
            }
        }
    }
    foreach ($stage in @(32768,262144,2097152,67108864,268435456)) {
        Add-Case 'staging' 'f32_avx' 1073741824 1 1 'direct,prefetch,pack,tiled,pipeline_1,pipeline_2,pipeline_smt,direct_2,direct_3' $stage
        Add-Case 'staging_reuse' 'f32_avx' 1073741824 8 1 'direct,tiled,pipeline_1,pipeline_2' $stage
    }
}
$elapsed = [Diagnostics.Stopwatch]::StartNew()
$index = 0
foreach ($job in $jobs) {
    $index++
    Write-Output "[$index/$($jobs.Count)] $($job.Suite) $($job.Kernel) bytes=$($job.Bytes) passes=$($job.Passes) rounds=$($job.Rounds) stage=$($job.Stage)"
    $argsList = @('--suite',$job.Suite,'--kernel',$job.Kernel,'--bytes',"$($job.Bytes)",'--passes',"$($job.Passes)",'--rounds',"$($job.Rounds)",'--stage',"$($job.Stage)",'--reps',"$Repetitions",'--modes',$job.Modes,'--out',$csv)
    & $exe @argsList 2>> $log
    if ($LASTEXITCODE -ne 0) { throw "Benchmark failed (exit $LASTEXITCODE); see $log" }
}
$elapsed.Stop()
Write-Output "Completed $($jobs.Count) cases in $([math]::Round($elapsed.Elapsed.TotalSeconds,2)) s. Results: $csv"
