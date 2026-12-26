#
import inc_const as const

PJSUA = ["--null-audio --max-calls=1 --id sip:pjsua@localhost --username=pjsua --password=pjsua --realm=* --add-buddy $SIPP_URI"]

PJSUA_EXPECTS = [[0, "", "s"],
		 [0, "Subscribe presence of:", "1"],
		 [0, "status is Online", ""]
		 ]

PJSUA_CLI_EXPECTS = [[0, "", "im sub_pre 1"],
		 [0, "status is Online", ""]
		 ]
