"""Web execution uses runtime; admin usage has one read-only ledger projection."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]

class FastcgiBoundaryTest(unittest.TestCase):
    def test_frontend_never_reaches_core_persistence_or_execution(self):
        forbidden = re.compile(r'\b(?:runtime_execute_turn|runtime_cancel_turn|react_run|'
                               r'session_get_by_\w+|session_create|session_delete|message_list|'
                               r'db_open\w*|db_init_schema|db_lock\w*)\s*\(')
        for path in (ROOT / 'src/sapi/fastcgi').rglob('*'):
            if path.suffix not in ('.c', '.h'):
                continue
            source = path.read_text()
            self.assertNotRegex(source, forbidden, str(path))
            for include in re.findall(r'#include "persistence/orm/([^"]+)"', source):
                self.assertTrue(include.startswith('fcgi_') or include == 'database.h',
                                (str(path), include))
            self.assertNotIn('<norm/', source, str(path))

    def test_frontend_models_do_not_call_core_persistence_apis(self):
        for path in (ROOT / 'src/persistence/orm').glob('fcgi_*.c'):
            source = path.read_text()
            self.assertNotRegex(source, r'#include "persistence/orm/(?:session|message|credit|history)', str(path))
            self.assertNotRegex(source, r'\b(?:session_model|credit_model|message_model)\b', str(path))
            self.assertNotRegex(source, r'\bdb_init_(?:schema|credit_schema)\s*\(', str(path))
        schema = (ROOT / 'src/persistence/orm/fcgi_models.c').read_text()
        tables = re.findall(r'\.table\s*=\s*NB_STR_LIT\("([^"]+)"\)', schema)
        self.assertTrue(tables)
        self.assertTrue(all(name.startswith('fcgi_') for name in tables), tables)
        self.assertNotIn('"fcgi_events"', schema)
        self.assertNotIn('"fcgi_actions"', schema)

    def test_admin_usage_reads_only_credit_counts_without_writes_or_migrations(self):
        source = (ROOT / 'src/persistence/orm/fcgi_usage.c').read_text()
        self.assertIn('.read_only = true', source)
        self.assertIn('"credit_events"', source)
        self.assertIn('norm_query_select', source)
        self.assertNotRegex(source, r'\b(?:norm_(?:insert\w*|update\w*|delete\w*|schema_\w*|'
                            r'index_\w*|trigger_\w*)|orm_(?:insert\w*|update\w*|delete\w*|'
                            r'write_\w*|transaction_\w*)|db_open\w*|db_init_\w*)\s*\(')
        for path in (ROOT / 'src/persistence/orm').glob('fcgi_*.c'):
            if path.name != 'fcgi_usage.c':
                self.assertNotIn('"credit_events"', path.read_text(), str(path))

    def test_runtime_clients_are_identity_bound(self):
        source = (ROOT / 'src/sapi/fastcgi/agent_bridge.c').read_text()
        self.assertIn('.user_id = tenant->user', source)
        self.assertIn('.capabilities = RUNTIME_CLIENT_READ', source)
        self.assertIn('runtime_client_request_copy', source)
        self.assertIn('runtime_client_reply_copy', source)

if __name__ == '__main__':
    unittest.main()
