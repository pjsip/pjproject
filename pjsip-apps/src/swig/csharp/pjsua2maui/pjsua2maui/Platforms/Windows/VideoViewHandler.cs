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
    private SoftCall call;
    private VideoPreview preview;
    private EmbeddedVideoWindow remoteView;
    private EmbeddedVideoWindow previewView;
    private Size previewSize;
    private bool embedded;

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

    protected override void ConnectHandler(Grid platformView)
    {
        base.ConnectHandler(platformView);
        platformView.LayoutUpdated += OnLayoutUpdated;
    }

    protected override void DisconnectHandler(Grid platformView)
    {
        platformView.LayoutUpdated -= OnLayoutUpdated;
        CloseVideo();
        base.DisconnectHandler(platformView);
    }

    public void UpdateVideo(SoftCall inCall)
    {
        ShowVideoWindow(inCall);
    }

    public async void ShowVideoWindow(SoftCall InCall, bool Show = true)
    {
        VideoWindow win = InCall?.vidWin;
        VideoPreview prev = InCall?.vidPrev;

        if (!Show || win == null || prev == null)
        {
            CloseVideo();
            return;
        }

        try
        {
            var view = new EmbeddedVideoWindow(win);
            if (view.Handle == remoteView?.Handle)
            {
                UpdateVideoLayout();
                return;
            }

            CloseVideo();

            var window = (Microsoft.UI.Xaml.Window)
                         VirtualView.Window.Handler.PlatformView;
            IntPtr parent = WinRT.Interop.WindowNative.GetWindowHandle(window);

            call = InCall;
            remoteView = view;
            EmbeddedVideoWindow local = InCall.vidSending ?
                                        StartPreview(prev) : null;
            previewView = local;

            await Task.Run(() =>
            {
                view.Embed(parent);
                local?.Embed(parent);
            });
            // The video may have been closed meanwhile
            if (remoteView != view)
                return;
            embedded = true;
            UpdateVideoLayout();
        }
        catch (Exception ex)
        {
            System.Diagnostics.Debug.WriteLine($"ERROR Windows Video: {ex.Message}");
        }
    }

    // Returns null when it fails, as the remote video is still to be shown
    private EmbeddedVideoWindow StartPreview(VideoPreview prev)
    {
        try
        {
            VideoPreviewOpParam prm = new VideoPreviewOpParam();
            prm.show = false;
            prm.windowFlags = SoftApp.WND_RESIZABLE;
            prev.start(prm);
            preview = prev;

            // May differ from the size being sent, as the call may keep the
            // window when that changes
            VideoWindow win = prev.getVideoWindow();
            VidConfPortInfo info = win.getVideoMedia().getPortInfo();
            previewSize = new Size(info.format.width, info.format.height);
            GC.KeepAlive(info);
            return new EmbeddedVideoWindow(win);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Debug.WriteLine($"ERROR Windows Video: {ex.Message}");
            return null;
        }
    }

    // Centers the remote video in the view, with a small local preview in its
    // bottom right corner
    private void UpdateVideoLayout()
    {
        if (!embedded || PlatformView?.XamlRoot == null)
            return;

        double scale = PlatformView.XamlRoot.RasterizationScale;
        var pos = PlatformView.TransformToVisual(null).TransformPoint(
                                        new global::Windows.Foundation.Point());
        var view = new Rect(pos.X * scale, pos.Y * scale,
                            PlatformView.ActualWidth * scale,
                            PlatformView.ActualHeight * scale);

        try
        {
            Size size = Fit(call.vidInSize, view.Size);
            var r = new Rect(view.X + (view.Width - size.Width) / 2,
                             view.Y + (view.Height - size.Height) / 2,
                             size.Width, size.Height);
            bool moved = remoteView.Move(r);

            if (previewView != null)
            {
                size = Fit(previewSize, r.Size / 3);
                r = new Rect(r.Right - size.Width, r.Bottom - size.Height,
                             size.Width, size.Height);
                previewView.Move(r, moved);
            }
        }
        catch (Exception ex)
        {
            System.Diagnostics.Debug.WriteLine($"ERROR Windows Video: {ex.Message}");
        }
    }

    private void CloseVideo()
    {
        // The windows stay when the page is left during the call
        previewView?.Hide();
        remoteView?.Hide();
        try
        {
            // Otherwise the capture device stays open after the call
            preview?.stop();
        }
        catch (Exception ex)
        {
            System.Diagnostics.Debug.WriteLine($"ERROR Windows Video: {ex.Message}");
        }
        remoteView = previewView = null;
        embedded = false;
        preview = null;
        call = null;
    }

    private void OnLayoutUpdated(object sender, object e)
    {
        UpdateVideoLayout();
    }

    private static Size Fit(Size video, Size area)
    {
        if (video.IsZero)
            return area;

        double ratio = Math.Min(area.Width / video.Width,
                                area.Height / video.Height);
        return new Size(Math.Round(video.Width * ratio),
                        Math.Round(video.Height * ratio));
    }
}
#endif
