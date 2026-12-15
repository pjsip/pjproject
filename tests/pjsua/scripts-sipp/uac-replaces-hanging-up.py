#
import inc_const as const

# An INVITE with Replaces for a call that is being hung up must be
# declined with 603, see the SIPp scenario.

PJSUA = ["--null-audio --max-calls=2 --auto-answer=200 --no-tcp"]

PJSUA_EXPECTS = [[0, const.STATE_CONFIRMED, "h"],
                 [0, const.STATE_DISCONNECTED, ""]
                ]

PJSUA_CLI_EXPECTS = [[0, const.STATE_CONFIRMED, "call hangup"],
                     [0, const.STATE_DISCONNECTED, ""]
                    ]
