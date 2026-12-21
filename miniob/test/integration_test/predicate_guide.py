"""Run every published tutorial SQL script on the real observer, without cloud calls.

The local deterministic provider returns the teaching fixture's labels. SQLite is
an independent reference for the ordinary filters/aggregates and selected rows;
this is a SQL/execution contract test, not an LLM accuracy experiment.
"""
import argparse
import hashlib
import json
import re
import sqlite3
import tempfile
from pathlib import Path

from key_constraints import server
from semantic_predicate import Classifier, provider, stats


ROOT = Path(__file__).resolve().parents[2]
STUDIO = ROOT.parent / "miniob-studio"
SAMPLE = json.loads((STUDIO / "shared/fulfillment-case.json").read_text(encoding="utf-8"))
LABELS = {row["comment"]: row["delayComplaint"] for row in SAMPLE["orders"]}


class TeachingClassifier(Classifier):
    def do_POST(self):
        payload = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        assert self.path == "/semantic/v1/classify"
        assert payload["identity"] == self.server.identity
        rows = payload["rows"]
        assert 0 < len(rows) <= 16
        assert all(row["text"] in LABELS for row in rows), "Tutorial sent text outside its disclosed fixture"
        self.server.calls.append(payload)
        charge = min(payload["max_output_tokens"], 4 * len(rows) + 2)
        self.reply({"identity": self.server.identity,
                    "verdicts": [{"id": row["id"], "matched": LABELS[row["text"]]} for row in reversed(rows)],
                    "charged_output_tokens": charge,
                    "usage": {"input_tokens": len(rows) * 20, "output_tokens": charge}})


def statements(script):
    """MiniOB quote delimiters have no escape syntax; strip SQL comments outside literals."""
    tokens = re.compile(r"'[^']*'|\"[^\"]*\"|--[^\n]*|/\*[\s\S]*?\*/|;|[^'\";/\-]+|.")
    pending = []
    for match in tokens.finditer(script):
        token = match.group()
        if token.startswith("--") or token.startswith("/*"):
            pending.append("\n")
        elif token == ";":
            sql = "".join(pending).strip()
            if sql:
                yield sql + ";"
            pending = []
        else:
            pending.append(token)
    if "".join(pending).strip():
        yield "".join(pending).strip()


def reference_db():
    db = sqlite3.connect(":memory:")
    db.execute("CREATE TABLE studio_fulfillment_reviews(order_id TEXT PRIMARY KEY,city TEXT,amount_cents INTEGER,review_text TEXT)")
    db.executemany("INSERT INTO studio_fulfillment_reviews VALUES(?,?,?,?)",
                   [(r["id"], r["city"], r["amountCents"], r["comment"]) for r in SAMPLE["orders"]])
    db.create_function("SEMANTIC_MATCH", 2, lambda text, rule: int(LABELS[text]))
    return db


def run(binary, output):
    guide = json.loads((STUDIO / "shared/predicate-guide-data.json").read_text(encoding="utf-8"))
    setup = guide["setupSql"]
    config = ROOT / "etc/observer.ini"
    result = {"provenance": "Real MiniOB per-example private process; local deterministic fixture classifier, no cloud calls; SQLite SELECT reference.",
              "binarySha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "examples": []}
    with tempfile.TemporaryDirectory(prefix="miniob-guide-") as temporary, provider(TeachingClassifier) as model:
        for index, example in enumerate(guide["examples"]):
            directory = Path(temporary) / str(index)
            directory.mkdir()
            before = len(model.calls)
            before_identity = model.model_requests
            record = {"id": example["id"], "title": example["title"], "statements": []}
            expected = example.get("expected", {})
            expected_error = expected.get("errorCode")
            error_seen = False
            with server(binary, directory, config) as sql, reference_db() as reference:
                for statement in statements(setup):
                    reply = sql(statement)
                    assert reply == "SUCCESS", (example["id"], "setup", statement, reply)
                for statement in statements(example["sql"]):
                    reply = sql(statement)
                    record["statements"].append({"sql": statement, "result": reply})
                    code = reply.split(" > ", 1)[0].split("\n", 1)[0]
                    fallback = expected.get("plainProtocolFallback")
                    if expected_error and (code == expected_error or (fallback and code == fallback)):
                        error_seen = True
                        break  # Match the workbench's stop-on-error script behavior.
                    assert code != "FAILURE" and not re.fullmatch(r"(?:SQL_SYNTAX|UNSUPPORTED|SEMANTIC_[A-Z_]+|SCHEMA_[A-Z_]+)", code), (example["id"], statement, reply)
                    if re.match(r"SELECT\b", statement, re.I):
                        expected_rows = [["NULL" if value is None else str(value) for value in row] for row in reference.execute(statement)]
                        actual_rows = [line.split(" | ") for line in reply.splitlines()[1:]]
                        assert actual_rows == expected_rows, (example["id"], statement, actual_rows, expected_rows)
                    if re.match(r"EXPLAIN\b", statement, re.I):
                        assert "optimizer=cascades_semantic" in reply and "candidate_costs=" in reply, reply
                assert error_seen == bool(expected_error), (example["id"], expected_error, error_seen)
                record["stats"] = stats(sql)
                if example["id"] == "warm-zero-budget":
                    assert record["stats"]["provider_calls"] == "0" and int(record["stats"]["cache_hits"]) > 0
                if example["id"] in {"explain-only", "limit-zero"}:
                    assert model.model_requests == before_identity, "No-model example contacted model namespace"
            record["providerCalls"] = len(model.calls) - before
            if example["modelUse"]["mode"] == "none":
                assert record["providerCalls"] == 0, example["id"]
            record["status"] = "PASS"
            result["examples"].append(record)
            print(f"PASS {example['id']}: {len(record['statements'])} statements, {record['providerCalls']} local classifier calls", flush=True)
    result["passed"] = len(result["examples"])
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"PASS all {result['passed']} tutorial examples against real MiniOB", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    run(args.binary.resolve(), args.output.resolve())
