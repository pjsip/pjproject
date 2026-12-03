#
import inc_const as const

# A REFER with an empty Refer-To header must be rejected with 400, see the
# SIPp scenario.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp"]

PJSUA_EXPECTS = [[0, const.STATE_CONFIRMED, ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]
