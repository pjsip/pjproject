#
# The codec must still be locked after a 183 without To tag, see the SIPp
# scenario.
#
import inc_const as const

PJSUA = ["--null-audio --max-calls=1 --no-tcp $SIPP_URI"]

PJSUA_EXPECTS = [[0, const.STATE_CONFIRMED, ""],
                 [0, "Response msg 200/UPDATE", "h"],
                 [0, const.STATE_DISCONNECTED, ""]]
