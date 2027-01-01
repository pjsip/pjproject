#
import inc_const as const

# Trickle ICE: the SUT stops ICE on the ICE mismatch in the caller's offer,
# then receives a trickle ICE INFO for that media line, see the SIPp scenario.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp "
         "--use-ice --ice-trickle=1"]

PJSUA_EXPECTS = [[0, "Stopping ICE, reason=ICE ice_mismatch", ""],
                 [0, const.STATE_CONFIRMED, ""],
                 [0, "Failed to update ICE checklist from incoming INFO", ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]
