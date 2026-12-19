[CmdletBinding()]
param(
    [ValidateRange(1, 2147483647)][int] $Matches = 20,
    [ValidateRange(0.001, 70.0)][double] $Minutes = 10,
    [ValidateRange(0, 2147483647)][int] $Seed = 120600,
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string] $Name = 'baseline_sim_senior',
    [ValidateRange(1, 20)][int] $Workers = 1,
    [switch] $CheckDeterminism,
    [ValidateRange(1, 86400)][int] $TimeoutSeconds = 14400,
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.9',
    # Extra TestPitch URL options, e.g. '?QuickMatch?BeAPro=11' for a Be a Pro sim. The sim needs a match: keep ?QuickMatch.
    [ValidatePattern('^(\?[A-Za-z]+(=[A-Za-z0-9-]+)?)+$')][string] $MapOptions = '?QuickMatch'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$project = Join-Path $root 'HurlingGame.uproject'
$editor = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$out = Join-Path $root 'Saved\Sim'
if (-not (Test-Path -LiteralPath $editor -PathType Leaf)) {
    throw "UnrealEditor-Cmd.exe not found: $editor"
}
New-Item -ItemType Directory -Path $out -Force | Out-Null
if ([long]$Seed + $Matches - 1 -gt [int]::MaxValue) {
    throw 'The seed sequence exceeds the supported integer range.'
}
if ($Workers -gt $Matches) {
    throw 'Workers cannot exceed the number of matches.'
}

function Start-Sim([string] $RunName, [int] $RunMatches, [int] $RunSeed) {
    $stats = Join-Path $out "$RunName.csv"
    $camera = Join-Path $out "${RunName}_camera.csv"
    $log = Join-Path $out "$RunName.log"
    foreach ($file in @($stats, $camera, $log)) {
        if (Test-Path -LiteralPath $file) {
            throw "Output already exists: $file. Use a different -Name."
        }
    }
    $duration = $Minutes.ToString([Globalization.CultureInfo]::InvariantCulture)
    $arguments = @(
        "`"$project`"",
        "/Game/Ashfield/Maps/TestPitch$MapOptions",
        '-game', '-NullRHI', '-Unattended', '-NoSound', '-NoSplash', '-NoGamepad',
        '-Deterministic', '-UseFixedTimeStep', '-FPS=60',
        # The strike release no longer reads bones (RF1), but the carried ball, tackle spills, the pop-up start and the
        # camera still read evaluated sockets: with parallel animation the camera telemetry drifts between identical runs.
        '-dpcvars=p.Chaos.Solver.Deterministic=1,a.ParallelAnimEvaluation=0,a.ParallelAnimUpdate=0,a.ParallelAnimInterpolation=0,tick.AllowAsyncComponentTicks=0',
        '-HurlSimQuit', "-HurlSimName=$RunName",
        "-ExecCmds=`"hurl.Sim.Run $RunMatches $duration $RunSeed`"",
        "-AbsLog=`"$log`""
    )
    $process = Start-Process -FilePath $editor -ArgumentList $arguments -WorkingDirectory $root -WindowStyle Hidden -PassThru
    try { $process.PriorityClass = 'BelowNormal' } catch {}
    return [pscustomobject]@{ Process = $process; Name = $RunName; Count = $RunMatches; Seed = $RunSeed
        Stats = $stats; Camera = $camera; Log = $log; Started = [DateTime]::UtcNow }
}

function Complete-Sim($run) {
    $process = $run.Process
    $stats = $run.Stats
    $camera = $run.Camera
    $log = $run.Log
    $RunMatches = $run.Count
    $RunSeed = $run.Seed
    $csvDuration = $Minutes.ToString('F6', [Globalization.CultureInfo]::InvariantCulture)
    if ($process.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $stats) -or -not (Test-Path -LiteralPath $camera)) {
        throw "Sim did not finish successfully (exit code $($process.ExitCode)). Log: $log"
    }
    $rows = @(Import-Csv -LiteralPath $stats)
    if ($rows.Count -ne $RunMatches) {
        throw "Expected $RunMatches completed matches, got $($rows.Count): $stats"
    }
    for ($i = 0; $i -lt $RunMatches; $i++) {
        if ($rows[$i].match -ne ($i + 1) -or $rows[$i].seed -ne ($RunSeed + $i) -or $rows[$i].minutes -ne $csvDuration) {
            throw "Unexpected match index, seed, or duration on row $($i + 1): $stats"
        }
    }
    $lastFrame = Get-Content -LiteralPath $camera -Tail 1 | ConvertFrom-Csv -Header 'match','seed','frame'
    if ($lastFrame.match -ne $RunMatches -or [int]$lastFrame.frame -lt 1) {
        throw "Camera telemetry is missing the last match: $camera"
    }
    Write-Host "Completed $($run.Name) ($RunMatches matches): $stats"
    return (Get-FileHash -LiteralPath $stats -Algorithm SHA256).Hash
}

function Invoke-Sim([string] $RunName, [int] $RunMatches, [int] $RunSeed) {
    $run = Start-Sim $RunName $RunMatches $RunSeed
    try {
        while (-not $run.Process.WaitForExit(1000)) {
            if (([DateTime]::UtcNow - $run.Started).TotalSeconds -ge $TimeoutSeconds) {
                throw "Sim timed out after $TimeoutSeconds s. Log: $($run.Log)"
            }
        }
        return Complete-Sim $run
    }
    finally {
        if (-not $run.Process.HasExited) { Stop-Process -Id $run.Process.Id }
    }
}

function Invoke-PooledSim([string] $RunName) {
    $stats = Join-Path $out "$RunName.csv"
    $camera = Join-Path $out "${RunName}_camera.csv"
    $statsPartial = "$stats.partial"
    $cameraPartial = "$camera.partial"
    $jobs = @()
    for ($i = 0; $i -lt $Matches; $i++) {
        $jobName = '{0}_match{1:D2}' -f $RunName, ($i + 1)
        $jobs += [pscustomobject]@{ Name = $jobName; Offset = $i; Count = 1; Seed = $Seed + $i; Run = $null; Started = $false; Complete = $false }
    }
    foreach ($file in @($stats, $camera, $statsPartial, $cameraPartial) + @($jobs | ForEach-Object {
        (Join-Path $out "$($_.Name).csv"), (Join-Path $out "$($_.Name)_camera.csv"), (Join-Path $out "$($_.Name).log")
    })) {
        if (Test-Path -LiteralPath $file) {
            throw "Output already exists: $file. Use a different -Name."
        }
    }

    try {
        while (@($jobs | Where-Object { -not $_.Complete }).Count -gt 0) {
            $active = @($jobs | Where-Object { $_.Started -and -not $_.Complete })
            foreach ($job in $active) {
                if ($job.Run.Process.HasExited) {
                    $null = Complete-Sim $job.Run
                    $job.Complete = $true
                }
                elseif (([DateTime]::UtcNow - $job.Run.Started).TotalSeconds -ge $TimeoutSeconds) {
                    throw "Simulation match $($job.Name) timed out after $TimeoutSeconds seconds."
                }
            }
            $runningCount = @($jobs | Where-Object { $_.Started -and -not $_.Complete }).Count
            $pending = @($jobs | Where-Object { -not $_.Started })
            foreach ($job in $pending) {
                if ($runningCount -ge $Workers) { break }
                $job.Run = Start-Sim $job.Name 1 $job.Seed
                $job.Started = $true
                $runningCount++
            }
            if (@($jobs | Where-Object { -not $_.Complete }).Count -gt 0) { Start-Sleep -Seconds 1 }
        }
    }
    finally {
        foreach ($job in $jobs) {
            if ($job.Run -and -not $job.Run.Process.HasExited) { Stop-Process -Id $job.Run.Process.Id -ErrorAction SilentlyContinue }
        }
    }

    $encoding = New-Object System.Text.UTF8Encoding($false)
    $statsWriter = $null
    $cameraWriter = $null
    try {
        $statsWriter = New-Object System.IO.StreamWriter(
            (New-Object System.IO.FileStream($statsPartial, [IO.FileMode]::CreateNew)), $encoding)
        $statsWriter.NewLine = "`n"
        $cameraWriter = New-Object System.IO.StreamWriter(
            (New-Object System.IO.FileStream($cameraPartial, [IO.FileMode]::CreateNew)), $encoding)
        $cameraWriter.NewLine = "`n"
        $statsHeader = $null
        $cameraHeader = $null
        foreach ($job in $jobs) {
            foreach ($kind in @('stats', 'camera')) {
                $file = if ($kind -eq 'stats') { Join-Path $out "$($job.Name).csv" } else { Join-Path $out "$($job.Name)_camera.csv" }
                $reader = [IO.File]::OpenText($file)
                try {
                    $header = $reader.ReadLine()
                    $lastMatch = 0
                    $lastFrame = 0
                    $writer = if ($kind -eq 'stats') { $statsWriter } else { $cameraWriter }
                    $expected = if ($kind -eq 'stats') { $statsHeader } else { $cameraHeader }
                    if ($null -eq $expected) {
                        if ($kind -eq 'stats') { $statsHeader = $header } else { $cameraHeader = $header }
                        $writer.WriteLine($header)
                    }
                    elseif ($header -cne $expected) { throw "Inconsistent $kind header: $file" }
                    while ($null -ne ($line = $reader.ReadLine())) {
                        $comma = $line.IndexOf(',')
                        $localMatch = 0
                        if ($comma -lt 1 -or -not [int]::TryParse($line.Substring(0, $comma), [ref]$localMatch) -or
                            $localMatch -lt 1 -or $localMatch -gt $job.Count) {
                            throw "Invalid match index in $file"
                        }
                        if ($kind -eq 'camera') {
                            $seedEnd = $line.IndexOf(',', $comma + 1)
                            $frameEnd = $line.IndexOf(',', $seedEnd + 1)
                            if ($frameEnd -lt 0) { $frameEnd = $line.Length }
                            $rowSeed = 0
                            $rowFrame = 0
                            if ($seedEnd -lt 0 -or -not [int]::TryParse($line.Substring($comma + 1, $seedEnd - $comma - 1), [ref]$rowSeed) -or
                                -not [int]::TryParse($line.Substring($seedEnd + 1, $frameEnd - $seedEnd - 1), [ref]$rowFrame) -or
                                $rowSeed -ne ($job.Seed + $localMatch - 1)) {
                                throw "Invalid camera seed or frame in $file"
                            }
                            if ($localMatch -eq $lastMatch + 1) { $lastMatch = $localMatch; $lastFrame = 0 }
                            if ($localMatch -ne $lastMatch -or $rowFrame -ne ($lastFrame + 1)) {
                                throw "Missing or out-of-order camera frames in $file"
                            }
                            $lastFrame = $rowFrame
                        }
                        $writer.WriteLine(($localMatch + $job.Offset).ToString() + $line.Substring($comma))
                    }
                    if ($kind -eq 'camera' -and $lastMatch -ne $job.Count) {
                        throw "Camera data is missing matches in $file"
                    }
                }
                finally { $reader.Dispose() }
            }
        }
    }
    finally {
        if ($statsWriter) { $statsWriter.Dispose() }
        if ($cameraWriter) { $cameraWriter.Dispose() }
    }
    $rows = @(Import-Csv -LiteralPath $statsPartial)
    if ($rows.Count -ne $Matches) { throw "Merged stats have $($rows.Count) rows, expected $Matches." }
    for ($i = 0; $i -lt $Matches; $i++) {
        if ([int]$rows[$i].match -ne ($i + 1) -or [int]$rows[$i].seed -ne ($Seed + $i)) {
            throw "Incorrect merged match or seed at row $($i + 1)."
        }
    }
    Move-Item -LiteralPath $cameraPartial -Destination $camera
    Move-Item -LiteralPath $statsPartial -Destination $stats
    foreach ($job in $jobs) {
        foreach ($ending in @('.csv', '_camera.csv')) {
            $tempFile = Join-Path $out "$($job.Name)$ending"
            if (Test-Path -LiteralPath $tempFile) { Remove-Item -LiteralPath $tempFile -ErrorAction SilentlyContinue }
        }
    }
    Write-Host "Completed $RunName ($Matches matches across up to $Workers worker(s)): $stats"
    return (Get-FileHash -LiteralPath $stats -Algorithm SHA256).Hash
}

$first = if ($Matches -eq 1) { Invoke-Sim $Name 1 $Seed } else { Invoke-PooledSim $Name }
if ($CheckDeterminism) {
    $repeatName = "${Name}_repeat"
    $repeatHash = Invoke-Sim $repeatName 1 $Seed
    if ($Matches -eq 1) {
        if ($first -ne $repeatHash) {
            throw "The repeated full-length match differs ($first vs $repeatHash). See $out."
        }
        $firstCamHash = (Get-FileHash -LiteralPath (Join-Path $out "${Name}_camera.csv") -Algorithm SHA256).Hash
        $repeatCamHash = (Get-FileHash -LiteralPath (Join-Path $out "${repeatName}_camera.csv") -Algorithm SHA256).Hash
        if ($firstCamHash -ne $repeatCamHash) {
            throw "The repeated full-length camera telemetry differs ($firstCamHash vs $repeatCamHash). See $out."
        }
        Write-Output "Deterministic one-match stats (SHA-256 $first) and camera telemetry (SHA-256 $firstCamHash)."
    }
    else {
        $mergedLines = Get-Content -LiteralPath (Join-Path $out "$Name.csv") -TotalCount 2
        $repeatLines = Get-Content -LiteralPath (Join-Path $out "$repeatName.csv") -TotalCount 2
        if ($mergedLines.Count -lt 2 -or $repeatLines.Count -lt 2 -or $mergedLines[0] -cne $repeatLines[0] -or $mergedLines[1] -cne $repeatLines[1]) {
            throw "Match 1 in $Name.csv differs from the repeated standalone run $repeatName.csv."
        }
        Write-Output "Deterministic match-1 spot check passed (repeat SHA-256 $repeatHash; merged SHA-256 $first)."
    }
}
