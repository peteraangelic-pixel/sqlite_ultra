/* b1_locality.c - cache hierarchy & access-pattern scaling.
 *
 * Measures ns/element for three access patterns over a growing working set:
 *   seq    : linear scan (HW prefetcher friendly, bandwidth bound)
 *   gather : data[idx[i]] with a random permutation index stream
 *            (index stream is sequential -> prefetchable, data stream is not)
 *   chase  : linked-list pointer chase (one dependent load per element)
 *
 * Purpose: establish the ceiling of what ANY data-layout trick can buy.
 * If a pattern is already `seq`, layout reorganisation has nothing to win.
 * If a pattern is `chase`, the win comes from turning it into `seq`, not
 * from putting it into a "bigger cache".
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

/* splitmix64 - cheap deterministic PRNG */
static uint64_t sm_state;
static uint64_t sm_next(void){
  uint64_t z = (sm_state += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z>>30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z>>27)) * 0x94D049BB133111EBULL;
  return z ^ (z>>31);
}

int main(int argc,char**argv){
  int reps = argc>1?atoi(argv[1]):5;
  size_t sizes[] = {
    256u<<10, 1u<<20, 4u<<20, 16u<<20, 48u<<20, 128u<<20, 256u<<20
  };
  int ns = (int)(sizeof(sizes)/sizeof(sizes[0]));

  printf("# b1_locality: L1d=48K L2=1280K L3=55296K, 2 HT threads/1 core\n");
  printf("%-10s %-10s %12s %10s %10s %10s\n",
         "wset","elems","MB","seq_ns","gather_ns","chase_ns");

  for(int s=0;s<ns;s++){
    size_t bytes = sizes[s];
    size_t n = bytes/sizeof(int64_t);
    int64_t *data = aligned_alloc(64, n*sizeof(int64_t));
    int32_t *idx  = aligned_alloc(64, n*sizeof(int32_t));
    int32_t *nxt  = aligned_alloc(64, n*sizeof(int32_t));
    if(!data||!idx||!nxt){ fprintf(stderr,"alloc fail at %zu MB\n",bytes>>20); return 1; }

    /* init data */
    sm_state = 0x12345678ULL + n;
    for(size_t i=0;i<n;i++) data[i] = (int64_t)(sm_next() & 0xFFFF);

    /* random permutation idx[] = perm(0..n-1) via Fisher-Yates */
    for(size_t i=0;i<n;i++) idx[i] = (int32_t)i;
    for(size_t i=n-1;i>0;i--){
      size_t j = (size_t)(sm_next() % (uint64_t)(i+1));
      int32_t t = idx[i]; idx[i]=idx[j]; idx[j]=t;
    }
    /* linked list over the same permutation: nxt[perm_order[i]] = perm_order[i+1] */
    for(size_t i=0;i+1<n;i++) nxt[idx[i]] = idx[i+1];
    nxt[idx[n-1]] = idx[0];

    /* ---- seq ---- */
    double best_seq = 1e9;
    volatile int64_t sink=0;
    for(int r=0;r<reps;r++){
      int64_t acc=0;
      double t0=now();
      for(size_t i=0;i<n;i++) acc += data[i];
      double t1=now();
      sink+=acc;
      if(t1-t0<best_seq) best_seq=t1-t0;
    }

    /* ---- gather ---- */
    double best_g = 1e9;
    for(int r=0;r<reps;r++){
      int64_t acc=0;
      double t0=now();
      for(size_t i=0;i<n;i++) acc += data[idx[i]];
      double t1=now();
      sink+=acc;
      if(t1-t0<best_g) best_g=t1-t0;
    }

    /* ---- chase: dependent loads ---- */
    double best_c = 1e9;
    for(int r=0;r<reps;r++){
      int64_t acc=0;
      int32_t cur=0;
      double t0=now();
      for(size_t i=0;i<n;i++){
        cur = nxt[cur];
        acc += cur;            /* keep the chain alive, no reordering possible */
      }
      double t1=now();
      sink+=acc;
      if(t1-t0<best_c) best_c=t1-t0;
    }

    printf("%-10zu %-10zu %12.1f %10.2f %10.2f %10.2f\n",
           bytes>>10, n, bytes/1048576.0,
           best_seq/n*1e9, best_g/n*1e9, best_c/n*1e9);
    fflush(stdout);
    free(data); free(idx); free(nxt);
  }
  printf("# note: 'chase' ns is DRAM latency bound; 'seq' ns is bandwidth bound.\n");
  return 0;
}
