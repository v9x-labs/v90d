"""Embed only the revocable upload credential. Firmware contents are public."""
import os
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
out = Path("build/diagtoken.h")
data = f'#define FIRMWARE_TOKEN "{token}"\n'
if not out.exists() or out.read_text() != data:
    os.umask(0o077)
    tmp = out.with_suffix(".tmp")
    tmp.write_text(data)
    tmp.replace(out)
