"""Check semantic SQL contracts against a private observer and deterministic HTTP provider.

Run: python3 semantic_contract.py /absolute/path/to/observer
All data, sockets and provider responses are local; no API key or paid model is used.
"""
import argparse
import contextlib
import json
import os
import tempfile
import time
from pathlib import Path
from unittest.mock import patch

from key_constraints import server
from semantic_predicate import Classifier, expect, has_stats, provider


FAULT_MODES = (
    "truncated", "output_budget", "bad_id", "bool_string", "identity_change", "overcharge",
    "usage_mismatch", "duplicate_json", "missing_length", "chunked", "oversize", "timeout",
)


class FaultClassifier(Classifier):
    """Accept the first batch of each rule, then inject that rule's transport/contract fault."""

    def do_POST(self):
        assert self.path == "/semantic/v1/classify"
        batch = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        assert batch["identity"] == self.server.identity
        # A 40-token statement budget excludes widths 4 and 16 in the cost model.
        assert len(batch["rows"]) == 1, batch
        self.server.calls.append(batch)
        mode = batch["rule"]
        self.server.mode_calls[mode] = self.server.mode_calls.get(mode, 0) + 1
        result = {
            "identity": self.server.identity,
            "verdicts": [{"id": row["id"], "matched": True} for row in batch["rows"]],
            "usage": {"input_tokens": 9, "output_tokens": 1},
            "charged_output_tokens": 1,
        }
        if mode not in FAULT_MODES or self.server.mode_calls[mode] == 1:
            self.reply(result)
            return

        status = 200
        if mode == "output_budget":
            status, result = 422, {"error": "output_budget_exhausted"}
        elif mode == "bad_id":
            result["verdicts"][0]["id"] = 999
        elif mode == "bool_string":
            result["verdicts"][0]["matched"] = "true"
        elif mode == "identity_change":
            result["identity"] = "b" * 64
        elif mode == "overcharge":
            result["charged_output_tokens"] = batch["max_output_tokens"] + 1
        elif mode == "usage_mismatch":
            result["usage"]["output_tokens"] = 2
        elif mode == "timeout":
            time.sleep(1)  # Observer's configured request deadline is 500 ms.
            self.close_connection = True
            return

        encoded = json.dumps(result).encode()
        if mode == "duplicate_json":
            encoded = encoded[:-1] + b',"identity":"' + self.server.identity.encode() + b'"}'
        if mode == "oversize":
            encoded += b" " * 17000
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        if mode != "missing_length":
            length = len(encoded) + (5 if mode == "truncated" else 0)
            self.send_header("Content-Length", str(length))
        if mode == "chunked":
            self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        try:
            self.wfile.write(encoded)
        except (BrokenPipeError, ConnectionResetError):
            pass  # The bounded C++ reader may close before the oversized body finishes.
        self.close_connection = True


@contextlib.contextmanager
def fixture(binary, handler=Classifier):
    config = Path(__file__).resolve().parents[2] / "etc/observer.ini"
    with tempfile.TemporaryDirectory(prefix="miniob-semantic-contract-") as tmp, provider(handler) as service:
        with server(binary, Path(tmp), config) as sql:
            yield sql, service


def check_protocol_faults(binary):
    with patch.dict(os.environ, {"MINIOB_SEMANTIC_TIMEOUT_MS": "500"}), fixture(binary, FaultClassifier) as (sql, service):
        service.mode_calls = {}
        expect(sql, "create table faults(id int,note text);", "SUCCESS")
        for i in range(1, 4):
            expect(sql, f"insert into faults values({i},'慢{i}');", "SUCCESS")
        expect(sql, "set semantic_budget_tokens=40;", "SUCCESS")
        for mode in FAULT_MODES:
            failed = sql(f"select id from faults where semantic_match(note,'{mode}');")
            exhausted = mode == "output_budget"
            expected = "SEMANTIC_BUDGET_EXCEEDED" if exhausted else "SEMANTIC_PROVIDER_ERROR"
            assert failed.startswith(expected + " > ") and "\n" not in failed, (mode, failed)
            assert service.mode_calls[mode] == 2, (mode, service.mode_calls)
            # First batch emitted a match internally; the second batch's reserved cap
            # remains charged. No partial result may reach the plain-protocol client.
            has_stats(sql, candidates=2, matched=1, provider_rows=2, provider_calls=2,
                      charged_output_tokens=40, usage_known=0, input_tokens=9, output_tokens=1,
                      status="budget_exceeded" if exhausted else "provider_error")
            expect(sql, "select id from faults order by id;", "id\n1\n2\n3")
            print(f"PASS protocol/{mode}: prior rows discarded, cap charged, connection reusable")
        expect(sql, "select id from faults where semantic_match(note,'recovery');", "id\n1\n2\n3")
        has_stats(sql, status="ok", provider_calls=3, matched=3, usage_known=1, charged_output_tokens=3)
    return len(FAULT_MODES)


def check_cache_scope(binary):
    with fixture(binary) as (sql, service):
        expect(sql, "create table scope_a(id int,note text,note2 text);", "SUCCESS")
        expect(sql, "create table scope_b(id int,note text);", "SUCCESS")
        expect(sql, "insert into scope_a values(1,'慢A','慢A');", "SUCCESS")
        expect(sql, "insert into scope_b values(1,'慢A');", "SUCCESS")
        query = "select id from scope_a where semantic_match(note,'scope');"
        expect(sql, query, "id\n1")
        has_stats(sql, provider_calls=1, cache_hits=0)

        expect(sql, "select a.id from scope_a as a where semantic_match(a.note,'scope');", "id\n1")
        has_stats(sql, provider_calls=0, cache_hits=1)
        print("PASS cache/alias: table aliases preserve the same content namespace")

        expect(sql, "select id from scope_b where semantic_match(note,'scope');", "id\n1")
        has_stats(sql, provider_calls=1, cache_hits=0)
        print("PASS cache/table: identical text in another table is classified separately")

        expect(sql, "select id from scope_a where semantic_match(note2,'scope');", "id\n1")
        has_stats(sql, provider_calls=1, cache_hits=0)
        print("PASS cache/column: identical text in another column is classified separately")

        expect(sql, "update scope_a set note='准时' where id=1;", "SUCCESS")
        expect(sql, query, "id")
        has_stats(sql, provider_calls=1, matched=0, cache_hits=0)
        print("PASS cache/update: changed content cannot reuse the old matching verdict")

        calls_before = len(service.calls)
        expect(sql, "set semantic_budget_tokens=0;", "SUCCESS")
        expect(sql, query, "id")
        has_stats(sql, provider_calls=0, matched=0, cache_hits=1, charged_output_tokens=0)
        assert len(service.calls) == calls_before
        expect(sql, "set semantic_budget_tokens=1024;", "SUCCESS")
        print("PASS cache/negative: a cached false verdict works with zero output budget")

        expect(sql, "delete from scope_a;", "SUCCESS")
        expect(sql, "insert into scope_a values(2,'慢A','慢A');", "SUCCESS")
        expect(sql, query, "id\n2")
        has_stats(sql, provider_calls=0, cache_hits=1)
        print("PASS cache/reinsert: a reused verdict returns the new row, not the deleted row")

        expect(sql, "drop table scope_a;", "SUCCESS")
        expect(sql, "create table scope_a(id int,note text);", "SUCCESS")
        expect(sql, "insert into scope_a values(3,'慢A');", "SUCCESS")
        expect(sql, query, "id\n3")
        has_stats(sql, provider_calls=0, cache_hits=1)
        print("PASS cache/recreate: same-name recreation reuses only identical-content verdicts")

        expect(sql, "create database semantic_scope;", "SUCCESS")
        expect(sql, "use semantic_scope;", "SUCCESS")
        expect(sql, "create table scope_a(id int,note text);", "SUCCESS")
        expect(sql, "insert into scope_a values(4,'慢A');", "SUCCESS")
        expect(sql, query, "id\n4")
        has_stats(sql, provider_calls=1, cache_hits=0)
        print("PASS cache/database: identical names and text in another database are isolated")
    return 8


def check_aggregation_and_scope(binary):
    with fixture(binary) as (sql, service):
        expect(sql, "create table grp(id int,city char(10),note text null);", "SUCCESS")
        rows = [(1, "A", "'慢1'"), (2, "A", "'准时'"), (3, "A", "'慢3'"),
                (4, "B", "'慢4'"), (5, "C", "null")]
        for ident, city, text in rows:
            expect(sql, f"insert into grp values({ident},'{city}',{text});", "SUCCESS")

        expect(sql, "select g.city as city_name,count(*) as n from grp as g "
               "where semantic_match(g.note,'group') group by g.city having n>0 "
               "order by n desc,city_name limit 1;", "city_name | n\nA | 2")
        has_stats(sql, provider_rows=4, candidates=5, matched=3, null_rows=1)
        print("PASS aggregate/aliases: GROUP BY, HAVING and ORDER BY precede the final LIMIT")

        expect(sql, "select count(*) as n from grp where semantic_match(note,'group');", "n\n3")
        has_stats(sql, provider_calls=0, cache_hits=4, matched=3)
        print("PASS aggregate/count: scalar COUNT consumes all matching rows")

        calls_before, models_before = len(service.calls), service.model_requests
        expect(sql, "select count(*) as n from grp where id>100 and semantic_match(note,'group');", "n\n0")
        has_stats(sql, provider_calls=0, candidates=0, model="")
        assert len(service.calls) == calls_before and service.model_requests == models_before
        print("PASS aggregate/empty: an empty SQL candidate set produces COUNT 0 without a provider request")

        expect(sql, "select count(*) as n from grp where semantic_match(note,'group') and id=2;", "n\n0")
        has_stats(sql, provider_calls=0, cache_hits=1, matched=0)
        print("PASS aggregate/no_match: a fully rejected candidate set produces COUNT 0")

        unsupported = {
            "or": "select id from grp where semantic_match(note,'scope') or id=1;",
            "nested_or": "select id from grp where id=1 and (semantic_match(note,'scope') or id=2);",
            "subquery": "select id from grp where exists(select id from grp g where semantic_match(g.note,'scope'));",
            "join": "select g.id from grp g,grp h where semantic_match(g.note,'scope');",
            "ctas": "create table copy as select id from grp where semantic_match(note,'scope');",
            "view": "create view v as select id from grp where semantic_match(note,'scope');",
            "update": "update grp set city='X' where semantic_match(note,'scope');",
        }
        calls_before, models_before = len(service.calls), service.model_requests
        for name, query in unsupported.items():
            result = sql(query)
            assert result.split(" > ", 1)[0] in {"FAILURE", "UNSUPPORTED"}, (query, result)
            assert len(service.calls) == calls_before and service.model_requests == models_before
            print(f"PASS scope/{name}: rejected before requesting the provider")
    return 4 + len(unsupported)


def run(binary):
    count = sum(check(binary) for check in (
        check_protocol_faults, check_cache_scope, check_aggregation_and_scope,
    ))
    print(f"PASS {count} semantic contracts (12 protocol faults, 8 cache boundaries, 4 aggregate cases, 7 scope rejections)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("observer", type=Path)
    run(parser.parse_args().observer.resolve())
