/*
** bench_orderby.c — ORDER BY benchmark in the spirit of SQLite speedtest1
**
** Tests mirror speedtest1.c tests 142 / 142b / 142c / 300:
**   142  : SELECT ... ORDER BY a           (INT 1-key, unindexed)
**   142b : SELECT ... ORDER BY a, b        (INT 2-key, unindexed)
**   142c : SELECT ... ORDER BY c           (TEXT 1-key, unindexed)
**   300  : SELECT ... ORDER BY a LIMIT 10  (INT 1-key + LIMIT)
**
** Compile with our sqlite3.c:
**   gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_TEMP_STORE=2 [-DULTRA_INT1_GATHER] \
**       -I. bench_orderby.c sqlite3.c -o bench_orderby -lpthread -lm [-ldl]
**
** Usage:
**   ./bench_orderby [N]          N = number of rows (default 1000000)
**   ./bench_orderby 1000000
**
** Output (one line per test, machine-parseable):
**   RESULT <label> <seconds>
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "sqlite3.h"

static double wall_time(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void run_test(sqlite3 *db, const char *label, const char *sql) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "prepare error [%s]: %s\n", label, sqlite3_errmsg(db));
        return;
    }
    double t0 = wall_time();
    long long nrow = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW) nrow++;
    double elapsed = wall_time() - t0;
    sqlite3_finalize(stmt);
    /* Human-readable line */
    printf("  %-44s  %.3f s  (%lld rows)\n", label, elapsed, nrow);
    /* Machine-parseable line for CI scripts */
    printf("RESULT %s %.3f\n", label, elapsed);
    fflush(stdout);
}

int main(int argc, char **argv) {
    int N = (argc > 1) ? atoi(argv[1]) : 1000000;
    if (N < 1) N = 1000000;

    printf("=== bench_orderby (speedtest1-style ORDER BY) ===\n");
    printf("    N = %d rows, SQLite %s\n\n", N, sqlite3_libversion());

    sqlite3 *db = NULL;
    int rc = sqlite3_open(":memory:", &db);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "cannot open db: %s\n", sqlite3_errmsg(db));
        return 1;
    }

    /* Use a large in-memory cache so the sort stays in RAM — this is the
       configuration where our fast path engages and the spill-anomaly
       is visible.  temp_store=MEMORY avoids any I/O overhead. */
    sqlite3_exec(db,
        "PRAGMA cache_size = -131072;"   /* 128 MB */
        "PRAGMA temp_store = MEMORY;"
        "PRAGMA journal_mode = OFF;"
        "PRAGMA synchronous = OFF;",
        NULL, NULL, NULL);

    /* Create table matching speedtest1 schema */
    sqlite3_exec(db,
        "CREATE TABLE z1("
        "  a INTEGER,"
        "  b INTEGER,"
        "  c TEXT"
        ");",
        NULL, NULL, NULL);

    /* Fill — deterministic, no random() */
    printf("  Filling %d rows... ", N); fflush(stdout);
    double tf0 = wall_time();
    sqlite3_exec(db, "BEGIN;", NULL, NULL, NULL);
    sqlite3_stmt *ins = NULL;
    sqlite3_prepare_v2(db, "INSERT INTO z1 VALUES(?,?,?)", -1, &ins, NULL);
    char cbuf[48];
    for (int i = 1; i <= N; i++) {
        int a = (int)(((long long)i * 2654435761LL) % 1000000000LL);
        int b = (int)(((long long)i * 48271LL)      % 99991LL);
        snprintf(cbuf, sizeof(cbuf), "%08x-%012d-payload",
                 (unsigned)a & 0xFFFFFFFu, b);
        sqlite3_bind_int (ins, 1, a);
        sqlite3_bind_int (ins, 2, b);
        sqlite3_bind_text(ins, 3, cbuf, -1, SQLITE_TRANSIENT);
        sqlite3_step(ins);
        sqlite3_reset(ins);
    }
    sqlite3_finalize(ins);
    sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL);
    printf("done (%.2f s)\n\n", wall_time() - tf0);

    /* ── Tests ─────────────────────────────────────────────── */

    run_test(db,
        "142  ORDER BY a       (INT 1-key)",
        "SELECT count(*) FROM (SELECT a,b,c FROM z1 ORDER BY a)");

    run_test(db,
        "142b ORDER BY a,b     (INT 2-key)",
        "SELECT count(*) FROM (SELECT a,b,c FROM z1 ORDER BY a,b)");

    run_test(db,
        "142c ORDER BY c       (TEXT 1-key)",
        "SELECT count(*) FROM (SELECT a,b,c FROM z1 ORDER BY c)");

    /* NOTE: "300 ORDER BY a LIMIT 10" intentionally omitted.
    ** SQLite uses an ephemeral b-tree (not VdbeSorter) for ORDER BY+LIMIT,
    ** so the fast path never engages — result is parity by design.
    ** A single-run measurement here picks up CPU cache residue from the
    ** preceding large sorts and produces misleading speedup numbers.
    ** speedtest1.c test 145 covers this scenario correctly. */

    /* Extra: INT 3-key (not in speedtest1 but relevant for our patch) */
    run_test(db,
        "142d ORDER BY a,b,rowid (INT 3-key)",
        "SELECT count(*) FROM (SELECT a,b,c,rowid FROM z1 ORDER BY a,b,rowid)");

    printf("\n");
    sqlite3_close(db);
    return 0;
}
