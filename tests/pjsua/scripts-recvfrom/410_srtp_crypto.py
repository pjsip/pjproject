import inc_sip as sip

# --srtp-crypto limits the crypto suites in the offer and sets their order

pjsua = "--null-audio sip:127.0.0.1:$PORT --id=sip:1000@localhost " \
        "--use-srtp=2 --srtp-secure=0 " \
        "--srtp-crypto=AES_CM_128_HMAC_SHA1_32,AES_CM_128_HMAC_SHA1_80"

req = sip.RecvfromTransaction("Receiving offer with the two chosen suites", 603,
                              include=[r"a=crypto:1 AES_CM_128_HMAC_SHA1_32",
                                       r"a=crypto:2 AES_CM_128_HMAC_SHA1_80"],
                              exclude=[r"a=crypto:3"],
                              expect="DISCONNECTED")

recvfrom_cfg = sip.RecvfromCfg("SRTP crypto suites from --srtp-crypto",
                               pjsua, [req])
