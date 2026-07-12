/*
** threadtest_ultra.c — wielowątkowy test stabilności sortera Ultra
**
** Duch threadtest3 z SQLite testsuite: wiele współbieżnych połączeń
** do tej samej bazy (lub :memory:), każde robi ORDER BY na wspólnej
** tabeli. Sprawdza:
**   1. Brak crashy / deadlocków przy równoległych sortach
**   2. Poprawność wyników (każdy wątek porównuje swój wynik z oczekiwanym)
**   3. Brak wyścigów na strukturach sortera (wewnętrzna synchronizacja SQLite)
**
** Budowa (UWAGA: ASan i TSan nie łączą się w jednym buildzie — gcc odmawia
** -fsanitize=address,thread; potrzebne są DWA osobne biegi):
**   gcc -O2 -g -fsanitize=thread -DSQLITE_THREADSAFE=1
**       -DSQLITE_MAX_WORKER_THREADS=8 -DSQLITE_TEMP_STORE=2
**       -DULTRA_INT1_GATHER
**       threadtest_ultra.c sqlite3.c -o threadtest_ultra_tsan
**       -lpthread -lm -ldl
**   (analogicznie -fsanitize=address,undefined → threadtest_ultra_asan)
**
** Użycie:
**   ./threadtest_ultra [N_threads] [N_rows] [N_iters]
**   Domyślnie: 8 wątków, 30000 wierszy, 20 iteracji
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

/* Dołączamy nagłówek SQLite — kompilujemy razem z sqlite3.c */
#include "sqlite3.h"

/* ── parametry ─────────────────────────────────────────────── */
static int g_nthread  = 8;
static int g_nrows    = 30000;
static int g_niters   = 20;
static const char *g_dbpath = ":memory:";  /* współdzielona baza */

static volatile int g_errors  = 0;   /* atomicznie inkrementowane */
static volatile int g_done    = 0;

/* ── helpers ────────────────────────────────────────────────── */
static void die(const char *msg, int rc){
    fprintf(stderr, "FATAL: %s (rc=%d)\n", msg, rc);
    exit(1);
}

/* Prosta suma kontrolna wyniku ORDER BY: XOR wszystkich wartości
   w kolejności posortowanej. Deterministyczna dla danego zestawu danych. */
static uint64_t checksum_query(sqlite3 *db, const char *sql){
    sqlite3_stmt *stmt = NULL;
    uint64_t cs = 0;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if(rc != SQLITE_OK){ return 0xDEADDEAD; }
    int row = 0;
    while((rc = sqlite3_step(stmt)) == SQLITE_ROW){
        int ncol = sqlite3_column_count(stmt);
        for(int c = 0; c < ncol; c++){
            int64_t v = sqlite3_column_int64(stmt, c);
            cs ^= (uint64_t)v * (uint64_t)(row * 31 + c * 7 + 1);
        }
        row++;
    }
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? cs : 0xBADBAD00ULL + (uint64_t)rc;
}

/* ── dane wątku ─────────────────────────────────────────────── */
typedef struct {
    int    tid;
    uint64_t cs_int1;  /* oczekiwana suma kontrolna int 1-key */
    uint64_t cs_int2;  /* oczekiwana suma kontrolna int 2-key */
    uint64_t cs_text;  /* oczekiwana suma kontrolna text 1-key */
    int    errors;
    int    iters_done;
} ThreadArg;

/* ── funkcja wątku ──────────────────────────────────────────── */
static void *worker(void *arg){
    ThreadArg *ta = (ThreadArg*)arg;
    sqlite3 *db = NULL;
    char errbuf[256];

    int rc = sqlite3_open(g_dbpath, &db);
    if(rc != SQLITE_OK){
        snprintf(errbuf, sizeof(errbuf), "open tid=%d: %s", ta->tid, sqlite3_errmsg(db));
        fputs(errbuf, stderr); fputs("\n", stderr);
        ta->errors++; return NULL;
    }

    /* Każdy wątek ustawia własny budżet wątków sortera */
    char pragma_buf[64];
    snprintf(pragma_buf, sizeof(pragma_buf),
             "PRAGMA threads=%d; PRAGMA temp_store=MEMORY;",
             (ta->tid % 4) + 1);  /* rotacja: 1,2,3,4 */
    sqlite3_exec(db, pragma_buf, NULL, NULL, NULL);

    for(int iter = 0; iter < g_niters; iter++){
        /* ── INT 1-key ── */
        {
            uint64_t cs = checksum_query(db,
                "SELECT a,b,c FROM ultra_t ORDER BY b;");
            if(cs != ta->cs_int1){
                fprintf(stderr,
                    "[FAIL] tid=%d iter=%d INT1: got %016llx exp %016llx\n",
                    ta->tid, iter,
                    (unsigned long long)cs,
                    (unsigned long long)ta->cs_int1);
                ta->errors++;
            }
        }

        /* ── INT 2-key ── */
        {
            uint64_t cs = checksum_query(db,
                "SELECT a,b,c FROM ultra_t ORDER BY b,c;");
            if(cs != ta->cs_int2){
                fprintf(stderr,
                    "[FAIL] tid=%d iter=%d INT2: got %016llx exp %016llx\n",
                    ta->tid, iter,
                    (unsigned long long)cs,
                    (unsigned long long)ta->cs_int2);
                ta->errors++;
            }
        }

        /* ── TEXT 1-key ── */
        {
            uint64_t cs = checksum_query(db,
                "SELECT a,s FROM ultra_t ORDER BY s;");
            if(cs != ta->cs_text){
                fprintf(stderr,
                    "[FAIL] tid=%d iter=%d TEXT: got %016llx exp %016llx\n",
                    ta->tid, iter,
                    (unsigned long long)cs,
                    (unsigned long long)ta->cs_text);
                ta->errors++;
            }
        }

        /* atomik: monitor postępu czyta z głównego wątku (inaczej TSan
           słusznie zgłasza data race w samym harnessie) */
        __atomic_store_n(&ta->iters_done, iter + 1, __ATOMIC_RELAXED);
    }

    sqlite3_close(db);
    return NULL;
}

/* ── main ───────────────────────────────────────────────────── */
int main(int argc, char **argv){
    if(argc > 1) g_nthread = atoi(argv[1]);
    if(argc > 2) g_nrows   = atoi(argv[2]);
    if(argc > 3) g_niters  = atoi(argv[3]);

    printf("=== threadtest_ultra ===\n");
    printf("  threads=%d  rows=%d  iters=%d  db=%s\n",
           g_nthread, g_nrows, g_niters, g_dbpath);
    printf("  SQLite %s, THREADSAFE=%d\n",
           sqlite3_libversion(), sqlite3_threadsafe());
    printf("\n");

    /* ── budowa wspólnej bazy READ-ONLY przez wątki ── */
    /* Wątki TYLKO czytają — każdy otwiera osobne połączenie do tej samej
       bazy :memory: NIE JEST współdzielone. Używamy pliku tymczasowego.  */

    const char *dbfile = "/tmp/threadtest_ultra_tmp.db";
    sqlite3 *setup_db = NULL;

    int rc = sqlite3_open(dbfile, &setup_db);
    if(rc != SQLITE_OK) die("setup open", rc);

    /* Tworzymy i wypełniamy tabelę */
    printf("[setup] budowa tabeli %d wierszy...\n", g_nrows);
    sqlite3_exec(setup_db, "PRAGMA journal_mode=OFF; PRAGMA synchronous=OFF;",
                 NULL, NULL, NULL);
    sqlite3_exec(setup_db, "DROP TABLE IF EXISTS ultra_t;", NULL, NULL, NULL);
    sqlite3_exec(setup_db,
        "CREATE TABLE ultra_t(a INTEGER PRIMARY KEY, b INTEGER, c INTEGER, s TEXT);",
        NULL, NULL, NULL);

    sqlite3_exec(setup_db, "BEGIN;", NULL, NULL, NULL);
    sqlite3_stmt *ins = NULL;
    sqlite3_prepare_v2(setup_db,
        "INSERT INTO ultra_t VALUES(?,?,?,?);", -1, &ins, NULL);

    for(int i = 1; i <= g_nrows; i++){
        int64_t b = ((int64_t)i * 2654435761LL) % 1000000000LL;
        int64_t c = ((int64_t)i * 48271LL) % 99991LL;
        char sbuf[32];
        snprintf(sbuf, sizeof(sbuf), "%08x-%06d", (unsigned)(b & 0xFFFFFFFU), (int)(c));
        sqlite3_bind_int64(ins, 1, i);
        sqlite3_bind_int64(ins, 2, b);
        sqlite3_bind_int64(ins, 3, c);
        sqlite3_bind_text(ins, 4, sbuf, -1, SQLITE_TRANSIENT);
        sqlite3_step(ins);
        sqlite3_reset(ins);
    }
    sqlite3_finalize(ins);
    sqlite3_exec(setup_db, "COMMIT;", NULL, NULL, NULL);
    {
        int cur = 0, hi = 0;
        sqlite3_db_status(setup_db, SQLITE_DBSTATUS_CACHE_USED, &cur, &hi, 0);
        printf("[setup] gotowe (~%.1f MB cache)\n", cur / 1e6);
    }

    /* ── oblicz oczekiwane sumy kontrolne (jeden wątek) ── */
    g_dbpath = dbfile;

    uint64_t cs_int1 = checksum_query(setup_db,
        "SELECT a,b,c FROM ultra_t ORDER BY b;");
    uint64_t cs_int2 = checksum_query(setup_db,
        "SELECT a,b,c FROM ultra_t ORDER BY b,c;");
    uint64_t cs_text = checksum_query(setup_db,
        "SELECT a,s FROM ultra_t ORDER BY s;");

    sqlite3_close(setup_db);

    printf("[ref]   INT1  checksum = %016llx\n", (unsigned long long)cs_int1);
    printf("[ref]   INT2  checksum = %016llx\n", (unsigned long long)cs_int2);
    printf("[ref]   TEXT  checksum = %016llx\n", (unsigned long long)cs_text);
    printf("\n");

    if(cs_int1 == 0xDEADDEADULL || cs_int1 == 0){
        printf("[WARN] cs_int1=0 — tabela za mala dla fast-path (N<%d?)\n", g_nrows);
    }

    /* ── start wątków ── */
    pthread_t *threads = calloc(g_nthread, sizeof(pthread_t));
    ThreadArg *args    = calloc(g_nthread, sizeof(ThreadArg));

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    for(int i = 0; i < g_nthread; i++){
        args[i].tid     = i;
        args[i].cs_int1 = cs_int1;
        args[i].cs_int2 = cs_int2;
        args[i].cs_text = cs_text;
        args[i].errors  = 0;
        pthread_create(&threads[i], NULL, worker, &args[i]);
    }

    /* ── progress monitor ── */
    for(;;){
        struct timespec ts = {0, 200000000L};  /* 200 ms */
        nanosleep(&ts, NULL);
        int total_done = 0, all_done = 1;
        for(int i = 0; i < g_nthread; i++){
            int done = __atomic_load_n(&args[i].iters_done, __ATOMIC_RELAXED);
            total_done += done;
            if(done < g_niters) all_done = 0;
        }
        printf("\r  progress: %d / %d iters-thread    ",
               total_done, g_nthread * g_niters);
        fflush(stdout);
        if(all_done) break;
    }
    printf("\n");

    /* ── join ── */
    int total_errors = 0;
    for(int i = 0; i < g_nthread; i++){
        pthread_join(threads[i], NULL);
        total_errors += args[i].errors;
    }

    clock_gettime(CLOCK_MONOTONIC, &t1);
    double elapsed = (t1.tv_sec - t0.tv_sec) +
                     (t1.tv_nsec - t0.tv_nsec) * 1e-9;

    /* ── wynik ── */
    printf("\n");
    printf("  Czas:          %.2f s\n", elapsed);
    printf("  Iters łącznie: %d\n", g_nthread * g_niters);
    printf("  Zapytania:     %d\n", g_nthread * g_niters * 3);
    printf("\n");

    if(total_errors == 0){
        printf("╔══════════════════════════════════════════╗\n");
        printf("║  threadtest_ultra: PASS — 0 błędów       ║\n");
        printf("╚══════════════════════════════════════════╝\n");
    } else {
        printf("╔══════════════════════════════════════════╗\n");
        printf("║  threadtest_ultra: FAIL — %3d błędów     ║\n", total_errors);
        printf("╚══════════════════════════════════════════╝\n");
    }

    /* sprzątanie */
    remove(dbfile);
    free(threads);
    free(args);
    return total_errors ? 1 : 0;
}
