<#
.SYNOPSIS
    The shared test gate for HurlingGame: builds, runs automation tiers and seeded sims under the deterministic flags,
    holding an Unreal slot lock around every launch. See README.md "Automated tests".

.EXAMPLE
    .\Tools\Run-Gate.ps1 -Tier Iterate -Tests 'HurlingGame.RF.StrikeContact.Overlays$'
.EXAMPLE
    .\Tools\Run-Gate.ps1 -Tier Final -Sims Team2,Pro2
.EXAMPLE
    .\Tools\Run-Gate.ps1 -Tier Final -Sims Team2,Pro2,Team10 -IncludeVariable -CheckDeterminism -MaxUnreal 4
.NOTES
    -MaxUnreal (or HURL_MAX_UNREAL, default 1) is how many Unreal processes may run at once across every Run-Gate on the
    machine; each launch holds one slot lock (slot 0 is -LockPath, slot k is <name>.slot<k><ext> beside it). Use the same
    value in every concurrent gate. Foreign Unreal processes (yours, not launched by a Run-Gate) count against the slots;
    a -LockPath outside %LOCALAPPDATA%\HurlingGame\Gate only counts those running from under -Engine (Pester sandbox).
    Final runs the Variable tier only with -IncludeVariable (-SkipVariable is accepted and
    does nothing) and runs each sim once; it repeats a sim with -CheckDeterminism, or when the first run misses -ExpectHashes.
    -Tier Sim always runs each sim twice. Sims in one gate run in parallel up to the slot limit.
#>
[CmdletBinding()]
param(
    [string] $Tier = '',
    [string[]] $Tests = @(),
    [int] $Count = 3,
    [string] $ComparePattern = '',
    [string] $FromRun = '',
    [string] $Baseline = '',
    [string[]] $Sims = @('Team2'),
    [string] $ExpectHashes = '',
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.9',
    [string] $ProjectRoot = '',
    [switch] $NoBuild,
    [switch] $GameTarget,
    [switch] $NonUnity,
    [int] $BuildWorkers = 0,
    [switch] $NonDeterministic,
    [string[]] $ExtraArgs = @(),
    [switch] $IncludeTapeTests,
    [int] $TimeoutMin = 0,
    [string] $LockPath = '',
    [int] $LockWaitMin = 120,
    [string] $Name = '',
    [switch] $SkipVariable,
    [switch] $IncludeVariable,
    [switch] $CheckDeterminism,
    [int] $MaxUnreal = 0,
    [string] $ToolScript = '',
    [string[]] $ToolArgs = @(),
    [string[]] $AllowChanges = @(),
    [switch] $DryRun
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0

# ---------------------------------------------------------------------------------------------------------------------
# Data
# ---------------------------------------------------------------------------------------------------------------------
$QuarantineSet = @(
    'Hurling.Match.Lifecycle', 'Hurling.Match.AAASystems', 'Hurling.Practice.BroadcastControlLoop',
    'HurlingGame.AAA.SliceSolo', 'HurlingGame.AAA.SliceStrafe', 'HurlingGame.AAA.SliceFlicks', 'HurlingGame.AAA.SliceCarry')
$TapeTests = [ordered]@{
    'HurlingGame.AAA.SliceSolo' = 'slice_solo'; 'HurlingGame.AAA.SliceStrafe' = 'slice_strafe'
    'HurlingGame.AAA.SliceFlicks' = 'slice_flicks'; 'HurlingGame.AAA.SliceCarry' = 'slice_carry'
}
$SlowSet = @('HurlingGame.PT.Pass.ThroughBallInStride', 'HurlingGame.PT.Strike.KeeperInWorld')
# Coordinator smoke set (target <= 5 min of wall time under the deterministic flags).
$SmokeSet = @(
    'HurlingGame.RF.TickOrder.ModeBeforePawns', 'HurlingGame.RF.BallRelease.NotFromAnimCallback',
    'HurlingGame.RF.BallState.Consistency', 'HurlingGame.RF.State.MatchFlow', 'HurlingGame.RF.Rules.Restarts',
    'HurlingGame.PT.Strike.ChargeAndLoft', 'HurlingGame.PT.Pass.InputMap', 'HurlingGame.PT.Tackle.InputMap',
    'HurlingGame.PT.Handling.LiftReturnsAndReset', 'HurlingGame.PT.Camera.Roster')
$DeterministicTokens = @('-UseFixedTimeStep', '-FPS=60', '-Deterministic')
$DeterministicCVars = @('p.Chaos.Solver.Deterministic=1', 'a.ParallelAnimEvaluation=0', 'a.ParallelAnimUpdate=0',
    'a.ParallelAnimInterpolation=0', 'tick.AllowAsyncComponentTicks=0')
$TestMap = '/Game/Ashfield/Maps/TestPitch?QuickMatch'
$MinGameModuleSourceFilesForUnityBuild = 32
$TestPrefixes = @('HurlingGame.', 'Hurling.')
$DefaultComparePatterns = @{
    'HurlingGame.RF.StrikeContact.Overlays' = '^LogTemp: Display: \[RF\] StrikeOverlayContact'
    'HurlingGame.AAA.Phase5HurleyCarry'     = '^LogHurlingGame: Display: Phase5HurleyCarry:'
}
$GenericComparePattern = '^Log(Temp|HurlingGame): Display: '
$SimSpecs = [ordered]@{
    'Team2'  = @{ Minutes = 2; MapOptions = '' }
    'Pro2'   = @{ Minutes = 2; MapOptions = '?QuickMatch?BeAPro=11' }
    'Team10' = @{ Minutes = 10; MapOptions = '' }
}
$TierNames = @('Build', 'Ddc', 'Iterate', 'Verify', 'Full', 'Slow', 'Known', 'Repeat', 'Rerun', 'Sim', 'Variable', 'Final', 'Tool')
$DefaultTimeouts = @{ Iterate = 60; Verify = 30; Full = 240; Slow = 60; Known = 120; Repeat = 60; Rerun = 60; Variable = 300; Ddc = 240; Tool = 240 }

# ---------------------------------------------------------------------------------------------------------------------
# Native helpers: Job Objects, hidden launches, process owners, log parsing
# ---------------------------------------------------------------------------------------------------------------------
if (-not ('RunGate.Native' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text;
using System.Text.RegularExpressions;

namespace RunGate
{
    public static class Native
    {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern IntPtr CreateJobObject(IntPtr attributes, string name);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool SetInformationJobObject(IntPtr job, int infoClass, IntPtr info, uint length);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool CloseHandle(IntPtr handle);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
        [DllImport("advapi32.dll", SetLastError = true)]
        static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);

        [StructLayout(LayoutKind.Sequential)]
        struct BasicLimits
        {
            public long PerProcessUserTimeLimit; public long PerJobUserTimeLimit; public uint LimitFlags;
            public UIntPtr MinimumWorkingSetSize; public UIntPtr MaximumWorkingSetSize; public uint ActiveProcessLimit;
            public UIntPtr Affinity; public uint PriorityClass; public uint SchedulingClass;
        }
        [StructLayout(LayoutKind.Sequential)]
        struct IoCounters { public ulong A, B, C, D, E, F; }
        [StructLayout(LayoutKind.Sequential)]
        struct ExtendedLimits
        {
            public BasicLimits Basic; public IoCounters Io; public UIntPtr ProcessMemoryLimit; public UIntPtr JobMemoryLimit;
            public UIntPtr PeakProcessMemoryUsed; public UIntPtr PeakJobMemoryUsed;
        }

        /// A non-inheritable job that kills every process in it when its last handle closes, at BelowNormal priority.
        public static IntPtr CreateKillJob()
        {
            IntPtr job = CreateJobObject(IntPtr.Zero, null);
            if (job == IntPtr.Zero) throw new Win32Exception();
            var info = new ExtendedLimits();
            info.Basic.LimitFlags = 0x2000 | 0x20;   // KILL_ON_JOB_CLOSE | PRIORITY_CLASS
            info.Basic.PriorityClass = 0x4000;       // BELOW_NORMAL_PRIORITY_CLASS
            int length = Marshal.SizeOf(typeof(ExtendedLimits));
            IntPtr buffer = Marshal.AllocHGlobal(length);
            try
            {
                Marshal.StructureToPtr(info, buffer, false);
                if (!SetInformationJobObject(job, 9, buffer, (uint)length)) throw new Win32Exception();
            }
            finally { Marshal.FreeHGlobal(buffer); }
            return job;
        }

        public static string OwnerSid(int pid)
        {
            IntPtr process = OpenProcess(0x1000, false, pid);
            if (process == IntPtr.Zero) return null;
            try
            {
                IntPtr token;
                if (!OpenProcessToken(process, 0x0008, out token)) return null;
                try { using (var identity = new WindowsIdentity(token)) return identity.User == null ? null : identity.User.Value; }
                finally { CloseHandle(token); }
            }
            finally { CloseHandle(process); }
        }

        public static string CurrentSid() { return WindowsIdentity.GetCurrent().User.Value; }

        /// Runs a short command hidden, capturing its output (git).
        public static string[] RunCapture(string exe, string args, string cwd, int timeoutMs)
        {
            var info = new ProcessStartInfo(exe, args);
            info.UseShellExecute = false; info.CreateNoWindow = true;
            info.RedirectStandardOutput = true; info.RedirectStandardError = true;
            info.StandardOutputEncoding = Encoding.UTF8;
            if (!string.IsNullOrEmpty(cwd)) info.WorkingDirectory = cwd;
            using (var p = Process.Start(info))
            {
                var stdout = p.StandardOutput.ReadToEndAsync();
                var stderr = p.StandardError.ReadToEndAsync();
                if (!p.WaitForExit(timeoutMs)) { try { p.Kill(); } catch { } return new[] { "-1", "", "timeout" }; }
                p.WaitForExit();
                return new[] { p.ExitCode.ToString(CultureInfo.InvariantCulture), stdout.Result, stderr.Result };
            }
        }
    }

    /// One hidden child process in its own kill-on-close job; stdout/stderr drained to a file (or discarded).
    public sealed class JobProcess : IDisposable
    {
        public Process Process;
        IntPtr job;
        StreamWriter writer;
        readonly object gate = new object();

        public static JobProcess Start(string exe, string args, string cwd, string outputPath)
        {
            var result = new JobProcess();
            result.job = Native.CreateKillJob();
            if (!string.IsNullOrEmpty(outputPath)) result.writer = new StreamWriter(outputPath, true, new UTF8Encoding(false));
            var info = new ProcessStartInfo(exe, args);
            info.UseShellExecute = false; info.CreateNoWindow = true;
            info.RedirectStandardOutput = true; info.RedirectStandardError = true; info.RedirectStandardInput = true;
            if (!string.IsNullOrEmpty(cwd)) info.WorkingDirectory = cwd;
            var p = new Process();
            p.StartInfo = info;
            DataReceivedEventHandler sink = (s, e) =>
            {
                if (e.Data == null || result.writer == null) return;
                lock (result.gate) { result.writer.WriteLine(e.Data); }
            };
            p.OutputDataReceived += sink;
            p.ErrorDataReceived += sink;
            p.Start();
            try { Native_Assign(result.job, p); } catch { try { p.Kill(); } catch { } throw; }
            try { p.PriorityClass = ProcessPriorityClass.BelowNormal; } catch { }
            try { p.StandardInput.Close(); } catch { }
            p.BeginOutputReadLine();
            p.BeginErrorReadLine();
            result.Process = p;
            return result;
        }

        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
        static void Native_Assign(IntPtr job, Process p)
        {
            if (!AssignProcessToJobObject(job, p.Handle)) throw new Win32Exception();
        }

        public bool WaitForExit(int ms) { return Process.WaitForExit(ms); }
        public int ExitCode { get { return Process.ExitCode; } }
        public int Id { get { return Process.Id; } }

        /// Closes the job (killing the whole tree), then lets the output drain.
        public void CloseJob()
        {
            if (job != IntPtr.Zero) { Native.CloseHandle(job); job = IntPtr.Zero; }
            try { Process.WaitForExit(15000); } catch { }
        }

        public void Dispose()
        {
            CloseJob();
            lock (gate) { if (writer != null) { writer.Flush(); writer.Dispose(); writer = null; } }
            if (Process != null) Process.Dispose();
        }
    }

    /// A kill-on-close job for a build: Build.bat (UBT) and every compile/link action run in it, hidden, and die with it.
    public sealed class JobGroup : IDisposable
    {
        IntPtr job = Native.CreateKillJob();
        public int Id { get { return 0; } }

        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);

        public Process Start(string exe, string args, string cwd, IDictionary<string, string> environment)
        {
            if (job == IntPtr.Zero) throw new ObjectDisposedException("JobGroup");
            var info = new ProcessStartInfo(exe, args);
            info.UseShellExecute = false; info.CreateNoWindow = true;
            if (!string.IsNullOrEmpty(cwd)) info.WorkingDirectory = cwd;
            if (environment != null) foreach (var pair in environment) info.EnvironmentVariables[pair.Key] = pair.Value;
            var p = Process.Start(info);
            if (!AssignProcessToJobObject(job, p.Handle)) { var e = new Win32Exception(); try { p.Kill(); } catch { } p.Dispose(); throw e; }
            try { p.PriorityClass = ProcessPriorityClass.BelowNormal; } catch { }
            return p;
        }

        /// Kills everything still running in the job.
        public void Dispose()
        {
            if (job != IntPtr.Zero) { Native.CloseHandle(job); job = IntPtr.Zero; }
        }
    }

    public sealed class TestRecord
    {
        public string Name;
        public string Result;
        public bool Started;
        public bool Completed;
        public DateTime StartedAt;
        public DateTime CompletedAt;
        public List<string> Messages = new List<string>();
        public List<string> Window = new List<string>();
        public bool HasTimes;
        public double WallSec { get { return HasTimes ? (CompletedAt - StartedAt).TotalSeconds : 0.0; } }
    }

    public sealed class ParsedLog
    {
        public List<TestRecord> Tests = new List<TestRecord>();
        public Dictionary<string, TestRecord> ByName = new Dictionary<string, TestRecord>(StringComparer.Ordinal);
        public List<string> ListNames = new List<string>();
        public bool SawListHeader;
        public string AsyncAfterStart;
        public List<string> FatalLines = new List<string>();
        public List<string> Unterminated = new List<string>();
        public int LineCount;
    }

    public static class LogParser
    {
        static readonly Regex Prefix = new Regex(@"^\[\d{4}\.\d{2}\.\d{2}-\d{2}\.\d{2}\.\d{2}:\d{3}\]\[\s*\d+\]", RegexOptions.Compiled);
        static readonly Regex Started = new Regex(@"^LogAutomationController: Display: Test Started\. Name=\{(.*?)\} Path=\{(.*?)\}\s*$", RegexOptions.Compiled);
        static readonly Regex Completed = new Regex(@"^LogAutomationController: (?:Display|Error|Warning): Test Completed\. Result=\{(\w+)\} Name=\{(.*?)\} Path=\{(.*?)\}\s*$", RegexOptions.Compiled);
        static readonly Regex Begin = new Regex(@"^LogAutomationController: (?:Log: )?BeginEvents: (.+?)\s*$", RegexOptions.Compiled);
        static readonly Regex End = new Regex(@"^LogAutomationController: (?:Log: )?EndEvents: (.+?)\s*$", RegexOptions.Compiled);
        static readonly Regex Entry = new Regex(@"^LogAutomationController: (?:Error|Warning): (.*)$", RegexOptions.Compiled);
        static readonly Regex ListLine = new Regex(@"^LogAutomationCommandLine: Display: \t'(?<name>[^']+)'$", RegexOptions.Compiled);
        static readonly Regex Fatal = new Regex(@"Fatal error|Assertion failed|Critical error", RegexOptions.Compiled);
        static readonly Regex SourceLocation = new Regex(@"\s*\[[^\[\]]*\(\d+\)\]\s*$", RegexOptions.Compiled);

        public static string Strip(string line)
        {
            Match m = Prefix.Match(line);
            return m.Success ? line.Substring(m.Length) : line;
        }

        static bool TryTime(string line, out DateTime time)
        {
            time = DateTime.MinValue;
            if (line.Length < 25 || line[0] != '[') return false;
            return DateTime.TryParseExact(line.Substring(1, 23), "yyyy.MM.dd-HH.mm.ss:fff", CultureInfo.InvariantCulture,
                DateTimeStyles.None, out time);
        }

        public static string Normalize(string message, string projectRoot)
        {
            string text = SourceLocation.Replace(message, "");
            if (!string.IsNullOrEmpty(projectRoot))
            {
                string root = projectRoot.TrimEnd('\\', '/');
                foreach (string variant in new[] { root, root.Replace('\\', '/') })
                {
                    text = Regex.Replace(text, Regex.Escape(variant), "<root>", RegexOptions.IgnoreCase);
                }
            }
            return text.TrimEnd();
        }

        /// comparePatterns: test name -> regex for its output window (null entries / missing = no window capture).
        public static ParsedLog Parse(string path, string projectRoot, IDictionary<string, string> comparePatterns, string defaultPattern)
        {
            var log = new ParsedLog();
            if (!File.Exists(path)) return log;
            var regexCache = new Dictionary<string, Regex>();
            Regex defaultRegex = string.IsNullOrEmpty(defaultPattern) ? null : new Regex(defaultPattern, RegexOptions.Compiled);
            TestRecord window = null;
            Regex windowRegex = null;
            TestRecord events = null;
            string eventsName = null;
            bool anyStarted = false;
            using (var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var reader = new StreamReader(stream, Encoding.UTF8, true))
            {
                string raw;
                while ((raw = reader.ReadLine()) != null)
                {
                    log.LineCount++;
                    string line = Strip(raw);
                    if (Fatal.IsMatch(line)) log.FatalLines.Add(line);
                    if (eventsName != null)
                    {
                        Match end = End.Match(line);
                        if (end.Success && end.Groups[1].Value == eventsName)
                        {
                            eventsName = null; events = null;
                            continue;
                        }
                        if (events != null)
                        {
                            Match entry = Entry.Match(line);
                            if (entry.Success) events.Messages.Add(Normalize(entry.Groups[1].Value, projectRoot));
                        }
                        if (!line.StartsWith("LogAutomationController: ", StringComparison.Ordinal)) { }
                        else continue;
                    }
                    Match started = Started.Match(line);
                    if (started.Success)
                    {
                        if (eventsName != null) { log.Unterminated.Add(eventsName); eventsName = null; events = null; }
                        anyStarted = true;
                        string name = started.Groups[2].Value;
                        TestRecord record;
                        if (!log.ByName.TryGetValue(name, out record))
                        {
                            record = new TestRecord { Name = name };
                            log.ByName[name] = record; log.Tests.Add(record);
                        }
                        record.Started = true;
                        DateTime t;
                        if (TryTime(raw, out t)) record.StartedAt = t;
                        window = record;
                        windowRegex = null;
                        string pattern = null;
                        if (comparePatterns != null && comparePatterns.TryGetValue(name, out pattern) && !string.IsNullOrEmpty(pattern))
                        {
                            if (!regexCache.TryGetValue(pattern, out windowRegex))
                            {
                                windowRegex = new Regex(pattern, RegexOptions.Compiled);
                                regexCache[pattern] = windowRegex;
                            }
                        }
                        else if (comparePatterns != null) windowRegex = defaultRegex;
                        continue;
                    }
                    Match completed = Completed.Match(line);
                    if (completed.Success)
                    {
                        string name = completed.Groups[3].Value;
                        TestRecord record;
                        if (!log.ByName.TryGetValue(name, out record))
                        {
                            record = new TestRecord { Name = name };
                            log.ByName[name] = record; log.Tests.Add(record);
                        }
                        record.Completed = true;
                        record.Result = completed.Groups[1].Value;
                        DateTime t;
                        if (TryTime(raw, out t)) { record.CompletedAt = t; record.HasTimes = record.Started && record.StartedAt != DateTime.MinValue; }
                        if (window == record) { window = null; windowRegex = null; }
                        continue;
                    }
                    Match begin = Begin.Match(line);
                    if (begin.Success)
                    {
                        eventsName = begin.Groups[1].Value;
                        TestRecord record;
                        events = log.ByName.TryGetValue(eventsName, out record) && record.Completed ? record : null;
                        continue;
                    }
                    Match listed = ListLine.Match(line);
                    if (listed.Success) { log.ListNames.Add(listed.Groups["name"].Value); continue; }
                    if (line.StartsWith("LogAutomationCommandLine: Display: Found ", StringComparison.Ordinal)) log.SawListHeader = true;
                    if (anyStarted && log.AsyncAfterStart == null && line.IndexOf("AsyncBuildIndex", StringComparison.Ordinal) >= 0
                        && line.IndexOf(": Warning:", StringComparison.Ordinal) >= 0)
                    {
                        log.AsyncAfterStart = line;
                    }
                    if (window != null && windowRegex != null && windowRegex.IsMatch(line)) window.Window.Add(line);
                }
            }
            if (eventsName != null) log.Unterminated.Add(eventsName);
            return log;
        }
    }
}
'@
}

# ---------------------------------------------------------------------------------------------------------------------
# State and small helpers
# ---------------------------------------------------------------------------------------------------------------------
class GateExit : System.Exception {
    [int] $Code
    GateExit([int] $code, [string] $message) : base($message) { $this.Code = $code }
}

$script:Summary = [ordered]@{
    runId = ''; tier = $Tier; dryRun = [bool]$DryRun; status = 'running'; exitCode = -1
    projectRoot = ''; gitHead = $null; gitDirty = $null; engine = $Engine; engineVersion = $null; engineCL = $null
    deterministicFlags = $true; gitCheck = 'ok'; buildIdCheck = $null; buildIdEngine = $null; buildIdProject = $null; maxUnreal = 1; lockWaitSec = 0.0; foreignUnrealSeen = @()
    tiers = @(); sims = @(); build = $null; loadPctAvg = $null; messages = @()
}
$script:RunDir = $null
$script:LoadSamples = New-Object System.Collections.Generic.List[double]
$script:ActiveProcs = New-Object System.Collections.Generic.List[object]
$script:HeldLocks = New-Object System.Collections.Generic.List[object]
$script:GitAvailable = $false
$script:Completed = $false
$script:AllFailed = New-Object System.Collections.Generic.List[string]
$script:TierResults = @{}

function Write-Gate([string] $Message) { Write-Host "[gate] $Message" }
function Stop-Gate([int] $Code, [string] $Message) { throw [GateExit]::new($Code, $Message) }
function Add-SummaryMessage([string] $Message) { $script:Summary.messages = @($script:Summary.messages) + $Message; Write-Gate $Message }

function Quote-Arg([string] $Arg) {
    if ($Arg.Length -gt 0 -and $Arg -notmatch '[\s"]') { return $Arg }
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.Append('"')
    $slashes = 0
    foreach ($c in $Arg.ToCharArray()) {
        if ($c -eq '\') { $slashes++; continue }
        if ($c -eq '"') { [void]$sb.Append('\' * ($slashes * 2 + 1)); [void]$sb.Append('"') }
        else { [void]$sb.Append('\' * $slashes); [void]$sb.Append($c) }
        $slashes = 0
    }
    [void]$sb.Append('\' * ($slashes * 2))
    [void]$sb.Append('"')
    return $sb.ToString()
}
function Join-Args([string[]] $ArgList) { return (($ArgList | ForEach-Object { Quote-Arg $_ }) -join ' ') }

function Invoke-Git([string[]] $GitArgs) {
    try { $r = [RunGate.Native]::RunCapture('git', (Join-Args (@('-C', $script:Root) + $GitArgs)), $script:Root, 120000) }
    catch { return [pscustomobject]@{ Code = -1; Out = ''; Err = $_.Exception.Message } }
    return [pscustomobject]@{ Code = [int]$r[0]; Out = $r[1]; Err = $r[2] }
}

function Write-Utf8([string] $Path, [string] $Text) { [IO.File]::WriteAllText($Path, $Text, (New-Object System.Text.UTF8Encoding($false))) }

function Split-List([string[]] $Values, [string] $Pattern = '[,+]') {
    $out = @()
    foreach ($v in $Values) { if ($null -ne $v) { $out += @($v -split $Pattern | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne '' }) } }
    return , $out
}

function Sample-Load {
    try {
        $avg = (Get-CimInstance -ClassName Win32_Processor -ErrorAction Stop | Measure-Object -Property LoadPercentage -Average).Average
        if ($null -ne $avg) { $script:LoadSamples.Add([double]$avg) }
    }
    catch { }
}

function ConvertFrom-JsonLarge([string] $Text) {
    if ($PSVersionTable.PSVersion.Major -ge 6) { return ($Text | ConvertFrom-Json) }
    Add-Type -AssemblyName System.Web.Extensions
    $serializer = New-Object System.Web.Script.Serialization.JavaScriptSerializer
    $serializer.MaxJsonLength = [int]::MaxValue
    $serializer.RecursionLimit = 1000
    return $serializer.DeserializeObject($Text)
}
function Get-JsonField($Object, [string] $Key) {
    if ($null -eq $Object) { return $null }
    if ($Object -is [System.Collections.IDictionary]) { if ($Object.Keys -contains $Key) { return $Object[$Key] } return $null }
    $p = $Object.PSObject.Properties[$Key]
    if ($p) { return $p.Value } return $null
}

# ---------------------------------------------------------------------------------------------------------------------
# Locks (§1.5)
# ---------------------------------------------------------------------------------------------------------------------
function Open-LockFile([string] $Path) {
    try { return [IO.File]::Open($Path, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None) }
    catch [System.IO.IOException] { return $null }
    catch [System.UnauthorizedAccessException] { return $null }
}

function Get-SlotPaths {
    $paths = @($script:LockFile)
    $dir = Split-Path -Parent $script:LockFile
    $base = [IO.Path]::GetFileNameWithoutExtension($script:LockFile)
    $ext = [IO.Path]::GetExtension($script:LockFile)
    for ($k = 1; $k -lt $script:MaxUnreal; $k++) { $paths += (Join-Path $dir "$base.slot$k$ext") }
    return , $paths
}

# Run-Gate processes that hold (or held) an Unreal slot: their owner files beside the slot locks name a live pid.
function Get-GatePids {
    $pids = @{}
    $pids[$PID] = $true
    $dir = Split-Path -Parent $script:LockFile
    $base = [IO.Path]::GetFileNameWithoutExtension($script:LockFile)
    if ($dir -and (Test-Path -LiteralPath $dir)) {
        foreach ($f in @(Get-ChildItem -LiteralPath $dir -Filter "$base*.owner.json" -File -ErrorAction SilentlyContinue)) {
            try {
                $p = [int](Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json).pid
                if ($p -gt 0 -and (Get-Process -Id $p -ErrorAction SilentlyContinue)) { $pids[$p] = $true }
            }
            catch { }
        }
    }
    return $pids
}

# Your UnrealEditor* processes that no Run-Gate launched (an editor, another tool). Unreals descended from a Run-Gate
# that holds a slot are counted by the slots instead. A sandboxed gate (slot locks outside the shared lock directory,
# as in the Pester suites) only counts Unreal processes running from under its own -Engine.
function Get-ForeignUnreal {
    $mine = [RunGate.Native]::CurrentSid()
    $own = @(); foreach ($ap in $script:ActiveProcs.ToArray()) { $own += $ap.Id }
    $candidates = @()
    foreach ($p in @(Get-Process -Name 'UnrealEditor*' -ErrorAction SilentlyContinue)) {
        if ($own -contains $p.Id) { continue }
        if ([RunGate.Native]::OwnerSid($p.Id) -ne $mine) { continue }
        if ($script:SandboxEngineRoot) {
            $image = $null
            try { $image = $p.Path } catch { }
            if (-not $image -or -not $image.StartsWith($script:SandboxEngineRoot, [StringComparison]::OrdinalIgnoreCase)) { continue }
        }
        $candidates += $p
    }
    if ($candidates.Count -eq 0) { return , @() }
    $gatePids = Get-GatePids
    $parent = @{}
    try { foreach ($w in @(Get-CimInstance -ClassName Win32_Process -Property ProcessId, ParentProcessId -ErrorAction Stop)) { $parent[[int]$w.ProcessId] = [int]$w.ParentProcessId } }
    catch { }
    $found = @()
    foreach ($p in $candidates) {
        $cur = $p.Id; $owned = $false
        for ($hops = 0; $hops -lt 16 -and $parent.ContainsKey($cur); $hops++) {
            $cur = $parent[$cur]
            if ($gatePids.ContainsKey($cur)) { $owned = $true; break }
        }
        if (-not $owned) { $found += $p }
    }
    return , $found
}

function Describe-Foreign($Procs) {
    $lines = @()
    foreach ($p in $Procs) {
        $cmd = ''
        try { $cmd = (Get-CimInstance Win32_Process -Filter "ProcessId = $($p.Id)" -ErrorAction Stop).CommandLine } catch { }
        $lines += "pid $($p.Id) $($p.ProcessName): $cmd"
    }
    return $lines
}

function Release-Lock($Lock) {
    if ($null -eq $Lock) { return }
    if ($Lock.OwnerFile) { Remove-Item -LiteralPath $Lock.OwnerFile -Force -ErrorAction SilentlyContinue }
    if ($Lock.Stream) { $Lock.Stream.Dispose(); $Lock.Stream = $null }
    [void]$script:HeldLocks.Remove($Lock)
}

# Takes the first free lock of $Paths (the Unreal slots, or one build.lock). -NoWait returns $null instead of waiting.
# With $CheckForeign, foreign Unreal processes count against the slots: a slot is taken only while the free slots
# outnumber them (so with one slot, any foreign Unreal waits, as before).
function Acquire-Lock([string[]] $Paths, [string] $What, [bool] $CheckForeign, [bool] $NoWait = $false) {
    foreach ($p in $Paths) { $dir = Split-Path -Parent $p; if ($dir) { New-Item -ItemType Directory -Force -Path $dir | Out-Null } }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $limit = [double]$LockWaitMin * 60.0
    $lastReport = -60.0
    $rng = New-Object System.Random
    while ($true) {
        $foreign = @()
        if ($CheckForeign) { $foreign = Get-ForeignUnreal; Add-ForeignSeen $foreign }
        if ($foreign.Count -lt $Paths.Count) {
            $opened = New-Object System.Collections.Generic.List[object]
            foreach ($Path in $Paths) {
                $s = Open-LockFile $Path
                if ($s) { $opened.Add([pscustomobject]@{ Path = $Path; Stream = $s }) }
                if ($opened.Count -gt $foreign.Count) { break }
            }
            if ($opened.Count -gt $foreign.Count -and $CheckForeign) { $foreign = Get-ForeignUnreal; Add-ForeignSeen $foreign }
            $take = $null
            if ($opened.Count -gt $foreign.Count) { $take = $opened[0] }
            foreach ($o in $opened) { if ($o -ne $take) { $o.Stream.Dispose() } }
            if ($take) {
                $Path = $take.Path
                $stream = $take.Stream
                $ownerFile = "$Path.owner.json"
                if (Test-Path -LiteralPath $ownerFile) {
                    $stalePid = '?'
                    try { $stalePid = (Get-Content -LiteralPath $ownerFile -Raw | ConvertFrom-Json).pid } catch { }
                    Write-Gate "stale owner file from pid $stalePid ignored"
                }
                $owner = [ordered]@{
                    pid = $PID; host = $env:COMPUTERNAME; user = $env:USERNAME; projectRoot = $script:Root
                    runId = $script:Summary.runId; tier = $What; startedUtc = [DateTime]::UtcNow.ToString('o')
                    commandLine = [Environment]::CommandLine
                }
                Write-Utf8 $ownerFile ($owner | ConvertTo-Json)
                $script:Summary.lockWaitSec = [math]::Round([double]$script:Summary.lockWaitSec + $timer.Elapsed.TotalSeconds, 1)
                $lock = [pscustomobject]@{ Stream = $stream; OwnerFile = $ownerFile; Path = $Path }
                $script:HeldLocks.Add($lock)
                return $lock
            }
        }
        if ($NoWait) { return $null }
        $elapsed = $timer.Elapsed.TotalSeconds
        if ($elapsed - $lastReport -ge 60.0) {
            $lastReport = $elapsed
            if ($foreign.Count -gt 0) { Write-Gate ("waiting: $($foreign.Count) foreign Unreal for $($Paths.Count) slot(s): " + ((Describe-Foreign $foreign) -join '; ') + " (slots held by: $(Get-LockOwners $Paths))") }
            else { Write-Gate "waiting for $($Paths -join ', ') held by: $(Get-LockOwners $Paths)" }
        }
        $remaining = $limit - $elapsed
        if ($remaining -le 0) { Stop-LockTimeout $Paths $foreign }
        $interval = 8.0 + 4.0 * $rng.NextDouble()
        Start-Sleep -Milliseconds ([int](1000 * [math]::Min($interval, $remaining)))
        # Polls inside the last 3 s of the wait are skipped: the wait has effectively expired.
        if ($limit - $timer.Elapsed.TotalSeconds -lt 3.0) { Stop-LockTimeout $Paths $foreign }
    }
}

function Add-ForeignSeen($Foreign) {
    foreach ($f in @($Foreign)) {
        if (@($script:Summary.foreignUnrealSeen) -notcontains $f.Id) { $script:Summary.foreignUnrealSeen = @($script:Summary.foreignUnrealSeen) + $f.Id }
    }
}

function Get-LockOwners([string[]] $Paths) {
    $texts = @()
    foreach ($p in $Paths) {
        $o = "$p.owner.json"
        $texts += if (Test-Path -LiteralPath $o) { (Get-Content -LiteralPath $o -Raw -ErrorAction SilentlyContinue) } else { "$p (no owner file)" }
    }
    return ($texts -join ' ')
}

function Stop-LockTimeout([string[]] $Paths, $Foreign) {
    $details = Get-LockOwners $Paths
    if ($Foreign -and @($Foreign).Count -gt 0) { $details = "foreign Unreal: " + ((Describe-Foreign $Foreign) -join '; ') + " $details" }
    $script:Summary.lockOwner = $details
    Stop-Gate 4 "timed out after $LockWaitMin min waiting for $($Paths -join ', '). $details"
}

# ---------------------------------------------------------------------------------------------------------------------
# Engine, project and test enumeration
# ---------------------------------------------------------------------------------------------------------------------
function Assert-Environment {
    $script:EditorExe = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
    $script:BuildBat = Join-Path $Engine 'Engine\Build\BatchFiles\Build.bat'
    if (-not (Test-Path -LiteralPath $script:EditorExe -PathType Leaf)) { Stop-Gate 3 "engine missing: $($script:EditorExe) not found" }
    if (-not (Test-Path -LiteralPath $script:BuildBat -PathType Leaf)) { Stop-Gate 3 "engine missing: $($script:BuildBat) not found" }
    $versionFile = Join-Path $Engine 'Engine\Build\Build.version'
    if (-not (Test-Path -LiteralPath $versionFile)) { Stop-Gate 3 "engine missing: $versionFile not found" }
    $version = Get-Content -LiteralPath $versionFile -Raw | ConvertFrom-Json
    $script:Summary.engineVersion = "$($version.MajorVersion).$($version.MinorVersion).$($version.PatchVersion)"
    $script:Summary.engineCL = [string]$version.Changelist
    $uproject = Get-ChildItem -LiteralPath $script:Root -Filter '*.uproject' -File -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $uproject) { Stop-Gate 3 "no .uproject in $($script:Root)" }
    $script:UProject = $uproject.FullName
    $association = [string](Get-Content -LiteralPath $script:UProject -Raw | ConvertFrom-Json).EngineAssociation
    if ($association -ne "$($version.MajorVersion).$($version.MinorVersion)") {
        Stop-Gate 3 "engine $($script:Summary.engineVersion) does not match the project's EngineAssociation $association"
    }
}

function Get-ScannedTests {
    $names = New-Object System.Collections.Generic.List[string]
    $seen = @{}
    $regexes = @(
        [regex]'IMPLEMENT_(?:SIMPLE|COMPLEX|CUSTOM_SIMPLE)_AUTOMATION_TEST\s*\(\s*\w+\s*,\s*"([^"]+)"',
        [regex]'BEGIN_DEFINE_SPEC\s*\(\s*\w+\s*,\s*"([^"]+)"')
    $source = Join-Path $script:Root 'Source'
    foreach ($file in @(Get-ChildItem -LiteralPath $source -Recurse -Filter '*.cpp' -File -ErrorAction SilentlyContinue | Sort-Object FullName)) {
        $text = [IO.File]::ReadAllText($file.FullName)
        foreach ($rx in $regexes) {
            foreach ($m in $rx.Matches($text)) {
                $n = $m.Groups[1].Value
                if ($seen.ContainsKey($n)) { Stop-Gate 2 "duplicate automation test name $n ($($seen[$n]) and $($file.Name))" }
                $seen[$n] = $file.Name
                $names.Add($n)
            }
        }
    }
    return , $names.ToArray()
}

function Get-Quarantine {
    $q = @($QuarantineSet)
    if ($IncludeTapeTests) { $q = @($q | Where-Object { -not $TapeTests.Contains($_) }) }
    return , $q
}

function Test-FilterMatch([string] $Filter, [string] $TestName) {
    $f = $Filter
    $fromStart = $f.StartsWith('^'); if ($fromStart) { $f = $f.Substring(1) }
    $toEnd = $f.EndsWith('$'); if ($toEnd) { $f = $f.Substring(0, $f.Length - 1) }
    $n = $TestName.ToLowerInvariant(); $f = $f.ToLowerInvariant()
    if ($fromStart -and $toEnd) { return $n -eq $f }
    if ($fromStart) { return $n.StartsWith($f) }
    if ($toEnd) { return $n.EndsWith($f) }
    return $n.Contains($f)
}

# Expands user filters into exact names; Quarantine never runs and Slow only by its exact full name.
function Expand-Filters([string[]] $Filters, [string[]] $Scanned) {
    $result = New-Object System.Collections.Generic.List[string]
    $quarantine = Get-Quarantine
    $droppedQ = @(); $droppedSlow = @()
    foreach ($filter in $Filters) {
        $matched = @($Scanned | Where-Object { Test-FilterMatch $filter $_ })
        if ($matched.Count -eq 0) { Stop-Gate 2 "filter '$filter' matches no test" }
        foreach ($n in $matched) {
            if ($quarantine -contains $n) { $droppedQ += $n; continue }
            $exact = $filter.TrimStart('^').TrimEnd('$')
            if ($SlowSet -contains $n -and $exact -ne $n) { $droppedSlow += $n; continue }
            if (-not $result.Contains($n)) { $result.Add($n) }
        }
    }
    if ($result.Count -eq 0) {
        if ($droppedQ.Count -gt 0) { Stop-Gate 2 "the filters match only quarantined tests ($($droppedQ -join ', ')); use -Tier Known" }
        Stop-Gate 2 "the filters match only slow tests; name them exactly or use -Tier Slow"
    }
    if ($droppedQ.Count -gt 0) { Write-Gate "not run (quarantine): $(($droppedQ | Select-Object -Unique) -join ', ')" }
    if ($droppedSlow.Count -gt 0) { Write-Gate "not run (slow; name exactly to include): $(($droppedSlow | Select-Object -Unique) -join ', ')" }
    return , $result.ToArray()
}

# ---------------------------------------------------------------------------------------------------------------------
# Build (§1.8)
# ---------------------------------------------------------------------------------------------------------------------
function Get-MakefileBins {
    $dir = Join-Path $script:Root 'Intermediate\Build\Win64'
    if (-not (Test-Path -LiteralPath $dir)) { return @() }
    return @(Get-ChildItem -LiteralPath $dir -Recurse -Filter 'Makefile.bin' -File -ErrorAction SilentlyContinue)
}

function Restore-NonUnityConfig {
    $gate = Join-Path $script:Root 'Saved\Gate'
    $xml = Join-Path $script:Root 'Saved\UnrealBuildTool\BuildConfiguration.xml'
    $backup = "$xml.gate-backup"
    if (Test-Path -LiteralPath $backup) { Move-Item -LiteralPath $backup -Destination $xml -Force }
    elseif (Test-Path -LiteralPath $xml) { Remove-Item -LiteralPath $xml -Force }
    Get-MakefileBins | Remove-Item -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath (Join-Path $gate 'nonunity.active') -Force -ErrorAction SilentlyContinue
}

function Get-UnityScopeModules {
    $modules = @()
    $source = Join-Path $script:Root 'Source'
    foreach ($dir in @(Get-ChildItem -LiteralPath $source -Directory -ErrorAction SilentlyContinue)) {
        if (-not (Get-ChildItem -LiteralPath $dir.FullName -Filter '*.Build.cs' -File -ErrorAction SilentlyContinue)) { continue }
        $cpp = @(Get-ChildItem -LiteralPath $dir.FullName -Recurse -Filter '*.cpp' -File -ErrorAction SilentlyContinue).Count
        if ($cpp -ge $MinGameModuleSourceFilesForUnityBuild) { $modules += $dir.Name }
    }
    return , $modules
}

function Get-ActionText($Action) {
    $parts = @([string](Get-JsonField $Action 'CommandArguments'))
    $rsp = Get-JsonField $Action 'ResponseFileContents'
    if ($rsp) { $parts += @($rsp | ForEach-Object { [string]$_ }) }
    foreach ($m in [regex]::Matches($parts[0], '@"?([^"\s]+\.rsp)"?')) {
        $file = $m.Groups[1].Value
        if (Test-Path -LiteralPath $file) { $parts += [IO.File]::ReadAllText($file) }
    }
    return (($parts -join "`n") -replace '/', '\')
}

function Invoke-Build([string[]] $Targets) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $buildDir = Join-Path $script:RunDir 'build'
    New-Item -ItemType Directory -Force -Path $buildDir | Out-Null
    $gateDir = Join-Path $script:Root 'Saved\Gate'
    $buildLock = Acquire-Lock (Join-Path $gateDir 'build.lock') 'Build' $false
    $nonUnityStarted = $false
    $info = [ordered]@{ targets = @($Targets); actions = 0; wallSec = 0; adaptiveUnity = $false; projectWarnings = 0; engineWarnings = 0; nonUnity = [bool]$NonUnity }
    $script:Summary.build = $info
    $jobs = New-Object RunGate.JobGroup
    $script:ActiveProcs.Add($jobs)
    try {
        if (Test-Path -LiteralPath (Join-Path $gateDir 'nonunity.active')) {
            Write-Gate 'recovering from an interrupted -NonUnity build (nonunity.active)'
            Restore-NonUnityConfig
        }
        if ($NonUnity) {
            $nonUnityStarted = $true
            Write-Utf8 (Join-Path $gateDir 'nonunity.active') ([DateTime]::UtcNow.ToString('o'))
            $ubtDir = Join-Path $script:Root 'Saved\UnrealBuildTool'
            New-Item -ItemType Directory -Force -Path $ubtDir | Out-Null
            $xml = Join-Path $ubtDir 'BuildConfiguration.xml'
            if (Test-Path -LiteralPath $xml) { Copy-Item -LiteralPath $xml -Destination "$xml.gate-backup" -Force }
            Write-Utf8 $xml @'
<?xml version="1.0" encoding="utf-8"?>
<Configuration xmlns="https://www.unrealengine.com/BuildConfiguration">
  <ModuleConfiguration>
    <DisableUnityBuild>
      <Item>HurlingGame</Item>
      <Item>HurlingGameEditor</Item>
    </DisableUnityBuild>
  </ModuleConfiguration>
</Configuration>
'@
            Get-MakefileBins | Remove-Item -Force
        }
        $scope = Get-UnityScopeModules
        $rootPattern = [regex]::Escape(($script:Root.TrimEnd('\') -replace '/', '\'))
        $workers = if ($BuildWorkers -gt 0) { $BuildWorkers } elseif ($env:HURL_BUILD_WORKERS) { [int]$env:HURL_BUILD_WORKERS } else { 8 }
        $warnings = New-Object System.Collections.Generic.List[string]
        foreach ($target in $Targets) {
            $actionsJson = Join-Path $buildDir "actions-$target.json"
            $exportLog = Join-Path $buildDir 'export.log'
            # -Key=path arguments are always quoted whole: cmd.exe splits unquoted arguments at '='.
            $batArgs = "$target Win64 Development `"-Project=$($script:UProject)`" -WaitMutex -NoUBA -DisableAdaptiveUnity `"-WriteOutdatedActions=$actionsJson`""
            $cmdLine = '/d /s /c "' + (Quote-Arg $script:BuildBat) + ' ' + $batArgs + ' >> ' + (Quote-Arg $exportLog) + ' 2>&1"'
            Write-Gate "export $target"
            $p = $jobs.Start($env:ComSpec, $cmdLine, $script:Root, $null)
            try {
                $p.WaitForExit()
                $exportExit = $p.ExitCode
            }
            finally { $p.Dispose() }
            if ($exportExit -ne 0) {
                $tail = if (Test-Path -LiteralPath $exportLog) { (Get-Content -LiteralPath $exportLog -Tail 40) -join "`n" } else { '' }
                Stop-Gate 5 "UBT export of $target failed (exit $exportExit).`n$tail"
            }
            if (-not (Test-Path -LiteralPath $actionsJson)) { Write-Gate "$target is up to date (no actions file)"; continue }
            $graph = ConvertFrom-JsonLarge ([IO.File]::ReadAllText($actionsJson))
            $actions = @(Get-JsonField $graph 'Actions')
            $info.actions += $actions.Count
            # Adaptive-unity / non-unity assertions.
            foreach ($action in $actions) {
                $text = Get-ActionText $action
                if ($NonUnity) {
                    if ($text -match 'Module\.HurlingGame\.(?!gen\.)[0-9A-Za-z_]+\.cpp(?![.\w])') {
                        Stop-Gate 5 "non-unity build still compiles a HurlingGame unity file: $($Matches[0])"
                    }
                }
                else {
                    foreach ($module in $scope) {
                        $rx = $rootPattern + '\\Source\\' + [regex]::Escape($module) + '\\[^"\r\n]*?\.cpp(?![.\w])'
                        if ($text -match $rx) { Stop-Gate 5 "adaptive unity still active: $($Matches[0]) is compiled outside its unity file" }
                    }
                }
            }
            Invoke-Actions $jobs $actions (Get-JsonField $graph 'Environment') $buildDir $workers $warnings
        }
        $projectWarnings = @($warnings | Where-Object { ($_ -replace '/', '\') -match ($rootPattern + '\\Source\\') })
        $info.projectWarnings = $projectWarnings.Count
        $info.engineWarnings = $warnings.Count - $projectWarnings.Count
        Write-Utf8 (Join-Path $buildDir 'warnings.txt') (($warnings | ForEach-Object { $_ }) -join "`r`n")
        if ($projectWarnings.Count -gt 0) { Stop-Gate 5 "$($projectWarnings.Count) project warning(s):`n$(($projectWarnings | Select-Object -First 20) -join "`n")" }
        if ($NonUnity) { Write-Utf8 (Join-Path $gateDir 'nonunity.built') ([DateTime]::UtcNow.ToString('o')) }
        else { Remove-Item -LiteralPath (Join-Path $gateDir 'nonunity.built') -Force -ErrorAction SilentlyContinue }
        Write-Gate "build OK: $($info.actions) actions, $([math]::Round($timer.Elapsed.TotalSeconds))s"
    }
    finally {
        # Kill UBT and any compile/link still running before the non-unity config they read is restored.
        $jobs.Dispose()
        [void]$script:ActiveProcs.Remove($jobs)
        if ($nonUnityStarted) { Restore-NonUnityConfig }
        $info.wallSec = [math]::Round($timer.Elapsed.TotalSeconds, 1)
        Release-Lock $buildLock
    }
}

function Invoke-Actions($Jobs, $Actions, $Environment, [string] $BuildDir, [int] $Workers, $Warnings) {
    if ($Actions.Count -eq 0) { return }
    $envMap = New-Object 'System.Collections.Generic.Dictionary[string,string]'
    if ($Environment) {
        $pairs = if ($Environment -is [System.Collections.IDictionary]) { $Environment.GetEnumerator() } else { $Environment.PSObject.Properties | ForEach-Object { [pscustomobject]@{ Key = $_.Name; Value = $_.Value } } }
        foreach ($pair in $pairs) { $envMap[[string]$pair.Key] = [string]$pair.Value }
    }
    $byId = @{}
    foreach ($a in $Actions) { $byId[[string](Get-JsonField $a 'Id')] = $a }
    $done = @{}
    $pending = New-Object System.Collections.Generic.List[object]
    foreach ($a in $Actions) { $pending.Add($a) }
    $running = @{}
    $failed = $null
    while (($pending.Count -gt 0 -and -not $failed) -or $running.Count -gt 0) {
        foreach ($id in @($running.Keys)) {
            $r = $running[$id]
            if ($r.Process.HasExited) {
                $r.Process.WaitForExit()
                $exit = $r.Process.ExitCode
                $r.Process.Dispose()
                $done[$id] = $exit
                $running.Remove($id)
                if (Test-Path -LiteralPath $r.Log) {
                    foreach ($line in [IO.File]::ReadAllLines($r.Log)) { if ($line -match '\bwarning\b' -and $line -notmatch '\bnote\b:') { $Warnings.Add($line) } }
                }
                if ($exit -ne 0 -and -not $failed) { $failed = $r }
            }
        }
        if (-not $failed) {
            $ready = @($pending | Where-Object {
                    $ok = $true
                    foreach ($pre in @(Get-JsonField $_ 'PrerequisiteActions')) {
                        $k = [string]$pre
                        if ($byId.ContainsKey($k) -and -not ($done.ContainsKey($k) -and $done[$k] -eq 0)) { $ok = $false; break }
                    }
                    $ok
                })
            foreach ($a in $ready) {
                if ($running.Count -ge $Workers) { break }
                $id = [string](Get-JsonField $a 'Id')
                [void]$pending.Remove($a)
                $log = Join-Path $BuildDir "a$id.log"
                $command = (Quote-Arg ([string](Get-JsonField $a 'CommandPath'))) + ' ' + [string](Get-JsonField $a 'CommandArguments')
                $wd = [string](Get-JsonField $a 'WorkingDirectory')
                $proc = $Jobs.Start($env:ComSpec, ('/d /s /c "' + $command + ' > ' + (Quote-Arg $log) + ' 2>&1"'), $wd, $envMap)
                $running[$id] = [pscustomobject]@{ Process = $proc; Log = $log; Action = $a }
            }
            if ($running.Count -eq 0 -and $pending.Count -gt 0 -and $ready.Count -eq 0) { Stop-Gate 5 'build deadlock: no ready actions' }
        }
        Start-Sleep -Milliseconds 200
    }
    if ($failed) {
        $desc = [string](Get-JsonField $failed.Action 'StatusDescription')
        $tail = if (Test-Path -LiteralPath $failed.Log) { (Get-Content -LiteralPath $failed.Log -Tail 60) -join "`n" } else { '' }
        Stop-Gate 5 "build action failed: $desc`n$tail"
    }
}

function Assert-FreshBinaries {
    $bin = Join-Path $script:Root 'Binaries\Win64'
    $gameDll = Join-Path $bin 'UnrealEditor-HurlingGame.dll'
    $edDll = Join-Path $bin 'UnrealEditor-HurlingGameEditor.dll'
    foreach ($dll in @($gameDll, $edDll)) { if (-not (Test-Path -LiteralPath $dll)) { Stop-Gate 3 "module DLL missing: $dll (run -Tier Build)" } }
    $gate = Join-Path $script:Root 'Saved\Gate'
    if ((Test-Path -LiteralPath (Join-Path $gate 'nonunity.active')) -or (Test-Path -LiteralPath (Join-Path $gate 'nonunity.built'))) {
        Stop-Gate 5 'binaries are non-unity; run -Tier Build'
    }
    $gameTime = (Get-Item -LiteralPath $gameDll).LastWriteTimeUtc
    $edTime = (Get-Item -LiteralPath $edDll).LastWriteTimeUtc
    foreach ($check in @(@{ Dir = 'Source\HurlingGame'; Time = $gameTime; Dll = $gameDll }, @{ Dir = 'Source\HurlingGameEditor'; Time = $edTime; Dll = $edDll })) {
        $dir = Join-Path $script:Root $check.Dir
        if (-not (Test-Path -LiteralPath $dir)) { continue }
        $newer = Get-ChildItem -LiteralPath $dir -Recurse -File | Where-Object { $_.LastWriteTimeUtc -gt $check.Time } | Select-Object -First 1
        if ($newer) { Stop-Gate 5 "build required: $($newer.FullName) is newer than $($check.Dll)" }
    }
    $older = if ($gameTime -lt $edTime) { $gameTime } else { $edTime }
    $target = Get-ChildItem -LiteralPath (Join-Path $script:Root 'Source') -Filter '*.Target.cs' -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTimeUtc -gt $older } | Select-Object -First 1
    if ($target) { Stop-Gate 5 "build required: $($target.FullName) is newer than the module DLLs" }
}

# PR B §4.2: the project's UnrealEditor.modules BuildId must equal the engine's (5.8 DLLs look "fresh" under 5.9 by
# timestamps alone). A missing file skips the check; an unreadable one, or a mismatch, is exit 5.
function Read-ModulesBuildId([string] $Path) {
    $text = $null
    try { $text = [IO.File]::ReadAllText($Path) } catch { return @{ Error = "cannot read: $($_.Exception.Message)" } }
    $json = $null
    try { $json = $text | ConvertFrom-Json -ErrorAction Stop } catch { return @{ Error = 'invalid JSON' } }
    if ($null -eq $json -or $json -isnot [System.Management.Automation.PSCustomObject]) { return @{ Error = 'not a JSON object' } }
    $prop = $json.PSObject.Properties['BuildId']
    if (-not $prop) { return @{ Error = 'no BuildId key' } }
    if ($null -eq $prop.Value) { return @{ Error = 'BuildId is null'; Raw = $null } }
    $raw = [string]$prop.Value
    if ([string]::IsNullOrWhiteSpace($raw)) { return @{ Error = 'BuildId is empty'; Raw = $raw } }
    return @{ Error = $null; Raw = $raw }
}

function Test-BuildId([bool] $ReportOnly = $false) {
    $engineFile = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor.modules'
    $projectFile = Join-Path $script:Root 'Binaries\Win64\UnrealEditor.modules'
    $script:Summary.buildIdEngine = $null
    $script:Summary.buildIdProject = $null
    foreach ($file in @($engineFile, $projectFile)) {
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
            $script:Summary.buildIdCheck = 'skipped'
            Write-Gate "buildId check skipped: $file missing"
            return
        }
    }
    $e = Read-ModulesBuildId $engineFile
    $p = Read-ModulesBuildId $projectFile
    if ($e.ContainsKey('Raw')) { $script:Summary.buildIdEngine = $e.Raw }
    if ($p.ContainsKey('Raw')) { $script:Summary.buildIdProject = $p.Raw }
    foreach ($pair in @(@($engineFile, $e), @($projectFile, $p))) {
        if ($pair[1].Error) {
            $script:Summary.buildIdCheck = 'invalid'
            if ($ReportOnly) { Write-Gate "buildId check: $($pair[0]) is unreadable ($($pair[1].Error))"; return }
            Stop-Gate 5 "buildId check: $($pair[0]) is unreadable ($($pair[1].Error))"
        }
    }
    if (-not [string]::Equals($p.Raw.Trim(), $e.Raw.Trim(), [StringComparison]::Ordinal)) {
        $script:Summary.buildIdCheck = 'mismatch'
        $message = "binaries built for BuildId $($p.Raw.Trim()), engine is $($e.Raw.Trim()); run -Tier Build"
        if ($ReportOnly) { Write-Gate "buildId check: $message"; return }
        Stop-Gate 5 $message
    }
    $script:Summary.buildIdCheck = 'ok'
    Write-Gate "buildId check ok ($($e.Raw.Trim()))"
}

# ---------------------------------------------------------------------------------------------------------------------
# -Tier Tool (PR B §4.3)
# ---------------------------------------------------------------------------------------------------------------------
function ConvertTo-RepoPath([string] $Path) {
    $p = $Path.Trim() -replace '\\', '/'
    while ($p.StartsWith('./')) { $p = $p.Substring(2) }
    return $p
}

# Validates -ToolScript, -ToolArgs and -AllowChanges (exit 2) and returns the script path and the child's arguments.
function Resolve-ToolLaunch {
    $tools = [IO.Path]::GetFullPath((Join-Path $script:Root 'Tools')).TrimEnd('\') + '\'
    $full = $null
    try {
        $full = if ([IO.Path]::IsPathRooted($ToolScript)) { [IO.Path]::GetFullPath($ToolScript) } else { [IO.Path]::GetFullPath((Join-Path $script:Root $ToolScript)) }
    }
    catch { Stop-Gate 2 "-ToolScript '$ToolScript' is not a valid path" }
    if (-not $full.StartsWith($tools, [StringComparison]::OrdinalIgnoreCase)) { Stop-Gate 2 "-ToolScript must be a script under $tools (got $full)" }
    if ([IO.Path]::GetExtension($full) -ine '.ps1') { Stop-Gate 2 "-ToolScript must be a .ps1 file (got $full)" }
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) { Stop-Gate 2 "-ToolScript not found: $full" }
    $tokens = $null; $errors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile($full, [ref]$tokens, [ref]$errors)
    $hasEngine = $false
    if ($ast.ParamBlock) { foreach ($prm in $ast.ParamBlock.Parameters) { if ($prm.Name.VariablePath.UserPath -ieq 'Engine') { $hasEngine = $true } } }
    if (-not $hasEngine) { Stop-Gate 2 "tool must accept -Engine: $full has no Engine parameter" }
    $engineFull = [IO.Path]::GetFullPath($Engine).TrimEnd('\')
    $childArgs = @($ToolArgs | ForEach-Object { [string]$_ })
    $hasEngineArg = $false
    for ($i = 0; $i -lt $childArgs.Count; $i++) {
        $value = $null
        if ($childArgs[$i] -ieq '-Engine') {
            if ($i + 1 -ge $childArgs.Count) { Stop-Gate 2 '-ToolArgs has -Engine without a value' }
            $value = $childArgs[$i + 1]
        }
        elseif ($childArgs[$i] -match '^(?i)-Engine:(.*)$') { $value = $Matches[1] }
        else { continue }
        $hasEngineArg = $true
        $valueFull = $null
        try { $valueFull = [IO.Path]::GetFullPath($value).TrimEnd('\') } catch { Stop-Gate 2 "-ToolArgs -Engine '$value' is not a valid path" }
        if ($valueFull -ine $engineFull) { Stop-Gate 2 "-ToolArgs -Engine $valueFull differs from Run-Gate's -Engine $engineFull" }
    }
    if (-not $hasEngineArg) { $childArgs += @('-Engine', $engineFull) }
    $allow = @()
    foreach ($entry in @($AllowChanges)) {
        $raw = [string]$entry
        $norm = ConvertTo-RepoPath $raw
        if (-not $norm) { Stop-Gate 2 '-AllowChanges has an empty entry' }
        if ($norm -match '[*?\[]') { Stop-Gate 2 "-AllowChanges '$raw': wildcards are not allowed" }
        if ($norm.StartsWith('/') -or $norm -match '^[A-Za-z]:' -or [IO.Path]::IsPathRooted($raw.Trim())) { Stop-Gate 2 "-AllowChanges '$raw' must be a repo-relative path" }
        if (@($norm -split '/') -contains '..') { Stop-Gate 2 "-AllowChanges '$raw' must not contain '..'" }
        $allow += $norm
    }
    return [pscustomobject]@{ Script = $full; Args = $childArgs; Allow = $allow }
}

# check (d) snapshot with -z: a map of normalized path -> porcelain status (both paths of a rename count).
function Get-PorcelainMap {
    $map = @{}
    foreach ($gitArgs in @(
            @('-c', 'core.quotePath=false', 'status', '--porcelain=v1', '-z', '--untracked-files=no'),
            @('-c', 'core.quotePath=false', 'status', '--porcelain=v1', '-z', '--untracked-files=all', '--', 'Content', 'Config'))) {
        $r = Invoke-Git $gitArgs
        if ($r.Code -ne 0) { Stop-Gate 6 "git status failed: $($r.Err.Trim())" }
        $parts = $r.Out -split [char]0
        for ($i = 0; $i -lt $parts.Count; $i++) {
            $entry = $parts[$i]
            if ($entry.Length -lt 4) { continue }
            $status = $entry.Substring(0, 2)
            $map[(ConvertTo-RepoPath $entry.Substring(3)).ToLowerInvariant()] = @{ Status = $status; Path = (ConvertTo-RepoPath $entry.Substring(3)) }
            if ($status -match '[RC]' -and $i + 1 -lt $parts.Count) {
                $i++
                $map[(ConvertTo-RepoPath $parts[$i]).ToLowerInvariant()] = @{ Status = $status; Path = (ConvertTo-RepoPath $parts[$i]) }
            }
        }
    }
    return $map
}

function Invoke-ToolTier($Plan) {
    $timeout = if ($TimeoutMin -gt 0) { $TimeoutMin } else { $DefaultTimeouts['Tool'] }
    $before = if ($script:GitAvailable) { Get-PorcelainMap } else { $null }
    $hostExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $Plan.Script) + @($Plan.Args)
    $toolLog = Join-Path $script:RunDir 'tool.log'
    $launch = Start-Launch $hostExe $argList "Tool $(Split-Path -Leaf $Plan.Script)" $toolLog
    $w = Wait-Launch $launch $timeout
    $code = 0
    if ($w.TimedOut) { $code = 6; Add-SummaryMessage "tool timed out after $timeout min; see tool.log" }
    elseif ($w.ExitCode -ne 0) { $code = 6; Add-SummaryMessage "tool exited $($w.ExitCode); see tool.log" }
    $changes = @(); $missing = @()
    if ($null -ne $before) {
        $after = Get-PorcelainMap
        $allowSet = @{}
        foreach ($a in $Plan.Allow) { $allowSet[$a.ToLowerInvariant()] = $a }
        $bad = @()
        foreach ($key in @($after.Keys | Sort-Object)) {
            if ($before.ContainsKey($key) -and $before[$key].Status -eq $after[$key].Status) { continue }
            if ($allowSet.ContainsKey($key)) { $changes += $after[$key].Path } else { $bad += "$($after[$key].Status) $($after[$key].Path)" }
        }
        foreach ($key in @($before.Keys | Sort-Object)) {
            if (-not $after.ContainsKey($key)) {
                if ($allowSet.ContainsKey($key)) { $changes += $before[$key].Path } else { $bad += "(reverted) $($before[$key].Path)" }
            }
        }
        $changedKeys = @($changes | ForEach-Object { $_.ToLowerInvariant() })
        $missing = @($Plan.Allow | Where-Object { $changedKeys -notcontains $_.ToLowerInvariant() })
        if ($bad.Count -gt 0) {
            $script:Summary.gitCheck = 'changed'
            Add-SummaryMessage "the tool changed files outside -AllowChanges:`n$($bad -join "`n")"
            $code = 6
        }
    }
    else { Write-Gate 'change detection skipped: not a git work tree' }
    $script:Summary.toolChanges = @($changes)
    $script:Summary.toolChangesMissing = @($missing)
    $script:Summary.tiers = @($script:Summary.tiers) + [pscustomobject][ordered]@{ tier = 'Tool'; launches = 1; wallSec = $w.WallSec
        total = 0; passed = 0; failed = @(); newlyFailing = @(); newlyPassing = @(); messageChanged = @(); exitCode = $code }
    return $code
}

# ---------------------------------------------------------------------------------------------------------------------
# Launches (§1.4, §1.6)
# ---------------------------------------------------------------------------------------------------------------------
function Get-UnrealFlags([bool] $Deterministic) {
    $extra = @()
    $userCVars = @()
    foreach ($a in $ExtraArgs) {
        if ($a -match '^-dpcvars=(.*)$') { $userCVars += @($Matches[1] -split ',' | Where-Object { $_ -ne '' }) }
        else { $extra += $a }
    }
    $flags = @()
    if ($Deterministic) {
        $merged = [ordered]@{}
        foreach ($pair in $DeterministicCVars) { $k, $v = $pair -split '=', 2; $merged[$k] = $v }
        foreach ($pair in $userCVars) {
            $k, $v = $pair -split '=', 2
            if ($merged.Contains($k) -and $merged[$k] -ne $v) { Write-Gate "warning: -ExtraArgs overrides $k=$($merged[$k]) with $v" }
            $merged[$k] = $v
        }
        $flags += $DeterministicTokens
        $flags += '-dpcvars=' + (($merged.Keys | ForEach-Object { "$_=$($merged[$_])" }) -join ',')
    }
    elseif ($userCVars.Count -gt 0) { $flags += '-dpcvars=' + ($userCVars -join ',') }
    return , @($flags + $extra)
}

function Get-GitState {
    if (-not $script:GitAvailable) { return $null }
    $a = Invoke-Git @('status', '--porcelain', '--untracked-files=no')
    $b = Invoke-Git @('status', '--porcelain', '--untracked-files=all', '--', 'Content', 'Config')
    return "$($a.Out)`n--`n$($b.Out)"
}

# Starts one hidden launch holding an Unreal slot; with -NoWait returns $null when every slot is busy.
function Start-Launch([string] $Exe, [string[]] $ArgList, [string] $What, [string] $OutputPath, [bool] $NoWait = $false) {
    $cmd = Join-Args $ArgList
    $lock = Acquire-Lock (Get-SlotPaths) $What $true $NoWait
    if ($null -eq $lock) { return $null }
    try {
        Write-Gate "launch ($What, $(Split-Path -Leaf $lock.Path)): $(Split-Path -Leaf $Exe) $cmd"
        $proc = [RunGate.JobProcess]::Start($Exe, $cmd, $script:Root, $OutputPath)
    }
    catch { Release-Lock $lock; throw }
    $script:ActiveProcs.Add($proc)
    return [pscustomobject]@{ Proc = $proc; Lock = $lock; Timer = [Diagnostics.Stopwatch]::StartNew() }
}

# Disposes a launch (killing its job if it still runs) and frees its slot.
function Complete-Launch($Launch, [bool] $TimedOut) {
    try { $exit = if ($TimedOut) { -999 } else { $Launch.Proc.ExitCode } }
    finally {
        $Launch.Proc.Dispose()
        [void]$script:ActiveProcs.Remove($Launch.Proc)
        Release-Lock $Launch.Lock
    }
    return [pscustomobject]@{ ExitCode = $exit; TimedOut = $TimedOut; WallSec = [math]::Round($Launch.Timer.Elapsed.TotalSeconds, 1) }
}

function Wait-Launch($Launch, [int] $TimeoutMinutes) {
    $nextSample = 0.0
    $timedOut = $false
    try {
        while (-not $Launch.Proc.WaitForExit(1000)) {
            if ($Launch.Timer.Elapsed.TotalSeconds -ge $nextSample) { Sample-Load; $nextSample += 30.0 }
            if ($Launch.Timer.Elapsed.TotalMinutes -ge $TimeoutMinutes) { $timedOut = $true; break }
        }
    }
    finally { $result = Complete-Launch $Launch $timedOut }
    return $result
}

# One Unreal automation launch: returns the parsed results and an infrastructure code (0 when clean).
function Invoke-TestLaunch([string] $TierName, [string[]] $Names, [string] $LogName, [bool] $Deterministic, [bool] $WithList,
    [int] $TimeoutMinutes, $ComparePatterns, [string] $DefaultPattern, [bool] $AllowQuarantine) {
    $log = Join-Path $script:RunDir "$LogName.log"
    $anchored = ($Names | ForEach-Object { "^$_`$" }) -join '+'
    $exec = if ($WithList) { "Automation List; RunTests $anchored; Quit" } else { "Automation RunTests $anchored; Quit" }
    $argList = @($script:UProject, $TestMap, '-game', '-NullRHI', '-Unattended', '-NoSound', '-NoSplash', '-NoGamepad', '-nop4') +
        (Get-UnrealFlags $Deterministic) + @("-ExecCmds=$exec", "-AbsLog=$log")
    $commandLine = (Quote-Arg $script:EditorExe) + ' ' + (Join-Args $argList)
    if ($commandLine.Length -gt 15000) { Stop-Gate 2 "the Unreal command line is $($commandLine.Length) characters (limit 15000); split the tier" }
    $gitBefore = Get-GitState
    $launch = Start-Launch $script:EditorExe $argList $TierName $null
    $wait = Wait-Launch $launch $TimeoutMinutes
    $parsed = [RunGate.LogParser]::Parse($log, $script:Root, $ComparePatterns, $DefaultPattern)
    $infra = 0; $infraMessage = ''
    $setError = { param($c, $m) if ($script:__infra -eq 0) { $script:__infra = $c; $script:__infraMsg = $m } }
    $script:__infra = 0; $script:__infraMsg = ''
    if ($wait.TimedOut) { & $setError 6 "the launch timed out after $TimeoutMinutes min" }
    if ($parsed.FatalLines.Count -gt 0) { & $setError 6 "fatal log line: $($parsed.FatalLines[0])" }
    if ($parsed.Unterminated.Count -gt 0) { & $setError 6 "unterminated BeginEvents for $($parsed.Unterminated -join ', ')" }
    if ($parsed.AsyncAfterStart) { & $setError 6 "AsyncBuildIndex warning after tests started (run -Tier Ddc): $($parsed.AsyncAfterStart)" }
    $missing = @($Names | Where-Object { -not ($parsed.ByName.ContainsKey($_) -and $parsed.ByName[$_].Completed) })
    if ($missing.Count -gt 0) { & $setError 6 "did not complete: $($missing -join ', ')" }
    $extra = @($parsed.Tests | Where-Object { $_.Completed -and ($Names -notcontains $_.Name) } | ForEach-Object { $_.Name })
    if ($extra.Count -gt 0) { & $setError 2 "unexpected tests completed: $($extra -join ', ')" }
    if ($WithList) {
        $listed = @($parsed.ListNames | Where-Object { $n = $_; @($TestPrefixes | Where-Object { $n.StartsWith($_) }).Count -gt 0 } | Sort-Object -Unique)
        if ($parsed.ListNames.Count -eq 0) { & $setError 2 'Automation List produced no output' }
        else {
            $scanned = @($script:Scanned | Sort-Object -Unique)
            $diff = @(Compare-Object -ReferenceObject $scanned -DifferenceObject $listed)
            if ($diff.Count -gt 0) {
                $text = ($diff | ForEach-Object { if ($_.SideIndicator -eq '<=') { "scanned only: $($_.InputObject)" } else { "listed only: $($_.InputObject)" } }) -join '; '
                & $setError 2 "Automation List differs from the source scan: $text"
            }
        }
    }
    if ($null -ne $gitBefore) {
        $gitAfter = Get-GitState
        if ($gitAfter -ne $gitBefore) { $script:Summary.gitCheck = 'changed'; & $setError 6 "the launch changed tracked or Content/Config files:`n$gitAfter" }
    }
    $infra = $script:__infra; $infraMessage = $script:__infraMsg
    $results = @()
    foreach ($n in $Names) {
        $r = if ($parsed.ByName.ContainsKey($n)) { $parsed.ByName[$n] } else { $null }
        $result = if ($r -and $r.Completed) { $r.Result } else { 'NotCompleted' }
        $results += [pscustomobject]@{
            name = $n; result = $result; wallSec = if ($r) { [math]::Round($r.WallSec, 2) } else { 0 }
            messages = if ($r -and $r.Completed) { @($r.Messages) } else { @() }
            window = if ($r) { @($r.Window) } else { @() }
        }
    }
    return [pscustomobject]@{ Results = $results; Infra = $infra; InfraMessage = $infraMessage; WallSec = $wait.WallSec; Log = $log; Parsed = $parsed }
}

function Write-Results([string] $Path, $Results) {
    $rows = $Results | ForEach-Object { [pscustomobject]@{ name = $_.name; result = $_.result; wallSec = $_.wallSec; messages = (@($_.messages) -join " $([char]0x23CE) ") } }
    if (-not $rows) { Write-Utf8 $Path "`"name`",`"result`",`"wallSec`",`"messages`"`r`n"; return }
    $csv = ($rows | ConvertTo-Csv -NoTypeInformation) -join "`r`n"
    [IO.File]::WriteAllText($Path, $csv + "`r`n", (New-Object System.Text.UTF8Encoding($true)))
}

function Read-Baseline([string] $Path) {
    $map = @{}
    if (-not (Test-Path -LiteralPath $Path)) { Stop-Gate 2 "baseline not found: $Path" }
    $files = @()
    if ($Path -match '\.json$') {
        try { $json = Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json }
        catch { Stop-Gate 2 "baseline $Path is not valid JSON: $($_.Exception.Message)" }
        if ($null -eq $json -or $json -isnot [System.Management.Automation.PSCustomObject]) { Stop-Gate 2 "baseline $Path is not a Run-Gate summary.json object" }
        # Only gating results: Variable (variable-dt) and Known (quarantine) run the same names under other conditions,
        # and repeat-N are the individual Repeat launches.
        $files = @(Get-ChildItem -LiteralPath (Split-Path -Parent $Path) -Filter '*.results.csv' |
            Where-Object { $_.Name -notmatch '-\d+\.results\.csv$' -and @('variable.results.csv', 'known.results.csv') -notcontains $_.Name.ToLowerInvariant() } |
            Sort-Object Name | ForEach-Object { $_.FullName })
        if ($files.Count -eq 0) { Stop-Gate 2 "baseline $Path has no gating *.results.csv beside it" }
    }
    else { $files = @($Path) }
    foreach ($f in $files) {
        $header = @(Get-Content -LiteralPath $f -TotalCount 1)
        $columns = if ($header.Count -gt 0 -and $header[0]) { @(($header[0] -split ',') | ForEach-Object { $_.Trim().Trim('"') }) } else { @() }
        foreach ($required in @('name', 'result', 'messages')) {
            if ($columns -notcontains $required) { Stop-Gate 2 "baseline $f is missing the '$required' column (needs name,result,messages)" }
        }
        foreach ($row in @(Import-Csv -LiteralPath $f)) {
            $map[$row.name] = [pscustomobject]@{ result = $row.result; messages = [string]$row.messages }
        }
    }
    return $map
}

function Compare-ToBaseline($Results, $BaselineMap) {
    $out = [pscustomobject]@{ NewlyFailing = @(); NewlyPassing = @(); MessageChanged = @(); NewFailing = @(); Red = $false }
    $sep = " $([char]0x23CE) "
    foreach ($r in $Results) {
        $pass = $r.result -eq 'Success'
        $msg = @($r.messages) -join $sep
        if (-not $BaselineMap.ContainsKey($r.name)) {
            if (-not $pass) { $out.NewFailing += $r.name; $out.Red = $true }
            continue
        }
        $b = $BaselineMap[$r.name]
        $bPass = $b.result -eq 'Success'
        if ($bPass -and -not $pass) { $out.NewlyFailing += $r.name; $out.Red = $true }
        elseif (-not $bPass -and $pass) { $out.NewlyPassing += $r.name }
        elseif (-not $bPass -and -not $pass -and $b.messages -ne $msg) {
            $out.MessageChanged += $r.name; $out.Red = $true
            Write-Gate "message changed for $($r.name):`n  baseline: $($b.messages)`n  now:      $msg"
        }
    }
    return $out
}

# Runs one test tier (one launch) and records it; returns its exit code.
function Invoke-TestTier([string] $TierName, [string[]] $Names, [bool] $Gating = $true, [bool] $Deterministic = $true, $BaselineMap = $null) {
    $timeout = if ($TimeoutMin -gt 0) { $TimeoutMin } else { $DefaultTimeouts[$TierName] }
    $withList = $TierName -eq 'Full'
    Write-Gate "$TierName`: $($Names.Count) test(s)"
    $launch = Invoke-TestLaunch $TierName $Names $TierName.ToLowerInvariant() $Deterministic $withList $timeout $null $null ($TierName -eq 'Known')
    $results = $launch.Results
    Write-Results (Join-Path $script:RunDir "$($TierName.ToLowerInvariant()).results.csv") $results
    $failed = @($results | Where-Object { $_.result -ne 'Success' } | ForEach-Object { $_.name })
    $entry = [ordered]@{ tier = $TierName; launches = 1; wallSec = $launch.WallSec; total = $results.Count; passed = $results.Count - $failed.Count
        failed = @($failed); newlyFailing = @(); newlyPassing = @(); messageChanged = @(); exitCode = 0; sumTestSec = [math]::Round((($results | Measure-Object wallSec -Sum).Sum), 1) }
    $code = 0
    if ($Gating) {
        foreach ($f in $failed) { if (-not $script:AllFailed.Contains($f)) { $script:AllFailed.Add($f) } }
        if ($BaselineMap) {
            $cmp = Compare-ToBaseline $results $BaselineMap
            $entry.newlyFailing = @($cmp.NewlyFailing + $cmp.NewFailing); $entry.newlyPassing = @($cmp.NewlyPassing); $entry.messageChanged = @($cmp.MessageChanged)
            if ($cmp.Red) { $code = 1 }
        }
        elseif ($failed.Count -gt 0) { $code = 1 }
    }
    elseif ($TierName -eq 'Known' -and $failed.Count -gt 0) {
        Write-Utf8 (Join-Path $script:RunDir 'known-failed.txt') ($failed -join "`r`n")
    }
    if ($launch.Infra -ne 0) { $code = $launch.Infra; Add-SummaryMessage "$TierName`: $($launch.InfraMessage)" }
    $entry.exitCode = $code
    $script:Summary.tiers = @($script:Summary.tiers) + [pscustomobject]$entry
    $script:TierResults[$TierName] = $results
    foreach ($f in $failed) {
        $r = $results | Where-Object { $_.name -eq $f } | Select-Object -First 1
        Write-Gate "  FAIL $f $(@($r.messages) -join ' | ')"
    }
    Write-Gate "$TierName`: $($entry.passed)/$($entry.total) passed in $($launch.WallSec)s (exit $code)"
    Write-FailedFile
    return $code
}

function Write-FailedFile { Write-Utf8 (Join-Path $script:RunDir 'failed.txt') (($script:AllFailed | ForEach-Object { $_ }) -join "`r`n") }

function Invoke-RepeatTier([string[]] $Names) {
    $timeout = if ($TimeoutMin -gt 0) { $TimeoutMin } else { $DefaultTimeouts['Repeat'] }
    $patterns = @{}
    $required = @{}
    foreach ($n in $Names) {
        if ($ComparePattern) { $patterns[$n] = $ComparePattern; $required[$n] = $true }
        elseif ($DefaultComparePatterns.ContainsKey($n)) { $patterns[$n] = $DefaultComparePatterns[$n]; $required[$n] = $true }
        else { $patterns[$n] = $GenericComparePattern; $required[$n] = $false }
    }
    $dict = New-Object 'System.Collections.Generic.Dictionary[string,string]'
    foreach ($k in $patterns.Keys) { $dict[$k] = $patterns[$k] }
    $runs = @()
    $code = 0
    $wall = 0.0
    for ($i = 1; $i -le $Count; $i++) {
        $launch = Invoke-TestLaunch 'Repeat' $Names "repeat-$i" $true $false $timeout $dict $GenericComparePattern $false
        $wall += $launch.WallSec
        Write-Results (Join-Path $script:RunDir "repeat-$i.results.csv") $launch.Results
        if ($launch.Infra -ne 0) { $code = $launch.Infra; Add-SummaryMessage "Repeat launch $i`: $($launch.InfraMessage)"; break }
        $runs += , $launch.Results
        Write-Gate "Repeat launch $i/$Count`: $(@($launch.Results | Where-Object { $_.result -eq 'Success' }).Count)/$($Names.Count) passed in $($launch.WallSec)s"
    }
    $diffText = New-Object System.Collections.Generic.List[string]
    $failedNames = @()
    if ($code -eq 0) {
        foreach ($n in $Names) {
            $first = $null
            for ($i = 0; $i -lt $runs.Count; $i++) {
                $r = $runs[$i] | Where-Object { $_.name -eq $n } | Select-Object -First 1
                if ($r.result -ne 'Success') { if ($failedNames -notcontains $n) { $failedNames += $n }; $diffText.Add("$n`: launch $($i + 1) result $($r.result): $(@($r.messages) -join ' | ')") }
                if ($required[$n] -and @($r.window).Count -eq 0) { $diffText.Add("$n`: launch $($i + 1): pattern matched nothing ($($patterns[$n]))") }
                $lines = @($r.window) + @($r.messages | ForEach-Object { "message: $_" })
                if ($null -eq $first) { $first = $lines; continue }
                $max = [math]::Max($first.Count, $lines.Count)
                for ($j = 0; $j -lt $max; $j++) {
                    $a = if ($j -lt $first.Count) { $first[$j] } else { '<missing>' }
                    $b = if ($j -lt $lines.Count) { $lines[$j] } else { '<missing>' }
                    if ($a -cne $b) {
                        $diffText.Add("$n`: first difference at matched line $($j + 1), launch $($i + 1) vs launch 1`n  launch 1: $a`n  launch $($i + 1): $b")
                        break
                    }
                }
            }
        }
        if ($diffText.Count -gt 0) {
            $code = 7
            Write-Utf8 (Join-Path $script:RunDir 'repeat-diff.txt') (($diffText | ForEach-Object { $_ }) -join "`r`n")
            foreach ($d in $diffText) { Write-Gate $d }
        }
        if ($runs.Count -gt 0) { Write-Results (Join-Path $script:RunDir 'repeat.results.csv') $runs[$runs.Count - 1] }
    }
    foreach ($f in $failedNames) { if (-not $script:AllFailed.Contains($f)) { $script:AllFailed.Add($f) } }
    Write-FailedFile
    $script:Summary.tiers = @($script:Summary.tiers) + [pscustomobject][ordered]@{ tier = 'Repeat'; launches = $runs.Count; wallSec = [math]::Round($wall, 1); total = $Names.Count
        passed = $Names.Count - $failedNames.Count; failed = @($failedNames); newlyFailing = @(); newlyPassing = @(); messageChanged = @(); exitCode = $code }
    return $code
}

function Invoke-DdcTier {
    $timeout = if ($TimeoutMin -gt 0) { $TimeoutMin } else { $DefaultTimeouts['Ddc'] }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $code = 0
    $log1 = Join-Path $script:RunDir 'ddc-1.log'
    $launch = Start-Launch $script:EditorExe @($script:UProject, '-run=DerivedDataCache', '-fill', '-TargetPlatform=Windows', '-unattended', '-nullrhi', '-NoUBA', "-AbsLog=$log1") 'Ddc' $null
    $w = Wait-Launch $launch $timeout
    $fatal = (Test-Path -LiteralPath $log1) -and (Select-String -LiteralPath $log1 -Pattern 'Fatal error' -SimpleMatch -Quiet)
    if ($w.TimedOut -or $w.ExitCode -ne 0 -or $fatal) { $code = 6; Add-SummaryMessage "DDC fill failed (exit $($w.ExitCode), timedOut $($w.TimedOut), fatal $fatal)" }
    $fillSec = $w.WallSec
    if ($code -eq 0) {
        $log2 = Join-Path $script:RunDir 'ddc-2.log'
        $argList = @($script:UProject, $TestMap, '-game', '-NullRHI', '-Unattended', '-NoSound', '-NoSplash', '-NoGamepad', '-nop4') + (Get-UnrealFlags $true) + @('-ExecCmds=Quit', "-AbsLog=$log2")
        $launch = Start-Launch $script:EditorExe $argList 'Ddc' $null
        $w = Wait-Launch $launch $timeout
        if ($w.TimedOut) { $code = 6; Add-SummaryMessage 'DDC warm-up launch timed out' }
    }
    if ($code -eq 0) {
        $tree = Get-ContentTree
        if ($tree) {
            $stamp = [ordered]@{ engineCL = $script:Summary.engineCL; contentTree = $tree; completedUtc = [DateTime]::UtcNow.ToString('o') }
            $stampPath = Get-DdcStampPath
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $stampPath) | Out-Null
            # The stamp is shared by every worktree: write it under build.lock, atomically (temp file, then replace).
            $buildLock = Acquire-Lock (Join-Path $script:Root 'Saved\Gate\build.lock') 'Ddc' $false
            try {
                $tmp = "$stampPath.$PID.tmp"
                Write-Utf8 $tmp ($stamp | ConvertTo-Json)
                # [NullString]::Value: Windows PowerShell 5.1 passes $null to a string parameter as "", which File.Replace rejects.
                if (Test-Path -LiteralPath $stampPath) { [IO.File]::Replace($tmp, $stampPath, [NullString]::Value) } else { [IO.File]::Move($tmp, $stampPath) }
            }
            finally {
                if ($tmp -and (Test-Path -LiteralPath $tmp)) { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue }
                Release-Lock $buildLock
            }
        }
        else { Write-Gate 'no git Content tree; DDC stamp not written' }
    }
    $script:Summary.tiers = @($script:Summary.tiers) + [pscustomobject][ordered]@{ tier = 'Ddc'; launches = 2; wallSec = [math]::Round($timer.Elapsed.TotalSeconds, 1); fillSec = $fillSec
        total = 0; passed = 0; failed = @(); newlyFailing = @(); newlyPassing = @(); messageChanged = @(); exitCode = $code }
    return $code
}

function Get-DdcStampPath { return (Join-Path $env:LOCALAPPDATA "HurlingGame\Gate\ddc-$($script:Summary.engineCL).json") }
function Get-ContentTree {
    if (-not $script:GitAvailable) { return $null }
    $r = Invoke-Git @('rev-parse', 'HEAD:Content')
    if ($r.Code -ne 0) { return $null }
    return $r.Out.Trim()
}
function Test-DdcStampFresh {
    $path = Get-DdcStampPath
    if (-not (Test-Path -LiteralPath $path)) { return $false }
    $tree = Get-ContentTree
    if (-not $tree) { return $false }
    try { return ((Get-Content -LiteralPath $path -Raw | ConvertFrom-Json).contentTree -eq $tree) } catch { return $false }
}

# The camera a sim ran on: the view column of the first frame of its _camera.csv ($null if there is none).
function Get-SimCameraView([string] $CameraCsv) {
    $lines = @(Get-Content -LiteralPath $CameraCsv -TotalCount 2)
    if ($lines.Count -lt 2) { return $null }
    $header = @($lines[0] -split ',' | ForEach-Object { $_.Trim() })
    $frame = @($lines[1] -split ',')
    $index = [array]::IndexOf($header, 'view')
    if ($index -lt 0 -or $index -ge $frame.Count) { return $null }
    return $frame[$index].Trim()
}

# Runs the sims, up to -MaxUnreal at once. $Repeat runs each sim twice and compares (the Sim tier, Final with
# -CheckDeterminism); otherwise a sim repeats only when its first run misses -ExpectHashes.
function Invoke-SimTier([string[]] $SimNames, [hashtable] $Expected, [bool] $Repeat) {
    $script = Join-Path $script:Root 'Tools\Run-PlaytestSim.ps1'
    if (-not (Test-Path -LiteralPath $script)) { Stop-Gate 3 "missing $script" }
    $hostExe = (Get-Process -Id $PID).Path
    $state = @{}
    $queue = New-Object System.Collections.Generic.List[object]
    foreach ($sim in $SimNames) {
        $base = "gate_$($script:Summary.runId)_$sim"
        $state[$sim] = [pscustomobject]@{ Base = $base; Timer = $null; WallSec = 0.0; Hashes = @{}; View = $null }
        $queue.Add([pscustomobject]@{ Sim = $sim; Name = $base })
        if ($Repeat) { $queue.Add([pscustomobject]@{ Sim = $sim; Name = "${base}_r" }) }
    }
    $running = New-Object System.Collections.Generic.List[object]
    $failed = $false
    $nextSample = 0.0
    $tierTimer = [Diagnostics.Stopwatch]::StartNew()
    try {
        while (-not $failed -and ($queue.Count -gt 0 -or $running.Count -gt 0)) {
            foreach ($r in @($running.ToArray())) {
                $done = $r.Launch.Proc.WaitForExit(0)
                $timedOut = (-not $done) -and $r.Launch.Timer.Elapsed.TotalMinutes -ge $r.TimeoutMin
                if (-not $done -and -not $timedOut) { continue }
                [void]$running.Remove($r)
                $w = Complete-Launch $r.Launch $timedOut
                $st = $state[$r.Sim]
                $st.WallSec = [math]::Round($st.Timer.Elapsed.TotalSeconds, 1)
                $name = $r.Name
                if ($w.TimedOut -or $w.ExitCode -ne 0) {
                    Add-SummaryMessage "Sim $name failed (exit $($w.ExitCode), timedOut $($w.TimedOut)); see sim-$name.out.txt"
                    $failed = $true; break
                }
                $stats = Join-Path $script:Root "Saved\Sim\$name.csv"
                $camera = Join-Path $script:Root "Saved\Sim\${name}_camera.csv"
                if (-not (Test-Path -LiteralPath $stats) -or -not (Test-Path -LiteralPath $camera)) { Add-SummaryMessage "Sim $name produced no CSVs"; $failed = $true; break }
                $h = [pscustomobject]@{ Stats = (Get-FileHash -LiteralPath $stats -Algorithm SHA256).Hash; Camera = (Get-FileHash -LiteralPath $camera -Algorithm SHA256).Hash }
                $st.Hashes[$name] = $h
                if ($name -eq $st.Base) {
                    $st.View = Get-SimCameraView $camera
                    if (-not $Repeat -and (Test-SimMismatch $r.Sim $h $Expected).Count -gt 0) {
                        Write-Gate "Sim $($r.Sim) misses -ExpectHashes; repeating it to tell a change from non-determinism"
                        $queue.Add([pscustomobject]@{ Sim = $r.Sim; Name = "$($st.Base)_r" })
                    }
                }
            }
            if ($failed) { break }
            while ($queue.Count -gt 0 -and $running.Count -lt $script:MaxUnreal) {
                $next = $queue[0]
                $spec = $SimSpecs[$next.Sim]
                $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $script, '-Matches', '1', '-Minutes', [string]$spec.Minutes, '-Workers', '1',
                    '-Engine', $Engine, '-Name', $next.Name)
                if ($spec.MapOptions) { $argList += @('-MapOptions', $spec.MapOptions) }
                # Wait for a slot only when nothing of ours is running; otherwise poll our running sims first.
                $launch = Start-Launch $hostExe $argList "Sim $($next.Sim)" (Join-Path $script:RunDir "sim-$($next.Name).out.txt") ($running.Count -gt 0)
                if ($null -eq $launch) { break }
                $queue.RemoveAt(0)
                $st = $state[$next.Sim]
                if ($null -eq $st.Timer) { $st.Timer = [Diagnostics.Stopwatch]::StartNew() }
                $timeout = if ($TimeoutMin -gt 0) { $TimeoutMin } else { [int](30 + 6 * $spec.Minutes) }
                $running.Add([pscustomobject]@{ Sim = $next.Sim; Name = $next.Name; Launch = $launch; TimeoutMin = $timeout })
            }
            if ($tierTimer.Elapsed.TotalSeconds -ge $nextSample) { Sample-Load; $nextSample += 30.0 }
            if ($running.Count -gt 0) { Start-Sleep -Milliseconds 1000 }
        }
    }
    finally {
        foreach ($r in @($running.ToArray())) { try { [void](Complete-Launch $r.Launch $true) } catch { } }
    }
    if ($failed) { return 6 }

    $code = 0
    foreach ($sim in $SimNames) {
        $st = $state[$sim]
        $first = $st.Hashes[$st.Base]
        $second = if ($st.Hashes.ContainsKey("$($st.Base)_r")) { $st.Hashes["$($st.Base)_r"] } else { $null }
        $deterministic = if ($second) { ($first.Stats -eq $second.Stats) -and ($first.Camera -eq $second.Camera) } else { $null }
        $expectedText = @(foreach ($kind in @('Stats', 'Camera')) { if ($Expected.ContainsKey("$sim.$kind")) { "$sim.$kind=$($Expected["$sim.$kind"])" } })
        $match = $null
        if ($deterministic -eq $false) { Add-SummaryMessage "Sim $sim is not deterministic: $($first.Stats)/$($first.Camera) vs $($second.Stats)/$($second.Camera)" }
        elseif ($expectedText.Count -gt 0) {
            $misses = Test-SimMismatch $sim $first $Expected
            $match = $misses.Count -eq 0
            foreach ($m in $misses) { Add-SummaryMessage $m }
        }
        $script:Summary.sims = @($script:Summary.sims) + [pscustomobject][ordered]@{ sim = $sim; cameraView = $st.View; statsSha256 = $first.Stats; cameraSha256 = $first.Camera
            repeatStatsSha256 = $(if ($second) { $second.Stats } else { $null }); repeatCameraSha256 = $(if ($second) { $second.Camera } else { $null })
            runs = $(if ($second) { 2 } else { 1 }); deterministic = $deterministic; expected = ($expectedText -join ','); match = $match; wallSec = $st.WallSec }
        Write-Gate "Sim $sim`: view $($st.View) stats $($first.Stats.Substring(0, 8)) camera $($first.Camera.Substring(0, 8)) runs $(if ($second) { 2 } else { 1 }) deterministic $deterministic match $match ($($st.WallSec)s)"
        $simCode = if ($deterministic -eq $false) { 7 } elseif ($match -eq $false) { 8 } else { 0 }
        $code = Merge-Code $code $simCode
    }
    return $code
}

# The -ExpectHashes misses for one sim run (empty when it matches or nothing is expected).
function Test-SimMismatch([string] $Sim, $Hashes, [hashtable] $Expected) {
    $misses = @()
    foreach ($kind in @('Stats', 'Camera')) {
        $key = "$Sim.$kind"
        if ($Expected.ContainsKey($key) -and -not $Hashes.$kind.StartsWith($Expected[$key].ToUpperInvariant())) {
            $misses += "Sim $Sim $kind hash $($Hashes.$kind) does not match the expected $($Expected[$key])"
        }
    }
    return , $misses
}

function Merge-Code([int] $A, [int] $B) {
    $rank = @{ 0 = 0; 1 = 1; 8 = 2; 7 = 3 }
    if ($A -ge 2 -and $A -le 6) { return $A }
    if ($B -ge 2 -and $B -le 6) { return $B }
    if ($rank[$B] -gt $rank[$A]) { return $B }
    return $A
}

function Invoke-VariableTier([string[]] $Names, $BaselineMap) {
    $code = Invoke-TestTier 'Variable' $Names $false $false $null
    $results = $script:TierResults['Variable']
    $reference = $null
    if ($script:TierResults.ContainsKey('Full')) {
        $reference = @{}
        foreach ($r in $script:TierResults['Full']) { $reference[$r.name] = [pscustomobject]@{ result = $r.result; messages = (@($r.messages) -join " $([char]0x23CE) ") } }
    }
    elseif ($BaselineMap) { $reference = $BaselineMap }
    if ($reference) {
        $cmp = Compare-ToBaseline $results $reference
        $entry = $script:Summary.tiers[-1]
        $entry.newlyFailing = @($cmp.NewlyFailing + $cmp.NewFailing); $entry.newlyPassing = @($cmp.NewlyPassing); $entry.messageChanged = @($cmp.MessageChanged)
        Write-Gate "Variable vs fixed: newly failing $(@($entry.newlyFailing).Count), newly passing $(@($entry.newlyPassing).Count) (non-gating)"
    }
    return $code
}

# ---------------------------------------------------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------------------------------------------------
function Write-Summary {
    if (-not $script:RunDir) { return }
    if ($script:LoadSamples.Count -gt 0) { $script:Summary.loadPctAvg = [math]::Round(($script:LoadSamples | Measure-Object -Average).Average, 1) }
    Write-Utf8 (Join-Path $script:RunDir 'summary.json') ($script:Summary | ConvertTo-Json -Depth 8)
    $md = New-Object System.Collections.Generic.List[string]
    $md.Add("# Gate $($script:Summary.runId): $($script:Summary.status) (exit $($script:Summary.exitCode))")
    $md.Add('')
    $md.Add("- Project: $($script:Summary.projectRoot) @ $($script:Summary.gitHead) (dirty: $($script:Summary.gitDirty))")
    $md.Add("- Engine: $($script:Summary.engineVersion) CL $($script:Summary.engineCL); deterministic flags: $($script:Summary.deterministicFlags); git check: $($script:Summary.gitCheck)")
    $md.Add('')
    $md.Add('| Tier | Launches | Wall s | Passed / total | Failed | Exit |')
    $md.Add('|---|---|---|---|---|---|')
    foreach ($t in @($script:Summary.tiers)) { $md.Add("| $($t.tier) | $($t.launches) | $($t.wallSec) | $($t.passed) / $($t.total) | $(@($t.failed) -join ', ') | $($t.exitCode) |") }
    if (@($script:Summary.sims).Count -gt 0) {
        $md.Add('')
        $md.Add('| Sim | View | Stats | Camera | Deterministic | Match | Wall s |')
        $md.Add('|---|---|---|---|---|---|---|')
        foreach ($s in @($script:Summary.sims)) { $md.Add("| $($s.sim) | $($s.cameraView) | $($s.statsSha256) | $($s.cameraSha256) | $($s.deterministic) | $($s.match) | $($s.wallSec) |") }
    }
    if (@($script:Summary.messages).Count -gt 0) { $md.Add(''); foreach ($m in @($script:Summary.messages)) { $md.Add("- $m") } }
    Write-Utf8 (Join-Path $script:RunDir 'summary.md') (($md | ForEach-Object { $_ }) -join "`r`n")
}

function Finish([int] $Code, [string] $Status) {
    $script:Summary.exitCode = $Code
    $script:Summary.status = $Status
    try { Write-Summary } catch { Write-Gate "could not write the summary: $($_.Exception.Message)" }
    $label = switch ($Status) { 'aborted' { 'ABORTED' } default {
            if ($Code -eq 0) { 'GREEN' } elseif ($Code -eq 1 -or $Code -eq 7 -or $Code -eq 8) { 'RED' } else { 'ERROR' } } }
    $summaryPath = if ($script:RunDir) { Join-Path $script:RunDir 'summary.json' } else { '<none>' }
    Write-Host "GATE RESULT: $label exit=$Code summary=$summaryPath"
}

function Invoke-Main {
    # --- Parameters (exit 2) ---
    $canonical = $TierNames | Where-Object { $_ -ieq $Tier } | Select-Object -First 1
    if (-not $canonical) { Stop-Gate 2 "-Tier must be one of $($TierNames -join ', ')" }
    $script:TierName = $canonical
    $script:Summary.tier = $canonical
    if ($Name -and $Name -notmatch '^[A-Za-z0-9_-]+$') { Stop-Gate 2 '-Name must match [A-Za-z0-9_-]+' }
    if ($NonUnity -and $canonical -ne 'Build') { Stop-Gate 2 '-NonUnity is valid only with -Tier Build' }
    if ($canonical -eq 'Build' -and $NoBuild) { Stop-Gate 2 '-Tier Build cannot be combined with -NoBuild' }
    if ($canonical -eq 'Repeat' -and ($Count -lt 2 -or $Count -gt 20)) { Stop-Gate 2 '-Count must be 2-20 (a single run is -Tier Iterate)' }
    if ($canonical -eq 'Rerun' -and -not $FromRun) { Stop-Gate 2 '-Tier Rerun needs -FromRun' }
    if (@('Iterate', 'Repeat') -contains $canonical -and (Split-List $Tests).Count -eq 0) { Stop-Gate 2 "-Tier $canonical needs -Tests" }
    $nonDet = [bool]$NonDeterministic -or ($env:HURL_TEST_NONDET -eq '1')
    if ($nonDet -and @('Repeat', 'Sim') -contains $canonical) { Stop-Gate 2 "-Tier $canonical needs the deterministic flags (unset HURL_TEST_NONDET / -NonDeterministic)" }
    $script:Summary.deterministicFlags = -not $nonDet
    $maxText = if ($MaxUnreal -ne 0) { [string]$MaxUnreal } elseif ($env:HURL_MAX_UNREAL) { $env:HURL_MAX_UNREAL } else { '1' }
    $maxValue = 0
    if (-not [int]::TryParse($maxText.Trim(), [ref]$maxValue) -or $maxValue -lt 1 -or $maxValue -gt 16) { Stop-Gate 2 "-MaxUnreal / HURL_MAX_UNREAL must be 1-16 (got '$maxText')" }
    $script:MaxUnreal = $maxValue
    $script:Summary.maxUnreal = $maxValue
    $toolPlan = $null
    if ($canonical -eq 'Tool') {
        if (-not $ToolScript) { Stop-Gate 2 '-Tier Tool needs -ToolScript' }
        $toolPlan = Resolve-ToolLaunch
    }
    elseif ($ToolScript -or @($ToolArgs).Count -gt 0 -or @($AllowChanges).Count -gt 0) {
        Stop-Gate 2 '-ToolScript, -ToolArgs and -AllowChanges are valid only with -Tier Tool'
    }
    $simList = Split-List $Sims
    foreach ($s in $simList) { if (-not $SimSpecs.Contains($s)) { Stop-Gate 2 "unknown sim '$s' (Team2, Pro2, Team10)" } }
    $simList = @($SimSpecs.Keys | Where-Object { $simList -contains $_ })
    if (@('Sim', 'Final') -contains $canonical -and $simList.Count -eq 0) { Stop-Gate 2 "-Tier $canonical needs at least one sim in -Sims (Team2, Pro2, Team10)" }
    $expected = @{}
    if ($ExpectHashes) {
        foreach ($pair in ($ExpectHashes -split ',')) {
            $p = $pair.Trim()
            if ($p -notmatch '^(Team2|Pro2|Team10)\.(Stats|Camera)=(.*)$') { Stop-Gate 2 "malformed -ExpectHashes entry '$p'" }
            $simKey = $Matches[1]; $key = "$($Matches[1]).$($Matches[2])"; $value = $Matches[3]
            if ($value -notmatch '^[0-9A-Fa-f]{8,64}$') { Stop-Gate 2 "-ExpectHashes value for $key is not 8-64 hex characters" }
            if ($expected.ContainsKey($key)) { Stop-Gate 2 "duplicate -ExpectHashes key $key" }
            if ($simList -notcontains $simKey) { Stop-Gate 2 "-ExpectHashes key $key is for a sim not in -Sims" }
            $expected[$key] = $value
        }
    }
    if ($IncludeTapeTests) {
        foreach ($tape in $TapeTests.Values) {
            if (-not (Test-Path -LiteralPath (Join-Path $script:Root "Saved\InputTapes\$tape.json"))) { Stop-Gate 2 "-IncludeTapeTests: Saved\InputTapes\$tape.json is missing" }
        }
    }

    # --- Environment (exit 3) ---
    Assert-Environment
    $head = Invoke-Git @('rev-parse', '--is-inside-work-tree')
    $script:GitAvailable = ($head.Code -eq 0 -and $head.Out.Trim() -eq 'true')
    if ($script:GitAvailable) {
        $script:Summary.gitHead = (Invoke-Git @('rev-parse', 'HEAD')).Out.Trim()
        $script:Summary.gitDirty = [bool]((Invoke-Git @('status', '--porcelain', '--untracked-files=no')).Out.Trim())
    }
    else {
        $script:Summary.gitCheck = 'skipped'
        Write-Gate "git check skipped: $($script:Root) is not a git work tree ($($head.Err.Trim()))"
    }
    if ($nonDet -and @('Build', 'Ddc', 'Known', 'Variable') -notcontains $canonical) {
        Write-Host ''
        Write-Host '############################################################################'
        Write-Host '#  WARNING: deterministic flags are OFF (-NonDeterministic/HURL_TEST_NONDET) #'
        Write-Host '############################################################################'
    }

    $script:Scanned = Get-ScannedTests
    $quarantine = Get-Quarantine
    $fullSet = @($script:Scanned | Where-Object { $quarantine -notcontains $_ -and $SlowSet -notcontains $_ })
    $slowList = @($SlowSet | Where-Object { $script:Scanned -contains $_ })
    $testFilters = Split-List $Tests
    $baselineMap = if ($Baseline) { Read-Baseline $Baseline } else { $null }

    $plan = @()
    $names = @()
    switch ($canonical) {
        'Iterate' { $names = Expand-Filters $testFilters $script:Scanned }
        'Repeat' { $names = Expand-Filters $testFilters $script:Scanned }
        'Verify' {
            $names = @($SmokeSet | Where-Object { $script:Scanned -contains $_ })
            if ($testFilters.Count -gt 0) { $names = @($names + (Expand-Filters $testFilters $script:Scanned) | Select-Object -Unique) }
        }
        'Full' { $names = $fullSet }
        'Variable' { $names = $fullSet }
        'Slow' { $names = $slowList }
        'Known' {
            $names = @()
            foreach ($q in $quarantine) {
                if ($script:Scanned -notcontains $q) { continue }
                if ($TapeTests.Contains($q) -and -not (Test-Path -LiteralPath (Join-Path $script:Root "Saved\InputTapes\$($TapeTests[$q]).json"))) {
                    Write-Gate "not run: tape missing ($q)"; continue
                }
                $names += $q
            }
        }
        'Rerun' {
            $runPath = if (Test-Path -LiteralPath $FromRun -PathType Container) { $FromRun }
            elseif (Test-Path -LiteralPath $FromRun -PathType Leaf) { Split-Path -Parent $FromRun }
            else { Join-Path $script:Root "Saved\Gate\$FromRun" }
            $failedFile = Join-Path $runPath 'failed.txt'
            if (-not (Test-Path -LiteralPath $failedFile)) { Stop-Gate 2 "no failed.txt in $runPath" }
            $names = @(Get-Content -LiteralPath $failedFile | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne '' } | Select-Object -Unique)
            $unknown = @($names | Where-Object { $script:Scanned -notcontains $_ -or $quarantine -contains $_ })
            if ($unknown.Count -gt 0) { Stop-Gate 2 "cannot rerun $($unknown -join ', ')" }
            if ($names.Count -eq 0) { Stop-Gate 2 "$failedFile lists no failed tests" }
        }
    }
    if (@('Iterate', 'Repeat', 'Verify', 'Full', 'Variable', 'Slow', 'Rerun') -contains $canonical -and $names.Count -eq 0) { Stop-Gate 2 "no tests to run for -Tier $canonical" }

    $buildTargets = @('HurlingGameEditor')
    if ($GameTarget -or $canonical -eq 'Final') { $buildTargets += 'HurlingGame' }
    $builds = ($canonical -eq 'Build') -or (@('Iterate', 'Verify', 'Full', 'Final') -contains $canonical -and -not $NoBuild)

    if ($DryRun) {
        Write-Gate "dry run: tier $canonical, run dir $($script:RunDir)"
        if ($builds) { Write-Gate "would build: $($buildTargets -join ', ') (adaptive unity off$(if ($NonUnity) { ', non-unity' }))" }
        $show = switch ($canonical) {
            'Final' { @(@{ T = 'Full'; N = $fullSet }, @{ T = 'Slow'; N = $slowList }) + $(if ($IncludeVariable) { @(@{ T = 'Variable'; N = $fullSet }) } else { @() }) }
            default { if ($names.Count -gt 0) { @(@{ T = $canonical; N = $names }) } else { @() } }
        }
        foreach ($s in $show) {
            $anchored = ($s.N | ForEach-Object { "^$_`$" }) -join '+'
            $exec = if ($s.T -eq 'Full') { "Automation List; RunTests $anchored; Quit" } else { "Automation RunTests $anchored; Quit" }
            $argList = @($script:UProject, $TestMap, '-game', '-NullRHI', '-Unattended', '-NoSound', '-NoSplash', '-NoGamepad', '-nop4') +
                (Get-UnrealFlags ($s.T -ne 'Variable' -and -not $nonDet)) + @("-ExecCmds=$exec", "-AbsLog=$(Join-Path $script:RunDir "$($s.T.ToLowerInvariant()).log")")
            Write-Gate "$($s.T): $($s.N.Count) test(s)"
            Write-Host ((Quote-Arg $script:EditorExe) + ' ' + (Join-Args $argList))
        }
        if (@('Sim', 'Final') -contains $canonical) {
            $calls = if ($canonical -eq 'Sim' -or $CheckDeterminism) { '2 calls each' } else { '1 call each, repeated on an -ExpectHashes miss' }
            Write-Gate "sims: $($simList -join ', ') ($calls to $(Join-Path $script:Root 'Tools\Run-PlaytestSim.ps1'), up to $($script:MaxUnreal) at once)"
        }
        if ($toolPlan) {
            Write-Gate "tool: powershell.exe -NoProfile -ExecutionPolicy Bypass -File $(Join-Args (@($toolPlan.Script) + @($toolPlan.Args))); allowed changes: $(if ($toolPlan.Allow.Count) { $toolPlan.Allow -join ', ' } else { 'none' })"
        }
        if ($canonical -ne 'Build') { Test-BuildId $true }
        return 0
    }

    # --- Run ---
    if ($builds) { Invoke-Build $buildTargets; Test-BuildId } elseif ($canonical -ne 'Build') { Assert-FreshBinaries; Test-BuildId }
    switch ($canonical) {
        'Build' { return 0 }
        'Tool' { return (Invoke-ToolTier $toolPlan) }
        'Ddc' { return (Invoke-DdcTier) }
        'Repeat' { return (Invoke-RepeatTier $names) }
        'Sim' { return (Invoke-SimTier $simList $expected $true) }
        'Known' { if ($names.Count -eq 0) { Write-Gate 'Known: nothing to run'; return 0 }; return (Invoke-TestTier 'Known' $names $false (-not $nonDet) $null) }
        'Variable' { return (Invoke-VariableTier $names $baselineMap) }
        'Final' {
            $code = 0
            $steps = @()
            if (-not (Test-DdcStampFresh)) { $steps += 'Ddc' } else { Write-Gate 'DDC stamp is fresh' }
            $steps += @('Full', 'Slow', 'Sim')
            # Variable (variable dt, non-gating) is opt-in; -SkipVariable is accepted for old command lines and does nothing.
            if ($IncludeVariable) { $steps += 'Variable' }
            foreach ($step in $steps) {
                $c = switch ($step) {
                    'Ddc' { Invoke-DdcTier }
                    'Full' { Invoke-TestTier 'Full' $fullSet $true (-not $nonDet) $baselineMap }
                    'Slow' { if ($slowList.Count -gt 0) { Invoke-TestTier 'Slow' $slowList $true (-not $nonDet) $baselineMap } else { 0 } }
                    'Sim' { Invoke-SimTier $simList $expected ([bool]$CheckDeterminism) }
                    'Variable' { Invoke-VariableTier $fullSet $baselineMap }
                }
                $code = Merge-Code $code ([int]$c)
                if ($c -ge 2 -and $c -le 6) { Write-Gate "$step stopped the run (exit $c)"; return [int]$c }
            }
            return $code
        }
        default { return (Invoke-TestTier $canonical $names $true (-not $nonDet) $baselineMap) }
    }
}

$exitCode = 130
$status = 'aborted'
try {
    try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
    $script:Root = if ($ProjectRoot) { $ProjectRoot } else { Split-Path -Parent $PSScriptRoot }
    if (-not (Test-Path -LiteralPath $script:Root -PathType Container)) { throw [GateExit]::new(3, "project root not found: $($script:Root)") }
    $script:Root = (Resolve-Path -LiteralPath $script:Root).Path.TrimEnd('\')
    $script:Summary.projectRoot = $script:Root
    $sharedLockDir = Join-Path $env:LOCALAPPDATA 'HurlingGame\Gate'
    $script:LockFile = if ($LockPath) { $LockPath } elseif ($env:HURL_UNREAL_LOCK) { $env:HURL_UNREAL_LOCK } else { Join-Path $sharedLockDir 'unreal.lock' }
    # A -LockPath outside the shared lock directory sandboxes the gate (Pester stub engines): only Unreal processes from
    # under -Engine are foreign, so a real Unreal elsewhere on the machine can't block it.
    $script:SandboxEngineRoot = $null
    $lockDirFull = [IO.Path]::GetFullPath((Split-Path -Parent ([IO.Path]::GetFullPath($script:LockFile)))).TrimEnd('\')
    if ($LockPath -and $lockDirFull -ine ([IO.Path]::GetFullPath($sharedLockDir).TrimEnd('\'))) {
        $script:SandboxEngineRoot = [IO.Path]::GetFullPath($Engine).TrimEnd('\') + '\'
    }
    $tierLabel = ($TierNames | Where-Object { $_ -ieq $Tier } | Select-Object -First 1)
    if (-not $tierLabel) { $tierLabel = 'Invalid' }
    $runId = (Get-Date -Format 'yyyyMMdd-HHmmss') + "-$tierLabel" + $(if ($Name -and $Name -match '^[A-Za-z0-9_-]+$') { "-$Name" } else { '' }) + "-$PID"
    $script:Summary.runId = $runId
    $script:RunDir = Join-Path $script:Root "Saved\Gate\$runId"
    if (Test-Path -LiteralPath $script:RunDir) { $script:RunDir = $null; throw [GateExit]::new(2, "output directory already exists: Saved\Gate\$runId") }
    New-Item -ItemType Directory -Force -Path $script:RunDir | Out-Null
    $exitCode = [int](Invoke-Main)
    $status = if ($exitCode -eq 0) { 'green' } elseif (@(1, 7, 8) -contains $exitCode) { 'red' } else { 'error' }
    $script:Completed = $true
}
catch [GateExit] {
    $exitCode = $_.Exception.Code
    $status = 'error'
    Add-SummaryMessage "exit $exitCode`: $($_.Exception.Message)"
    $script:Completed = $true
}
catch {
    $exitCode = 6
    $status = 'error'
    Add-SummaryMessage "infrastructure error: $($_.Exception.Message) $($_.ScriptStackTrace)"
    $script:Completed = $true
}
finally {
    foreach ($p in $script:ActiveProcs.ToArray()) { try { $p.Dispose() } catch { } }
    foreach ($l in $script:HeldLocks.ToArray()) { try { Release-Lock $l } catch { } }
    if (-not $script:Completed) { $exitCode = 130; $status = 'aborted' }
    Finish $exitCode $status
}
exit $exitCode
