/*
 * Copyright (C) 2012-2026 Teluu Inc. (http://www.teluu.com)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */
#include <pjsua2/call.hpp>
#include <pjsua2/endpoint.hpp>
#include <pj/ctype.h>
#include "call_guard.hpp"
#include "util.hpp"

using namespace pj;
using namespace std;

#include <pjsua-lib/pjsua_internal.h>

#define THIS_FILE               "call.cpp"

namespace {

class CallOwnerScope
{
public:
    CallOwnerScope(pjsua_call_id id, const Call *owner)
    {
        PJSUA2_CHECK_EXPR(pjsua_call_owner_scope_begin(&scope, id, owner));
    }

    ~CallOwnerScope()
    {
        pjsua_call_owner_scope_end(&scope);
    }

private:
    CallOwnerScope(const CallOwnerScope &);
    CallOwnerScope &operator=(const CallOwnerScope &);

    pjsua_call_owner_scope scope;
};

} // namespace

///////////////////////////////////////////////////////////////////////////////

/* Avoid conflict with predefined standard macros. */
#undef max
#undef min

MathStat::MathStat()
: n(0), max(0), min(0), last(0), mean(0)
{
}

void MathStat::fromPj(const pj_math_stat &prm)
{
    this->n    = prm.n;
    this->max  = prm.max;
    this->min  = prm.min;
    this->last = prm.last;
    this->mean = prm.mean;
}

void RtcpStreamStat::fromPj(const pjmedia_rtcp_stream_stat &prm)
{
    this->update.fromPj(prm.update);
    this->updateCount     = prm.update_cnt;
    this->pkt             = (unsigned)prm.pkt;
    this->bytes           = (unsigned)prm.bytes;
    this->discard         = prm.discard;
    this->loss            = prm.loss;
    this->reorder         = prm.loss;
    this->dup             = prm.dup;
    this->lossPeriodUsec.fromPj(prm.loss_period);
    this->lossType.burst  = prm.loss_type.burst;
    this->lossType.random = prm.loss_type.random;
    this->jitterUsec.fromPj(prm.jitter);
}

void RtcpSdes::fromPj(const pjmedia_rtcp_sdes &prm)
{
    this->cname = pj2Str(prm.cname);
    this->name  = pj2Str(prm.name);
    this->email = pj2Str(prm.email);
    this->phone = pj2Str(prm.phone);
    this->loc   = pj2Str(prm.loc);
    this->tool  = pj2Str(prm.tool);
    this->note  = pj2Str(prm.note);
}

void RtcpStat::fromPj(const pjmedia_rtcp_stat &prm)
{
    this->start.fromPj(prm.start);
    this->txStat.fromPj(prm.tx);
    this->rxStat.fromPj(prm.rx);
    this->rttUsec.fromPj(prm.rtt);
    this->rtpTxLastTs  = prm.rtp_tx_last_ts;
    this->rtpTxLastSeq = prm.rtp_tx_last_seq;
#if defined(PJMEDIA_RTCP_STAT_HAS_IPDV) && PJMEDIA_RTCP_STAT_HAS_IPDV!=0
    this->rxIpdvUsec.fromPj(prm.rx_ipdv);
#endif
#if defined(PJMEDIA_RTCP_STAT_HAS_RAW_JITTER) && \
    PJMEDIA_RTCP_STAT_HAS_RAW_JITTER!=0
    this->rxRawJitterUsec.fromPj(prm.rx_raw_jitter);
#endif
    this->peerSdes.fromPj(prm.peer_sdes);
}

void JbufState::fromPj(const pjmedia_jb_state &prm)
{
    this->frameSize    = prm.frame_size;
    this->minPrefetch  = prm.min_prefetch;
    this->maxPrefetch  = prm.max_prefetch;
    this->burst        = prm.burst;
    this->prefetch     = prm.prefetch;
    this->size         = prm.size;
    this->avgDelayMsec = prm.avg_delay;
    this->minDelayMsec = prm.min_delay;
    this->maxDelayMsec = prm.max_delay;
    this->devDelayMsec = prm.dev_delay;
    this->avgBurst     = prm.avg_burst;
    this->lost         = prm.lost;
    this->discard      = prm.discard;
    this->empty        = prm.empty;
}

void SdpSession::fromPj(const pjmedia_sdp_session &sdp)
{
#if PJSUA2_MAX_SDP_BUF_LEN
    char buf[PJSUA2_MAX_SDP_BUF_LEN];
    int len;

    len = pjmedia_sdp_print(&sdp, buf, sizeof(buf));
    wholeSdp = (len > -1? string(buf, len): "");
#else
    wholeSdp = "";
#endif    
    pjSdpSession = (void *)&sdp;
}

void MediaTransportInfo::fromPj(const pjmedia_transport_info &info)
{
    char straddr[PJ_INET6_ADDRSTRLEN+10];
   
    localRtpName = localRtcpName = srcRtpName = srcRtcpName = "";    
    if (pj_sockaddr_has_addr(&info.sock_info.rtp_addr_name)) { 
        pj_sockaddr_print(&info.sock_info.rtp_addr_name, straddr, 
                          sizeof(straddr), 3);
        localRtpName = straddr;
    }

    if (pj_sockaddr_has_addr(&info.sock_info.rtcp_addr_name)) { 
        pj_sockaddr_print(&info.sock_info.rtcp_addr_name, straddr, 
                          sizeof(straddr), 3);
        localRtcpName = straddr;
    }

    if (pj_sockaddr_has_addr(&info.src_rtp_name)) {     
        pj_sockaddr_print(&info.src_rtp_name, straddr, sizeof(straddr), 3);
        srcRtpName = straddr;
    }

    if (pj_sockaddr_has_addr(&info.src_rtcp_name)) { 
        pj_sockaddr_print(&info.src_rtcp_name, straddr, sizeof(straddr), 3);
        srcRtcpName = straddr;
    }
}

//////////////////////////////////////////////////////////////////////////////

CallOpParam::CallOpParam(bool useDefaultCallSetting)
: statusCode(pjsip_status_code(0)), reason(""), options(0)
{
    sdp.wholeSdp = "";
    if (useDefaultCallSetting)
        opt = CallSetting(true);
}

CallSendRequestParam::CallSendRequestParam()
: method("")
{
}

CallVidSetStreamParam::CallVidSetStreamParam()
{
#if PJSUA_HAS_VIDEO
    pjsua_call_vid_strm_op_param prm;
    
    pjsua_call_vid_strm_op_param_default(&prm);
    this->medIdx = prm.med_idx;
    this->dir    = prm.dir;
    this->capDev = prm.cap_dev;
#endif
}

CallSendDtmfParam::CallSendDtmfParam()
{
    pjsua_call_send_dtmf_param param;
    pjsua_call_send_dtmf_param_default(&param);
    fromPj(param);
}

pjsua_call_send_dtmf_param CallSendDtmfParam::toPj() const
{
    pjsua_call_send_dtmf_param param;
    pjsua_call_send_dtmf_param_default(&param);
    param.method    = this->method;
    param.duration  = this->duration;
    param.digits    = str2Pj(this->digits);
    return param;
}

void CallSendDtmfParam::fromPj(const pjsua_call_send_dtmf_param &param)
{
    this->method    = param.method;
    this->duration  = param.duration;
    this->digits    = pj2Str(param.digits);
}

CallSendTextParam::CallSendTextParam()
{
    medIdx = -1;
}

CallSetting::CallSetting(bool useDefaultValues)
{
    if (useDefaultValues) {
        pjsua_call_setting setting;
    
        pjsua_call_setting_default(&setting);
        fromPj(setting);
    } else {
        flag                = 0;
        reqKeyframeMethod   = 0;
        audioCount          = 0;
        videoCount          = 0;
        textCount           = 0;
    }
}

bool CallSetting::isEmpty() const
{
    return (flag == 0 && reqKeyframeMethod == 0 && audioCount == 0 &&
            videoCount == 0 && textCount == 0);
}

void CallSetting::fromPj(const pjsua_call_setting &prm)
{
    int i, mi;

    this->flag              = prm.flag;
    this->reqKeyframeMethod = prm.req_keyframe_method;
    this->audioCount        = prm.aud_cnt;
    this->videoCount        = prm.vid_cnt;
    this->textCount         = prm.txt_cnt;
    this->mediaDir.clear();
    this->customCallId      = pj2Str(prm.custom_call_id);

    /* Since we don't know the size of media_dir array, we populate
     * mediaDir vector up to the element with non-default value.
     */
    for (mi = PJMEDIA_MAX_SDP_MEDIA - 1; mi >= 0; mi--) {
        if (prm.media_dir[mi] != PJMEDIA_DIR_ENCODING_DECODING) break;
    }
    for (i = 0; i <= mi; i++) {
        this->mediaDir.push_back(prm.media_dir[i]);
    }
}

pjsua_call_setting CallSetting::toPj() const
{
    pjsua_call_setting setting;
    unsigned mi;

    /* This is important to initialize media_dir array. */
    pjsua_call_setting_default(&setting);

    setting.flag                = this->flag;
    setting.req_keyframe_method = this->reqKeyframeMethod;
    setting.aud_cnt             = this->audioCount;
    setting.vid_cnt             = this->videoCount;
    setting.txt_cnt             = this->textCount;
    for (mi = 0; mi < this->mediaDir.size(); mi++) {
        setting.media_dir[mi] = (pjmedia_dir)this->mediaDir[mi];
    }

    if( ! this->customCallId.empty()) {
        setting.custom_call_id = str2Pj(this->customCallId);
    }
    
    return setting;
}


CallMediaInfo::CallMediaInfo()
: index(0xFF),
  type(PJMEDIA_TYPE_NONE),
  dir(PJMEDIA_DIR_NONE),
  status(PJSUA_CALL_MEDIA_NONE),
  audioConfSlot(PJSUA_INVALID_ID),
  videoIncomingWindowId(PJSUA_INVALID_ID),
  videoWindow(PJSUA_INVALID_ID),
  videoCapDev(PJMEDIA_VID_INVALID_DEV)
{
}

void CallMediaInfo::fromPj(const pjsua_call_media_info &prm)
{
    this->index                     = prm.index;
    this->type                      = prm.type;
    this->dir                       = prm.dir;
    this->status                    = prm.status;
    if (this->type == PJMEDIA_TYPE_AUDIO) {
        this->audioConfSlot         = (int)prm.stream.aud.conf_slot;
    } else if (this->type == PJMEDIA_TYPE_VIDEO) {
        this->videoIncomingWindowId = prm.stream.vid.win_in;
        this->videoWindow           = VideoWindow(prm.stream.vid.win_in);
        this->videoCapDev           = prm.stream.vid.cap_dev;
    }
}

void CallInfo::fromPj(const pjsua_call_info &pci)
{
    unsigned mi;
    
    id                  = pci.id;
    role                = pci.role;
    accId               = pci.acc_id;
    localUri            = pj2Str(pci.local_info);
    localContact        = pj2Str(pci.local_contact);
    remoteUri           = pj2Str(pci.remote_info);
    remoteContact       = pj2Str(pci.remote_contact);
    callIdString        = pj2Str(pci.call_id);
    setting.fromPj(pci.setting);
    state               = pci.state;
    stateText           = pj2Str(pci.state_text);
    lastStatusCode      = pci.last_status;
    lastReason          = pj2Str(pci.last_status_text);
    connectDuration.fromPj(pci.connect_duration);
    totalDuration.fromPj(pci.total_duration);
    remOfferer          = PJ2BOOL(pci.rem_offerer);
    remAudioCount       = pci.rem_aud_cnt;
    remVideoCount       = pci.rem_vid_cnt;
    remTextCount        = pci.rem_txt_cnt;
    
    for (mi = 0; mi < pci.media_cnt; mi++) {
        CallMediaInfo med;
        
        med.fromPj(pci.media[mi]);
        media.push_back(med);
    }
    for (mi = 0; mi < pci.prov_media_cnt; mi++) {
        CallMediaInfo med;
        
        med.fromPj(pci.prov_media[mi]);
        provMedia.push_back(med);
    }
}

void StreamInfo::fromPj(const pjsua_stream_info &info)
{
    char straddr[PJ_INET6_ADDRSTRLEN+10];

    type = info.type;
    if (type == PJMEDIA_TYPE_AUDIO) {
        proto = info.info.aud.proto;
        dir = info.info.aud.dir;
        pj_sockaddr_print(&info.info.aud.rem_addr, straddr, sizeof(straddr), 3);
        remoteRtpAddress = straddr;
        pj_sockaddr_print(&info.info.aud.rem_rtcp, straddr, sizeof(straddr), 3);
        remoteRtcpAddress = straddr;
        txPt = info.info.aud.tx_pt;
        rxPt = info.info.aud.rx_pt;
        audTxEventPt = info.info.aud.tx_event_pt;
        audRxEventPt = info.info.aud.rx_event_pt;
        codecName = pj2Str(info.info.aud.fmt.encoding_name);
        codecClockRate = info.info.aud.fmt.clock_rate;
        audCodecParam.fromPj(*info.info.aud.param);
        jbInit = info.info.aud.jb_init;
        jbMinPre = info.info.aud.jb_min_pre;
        jbMaxPre = info.info.aud.jb_max_pre;
        jbMax = info.info.aud.jb_max;
        jbDiscardAlgo = info.info.aud.jb_discard_algo;
#if defined(PJMEDIA_STREAM_ENABLE_KA) && (PJMEDIA_STREAM_ENABLE_KA != 0)
        useKa = PJ2BOOL(info.info.aud.use_ka);
        startCountKa = info.info.aud.ka_cfg.start_count;
        startIntervalKa =  info.info.aud.ka_cfg.start_interval;
        intervalKa = info.info.aud.ka_cfg.ka_interval;
#endif
        rtcpSdesByeDisabled = PJ2BOOL(info.info.aud.rtcp_sdes_bye_disabled);
    } else if (type == PJMEDIA_TYPE_VIDEO) {
        proto = info.info.vid.proto;
        dir = info.info.vid.dir;
        pj_sockaddr_print(&info.info.vid.rem_addr, straddr, sizeof(straddr), 3);
        remoteRtpAddress = straddr;
        pj_sockaddr_print(&info.info.vid.rem_rtcp, straddr, sizeof(straddr), 3);
        remoteRtcpAddress = straddr;
        txPt = info.info.vid.tx_pt;
        rxPt = info.info.vid.rx_pt;
        codecName = pj2Str(info.info.vid.codec_info.encoding_name);
        codecClockRate = info.info.vid.codec_info.clock_rate;
        vidCodecParam.fromPj(*info.info.vid.codec_param);
        jbInit = info.info.vid.jb_init;
        jbMinPre = info.info.vid.jb_min_pre;
        jbMaxPre = info.info.vid.jb_max_pre;
        jbMax = info.info.vid.jb_max;
        jbDiscardAlgo = PJMEDIA_JB_DISCARD_NONE;
#if defined(PJMEDIA_STREAM_ENABLE_KA) && (PJMEDIA_STREAM_ENABLE_KA != 0)
        useKa = PJ2BOOL(info.info.vid.use_ka);
        startCountKa = info.info.vid.ka_cfg.start_count;
        startIntervalKa =  info.info.vid.ka_cfg.start_interval;
        intervalKa = info.info.vid.ka_cfg.ka_interval;
#endif
        rtcpSdesByeDisabled = PJ2BOOL(info.info.vid.rtcp_sdes_bye_disabled);
    } else if (type == PJMEDIA_TYPE_TEXT) {
        proto = info.info.txt.proto;
        dir = info.info.txt.dir;
        pj_sockaddr_print(&info.info.txt.rem_addr, straddr, sizeof(straddr), 3);
        remoteRtpAddress = straddr;
        pj_sockaddr_print(&info.info.txt.rem_rtcp, straddr, sizeof(straddr), 3);
        remoteRtcpAddress = straddr;
        txPt = info.info.txt.tx_pt;
        rxPt = info.info.txt.rx_pt;
        codecName = pj2Str(info.info.txt.fmt.encoding_name);
        codecClockRate = info.info.txt.fmt.clock_rate;
        jbInit = info.info.txt.jb_init;
        jbMinPre = info.info.txt.jb_min_pre;
        jbMaxPre = info.info.txt.jb_max_pre;
        jbMax = info.info.txt.jb_max;
        jbDiscardAlgo = PJMEDIA_JB_DISCARD_NONE;
#if defined(PJMEDIA_STREAM_ENABLE_KA) && (PJMEDIA_STREAM_ENABLE_KA != 0)
        useKa = PJ2BOOL(info.info.txt.use_ka);
        startCountKa = info.info.txt.ka_cfg.start_count;
        startIntervalKa =  info.info.txt.ka_cfg.start_interval;
        intervalKa = info.info.txt.ka_cfg.ka_interval;
#endif
        rtcpSdesByeDisabled = PJ2BOOL(info.info.txt.rtcp_sdes_bye_disabled);
    }
}

void StreamStat::fromPj(const pjsua_stream_stat &prm)
{
    rtcp.fromPj(prm.rtcp);
    jbuf.fromPj(prm.jbuf);
}

void OnCallRxTextParam::fromPj(const pjsua_txt_stream_data &prm)
{
    seq = prm.seq;
    ts = prm.ts;
    text = pj2Str(prm.text);
    medIdx = prm.med_idx;
}

///////////////////////////////////////////////////////////////////////////////

struct call_param
{
    pjsua_msg_data     *p_msg_data;
    pjsua_call_setting *p_opt;
    pj_str_t           *p_reason;
    pjmedia_sdp_session *sdp;
    pj_status_t         sdp_status;

public:
    /**
     * Default constructors with specified parameters.
     */
    call_param(const SipTxOption &tx_option);
    call_param(const SipTxOption &tx_option, const CallSetting &setting,
               const string &reason_str, pj_pool_t *pool = NULL,
               const string &sdp_str = "");

private:
    /* internal storages */
    pjsua_msg_data      msg_data;
    pjsua_call_setting  opt;
    pj_str_t            reason;
};

call_param::call_param(const SipTxOption &tx_option)
{
    pjsua_msg_data_init(&msg_data);
    if (tx_option.isEmpty()) {
        p_msg_data = NULL;
    } else {
        tx_option.toPj(msg_data);
        p_msg_data = &msg_data;
    }
    
    p_opt = NULL;
    p_reason = NULL;
    sdp = NULL;
    sdp_status = PJ_SUCCESS;
}

call_param::call_param(const SipTxOption &tx_option, const CallSetting &setting,
                       const string &reason_str, pj_pool_t *pool,
                       const string &sdp_str)
{
    if (tx_option.isEmpty()) {
        p_msg_data = NULL;
    } else {
        tx_option.toPj(msg_data);
        p_msg_data = &msg_data;
    }
    
    if (setting.isEmpty()) {
        p_opt = NULL;
    } else {
        opt = setting.toPj();
        p_opt = &opt;
    }
    
    reason = str2Pj(reason_str);
    p_reason = (reason.slen == 0? NULL: &reason);

    sdp = NULL;
    sdp_status = PJ_SUCCESS;
    if (pool != NULL && sdp_str != "") {
        sdp_status = parseCallSdp(pool, sdp_str, &sdp);
        if (sdp_status != PJ_SUCCESS) {
            PJ_PERROR(4,(THIS_FILE, sdp_status,
                         "Failed to parse SDP for call param"));
        }
    }
}

PoolGuard::PoolGuard(const char *name, const char *operation)
: pool_(NULL)
{
    if (name) {
        pool_ = pjsua_pool_create(name, 2048, 512);
        if (!pool_)
            PJSUA2_RAISE_ERROR2(PJ_ENOMEM, operation);
    }
}

/* Guards the links between Calls. The mutex is gone while the library isn't
 * running, and a thread that isn't registered can't lock it: it may only
 * delete a Call that was never used.
 */
class CallLinkLock
{
public:
    CallLinkLock() : mutex(pjsua_var.call_owner_mutex)
    {
        if (mutex && !pj_thread_is_registered())
            mutex = NULL;
        if (mutex)
            pj_mutex_lock(mutex);
    }
    ~CallLinkLock()
    {
        if (mutex)
            pj_mutex_unlock(mutex);
    }

private:
    pj_mutex_t *mutex;
};

CallCallbackGuard::CallCallbackGuard()
: detached(false)
{
    pj_bzero(&cb, sizeof(cb));
}

CallCallbackGuard::~CallCallbackGuard()
{
    /* The callback may have destroyed the library */
    if (!cb.owner || !pjsua_var.call_owner_mutex)
        return;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    pj_list_erase(&cb);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
}

/* Whether the object is no longer the owner of the call, nor was it when the
 * call was hung up, e.g. as it has been deleted. It is not accessed.
 */
static bool is_owner_gone(pjsua_call_id call_id, const void *owner)
{
    const pjsua_call *call = &pjsua_var.calls[call_id];
    bool gone;

    if (!pjsua_var.call_owner_mutex)
        return true;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    gone = (call->user_data != owner && call->hangup_owner != owner);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return gone;
}

/* Whether the owner's callbacks for the call are detached. Also after the
 * call was hung up, when the owner is the hangup owner.
 */
static bool is_detached(pjsua_call_id call_id, const void *owner)
{
    const pjsua_call *call = &pjsua_var.calls[call_id];
    bool detached;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    detached = call->cb_detached &&
               (call->user_data == owner || call->hangup_owner == owner);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return detached;
}

bool CallCallbackGuard::isCallGone(int call_id) const
{
    return is_owner_gone(call_id, cb.owner);
}

bool CallCallbackGuard::canGiveOwner(int call_id, bool has_new_call) const
{
    const pjsua_call *call = &pjsua_var.calls[call_id];
    bool can;

    if (!pjsua_var.call_owner_mutex)
        return false;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    can = (call->user_data == cb.owner &&
           (has_new_call || !call->cb_detached));
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return can;
}

/* Call::lookup(), counting the callback under the same lock */
Call *CallCallbackGuard::lookup(int call_id, const char *op)
{
    pjsua_call *call;
    Call *user_data;
    bool found;

    PJ_ASSERT_RETURN(!cb.owner && call_id >= 0 &&
                     call_id < (int)pjsua_var.ua_cfg.max_calls, NULL);

    call = &pjsua_var.calls[call_id];
    pj_mutex_lock(pjsua_var.call_owner_mutex);

    user_data = Call::lookupLocked(call_id);
    found = (user_data != NULL);
    /* The flag stays set after the owner is deleted, e.g. while its hangup
     * waits, and a new owner resets it.
     */
    detached = (call->cb_detached != PJ_FALSE);
    if (detached)
        user_data = NULL;
    if (user_data) {
        cb.owner = user_data;
        cb.thread = pj_thread_this();
        pj_list_push_back(&pjsua_var.call_cb_list, &cb);
    }

    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    if (!found && op) {
        PJ_LOG(1,(THIS_FILE,
                  "Error: cannot find Call instance for call id %d in "
                  "%s", call_id, op));
    }

    return user_data;
}

Call::Call(Account& account, int call_id)
: acc(&account), id(call_id), userData(NULL), xferChild(NULL),
  replaceChild(NULL), parent(NULL)
{
    if (call_id != PJSUA_INVALID_ID)
        pjsua_call_set_user_data(call_id, this);
}

/* Register the calling thread to PJLIB, if it isn't, until destroyed. Only
 * while the library is running, as PJLIB may not be initialized otherwise.
 */
class ScopedThread
{
public:
    ScopedThread()
    : status(PJ_SUCCESS), registered(false)
    {
        if (pjsua_var.call_owner_mutex && !pj_thread_is_registered()) {
            pj_thread_t *thread;

            pj_bzero(desc, sizeof(desc));
            status = pj_thread_register("pjsua2", desc, &thread);
            registered = (status == PJ_SUCCESS);
        }
    }

    ~ScopedThread()
    {
        if (registered)
            pj_thread_unregister();
    }

    pj_status_t status;

private:
    ScopedThread(const ScopedThread &);
    ScopedThread &operator=(const ScopedThread &);
    pj_thread_desc desc;
    bool registered;
};

Call::~Call()
{
    pjsua_state state;
    pjsua_call_id call_id;

    /* E.g. a garbage collector's, so that the links are removed under the
     * lock, and the call can be hung up.
     */
    ScopedThread scoped_thread;

    /* Once unlinked, this can't get a call from lookup() anymore, and has
     * the ID if it just did.
     */
    {
        CallLinkLock lock;

        unlinkParent();
        call_id = id;
        /* Below, after the hangup, unless returning before it */
        if (call_id == PJSUA_INVALID_ID || !pjsua_var.call_owner_mutex)
            unlinkChildren();
    }

    if (call_id == PJSUA_INVALID_ID || !pjsua_var.call_owner_mutex)
        return;

    /* Remove reference to this instance from PJSUA library, and hangup the
     * call if it is still active. A call that has reused the slot is left
     * alone.
     */
    pjsua_call_release_owner(call_id, this);

    /* A callback that was running until then may have set a child */
    {
        CallLinkLock lock;
        unlinkChildren();
    }

    /* The call's disconnection won't reach this object to clear them */
    state = pjsua_get_state();
    if (state > PJSUA_STATE_NULL && state < PJSUA_STATE_CLOSING) {
        try {
            clearMedias();
        } catch (Error &err) {
            // Ignore
            PJ_UNUSED_ARG(err);
        }
    }
}

/* Whether another thread is in a callback of the owner */
static bool has_other_callback(const void *owner)
{
    const pj_thread_t *this_thread = pj_thread_this();
    const pjsua_call_cb *cb;
    bool found = false;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    for (cb = pjsua_var.call_cb_list.next;
         cb != &pjsua_var.call_cb_list && !found; cb = cb->next)
    {
        found = (cb->owner == owner && cb->thread != this_thread);
    }
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return found;
}

void Call::detachCallbacks() PJSUA2_THROW(Error)
{
    enum { WAIT_STEP = 10 };
    unsigned i;

    if (!pjsua_var.call_owner_mutex || !pjsua_var.calls)
        return;

    ScopedThread scoped_thread;
    PJSUA2_CHECK_EXPR( scoped_thread.status );

    /* Keep user_data, the destructor needs it to hang up the call */
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        if (pjsua_var.calls[i].user_data == this)
            pjsua_var.calls[i].cb_detached = PJ_TRUE;
    }
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    if (has_other_callback(this)) {
        /* The callback may be waiting for the PJSUA lock */
        unsigned num_locks = PJSUA_RELEASE_LOCK();

        do {
            pj_thread_sleep(WAIT_STEP);
        } while (has_other_callback(this));

        PJSUA_RELOCK(num_locks);
    }
}

CallInfo Call::getInfo() const PJSUA2_THROW(Error)
{
    pjsua_call_info pj_ci;
    CallInfo ci;
    
    PJSUA2_CHECK_EXPR( pjsua_call_get_info(id, &pj_ci) );
    ci.fromPj(pj_ci);
    return ci;
}

bool Call::isActive() const
{
    if (id == PJSUA_INVALID_ID)
        return false;
    
    return (pjsua_call_is_active(id) != 0);
}

int Call::getId() const
{
    return id;
}

Call *Call::lookup(int call_id)
{
    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     NULL);

    /* In one step, as either Call may be deleted by another thread */
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    Call *call = lookupLocked(call_id);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return call;
}

/* Get the Call of a call, with call_owner_mutex held. Also used by
 * CallCallbackGuard, which then checks whether its callbacks are detached.
 */
Call *Call::lookupLocked(int call_id)
{
    pjsua_call *pj_call = &pjsua_var.calls[call_id];
    Call *call = (Call*)pj_call->user_data;
    if (call) {
        /* A new call from call transfer or call replace initially shares
         * user_data with its parent (so the user_data points to its parent's
         * Call instance). The first time it is seen, update its user_data to
         * its own Call instance, if the application has given one. That
         * also gives the new Call its callbacks if its parent's are detached.
         */
        if (call_id != call->id && !pj_call->owner_seen) {
            Call *new_call = pj_call->replacing ? call->replaceChild
                                                : call->xferChild;

            if (new_call && new_call->id == PJSUA_INVALID_ID) {
                new_call->unlinkParent();
                pjsua_call_change_owner(pj_call, new_call);
                call = new_call;
            }
        }
        pj_call->owner_seen = PJ_TRUE;

        /* A detached Call keeps its call, e.g. when the call is transferred
         * without a new Call. Only written if changed, as getId() doesn't
         * lock.
         */
        if (!pj_call->cb_detached && call->id != call_id)
            call->id = call_id;
    }

    return call;
}

/* Set the new Call given by the application, or NULL if none. */
void Call::setChild(Call *new_call, bool replace)
{
    CallLinkLock lock;
    Call *&child = replace ? replaceChild : xferChild;

    if (child)
        child->unlinkParent();
    if (new_call) {
        new_call->unlinkParent();
        new_call->parent = this;
        new_call->id = PJSUA_INVALID_ID;
        child = new_call;
    }
}

/* Remove the links between this and its parent, with the mutex held. */
void Call::unlinkParent()
{
    if (!parent)
        return;
    if (parent->xferChild == this)
        parent->xferChild = NULL;
    if (parent->replaceChild == this)
        parent->replaceChild = NULL;
    parent = NULL;
}

/* Remove the links between this and its children, with the mutex held. */
void Call::unlinkChildren()
{
    if (xferChild)
        xferChild->unlinkParent();
    if (replaceChild)
        replaceChild->unlinkParent();
}

bool Call::hasMedia() const
{
    return (pjsua_call_has_media(id) != 0);
}

Media *Call::getMedia(unsigned med_idx) const
{
    /* Check if the media index is valid and if the media has a valid port ID */
    if (med_idx >= medias.size() ||
        (medias[med_idx] && medias[med_idx]->getType() == PJMEDIA_TYPE_AUDIO &&
         ((AudioMedia *)medias[med_idx])->getPortId() == PJSUA_INVALID_ID))
    {
        return NULL;
    }
    
    return medias[med_idx];
}

AudioMedia Call::getAudioMedia(int med_idx) const PJSUA2_THROW(Error)
{
    pjsua_call_info pj_ci;
    pjsua_call_get_info(id, &pj_ci);
    
    if (med_idx < 0) {
        for (unsigned i = 0; i < pj_ci.media_cnt; ++i) {
            if (pj_ci.media[i].type == PJMEDIA_TYPE_AUDIO &&
                pj_ci.media[i].stream.aud.conf_slot != PJSUA_INVALID_ID)
            {
                med_idx = i;
                break;
            }
        }
        if (med_idx < 0) {
            PJSUA2_RAISE_ERROR3(PJ_ENOTFOUND, "getAudioMedia()",
                                "no active audio media");
        }
    }

    if (med_idx >= (int)pj_ci.media_cnt) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getAudioMedia()",
                            "invalid media index");
    }
    if (pj_ci.media[med_idx].type != PJMEDIA_TYPE_AUDIO) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getAudioMedia()",
                            "media is not audio");
    }
    if (pj_ci.media[med_idx].stream.aud.conf_slot == PJSUA_INVALID_ID) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getAudioMedia()",
                            "no audio slot (inactive?)");
    }

    AudioMediaHelper am;
    am.setPortId(pj_ci.media[med_idx].stream.aud.conf_slot);
    return am;
}

VideoMedia Call::getEncodingVideoMedia(int med_idx) const PJSUA2_THROW(Error)
{
    pjsua_call_info pj_ci;
    pjsua_call_get_info(id, &pj_ci);

    if (med_idx < 0) {
        for (unsigned i = 0; i < pj_ci.media_cnt; ++i) {
            if (pj_ci.media[i].type == PJMEDIA_TYPE_VIDEO &&
                pj_ci.media[i].stream.vid.enc_slot != PJSUA_INVALID_ID)
            {
                med_idx = i;
                break;
            }
        }
        if (med_idx < 0) {
            PJSUA2_RAISE_ERROR3(PJ_ENOTFOUND, "getEncodingVideoMedia()",
                                "no active encoding video media");
        }
    }

    if (med_idx >= (int)pj_ci.media_cnt) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getEncodingVideoMedia()",
                            "invalid media index");
    }
    if (pj_ci.media[med_idx].type != PJMEDIA_TYPE_VIDEO) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getEncodingVideoMedia()",
                            "media is not video");
    }
    if (pj_ci.media[med_idx].stream.vid.enc_slot == PJSUA_INVALID_ID) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getEncodingVideoMedia()",
                            "no encoding slot (recvonly?)");
    }

    VideoMediaHelper vm;
    vm.setPortId(pj_ci.media[med_idx].stream.vid.enc_slot);
    return vm;
}

VideoMedia Call::getDecodingVideoMedia(int med_idx) const PJSUA2_THROW(Error)
{
    pjsua_call_info pj_ci;
    pjsua_call_get_info(id, &pj_ci);

    if (med_idx < 0) {
        for (unsigned i = 0; i < pj_ci.media_cnt; ++i) {
            if (pj_ci.media[i].type == PJMEDIA_TYPE_VIDEO &&
                pj_ci.media[i].stream.vid.dec_slot != PJSUA_INVALID_ID)
            {
                med_idx = i;
                break;
            }
        }
        if (med_idx < 0) {
            PJSUA2_RAISE_ERROR3(PJ_ENOTFOUND, "getDecodingVideoMedia()",
                                "no active decoding video media");
        }
    }

    if (med_idx >= (int)pj_ci.media_cnt) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getDecodingVideoMedia()",
                            "invalid media index");
    }
    if (pj_ci.media[med_idx].type != PJMEDIA_TYPE_VIDEO) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getDecodingVideoMedia()",
                            "media is not video");
    }
    if (pj_ci.media[med_idx].stream.vid.dec_slot == PJSUA_INVALID_ID) {
        PJSUA2_RAISE_ERROR3(PJ_EINVAL, "getDecodingVideoMedia()",
                            "no decoding slot (sendonly?)");
    }

    VideoMediaHelper vm;
    vm.setPortId(pj_ci.media[med_idx].stream.vid.dec_slot);
    return vm;
}

pjsip_dialog_cap_status Call::remoteHasCap(int htype,
                                           const string &hname,
                                           const string &token) const
{
    pj_str_t pj_hname = str2Pj(hname);
    pj_str_t pj_token = str2Pj(token);
    
    return pjsua_call_remote_has_cap(id, htype,
                                     (htype == PJSIP_H_OTHER)? &pj_hname: NULL,
                                     &pj_token);
}

void Call::setUserData(Token user_data)
{
    userData = user_data;
}

Token Call::getUserData() const
{
    return userData;
}

pj_stun_nat_type Call::getRemNatType() PJSUA2_THROW(Error)
{
    pj_stun_nat_type nat;
    
    PJSUA2_CHECK_EXPR( pjsua_call_get_rem_nat_type(id, &nat) );
    
    return nat;
}

void Call::makeCall(const string &dst_uri, const CallOpParam &prm)
                    PJSUA2_THROW(Error)
{
    pj_str_t pj_dst_uri = str2Pj(dst_uri);
    PoolGuard pool_guard(prm.sdp.wholeSdp.empty()? NULL: "tmp-make-call",
                         "Call::makeCall()");

    call_param param(prm.txOption, prm.opt, prm.reason,
                     pool_guard.get(), prm.sdp.wholeSdp);
    pjsua_call_op_param op_param;
    pjsua_call_id call_id = PJSUA_INVALID_ID;
    const pjsua_call *call;
    PJSUA2_CHECK_RAISE_ERROR2(param.sdp_status, "Call::makeCall()");

    pjsua_call_op_param_default(&op_param);
    op_param.opt = param.p_opt;
    op_param.sdp = param.sdp;
    op_param.user_data = this;
    op_param.msg_data = param.p_msg_data;

    /* An unused new Call must not take this call */
    {
        CallLinkLock lock;
        unlinkParent();
        unlinkChildren();
    }

    PJSUA2_CHECK_EXPR( pjsua_call_make_call2(acc->getId(), &pj_dst_uri,
                                             &op_param, &call_id) );

    /* The application may have deleted this object in a callback, e.g. after
     * hanging up in onCallState(). Only access it if it still has the call.
     */
    if (!pjsua_var.call_owner_mutex)
        return;

    call = &pjsua_var.calls[call_id];
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    if (call->user_data == this || call->hangup_owner == this)
        id = call_id;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
}

void Call::answer(const CallOpParam &prm) PJSUA2_THROW(Error)
{
    PoolGuard pool_guard(prm.sdp.wholeSdp.empty()? NULL: "tmp-answer",
                         "Call::answer()");

    call_param param(prm.txOption, prm.opt, prm.reason,
                     pool_guard.get(), prm.sdp.wholeSdp);
    PJSUA2_CHECK_RAISE_ERROR2(param.sdp_status, "Call::answer()");
    
    const pjsua_call_id call_id = id;
    CallOwnerScope owner(call_id, this);
    if (param.sdp) {
        PJSUA2_CHECK_EXPR( pjsua_call_answer_with_sdp(call_id, param.sdp,
                                                      param.p_opt,
                                                      prm.statusCode,
                                                      param.p_reason,
                                                      param.p_msg_data) );
    } else {
        PJSUA2_CHECK_EXPR( pjsua_call_answer2(call_id, param.p_opt,
                                              prm.statusCode, param.p_reason,
                                              param.p_msg_data) );
    }
}

void Call::hangup(const CallOpParam &prm) PJSUA2_THROW(Error)
{
    call_param param(prm.txOption, prm.opt, prm.reason);
    
    const pjsua_call_id call_id = id;
    CallOwnerScope owner(call_id, this);
    PJSUA2_CHECK_EXPR( pjsua_call_hangup(call_id, prm.statusCode,
                                        param.p_reason, param.p_msg_data) );
}

void Call::sendAck(int cseq, const SdpSession &sdp)
                   PJSUA2_THROW(Error)
{
    pj_pool_t *tmp_pool = NULL;
    pjmedia_sdp_session *pj_sdp = NULL;
    pj_status_t status = PJ_SUCCESS;

    if (!sdp.wholeSdp.empty()) {
        tmp_pool = pjsua_pool_create("tmp-sendack", 2048, 512);
        if (!tmp_pool) {
            PJSUA2_RAISE_ERROR2(PJ_ENOMEM, "Call::sendAck()");
        }

        pj_str_t dup_pj_sdp;
        pj_str_t pj_sdp_str = {(char*)sdp.wholeSdp.c_str(),
                               (pj_ssize_t)sdp.wholeSdp.size()};

        pj_strdup(tmp_pool, &dup_pj_sdp, &pj_sdp_str);
        status = pjmedia_sdp_parse(tmp_pool, dup_pj_sdp.ptr,
                                   dup_pj_sdp.slen, &pj_sdp);
        if (status != PJ_SUCCESS) {
            pj_pool_release(tmp_pool);
            PJSUA2_RAISE_ERROR2(status, "Call::sendAck()");
        }
    }

    status = pjsua_call_send_ack(id, cseq, pj_sdp);

    if (tmp_pool) {
        pj_pool_release(tmp_pool);
    }

    PJSUA2_CHECK_RAISE_ERROR2(status, "Call::sendAck()");
}

void Call::setHold(const CallOpParam &prm) PJSUA2_THROW(Error)
{
    call_param param(prm.txOption, prm.opt, prm.reason);
    
    PJSUA2_CHECK_EXPR( pjsua_call_set_hold2(id, prm.options,
                                            param.p_msg_data) );
}

void Call::reinvite(const CallOpParam &prm) PJSUA2_THROW(Error)
{
    PoolGuard pool_guard(prm.sdp.wholeSdp.empty()? NULL: "tmp-reinvite",
                         "Call::reinvite()");

    call_param param(prm.txOption, prm.opt, prm.reason,
                     pool_guard.get(), prm.sdp.wholeSdp);
    pjsua_call_op_param op_param;
    PJSUA2_CHECK_RAISE_ERROR2(param.sdp_status, "Call::reinvite()");

    pjsua_call_op_param_default(&op_param);
    op_param.opt = param.p_opt;
    op_param.sdp = param.sdp;
    op_param.msg_data = param.p_msg_data;
    PJSUA2_CHECK_EXPR( pjsua_call_reinvite3(id, &op_param) );
}

void Call::update(const CallOpParam &prm) PJSUA2_THROW(Error)
{
    PoolGuard pool_guard(prm.sdp.wholeSdp.empty()? NULL: "tmp-update",
                         "Call::update()");

    call_param param(prm.txOption, prm.opt, prm.reason,
                     pool_guard.get(), prm.sdp.wholeSdp);
    pjsua_call_op_param op_param;
    PJSUA2_CHECK_RAISE_ERROR2(param.sdp_status, "Call::update()");

    pjsua_call_op_param_default(&op_param);
    op_param.opt = param.p_opt;
    op_param.sdp = param.sdp;
    op_param.msg_data = param.p_msg_data;
    PJSUA2_CHECK_EXPR( pjsua_call_update3(id, &op_param) );
}

void Call::xfer(const string &dest, const CallOpParam &prm)
                PJSUA2_THROW(Error)
{
    call_param param(prm.txOption);
    pj_str_t pj_dest = str2Pj(dest);
    
    PJSUA2_CHECK_EXPR( pjsua_call_xfer(id, &pj_dest, param.p_msg_data) );
}

void Call::xferReplaces(const Call& dest_call,
                  const CallOpParam &prm) PJSUA2_THROW(Error)
{
    call_param param(prm.txOption);
    
    PJSUA2_CHECK_EXPR(pjsua_call_xfer_replaces(id, dest_call.getId(),
                                               prm.options,
                                               param.p_msg_data) );
}

void Call::processRedirect(pjsip_redirect_op cmd) PJSUA2_THROW(Error)
{
    PJSUA2_CHECK_EXPR(pjsua_call_process_redirect(id, cmd));
}

void Call::dialDtmf(const string &digits) PJSUA2_THROW(Error)
{
    pj_str_t pj_digits = str2Pj(digits);
    
    PJSUA2_CHECK_EXPR(pjsua_call_dial_dtmf(id, &pj_digits));
}

void Call::sendDtmf(const CallSendDtmfParam &param) PJSUA2_THROW(Error)
{
    pjsua_call_send_dtmf_param pj_param = param.toPj();
    
    PJSUA2_CHECK_EXPR(pjsua_call_send_dtmf(id, &pj_param));
}

void Call::sendText(const CallSendTextParam &param) PJSUA2_THROW(Error)
{
    pjsua_call_send_text_param pj_param;

    pjsua_call_send_text_param_default(&pj_param);
    pj_param.med_idx = param.medIdx;
    pj_param.text = str2Pj(param.text);

    PJSUA2_CHECK_EXPR(pjsua_call_send_text(id, &pj_param));
}

void Call::sendInstantMessage(const SendInstantMessageParam& prm)
    PJSUA2_THROW(Error)
{
    pj_str_t mime_type = str2Pj(prm.contentType);
    pj_str_t content = str2Pj(prm.content);
    call_param param(prm.txOption);

    PJSUA2_CHECK_EXPR(pjsua_call_send_im(id, &mime_type, &content,
                                         param.p_msg_data, prm.userData) );
}

void Call::sendTypingIndication(const SendTypingIndicationParam &prm)
    PJSUA2_THROW(Error)
{
    call_param param(prm.txOption);
    
    PJSUA2_CHECK_EXPR(pjsua_call_send_typing_ind(id,
                                                 (prm.isTyping?
                                                  PJ_TRUE: PJ_FALSE),
                                                 param.p_msg_data) );
}

void Call::sendRequest(const CallSendRequestParam &prm) PJSUA2_THROW(Error)
{
    pj_str_t method = str2Pj(prm.method);
    call_param param(prm.txOption);
    
    PJSUA2_CHECK_EXPR(pjsua_call_send_request(id, &method,
                                              param.p_msg_data) );
}

string Call::dump(bool with_media, const string indent) PJSUA2_THROW(Error)
{
#if defined(PJMEDIA_HAS_RTCP_XR) && (PJMEDIA_HAS_RTCP_XR != 0)
    char buffer[1024 * 10];
#else
    char buffer[1024 * 3];
#endif

    PJSUA2_CHECK_EXPR(pjsua_call_dump(id, (with_media? PJ_TRUE: PJ_FALSE),
                                      buffer, sizeof(buffer),
                                      indent.c_str()));
    
    return buffer;
}

int Call::vidGetStreamIdx() const
{
#if PJSUA_HAS_VIDEO
    return pjsua_call_get_vid_stream_idx(id);
#else
    return PJSUA_INVALID_ID;
#endif
}

bool Call::vidStreamIsRunning(int med_idx, pjmedia_dir dir) const
{
#if PJSUA_HAS_VIDEO
    return (pjsua_call_vid_stream_is_running(id, med_idx, dir) == PJ_TRUE);
#else
    PJ_UNUSED_ARG(med_idx);
    PJ_UNUSED_ARG(dir);
    return false;
#endif
}

void Call::vidSetStream(pjsua_call_vid_strm_op op,
                        const CallVidSetStreamParam &param)
                        PJSUA2_THROW(Error)
{
#if PJSUA_HAS_VIDEO
    pjsua_call_vid_strm_op_param prm;
    
    prm.med_idx = param.medIdx;
    prm.dir = param.dir;
    prm.cap_dev = param.capDev;
    PJSUA2_CHECK_EXPR( pjsua_call_set_vid_strm(id, op, &prm) );
#else
    PJ_UNUSED_ARG(op);
    PJ_UNUSED_ARG(param);
    PJSUA2_RAISE_ERROR(PJ_EINVALIDOP);
#endif
}

void Call::vidStreamModifyCodecParam(int med_idx, const VidCodecParam &param)
                                     PJSUA2_THROW(Error)
{
#if PJSUA_HAS_VIDEO
    pjmedia_vid_codec_param prm = param.toPj();
    PJSUA2_CHECK_EXPR( pjsua_call_vid_stream_modify_codec_param(id, med_idx,
                                                                &prm) );
#else
    PJ_UNUSED_ARG(med_idx);
    PJ_UNUSED_ARG(param);
    PJSUA2_RAISE_ERROR(PJ_EINVALIDOP);
#endif
}

void Call::audStreamModifyCodecParam(int med_idx, const CodecParam &param)
                                     PJSUA2_THROW(Error)
{
    pjmedia_codec_param prm = param.toPj();
    PJSUA2_CHECK_EXPR( pjsua_call_aud_stream_modify_codec_param(id, med_idx,
                                                                &prm) );
}

StreamInfo Call::getStreamInfo(unsigned med_idx) const PJSUA2_THROW(Error)
{
    pjsua_stream_info pj_si;
    StreamInfo si;
    
    PJSUA2_CHECK_EXPR( pjsua_call_get_stream_info(id, med_idx, &pj_si) );
    si.fromPj(pj_si);
    return si;
}

StreamStat Call::getStreamStat(unsigned med_idx) const PJSUA2_THROW(Error)
{
    pjsua_stream_stat pj_ss;
    StreamStat ss;
    
    PJSUA2_CHECK_EXPR( pjsua_call_get_stream_stat(id, med_idx, &pj_ss) );
    ss.fromPj(pj_ss);
    return ss;
}

MediaTransportInfo Call::getMedTransportInfo(unsigned med_idx) const
    PJSUA2_THROW(Error)
{
    pjmedia_transport_info pj_mti;
    MediaTransportInfo mti;
    
    PJSUA2_CHECK_EXPR( pjsua_call_get_med_transport_info(id, med_idx,
                                                         &pj_mti) );
    mti.fromPj(pj_mti);
    return mti;
}

void Call::clearMedias()
{
    unsigned mi;

    for (mi = 0; mi < medias.size(); mi++) {
        if (medias[mi]) {
            Endpoint::instance().mediaRemove((AudioMedia &)*medias[mi]);
            delete medias[mi];
        }
    }
    medias.clear();
}

void Call::processMediaUpdate(OnCallMediaStateParam &prm)
{
    pjsua_call_info pj_ci;
    unsigned mi;
    
    if (pjsua_call_get_info(id, &pj_ci) == PJ_SUCCESS) {
        clearMedias();

        for (mi = 0; mi < pj_ci.media_cnt; mi++) {
            if (mi >= medias.size()) {
                if (pj_ci.media[mi].type == PJMEDIA_TYPE_AUDIO) {
                    medias.push_back(new AudioMediaHelper);
                } else {
                    medias.push_back(NULL);
                }
            }
            
            if (pj_ci.media[mi].type == PJMEDIA_TYPE_AUDIO) {
                AudioMediaHelper *aud_med = (AudioMediaHelper*)medias[mi];
                aud_med->setPortId(pj_ci.media[mi].stream.aud.conf_slot);

                /* Add media if the conference slot ID is valid. */
                if (pj_ci.media[mi].stream.aud.conf_slot != PJSUA_INVALID_ID)
                {
                    Endpoint::instance().mediaAdd((AudioMedia &)*aud_med);
                } else {
                    Endpoint::instance().mediaRemove((AudioMedia &)*aud_med);
                }
            }
        }
    }
    
    /* Call media state callback. */
    onCallMediaState(prm);
}

void Call::processStateChange(OnCallStateParam &prm)
{
    const pjsua_call_id call_id = id;
    pjsua_call_info pj_ci;
    bool detached = false;
    unsigned mi;
    
    if (pjsua_call_get_info(call_id, &pj_ci) == PJ_SUCCESS &&
        pj_ci.state == PJSIP_INV_STATE_DISCONNECTED)
    {
        pjsua_call *call = &pjsua_var.calls[call_id];

        /* We are going to remove the Call object association below,
         * so we need to call onStreamDestroyed() callback here.
         */
        for (mi = 0; mi < call->med_cnt && !detached; ++mi) {
            pjsua_call_media *call_med = &call->media[mi];
            if (call_med->type == PJMEDIA_TYPE_AUDIO &&
                call_med->strm.a.stream)
            {
                OnStreamDestroyedParam strm_prm;
                strm_prm.stream = call_med->strm.a.stream;
                strm_prm.streamIdx = mi;
    
                onStreamDestroyed(strm_prm);
                /* The application may have deleted this object */
                if (is_owner_gone(call_id, this))
                    return;
                detached = is_detached(call_id, this);
            }
        }

        clearMedias();

        pjsua_call_detach_disconnected_owner(call_id, this);

        if (detached)
            return;
    }
    
    onCallState(prm);
    /* If the state is DISCONNECTED, this call may have already been deleted
     * by the application in the callback, so do not access it anymore here.
     */
}
