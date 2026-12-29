# Options in a config file, in lines around and above 200 characters
import atexit
import os
import tempfile

from inc_cfg import *

def id_option(length):
    prefix = "--id sip:"
    suffix = "@127.0.0.1"
    return prefix + "a" * (length - len(prefix) - len(suffix)) + suffix

fd, cfg_path = tempfile.mkstemp(suffix=".cfg", text=True)
with os.fdopen(fd, "w") as f:
    f.write("--null-audio\n--rtp-port 0\n")
    for length in (198, 199, 200, 230):
        f.write(id_option(length) + "\n")
atexit.register(os.remove, cfg_path)

test_param = TestParam(
                "Config file with long lines",
                [
                        InstanceParam("pjsua", "--config-file \"" + cfg_path + "\"")
                ]
                )
