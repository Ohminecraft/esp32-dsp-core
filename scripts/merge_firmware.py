# One file with everything the board needs, to be flashed at address 0x0:
#
#   pio run -e esp32s3 -t merged    ->    .pio/build/esp32s3/firmware_merged.bin
#
# It holds what an upload writes, at the same addresses: bootloader, partition table, boot_app0 and firmware.
# The gaps are filled with 0xFF, so flashing it empties the partition "nvs" (WiFi, system settings, number of the
# preset in use). The presets lie behind the firmware, in "nvs2", and stay.
Import("env")

parts = [(env.subst(at), env.subst(path)) for at, path in env.get("FLASH_EXTRA_IMAGES", [])]
parts.append((env.subst("$ESP32_APP_OFFSET"), env.subst("$BUILD_DIR/${PROGNAME}.bin")))
target = env.subst("$BUILD_DIR/${PROGNAME}_merged.bin")

env.AddCustomTarget(
    name="merged",
    dependencies=[path for _, path in parts],
    actions=[env.VerboseAction(
        " ".join([
            '"$UPLOADER" --chip', env.BoardConfig().get("build.mcu"), 'merge-bin -o "%s"' % target,
            "--flash-mode ${__get_board_flash_mode(__env__)}",
            "--flash-freq ${__get_board_f_image(__env__)}",
            "--flash-size", env.BoardConfig().get("upload.flash_size"),
        ] + ['%s "%s"' % part for part in parts]),
        "Merging into %s" % target)],
    title="One file to flash",
    description="Bootloader, partitions and firmware in firmware_merged.bin, for address 0x0")
