"""Read the local 0x001F diagnostic log and its previous generation without exposing identifiers."""

import argparse
from collections import Counter
from datetime import datetime
import json
from pathlib import Path


def timestamp(value):
    result = datetime.fromisoformat(value)
    if result.tzinfo is None:
        raise ValueError("UTC offset required")
    return result


def parse_record(line):
    row = json.loads(line)
    if not isinstance(row, dict) or row["opcode"] != "0x001F" or row["speaker"] != "unknown":
        raise ValueError
    session, sequence = row["session"], row["sequence"]
    if not isinstance(session, str) or not session or type(sequence) is not int or sequence < 1:
        raise ValueError
    when = timestamp(row["time"])
    if row["layout_valid"] is False:
        return when, (session, sequence), "layout_mismatch", None
    if row["layout_valid"] is not True or type(row["test_format"]) is not bool:
        raise ValueError
    group = row["prefix_group"]
    if group is not None and (type(group) is not int or not 1 <= group <= 4096):
        raise ValueError
    return when, (session, sequence), "test_format" if row["test_format"] else "candidates", group


def summarize(directory, since):
    counts = Counter()
    seen = set()
    groups = Counter()
    candidates = []
    for name in ("normal-001f.jsonl.1", "normal-001f.jsonl"):
        path = directory / name
        if path.is_symlink():
            raise OSError("Unexpected log symlink")
        if name.endswith(".1") and not path.exists():
            continue
        if not path.is_file():
            raise OSError("Missing diagnostic log")
        with path.open("rb") as log:
            for line in log:
                if not line.endswith(b"\n"):  # The receiver may still be appending a record.
                    continue
                try:
                    when, identity, kind, group = parse_record(line)
                except (KeyError, TypeError, ValueError, RecursionError):
                    counts["invalid_records"] += 1
                    continue
                if identity in seen or (since is not None and when < since):
                    continue
                seen.add(identity)
                counts[kind] += 1
                if kind == "candidates":
                    candidates.append(when)
                    if group is not None:
                        groups[identity[0], group] += 1  # Prefix numbers restart with each session.
    return {
        "total": len(seen),
        "candidates": counts["candidates"],
        "test_format": counts["test_format"],
        "layout_mismatch": counts["layout_mismatch"],
        "invalid_records": counts["invalid_records"],
        "repeated_candidate_groups": sum(n > 1 for n in groups.values()),
        "latest_candidate_times": [t.isoformat(timespec="milliseconds") for t in sorted(candidates)[-5:]],
        "speaker": "unknown",
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Directory set in CACT_001F_LOG_DIR")
    parser.add_argument("--since", type=timestamp, help="Inclusive ISO 8601 timestamp with UTC offset")
    args = parser.parse_args()
    try:
        print(json.dumps(summarize(args.directory, args.since)))
    except OSError:
        parser.error("Cannot read the local 0x001F diagnostics. Check the directory and receiver settings.")
