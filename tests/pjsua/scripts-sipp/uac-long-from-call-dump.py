#
import inc_const as const

# A From header whose copy in the callee's dialog prints to exactly
# PJSIP_MAX_URL_SIZE bytes, see the SIPp scenario. The call dump at the end
# of the call prints it.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp"]

PJSUA_EXPECTS = [[0, const.STATE_CONFIRMED, ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]
