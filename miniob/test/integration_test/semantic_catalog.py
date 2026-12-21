"""Native SQL/catalog/binder/restart contract checks; deterministic local provider only.

Run on Linux: python3 semantic_catalog.py /absolute/path/to/observer
"""
import argparse
import tempfile
from pathlib import Path

from key_constraints import server
from semantic_predicate import expect, provider
from shop_import_regression import mysql_server


def create(version=1, state="draft", rule="物流慢"):
    return (f"create semantic delivery_delay version {version} as '{rule}' "
            f"positive '等了一周' negative '按时到达但包装破损' {state};")


def check_mysql_errors(binary, config):
    with tempfile.TemporaryDirectory(prefix="miniob-catalog-mysql-") as tmp:
        directory = Path(tmp)
        query = "select id from comments where semantic_match(note,'@delivery_delay:1');"
        with mysql_server(binary, directory, config) as sql:
            expect(sql, "create table comments(id int,note text);", "SUCCESS")
            expect(sql, create(), "SUCCESS")
            for statement, code in [
                (create(), "SEMANTIC_DEFINITION_EXISTS"),
                (query, "SEMANTIC_DEFINITION_UNPUBLISHED"),
                (query.replace(":1", ""), "SEMANTIC_VERSION_REQUIRED"),
                (query.replace(":1", ":99"), "SEMANTIC_DEFINITION_NOT_FOUND"),
            ]:
                expect(sql, statement, "FAILURE > " + code)
        files = list(directory.rglob("semantic_definitions.json"))
        assert len(files) == 1, files
        files[0].write_text("{invalid", encoding="utf-8")
        with mysql_server(binary, directory, config) as sql:
            expect(sql, "show semantic definitions;", "FAILURE > SEMANTIC_CATALOG_CORRUPT")
        print("PASS MySQL error packets preserve all five catalog RC names")


def run(binary):
    config = Path(__file__).resolve().parents[2] / "etc/observer.ini"
    with tempfile.TemporaryDirectory(prefix="miniob-catalog-") as tmp, provider() as model:
        directory = Path(tmp)
        query = "select id from comments where semantic_match(note,'@delivery_delay:1') order by id;"
        with server(binary, directory, config) as sql:
            expect(sql, "create table comments(id int,note text);", "SUCCESS")
            expect(sql, "insert into comments values(1,'慢');", "SUCCESS")
            expect(sql, "insert into comments values(2,'准时');", "SUCCESS")
            assert sql(create(version=4294967297)).startswith("SQL_SYNTAX > ")
            expect(sql, create(), "SUCCESS")
            expect(sql, create(), "SEMANTIC_DEFINITION_EXISTS")
            expect(sql, query, "SEMANTIC_DEFINITION_UNPUBLISHED")
            expect(sql, query.replace(":1", ""), "SEMANTIC_VERSION_REQUIRED")
            expect(sql, query.replace(":1", ":99"), "SEMANTIC_DEFINITION_NOT_FOUND")
            expect(sql, "explain " + query, "SEMANTIC_DEFINITION_UNPUBLISHED")
            assert not model.calls and not model.model_requests, (model.calls, model.model_requests)
            expect(sql, "alter semantic delivery_delay version 1 published;", "SUCCESS")
            listing = sql("show semantic definitions;")
            assert "delivery_delay | 1 | published" in listing and "@delivery_delay:1" in listing, listing
            plan = sql("explain " + query)
            assert "@delivery_delay:1" in plan, plan
            expect(sql, query, "id\n1")
            assert model.calls[-1]["rule"].startswith("[Predicate @delivery_delay:1]"), model.calls
            assert "Negative example: 按时到达但包装破损" in model.calls[-1]["rule"]
            calls = len(model.calls)
            expect(sql, query, "id\n1")
            assert len(model.calls) == calls, "same version did not reuse cached verdicts"
            # Same body with a new explicit version must have a distinct cache identity.
            expect(sql, create(version=2, state="published"), "SUCCESS")
            expect(sql, query.replace(":1", ":2"), "id\n1")
            assert len(model.calls) > calls, "versions shared a verdict cache entry"
            expect(sql, "create database unrelated;", "SUCCESS")
            expect(sql, "use unrelated;", "SUCCESS")
            assert "delivery_delay" not in sql("show semantic definitions;")
            expect(sql, "use sys;", "SUCCESS")
        print("PASS SQL creation, immutable versions, binder rejection, plan identity, model contract, cache isolation, DB isolation")
        with server(binary, directory, config) as sql:
            listing = sql("show semantic definitions;")
            assert "delivery_delay | 1 | published" in listing and "delivery_delay | 2 | published" in listing, listing
            expect(sql, query, "id\n1")
            expect(sql, create(), "SEMANTIC_DEFINITION_EXISTS")
        print("PASS catalog survives observer restart")
        files = list(directory.rglob("semantic_definitions.json"))
        assert len(files) == 1, files
        files[0].write_text("{invalid", encoding="utf-8")
        with server(binary, directory, config) as sql:
            expect(sql, "show semantic definitions;", "SEMANTIC_CATALOG_CORRUPT")
            expect(sql, query, "SEMANTIC_CATALOG_CORRUPT")
            expect(sql, create(version=3), "SEMANTIC_CATALOG_CORRUPT")
        assert files[0].read_text(encoding="utf-8") == "{invalid"
        print("PASS corrupt catalog rejects binding and writes without replacing evidence")
    check_mysql_errors(binary, config)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    run(parser.parse_args().binary.resolve())
