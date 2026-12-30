"""Embed only the revocable upload credential. Firmware contents are public."""
import os
import sys
from pathlib import Path
import re

path = Path(os.environ.get("DIAG_TOKEN_FILE", "~/.config/v90d/diag-token")).expanduser()
token = os.environ.get("V90D_UPLOAD_TOKEN", "")
if not token and (path.is_file() or "DIAG_TOKEN_FILE" in os.environ):
    token = path.read_text().strip()
    if not token:
        raise SystemExit("Empty diagnostic token file")
if token and not re.fullmatch(r"[A-Za-z0-9._~+=/-]{1,64}", token):
    raise SystemExit("Invalid diagnostic upload token")
full = os.environ.get("V90D_FULL_CALL_TOKEN", "")
path = Path(os.environ.get("FULL_CALL_TOKEN_FILE", "~/.config/v90d/full-call-token")).expanduser()
if not full and (path.is_file() or "FULL_CALL_TOKEN_FILE" in os.environ):
    full = path.read_text().strip()
if full and (full == token or not re.fullmatch(r"[A-Za-z0-9._~+=/-]{1,64}", full)):
    raise SystemExit("Full call uploads need a separate valid token")
out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("build/diagtoken.h")
data = f'#define FIRMWARE_TOKEN "{token}"\n'
data += f'#define FULL_CALL_TOKEN "{full}"\n'
if not out.exists() or out.read_text() != data:
    os.umask(0o077)
    tmp = out.with_suffix(".tmp")
    tmp.write_text(data)
    tmp.replace(out)
