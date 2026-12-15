#
import inc_const as const

# As uac-reinv-text-swap-mline, but both lines are made inactive first and
# stay inactive in the swap, so there is no stream of the new type and the
# direction is unchanged. The audio and text streams that were on the slots
# must still be destroyed during the swap, before the media state is
# reported. A stream left on a slot of another type also trips an assertion
# in the call dump at hangup.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp --text"]

MED0_AUDIO_HOLD     = r"Call [0-9]+ media 0 \[type=audio\], status is Remote hold"
AUD_STRM_DESTROYING = r"\sstrm[0-9a-fx]+\s+.*Stream destroying"
TXT_STRM_DESTROYING = r"\ststrm[0-9a-fx]+\s+.*Stream destroying"
MED1_AUDIO_HOLD     = r"Call [0-9]+ media 1 \[type=audio\], status is Remote hold"

PJSUA_EXPECTS = [[0, const.MEDIA_ACTIVE, ""],
                 [0, MED0_AUDIO_HOLD, ""],
                 [0, AUD_STRM_DESTROYING, ""],
                 [0, TXT_STRM_DESTROYING, ""],
                 [0, MED1_AUDIO_HOLD, ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]
