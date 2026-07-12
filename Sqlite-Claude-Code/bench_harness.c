/*
** bench_harness.c — minimalny harness CLI do benchmarku SQLite Ultra
**
** Zastępuje shell.c w buildach CI. Nie ma konfliktu definicji symboli
** bo jest kompilowany razem z sqlite3.c jako jedna para jednostek.
**
** Kompilacja:
**   gcc -O3 [flags] -I. sqlite3.c bench_harness.c -o sqlite3_bench -lpthread -lm
**
** Użycie:
**   ./sqlite3_bench <db_path> <pragmas> <sql>
**   ./sqlite3_bench :memory: "" "SELECT sqlite_version();"
**   ./sqlite3_bench bench.db "PRAGMA cache_size=-2000000;PRAGMA temp_store=MEMORY;" \
**       "SELECT count(*) FROM (SELECT * FROM t ORDER BY a,b);"
**
** Wypisuje: czas [s] na stdout; wiersze i ULTRA_TIMING na stderr.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "sqlite3.h"

static double wall_time(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv){
    if(argc < 4){
        fprintf(stderr,
            "Usage: %s <db> <pragmas> <sql>\n"
            "  db:      path or :memory:\n"
            "  pragmas: semicolon-separated PRAGMA statements (or empty \"\")\n"
            "  sql:     query to time\n",
            argv[0]);
        return 1;
    }
    const char *db_path = argv[1];
    const char *pragmas = argv[2];
    const char *sql     = argv[3];

    sqlite3 *db = NULL;
    int rc = sqlite3_open(db_path, &db);
    if(rc != SQLITE_OK){
        fprintf(stderr, "open error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db);
        return 1;
    }

    /* Execute pragmas */
    if(pragmas && pragmas[0]){
        char *errmsg = NULL;
        sqlite3_exec(db, pragmas, NULL, NULL, &errmsg);
        if(errmsg){ fprintf(stderr, "pragma: %s\n", errmsg); sqlite3_free(errmsg); }
    }

    sqlite3_stmt *stmt = NULL;
    rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if(rc != SQLITE_OK){
        fprintf(stderr, "prepare error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db);
        return 1;
    }

    double t0 = wall_time();
    long long rows = 0;
    while((rc = sqlite3_step(stmt)) == SQLITE_ROW){
        rows++;
        /* For single-value queries, print the value */
        if(rows == 1 && sqlite3_column_count(stmt) == 1){
            const char *v = (const char*)sqlite3_column_text(stmt, 0);
            if(v) fprintf(stderr, "result: %s\n", v);
        }
    }
    double elapsed = wall_time() - t0;

    if(rc != SQLITE_DONE){
        fprintf(stderr, "step error: %s\n", sqlite3_errmsg(db));
    }

    sqlite3_finalize(stmt);
    sqlite3_close(db);

    /* Print timing to stdout (for easy parsing in shell scripts) */
    printf("%.3f\n", elapsed);
    fprintf(stderr, "rows: %lld  time: %.3fs\n", rows, elapsed);
    return (rc == SQLITE_DONE) ? 0 : 1;
}
