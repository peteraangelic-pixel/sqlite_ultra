/* b2_sortloc.c - what the SQLite patch actually does, isolated.
 *
 * Two sort implementations over N records of a wide table (64 B stride,
 * mimicking a real row: key + payload):
 *
 *   ptr   : qsort() over an array of pointers, comparator dereferences the
 *           scattered record to read its key.  <-- stock SQLite behaviour
 *   cmpct : one sequential pass to build {key, idx} (16 B) then qsort() the
 *           compact array, then one gather pass.      <-- ultra behaviour
 *
 * Part 2 tests idea #1 head-on: "reorder the data into a flat buffer first,
 * then compute".  We do R independent passes over a scrambled access pattern.
 * With R=1 the reorder pass cannot pay for itself; with R>1 it can.  That is
 * the whole content of the "L4 cache" idea -- and the reason it can only be
 * applied when the access pattern is known in advance and repeated.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

static double now(void){
  struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
  return t.tv_sec + 1e-9*t.tv_nsec;
}
static uint64_t sm_state;
static uint64_t sm_next(void){
  uint64_t z = (sm_state += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z>>30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z>>27)) * 0x94D049BB133111EBULL;
  return z ^ (z>>31);
}

typedef struct { int64_t key; char pad[56]; } Rec;     /* 64 B row */
typedef struct { int64_t key; int32_t idx; int32_t pad; } K; /* 16 B */

static int cmp_ptr(const void*a,const void*b){
  const Rec *x = *(const Rec* const*)a;
  const Rec *y = *(const Rec* const*)b;
  return (x->key > y->key) - (x->key < y->key);
}
static int cmp_k(const void*a,const void*b){
  const K *x=a,*y=b;
  return (x->key > y->key) - (x->key < y->key);
}

static void part1(void){
  printf("\n## Part 1: sort a wide table (64 B rows), pointer-qsort vs compact-qsort\n");
  printf("%-9s %-6s %11s %11s %8s %12s %12s\n",
         "rows","MB_raw","ptr_ms","cmpct_ms","speedup","ptr_GBtouch","cmpct_GBtouch");
  size_t Ns[] = {100000, 500000, 2000000, 5000000, 10000000};
  for(int s=0;s<5;s++){
    size_t N = Ns[s];
    Rec *rec = aligned_alloc(64, N*sizeof(Rec));
    Rec **pp = malloc(N*sizeof(Rec*));
    K *kk = aligned_alloc(64, N*sizeof(K));
    sm_state = 999+N;
    for(size_t i=0;i<N;i++){
      rec[i].key = (int64_t)(sm_next() & 0xFFFFFFF);
      memset(rec[i].pad,0xAB,56);
      pp[i] = &rec[i];
    }
    double t0=now(); qsort(pp,N,sizeof(Rec*),cmp_ptr); double t1=now();
    for(size_t i=0;i<N;i++){ kk[i].key = rec[i].key; kk[i].idx=(int32_t)i; }
    double t2=now(); qsort(kk,N,sizeof(K),cmp_k); double t3=now();
    /* gather as a separate measurable phase, but SQLite must do it too,
       so we report sort-only and sort+gather separately in the doc */
    int64_t sum=0;
    double t4=now(); for(size_t i=0;i<N;i++) sum += rec[kk[i].idx].key; double t5=now();
    (void)sum;
    double ptr_ms   = (t1-t0)*1e3;
    double cmp_ms   = (t3-t2)*1e3 + (t5-t4)*1e3;
    /* random-access comparison count approximation: n log2 n touches of a
       64 B line = 64 B each; compact touches 16 B of the key array */
    double lg = 0; { size_t m=N; while(m>1){ m>>=1; lg+=1; } }
    printf("%-9zu %-6.1f %11.1f %11.1f %8.2fx %12.0f %12.0f\n",
           N, N*64.0/1048576.0, ptr_ms, cmp_ms, ptr_ms/cmp_ms,
           N*lg*64/1e9, N*lg*16/1e9);
    fflush(stdout);
    free(rec); free(pp); free(kk);
  }
  printf("# GBtouch = bytes the comparator stream is expected to touch\n");
  printf("# (n*log2(n) touches x 64 B scattered vs x 16 B compact) - why it wins\n");
}

static void part2(void){
  printf("\n## Part 2: idea #1 -- 'reorder into a flat buffer, then compute'\n");
  printf("%-10s %-4s %10s %12s %12s %10s\n",
         "wset","R","direct_ms","reorder_ms","reorder+go","verdict");
  size_t bytes[] = { 16u<<20, 64u<<20, 256u<<20 };
  int Rs[] = {1,2,4,8};
  for(int s=0;s<3;s++){
    size_t nb = bytes[s];
    size_t n = nb/sizeof(int64_t);
    int64_t *data = aligned_alloc(64,n*sizeof(int64_t));
    int64_t *stg  = aligned_alloc(64,n*sizeof(int64_t));
    int32_t *idx  = aligned_alloc(64,n*sizeof(int32_t));
    if(!data||!stg||!idx){ printf("# skip %zu MB (alloc)\n", nb>>20); continue; }
    sm_state = 4242+n;
    for(size_t i=0;i<n;i++){ data[i]=(int64_t)(sm_next()&0xFFFF); idx[i]=(int32_t)i; }
    for(size_t i=n-1;i>0;i--){ size_t j=(size_t)(sm_next()%(uint64_t)(i+1));
      int32_t t=idx[i]; idx[i]=idx[j]; idx[j]=t; }
    volatile int64_t sink=0;
    for(int r_i=0;r_i<4;r_i++){
      int R = Rs[r_i];
      /* direct: R passes of scrambled gather */
      double t0=now();
      int64_t acc=0;
      for(int r=0;r<R;r++) for(size_t i=0;i<n;i++) acc += data[idx[i]];
      double t1=now();
      sink+=acc;
      /* reorder once into staged (sequential write, scrambled read), then
         R purely sequential passes over the staged buffer */
      double t2=now();
      for(size_t i=0;i<n;i++) stg[i] = data[idx[i]];
      acc=0;
      for(int r=0;r<R;r++) for(size_t i=0;i<n;i++) acc += stg[i];
      double t3=now();
      sink+=acc;
      double d=(t1-t0)*1e3, rr=(t3-t2)*1e3;
      printf("%-10zu %-4d %10.1f %12.1f %12.1f %9.2fx\n",
             n*8>>20, R, d, rr, rr, d/rr);
      fflush(stdout);
    }
    free(data); free(stg); free(idx);
  }
  printf("# reorder+go = (reorder pass + R sequential passes) in one column\n");
  printf("# ratio >1 => staging wins; it only wins because the SAME pattern\n");
  printf("# is reused R times, i.e. the reorder cost is amortised.\n");
}

int main(void){
  part1();
  part2();
  return 0;
}
