"""Run against a fresh native observer using a private data directory and Unix socket."""
import argparse
import contextlib
import socket
import subprocess
import tempfile
import time
from pathlib import Path


@contextlib.contextmanager
def server(binary, directory, config):
    address = str(directory / "miniob.sock")
    with (directory / "server.log").open("ab") as log:
        process = subprocess.Popen([str(binary), "-s", address, "-f", str(config)],
                                   cwd=directory, stdout=log, stderr=log)
        try:
            for _ in range(200):
                if process.poll() is not None:
                    raise RuntimeError("observer exited during startup")
                try:
                    client = socket.socket(socket.AF_UNIX)
                    client.connect(address)
                    break
                except OSError:
                    client.close()
                    time.sleep(0.05)
            else:
                raise TimeoutError("observer did not accept a connection")
            with client:
                client.settimeout(10)

                def sql(statement):
                    client.sendall(statement.encode() + b"\0")
                    reply = bytearray()
                    while not reply.endswith(b"\0"):
                        part = client.recv(65536)
                        if not part:
                            raise EOFError("observer closed connection")
                        reply.extend(part)
                    return reply[:-1].decode().strip()

                yield sql
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=20)


def execute(sql, statement, expected=True):
    result = sql(statement)
    status = result.split(" > ", 1)[0]
    rejected = status in {"FAILURE", "FOREIGN_KEY_VIOLATION", "RECORD_DUPLICATE_KEY",
                          "SCHEMA_FIELD_TYPE_MISMATCH", "UNSUPPORTED"}
    if (expected and result != "SUCCESS") or (not expected and not rejected):
        raise AssertionError(f"{statement} => {result}")
    print(f"PASS {statement}")


def run(binary):
    config = Path(__file__).resolve().parents[2] / "etc/observer.ini"
    with tempfile.TemporaryDirectory(prefix="miniob-keys-") as tmp:
        directory = Path(tmp)
        with server(binary, directory, config) as sql:
            execute(sql, "create table parent (id int, label char(20), primary key(id));")
            execute(sql, "create table child (id int, pid int null, primary key(id), foreign key(pid) references parent(id));")
            execute(sql, "create table bad (pid int, foreign key(pid) references parent(label));", False)
            execute(sql, "create table bad (id int);")
            execute(sql, "insert into parent values(2,'unused');")
            execute(sql, "insert into parent values(1,'used');")
            execute(sql, "insert into parent values(1,'duplicate');", False)
            execute(sql, "insert into child values(1,77);", False)
            execute(sql, "insert into child values(1,1);")
            execute(sql, "insert into child values(2,null);")
            execute(sql, "update child set pid=77 where id=1;", False)
            execute(sql, "update parent set id=77 where id=1;", False)
            execute(sql, "delete from parent;", False)
            assert sql("select id from parent order by id;").splitlines()[-2:] == ["1", "2"]
            execute(sql, "drop table parent;", False)
            execute(sql, "alter table parent rename column label to title;")
            execute(sql, "alter table parent rename column id to ident;", False)
            execute(sql, "insert into bad values(77);")
            execute(sql, "alter table bad add foreign key(id) references parent(id);", False)
            execute(sql, "update bad set id=2;")
            execute(sql, "alter table bad add foreign key(id) references parent(id);")
            execute(sql, "create index idx_pid on child(pid);")
        with server(binary, directory, config) as sql:
            assert sql("desc child;").splitlines()[0] == "Field | Type | Length"
            assert "parent.id" in sql("desc child full;")
            assert "title" in sql("desc parent;")
            execute(sql, "insert into child values(4,77);", False)
            execute(sql, "delete from child;")
            execute(sql, "alter table bad drop foreign key (id) references parent(id);")
            execute(sql, "insert into bad values(77);")
            assert "parent.id" not in sql("desc bad full;")
            execute(sql, "delete from bad;")
            execute(sql, "delete from parent;")
            execute(sql, "drop table bad;")
            execute(sql, "drop table child;")
            execute(sql, "drop table parent;")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("observer", type=Path)
    run(parser.parse_args().observer.resolve())
