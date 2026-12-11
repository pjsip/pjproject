#
import inc_const as const

# Trickle ICE: the candidates in the caller's INFO must be matched with the
# media line by the a=mid of the INVITE's SDP, see the SIPp scenario. The
# INVITE must arrive over UDP.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp "
         "--use-ice --ice-trickle=2"]

PJSUA_EXPECTS = [[0, const.STATE_CONFIRMED, ""],
                 [0, "Remote signalled end-of-candidates", ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]
