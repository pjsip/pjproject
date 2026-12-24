#
# An empty Service-Route header in a 200 response to REGISTER must not
# disrupt the registration, see the SIPp scenario.
#
PJSUA = ['--null-audio --no-tcp --id=sip:pjsua@127.0.0.1 '
         '--registrar=$SIPP_URI --realm=* --username=pjsua --password=pjsua']

PJSUA_EXPECTS = [[0, "registration success", ""]]
