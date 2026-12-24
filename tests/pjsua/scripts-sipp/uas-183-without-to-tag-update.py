#
# pjsua must refuse to send UPDATE after a 183 without To tag, see the
# SIPp scenario.
#
import inc_const as const

PJSUA = ["--null-audio --max-calls=1 --no-tcp $SIPP_URI"]

PJSUA_EXPECTS = [[0, "status is Active", "U"],
                 [0, "before the dialog is established", "h"],
                 [0, const.STATE_DISCONNECTED, ""]]
