#!/usr/bin/env python3
"""Write a CACT dictionary from localized catalog CSV name columns."""

import argparse
from contextlib import closing
import csv
import os
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
import unicodedata


NAME_COLUMNS = ("Name_en", "Name_ko", "Name_ja")
MAX_INPUT_BYTES = 64 * 1024 * 1024
MAX_DICTIONARY_BYTES = 16 * 1024 * 1024
MAX_TERMS = 8192
MAX_TERM_UNITS = 96


def usable_term(value):
    value = value.strip()
    if any(unicodedata.category(char) in {"Cc", "Cf", "Zl", "Zp"} or char == "\ufffd" for char in value):
        return ""
    folded = unicodedata.normalize("NFKC", value).casefold()
    if max(len(value.encode("utf-16-le")), len(folded.encode("utf-16-le"))) > 2 * MAX_TERM_UNITS:
        return ""
    return value


def read_terms(paths, item_classes):
    terms = set()
    missing_classes = set(item_classes)
    input_bytes = 0
    for path in paths:
        if not path.is_file():
            raise ValueError(f"{path.name}: expected a CSV file")
        with path.open(encoding="utf-8-sig", newline="") as source:
            input_bytes += os.fstat(source.fileno()).st_size
            if input_bytes > MAX_INPUT_BYTES:
                raise ValueError("CSV inputs exceed 64 MiB in total")
            rows = csv.reader(source, strict=True)
            header = next(rows, [])
            if len(header) != len(set(header)) or not all(column in header for column in NAME_COLUMNS):
                raise ValueError(f"{path.name}: expected unique columns including Name_en, Name_ko, Name_ja")
            name_indices = [header.index(column) for column in NAME_COLUMNS]
            item_index = header.index("ItemClass") if item_classes and "ItemClass" in header else None
            for row in rows:
                if not row:
                    continue
                if len(row) != len(header):
                    raise ValueError(f"{path.name}, line {rows.line_num}: unexpected number of CSV columns")
                if item_index is not None:
                    item_class = row[item_index]
                    if item_class not in item_classes:
                        continue
                    missing_classes.discard(item_class)
                term = tuple(usable_term(row[index]) for index in name_indices)
                if sum(bool(name) for name in term) < 2:
                    continue
                terms.add(term)
                if len(terms) > MAX_TERMS:
                    raise ValueError(f"more than {MAX_TERMS} terms; select fewer CSVs or item classes")
    if missing_classes:
        raise ValueError("one or more selected item classes were absent from the CSV inputs")
    if not terms:
        raise ValueError("no terms with names in at least two languages")
    return sorted(terms)


def write_dictionary(output, terms):
    with TemporaryDirectory(prefix=".cact-terms-", dir=output.parent) as directory:
        candidate = Path(directory) / "terms.sqlite"
        with closing(sqlite3.connect(candidate)) as database, database:
            database.execute("PRAGMA user_version = 1")
            database.execute("CREATE TABLE cact_terms (id INTEGER PRIMARY KEY, en TEXT, ko TEXT, ja TEXT)")
            database.executemany(
                "INSERT INTO cact_terms(en, ko, ja) VALUES (?, ?, ?)",
                ((en or None, ko or None, ja or None) for en, ko, ja in terms),
            )
        if candidate.stat().st_size > MAX_DICTIONARY_BYTES:
            raise ValueError("dictionary exceeds 16 MiB")
        candidate.chmod(0o400)
        # Publish only the closed database. Linking refuses to replace any existing destination.
        os.link(candidate, output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path, help="new SQLite file in an existing directory")
    parser.add_argument("--item-class", action="append", default=[], help="keep this ItemClass (repeatable)")
    parser.add_argument("csv", nargs="+", type=Path, help="UTF-8 catalog CSVs with localized names")
    args = parser.parse_args()
    try:
        terms = read_terms(args.csv, set(args.item_class))
        write_dictionary(args.output, terms)
    except (OSError, ValueError, csv.Error, sqlite3.Error) as error:
        parser.error(str(error))
    print(f"Exported {len(terms)} dictionary rows.")


if __name__ == "__main__":
    main()
