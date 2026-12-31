#
import inc_const as const
import inc_util as util
from inc_cfg import *

# A rejected removal of the video must not change the video count setting of
# the call, see the SIPp scenario for the check.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp --video"]

SKIP = not util.has_video(G_EXE)

PJSUA_EXPECTS = [[0, const.STATE_CONFIRMED, "vid call disable 1"],
                 [0, const.STATE_DISCONNECTED, ""]
                ]

PJSUA_CLI_EXPECTS = [[0, const.STATE_CONFIRMED, "video call disable 1"],
                     [0, const.STATE_DISCONNECTED, ""]
                    ]
