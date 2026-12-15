import inc_sip as sip
import inc_sdp as sdp

# Session timers retry after 422 with a large Min-SE, which must be kept


pjsua = "--null-audio sip:127.0.0.1:$PORT --timer-min-se 100 --timer-se 1000 --no-tcp"

# First INVITE with timer rejected with 422
req1 = sip.RecvfromTransaction("INVITE with SE too small", 422,
                               include=[r"Session-Expires:\s*1000"],
                               exclude=[],
                               resp_hdr=["Min-SE: 2147483647"]
                               )

# Wait for ACK
req2 = sip.RecvfromTransaction("Wait ACK", 0, include=["ACK sip"])

# New INVITE with SE and Min-SE equal to the Min-SE in the 422
req3 = sip.RecvfromTransaction("Retrying with large SE", 200,
                               include=[r"Session-Expires:\s*2147483647",
                                        r"Min-SE:\s*2147483647"],
                               exclude=[],
                               resp_hdr=["Session-Expires: 2147483647;refresher=uac"]
                               )


recvfrom_cfg = sip.RecvfromCfg("Session timers retry after 422 with large Min-SE",
                               pjsua, [req1, req2, req3])
