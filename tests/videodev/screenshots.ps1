# Save a screenshot of the whole screen to DIR every second, as a 24-bit BMP
# that vid_pattern.py reads, until stopped. Before each one, bring the
# windows of the processes named PROCESS (wildcards allowed) to the top, so
# that no other window covers them.
#
#   powershell -File screenshots.ps1 DIR [PROCESS]
param([Parameter(Mandatory)][string]$Dir, [string]$Process)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;

public static class TopWindows
{
    delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    static extern bool EnumWindows(EnumWindowsProc proc, IntPtr lParam);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll")]
    static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")]
    static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y,
                                    int cx, int cy, uint flags);

    public static void Raise(int[] pids)
    {
        EnumWindows(delegate(IntPtr hWnd, IntPtr lParam) {
            uint pid;
            GetWindowThreadProcessId(hWnd, out pid);
            if (Array.IndexOf(pids, (int)pid) >= 0 && IsWindowVisible(hWnd)) {
                /* HWND_TOPMOST, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE */
                SetWindowPos(hWnd, new IntPtr(-1), 0, 0, 0, 0, 0x13);
            }
            return true;
        }, IntPtr.Zero);
    }
}
'@

# .NET resolves a relative path against its own current directory
$Dir = (New-Item -ItemType Directory -Force $Dir).FullName
$screen = [System.Windows.Forms.SystemInformation]::VirtualScreen
$format = [System.Drawing.Imaging.PixelFormat]::Format24bppRgb
# Saved under this name first, so that stopping the script mid-save leaves
# no partial BMP for the check
$part = Join-Path $Dir 'screenshot.part'
for ($n = 0; ; $n++) {
    if ($Process) {
        $pids = @(Get-Process -Name $Process -ErrorAction SilentlyContinue |
                  ForEach-Object { $_.Id })
        if ($pids.Count) {
            [TopWindows]::Raise([int[]]$pids)
        }
    }
    $bmp = New-Object System.Drawing.Bitmap $screen.Width, $screen.Height, $format
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($screen.Left, $screen.Top, 0, 0, $bmp.Size)
    $bmp.Save($part, [System.Drawing.Imaging.ImageFormat]::Bmp)
    $g.Dispose()
    $bmp.Dispose()
    Move-Item $part (Join-Path $Dir ('{0:d3}.bmp' -f $n))
    Start-Sleep 1
}
