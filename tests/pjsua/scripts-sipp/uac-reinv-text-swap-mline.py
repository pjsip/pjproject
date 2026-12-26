#
import inc_const as const

# The re-INVITE turns media slot 0 from audio into text and moves the audio
# to slot 1. The audio stream that was on slot 0 and the text stream that
# was on slot 1 must be destroyed during that update, before the media state
# is reported. Otherwise they are only destroyed at hangup, if at all, after
# the slot 1 report.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp --text"]

AUD_STRM_DESTROYING = r"\sstrm[0-9a-fx]+\s+.*Stream destroying"
TXT_STRM_DESTROYING = r"\ststrm[0-9a-fx]+\s+.*Stream destroying"
MED1_AUDIO          = r"Call [0-9]+ media 1 \[type=audio\], status is Active"

PJSUA_EXPECTS = [[0, const.MEDIA_ACTIVE, ""],
                 [0, AUD_STRM_DESTROYING, ""],
                 [0, TXT_STRM_DESTROYING, ""],
                 [0, MED1_AUDIO, ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]
