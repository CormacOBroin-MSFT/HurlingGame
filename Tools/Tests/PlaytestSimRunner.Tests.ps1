Describe 'Playtest simulation runner sharding' {
$runner = Join-Path (Split-Path $PSScriptRoot) 'Run-PlaytestSim.ps1'
$root = Split-Path (Split-Path $PSScriptRoot)
$script:output = Join-Path $root 'Saved\Sim'
$script:prefix = 'runner_test_' + [Guid]::NewGuid().ToString('N')
$engine = Join-Path (Get-PSDrive TestDrive).Root 'EngineStub'
$bin = Join-Path $engine 'Engine\Binaries\Win64'
New-Item -ItemType Directory -Force $bin | Out-Null
New-Item -ItemType Directory -Force $output | Out-Null

Add-Type -OutputType ConsoleApplication -OutputAssembly (Join-Path $bin 'UnrealEditor-Cmd.exe') -TypeDefinition @'
using System;
using System.Globalization;
using System.IO;
using System.Text;
public static class StubEditor {
    public static int Main(string[] args) {
        string name = null, command = null;
        foreach (string arg in args) {
            if (arg.StartsWith("-HurlSimName=")) name = arg.Substring(13);
            if (arg.StartsWith("-ExecCmds=")) command = arg.Substring(10).Trim('"');
        }
        if (name == null || command == null || name.Contains("failed_worker02")) return 1;
        string[] fields = command.Split(' ');
        int count = Int32.Parse(fields[1], CultureInfo.InvariantCulture);
        double minutes = Double.Parse(fields[2], CultureInfo.InvariantCulture);
        int seed = Int32.Parse(fields[3], CultureInfo.InvariantCulture);
        var stats = new StringBuilder("match,seed,minutes,passes\n");
        var camera = new StringBuilder("match,seed,frame\n");
        for (int i = 0; i < count; i++) {
            stats.AppendFormat(CultureInfo.InvariantCulture, "{0},{1},{2:F6},7\n", i + 1, seed + i, minutes);
            camera.AppendFormat(CultureInfo.InvariantCulture, "{0},{1},{2}\n", i + 1, seed + i,
                name.Contains("badframe_worker01") && i == 0 ? 2 : 1);
        }
        string dir = Path.Combine(Environment.CurrentDirectory, "Saved", "Sim");
        File.WriteAllText(Path.Combine(dir, name + ".csv"), stats.ToString(), new UTF8Encoding(false));
        File.WriteAllText(Path.Combine(dir, name + "_camera.csv"), camera.ToString(), new UTF8Encoding(false));
        return 0;
    }
}
'@

function Invoke-Runner([string] $Name, [string[]] $Extra) {
    & powershell -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File $runner -Matches 5 -Minutes 0.5 `
        -Seed 123 -Name $Name -Workers 2 -Engine $engine -TimeoutSeconds 60 @Extra 2>&1 | Out-Null
    return $LASTEXITCODE
}

    It 'merges uneven shards and repeat output in seed and camera-frame order' {
        $name = "${prefix}_valid"
        Invoke-Runner $name @('-CheckDeterminism') | Should Be 0
        $stats = @(Import-Csv (Join-Path $output "$name.csv"))
        $camera = @(Import-Csv (Join-Path $output "${name}_camera.csv"))
        $check = @(Import-Csv (Join-Path $output "${name}_determinism.csv"))
        $checkRepeat = @(Import-Csv (Join-Path $output "${name}_determinism_repeat.csv"))
        $stats.Count | Should Be 5
        $camera.Count | Should Be 5
        $check.Count | Should Be 1
        $checkRepeat.Count | Should Be 1
        for ($i = 0; $i -lt 5; $i++) {
            [int]$stats[$i].match | Should Be ($i + 1)
            [int]$stats[$i].seed | Should Be ($i + 123)
            [int]$camera[$i].match | Should Be ($i + 1)
            [int]$camera[$i].seed | Should Be ($i + 123)
        }
        (Get-FileHash (Join-Path $output "${name}_determinism.csv")).Hash |
            Should Be (Get-FileHash (Join-Path $output "${name}_determinism_repeat.csv")).Hash
    }

    It 'does not promote merged stats when a worker fails' {
        $name = "${prefix}_failed"
        Invoke-Runner $name @() | Should Not Be 0
        Test-Path (Join-Path $output "$name.csv") | Should Be $false
    }

    It 'does not promote merged stats when camera frames are missing' {
        $name = "${prefix}_badframe"
        Invoke-Runner $name @() | Should Not Be 0
        Test-Path (Join-Path $output "$name.csv") | Should Be $false
    }
AfterAll {
foreach ($suffix in @('valid', 'failed', 'badframe')) {
    $name = "${prefix}_$suffix"
    foreach ($stem in @($name, "${name}_worker01", "${name}_worker02", "${name}_determinism", "${name}_determinism_repeat")) {
        foreach ($ending in @('.csv', '_camera.csv', '.csv.partial', '_camera.csv.partial', '.log')) {
            $path = Join-Path $output "$stem$ending"
            if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path }
        }
        }
        }
    }
}
