"""Keep persistent models and database mechanisms inside the ORM directory."""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]
ORM = ROOT / "src/persistence/orm"
SUFFIXES = {".c", ".h", ".cpp", ".hpp", ".m", ".mm"}
TOKENS = re.compile(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', re.DOTALL)
DRIVER = re.compile(r"\bsqlite3(?:_\w+)?\b|\bSQLITE_\w+\b|sqlite3\.h")
ORM_SYMBOL = re.compile(r"\bnorm_\w+\b|\bNORM_\w+\b|\borm_(?:scope\w*|query|execute|script)\b")
SQL = re.compile(r"\b(?:SELECT\s+.+?\s+FROM|INSERT\s+(?:OR\s+\w+\s+)?INTO|"
                 r"UPDATE\s+\w+\s+SET|DELETE\s+FROM|CREATE\s+(?:TEMP\s+)?TABLE|"
                 r"ALTER\s+TABLE|DROP\s+TABLE|PRAGMA\s+\w+)\b", re.DOTALL)

# Existing application transaction scopes are explicit migration debt. New
# owners must be implemented as model services rather than added to this set.
LEGACY_TRANSACTION_OWNERS = {
    ("src/agent/history_inspection.c", "agent_history_repair"),
    ("src/agent/memory.c", "memory_accept_input"),
    ("src/agent/memory_reply.c", "memory_reply_text_create"),
    ("src/agent/tools/memory_update.c", "memory_update_exec"),
    ("src/agent/tools/runtime_query.c", "memory_exec"),
    ("src/agent/tools/runtime_query.c", "preference_exec"),
    ("src/agent/tools/skill_activate.c", "skill_restore_session"),
    ("src/agent/turn.c", "agent_turn_begin"),
    ("src/agent/turn.c", "agent_turn_finish"),
    ("src/permission/context.c", "store_directory_access"),
    ("src/runtime/hooks.c", "hook_manager_batch"),
    ("src/runtime/protocol_dispatch.c", "runtime_protocol_session_copy"),
    ("src/runtime/protocol_dispatch.c", "protocol_session_list"),
    ("src/runtime/protocol_dispatch.c", "protocol_session_update"),
    ("src/runtime/protocol_dispatch.c", "protocol_history"),
    ("src/runtime/protocol_dispatch.c", "runtime_protocol_dispatch"),
}


def transaction_owners(source):
    code = TOKENS.sub(lambda match: "".join("\n" if char == "\n" else " "
                                          for char in match.group()), source)
    starts = re.compile(r"^[A-Za-z_][^;{}]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{", re.M)
    mechanism = re.compile(r"\b(?:db_lock(?:_acquire|_cleanup)?|"
                           r"store_(?:transaction|savepoint)_\w+)\b")
    owners = set()
    for match in starts.finditer(code):
        end, depth = match.end(), 1
        while depth and end < len(code):
            depth += (code[end] == "{") - (code[end] == "}")
            end += 1
        if mechanism.search(code[match.end():end]):
            owners.add(match.group(1))
    return owners


class OrmBoundaryTest(unittest.TestCase):
    def test_application_transaction_inventory_cannot_expand(self):
        observed = set()
        for path in sorted((ROOT / "src").rglob("*.c")):
            if ORM in path.parents:
                continue
            observed.update((str(path.relative_to(ROOT)), function)
                            for function in transaction_owners(path.read_text(encoding="utf-8")))
        self.assertEqual(observed - LEGACY_TRANSACTION_OWNERS, set(),
                         "New transaction ownership belongs in an atomic ORM model interface")
        self.assertEqual(LEGACY_TRANSACTION_OWNERS - observed, set(),
                         "Remove migrated owners from the legacy inventory")

    def test_inventory_tracks_cleanup_scopes_and_ignores_literals(self):
        self.assertEqual(transaction_owners('''
int commit(struct db *db)
{
    struct db_lock lock NB_CLEANUP(db_lock_cleanup) = {0};
    if (db) { return db_lock_acquire(db, &lock); }
    return 0;
}
int render(void) { return callback("db_lock_acquire()"); }
'''), {"commit"})

    def test_coordination_and_compaction_only_use_atomic_model_interfaces(self):
        for relative in ("src/agent/react.c", "src/agent/agent_control.c",
                         "src/agent/history.c", "src/agent/history_compaction.c"):
            source = (ROOT / relative).read_text(encoding="utf-8")
            code = TOKENS.sub(lambda match: "\n" * match.group().count("\n"), source)
            self.assertNotRegex(code, r"\b(?:db_lock\w*|store_(?:transaction|savepoint)_\w+)\b",
                                relative + ": keep transaction ownership inside ORM models")

    def test_native_database_handles_stay_in_dependency(self):
        violations = []
        for directory in ("src", "tests", "exts", "examples"):
            for path in sorted((ROOT / directory).rglob("*")):
                if path.suffix not in SUFFIXES:
                    continue
                source = path.read_text(encoding="utf-8")
                code = TOKENS.sub(lambda match: "\n" * match.group().count("\n"), source)
                for match in DRIVER.finditer(code):
                    violations.append(f"{path.relative_to(ROOT)}: {match.group()}")
                if re.search(r'#\s*include\s*[<"]sqlite3\.h[>"]', source):
                    violations.append(f"{path.relative_to(ROOT)}: native driver header")
        self.assertEqual(violations, [], "\n".join(violations))

    def test_maintenance_tools_use_model_services(self):
        violations = []
        for directory in ("scripts", "exts", "eval", "misc", "web/src"):
            for path in sorted((ROOT / directory).rglob("*")):
                if path.suffix not in {".py", ".js", ".ts", ".tsx", ".sh"}:
                    continue
                source = path.read_text(encoding="utf-8")
                if re.search(r"\b(?:from|import)\s+sqlite3\b|\bsqlite3\.\w+|better-sqlite3", source):
                    violations.append(f"{path.relative_to(ROOT)}: native database access")
        self.assertEqual(violations, [], "\n".join(violations))

    def test_models_use_structured_database_operations(self):
        violations = []
        trigger_metadata = re.compile(
            r'NORM_TRIGGER_(?:SQLITE|MYSQL|PG)_BODY\s*\(\s*(?:"(?:\\.|[^"\\])*"\s*)+\)',
            re.DOTALL,
        )
        statements = re.compile(
            r"\b(?:SELECT\b|INSERT\s+(?:OR\s+\w+\s+)?INTO|UPDATE\s+\w+\s+SET|"
            r"DELETE\s+FROM|CREATE\s+(?:UNIQUE\s+|TEMP\s+)?(?:TABLE|INDEX|TRIGGER)|"
            r"DROP\s+(?:TABLE|INDEX|TRIGGER)|ALTER\s+TABLE)\b"
        )
        raw_calls = re.compile(r"\b(?:orm_(?:query|execute|script)|norm_sql_\w+|norm_stmt_\w+|norm_sqlite_exec_script)\s*\(")
        for path in sorted(ORM.rglob("*")):
            if path.suffix not in SUFFIXES:
                continue
            if path.name == "test_fixture.c":
                continue
            source = path.read_text(encoding="utf-8")
            code = TOKENS.sub(lambda match: "\n" * match.group().count("\n"), source)
            if raw_calls.search(code):
                violations.append(f"{path.relative_to(ROOT)}: raw database entry point")
            # Trigger bodies are dialect metadata explicitly required by the ORM API.
            checked = trigger_metadata.sub("", source)
            for token in TOKENS.finditer(checked):
                if token.group().startswith('"') and statements.search(token.group()[1:-1]):
                    violations.append(f"{path.relative_to(ROOT)}: handwritten SQL statement")
                    break
        self.assertEqual(violations, [], "\n".join(violations))

    def test_production_database_access_uses_models(self):
        violations = []
        for path in sorted((ROOT / "src").rglob("*")):
            if path.suffix not in SUFFIXES or ORM in path.parents:
                continue
            source = path.read_text(encoding="utf-8")
            code = TOKENS.sub(lambda match: "\n" * match.group().count("\n"), source)
            if ORM_SYMBOL.search(code):
                violations.append(f"{path.relative_to(ROOT)}: ORM mechanism outside models")
            if re.search(r'#\s*include\s*[<"]norm/', source):
                violations.append(f"{path.relative_to(ROOT)}: ORM dependency header")
            for header in ("internal", "records", "history_models", "fcgi_models",
                           "sync_manifest_models", "test_fixture", "schema_models", "memory_models",
                           "session_models", "error_migration_models", "sync_display_models",
                           "fcgi_quota_internal"):
                if f'"persistence/orm/{header}.h"' in source:
                    violations.append(f"{path.relative_to(ROOT)}: internal model header")
            strings = " ".join(token.group()[1:-1] for token in TOKENS.finditer(source)
                               if token.group().startswith('"'))
            if SQL.search(strings):
                violations.append(f"{path.relative_to(ROOT)}: SQL outside models")
        self.assertEqual(violations, [], "\n".join(violations))


if __name__ == "__main__":
    unittest.main()
