#
import inc_const as const

# Re-offers pjsua cannot use (a connection address the media cannot use, or
# only a stream pjsua does not enable) must be rejected with 488 (SIPp
# asserts it), keeping the audio stream: DTMF must still be sendable on it
# after each rejection, which needs the stream and the call's audio index.
# A re-offer moving the second audio line to an address its transport cannot
# use must be answered with that line declined (SIPp asserts it), keeping the
# first.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp "
         "--extra-audio"]

REJECTED = "rejecting offer, no usable media"
DTMF_SENT = "DTMF digits enqueued"

PJSUA_EXPECTS = [[0, const.MEDIA_ACTIVE, ""],
                 [0, REJECTED, "#"], [0, "DTMF strings to send", "1"],
                 [0, DTMF_SENT, ""],
                 [0, REJECTED, "#"], [0, "DTMF strings to send", "1"],
                 [0, DTMF_SENT, ""],
                 [0, REJECTED, "#"], [0, "DTMF strings to send", "1"],
                 [0, DTMF_SENT, ""],
                 [0, "declining unusable media 1", ""],
                 [0, const.AUD_MEDIA_ACTIVE, "#"],
                 [0, "DTMF strings to send", "1"],
                 [0, DTMF_SENT, ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]

PJSUA_CLI_EXPECTS = [[0, const.MEDIA_ACTIVE, ""],
                     [0, REJECTED, "call d_2833 1"], [0, DTMF_SENT, ""],
                     [0, REJECTED, "call d_2833 1"], [0, DTMF_SENT, ""],
                     [0, REJECTED, "call d_2833 1"], [0, DTMF_SENT, ""],
                     [0, "declining unusable media 1", ""],
                     [0, const.AUD_MEDIA_ACTIVE, "call d_2833 1"],
                     [0, DTMF_SENT, ""],
                     [0, const.STATE_DISCONNECTED, ""]
                    ]
