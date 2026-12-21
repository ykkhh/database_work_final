"""Import the real shop example over plain and MySQL protocols, then test packed numeric fields."""
import argparse
import contextlib
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

from key_constraints import server


def read_exact(client, length):
    result = bytearray()
    while len(result) < length:
        part = client.recv(length - len(result))
        if not part:
            raise EOFError("observer closed the MySQL connection")
        result.extend(part)
    return bytes(result)


def packet(client):
    header = read_exact(client, 4)
    return read_exact(client, int.from_bytes(header[:3], "little"))


def send_packet(client, data, sequence=0):
    client.sendall(len(data).to_bytes(3, "little") + bytes([sequence]) + data)


def read_length(data, offset=0):
    prefix = data[offset]
    offset += 1
    if prefix == 251:
        return None, offset
    if prefix < 251:
        return prefix, offset
    size = {252: 2, 253: 3, 254: 8}[prefix]
    return int.from_bytes(data[offset:offset + size], "little"), offset + size


def read_string(data, offset):
    length, offset = read_length(data, offset)
    if length is None:
        return "NULL", offset
    return data[offset:offset + length].decode(), offset + length


@contextlib.contextmanager
def mysql_server(binary, directory, config):
    address = directory / "mysql.sock"
    with (directory / "mysql-server.log").open("ab") as log:
        process = subprocess.Popen([str(binary), "-P", "mysql", "-s", str(address), "-f", str(config)],
                                   cwd=directory, stdout=log, stderr=log)
        try:
            for _ in range(200):
                if process.poll() is not None:
                    raise RuntimeError("observer exited during MySQL startup")
                client = socket.socket(socket.AF_UNIX)
                try:
                    client.connect(str(address))
                    break
                except OSError:
                    client.close()
                    time.sleep(.025)
            else:
                raise TimeoutError("observer did not accept a MySQL connection")
            with client:
                client.settimeout(10)
                greeting = packet(client)
                assert greeting[0] == 10, greeting
                flags = 0x200 | 0x8000  # PROTOCOL_41 and SECURE_CONNECTION; use EOF framing.
                login = struct.pack("<IIB23x", flags, 1 << 20, 45) + b"root\0\0"
                send_packet(client, login, sequence=1)
                assert packet(client)[0] == 0

                def sql(statement):
                    send_packet(client, b"\x03" + statement.encode())
                    response = packet(client)
                    if response[0] == 0:
                        return "SUCCESS"
                    if response[0] == 255:
                        return "FAILURE > " + response[9:].decode()
                    columns, _ = read_length(response)
                    headers = []
                    for _ in range(columns):
                        definition = packet(client)
                        offset, parts = 0, []
                        for _ in range(6):
                            value, offset = read_string(definition, offset)
                            parts.append(value)
                        headers.append(parts[4])
                    assert packet(client)[0] == 254  # End of column definitions.
                    rows = []
                    while True:
                        row = packet(client)
                        if row[0] == 254 and len(row) < 9:
                            break
                        offset, values = 0, []
                        for _ in range(columns):
                            value, offset = read_string(row, offset)
                            values.append(value)
                        rows.append(" | ".join(values))
                    return "\n".join([" | ".join(headers), *rows])

                yield sql
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)


def expect(sql, statement, expected="SUCCESS"):
    result = sql(statement)
    assert result == expected, (statement, result, expected)


def check_alignment(sql):
    expect(sql, "create table packed_numbers (prefix char(50), id int, amount float, happened date);")
    expect(sql, "insert into packed_numbers values('手机',7,12.5,'2026-12-11');")
    expect(sql, "insert into packed_numbers values('电脑',8,8.25,'2024-02-29');")
    expect(sql, "select id,amount,happened from packed_numbers order by id;",
           "id | amount | happened\n7 | 12.5 | 2026-12-11\n8 | 8.25 | 2024-02-29")
    for field in ["id", "amount", "happened"]:
        expect(sql, f"create index packed_{field} on packed_numbers({field});")
    expect(sql, "select id from packed_numbers where amount>10.0;", "id\n7")
    expect(sql, "select id from packed_numbers where happened='2024-02-29';", "id\n8")
    expect(sql, "update packed_numbers set amount=13.5 where id=7;")
    expect(sql, "select amount from packed_numbers where id=7;", "amount\n13.5")
    expect(sql, "delete from packed_numbers where id=8;")
    expect(sql, "select count(*) from packed_numbers;", "count(*)\n1")


def check_character_index(sql):
    expect(sql, "create table packed_chars(label char(50), id int);")
    expect(sql, "insert into packed_chars values('same',1);")
    expect(sql, "insert into packed_chars values('same',2);")
    expect(sql, "create index packed_label on packed_chars(label);")
    expect(sql, "select id from packed_chars where label='same' order by id;", "id\n1\n2")
    # Exceed leaf capacity and then delete enough entries to exercise merging.
    for index in range(600):
        expect(sql, f"insert into packed_chars values('v{index:04}',{index + 10});")
    expect(sql, "select count(*) from packed_chars where label>='v0000';", "count(*)\n600")
    expect(sql, "select count(*) from packed_chars where label>='v0595';", "count(*)\n5")
    expect(sql, "update packed_chars set label='moved' where id=1;")
    expect(sql, "delete from packed_chars where label>='v0000' and label<'v0590';")
    expect(sql, "select count(*) from packed_chars;", "count(*)\n12")
    expect(sql, "select id from packed_chars where label='same';", "id\n2")


def run(binary):
    project = Path(__file__).resolve().parents[3]
    example = project / "miniob-studio/examples/shop-miniob.sql"
    script = "\n".join(line for line in example.read_text(encoding="utf-8").splitlines()
                       if not line.lstrip().startswith("--"))
    statements = [part.strip() + ";" for part in script.split(";") if part.strip()]
    for protocol, factory in [("plain", server), ("mysql", mysql_server)]:
        with tempfile.TemporaryDirectory(prefix=f"miniob-shop-{protocol}-") as tmp:
            directory = Path(tmp)
            config = directory / "observer.ini"
            config.write_text("[LOG]\nLOG_FILE_LEVEL=1\nLOG_CONSOLE_LEVEL=1\n")
            with factory(binary, directory, config) as sql:
                for index, statement in enumerate(statements, 1):
                    result = sql(statement)
                    assert not result.startswith(("FAILURE", "SQL_SYNTAX")), (index, statement, result)
                for table, count in [("users", 96), ("categories", 20), ("products", 60), ("orders", 480), ("order_items", 798), ("order_service", 480)]:
                    expect(sql, f"select count(*) from {table};", f"count(*)\n{count}")
                expect(sql, "select name,parent_id from categories where id=3;", "name | parent_id\n手机 | 1")
                expect(sql, "select description from products where id=2;", "description\n小米旗舰")
                invalid = sql("insert into categories(id,name,parent_id) values(99,'invalid',999);")
                assert invalid.startswith("FAILURE"), invalid
                expect(sql, "select count(*) from categories;", "count(*)\n20")
                check_alignment(sql)
                check_character_index(sql)
            with factory(binary, directory, config) as sql:
                expect(sql, "select name,parent_id from categories where id=3;", "name | parent_id\n手机 | 1")
                expect(sql, "select amount from packed_numbers where id=7;", "amount\n13.5")
                expect(sql, "select count(*) from packed_chars;", "count(*)\n12")
                expect(sql, "select id from packed_chars where label='same';", "id\n2")
            print(f"PASS {protocol}: {len(statements)} shop statements, six table counts, self-FK, Chinese TEXT, "
                  "rejected invalid FK, CHAR(50)+INT/FLOAT/DATE reads/indexes/update/delete/restart, "
                  "CHAR(50) index duplicate keys and 600-row split/merge/restart")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("observer", type=Path)
    run(parser.parse_args().observer.resolve())
