#
import inc_const as const

# Trickle ICE: sending another 18x while the previous one is being
# retransmitted must not start the retransmission twice.

PJSUA = ["--null-audio --max-calls=1 --no-tcp --use-ice --ice-trickle=2"]

RETRANS_2 = r"ICE trickle retransmitting 18x \(retrans #2\)"

PJSUA_EXPECTS = [[0, const.EVENT_INCOMING_CALL, "a"],
                 [0, "Answer with code", "180"],
                 [0, "ICE trickle start retransmitting 18x", "a"],
                 [0, "Answer with code", "183"],
                 [0, "SIP/2.0 183", ""],
                 [0, RETRANS_2, "h"],
                 [0, const.STATE_DISCONNECTED, ""]
                ]

PJSUA_CLI_EXPECTS = [[0, const.EVENT_INCOMING_CALL, "call answer 180"],
                     [0, "ICE trickle start retransmitting 18x",
                      "call answer 183"],
                     [0, "SIP/2.0 183", ""],
                     [0, RETRANS_2, "call hangup"],
                     [0, const.STATE_DISCONNECTED, ""]
                    ]
