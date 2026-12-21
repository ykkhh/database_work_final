"""Exercise PAX page boundaries, iterator equivalence, mutations and restart durability."""
import argparse
from pathlib import Path
import tempfile

from key_constraints import server


def expect(sql, statement, result="SUCCESS"):
    actual = sql(statement)
    assert actual == result, (statement, actual, result)


def equivalent(sql, statement):
    expect(sql, "set execution_mode='tuple_iterator';")
    row = sql(statement)
    expect(sql, "set execution_mode='chunk_iterator';")
    chunk = sql(statement)
    assert not row.startswith("FAILURE"), (statement, row)
    assert row.splitlines()[0] == chunk.splitlines()[0], (statement, row, chunk)
    assert sorted(row.splitlines()[1:]) == sorted(chunk.splitlines()[1:]), (statement, row, chunk)
    print("PASS iterator equivalence:", statement)


def run(binary):
    with tempfile.TemporaryDirectory(prefix="miniob-storage-regressions-") as tmp:
        directory = Path(tmp)
        config = directory / "observer.ini"
        config.write_text("[LOG]\nLOG_FILE_LEVEL=1\nLOG_CONSOLE_LEVEL=1\n")
        with server(binary, directory, config) as sql:
            expect(sql, "create table pax_rows (id int, grp int, amount float, label char(80)) storage format=pax;")
            for i in range(600):
                expect(sql, f"insert into pax_rows values({i},{i % 7},{i}.25,'value-{i}');")
            for query in [
                "select id, grp, amount, label from pax_rows;",
                "select grp, sum(id), sum(amount), sum(1) from pax_rows group by grp;",
                "select grp from pax_rows group by grp;",
                "select sum(1), sum(2), sum(id+1) from pax_rows;",
                "select id, amount+1, amount*2, id+0.5, -id from pax_rows where id>=597;",
                "select id from pax_rows where amount>595;",
                "select id, grp, amount from pax_rows order by grp, amount desc, id limit 5;",
                "select sum(id) from pax_rows where id<0;",
                "select sum(id)+1 from pax_rows where id<0;",
            ]:
                equivalent(sql, query)
            expect(sql, "delete from pax_rows where id<400;")
            expect(sql, "update pax_rows set amount=7.5 where id=450;")
            expect(sql, "insert into pax_rows values(900,4,900.25,'reused-slot');")
            equivalent(sql, "select id, grp, amount, label from pax_rows;")
            equivalent(sql, "select grp, sum(amount) from pax_rows group by grp;")
            expect(sql, "create table unsupported_pax_null (id int, val int null) storage format=pax;", "FAILURE")
            expect(sql, "create table nullable_rows (id int, val int null, label char(20) null);")
            expect(sql, "insert into nullable_rows values(1,null,'present');")
            expect(sql, "insert into nullable_rows values(2,8,null);")
            expect(sql, "update nullable_rows set val=9 where id=1;")
            expect(sql, "select * from nullable_rows order by id;", "id | val | label\n1 | 9 | present\n2 | 8 | NULL")
            expect(sql, "create index pax_id on pax_rows(id);")
            expect(sql, "select amount from pax_rows where id=450;", "amount\n7.5")
            expect(sql, "create table pax_load (id int, name char(12)) storage format=pax;")
            source = directory / "load-input.txt"
            source.write_text("1|first\n2|second\n3|third\n")
            loaded = sql(f"""load data infile '{source}' into table pax_load fields terminated by '|' enclosed by '"';""")
            assert loaded.startswith("SUCCESS"), loaded
            expect(sql, "select * from pax_load order by id;", "id | name\n1 | first\n2 | second\n3 | third")
            expect(sql, "create table pax_precision (id int, value float) storage format=pax;")
            for i, value in enumerate(["1.0", "1.0000001", "0.9999999", "1.001"]):
                expect(sql, f"insert into pax_precision values({i},{value});")
            for operator in ["=", "<>", "<", "<=", ">", ">="]:
                equivalent(sql, f"select id from pax_precision where value{operator}1.0;")
            expect(sql, "create database repeated_drop;")
            expect(sql, "use repeated_drop;")
            expect(sql, "create table retained (id int);")
            expect(sql, "insert into retained values(1);")
            expect(sql, "use sys;")
            expect(sql, "drop database repeated_drop;")
            expect(sql, "create database repeated_drop;")
            expect(sql, "drop database repeated_drop;")
        with server(binary, directory, config) as sql:
            expect(sql, "select count(*) from pax_rows;", "count(*)\n201")
            expect(sql, "select amount from pax_rows where id=450;", "amount\n7.5")
            expect(sql, "select label from pax_rows where id=900;", "label\nreused-slot")
            expect(sql, "select * from nullable_rows order by id;", "id | val | label\n1 | 9 | present\n2 | 8 | NULL")
            equivalent(sql, "select grp, sum(amount) from pax_rows group by grp;")
            expect(sql, "create table row_mode (id int);")
            expect(sql, "insert into row_mode values(42);")
            expect(sql, "select * from row_mode;", "id\n42")
        print("PASS PAX mutations, empty pages, NULL fallback, index, load data, restart and database drop")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("observer", type=Path)
    run(parser.parse_args().observer.resolve())
