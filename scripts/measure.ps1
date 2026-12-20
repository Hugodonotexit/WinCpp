# measure.ps1 [-Match <regex of process names>] [-Seconds <n>]
# What the running programs cost: private memory, processor time while the PC is left alone, threads and handles.
# Changes nothing. Run it as administrator to see the processor time of programs that run as administrator.
#   scripts\measure.ps1                     the WinCpp programs
#   scripts\measure.ps1 -Match '^explorer$' Explorer, for comparison
param([string]$Match = '^wincpp-', [int]$Seconds = 60)

$before = Get-Process | Where-Object { $_.Name -match $Match } |
    ForEach-Object { @{ Id = $_.Id; Cpu = $_.TotalProcessorTime } }
if (-not $before) { "No running program matches $Match."; exit 1 }
"Measuring $(@($before).Count) programs for $Seconds s. Leave the PC alone."
Start-Sleep -Seconds $Seconds

$rows = foreach ($p in $before) {
    $now = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
    if (-not $now) { continue }
    $cpu = $null
    if ($null -ne $p.Cpu -and $null -ne $now.TotalProcessorTime) {
        $cpu = [math]::Round(($now.TotalProcessorTime - $p.Cpu).TotalMilliseconds / $Seconds, 2)
    }
    [pscustomobject]@{
        Program      = $now.Name
        Id           = $now.Id
        'Private MB' = [math]::Round($now.PrivateMemorySize64 / 1MB, 1)
        'Working MB' = [math]::Round($now.WorkingSet64 / 1MB, 1)
        'CPU ms/s'   = $cpu
        Threads      = $now.Threads.Count
        Handles      = $now.HandleCount
    }
}
$rows | Sort-Object 'Private MB' -Descending | Format-Table -AutoSize
'Private memory in all: {0:N1} MB' -f ($rows | Measure-Object 'Private MB' -Sum).Sum
'Processor time in all: {0:N2} ms/s (10 ms/s is 1% of one core)' -f ($rows | Measure-Object 'CPU ms/s' -Sum).Sum
