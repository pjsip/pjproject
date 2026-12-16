using libpjsua2.maui;

namespace pjsua2maui.Models
{
    public class SoftCall : Call
    {
        public VideoWindow vidWin;
        public VideoPreview vidPrev;

        // Sizes of the incoming and outgoing video, for the video layout.
        // Kept here as the call may be deleted when the UI needs them.
        public Size vidInSize;
        public Size vidOutSize;

        public SoftCall(SoftAccount acc, int call_id) : base(acc, call_id)
        {
            vidWin = null;
            vidPrev = null;
        }

        override public void onCallState(OnCallStateParam prm)
        {
            try
            {
                CallInfo ci = getInfo();
                if (ci.state ==
                    pjsip_inv_state.PJSIP_INV_STATE_DISCONNECTED)
                {
                    SoftApp.ep.utilLogWrite(3, "SoftCall", this.dump(true, ""));
                }
            }
            catch (Exception ex)
            {
                Console.WriteLine("Error : " + ex.Message);
            }

            // Should not delete this call instance (self) in this context,
            // so the observer should manage this call instance deletion
            // out of this callback context.
            SoftApp.observer.notifyCallState(this);
        }

        override public void onCallMediaState(OnCallMediaStateParam prm)
        {
            CallInfo ci;
            try
            {
                ci = getInfo();
            }
            catch (Exception)
            {
                return;
            }

            CallMediaInfoVector cmiv = ci.media;
            VideoWindow win = null;
            VideoPreview prev = null;

            for (int i = 0; i < cmiv.Count; i++)
            {
                CallMediaInfo cmi = cmiv[i];
                if (cmi.type == pjmedia_type.PJMEDIA_TYPE_AUDIO &&
                    (cmi.status ==
                            pjsua_call_media_status.PJSUA_CALL_MEDIA_ACTIVE ||
                     cmi.status ==
                            pjsua_call_media_status.PJSUA_CALL_MEDIA_REMOTE_HOLD))
                {
                    // connect ports
                    try
                    {
                        AudDevManager audMgr = SoftApp.ep.audDevManager();
                        AudioMedia am = getAudioMedia(i);
                        audMgr.getCaptureDevMedia().startTransmit(am);
                        am.startTransmit(audMgr.getPlaybackDevMedia());
                    }
                    catch (Exception e)
                    {
                        Console.WriteLine("Failed connecting media ports" +
                                          e.Message);
                        continue;
                    }
                }
                else if (cmi.type == pjmedia_type.PJMEDIA_TYPE_VIDEO &&
                           (cmi.status ==
                              pjsua_call_media_status.PJSUA_CALL_MEDIA_ACTIVE ||
                            cmi.status ==
                              pjsua_call_media_status.PJSUA_CALL_MEDIA_REMOTE_HOLD) &&
                           cmi.videoIncomingWindowId != pjsua2.INVALID_ID)
                {
                    win = new VideoWindow(cmi.videoIncomingWindowId);
                    prev = new VideoPreview(cmi.videoCapDev);
                    updateVideoSizes(i);
                }
            }

            // Null when the video was removed
            vidWin = win;
            vidPrev = prev;
            SoftApp.observer.notifyCallMediaState(this);
        }

        override public void onCallMediaEvent(OnCallMediaEventParam prm)
        {
            if (prm.ev.type != pjmedia_event_type.PJMEDIA_EVENT_FMT_CHANGED ||
                vidWin == null)
            {
                return;
            }

            updateVideoSizes((int)prm.medIdx);
            SoftApp.observer.notifyCallMediaState(this);
        }

        private void updateVideoSizes(int medIdx)
        {
            try
            {
                StreamInfo si = getStreamInfo((uint)medIdx);
                if (si.type != pjmedia_type.PJMEDIA_TYPE_VIDEO)
                    return;

                MediaFormatVideo dec = si.vidCodecParam.decFmt;
                MediaFormatVideo enc = si.vidCodecParam.encFmt;
                bool sending = ((int)si.dir &
                                (int)pjmedia_dir.PJMEDIA_DIR_ENCODING) != 0;

                vidInSize = new Size(dec.width, dec.height);
                vidOutSize = sending ? new Size(enc.width, enc.height)
                                     : Size.Zero;
                GC.KeepAlive(si);
            }
            catch (Exception ex)
            {
                Console.WriteLine("Error : " + ex.Message);
            }
        }
    }
}