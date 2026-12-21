"""Exercise MiniOB's real SQL iterator and plain protocol with a private deterministic HTTP provider."""
import argparse
import contextlib
import json
import os
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

from key_constraints import server


class Classifier(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, body):
        encoded = json.dumps(body).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(encoded)))
        self.end_headers()
        self.wfile.write(encoded)

    def do_GET(self):
        assert self.path == "/semantic/v1/model"
        self.server.model_requests += 1
        self.reply({"identity": self.server.identity})

    def do_POST(self):
        assert self.path == "/semantic/v1/classify"
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        assert body["identity"] == self.server.identity
        rows = body["rows"]
        assert 0 < len(rows) <= 16 and len({r["id"] for r in rows}) == len(rows)
        self.server.calls.append(body)
        verdicts = [{"id": row["id"], "matched": "慢" in row["text"]} for row in reversed(rows)]
        if body["rule"] == "malformed":
            verdicts.pop()
        charge = min(8, body["max_output_tokens"])
        usage = {"input_tokens": len(rows) * 9, "output_tokens": charge}
        if body["rule"] == "unknown usage":
            charge = body["max_output_tokens"]
            usage = None
        self.reply({"identity": self.server.identity, "verdicts": verdicts,
                    "charged_output_tokens": charge, "usage": usage})


@contextlib.contextmanager
def provider(handler=Classifier):
    with ThreadingHTTPServer(("127.0.0.1", 0), handler) as service:
        service.identity = "a" * 64
        service.calls = []
        service.model_requests = 0
        worker = threading.Thread(target=service.serve_forever, daemon=True)
        worker.start()
        try:
            with patch.dict(os.environ, {
                "MINIOB_SEMANTIC_PORT": str(service.server_port),
                "MINI_OB_SEMANTIC_ROW_BUDGET": "32",
                "MINI_OB_SEMANTIC_CALL_BUDGET": "16",
            }):
                yield service
        finally:
            service.shutdown()
            worker.join()


def stats(sql):
    lines = sql("show semantic stats;").splitlines()
    assert len(lines) == 2, lines
    return dict(zip(lines[0].split(" | "), lines[1].split(" | "), strict=True))


def has_stats(sql, **expected):
    observed = stats(sql)
    for key, value in expected.items():
        assert observed[key] == str(value), (key, value, observed)


def expect(sql, statement, expected):
    result = sql(statement)
    assert result == expected, (statement, result, expected)


def run(binary):
    config = Path(__file__).resolve().parents[2] / "etc/observer.ini"
    with tempfile.TemporaryDirectory(prefix="miniob-semantic-") as tmp, provider() as service:
        with server(binary, Path(tmp), config) as sql:
            expect(sql, "create table semantic_match (semantic_match char(10));", "SUCCESS")
            expect(sql, "insert into semantic_match values('ok');", "SUCCESS")
            expect(sql, "select semantic_match from semantic_match where semantic_match='ok';", "semantic_match\nok")
            invalid = sql("select semantic_match from semantic_match where unknown_fn(semantic_match,'rule');")
            assert invalid.startswith("SQL_SYNTAX > ") and "Unknown two-argument predicate" in invalid, invalid
            expect(sql, "create table comments (id int, amount int null, note text null);", "SUCCESS")
            rows = ["1, 500, '慢但排除'", "2, 501, '非常慢'", "3, 502, '非常慢'", "4, 503, '准时'",
                    "5, 504, null", "6, null, '慢但金额为空'"]
            for row in rows:
                expect(sql, f"insert into comments values({row});", "SUCCESS")
            has_stats(sql, status="idle")
            cases = {">": [2, 3, 4, 5], ">=": [1, 2, 3, 4, 5], "<": [], "<=": [1]}
            def check_ranges(indexed):
                for operator, ids in cases.items():
                    reverse = {">": "<", ">=": "<=", "<": ">", "<=": ">="}[operator]
                    for predicate in [f"amount {operator} 500", f"500 {reverse} amount"]:
                        query = f"select id from comments where {predicate} order by id;"
                        plan = sql("explain " + query)
                        assert ("INDEX_SCAN" in plan) == indexed, (query, plan)
                        expect(sql, query, "\n".join(["id"] + [str(i) for i in ids]))
            check_ranges(False)
            expect(sql, "create index by_amount on comments(amount);", "SUCCESS")
            check_ranges(True)

            match = "semantic_match(c.note, '物流慢')"
            prefix = "select id from comments as c where "
            sql_first = prefix + "c.amount > 500 and " + match + " order by id;"
            semantic_first = prefix + match + " and 500 < c.amount order by id;"
            for query in [semantic_first, sql_first]:
                plan = sql("explain " + query)
                assert "SemanticFilter" in plan and "INDEX_SCAN" in plan and "by_amount" in plan, plan
                assert "output_tokens_est" in plan and "candidate_costs" in plan, plan
                assert "optimizer=cascades_semantic" in plan, plan
            assert service.model_requests == 0 and service.calls == []
            expect(sql, semantic_first, "id\n2\n3")
            has_stats(sql, status="ok", candidates=4, matched=2, null_rows=1, provider_calls=1,
                      provider_rows=2, dedup_hits=1, cache_hits=0, usage_known=1, input_tokens=18,
                      charged_output_tokens=8, tokens=26)
            assert sorted(r["text"] for r in service.calls[-1]["rows"]) == ["准时", "非常慢"]
            expect(sql, "set semantic_budget_tokens=0;", "SUCCESS")
            expect(sql, sql_first, "id\n2\n3")
            has_stats(sql, cache_hits=3, provider_calls=0, charged_output_tokens=0, token_budget=0)
            expect(sql, "update comments set note='变慢' where id=4;", "SUCCESS")
            failed = sql(sql_first)
            assert failed.startswith("SEMANTIC_BUDGET_EXCEEDED > ") and "\n" not in failed, failed
            has_stats(sql, status="budget_exceeded", provider_calls=0)

            expect(sql, "set semantic_budget_tokens=1024;", "SUCCESS")
            expect(sql, sql_first, "id\n2\n3\n4")
            has_stats(sql, cache_hits=2, provider_calls=1, provider_rows=1, matched=3)
            service.identity = "b" * 64
            expect(sql, sql_first, "id\n2\n3\n4")
            has_stats(sql, provider_rows=2, cache_hits=0, model=service.identity)
            expect(sql, prefix + "semantic_match(c.note, '另一条规则') and amount=501;", "id\n2")
            has_stats(sql, provider_rows=1, cache_hits=0)

            # A valid first batch may already have produced rows when the next misses exhaust a cap.
            expect(sql, "set semantic_budget_tokens=3;", "SUCCESS")
            failed = sql("select id from comments where semantic_match(note,'late budget failure');")
            assert failed.startswith("SEMANTIC_BUDGET_EXCEEDED > ") and "\n" not in failed, failed
            has_stats(sql, provider_calls=1, charged_output_tokens=3, status="budget_exceeded")
            expect(sql, "set semantic_budget_tokens=1024;", "SUCCESS")
            failed = sql("select id from comments where semantic_match(note,'malformed');")
            assert failed.startswith("SEMANTIC_PROVIDER_ERROR > ") and "\n" not in failed, failed
            has_stats(sql, status="provider_error", provider_calls=1, usage_known=0, charged_output_tokens=512)
            # Blocking aggregation opens its input before LIMIT sees a row. A zero LIMIT
            # must still skip classification and replace the preceding failed-query stats.
            expect(sql, "set semantic_budget_tokens=0;", "SUCCESS")
            calls_before = len(service.calls)
            models_before = service.model_requests
            zero_limit_cases = [
                ("select id from comments where semantic_match(note,'zero limit') limit 0;", "id"),
                ("select id from comments where semantic_match(note,'zero limit') order by id limit 0;", "id"),
                ("select count(*) as n from comments where semantic_match(note,'zero limit') limit 0;", "n"),
                ("select amount,count(*) as n from comments where semantic_match(note,'zero limit') "
                 "group by amount order by amount limit 0;", "amount | n"),
                ("select count(*) as n from comments where semantic_match(note,'zero limit') "
                 "having count(*)>0 limit 0;", "n"),
            ]
            for statement, header in zero_limit_cases:
                expect(sql, statement, header)
                has_stats(sql, status="ok", candidates=0, matched=0, provider_calls=0, provider_rows=0,
                          cache_hits=0, charged_output_tokens=0, token_budget=0, usage_known=1, model="")
                assert len(service.calls) == calls_before and service.model_requests == models_before
            expect(sql, "set semantic_budget_tokens=1024;", "SUCCESS")
            expect(sql, "select id from comments where semantic_match(note,'unknown usage') limit 1;", "id\n1")
            has_stats(sql, status="ok", candidates=1, provider_calls=1, usage_known=0, charged_output_tokens=512)
            expect(sql, "select id from comments where amount>999 and semantic_match(note,'never called');", "id")
            has_stats(sql, status="ok", candidates=0, provider_calls=0)
            count = len(service.calls)
            for statement in [
                "select id from comments where amount>0 or semantic_match(note,'unsupported');",
                "select id from comments where semantic_match(amount,'unsupported');",
                "select id from comments where semantic_match(note,'one') and semantic_match(note,'two');",
                "delete from comments where semantic_match(note,'unsupported');",
            ]:
                assert sql(statement).split(" > ", 1)[0] in {"FAILURE", "UNSUPPORTED", "SCHEMA_FIELD_TYPE_MISMATCH"}
            assert len(service.calls) == count
            expect(sql, "insert into comments values(7, 505, '新单慢');", "SUCCESS")
            expect(sql, sql_first, "id\n2\n3\n4\n7")
            has_stats(sql, cache_hits=3, provider_rows=1, candidates=5)
            expect(sql, "analyze table comments;", "SUCCESS")
            analyzed = sql("explain " + sql_first)
            assert "table_rows_est=7.0000[ANALYZE]" in analyzed, analyzed
            assert "feedback_source=execution" in analyzed and "candidates_est=5.0000" in analyzed, analyzed
            print("PASS range boundaries, reordered filters, EXPLAIN, LOBs, cache isolation, quotas and failure recovery")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("observer", type=Path)
    run(parser.parse_args().observer.resolve())
