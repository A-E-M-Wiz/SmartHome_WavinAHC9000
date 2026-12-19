# PlatformIO extra script (see extra_scripts in platformio.ini).
#
# Reads the module number from the build environment (custom_wavin_module) and the private
# settings from src/PrivateConfig.h, so they only have to be entered there.
#
# It runs twice: "pre" (before the platform's build setup) and "post" (after it).
#  pre:  - stops the build while a value used by the selected module still says "Enter ... here",
#          so a module is never flashed with placeholders or a publicly known OTA password
#        - checks the OTA password and the hostname
#        - passes the module number to the compiler (WAVIN_MODULE)
#        - uses the module's hostname as OTA upload target, unless --upload-port is given
#        - passes the firmware version to the compiler (WAVIN_FW_VERSION): the short git commit
#          hash, with "-dirty" when tracked files differ from the commit. src/PrivateConfig.h
#          is left out of that check, because it always holds local values.
#  post: - adds the OTA password to the OTA upload command (--auth). This must be done after
#          the platform's build setup, which sets the upload flags.
#
# The checks are skipped for targets that do not build firmware (clean, IDE code indexing),
# so these still work while PrivateConfig.h only holds placeholders.
#
# Note: verbose output (pio run -v) shows the upload command, including the OTA password.

import os
import re
import subprocess

from SCons.Script import COMMAND_LINE_TARGETS

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

CONFIG_FILE = os.path.join(env.subst("$PROJECT_SRC_DIR"), "PrivateConfig.h")
PLACEHOLDER = re.compile(r'"Enter [^"]* here"')

# Targets that do not build firmware
NO_BUILD_TARGETS = {"cleanall", "idedata", "__idedata", "envdump", "compiledb"}

# RFC 952/1123 host name as accepted by the ESP8266 core: max 32 characters,
# letters, digits and '-', starting with a letter and not ending with '-'
HOSTNAME = re.compile(r"[A-Za-z]([A-Za-z0-9-]{0,30}[A-Za-z0-9])?")


def fail(message):
    print("Error: " + message)
    env.Exit(1)


def active_lines(text, module):
    """Lines that are compiled for this module: the shared part plus the module's #if block."""
    lines = []
    block = None  # None: shared part, otherwise the module number of the current #if/#elif block
    for line in text.splitlines():
        directive = re.match(r"\s*#\s*(if|elif)\s+WAVIN_MODULE\s*==\s*(\d+)", line)
        if directive:
            block = directive.group(2)
            continue
        other = re.match(r"\s*#\s*(else|endif)\b", line)
        if other and block is not None:
            block = "else" if other.group(1) == "else" else None
            continue
        if block is None or block == module:
            lines.append(re.sub(r"//.*$", "", line))  # drop comments
    return "\n".join(lines)


def git(*args):
    return subprocess.run(["git", *args], cwd=env.subst("$PROJECT_DIR"), capture_output=True,
                          text=True, check=True).stdout.strip()


def firmware_version():
    """Short git commit hash, with "-dirty" for uncommitted changes. "unknown" without git."""
    try:
        version = git("rev-parse", "--short", "HEAD")
        changes = git("status", "--porcelain", "--untracked-files=no", "--", ".",
                      ":(exclude)src/PrivateConfig.h")
    except (OSError, subprocess.CalledProcessError):
        return "unknown"
    return version + ("-dirty" if changes else "")


def value_of(text, name):
    match = re.search(name + r'\s*\[\s*\]\s*=\s*"([^"]*)"', text)
    return match.group(1) if match else ""


module = env.GetProjectOption("custom_wavin_module", "")
is_ota = env.GetProjectOption("upload_protocol", "") == "espota"

if not env.get("WAVIN_CONFIG_PRE_DONE"):
    # ---- pre ----
    env["WAVIN_CONFIG_PRE_DONE"] = True

    if not module:
        fail("custom_wavin_module is not set for this environment (see platformio.ini).")

    env.Append(CPPDEFINES=[("WAVIN_MODULE", module)])
    env.Append(CPPDEFINES=[("WAVIN_FW_VERSION", env.StringifyMacro(firmware_version()))])

    # "pio run -t clean" is run as an SCons clean (-c), not as a target
    if not env.GetOption("clean") and not NO_BUILD_TARGETS.intersection(COMMAND_LINE_TARGETS):
        with open(CONFIG_FILE, encoding="utf-8") as f:
            config = active_lines(f.read(), module)

        missing = PLACEHOLDER.findall(config)
        if missing:
            fail("fill in src/PrivateConfig.h for module " + module + ": " + ", ".join(missing))

        password = value_of(config, "OTA_PASSWORD")
        if not re.fullmatch(r"[A-Za-z0-9]+", password):
            fail("OTA_PASSWORD in src/PrivateConfig.h must be set and may only contain letters and digits.")

        hostname = value_of(config, "OTA_HOSTNAME")
        if not HOSTNAME.fullmatch(hostname):
            fail("OTA_HOSTNAME for module " + module + " in src/PrivateConfig.h must be set, at most "
                 "32 characters of letters, digits and '-', start with a letter and not end with '-'.")

        env["WAVIN_OTA_PASSWORD"] = password

        if is_ota and not env.subst("$UPLOAD_PORT"):
            env.Replace(UPLOAD_PORT=hostname)

else:
    # ---- post ----
    if is_ota and env.get("WAVIN_OTA_PASSWORD"):
        env.Append(UPLOADERFLAGS=["--auth=" + env["WAVIN_OTA_PASSWORD"]])
