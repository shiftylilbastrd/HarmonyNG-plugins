#!/usr/bin/env python3
"""End-to-end check of the sonos-upnp plugin against a fake Sonos (HTTP on 127.0.0.1).

  gcc -I <common> sonos_upnp.c -o <bin> && python3 test_fake_sonos.py <bin> <work dir>
"""
import os, re, socket, subprocess, sys, threading, time, json, http.server

BIN, WORK = sys.argv[1], sys.argv[2]
os.makedirs(WORK, exist_ok=True)
SOCK = os.path.join(WORK, 'sonos.sock')
state = {'vol': 26, 'calls': [], 'acts': [], 'mute': 0}


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        body = self.rfile.read(int(self.headers['Content-Length'])).decode()
        act = self.headers['SOAPACTION'].strip('"').split('#')[1]
        m = re.search(r'<Channel>(\w+)</Channel>', body)
        chan = m.group(1) if m else ''
        state['acts'].append((self.path.split('/')[2], act))
        if act == 'SetRelativeVolume' or chan == 'Master' and act == 'GetVolume':
            self.send_response(500)  # like the Arc: UPnP error 803
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        out = ''
        if act == 'SetVolume':
            state['vol'] = int(re.search(r'<DesiredVolume>(\d+)<', body).group(1))
            state['calls'].append(state['vol'])
        elif act == 'SetMute':
            state['mute'] = int(re.search(r'<DesiredMute>(\d)<', body).group(1))
        elif act == 'GetMute':
            out = f"<CurrentMute>{state['mute']}</CurrentMute>"
        elif act == 'GetVolume':
            out = f"<CurrentVolume>{state['vol']}</CurrentVolume>"
        data = f'<s:Envelope><s:Body><u:{act}Response>{out}</u:{act}Response></s:Body></s:Envelope>'.encode()
        self.send_response(200)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)


srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
PORT = srv.server_address[1]
threading.Thread(target=srv.serve_forever, daemon=True).start()
log = open(os.path.join(WORK, 'plugin.log'), 'w')
proc = subprocess.Popen([BIN, SOCK], stdout=log, stderr=subprocess.STDOUT)
for _ in range(50):
    if os.path.exists(SOCK):
        break
    time.sleep(0.05)
out = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)


def mono_ms():
    return int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000)


def send(command, action='tap', value=0, ts=None, host='127.0.0.1', step=None, dv=None):
    cfg = {'host': host, 'port': PORT}
    if dv is not None:
        cfg['default_volume'] = dv
    if step:
        cfg['step'] = step
    msg = {'plugin_id': 'sonos-upnp', 'command': command, 'action': action, 'value': value,
           'ts': mono_ms() if ts is None else ts, 'config': cfg}
    out.sendto(json.dumps(msg, separators=(',', ':')).encode(), SOCK)


def vol_is(v, wait=1.5):
    end = time.time() + wait
    while time.time() < end:
        if state['vol'] == v:
            return
        time.sleep(0.02)
    raise AssertionError(f"volume {state['vol']}, want {v}")


try:
    send('VolumeUp'); vol_is(28)
    send('VolumeDown'); vol_is(26)
    send('VolumeUp', step=5); vol_is(31)
    send('SetVolume', value=15); vol_is(15)
    send('DefaultVolume', dv=22); vol_is(22)
    send('DefaultVolume'); time.sleep(0.2); assert state['vol'] == 22
    send('DefaultVolume', dv=140); time.sleep(0.2); assert state['vol'] == 22
    send('Vol35'); vol_is(35); send('Vol100x'); time.sleep(0.2); assert state['vol'] == 35
    send('Vol0'); vol_is(0)
    send('SetVolume', value=15); vol_is(15)
    send('SetVolume', value=150); time.sleep(0.3); assert state['vol'] == 15
    send('SetVolume', 'release', value=40); time.sleep(0.3); assert state['vol'] == 15
    send('VolumeUp', host='localhost'); vol_is(17)
    send('VolumeUp', host='bad/name'); time.sleep(0.3); assert state['vol'] == 17
    send('Bogus'); time.sleep(0.2); assert state['vol'] == 17
    send('VolumeUp', 'repeat', ts=mono_ms() - 5000); time.sleep(0.3); assert state['vol'] == 17
    # clamp
    state['vol'] = 99; send('VolumeUp', step=5); vol_is(100)
    state['vol'] = 1; send('VolumeDown'); vol_is(0)
    # hold: press steps at once, repeats step at most every 250 ms, release does nothing
    state['vol'] = 20
    send('VolumeUp', 'press'); vol_is(22)
    for _ in range(8):
        time.sleep(0.1)
        send('VolumeUp', 'repeat')
    send('VolumeUp', 'release')
    time.sleep(0.4)
    assert 24 <= state['vol'] <= 30, state['vol']
    # the template's commands
    for cmd, svc, act in [('Play', 'AVTransport', 'Play'), ('Pause', 'AVTransport', 'Pause'), ('Stop', 'AVTransport', 'Stop'),
                          ('NextTrack', 'AVTransport', 'Next'), ('PreviousTrack', 'AVTransport', 'Previous')]:
        state['acts'].clear()
        send(cmd)
        time.sleep(0.3)
        assert state['acts'] == [(svc, act)], (cmd, state['acts'])
    state['acts'].clear(); send('Play', 'release'); time.sleep(0.2); assert not state['acts']
    send('MuteOn'); time.sleep(0.3); assert state['mute'] == 1
    send('MuteOff'); time.sleep(0.3); assert state['mute'] == 0
    send('Mute'); time.sleep(0.3); assert state['mute'] == 1
    send('Mute'); time.sleep(0.3); assert state['mute'] == 0
    out.sendto(b'', SOCK)
    time.sleep(0.1)
    assert proc.poll() is None
    print('ALL OK')
finally:
    proc.terminate()
    proc.wait(timeout=5)
