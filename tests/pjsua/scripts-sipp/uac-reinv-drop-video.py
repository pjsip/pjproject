#
import inc_const as const
import inc_util as util
from inc_cfg import *

# After a re-INVITE without the video line, enabling that line and adding a
# new one must work, see the SIPp scenario for the checks of the re-offers.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp --video"]

SKIP = not util.has_video(G_EXE)

MEDIA_REMOVED = "Call [0-9]+ media 1 .*, status is None"

PJSUA_EXPECTS = [[0, const.STATE_CONFIRMED, ""],
                 [0, MEDIA_REMOVED, "vid call enable 1"],
                 [0, MEDIA_REMOVED, ""],
                 [0, MEDIA_REMOVED, "vid call add"],
                 [0, const.STATE_DISCONNECTED, ""]
                ]

PJSUA_CLI_EXPECTS = [[0, const.STATE_CONFIRMED, ""],
                     [0, MEDIA_REMOVED, "video call enable 1"],
                     [0, MEDIA_REMOVED, ""],
                     [0, MEDIA_REMOVED, "video call add"],
                     [0, const.STATE_DISCONNECTED, ""]
                    ]
