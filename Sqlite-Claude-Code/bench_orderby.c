/*
** bench_orderby.c -- ORDER BY benchmark in the spirit of SQLite speedtest1
**
** Tests mirror speedtest1.c tests 142 / 142b / 142c:
**   142  : SELECT ... ORDER BY a           (INT 1-key, unindexed)
**   142b : SELECT ... ORDER BY a, b        (INT 2-key, unindexed)
**   142c : SELECT ... ORDER BY c           (TEXT 1-key, unindexed)
**   142d : SELECT ... ORDER BY a, b, rowid (INT 3-key, not in speedtest1)
**
** Kompilacja:
**   gcc -O3 -DSQLITE_THREADSAFE=1 -DSQLITE_TEMP_STORE=2 [-DULTRA_INT1_GATHER] \
**       -I. bench_orderby.c sqlite3.c -o bench_orderby -lpthread -lm [-ldl]
**
** Uzycie:
**   ./bench_orderby [N]          N = liczba wierszy (domyslnie 1000000)
**
** Wyjscie (maszynowe, po jednej linii na test):
**   RESULT <label> <sekundy>          -- pomiar czasu (sort + agregacja)
**   CHECK  <label> <hexFnv64> <rows>  -- odcisk faktycznej kolejnosci wyniku
**
** Dwie zmiany wzgledem wersji z 2026-11-02 (patrz AUDIT_FIXES_2026-11-04.md):
**  1. Bledy nie sa juz polykane. prepare/step/insert blad => kod wyjscia != 0.
**     Poprzednia wersja: run_test() zwracal void, prepare error konczyl tylko
**     funkcje, main zwracal 0. Zly SQL raportowal sukces.
**  2. Kolejnosc wyniku jest teraz WERYFIKOWANA. Poprzednio testy mialy postac
**     SELECT count(*) FROM (SELECT ... ORDER BY ...) -- count(*) jest niewrazliwy
**     na kolejnosc, wiec patch produkujacy zle posortowane wiersze ocenialby sie
**     identycznie. Teraz kazdy test ma dodatkowy przebieg CHECK, ktory pobiera
**     wszystkie wiersze i liczy odcisk FNV-1a w kolejnosci kursora.
**
**     CHECK jest wykonywany PO wszystkich pomiarach czasu, wiec nie zaburza
**     pomiarow (patrz sprawa testu 300 / LIMIT -- resztki cache po ciezkim
**     sortowaniu potrafily zmienic wynik kolejnego testu).
**
**     Odcisk CHECK jest wspolny dla roznych buildow: porownywanie odciskow
**     stock vs ultra to sensowna bramka poprawnosci. Porownywanie CZASU jako
**     odcisku (dawna bramka "md5 parity" w CI) bylo bledem i zostalo usuniete.
*/
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "sqlite3.h"

static double wall_time(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint64_t fnv(uint64_t h, const void *p, size_t n){
    const unsigned char *b = (const unsigned char*)p;
    size_t i;
    for(i=0;i<n;i++){ h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
    return h;
}
static uint64_t fnv_u64(uint64_t h, uint64_t v){
    unsigned char b[8]; int i;
    for(i=0;i<8;i++) b[i] = (unsigned char)((v>>(8*i)) & 0xff);
    return fnv(h, b, 8);
}

/* Zwraca 0 przy sukcesie, 1 przy bledzie. */
static int run_timed(sqlite3 *db, const char *label, const char *sql) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "prepare error [%s]: %s\n", label, sqlite3_errmsg(db));
        return 1;
    }
    double t0 = wall_time();
    long long nrow = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) nrow++;
    double elapsed = wall_time() - t0;
    if (rc != SQLITE_DONE) {
        fprintf(stderr, "step error [%s]: %s\n", label, sqlite3_errmsg(db));
        sqlite3_finalize(stmt);
        return 1;
    }
    sqlite3_finalize(stmt);
    printf("  %-44s  %.3f s  (%lld rows)\n", label, elapsed, nrow);
    printf("RESULT %s %.3f\n", label, elapsed);
    fflush(stdout);
    return 0;
}

/* Przebieg weryfikujacy: pobiera wszystkie wiersze i sklada odcisk
** w kolejnosci zwracania. Nie jest mierzony czasowo, ale drukowany. */
static int run_check(sqlite3 *db, const char *label, const char *sql) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "prepare error [check %s]: %s\n", label, sqlite3_errmsg(db));
        return 1;
    }
    int ncol = sqlite3_column_count(stmt);
    uint64_t h = 1469598103934665603ULL;
    long long rows = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        int c;
        rows++;
        h = fnv_u64(h, (uint64_t)rows);
        for (c = 0; c < ncol; c++) {
            int ty = sqlite3_column_type(stmt, c);
            h = fnv_u64(h, (uint64_t)ty);
            {
                /* kanoniczna postac tekstowa: niezalezna od typu kolumny */
                const unsigned char *v = sqlite3_column_text(stmt, c);
                int n = sqlite3_column_bytes(stmt, c);
                h = fnv_u64(h, (uint64_t)n);
                if (n > 0 && v) h = fnv(h, v, (size_t)n);
            }
        }
    }
    if (rc != SQLITE_DONE) {
        fprintf(stderr, "step error [check %s]: %s\n", label, sqlite3_errmsg(db));
        sqlite3_finalize(stmt);
        return 1;
    }
    sqlite3_finalize(stmt);
    printf("CHECK %s %016llx %lld\n", label, (unsigned long long)h, rows);
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv) {
    int N = (argc > 1) ? atoi(argv[1]) : 1000000;
    int fails = 0;
    if (N < 1) N = 1000000;

    /* Testy: etykieta czasu, SQL czasu, etykieta CHECK, SQL CHECK */
    static const char *LBL[] = {
        "142  ORDER BY a       (INT 1-key)",
        "142b ORDER BY a,b     (INT 2-key)",
        "142c ORDER BY c       (TEXT 1-key)",
        "142d ORDER BY a,b,rowid (INT 3-key)"
    };
    static const char *TIMED[] = {
        "SELECT count(*) FROM (SELECT a,b,c FROM z1 ORDER BY a)",
        "SELECT count(*) FROM (SELECT a,b,c FROM z1 ORDER BY a,b)",
        "SELECT count(*) FROM (SELECT a,b,c FROM z1 ORDER BY c)",
        "SELECT count(*) FROM (SELECT a,b,c,rowid FROM z1 ORDER BY a,b,rowid)"
    };
    static const char *CHECK[] = {
        "SELECT a FROM z1 ORDER BY a",
        "SELECT a,b FROM z1 ORDER BY a,b",
        "SELECT c FROM z1 ORDER BY c",
        "SELECT a,b,rowid FROM z1 ORDER BY a,b,rowid"
    };
    enum { NTEST = 4 };

    printf("=== bench_orderby (speedtest1-style ORDER BY) ===\n");
    printf("    N = %d rows, SQLite %s\n\n", N, sqlite3_libversion());

    sqlite3 *db = NULL;
    int rc = sqlite3_open(":memory:", &db);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "cannot open db: %s\n", sqlite3_errmsg(db));
        return 1;
    }

    /* Duzy cache w pamieci: konfiguracja, w ktorej fast path sie wlacza
       i w ktorej widac anomalie spillu. temp_store=MEMORY usuwa I/O. */
    rc = sqlite3_exec(db,
        "PRAGMA cache_size = -131072;"   /* 128 MB */
        "PRAGMA temp_store = MEMORY;"
        "PRAGMA journal_mode = OFF;"
        "PRAGMA synchronous = OFF;",
        NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "pragma error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db);
        return 1;
    }

    rc = sqlite3_exec(db,
        "CREATE TABLE z1("
        "  a INTEGER,"
        "  b INTEGER,"
        "  c TEXT"
        ");", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "create table error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db);
        return 1;
    }

    /* Wypelnianie -- deterministyczne, bez random() */
    printf("  Filling %d rows... ", N); fflush(stdout);
    double tf0 = wall_time();
    if (sqlite3_exec(db, "BEGIN;", NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "begin error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db); return 1;
    }
    sqlite3_stmt *ins = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO z1 VALUES(?,?,?)", -1, &ins, NULL) != SQLITE_OK) {
        fprintf(stderr, "prepare insert error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db); return 1;
    }
    char cbuf[48];
    for (int i = 1; i <= N; i++) {
        int a = (int)(((long long)i * 2654435761LL) % 1000000000LL);
        int b = (int)(((long long)i * 48271LL)      % 99991LL);
        snprintf(cbuf, sizeof(cbuf), "%08x-%012d-payload",
                 (unsigned)a & 0xFFFFFFFu, b);
        sqlite3_bind_int (ins, 1, a);
        sqlite3_bind_int (ins, 2, b);
        sqlite3_bind_text(ins, 3, cbuf, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(ins) != SQLITE_DONE) {
            fprintf(stderr, "insert error at row %d: %s\n", i, sqlite3_errmsg(db));
            fails++;
            break;
        }
        sqlite3_reset(ins);
    }
    sqlite3_finalize(ins);
    if (sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "commit error: %s\n", sqlite3_errmsg(db));
        fails++;
    }
    printf("done (%.2f s)\n\n", wall_time() - tf0);
    if (fails) { sqlite3_close(db); return 1; }

    /* --- Pomiar czasu --- */
    for (int i = 0; i < NTEST; i++)
        fails += run_timed(db, LBL[i], TIMED[i]);

    /* NOTE: "300 ORDER BY a LIMIT 10" intentionally omitted.
    ** SQLite uses an ephemeral b-tree (not VdbeSorter) for ORDER BY+LIMIT,
    ** so the fast path never engages -- result is parity by design.
    ** A single-run measurement here picks up CPU cache residue from the
    ** preceding large sorts and produces misleading speedup numbers.
    ** speedtest1.c test 145 covers this scenario correctly. */

    /* --- Weryfikacja kolejnosci (po pomiarach, zeby ich nie zaburzac) --- */
    printf("\n");
    for (int i = 0; i < NTEST; i++)
        fails += run_check(db, LBL[i], CHECK[i]);

    sqlite3_close(db);
    if (fails) {
        fprintf(stderr, "\nFAILED: %d error(s)\n", fails);
        return 1;
    }
    printf("\nall checks ok\n");
    return 0;
}
