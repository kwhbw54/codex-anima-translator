#!/usr/bin/env python3
"""Recalculate CACT translation quality metrics from local JSON Lines."""

import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
from statistics import median
import sys


ROW_FIELDS = {"lang", "completed", "elapsed_ms", "checks_passed", "passed", "quantity_guard", "hints"}
SEMANTIC_FIELDS = {"polarity", "action", "target"}
RUN_FIELDS = {"model", "suite", "dictionary", "repeat", "metrics"}
GROUP_LABEL = re.compile(r"[A-Za-z0-9][A-Za-z0-9._:/-]{0,95}")
MAX_LINE_BYTES = 128 * 1024
MAX_INPUT_BYTES = 64 * 1024 * 1024
MAX_ROWS_PER_RUN = 64
MAX_ROWS = 100_000
MAX_METRIC_VALUE = (1 << 63) - 1


def validate_row(row):
    if not isinstance(row, dict) or not ROW_FIELDS <= row.keys() <= ROW_FIELDS | {"semantic"}:
        raise ValueError("expected a metrics row without text")
    if row["lang"] not in ("en", "ko") or any(
        type(row[field]) is not bool for field in ("completed", "checks_passed", "passed")
    ):
        raise ValueError("invalid language or outcome")
    if any(type(row[field]) is not int or not 0 <= row[field] <= MAX_METRIC_VALUE
           for field in ("elapsed_ms", "hints")):
        raise ValueError("invalid duration or hint count")
    guard = row["quantity_guard"]
    if guard not in ("not_checked", "preserved", "mismatch", "unverifiable"):
        raise ValueError("invalid quantity guard outcome")
    completed, checked, passed = (row[field] for field in ("completed", "checks_passed", "passed"))
    if completed != (guard != "not_checked") or (checked and not completed) or passed != (checked and guard == "preserved"):
        raise ValueError("inconsistent completion, checks, or quantity status")
    semantic = row.get("semantic", {})
    if not isinstance(semantic, dict) or not semantic.keys() <= SEMANTIC_FIELDS:
        raise ValueError("invalid semantic categories")
    for outcome in semantic.values():
        if (completed and type(outcome) is not bool) or (not completed and outcome is not None):
            raise ValueError("semantic outcome does not match completion")
        if checked and outcome is False:
            raise ValueError("a passing row has an unmet semantic check")


def read_groups(stream, grouped_runs):
    groups = defaultdict(dict)
    rows_read = 0
    bytes_read = 0
    for line_number, line in enumerate(iter(lambda: stream.readline(MAX_LINE_BYTES + 1), b""), 1):
        bytes_read += len(line)
        try:
            if len(line) > MAX_LINE_BYTES:
                raise ValueError("metrics line exceeds the size limit")
            if bytes_read > MAX_INPUT_BYTES:
                raise ValueError("metrics input exceeds the byte limit")
            if not line.strip():
                continue
            try:
                record = json.loads(line)
            except (ValueError, RecursionError):
                raise ValueError("invalid JSON") from None
            group, repeat, rows = None, 0, [record]
            if grouped_runs:
                if not isinstance(record, dict) or record.keys() != RUN_FIELDS:
                    raise ValueError("expected a grouped run without text")
                model, suite = record["model"], record["suite"]
                if any(not isinstance(label, str) or not GROUP_LABEL.fullmatch(label) for label in (model, suite)):
                    raise ValueError("invalid model or suite label")
                enabled, repeat, rows = record["dictionary"], record["repeat"], record["metrics"]
                if type(enabled) is not bool or type(repeat) is not int or repeat < 1:
                    raise ValueError("invalid dictionary flag or repetition")
                if not isinstance(rows, list) or not 1 <= len(rows) <= MAX_ROWS_PER_RUN:
                    raise ValueError("invalid run size")
                group = (model, suite, enabled)
                if repeat in groups[group]:
                    raise ValueError("duplicate model, suite, dictionary flag and repetition")
            rows_read += len(rows)
            if rows_read > MAX_ROWS:
                raise ValueError("metrics input exceeds the row limit")
            for row in rows:
                validate_row(row)
            groups[group].setdefault(repeat, []).extend(rows)
        except ValueError as error:
            raise ValueError(f"line {line_number}: {error}") from None
    if not groups:
        raise ValueError("no metrics rows")
    return groups


def summarize(rows):
    latency = sorted(row["elapsed_ms"] for row in rows if row["completed"])
    completed = len(latency)
    outcomes = Counter(row["quantity_guard"] for row in rows)
    fallback = outcomes["mismatch"] + outcomes["unverifiable"]
    summary = {
        "total": len(rows),
        "completed": completed,
        "incomplete": len(rows) - completed,
        "checks_passed": sum(row["checks_passed"] for row in rows),
        "passed": sum(row["passed"] for row in rows),
        "hinted": sum(row["hints"] > 0 for row in rows),
        "mismatch": outcomes["mismatch"],
        "unverifiable": outcomes["unverifiable"],
        "quantity_fallbacks": fallback,
        "quantity_fallback_rate": fallback / completed if completed else None,
        "median_ms": median(latency) if completed else None,
        "p95_ms": latency[(95 * completed + 99) // 100 - 1] if completed else None,
    }
    semantic = {}
    for row in rows:
        for name, outcome in row.get("semantic", {}).items():
            counts = semantic.setdefault(name, {"evaluated": 0, "passed": 0})
            counts["evaluated"] += outcome is not None
            counts["passed"] += outcome is True
    if semantic:
        summary["semantic"] = semantic
    return summary


def summarize_languages(rows):
    return {
        "total": summarize(rows),
        **{lang: summarize([row for row in rows if row["lang"] == lang]) for lang in ("en", "ko")},
    }


def summarize_repetitions(repetitions):
    pooled = []
    per_repeat = []
    for number, rows in sorted(repetitions.items()):
        pooled.extend(rows)
        summary = summarize(rows)
        per_repeat.append({"repeat": number, **{
            key: summary[key] for key in ("total", "completed", "passed", "median_ms", "p95_ms")
        }})
    pass_counts = [entry["passed"] for entry in per_repeat]
    return {
        **summarize_languages(pooled),
        "repetitions": per_repeat,
        "passed_min": min(pass_counts),
        "passed_max": max(pass_counts),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--grouped-runs", action="store_true", help="group run envelopes by model, suite and dictionary flag")
    parser.add_argument("metrics", type=Path, help="JSON Lines from the evaluator or a grouped run file")
    args = parser.parse_args()
    try:
        with args.metrics.open("rb") as stream:
            groups = read_groups(stream, args.grouped_runs)
    except OSError as error:
        parser.error(error.strerror)
    except ValueError as error:
        parser.error(str(error))
    if args.grouped_runs:
        summary = {"runs": [
            {"model": model, "suite": suite, "dictionary": dictionary, **summarize_repetitions(repetitions)}
            for (model, suite, dictionary), repetitions in sorted(groups.items())
        ]}
    else:
        summary = summarize_languages(groups[None][0])
    json.dump(summary, sys.stdout, indent=2, sort_keys=True)
    print()


if __name__ == "__main__":
    main()
