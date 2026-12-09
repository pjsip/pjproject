#!/usr/bin/env python3
"""Scenario tests for pcaputil gap/reorder/jitter handling.

Generates synthetic PCMA streams whose every frame encodes its own index,
runs pcaputil on each, and decodes the WAV back into the sequence of frame
indexes.

Usage: tests/pcaputil/pcaputil_test.py [PCAPUTIL] [scenario...]

PCAPUTIL defaults to the newest pjsip-apps/bin/samples/<target>/pcaputil
(autoconf) or <build>/pjsip-apps/bin/samples/pcaputil (CMake).
"""
import ctypes, ctypes.util, glob, io, math, os, random, struct, \
    subprocess, sys, tempfile, wave

PTIME = 0.02
N = 1000


def alaw2lin(a):
    a ^= 0x55
    t = (a & 0x0f) << 4
    seg = (a & 0x70) >> 4
    t = t + 8 if seg == 0 else (t + 0x108) << max(seg - 1, 0)
    return t if a & 0x80 else -t


LIN2A = {alaw2lin(a): a for a in range(256)}


def payload(fid):
    return bytes([0x80 | (fid >> 7), fid & 0x7f]) * 80


def frame_id(samples):
    codes = [LIN2A.get(s) for s in samples]
    if None in codes or len(set(codes[0::2])) != 1 or \
       len(set(codes[1::2])) != 1 or not codes[0] & 0x80 or codes[1] & 0x80:
        return None
    return ((codes[0] & 0x7f) << 7) | codes[1]


def write_pcap(path, pkts, pt=8, payload_of=None):
    """pkts: list of (arrival_sec, ssrc, seq, ts, marker, fid[, nfid]).
    A packet carries nfid (default 1) consecutive 20 ms frames, or
    payload_of(fid) if given. fid None makes a non-UDP packet."""
    with open(path, 'wb') as f:
        f.write(struct.pack('<IHHiIII', 0xa1b2c3d4, 2, 4, 0, 0, 65535, 1))
        for t, ssrc, seq, ts, m, fid, *n in sorted(pkts, key=lambda p: p[0]):
            if fid is None:
                proto, udp = 1, b'\0' * 1500
            else:
                rtp = struct.pack('>BBHII', 0x80, (m << 7) | pt,
                                  seq & 0xffff, ts & 0xffffffff, ssrc) + \
                      (payload_of(fid) if payload_of else
                       b''.join(payload(fid + k)
                                for k in range(n[0] if n else 1)))
                proto, udp = 17, struct.pack('>HHHH', 4000, 4002,
                                             8 + len(rtp), 0) + rtp
            ip = struct.pack('>BBHHHBBH4s4s', 0x45, 0, 20 + len(udp), 0, 0,
                             64, proto, 0, b'\x0a\0\0\x01', b'\x0a\0\0\x02')
            pkt = b'\0' * 12 + b'\x08\x00' + ip + udp
            us = int(round(t * 1e6)) + 1700000000 * 1000000
            f.write(struct.pack('<IIII', us // 1000000, us % 1000000,
                                len(pkt), len(pkt)) + pkt)


def stream(n=N, seq0=1000, ts0=5000, ssrc=0x1234, fid0=0, t0=1.0):
    return [[t0 + i * PTIME, ssrc, seq0 + i, ts0 + i * 160, 0, fid0 + i]
            for i in range(n)]


def run(tool, pkts, tmp, name):
    """Returns (ids in output order, silent/concealed frames between them,
    {id: output time})."""
    pcap, wav = os.path.join(tmp, name + '.pcap'), \
                os.path.join(tmp, name + '.wav')
    write_pcap(pcap, pkts)
    subprocess.run([tool, pcap, wav], check=True, capture_output=True)
    w = wave.open(wav)
    data = w.readframes(w.getnframes())
    s = struct.unpack('<%dh' % (len(data) // 2), data)
    # Scan at sample granularity: PLC may shift the output alignment
    found, i = [], 0
    while i + 160 <= len(s):
        fid = frame_id(s[i:i + 160])
        if fid is None:
            i += 1
        else:
            found.append((i, fid))
            i += 160
    if not found:
        return [], 0, {}
    span = round((found[-1][0] - found[0][0]) / 160) + 1
    return [f for _, f in found], span - len(found), \
           {f: i / 8000 for i, f in found}


def in_order(got):
    return all(a < b for a, b in zip(got, got[1:]))


def check(got, holes, ids, exp_holes, tol):
    """The decoder's PLC alters the frames around each concealment, and the
    last frame is cut by its delay, hence tol."""
    missing = set(ids) - set(got)
    if not in_order(got):
        return 'out of order'
    if set(got) - set(ids):
        return 'unexpected frames %s' % sorted(set(got) - set(ids))[:5]
    if len(missing) > tol:
        return '%d frames missing %s' % (len(missing), sorted(missing)[:8])
    if abs(holes - exp_holes) > tol + len(missing):
        return 'expected %d silent frames, got %d' % (exp_holes, holes)
    return None


ALL = range(N)


# Each scenario returns (packets, expected ids, expected silent frames, tol)
def sc_baseline():
    return stream(), ALL, 0, 1


def sc_reorder():
    p = stream()
    for i in range(10, N - 1, 7):           # swap arrival of pairs
        p[i][0], p[i + 1][0] = p[i + 1][0], p[i][0]
    return p, ALL, 0, 1


def sc_duplicate():
    p = stream()
    p += [[t + 0.005] + r for t, *r in p[::3]]
    return p, ALL, 0, 1


def sc_loss():
    lost = {100, 101, 102, 103, 104, 500}
    p = [x for x in stream() if x[5] not in lost]
    return p, [i for i in ALL if i not in lost], len(lost), 5


def sc_jitter():
    rnd = random.Random(1)
    p = stream()
    # Not the first packets: the jitter buffer rejects frames older than
    # the first one it got.
    for x in p[10:]:
        x[0] += rnd.uniform(0, 0.08)
    return p, ALL, 0, 1


def sc_burst():
    p = stream()
    for i, x in enumerate(p):              # 10 packets delivered at once
        x[0] = 1.0 + (i // 10 + 1) * 10 * PTIME
    return p, ALL, 0, 1


def sc_drift_slow():
    p = stream()
    for i, x in enumerate(p):              # sender clock 0.5% slow
        x[0] = 1.0 + i * PTIME * 1.005
    return p, ALL, 0, 1                    # 100 ms drift stays in the buffer


def sc_drift_fast():
    p = stream()
    for i, x in enumerate(p):              # sender clock 0.5% fast
        x[0] = 1.0 + i * PTIME * 0.995
    return p, ALL, 0, 6


def sc_seq_wrap():
    return stream(seq0=65000), ALL, 0, 1


def sc_ts_wrap():
    return stream(ts0=0xffffffff - 160 * 300), ALL, 0, 1


def pause(secs, ts_follows, restart=False, seq_jump=30000):
    p = stream()
    for x in p[N // 2:]:
        x[0] += secs
        if ts_follows:
            x[3] += int(secs * 8000)
        if restart:
            x[1] = 0x5678
            x[2] += seq_jump
            x[3] += 123456789
    return p


def sc_pause_3s():
    """Pause where RTP ts follows wall clock (DTX/VAD)."""
    return pause(3, True), ALL, 150, 3


def sc_pause_3s_ts_frozen():
    """Pause where RTP ts does not advance (hold/marker case)."""
    p = pause(3, False)
    p[N // 2][4] = 1
    return p, ALL, 150, 3


def sc_pause_40s():
    """Long pause, same stream (dr-30.5-gap case): must be filled."""
    return pause(40, True), ALL, 2000, 3


def sc_capture_step_1h():
    """Capture clock steps 1 h forward while RTP runs on (NTP, mergecap):
    the gap is skipped."""
    return pause(3600, False), ALL, 0, 3


def ts_jump(samples):
    p = stream()
    for x in p[N // 2:]:
        x[3] += samples
    return p, ALL, 0, 1


def sc_ts_jump():
    """RTP ts jumps forward without a real pause: no silence."""
    return ts_jump(1000000000)


def sc_ts_jump_900ms():
    """Same, by a bit less than the jitter buffer size."""
    return ts_jump(7200)


def sc_capture_time_frozen():
    """All packets have the same capture time (synthetic pcap): play them
    all, by RTP timestamp."""
    p = stream()
    for x in p:
        x[0] = 1.0
    return p, ALL, 0, 1


def sc_half_rate_clock():
    """RTP clock runs at half rate (ts +80 per 20 ms packet): frames are
    appended, not overlapped."""
    p = stream()
    for i, x in enumerate(p):
        x[3] = p[0][3] + i * 80
    return p, ALL, 0, 1


def sc_restart():
    """SSRC/seq/ts restart mid-stream, no pause. The first packet of the
    new stream is dropped as bad by the RTP session."""
    return pause(0, False, True), [i for i in ALL if i != N // 2], 0, 1


def talkspurts(*lens, pause_s=2):
    """Talkspurts of the given packet counts, separated by pauses."""
    p, n = [], 0
    for k, cnt in enumerate(lens):
        for x in stream(n=cnt, fid0=n, seq0=1000 + n, ts0=5000 + n * 160,
                        t0=1.0 + n * PTIME + k * pause_s):
            x[3] += k * pause_s * 8000
            p.append(x)
        n += cnt
    return p, n


def sc_short_last_talkspurt():
    """A final talkspurt shorter than the jitter buffer delay."""
    p, n = talkspurts(200, 5)
    return p, range(n), 100, 3, (202,)


def sc_short_mid_talkspurt():
    """A short talkspurt between pauses is played on time, not held
    until the next talkspurt."""
    p, n = talkspurts(200, 5, 200)
    return p, range(n), 200, 5, (202, 206)


def sc_ptime_change():
    """ptime moves from 20 to 40 ms mid-call (re-INVITE), so packets go
    from 2 to 4 G.711 frames."""
    p = stream(N // 2)
    t, seq, ts = p[-1][0], p[-1][2], p[-1][3]
    for i in range(N // 4):
        p.append([t + (i + 1) * 2 * PTIME, 0x1234, seq + 1 + i,
                  ts + 160 + i * 320, 0, N // 2 + 2 * i, 2])
    return p, ALL, 0, 1


def sc_stale_after_pause():
    """Stale packets arriving right after a pause must not be played
    again. Several and paced, as PLC alters the first frame after silence
    and the jitter buffer discards bursts."""
    p = pause(3, True)
    t = p[N // 2][0] - 4 * PTIME
    p += [[t + k * PTIME] + p[N // 2 - 4 + k][1:] for k in range(4)]
    return p, ALL, 150, 3


def sc_restart_40s():
    """Stream restart after >30s: the gap is skipped."""
    return pause(40, False, True), [i for i in ALL if i != N // 2], 0, 3


def sc_new_ssrc_40s():
    """New SSRC after >30s, seq close ahead: the gap is skipped."""
    return pause(40, False, True, 100), ALL, 0, 3


def sc_new_ssrc_from_0_40s():
    """Same, switching away from SSRC 0."""
    p = pause(40, False, True, 100)
    for x in p[:N // 2]:
        x[1] = 0
    return p, ALL, 0, 3


def sc_new_ssrc_late_old():
    """The last packets of the old SSRC arrive just after the first of the
    new one: drop them rather than play them after it."""
    p = pause(0, False, True, 3)
    for k in (1, 2):
        p[N // 2 - k][0] = p[N // 2][0] + 0.001 * k
    return p, [i for i in ALL if i not in (N // 2 - 2, N // 2 - 1)], 0, 3


SCENARIOS = {k[3:]: v for k, v in globals().items() if k.startswith('sc_')}

# Codec scenarios, 10 s each: only the output length and how much of it
# has the source sound are checked. Opus encodes a 440 Hz tone through
# libopus; G.722 uses random payloads, which decode to noise.
# name: (pt, --codec, [(secs, ptime, RTP ts step)])
OPUS = (111, 'opus/48000/2')
CODECS = {
    'g722':           (9, None, [(10, 0.02, 160)]),
    'g722_16k_clock': (9, None, [(10, 0.02, 320)]),
    'opus_20ms':      OPUS + ([(10, 0.02, 960)],),
    'opus_10ms':      OPUS + ([(10, 0.01, 480)],),
    'opus_20_to_10ms': OPUS + ([(5, 0.02, 960), (5, 0.01, 480)],),
    'opus_10_to_20ms': OPUS + ([(5, 0.01, 480), (5, 0.02, 960)],),
    # SILK has single frames up to 60 ms
    'opus_silk_40ms':  OPUS + ([(10, 0.04, 1920)], 'silk'),
    'opus_silk_20_to_60ms': OPUS + ([(5, 0.02, 960), (5, 0.06, 2880)],
                                    'silk'),
}
TONE_HZ = 440


def opus_encoder(silk):
    """Returns encode(n_samples) -> packet of the next n tone samples at
    48 kHz, or None without libopus."""
    path = ctypes.util.find_library('opus')
    if not path:
        return None
    lib = ctypes.CDLL(path)
    lib.opus_encoder_create.restype = ctypes.c_void_p
    lib.opus_encode.argtypes = [ctypes.c_void_p,
                                ctypes.POINTER(ctypes.c_int16), ctypes.c_int,
                                ctypes.c_char_p, ctypes.c_int32]
    err = ctypes.c_int()
    enc = lib.opus_encoder_create(48000, 1, 2049, ctypes.byref(err))
    if silk:   # force SILK (private request) up to wideband
        lib.opus_encoder_ctl(ctypes.c_void_p(enc), 11002, 1000)
        lib.opus_encoder_ctl(ctypes.c_void_p(enc), 4004, 1103)
    pos, out = [0], ctypes.create_string_buffer(1500)

    def encode(n):
        pcm = (ctypes.c_int16 * n)(*[
            int(8000 * math.sin(2 * math.pi * TONE_HZ * (pos[0] + i) / 48000))
            for i in range(n)])
        pos[0] += n
        size = lib.opus_encode(enc, pcm, n, out, len(out))
        assert size > 0, size
        return out.raw[:size]
    return encode


def ck_fifo(tool, tmp):
    """A WAV on a pipe has unknown lengths, a file the real ones."""
    if not hasattr(os, 'mkfifo'):
        return 'skipped (no FIFO)'
    pcap, wav, fifo = [os.path.join(tmp, 'fifo' + e)
                       for e in ('.pcap', '.wav', '_out.wav')]
    write_pcap(pcap, stream(100))
    subprocess.run([tool, pcap, wav], check=True, capture_output=True)
    os.mkfifo(fifo)
    # Non-blocking, so that a pcaputil that never opens the FIFO fails
    # the check instead of hanging it
    pipe = b''
    with os.fdopen(os.open(fifo, os.O_RDONLY | os.O_NONBLOCK), 'rb') as f:
        p = subprocess.Popen([tool, pcap, fifo], stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        while True:
            done = p.poll() is not None
            pipe += f.read() or b''
            if done:
                break
            try:
                p.wait(0.01)
            except subprocess.TimeoutExpired:
                pass
    if p.returncode:
        return 'FAIL: exit %d' % p.returncode
    with open(wav, 'rb') as f:
        data = f.read()
    lens = lambda w: struct.unpack('<II', w[4:8] + w[40:44])
    if lens(data) != (len(data) - 8, len(data) - 44):
        return 'FAIL: file lengths %r' % (lens(data),)
    if lens(pipe) != (0xffffffff, 0xffffffff):
        return 'FAIL: pipe lengths %r' % (lens(pipe),)
    return 'ok' if pipe[44:] == data[44:] else 'FAIL: pipe data differs'


def run_codec(tool, tmp, name):
    pt, codec, segments, *silk = CODECS[name]
    if codec:
        encode = opus_encoder(bool(silk))
        if not encode:
            return 'skipped (no libopus)'
    else:
        rnd = random.Random(1)
        encode = lambda n: bytes(rnd.getrandbits(8) for _ in range(n))
    pkts, data, t, ts = [], [], 1.0, 5000
    for secs, ptime, step in segments:
        for _ in range(int(round(secs / ptime))):
            pkts.append([t, 0x1234, 1000 + len(pkts), ts, 0, len(pkts)])
            # 48 kHz Opus samples, or G.722 bytes at 64 kbit/s
            data.append(encode(int(ptime * (48000 if codec else 8000))))
            t, ts = t + ptime, ts + step
    pcap, wav = os.path.join(tmp, name + '.pcap'), \
                os.path.join(tmp, name + '.wav')
    write_pcap(pcap, pkts, pt, data.__getitem__)
    r = subprocess.run([tool] + (['--codec=' + codec] if codec else []) +
                       [pcap, wav], capture_output=True, text=True)
    if r.returncode:
        return 'skipped (no codec)' if 'Codec ID must be' in r.stderr \
            else 'FAIL: exit %d' % r.returncode
    w = wave.open(wav)
    rate, data = w.getframerate(), w.readframes(w.getnframes())
    s = struct.unpack('<%dh' % (len(data) // 2), data)
    blk = rate // 100

    def heard(b):
        """Noise is any sound, a tone must cross zero at its rate."""
        if not codec:
            return any(b)
        cross = sum((x < 0) != (y < 0) for x, y in zip(b, b[1:]))
        return max(map(abs, b)) > 1000 and \
            abs(cross - 2 * TONE_HZ / 100) <= 2
    blocks = [heard(s[i:i + blk]) for i in range(0, len(s) - blk + 1, blk)]
    secs, ok = len(s) / rate, sum(blocks) / max(len(blocks), 1)
    gap, run = 0, None                    # longest gap after the start
    for b in blocks:
        run = None if run is None and not b else 0 if b else run + 1
        gap = max(gap, run or 0)
    what = 'tone' if codec else 'audible'
    err = None
    if abs(secs - 10.2) > 0.3:
        err = 'output is %.1fs' % secs
    elif ok < 0.9:
        err = 'only %d%% %s' % (ok * 100, what)
    elif gap > 3:
        err = '%d ms gap' % (gap * 10)
    return ('FAIL: ' + err if err else 'ok') + \
        '  (%.1fs, %d%% %s)' % (secs, ok * 100, what)


# Other checks, each returns its result line
def ck_stdin(tool, tmp):
    """A pipe reads like the file, also past skipped packets."""
    if os.name == 'nt':
        return 'skipped (POSIX only)'
    pcap = os.path.join(tmp, 'stdin.pcap')
    wav = [os.path.join(tmp, 'stdin%d.wav' % i) for i in range(2)]
    write_pcap(pcap, stream(100) + [[1.001 + i * PTIME, 0, 0, 0, 0, None]
                                    for i in range(5, 100, 10)])
    subprocess.run([tool, pcap, wav[0]], check=True, capture_output=True)
    with open(pcap, 'rb') as f:
        r = subprocess.run([tool, '-', wav[1]], input=f.read(),
                           capture_output=True)
    if r.returncode:
        return 'FAIL: exit %d' % r.returncode
    out = []
    for w in wav:
        with open(w, 'rb') as f:
            out.append(f.read())
    return 'ok' if out[0] == out[1] else 'FAIL: output differs from file input'


def ck_cut_trailer(tool, tmp):
    """A capture cut inside the last record's trailer keeps that packet."""
    pcap = os.path.join(tmp, 'cut.pcap')
    write_pcap(pcap, stream(1))
    with open(pcap, 'r+b') as f:
        f.seek(24 + 8)
        incl = struct.unpack('<I', f.read(4))[0]
        f.seek(24 + 8)
        f.write(struct.pack('<I', incl + 4))
    r = subprocess.run([tool, pcap, os.path.join(tmp, 'cut.wav')],
                       capture_output=True)
    return 'ok' if r.returncode == 0 else 'FAIL: exit %d' % r.returncode


def ck_no_rtp(tool, tmp):
    pcap = os.path.join(tmp, 'no_rtp.pcap')
    write_pcap(pcap, [])
    r = subprocess.run([tool, pcap, os.path.join(tmp, 'no_rtp.wav')],
                       capture_output=True, text=True)
    return 'ok' if r.returncode == 1 and 'No RTP packet' in r.stderr \
        else 'FAIL: exit %d' % r.returncode


def ck_stdout(tool, tmp):
    """Only the WAV goes to stdout, the messages go to stderr."""
    if not os.path.exists('/dev/stdout'):
        return 'skipped (no /dev/stdout)'
    pcap, wav = os.path.join(tmp, 'stdout.pcap'), \
                os.path.join(tmp, 'stdout.wav')
    write_pcap(pcap, stream(100))
    subprocess.run([tool, pcap, wav], check=True, capture_output=True)
    r = subprocess.run([tool, pcap, '/dev/stdout'], capture_output=True)
    if r.returncode:
        return 'FAIL: exit %d' % r.returncode
    try:
        with wave.open(io.BytesIO(r.stdout)) as w:
            pipe = w.readframes(w.getnframes())
    except (EOFError, wave.Error) as e:
        return 'FAIL: stdout is not a WAV: %s' % e
    with wave.open(wav) as w:
        if pipe != w.readframes(w.getnframes()):
            return 'FAIL: stdout differs from file output'
    r = subprocess.run([tool, pcap, os.path.join(tmp, 'stdout.wv')],
                       capture_output=True)
    return 'ok' if r.returncode == 1 else \
        'FAIL: exit %d for a non-WAV name' % r.returncode


CHECKS = {k[3:]: v for k, v in globals().items() if k.startswith('ck_')}


def find_tool(args):
    if args and args[0] not in SCENARIOS and args[0] not in CODECS and \
            args[0] not in CHECKS:
        tool = args.pop(0)
    else:
        root = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                            '..', '..')
        found = [f for d in ('pjsip-apps/bin/samples/*',
                             '*/pjsip-apps/bin/samples')
                 for e in ('', '.exe')
                 for f in glob.glob(os.path.join(root, d, 'pcaputil' + e))]
        tool = max(found, key=os.path.getmtime) if found else None
    if not tool or not os.path.isfile(tool):
        sys.exit(__doc__)
    return os.path.abspath(tool)


def main():
    args = sys.argv[1:]
    tool = find_tool(args)
    names = args or list(SCENARIOS) + list(CODECS) + list(CHECKS)
    fails = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name in names:
            if name in CODECS or name in CHECKS:
                res = run_codec(tool, tmp, name) if name in CODECS else \
                    CHECKS[name](tool, tmp)
                fails += res.startswith('FAIL')
                print('%-20s %s' % (name, res))
                continue
            pkts, ids, exp_holes, tol, *timed = SCENARIOS[name]()
            got, holes, when = run(tool, pkts, tmp, name)
            err = check(got, holes, ids, exp_holes, tol)
            sent = {x[5]: x[0] for x in pkts}
            for fid in (timed[0] if timed and not err else ()):
                late = when.get(fid, float('inf')) - when[got[0]] - \
                       (sent[fid] - sent[got[0]])
                if not err and abs(late) > 0.1:
                    err = 'frame %d played %.2fs off' % (fid, late)
            fails += bool(err)
            print('%-20s %s  (played=%d silent=%d)' %
                  (name, 'FAIL: ' + err if err else 'ok', len(got), holes))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
