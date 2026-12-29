# 部屋コードの確認: ゲームを 2 つ同時に動かし、片方が部屋を作り、もう片方が部屋コードで入って 1 曲演奏する
# 本物の Epic Online Services につなぐので、インターネットが要る (送るのは匿名の ID だけ)。play.bat には含めない
#   powershell -ExecutionPolicy Bypass -File UnitTests\play-room.ps1 -Game <exe> [-Relay] [-Keep]
# 初めて動かす時だけ、Windows のファイアウォールがホストと参加者の分の許可を求める (%TEMP%\fas-room で動かす)
# -Relay: 直接つながず、Epic の中継サーバーを必ず通す
param([string]$Game, [int]$Seconds = 240, [switch]$Relay, [switch]$Keep)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not (Test-Path -LiteralPath $Game)) { Write-Output "The game was not found: $Game"; exit 2 }
$Game = (Resolve-Path -LiteralPath $Game).Path
$dir = Split-Path $Game
$sdk = Join-Path $dir 'dll'
$skin = @("$dir\Skins\Default", "$here\..\x64\Release\FreedomApopicStyle\Skins\Default") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $skin -or -not (Test-Path -LiteralPath (Join-Path $sdk 'EOSSDK-Win64-Shipping.dll'))) { Write-Output 'The Default skin or dll\EOSSDK-Win64-Shipping.dll was not found.'; exit 2 }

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
  // 別のデスクトップで動かす: 窓やダイアログが画面に出ず、前面もキー入力も奪わない
  static IntPtr s_Desk;
  public static IntPtr Start(string exe, string args, string dir) {
    string name = "FasRoom" + System.Diagnostics.Process.GetCurrentProcess().Id;
    if (s_Desk == IntPtr.Zero) s_Desk = CreateDesktopW(name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero);
    if (s_Desk == IntPtr.Zero) return IntPtr.Zero;
    var si = new SI(); si.cb = Marshal.SizeOf(si); si.desk = "WinSta0\\" + name; PI pi;
    if (!CreateProcessW(exe, new StringBuilder("\"" + exe + "\" " + args), IntPtr.Zero, IntPtr.Zero, false, 0x4000, IntPtr.Zero, dir, ref si, out pi)) return IntPtr.Zero;
    CloseHandle(pi.t);
    return pi.p;
  }
  // 時間内に終わらなければ止めて -1
  public static int Wait(IntPtr p, int seconds) {
    int code;
    if (WaitForSingleObject(p, (uint)Math.Max(seconds, 1) * 1000) != 0) { TerminateProcess(p, 9); WaitForSingleObject(p, 10000); code = -1; }
    else { uint c; GetExitCodeProcess(p, out c); code = (int)c; }
    CloseHandle(p);
    return code;
  }
}
'@

# ホストだけが曲を持つ (参加者には、ホストから送られた譜面と音源で演奏してもらう)
function New-RoomFolder([string]$root, [bool]$songs, [string]$name) {
    New-Item -ItemType Directory -Force -Path (Join-Path $root 'Skins'), (Join-Path $root 'Songs') | Out-Null
    Copy-Item -LiteralPath $Game -Destination $root
    Copy-Item -LiteralPath $sdk -Destination (Join-Path $root 'dll') -Recurse
    Copy-Item -LiteralPath $skin -Destination (Join-Path $root 'Skins\Default') -Recurse
    if ($songs) {
        $utf8 = New-Object System.Text.UTF8Encoding($true)
        $folder = Join-Path $root 'Songs\テスト🎵髙한'
        New-Item -ItemType Directory -Force -Path $folder | Out-Null
        [IO.File]::WriteAllText((Join-Path $folder 'genre.ini'), "[Genre]`r`nGenreName=テスト🎵한`r`nGenreColor=#ff8040`r`nFontColor=#ffffff`r`n", $utf8)
        $basic = [IO.File]::ReadAllText((Join-Path $here 'Replays\basic.tja')).Replace('WAVE:a.ogg', 'WAVE:音源🎵髙.ogg').Replace('TITLE:BASIC', 'TITLE:曲🎵髙한')
        [IO.File]::WriteAllText((Join-Path $folder '曲🎵髙한.tja'), $basic, $utf8)
        Copy-Item -LiteralPath (Join-Path $here 'Replays\a.ogg') -Destination (Join-Path $folder '音源🎵髙.ogg')
    }
    $config = '{ "FirstRun": false, "MultiBoot": true, "SkinName": "Default", "SongDirectories": [ "Songs" ], "SongVolume": 0.0, "SEVolume": 0.0, ' +
        '"FullScreen": false, "Exclusive": false, "DiscordRPC": false, "AutoPlay": false, "JiroChartMode": false, "PlayerName": "' + $name + '" }'
    [IO.File]::WriteAllText((Join-Path $root 'config.json'), $config, (New-Object System.Text.UTF8Encoding($false)))
}

$failed = 0
# いつも同じ場所で動かす: 場所が変わると、Windows のファイアウォールが毎回新しいアプリとして許可を求める
$base = Join-Path ([IO.Path]::GetTempPath()) 'fas-room'
$only = New-Object Threading.Mutex($false, 'FasRoomTest')
try { $mine = $only.WaitOne(0) } catch [Threading.AbandonedMutexException] { $mine = $true }
if (-not $mine) { Write-Output 'Another room test is running.'; exit 2 }
if (Test-Path -LiteralPath $base) { Remove-Item -LiteralPath $base -Recurse -Force }     # 前の -Keep の残り
$until = (Get-Date).AddSeconds($Seconds)
$running = @()
try {
    foreach ($role in 'host', 'guest') {
        $root = Join-Path $base $role
        New-RoomFolder $root ($role -eq 'host') $role
        $script = Join-Path $base "$role.txt"
        $text = [IO.File]::ReadAllText((Join-Path $here "Scripts\Room\$role.txt"))
        if ($Relay) { $text = "room relay`r`n" + $text }
        [IO.File]::WriteAllText($script, $text, (New-Object System.Text.UTF8Encoding($true)))
    }
    foreach ($role in 'host', 'guest') {
        $root = Join-Path $base $role
        $process = [FasDesk]::Start((Join-Path $root (Split-Path $Game -Leaf)), "--script `"$base\$role.txt`" --report `"$base\$role-report.txt`"", $root)
        if ($process -eq [IntPtr]::Zero) { Write-Output "The $role could not be started."; $failed++; break }
        $running += , @($role, $process)
    }
    foreach ($r in $running) {
        $role = $r[0]
        $code = [FasDesk]::Wait($r[1], [int]($until - (Get-Date)).TotalSeconds)
        Write-Output "== $role (exit code $code)"
        $report = Join-Path $base "$role-report.txt"
        if (Test-Path -LiteralPath $report) { Get-Content -Encoding UTF8 -LiteralPath $report | Write-Output }
        else { Write-Output 'The game ended without writing a result.' }
        if (Test-Path -LiteralPath (Join-Path $base "$role\crash")) { Write-Output 'The game crashed (crash folder was written).'; $code = 1 }
        if ($code -ne 0) { $failed++ }
    }
}
finally {
    if ($Keep) { Write-Output "Kept: $base" }
    elseif (Test-Path -LiteralPath $base) { Remove-Item -LiteralPath $base -Recurse -Force }
}
Write-Output "$failed failed"
if ($failed -gt 0) { exit 1 } else { exit 0 }
