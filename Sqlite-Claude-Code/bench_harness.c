/*
** bench_harness.c -- minimalny harness CLI do benchmarku SQLite Ultra
**
** Zastepuje shell.c w buildach CI. Nie ma konfliktu definicji symboli
** bo jest kompilowany razem z sqlite3.c jako jedna para jednostek.
**
** Kompilacja:
**   gcc -O3 [flags] -I. sqlite3.c bench_harness.c -o sqlite3_bench -lpthread -lm
**
** Uzycie:
**   ./sqlite3_bench <db_path> <pragmas> <sql>          # tryb czasu (zgodny wstecz)
**   ./sqlite3_bench --digest <db> <pragmas> <sql>      # tryb odcisku wynikow
**   ./sqlite3_bench --exec  <db> <pragmas> <script>    # wykonaj WIELE polecen
**
** Kontrakt wyjscia (WAZNE -- patrz AUDIT_FIXES_2026-11-04.md):
**   tryb czasu  : stdout = jedna liczba "%.3f" (sekundy). Diagnostyka na stderr.
**   tryb digest : stdout = "DIGEST <hex16> ROWS <n> COLS <k>". NIC innego.
**                 Czas NIE trafia na stdout, wiec nie da sie go omyłkowo
**                 zahashowac i nazwac "parity".
**
** Odciski sa liczone po wartosciach wszystkich kolumn wszystkich wierszy,
** w kolejnosci zwracania przez kursor. Dwa rozne zestawy wynikow nie moga
** (praktycznie) dac tego samego odcisku. To jest bramka poprawnosci;
** porownywanie czasu NIA nie jest.
**
** Tryb --exec jest konieczny dla skryptow wielopoleceniowych. sqlite3_prepare_v2
** kompiluje TYLKO PIERWSZE polecenie i po cichu porzuca reszte, wiec budowanie
** bazy przez zwykly tryb czasu tworzylo pusta tabele (patrz
** AUDIT_FIXES_2026-11-04.md, usterka E). --exec uzywa sqlite3_exec, ktory
** wykonuje caly skrypt i raportuje pierwszy blad.
**
** Kazdy blad (open/pragma/prepare/step/exec) konczy sie kodem wyjscia != 0.
** Poprzednia wersja ignorowala rc z sqlite3_exec dla PRAGMA, przez co
** nieudane przygotowanie srodowiska moglo nie przerwac pomiaru.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "sqlite3.h"

static double wall_time(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* FNV-1a 64. Tani, deterministyczny, niezalezny od libc. */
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

int main(int argc, char **argv){
    int digest_mode = 0;
    int exec_mode = 0;
    int ai = 1;
    if(ai < argc && strcmp(argv[ai], "--digest") == 0){ digest_mode = 1; ai++; }
    else if(ai < argc && strcmp(argv[ai], "--exec") == 0){ exec_mode = 1; ai++; }

    if(argc - ai < 3){
        fprintf(stderr,
            "Usage: %s [--digest|--exec] <db> <pragmas> <sql>\n"
            "  db:      path or :memory:\n"
            "  pragmas: semicolon-separated PRAGMA statements (or empty \"\")\n"
            "  sql:     query to run\n", argv[0]);
        return 2;
    }
    const char *db_path = argv[ai];
    const char *pragmas = argv[ai+1];
    const char *sql     = argv[ai+2];

    sqlite3 *db = NULL;
    int rc = sqlite3_open(db_path, &db);
    if(rc != SQLITE_OK){
        fprintf(stderr, "open error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db);
        return 1;
    }

    /* PRAGMA: blad jest FATALNY. Poprzednio tylko wypisywal komunikat. */
    if(pragmas && pragmas[0]){
        char *errmsg = NULL;
        rc = sqlite3_exec(db, pragmas, NULL, NULL, &errmsg);
        if(rc != SQLITE_OK){
            fprintf(stderr, "pragma error (rc=%d): %s\n", rc,
                    errmsg ? errmsg : sqlite3_errmsg(db));
            sqlite3_free(errmsg);
            sqlite3_close(db);
            return 1;
        }
    }

    if(exec_mode){
        /* Caly skrypt przez sqlite3_exec: wykonuje wszystkie polecenia. */
        char *errmsg = NULL;
        double t0 = wall_time();
        rc = sqlite3_exec(db, sql, NULL, NULL, &errmsg);
        double el = wall_time() - t0;
        if(rc != SQLITE_OK){
            fprintf(stderr, "exec error (rc=%d): %s\n", rc,
                    errmsg ? errmsg : sqlite3_errmsg(db));
            sqlite3_free(errmsg);
            sqlite3_close(db);
            return 1;
        }
        sqlite3_close(db);
        printf("%.3f\n", el);
        fprintf(stderr, "exec ok: time: %.3fs\n", el);
        return 0;
    }

    sqlite3_stmt *stmt = NULL;
    rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if(rc != SQLITE_OK){
        fprintf(stderr, "prepare error: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db);
        return 1;
    }

    uint64_t h = 1469598103934665603ULL;
    long long rows = 0;
    int ncol = sqlite3_column_count(stmt);

    double t0 = wall_time();
    while((rc = sqlite3_step(stmt)) == SQLITE_ROW){
        rows++;
        if(!digest_mode && rows == 1 && ncol == 1){
            /* Pojedyncza wartosc: wypisz ja na stderr, zeby skrypty CI mogly
            ** twierdzic o WARTOSCI (np. count(*) po budowie bazy), a nie tylko
            ** o czasie. */
            const unsigned char *v = sqlite3_column_text(stmt, 0);
            if(v) fprintf(stderr, "result: %s\n", (const char*)v);
        }
        if(digest_mode){
            int c;
            h = fnv_u64(h, (uint64_t)rows);
            for(c=0;c<ncol;c++){
                int ty = sqlite3_column_type(stmt, c);
                h = fnv_u64(h, (uint64_t)ty);
                if(ty == SQLITE_NULL){
                    h = fnv_u64(h, 0);
                }else if(ty == SQLITE_BLOB){
                    const void *b = sqlite3_column_blob(stmt, c);
                    int n = sqlite3_column_bytes(stmt, c);
                    h = fnv_u64(h, (uint64_t)n);
                    if(n>0) h = fnv(h, b, (size_t)n);
                }else{
                    /* text/int/float -> kanoniczna postac tekstowa */
                    const unsigned char *v = sqlite3_column_text(stmt, c);
                    int n = sqlite3_column_bytes(stmt, c);
                    h = fnv_u64(h, (uint64_t)n);
                    if(n>0 && v) h = fnv(h, v, (size_t)n);
                }
            }
        }
    }
    double elapsed = wall_time() - t0;

    if(rc != SQLITE_DONE){
        fprintf(stderr, "step error (rc=%d): %s\n", rc, sqlite3_errmsg(db));
        sqlite3_finalize(stmt);
        sqlite3_close(db);
        return 1;
    }

    sqlite3_finalize(stmt);
    sqlite3_close(db);

    if(digest_mode){
        /* Jedyny wiersz na stdout. Zero czasu, zero przypadkowych danych. */
        printf("DIGEST %016llx ROWS %lld COLS %d\n",
               (unsigned long long)h, rows, ncol);
    }else{
        /* Zgodnosc wstecz: skrypty parsuja czas ze stdout. */
        printf("%.3f\n", elapsed);
        fprintf(stderr, "rows: %lld  cols: %d  time: %.3fs  digest: %016llx\n",
                rows, ncol, elapsed, (unsigned long long)h);
    }
    return 0;
}
