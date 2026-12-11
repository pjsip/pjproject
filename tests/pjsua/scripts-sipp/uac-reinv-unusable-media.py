#
import inc_const as const

# Re-offers pjsua cannot use (a connection address the media cannot use, or
# only a stream pjsua does not enable) must be rejected with 488 (SIPp
# asserts it), keeping the audio session.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp"]

PJSUA_EXPECTS = [[0, const.MEDIA_ACTIVE, ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]
