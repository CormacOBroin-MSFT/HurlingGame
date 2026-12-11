[CmdletBinding()]
param(
    [ValidateRange(1, 2147483647)][int] $Matches = 20,
    [ValidateRange(0.001, 70.0)][double] $Minutes = 10,
    [ValidateRange(0, 2147483647)][int] $Seed = 120600,
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string] $Name = 'baseline_sim_senior',
    [ValidateRange(1, 20)][int] $Workers = 1,
    [switch] $CheckDeterminism,
    [ValidateRange(1, 86400)][int] $TimeoutSeconds = 14400,
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.8'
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
        '/Game/Ashfield/Maps/TestPitch?QuickMatch',
        '-game', '-NullRHI', '-Unattended', '-NoSound', '-NoSplash', '-NoGamepad',
        '-Deterministic', '-UseFixedTimeStep', '-FPS=60',
        # Carry and release use evaluated sockets, so worker completion order can change gameplay.
        '-dpcvars=p.Chaos.Solver.Deterministic=1,a.ParallelAnimEvaluation=0,a.ParallelAnimUpdate=0,a.ParallelAnimInterpolation=0,tick.AllowAsyncComponentTicks=0',
        '-HurlSimQuit', "-HurlSimName=$RunName",
        "-ExecCmds=`"hurl.Sim.Run $RunMatches $duration $RunSeed`"",
        "-AbsLog=`"$log`""
    )
    $process = Start-Process -FilePath $editor -ArgumentList $arguments -WorkingDirectory $root -WindowStyle Hidden -PassThru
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

function Invoke-ShardedSim([string] $RunName) {
    $stats = Join-Path $out "$RunName.csv"
    $camera = Join-Path $out "${RunName}_camera.csv"
    $statsPartial = "$stats.partial"
    $cameraPartial = "$camera.partial"
    $shards = @()
    $offset = 0
    for ($i = 0; $i -lt $Workers; $i++) {
        $count = [int][Math]::Floor($Matches / $Workers)
        if ($i -lt ($Matches % $Workers)) { $count++ }
        $shardName = '{0}_worker{1:D2}' -f $RunName, ($i + 1)
        $shards += [pscustomobject]@{ Name = $shardName; Offset = $offset; Count = $count; Seed = $Seed + $offset; Run = $null; Complete = $false }
        $offset += $count
    }
    foreach ($file in @($stats, $camera, $statsPartial, $cameraPartial) + @($shards | ForEach-Object {
        (Join-Path $out "$($_.Name).csv"), (Join-Path $out "$($_.Name)_camera.csv"), (Join-Path $out "$($_.Name).log")
    })) {
        if (Test-Path -LiteralPath $file) {
            throw "Output already exists: $file. Use a different -Name."
        }
    }

    try {
        foreach ($shard in $shards) {
            $shard.Run = Start-Sim $shard.Name $shard.Count $shard.Seed
        }
        while (@($shards | Where-Object { -not $_.Complete }).Count -gt 0) {
            foreach ($shard in $shards | Where-Object { -not $_.Complete }) {
                if ($shard.Run.Process.HasExited) {
                    $null = Complete-Sim $shard.Run
                    $shard.Complete = $true
                }
                elseif (([DateTime]::UtcNow - $shard.Run.Started).TotalSeconds -ge $TimeoutSeconds) {
                    throw "Simulation worker $($shard.Name) timed out after $TimeoutSeconds seconds."
                }
            }
            if (@($shards | Where-Object { -not $_.Complete }).Count -gt 0) { Start-Sleep -Seconds 1 }
        }
    }
    finally {
        foreach ($shard in $shards) {
            if ($shard.Run -and -not $shard.Run.Process.HasExited) { Stop-Process -Id $shard.Run.Process.Id }
        }
    }

    $encoding = New-Object System.Text.UTF8Encoding($false)
    $statsWriter = $null
    $cameraWriter = $null
    try {
        $statsWriter = New-Object System.IO.StreamWriter(
            (New-Object System.IO.FileStream($statsPartial, [IO.FileMode]::CreateNew)), $encoding)
        $cameraWriter = New-Object System.IO.StreamWriter(
            (New-Object System.IO.FileStream($cameraPartial, [IO.FileMode]::CreateNew)), $encoding)
        $statsHeader = $null
        $cameraHeader = $null
        foreach ($shard in $shards) {
            foreach ($kind in @('stats', 'camera')) {
                $file = if ($kind -eq 'stats') { Join-Path $out "$($shard.Name).csv" } else { Join-Path $out "$($shard.Name)_camera.csv" }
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
                            $localMatch -lt 1 -or $localMatch -gt $shard.Count) {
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
                                $rowSeed -ne ($shard.Seed + $localMatch - 1)) {
                                throw "Invalid camera seed or frame in $file"
                            }
                            if ($localMatch -eq $lastMatch + 1) { $lastMatch = $localMatch; $lastFrame = 0 }
                            if ($localMatch -ne $lastMatch -or $rowFrame -ne ($lastFrame + 1)) {
                                throw "Missing or out-of-order camera frames in $file"
                            }
                            $lastFrame = $rowFrame
                        }
                        $writer.WriteLine(($localMatch + $shard.Offset).ToString() + $line.Substring($comma))
                    }
                    if ($kind -eq 'camera' -and $lastMatch -ne $shard.Count) {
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
    Write-Host "Completed $RunName ($Matches matches across $Workers workers): $stats"
    return (Get-FileHash -LiteralPath $stats -Algorithm SHA256).Hash
}

$first = if ($Workers -eq 1) { Invoke-Sim $Name $Matches $Seed } else { Invoke-ShardedSim $Name }
if ($CheckDeterminism) {
    $checkName = "${Name}_determinism"
    $firstCheck = Invoke-Sim $checkName 1 $Seed
    $secondCheck = Invoke-Sim "${checkName}_repeat" 1 $Seed
    if ($firstCheck -ne $secondCheck) {
        throw "The repeated full-length match differs ($firstCheck vs $secondCheck). See $out."
    }
    Write-Output "Deterministic one-match stats (SHA-256 $firstCheck)."
}
