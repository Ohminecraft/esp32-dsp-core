# Tells the firmware what it is (src/utils/firmware_info.cpp): the environment it was built from, and the number of the run of GitHub Actions
# in FIRMWARE_BUILD, 0 without one. The app compares both with the releases.
import os

Import("env", "projenv")

projenv.Append(CPPDEFINES=[
    ("FIRMWARE_VARIANT", env.StringifyMacro(env["PIOENV"])),
    ("FIRMWARE_BUILD", int(os.environ.get("FIRMWARE_BUILD") or 0)),
])
