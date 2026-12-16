#if WINDOWS
using System;
using Microsoft.Maui.Handlers;
using Grid = Microsoft.UI.Xaml.Controls.Grid;
using pjsua2maui.Controls;
using pjsua2maui.Models;
using libpjsua2.maui;

namespace pjsua2maui.Platforms.Windows;

public partial class VideoViewHandler : ViewHandler<VideoView, Grid>, IVideoViewHandlerBridge
{
    public static IPropertyMapper<VideoView, VideoViewHandler> Mapper =
        new PropertyMapper<VideoView, VideoViewHandler>(ViewHandler.ViewMapper);

    public VideoViewHandler() : base(Mapper)
    {
    }

    protected override Grid CreatePlatformView()
    {
        var videoGrid = new Grid();
        return videoGrid;
    }

    public void ShowVideoWindow(SoftCall InCall, bool Show = true)
    {
        if (InCall != null &&
            InCall.vidWin != null &&
            InCall.vidPrev != null)
        {
            try
            {
                // WinUI 3 elements have no HWND to render into, so show the
                // renderer's own window instead of embedding it
                InCall.vidWin.Show(Show);
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"ERROR Windows Video: {ex.Message}");
            }
        }
    }
}
#endif