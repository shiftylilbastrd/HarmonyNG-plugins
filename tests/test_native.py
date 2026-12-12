#!/usr/bin/env python3
"""Native smoke test: runs the daemon on x86 against a fake mount (UDP on localhost).

usage: python3 tests/test_native.py ./mantelmount_udp
"""
import json, os, socket, subprocess, sys, tempfile, time

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
sock_path = os.path.join(tmp, "plugin.sock")

mount = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
mount.bind(("127.0.0.1", 0))
mount.settimeout(1.0)
port = mount.getsockname()[1]

proc = subprocess.Popen([exe, sock_path], stderr=subprocess.PIPE)
for _ in range(50):
    if os.path.exists(sock_path):
        break
    time.sleep(0.05)

cl = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
cfg = {"ip_address": "127.0.0.1", "port": port}

def send(cmd, action="tap"):
    msg = {"plugin_id": "mantelmount-udp", "device_id": "1", "device_name": "Mount",
           "hub_name": "Hub", "command": cmd, "action": action, "value": 0,
           "ts": 1, "config": cfg}
    cl.sendto(json.dumps(msg).encode(), sock_path)

def expect(cmd, want, action="tap"):
    send(cmd, action)
    try:
        got = mount.recv(64)
    except socket.timeout:
        got = None
    ok = got == want
    print(("PASS" if ok else "FAIL"), cmd, action, "->", got)
    return ok

def expect_nothing(cmd, action="tap"):
    send(cmd, action)
    try:
        got = mount.recv(64)
    except socket.timeout:
        print("PASS", cmd, action, "-> nothing sent")
        return True
    print("FAIL", cmd, action, "-> unexpectedly sent", got)
    return False

results = [
    expect("Home", b"MMR0\r"),
    expect("M1", b"MMR1\r"),
    expect("M9", b"MMR9\r"),
    expect("Stop", b"MMJ0\r"),
    expect("SaveM3", b"MMS3\r"),
    expect("MMR4", b"MMR4\r"),
    expect_nothing("M0"),
    expect_nothing("MMQ"),
    expect_nothing("MMS0"),
    expect_nothing("MMJ9"),
    expect_nothing("Home", action="release"),
    expect("JogUp", b"MMJ2\r", action="press"),
]
# the jog was never released: the daemon must stop the motor by itself
try:
    stop = mount.recv(64)
    results.append(stop == b"MMJ0\r")
    print("PASS" if stop == b"MMJ0\r" else "FAIL", "auto-stop after lost release ->", stop)
except socket.timeout:
    results.append(False)
    print("FAIL no auto-stop")
results.append(expect("JogLeft", b"MMJ3\r", action="press"))
results.append(expect("JogLeft", b"MMJ0\r", action="release"))

proc.terminate()
proc.wait(timeout=3)
print("ALL PASS" if all(results) else "SOME FAILED")
sys.exit(0 if all(results) else 1)
