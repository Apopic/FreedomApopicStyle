# UnitTests\play.bat から使う: 一時フォルダにゲームを写し、別のデスクトップで台本どおりに動かして結果を出す
# -Keep: 一時フォルダを消さずに残す (落ちた時の crash フォルダなどを見る)
param([string]$Game, [string]$Script = '', [int]$Seconds = 300, [switch]$Keep)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not (Test-Path -LiteralPath $Game)) { Write-Output "The game was not found: $Game"; exit 2 }
$Game = (Resolve-Path -LiteralPath $Game).Path
$skin = Join-Path (Split-Path $Game) 'Skins\Default'
if (-not (Test-Path -LiteralPath $skin)) { $skin = Join-Path $here '..\x64\Release\FreedomApopicStyle\Skins\Default' }
if (-not (Test-Path -LiteralPath $skin)) { Write-Output "The Default skin was not found next to the game: $skin"; exit 2 }
$scripts = if ($Script) { @(Get-Item -LiteralPath $Script) } else { @(Get-ChildItem -LiteralPath (Join-Path $here 'Scripts') -Filter '*.txt' | Sort-Object Name) }

Add-Type @'
using System; using System.Runtime.InteropServices; using System.Text;
public static class FasDesk {
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct SI { public int cb; public string r; public string desk; public string title; public int x,y,xs,ys,xc,yc,fill,flags; public short show,r2; public IntPtr r3,i,o,e; }
  [StructLayout(LayoutKind.Sequential)] public struct PI { public IntPtr p,t; public int pid,tid; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern IntPtr CreateDesktopW(string n, IntPtr d, IntPtr m, int f, uint a, IntPtr s);
  [DllImport("user32.dll")] static extern bool CloseDesktop(IntPtr h);
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr a, IntPtr b, bool inh, uint f, IntPtr env, string dir, ref SI si, out PI pi);
  [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
  [DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr h, out uint c);
  [DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr h, uint c);
  [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
  // 別のデスクトップで動かす: 窓やダイアログが画面に出ず、前面もキー入力も奪わない。時間内に終わらなければ止める
  public static int Run(string exe, string args, string dir, int seconds) {
    string name = "FasPlay" + Environment.TickCount;
    IntPtr d = CreateDesktopW(name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero);
    if (d == IntPtr.Zero) return -2;
    var si = new SI(); si.cb = Marshal.SizeOf(si); si.desk = "WinSta0\\" + name; PI pi;
    if (!CreateProcessW(exe, new StringBuilder("\"" + exe + "\" " + args), IntPtr.Zero, IntPtr.Zero, false, 0x4000, IntPtr.Zero, dir, ref si, out pi)) { CloseDesktop(d); return -3; }
    int code;
    if (WaitForSingleObject(pi.p, (uint)seconds * 1000) != 0) { TerminateProcess(pi.p, 9); WaitForSingleObject(pi.p, 10000); code = -1; }
    else { uint c; GetExitCodeProcess(pi.p, out c); code = (int)c; }
    CloseHandle(pi.t); CloseHandle(pi.p); CloseDesktop(d);
    return code;
  }
}
'@

# 試す曲: UnitTests\Replays の譜面と音源を、Shift_JIS で表せない文字の名前で置く
function New-TestFolder([string]$root) {
    New-Item -ItemType Directory -Force -Path (Join-Path $root 'Skins') | Out-Null
    Copy-Item -LiteralPath $Game -Destination $root
    Copy-Item -LiteralPath $skin -Destination (Join-Path $root 'Skins\Default') -Recurse
    $utf8 = New-Object System.Text.UTF8Encoding($true)
    $ogg = Join-Path $here 'Replays\a.ogg'
    $songs = Join-Path $root 'Songs\テスト🎵髙한'
    New-Item -ItemType Directory -Force -Path $songs | Out-Null
    [IO.File]::WriteAllText((Join-Path $songs 'genre.ini'), "[Genre]`r`nGenreName=テスト🎵한`r`nGenreColor=#ff8040`r`nFontColor=#ffffff`r`n", $utf8)
    $basic = [IO.File]::ReadAllText((Join-Path $here 'Replays\basic.tja')).Replace('WAVE:a.ogg', 'WAVE:音源🎵髙.ogg').Replace('TITLE:BASIC', 'TITLE:曲🎵髙한')
    [IO.File]::WriteAllText((Join-Path $songs '曲🎵髙한.tja'), $basic, $utf8)
    Copy-Item -LiteralPath $ogg -Destination (Join-Path $songs '音源🎵髙.ogg')
    Copy-Item -LiteralPath $ogg -Destination (Join-Path $songs 'a.ogg')
    $dan = Join-Path $root 'Songs\段位🎵髙한'
    New-Item -ItemType Directory -Force -Path $dan | Out-Null
    [IO.File]::WriteAllText((Join-Path $dan '段位🎵.tja'), "TITLE:段位🎵`nBPM:120`nGENRE:段位-青`nCOURSE:Dan`nLEVEL:1`nEXAM1:jb,100,100,l`n#START`n" +
        "#NEXTSONG 一曲目🎵,sub,J-POP,一曲目髙🎵.ogg,1000,0,3,3,false`n1111,`n2222,`n1212,`n" +
        "#NEXTSONG 二曲目한,sub,J-POP,二曲目한🎵.ogg,1000,0,3,3,false`n1111,`n2222,`n1212,`n#END`n", $utf8)
    Copy-Item -LiteralPath $ogg -Destination (Join-Path $dan '一曲目髙🎵.ogg')
    Copy-Item -LiteralPath $ogg -Destination (Join-Path $dan '二曲目한🎵.ogg')
    $config = '{ "FirstRun": false, "MultiBoot": true, "SkinName": "Default", "SongDirectories": [ "Songs" ], "SongVolume": 0.0, "SEVolume": 0.0, ' +
        '"FullScreen": false, "Exclusive": false, "DiscordRPC": false, "AutoPlay": false, "ReplaySave": true, "TrainingMode": false, "SongSpeed": 1.0, "JiroChartMode": false }'
    [IO.File]::WriteAllText((Join-Path $root 'config.json'), $config, (New-Object System.Text.UTF8Encoding($false)))
}

$failed = 0
foreach ($s in $scripts) {
    $root = Join-Path ([IO.Path]::GetTempPath()) ('fas-play-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
    try {
        New-TestFolder $root
        $report = Join-Path $root 'script-report.txt'
        $exe = Join-Path $root (Split-Path $Game -Leaf)
        Write-Output "== $($s.Name)"
        $code = [FasDesk]::Run($exe, "--script `"$($s.FullName)`" --report `"$report`"", $root, $Seconds)
        if (Test-Path -LiteralPath $report) { Get-Content -Encoding UTF8 -LiteralPath $report | Write-Output }
        else { Write-Output 'The game ended without writing a result.' }
        if (Test-Path -LiteralPath (Join-Path $root 'crash')) { Write-Output 'The game crashed (crash folder was written).'; $code = 1 }
        if ($code -eq -1) { Write-Output "Timed out after $Seconds seconds." }
        if ($code -ne 0) { $failed++ }
    }
    finally {
        if ($Keep) { Write-Output "Kept: $root" }
        elseif (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
    }
}
Write-Output ''
Write-Output "$($scripts.Count) scripts, $failed failed"
if ($failed -gt 0) { exit 1 } else { exit 0 }
