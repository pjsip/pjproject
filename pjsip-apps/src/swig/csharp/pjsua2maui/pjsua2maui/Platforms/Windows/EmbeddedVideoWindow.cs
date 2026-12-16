#if WINDOWS
using System;
using System.Runtime.InteropServices;
using libpjsua2.maui;

namespace pjsua2maui.Platforms.Windows;

/// <summary>
/// Places a renderer's window inside the app window, as WinUI 3 elements have
/// no HWND to render into. A window of the app is not passed to the renderer
/// instead, as SDL only handles windows of its own thread safely. The window
/// must be hidden and resizable.
/// </summary>
internal sealed class EmbeddedVideoWindow
{
    private const int GWL_STYLE = -16;
    private const int GWL_EXSTYLE = -20;
    private const int WS_CHILD = 0x40000000;
    private const int WS_DISABLED = 0x08000000;
    private const int WS_CLIPSIBLINGS = 0x04000000;
    private const int WS_EX_NOPARENTNOTIFY = 0x4;
    private const int WS_EX_LAYERED = 0x80000;
    private const uint LWA_ALPHA = 0x2;
    private const int HWND_TOP = 0;
    private const int SW_HIDE = 0;
    private const uint SWP_NOACTIVATE = 0x10;
    private const uint SWP_ASYNCWINDOWPOS = 0x4000;

    public IntPtr Handle => hwnd;

    private readonly VideoWindow window;
    private readonly IntPtr hwnd;
    private Rect rect;
    private bool shown;

    // Throws when the window is gone, as the call has ended
    public EmbeddedVideoWindow(VideoWindow win)
    {
        window = win;
        VideoWindowInfo info = win.getInfo();
        hwnd = info.winHandle.handle.window;
        GC.KeepAlive(info);
    }

    // Slow, as most of these calls wait for the renderer's thread, which only
    // polls its messages
    public void Embed(IntPtr parent)
    {
        // Layered, as otherwise the WinUI content is drawn over it. The parent
        // must never be notified, as its thread may be waiting for the
        // renderer to destroy the window.
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                          WS_EX_NOPARENTNOTIFY | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        // Without border. Disabled, so that it never takes the input focus.
        SetWindowLongPtrW(hwnd, GWL_STYLE,
                          WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS);
        SetParent(hwnd, parent);
    }

    // Also puts the window on top, and shows it once it has a size. Returns
    // false when there is no change.
    public bool Move(Rect r, bool force = false)
    {
        if (r == rect && !force)
            return false;

        rect = r;
        SetWindowPos(hwnd, HWND_TOP, (int)r.X, (int)r.Y, (int)r.Width,
                     (int)r.Height, SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        if (!shown && !r.IsEmpty)
        {
            window.Show(true);
            shown = true;
        }
        return true;
    }

    // Does nothing when the window is gone, as the call has ended
    public void Hide()
    {
        ShowWindowAsync(hwnd, SW_HIDE);
    }

    [DllImport("user32.dll")]
    private static extern IntPtr SetWindowLongPtrW(IntPtr hwnd, int index,
        IntPtr value);

    [DllImport("user32.dll")]
    private static extern IntPtr SetParent(IntPtr hwnd, IntPtr parent);

    [DllImport("user32.dll")]
    private static extern bool SetLayeredWindowAttributes(IntPtr hwnd,
        uint key, byte alpha, uint flags);

    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x,
        int y, int w, int h, uint flags);

    [DllImport("user32.dll")]
    private static extern bool ShowWindowAsync(IntPtr hwnd, int cmd);
}
#endif
