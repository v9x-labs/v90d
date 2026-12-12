"""Inspect a downloaded diagnostic pair and separate noncontiguous modem audio."""
import argparse
import json
from pathlib import Path

HEADER = b"V90DLIN1"


def inspect(diag, cap, output):
    record = diag["recording"]
    call = diag["call"]
    if not cap.startswith(HEADER) or len(cap) != record["octets"]:
        raise ValueError("capture header or length does not match the diagnostics")
    if record["rate_hz"] != 8000 or record["block_samples"] != 80:
        raise ValueError("unsupported sample layout")
    segments = [("startup", 0, record["samples"])]
    rt = record.get("retrain")
    if rt:
        segments.append(("retrain", rt["file_sample"], rt["samples"]))
    pos = len(HEADER)
    parts = {}
    for name, start, count in segments:
        if count <= 0 or start % 80 or len(HEADER) + start * 3 != pos:
            raise ValueError("invalid segment boundary")
        end = pos + ((count + 79) // 80) * 240
        parts[name] = HEADER + cap[pos:end]
        pos = end
    if pos != len(cap):
        raise ValueError("incomplete or unexpected audio")
    print(f"{call['modulation']} ended at {diag['end']['call_ms']/1000:.3f} s "
          f"({call['end']}, {call['error']})")
    for stop in call.get("stops", []):
        print(f"Data stopped at {stop['at_ms']/1000:.3f} s for {stop['dur_ms']/1000:.3f} s")
    if rt:
        print(f"Retrain detected at {rt['start_sample']/8000:.6f} s, "
              f"{rt['samples']/8000:.3f} s captured, cause {rt['cause']}")
        if rt["capped"]:
            print("Recording hit its limit. Check the end status for events after the cutoff.")
    if output:
        output.mkdir(mode=0o700)
        for name, data in parts.items():
            (output / (name + ".cap")).write_bytes(data)
        if rt:
            (output / "retrain.json").write_text(json.dumps(rt, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("diagnostics", type=Path)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--split", type=Path, help="write segments into a new directory")
    args = parser.parse_args()
    try:
        inspect(json.loads(args.diagnostics.read_text()), args.capture.read_bytes(), args.split)
    except (OSError, KeyError, TypeError, ValueError) as error:
        parser.error(str(error))
