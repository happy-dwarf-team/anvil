#!/usr/bin/env python3
"""The maintainer's signer for `update.py --sign` on Windows: a YubiKey's PIV slot 9c (ADR 0021).

    $env:ANVIL_CATALOG_SIGNER = 'python -X utf8 -I catalog/yubikey_signer.py'
    python -X utf8 -I catalog/update.py --sign

Reads the message on standard input and writes the DER ECDSA signature to standard output, through Yubico's
`yubico-piv-tool` (from PATH, its default folder, or the variable YUBICO_PIV_TOOL). The tool asks for the PIN on the
console itself, once per signature, and the YubiKey blinks for a touch: this script never sees the PIN.

The tool gets files, not the pipes: its Windows build opens standard output in text mode, which turns a 0x0A byte of a
signature into two bytes.
"""

import os
import pathlib
import shutil
import subprocess
import sys
import tempfile


def piv_tool() -> str:
    """yubico-piv-tool: YUBICO_PIV_TOOL, PATH, then the installer's folder."""
    named = os.environ.get("YUBICO_PIV_TOOL", "").strip()
    if named:
        return named
    found = shutil.which("yubico-piv-tool")
    if found:
        return found
    default = pathlib.Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Yubico/Yubico PIV Tool/bin/yubico-piv-tool.exe"
    if default.exists():
        return str(default)
    raise SystemExit("yubico-piv-tool is not found: winget install Yubico.PIVTool")


def what(message: bytes) -> str:
    """The file and the sequence a message names, for the line on the console (ADR 0021 point 1)."""
    lines = message.decode("utf-8", "replace").split("\n")
    if len(lines) < 4 or lines[0] != "anvil-catalog-signature-v1":
        raise SystemExit("standard input is not a catalog signature message")
    return f"{lines[1].removeprefix('file ')}, {lines[2]}"


def main() -> int:
    message = sys.stdin.buffer.read()
    label = what(message)
    # update.py holds this process's three pipes, so the tool gets the console for the PIN and its own lines.
    with (open("CONIN$", encoding="utf-8") as console_in, open("CONOUT$", "w", encoding="utf-8") as console,
          tempfile.TemporaryDirectory(prefix="anvil-sign-") as folder):
        source, target = pathlib.Path(folder, "message"), pathlib.Path(folder, "signature")
        source.write_bytes(message)
        print(f"\nSigning {label}: enter the YubiKey's PIN, then touch it when it blinks.", file=console, flush=True)
        result = subprocess.run([piv_tool(), "-a", "verify-pin", "--sign", "-s", "9c", "-H", "SHA256", "-A", "ECCP256",
                                 "-i", str(source), "-o", str(target)],
                                stdin=console_in, stdout=console, stderr=console)
        if result.returncode != 0 or not target.exists() or target.stat().st_size == 0:
            raise SystemExit("the YubiKey gave no signature; the reason is on the console")
        sys.stdout.buffer.write(target.read_bytes())
    return 0


if __name__ == "__main__":
    sys.exit(main())
