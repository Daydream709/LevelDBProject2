#!/usr/bin/env python3
"""Normalize TSBS --print-responses output to query-indexed bucket rows."""

import argparse
import csv
import json
import math
import re
from collections import defaultdict, deque
from datetime import datetime, timezone
from pathlib import Path


SQL_FIELDS = {
    "influxdb3_core": "influx_query",
    "questdb": "questdb_query",
    "timescaledb": "timescaledb_query",
}


def normalize_sql(value):
    return re.sub(r"\s+", " ", value).strip()


def time_ns(value):
    if isinstance(value, str) and re.fullmatch(r"-?\d+(?:\.\d+)?", value.strip()):
        value = float(value) if "." in value else int(value)
    if isinstance(value, (int, float)):
        magnitude = abs(value)
        if magnitude >= 1e17:
            return int(value)
        if magnitude >= 1e14:
            return int(value * 1_000)
        if magnitude >= 1e11:
            return int(value * 1_000_000)
        return int(value * 1_000_000_000)
    text = str(value).strip().replace("Z", "+00:00")
    parsed = datetime.fromisoformat(text)
    if parsed.tzinfo is None:
        parsed = parsed.replace(tzinfo=timezone.utc)
    return int(parsed.timestamp() * 1_000_000_000)


def tagged_json_objects(text):
    objects = []
    current_id = None
    payload_lines = []
    brace_depth = 0
    in_string = False
    escaped = False

    def finish():
        nonlocal current_id, payload_lines, brace_depth, in_string, escaped
        if payload_lines:
            obj = json.loads("\n".join(payload_lines))
            objects.append((current_id, obj))
        current_id, payload_lines = None, []
        brace_depth, in_string, escaped = 0, False, False

    def add_payload(payload):
        nonlocal brace_depth, in_string, escaped
        payload_lines.append(payload)
        for char in payload:
            if in_string:
                if escaped:
                    escaped = False
                elif char == "\\":
                    escaped = True
                elif char == '"':
                    in_string = False
            elif char == '"':
                in_string = True
            elif char == "{":
                brace_depth += 1
            elif char == "}":
                brace_depth -= 1

    for line in text.splitlines():
        match = re.match(r"^ID\s+(\d+):\s?(.*)$", line)
        if match:
            query_id, payload = int(match.group(1)), match.group(2)
            if not payload_lines and not payload.lstrip().startswith("{"):
                continue
            if not payload_lines:
                current_id = query_id
            elif current_id is None:
                current_id = query_id
            elif query_id != current_id and brace_depth > 0:
                raise ValueError("interleaved TSBS response bodies cannot be paired safely")
            add_payload(payload)
            if payload_lines and brace_depth == 0:
                finish()
        elif not payload_lines and line.strip() == "{":
            add_payload("{")
        elif payload_lines:
            add_payload(line)
            if brace_depth == 0:
                finish()
    finish()
    return objects


def untagged_json_objects(text):
    decoder = json.JSONDecoder()
    objects = []
    position = 0
    while position < len(text):
        while position < len(text) and text[position].isspace():
            position += 1
        if position == len(text):
            break
        if text[position] != "{":
            next_object = text.find("{", position)
            if next_object < 0:
                break
            position = next_object
        obj, position = decoder.raw_decode(text, position)
        objects.append((None, obj))
    return objects


def result_buckets(obj, engine):
    if engine == "timescaledb":
        rows = obj.get("results")
        if rows is None:
            raise ValueError("TimescaleDB response has no results array")
        return {
            time_ns(row["minute"]): float(row["max_usage_user"])
            for row in rows if row.get("max_usage_user") is not None
        }

    response = obj.get("response", obj)
    if isinstance(response, dict) and response.get("error"):
        raise ValueError(f"server response error: {response['error']}")
    if engine == "questdb":
        columns = [column["name"].lower() for column in response["columns"]]
        time_index = next(i for i, name in enumerate(columns) if name in ("timestamp", "time"))
        value_index = next(i for i, name in enumerate(columns) if "max" in name)
        return {
            time_ns(row[time_index]): float(row[value_index])
            for row in response["dataset"] if row[value_index] is not None
        }
    if engine == "influxdb3_core":
        result = {}
        for query_result in response.get("results", []):
            if query_result.get("error"):
                raise ValueError(f"server response error: {query_result['error']}")
            for series in query_result.get("series", []):
                columns = [name.lower() for name in series["columns"]]
                time_index = next(i for i, name in enumerate(columns) if name in ("time", "timestamp"))
                value_index = next(i for i, name in enumerate(columns) if "max" in name)
                for row in series.get("values", []):
                    if row[value_index] is None:
                        continue
                    bucket, value = time_ns(row[time_index]), float(row[value_index])
                    result[bucket] = max(result.get(bucket, -math.inf), value)
        return result
    raise ValueError(f"unsupported response engine: {engine}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", choices=tuple(SQL_FIELDS), required=True)
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--responses", required=True)
    parser.add_argument("--results", required=True)
    parser.add_argument("--report", required=True)
    args = parser.parse_args()

    manifest = [json.loads(line) for line in Path(args.manifest).read_text().splitlines() if line.strip()]
    if not manifest:
        raise ValueError("query manifest is empty")
    sql_field = SQL_FIELDS[args.engine]
    by_sql = defaultdict(deque)
    for query in manifest:
        by_sql[normalize_sql(query[sql_field])].append(query["index"])

    response_text = Path(args.responses).read_text(encoding="utf-8")
    objects = tagged_json_objects(response_text)
    if not objects:
        objects = untagged_json_objects(response_text)
    actual = {}
    duplicates = []
    for query_id, obj in objects:
        if query_id is None:
            query = obj.get("query")
            if not query:
                raise ValueError("untagged TSBS response does not include its query SQL")
            key = normalize_sql(query)
            if not by_sql[key]:
                raise ValueError("response SQL is not present in the query manifest")
            query_id = by_sql[key].popleft()
        if query_id < 0 or query_id >= len(manifest):
            raise ValueError(f"response query ID outside manifest: {query_id}")
        if query_id in actual:
            duplicates.append(query_id)
        actual[query_id] = result_buckets(obj, args.engine)

    missing = sorted(set(range(len(manifest))) - set(actual))
    if missing or duplicates:
        raise ValueError(f"response coverage incomplete: missing={len(missing)} duplicates={len(duplicates)}")

    with open(args.results, "w", newline="", encoding="utf-8") as output:
        writer = csv.writer(output)
        writer.writerow(("query_index", "bucket_start_ns", "max_value"))
        for query_id in sorted(actual):
            for bucket, value in sorted(actual[query_id].items()):
                writer.writerow((query_id, bucket, format(value, ".17g")))

    report = {
        "engine": args.engine,
        "manifest_queries": len(manifest),
        "response_queries": len(actual),
        "result_rows": sum(len(rows) for rows in actual.values()),
        "missing_query_ids": missing,
        "duplicate_query_ids": duplicates,
        "passed": not missing and not duplicates,
        "normalized_results": str(Path(args.results).resolve()),
    }
    Path(args.report).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
