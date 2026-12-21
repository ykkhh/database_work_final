"""Cascades semantic selection, order invariance and cache ablation; no paid model."""
import argparse
from semantic_contract import fixture
from semantic_predicate import expect, stats


def policy(sql, order="auto", batch=0, cache="off"):
    expect(sql, f"set semantic_plan_order='{order}';", "SUCCESS")
    expect(sql, f"set semantic_batch_size={batch};", "SUCCESS")
    expect(sql, f"set semantic_cache='{cache}';", "SUCCESS")


def run(binary):
    with fixture(binary) as (sql, provider):
        expect(sql, "create table decisions(id int, amount int,note text);", "SUCCESS")
        for row in [(1, 100, "慢一"), (2, 600, "慢二"), (3, 900, "好三"), (4, 800, "慢四")]:
            expect(sql, f"insert into decisions values({row[0]},{row[1]},'{row[2]}');", "SUCCESS")
        expect(sql, "create index amount_index on decisions(amount);", "SUCCESS")
        forward = "select id from decisions where amount>500 AND semantic_match(note,'delay') order by id;"
        reverse = "select id from decisions where semantic_match(note,'delay') AND amount>500 order by id;"
        policy(sql, "semantic_first", 1)
        baseline = sql(forward)
        assert baseline == "id\n2\n4", baseline
        baseline_stats = stats(sql)
        assert baseline_stats["provider_rows"] == "4" and baseline_stats["provider_calls"] == "4", baseline_stats
        assert baseline_stats["semantic_matches"] == "3" and baseline_stats["emitted_rows"] == "2", baseline_stats
        explain = sql("explain " + forward)
        assert "SemanticDecision" in explain and "optimizer=cascades_semantic" in explain, explain
        assert "order=semantic_first" in explain and "PREDICATE" in explain, explain

        policy(sql)
        before = len(provider.calls)
        assert sql(forward) == baseline
        optimized = stats(sql)
        assert optimized["plan_order"] == "sql_first" and optimized["provider_rows"] == "3", optimized
        assert int(optimized["provider_calls"]) < int(baseline_stats["provider_calls"]), optimized
        assert optimized["cache_hits"] == "0", optimized
        submitted = [row["text"] for call in provider.calls[before:] for row in call["rows"]]
        assert sorted(submitted) == sorted(["慢二", "好三", "慢四"]), submitted
        # Bypass did not populate reusable cache entries as a side effect.
        policy(sql, cache="on")
        expect(sql, "set semantic_budget_tokens=0;", "SUCCESS")
        assert sql(forward).startswith("SEMANTIC_BUDGET_EXCEEDED")
        expect(sql, "set semantic_budget_tokens=4096;", "SUCCESS")
        # Refresh always dispatches even if another session previously cached the
        # same rule. It fills only these keys and never clears the global cache.
        policy(sql, cache="refresh")
        assert sql(reverse) == baseline
        refreshed = stats(sql)
        assert refreshed["provider_rows"] == "3" and refreshed["cache_hits"] == "0", refreshed
        policy(sql, cache="on")
        expect(sql, "set semantic_budget_tokens=0;", "SUCCESS")
        assert sql(forward) == baseline
        hot = stats(sql)
        assert hot["provider_calls"] == "0" and hot["cache_hits"] == "3", hot
        explain = sql("explain " + reverse)
        assert "feedback_source=execution" in explain and "candidate_costs=" in explain, explain
        assert "risk_penalty=" in explain and "scope=single_table_selection" in explain, explain
        # Refresh bypasses even an already populated cache; it is not a renamed
        # ordinary reuse policy or a destructive global clear.
        expect(sql, "set semantic_budget_tokens=4096;", "SUCCESS")
        policy(sql, cache="refresh")
        assert sql(reverse) == baseline
        refreshed_again = stats(sql)
        assert refreshed_again["cache_hits"] == "0" and refreshed_again["provider_rows"] == "3", refreshed_again

        # A forced unsafe commute is rejected before HTTP, not silently applied.
        before = len(provider.calls)
        policy(sql, "semantic_first")
        result = sql("select id from decisions where amount/0>1 AND semantic_match(note,'delay');")
        assert result.startswith("UNSUPPORTED"), result
        result = sql("select id from decisions where amount>500 AND semantic_match(note,'delay') limit 1;")
        assert result.startswith("UNSUPPORTED"), result
        assert len(provider.calls) == before
        # Per-statement session caps tighten the environment cap. A late failure
        # never exposes the first successful row as a complete answer.
        policy(sql, "sql_first", 1, "off")
        expect(sql, "set semantic_budget_rows=1;", "SUCCESS")
        expect(sql, "set semantic_budget_calls=16;", "SUCCESS")
        assert sql(forward).startswith("SEMANTIC_BUDGET_EXCEEDED")
        limited = stats(sql)
        assert limited["provider_rows"] == "1" and limited["provider_calls"] == "1", limited
        expect(sql, "set semantic_budget_rows=16;", "SUCCESS")
        expect(sql, "set semantic_budget_calls=1;", "SUCCESS")
        assert sql(forward).startswith("SEMANTIC_BUDGET_EXCEEDED")
        limited = stats(sql)
        assert limited["provider_calls"] == "1", limited
        expect(sql, "set semantic_budget_calls=16;", "SUCCESS")
        assert sql(forward) == baseline
        expect(sql, "set semantic_budget_rows='default';", "SUCCESS")
        expect(sql, "set semantic_budget_calls='default';", "SUCCESS")
        assert sql(forward) == baseline
        inherited = stats(sql)
        assert inherited["row_budget"] == "32" and inherited["call_budget"] == "16", inherited
        print("PASS Cascades decision: actual order, batch reduction, reversed AND, refresh/hot cache, feedback, unsafe commute")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("observer")
    run(parser.parse_args().observer)
