#
import inc_const as const

# Re-offers whose connection address the media transport cannot use must be
# answered with those lines declined (SIPp asserts the answers), and the
# declined lines must end with no media, not in error. DTMF must be
# sendable on the first line when it is active again, and when it is kept
# while the second one is declined.

PJSUA = ["--null-audio --max-calls=1 --auto-answer=200 --no-tcp "
         "--extra-audio"]

DECLINED_0 = "declining unusable media 0"
DECLINED_1 = "declining unusable media 1"
MEDIA_0_NONE = r"Call [0-9]+ media 0 \[type=audio\], status is None"
MEDIA_1_NONE = r"Call [0-9]+ media 1 \[type=audio\], status is None"
DTMF_SENT = "DTMF digits enqueued"

PJSUA_EXPECTS = [[0, const.MEDIA_ACTIVE, ""],
                 [0, DECLINED_0, ""], [0, DECLINED_1, ""],
                 [0, MEDIA_0_NONE, ""], [0, MEDIA_1_NONE, ""],
                 [0, const.AUD_MEDIA_ACTIVE, "#"],
                 [0, "DTMF strings to send", "1"],
                 [0, DTMF_SENT, ""],
                 [0, DECLINED_1, ""], [0, const.AUD_MEDIA_ACTIVE, ""],
                 [0, MEDIA_1_NONE, "#"],
                 [0, "DTMF strings to send", "1"],
                 [0, DTMF_SENT, ""],
                 [0, const.STATE_DISCONNECTED, ""]
                ]

PJSUA_CLI_EXPECTS = [[0, const.MEDIA_ACTIVE, ""],
                     [0, DECLINED_0, ""], [0, DECLINED_1, ""],
                     [0, MEDIA_0_NONE, ""], [0, MEDIA_1_NONE, ""],
                     [0, const.AUD_MEDIA_ACTIVE, "call d_2833 1"],
                     [0, DTMF_SENT, ""],
                     [0, DECLINED_1, ""], [0, const.AUD_MEDIA_ACTIVE, ""],
                     [0, MEDIA_1_NONE, "call d_2833 1"],
                     [0, DTMF_SENT, ""],
                     [0, const.STATE_DISCONNECTED, ""]
                    ]
