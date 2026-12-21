"""Exercise CLEAR DATABASE in a private observer. No existing server or data is used."""
import argparse
import socket
import tempfile
from pathlib import Path

from key_constraints import server
from semantic_predicate import expect


def second_session(client, statement):
    """Use a separate plain-protocol connection to the same temporary database."""
    client.sendall(statement.encode() + b"\0")
    response = bytearray()
    while not response.endswith(b"\0"):
        part = client.recv(4096)
        if not part:
            raise EOFError("observer closed the second connection")
        response.extend(part)
    return response[:-1].decode().strip()


def check_isolation(sql):
    expect(sql, "show databases;", "Database\narchive\npractice\nsys")
    expect(sql, "use sys;", "SUCCESS")
    expect(sql, "select id from sentinel;", "id\n71")
    expect(sql, "use archive;", "SUCCESS")
    expect(sql, "select id from child;", "id\n99")
    expect(sql, "use practice;", "SUCCESS")
    expect(sql, "show tables;", "Tables_in_practice")


def run(binary):
    config = Path(__file__).resolve().parents[2] / "etc/observer.ini"
    objects = [
        "create table parent (id int, primary key(id));",
        "create table child (id int, pid int, primary key(id), foreign key(pid) references parent(id));",
        "create index idx_pid on child(pid);",
        "create view child_ids as select id from child;",
    ]
    with tempfile.TemporaryDirectory(prefix="miniob-clear-") as tmp:
        directory = Path(tmp)
        with server(binary, directory, config) as sql:
            expect(sql, "create table sentinel (id int);", "SUCCESS")
            expect(sql, "insert into sentinel values(71);", "SUCCESS")
            expect(sql, "clear database;", "UNSUPPORTED > Cannot clear the system database")
            expect(sql, "select id from sentinel;", "id\n71")
            print("PASS system database rejects CLEAR and retains its sentinel")

            for statement in [
                "create database archive;", "use archive;", "create table child (id int);",
                "insert into child values(99);", "create database practice;", "use practice;",
                *objects, "insert into parent values(2);", "insert into child values(3,2);",
            ]:
                expect(sql, statement, "SUCCESS")
            expect(sql, "select id from child_ids;", "id\n3")
            expect(sql, "begin;", "SUCCESS")
            expect(sql, "clear database;", "UNSUPPORTED > End the transaction before clearing the database")
            expect(sql, "rollback;", "SUCCESS")
            expect(sql, "select id from child;", "id\n3")
            print("PASS an open transaction prevents CLEAR without removing data")

            with socket.socket(socket.AF_UNIX) as client:
                client.settimeout(10)
                client.connect(str(directory / "miniob.sock"))

                def other(statement):
                    return second_session(client, statement)

                expect(other, "use practice;", "SUCCESS")
                expect(sql, "clear database;", "LOCKED_CONCURRENCY_CONFLICT > Another session is using this database")
                expect(other, "select id from child;", "id\n3")
                # Switch explicitly so the check does not race session teardown.
                expect(other, "use archive;", "SUCCESS")
                expect(sql, "clear database;", "SUCCESS")
                expect(other, "select id from child;", "id\n99")
            print("PASS a second session blocks CLEAR only while using the target database")
            expect(sql, "show tables;", "Tables_in_practice")
            expect(sql, "clear database;", "SUCCESS")
            check_isolation(sql)
            print("PASS tables, foreign keys, index and view cleared; database and unrelated rows retained")

        with server(binary, directory, config) as sql:
            check_isolation(sql)
            # Reuse the same names to detect orphaned index, table or view files.
            for statement in objects:
                expect(sql, statement, "SUCCESS")
            expect(sql, "select id from child_ids;", "id")
            expect(sql, "insert into parent values(4);", "SUCCESS")
            expect(sql, "insert into child values(5,4);", "SUCCESS")
            expect(sql, "select id from child where pid=4;", "id\n5")
            print("PASS clean restart preserves isolation and allows recreation under the same names")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("observer", type=Path)
    run(parser.parse_args().observer.resolve())
