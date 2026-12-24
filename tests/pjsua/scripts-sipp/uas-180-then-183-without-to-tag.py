#
# A 183 without To tag after a 180 with To tag must not change the early
# dialog, see the SIPp scenario.
#
import inc_const as const

PJSUA = ["--null-audio --max-calls=1 --no-tcp $SIPP_URI"]

PJSUA_EXPECTS = [[0, "status is Active", "U"],
                 [0, const.STATE_CONFIRMED, "h"],
                 [0, const.STATE_DISCONNECTED, ""]]
