#!/usr/bin/env python3
"""End-to-end check of the xbox-power plugin against a fake Xbox (UDP on 127.0.0.1).

  gcc -I <common> xbox_power.c -o <bin> && python3 test_fake_xbox.py <bin> <work dir>
"""
import os, socket, subprocess, sys, threading, time, json, queue

BIN, WORK = sys.argv[1], sys.argv[2]
os.makedirs(WORK, exist_ok=True)
SOCK = os.path.join(WORK, 'xbox.sock')
os.environ['HARMONY_PLUGIN_DATA'] = os.path.join(WORK, 'data')
STATUS = '/tmp/plugins/xbox-power.status'
LIVE = b'FD00112233445566'

got = queue.Queue()
answer = {'on': True}
srv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
srv.bind(('127.0.0.1', 0))
PORT = srv.getsockname()[1]


def serve():
    while True:
        data, addr = srv.recvfrom(512)
        got.put(data)
        if data[:2] == b'\xdd\x00' and answer['on']:
            # a certificate-like blob that holds the Live ID as its subject
            blob = b'\x30\x82\x01\x00junk\x13\x10' + LIVE + b'\x00more'
            srv.sendto(b'\xdd\x01' + len(blob).to_bytes(2, 'big') + b'\x00\x00' + blob, addr)


threading.Thread(target=serve, daemon=True).start()
log = open(os.path.join(WORK, 'plugin.log'), 'w')
proc = subprocess.Popen([BIN, SOCK], stdout=log, stderr=subprocess.STDOUT)
for _ in range(50):
    if os.path.exists(SOCK):
        break
    time.sleep(0.05)
out = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)


def mono_ms():
    return int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000)


def send(command, action='tap', ts=None, host='127.0.0.1', live=None):
    cfg = {'host': host, 'port': PORT}
    if live is not None:
        cfg['live_id'] = live
    msg = {'plugin_id': 'xbox-power', 'command': command, 'action': action, 'value': 0,
           'ts': mono_ms() if ts is None else ts, 'config': cfg}
    out.sendto(json.dumps(msg, separators=(',', ':')).encode(), SOCK)


def expect_wake(live, wait=1.5):
    pkt = got.get(timeout=wait)
    want = b'\xdd\x02' + (len(live) + 3).to_bytes(2, 'big') + b'\x00\x00' + len(live).to_bytes(2, 'big') + live + b'\x00'
    assert pkt == want, (pkt, want)


def drain():
    time.sleep(0.5)
    while not got.empty():
        got.get()


def expect_none(wait=0.4):
    try:
        p = got.get(timeout=wait)
    except queue.Empty:
        return
    raise AssertionError(f'unexpected {p!r}')


def status():
    for _ in range(30):
        if os.path.exists(STATUS):
            try:
                return json.load(open(STATUS))
            except ValueError:
                pass
        time.sleep(0.1)
    raise AssertionError('no status file')


try:
    # with a Live ID: the wake packet goes out (twice), no discovery
    send('PowerOn', live='FD99887766554433')
    expect_wake(b'FD99887766554433'); expect_wake(b'FD99887766554433'); drain()
    send('Wake', live='FD99887766554433'); expect_wake(b'FD99887766554433'); drain()
    # without a Live ID: discovery first, then the wake with the id it found
    send('PowerOn')
    d = got.get(timeout=1.5)
    assert d[:2] == b'\xdd\x00' and len(d) == 16, d
    expect_wake(LIVE); drain()
    # unsupported, release, bad host, stale, invalid id
    send('PowerOff', live='FD99887766554433'); expect_none()
    send('PowerOn', 'release', live='FD99887766554433'); expect_none()
    send('PowerOn', host='bad/name', live='FD99887766554433'); expect_none()
    send('PowerOn', 'repeat', ts=mono_ms() - 5000, live='FD99887766554433'); expect_none()
    send('PowerOn', live='bad id!'); expect_none()
    out.sendto(b'', SOCK)
    time.sleep(0.1)
    assert proc.poll() is None
    # pairing finds the Live ID
    if os.path.exists(STATUS):
        os.unlink(STATUS)
    send('', 'start_pair')
    st = status()
    assert st['ok'] and st['config']['live_id'] == LIVE.decode(), st
    os.unlink(STATUS)
    answer['on'] = False
    send('', 'start_pair')
    st = status()
    assert not st['ok'] and 'No answer' in st['message'], st
    print('ALL OK')
finally:
    proc.terminate()
    proc.wait(timeout=5)
    if os.path.exists(STATUS):
        os.unlink(STATUS)
