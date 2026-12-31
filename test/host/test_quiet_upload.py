# scripts/quiet_upload.py: what PlatformIO does before an upload. pyserial talks to a device on a TCP port.
import re
import runpy
import socket
import threading
import time
from functools import reduce
from pathlib import Path

import serial

ROOT = Path(__file__).resolve().parents[2]
fails = 0


def check(ok, name, more=None):
    global fails
    print("%s  quiet_upload: %s" % ("PASS" if ok else "FAIL", name))
    if not ok:
        fails += 1
        if more is not None:
            print("      %r" % (more,))


class Env(dict):
    """As much of the environment of SCons as the script uses"""
    def __init__(self, mcu="esp32s3", protocol="esptool", port=""):
        super().__init__(UPLOAD_PROTOCOL=protocol, UPLOAD_PORT=port)
        self.mcu, self.before, self.searched = mcu, [], 0

    def subst(self, text): return re.sub(r"\$(\w+)", lambda m: self[m[1]], text)
    def BoardConfig(self): return {"build.mcu": self.mcu}
    def VerboseAction(self, action, text): return action
    def AddPreAction(self, target, action): self.before.append((target, action))
    def AutodetectUploadPort(self): self.searched += 1


def load(env):
    return runpy.run_path(str(ROOT / "scripts/quiet_upload.py"), init_globals={"env": env, "Import": lambda *names: None})


def frame(cmd, module, data=()):
    b = [cmd, module, len(data), 0, *data]
    return bytes([0xAA, 0x55, *b, reduce(lambda x, y: x ^ y, b)])


ASK = frame(0x6E, 0xF0)


class Device:
    """answers: pieces to send once it was asked. None = says nothing, [] = the connection breaks"""
    def __init__(self, answers):
        self.said, self.answers, self.closed = b"", answers, threading.Event()
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = "socket://127.0.0.1:%d" % self.server.getsockname()[1]
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        c, _ = self.server.accept()
        with c:
            while len(self.said) < len(ASK):
                self.said += c.recv(100)
            for piece in self.answers or []:
                c.sendall(piece)
                time.sleep(0.03)
            try:
                while self.answers != [] and (more := c.recv(100)):
                    self.said += more
            except OSError:
                pass
        self.closed.set()


header = (ROOT / "src/control/sys_cmd.h").read_text("utf8")
script = load(Env())
check(re.search(r"CMD_INSTALL +0x%02X\b" % script["INSTALL"], header) and re.search(r"CMD_INSTALL_READY +0x%02X\b" % script["READY"], header), "the commands are those of the firmware")


def ask(answers, wait=0.4):
    d = Device(answers)
    start = time.monotonic()
    pins = script["quiet"](d.port, wait)      # and 0.3 s for closing a socket, in pyserial
    return pins, time.monotonic() - start, d


between = bytes([0xAA, 1, 2, 0x55]) + frame(0x42, 1, [0xAA, 0x55, 0x6F]) + frame(0x6F, 0xF0, [8, 5, 15])
pins, s, d = ask([between[:14], between[14:]], 5)
check(pins == [8, 5, 15] and d.said == ASK and s < 2, "asked, answered in two pieces between other things", (pins, d.said, s))
check(d.closed.wait(1), "the port is closed again, esptool needs it")
pins, s, d = ask([frame(0x6F, 0xF0)])
check(pins == [], "a device without any of the pins", pins)
pins, s, d = ask(None)
check(pins is None and 0.35 < s < 1.5 and d.closed.wait(1), "no answer: it does not wait for long", (pins, s))
pins, s, d = ask([frame(0x6F, 0xF0, [8])[:-1] + b"\0"])
check(pins is None, "an answer with a wrong checksum is none", pins)
pins, s, d = ask([])
check(pins is None, "a connection that breaks", pins)
check(script["quiet"]("COM250", 0.1) is None, "a port that does not open is left to esptool")

# DTR off and RTS on resets the chip: both are off before the port opens
lines, real = [], serial.serial_for_url


class Watched(serial.serial_for_url("socket://", do_not_open=True).__class__):
    def open(self):
        lines.append((self.dtr, self.rts))
        super().open()


serial.serial_for_url = lambda url, *a, do_not_open=False, **k: (lambda p: (setattr(p, "port", url), p)[1])(Watched(None, *a, **k))
watched, d = load(Env()), Device([frame(0x6F, 0xF0, [8])])
pins = watched["quiet"](d.port, 0.4)
serial.serial_for_url = real
check(pins == [8] and lines == [(False, False)], "DTR and RTS are off when the port opens", (pins, lines))

# In PlatformIO
d = Device([frame(0x6F, 0xF0, [8, 5])])
env = Env(port=d.port)
load(env)
check([t for t, _ in env.before] == ["upload", "erase"], "before an upload and before erasing", env.before)
check(not env.before[0][1](target=[], source=[], env=env) and env.searched == 1 and d.said == ASK, "it finds the port like the upload and does not stop it", (env.searched, d.said))
env = Env(port="socket://127.0.0.1:1")
load(env)
check(not env.before[0][1](target=[], source=[], env=env), "no device there: the upload goes on and says it")
for more, name in (({"mcu": "esp32"}, "a classic ESP32 loses every hold with its reset"), ({"protocol": "esp-builtin"}, "JTAG has no serial port")):
    env = Env(**more)
    load(env)
    check(not env.before, "not asked: " + name, env.before)

raise SystemExit(1 if fails else 0)
