# Test helper: clicks (optional, in panel units) and saves a picture of the ToneDock panel only.
param([string]$Out, [string[]]$Do = @(), [switch]$Keep)
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class U { [DllImport("user32.dll")] public static extern IntPtr FindWindow(string c, string t); [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
[DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c); [DllImport("user32.dll")] public static extern int GetDpiForWindow(IntPtr h); [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h); [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l); public struct R { public int L, T, Rr, B; } }
"@
[void][U]::SetProcessDpiAwarenessContext([IntPtr](-4))
$t = [U]::FindWindow('ToneDockTray', [NullString]::Value); $p = [U]::FindWindow('ToneDockPanel', [NullString]::Value)
$sw = [Diagnostics.Stopwatch]::StartNew()
if (-not [U]::IsWindowVisible($p)) { [void][U]::SendMessage($t, 0x8004, 0, 0); "open took $($sw.ElapsedMilliseconds) ms" ; Start-Sleep -Milliseconds 350 }
$s = [U]::GetDpiForWindow($p) / 96
foreach ($d in $Do) { $a = $d -split ','; if ($a[0] -ne 'type') { $x = [int]([double]$a[1] * $s); $y = [int]([double]$a[2] * $s); $l = [IntPtr](($y -shl 16) -bor $x) }
  switch ($a[0]) { 'move' { [void][U]::SendMessage($p, 0x200, 0, $l) } 'click' { [void][U]::SendMessage($p, 0x200, 0, $l); [void][U]::SendMessage($p, 0x201, 0, $l); [void][U]::SendMessage($p, 0x202, 0, $l) } 'right' { [void][U]::SendMessage($p, 0x205, 0, $l) }
    'type' { foreach ($c in $a[1].ToCharArray()) { [void][U]::SendMessage($p, 0x102, [int]$c, 0) }; [void][U]::SendMessage($p, 0x100, 13, 0) }
    'drag' { [void][U]::SendMessage($p, 0x201, 0, $l); $l2 = [IntPtr](([int]([double]$a[4] * $s) -shl 16) -bor [int]([double]$a[3] * $s)); [void][U]::SendMessage($p, 0x200, 0, $l2); [void][U]::SendMessage($p, 0x202, 0, $l2) } }
  Start-Sleep -Milliseconds 120 }
Start-Sleep -Milliseconds 200; $r = New-Object U+R; [void][U]::GetWindowRect($p, [ref]$r)
"window $($r.L),$($r.T) $($r.Rr-$r.L)x$($r.B-$r.T) scale $s visible $([U]::IsWindowVisible($p)) focused $([U]::GetForegroundWindow() -eq $p)"
$b = New-Object Drawing.Bitmap ($r.Rr - $r.L + 40), ($r.B - $r.T + 40); $g = [Drawing.Graphics]::FromImage($b); $g.CopyFromScreen($r.L - 20, $r.T - 20, 0, 0, $b.Size); $b.Save($Out)
if (-not $Keep) { [void][U]::SendMessage($p, 0x100, 27, 0) }
