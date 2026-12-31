# Before an upload or `-t erase` restarts the chip into its bootloader: asks the firmware on it to be silent and to hold its output pins,
# see src/control/quiet_pins.h. The app does the same (dsp-control-app/firmware/quiet.js).
#
# Only for the ESP32-S3: a classic ESP32 loses the hold with the restart. Without an answer (firmware up to build 69, an empty chip, a port
# that does not open) the upload goes on as ever.
import time

import serial

Import("env")

INSTALL, READY, SYSTEM = 0x6E, 0x6F, 0xF0       # src/control/sys_cmd.h
ANSWER_S = 0.8                                  # it fades out first, 50 to 150 ms


def checksum(b):
    x = 0
    for byte in b:
        x ^= byte
    return x


def pins_in(b):
    """The pins in the answer among everything that came, None: not there (yet)"""
    at = b.find(b"\xAA\x55")
    while at >= 0:
        end = at + 6 + int.from_bytes(b[at + 4:at + 6], "little")
        if b[at + 2:at + 4] == bytes([READY, SYSTEM]) and end < len(b) and checksum(b[at + 2:end]) == b[end]:
            return list(b[at + 6:end])
        at = b.find(b"\xAA\x55", at + 1)
    return None


def quiet(path, answer_s=ANSWER_S):
    """The GPIOs that are held now. None: no answer"""
    try:
        port = serial.serial_for_url(path, baudrate=115200, timeout=0.05, write_timeout=1, do_not_open=True)
        port.dtr = port.rts = False             # before it opens: DTR off and RTS on resets the chip
        with port:
            port.write(bytes([0xAA, 0x55, INSTALL, SYSTEM, 0, 0, INSTALL ^ SYSTEM]))
            got, end = b"", time.monotonic() + answer_s
            while time.monotonic() < end:
                got += port.read(port.in_waiting or 1)
                pins = pins_in(got)
                if pins is not None:
                    return pins
    except (OSError, ValueError):               # SerialException is an OSError. esptool finds the same, and says it
        pass
    return None


def before(target, source, env):
    env.AutodetectUploadPort()
    pins = quiet(env.subst("$UPLOAD_PORT"))
    if pins is None:
        print("No answer from the DSP firmware: the DAC may play noise during the upload")
    else:
        print("Silent, GPIO held: %s" % ", ".join(map(str, pins)))


if env.BoardConfig().get("build.mcu") == "esp32s3" and env.subst("$UPLOAD_PROTOCOL") == "esptool":
    for name in ("upload", "erase"):
        env.AddPreAction(name, env.VerboseAction(before, "Muting the device..."))
