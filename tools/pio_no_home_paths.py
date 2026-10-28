# PlatformIO extra script: assert / log messages embed __FILE__, which put
# this PC's user folder (C:/Users/<name>/.platformio/...) into the published
# firmware/ images. Map the home folder to "~" in every compiled file (the
# framework and the libraries inherit this env's flags).
import os

Import("env")  # noqa: F821  (PlatformIO's SCons globals)

home = os.path.expanduser("~")
env.Append(CCFLAGS=["-fmacro-prefix-map=%s=~" % p  # noqa: F821
                    for p in sorted({home, home.replace("\\", "/")})])
