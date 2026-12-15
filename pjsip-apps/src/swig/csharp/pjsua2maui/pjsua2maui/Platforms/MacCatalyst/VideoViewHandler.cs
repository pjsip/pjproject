#if MACCATALYST
using libpjsua2.maui;
using Microsoft.Maui.ApplicationModel;
using Microsoft.Maui.Handlers;
using pjsua2maui.Controls;
using pjsua2maui.Models;
using UIKit;

namespace pjsua2maui.Platforms.MacCatalyst;

public partial class VideoViewHandler : ViewHandler<Controls.VideoView, UIView>, IVideoViewHandlerBridge
{
    public static IPropertyMapper<Controls.VideoView, VideoViewHandler> Mapper =
        new PropertyMapper<Controls.VideoView, VideoViewHandler>(ViewHandler.ViewMapper);

    public VideoViewHandler() : base(Mapper)
    {
    }

    protected override UIView CreatePlatformView()
    {
        var uiView = new UIView();
        uiView.BackgroundColor = UIColor.Black;

        return uiView;
    }

    public void ShowVideoWindow(SoftCall InCall, bool Show = true)
    {
        if (InCall != null &&
            InCall.vidWin != null &&
            InCall.vidPrev != null &&
            Show)
        {
            // As on iOS, embed the renderer's own view: the Apple renderers
            // do not take a window from setWindow()
            VideoWindowInfo winInfo = InCall.vidWin.getInfo();
            IntPtr winPtr = winInfo.winHandle.handle.window;
            UIView inView = (UIView)ObjCRuntime.Runtime.GetNSObject(winPtr);
            if (inView == null)
                return;

            try
            {
                MainThread.BeginInvokeOnMainThread(() => {
                    var videoView = PlatformView;

                    videoView.AddSubview(inView);
                    inView.ContentMode = UIViewContentMode.ScaleAspectFit;
                    inView.Frame = videoView.Bounds;
                });
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"ERROR MacCatalyst Video: {ex.Message}");
            }
        }
    }
}
#endif