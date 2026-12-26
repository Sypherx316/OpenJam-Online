"""Language of the Mod Manager: Spanish when the system is in Spanish, English otherwise.

OPENJAM_LANG=es or OPENJAM_LANG=en overrides the system.
"""
import os
import sys


def is_spanish():
    value = os.environ.get("OPENJAM_LANG")
    if not value:
        if sys.platform == "win32":
            import ctypes
            return ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF == 0x0A
        for name in ("LC_ALL", "LC_MESSAGES", "LANG"):
            value = os.environ.get(name)
            if value:
                break
    return bool(value) and value.lower().startswith("es")


SPANISH = is_spanish()


def tr(english, spanish):
    return spanish if SPANISH else english
