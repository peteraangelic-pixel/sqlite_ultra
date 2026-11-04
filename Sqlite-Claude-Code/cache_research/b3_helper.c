/* b3_helper.c - idea #2: a dedicated core/thread that "prepares data"
 * for another thread, in the style of SQLite's worker threads.
 *
 * A) dependent pointer chase, 1 chain        -> pure latency, MLP = 1
 * B) K independent chains, 1 thread          -> shows memory-level parallelism
 * C) same work split over 2 threads (HT)     -> shows the real reason
 *                                               SQLite's thread path is faster
 * D) helper thread dedicating itself to prefetching the chain that the main
 *    thread is chasing, main does P cycles of payload per node
 * E) cost of a spinning helper on a compute-bound main loop (HT issue theft)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <sched.h>

static double now(void){
  struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
  return t.tv_sec + 1e-9*t.tv_nsec;
}
static uint64_t sm_state;
static uint64_t sm_next(void){
  uint64_t z=(sm_state+=0x9E3779B97F4A7C15ULL);
  z=(z^(z>>30))*0xBF58476D1CE4E5B9ULL;
  z=(z^(z>>27))*0x94D049BB133111EBULL;
  return z^(z>>31);
}
static void pin(int cpu){
  cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu,&s);
  pthread_setaffinity_np(pthread_self(),sizeof(s),&s);
}

#define NODES (8u<<20)          /* 32 MB of int32 -> definitely out of L3? no,
                                   L3 is 54 MB, so use 32 MB to sit inside L3
                                   and 256 MB variant for DRAM. We use two
                                   working sets to show both regimes. */
static int32_t *nxtA, *nxtB;
static size_t  nNodes;

/* ---------- A: single dependent chain ---------- */
static double bench_single_chain(long steps){
  int32_t cur=0; int64_t acc=0;
  double t0=now();
  for(long i=0;i<steps;i++){ cur=nxtA[cur]; acc+=cur; }
  double t1=now();
  __asm__ __volatile__("" : : "r"(acc) : "memory");
  return (t1-t0)/steps*1e9;
}

/* ---------- B: K independent chains in one thread ---------- */
static double bench_multi_chain(long steps,int K){
  int32_t cur[16]; int64_t acc=0;
  for(int k=0;k<K;k++) cur[k]= (int32_t)((size_t)k*(nNodes/(size_t)K));
  double t0=now();
  for(long i=0;i<steps;i++)
    for(int k=0;k<K;k++){ cur[k]=nxtA[cur[k]]; acc+=cur[k]; }
  double t1=now();
  __asm__ __volatile__("" : : "r"(acc) : "memory");
  return (t1-t0)/(steps*K)*1e9;
}

/* ---------- C: two threads, half the chains each ---------- */
typedef struct { int K; int start; long steps; double ns; } Job;
static void* worker(void*p){
  Job*j=p; pin(1);
  int32_t cur[16]; int64_t acc=0;
  for(int k=0;k<j->K;k++) cur[k]=(int32_t)((size_t)(j->start+k)*(nNodes/(size_t)(2*j->K)));
  double t0=now();
  for(long i=0;i<j->steps;i++)
    for(int k=0;k<j->K;k++){ cur[k]=nxtA[cur[k]]; acc+=cur[k]; }
  double t1=now();
  j->ns=(t1-t0)/(j->steps*j->K)*1e9;
  __asm__ __volatile__("" : : "r"(acc) : "memory");
  return NULL;
}

/* ---------- D: helper thread prefetches while main chases + computes ---- */
static volatile int helper_run, helper_stop;
static volatile int32_t helper_pos;
static long helper_steps;

static void* prefetch_helper(void*arg){
  (void)arg; pin(1);
  int32_t cur = helper_pos;
  while(!helper_run) { }
  while(!helper_stop){
    /* walk the chain and prefetch one node ahead of where main is heading */
    int32_t n1 = nxtA[cur];
    __builtin_prefetch(&nxtA[n1],0,3);
    cur = n1;
    if(cur==0) cur=nxtA[cur];
  }
  return NULL;
}

static double bench_chase_payload(long steps,long payload_iters,int use_helper){
  int32_t cur=0; int64_t acc=0; volatile int64_t burn=1;
  pthread_t th;
  if(use_helper){
    helper_stop=0; helper_run=0; helper_pos=0;
    pthread_create(&th,NULL,prefetch_helper,NULL);
    __sync_synchronize(); helper_run=1;
  }
  double t0=now();
  for(long i=0;i<steps;i++){
    cur = nxtA[cur];
    acc += cur;
    for(long b=0;b<payload_iters;b++) burn = burn*1103515245 + 12345;
  }
  double t1=now();
  if(use_helper){ helper_stop=1; pthread_join(th,NULL); }
  __asm__ __volatile__("" : : "r"(acc) : "memory");
  (void)burn;
  return (t1-t0)/steps*1e9;
}

/* ---------- E: spinning helper steals issue slots ---------- */
static double bench_compute(long iters){
  volatile double x=1.0;
  double t0=now();
  for(long i=0;i<iters;i++) x = x*1.0000001 + 1e-9;
  double t1=now();
  __asm__ __volatile__("" : : "r"((double)x) : "memory");
  return t1-t0;
}
static volatile int spin_stop;
static void* spinner(void*arg){ (void)arg; pin(1);
  while(!spin_stop) __sync_fetch_and_add((int*)arg,1);
  return NULL; }

int main(int argc,char**argv){
  int ws_mb = argc>1?atoi(argv[1]):256;
  nNodes = (size_t)ws_mb*1024*1024/4;
  nxtA = aligned_alloc(64,(nNodes+1)*4);
  nxtB = aligned_alloc(64,(nNodes+1)*4);
  sm_state=777+nNodes;
  /* build one random cycle: perm = shuffled 0..n-1, nxt[perm[i]] = perm[i+1] */
  for(size_t i=0;i<nNodes;i++) nxtB[i]=(int32_t)i;
  for(size_t i=nNodes-1;i>0;i--){
    size_t j=(size_t)(sm_next()%(uint64_t)(i+1));
    int32_t t=nxtB[i]; nxtB[i]=nxtB[j]; nxtB[j]=t;
  }
  for(size_t i=0;i+1<nNodes;i++) nxtA[nxtB[i]]=nxtB[i+1];
  nxtA[nxtB[nNodes-1]]=0;

  printf("# b3_helper: working set %d MB, 2 HT threads on 1 physical core\n",ws_mb);

  long steps = (long)nNodes/4;
  double ns1 = bench_single_chain(steps);
  printf("\nA) dependent chase, 1 chain      : %8.1f ns/load  (MLP=1)\n",ns1);
  for(int K=2;K<=8;K*=2){
    double ns = bench_multi_chain(steps/2,K);
    printf("B) %d independent chains, 1 thread: %8.1f ns/load  (eff. %.2fx)\n",
           K,ns,ns1/ns);
  }

  /* C: two threads X chains each */
  for(int K=2;K<=4;K*=2){
    Job a={K,0,steps/4,0}, b={K,K,steps/4,0};
    pthread_t t; pthread_create(&t,NULL,worker,&b);
    pin(0);
    /* run main as its own job */
    {
      int32_t cur[16]; int64_t acc=0;
      for(int k=0;k<K;k++) cur[k]=(int32_t)((size_t)(a.start+k)*(nNodes/(size_t)(2*K)));
      double t0=now();
      for(long i=0;i<a.steps;i++)
        for(int k=0;k<K;k++){ cur[k]=nxtA[cur[k]]; acc+=cur[k]; }
      double t1=now(); a.ns=(t1-t0)/(a.steps*K)*1e9;
      __asm__ __volatile__("" : : "r"(acc) : "memory");
    }
    pthread_join(t,NULL);
    printf("C) %d chains/thread x 2 threads  : %8.1f / %8.1f ns/load each (eff %.2fx of A)\n",
           2*K,a.ns,b.ns,ns1/((a.ns+b.ns)/2));
  }

  printf("\nD) main chases + P cycles payload, helper thread prefetching ahead\n");
  printf("   %-8s %14s %14s %8s\n","payload","no_helper_ns","helper_ns","delta");
  long P[] = {0,20,100,400};
  for(int i=0;i<4;i++){
    long st = (long)nNodes/8;
    double w0 = bench_chase_payload(st,P[i],0);
    double w1 = bench_chase_payload(st,P[i],1);
    printf("   %-8ld %14.1f %14.1f %7.2fx\n",P[i],w0,w1,w0/w1);
    fflush(stdout);
  }

  printf("\nE) compute-bound main thread, helper spinning on the HT sibling\n");
  long it = 200000000L;
  double c0 = bench_compute(it);
  volatile int cnt=0; pthread_t sp;
  spin_stop=0; pthread_create(&sp,NULL,spinner,(void*)&cnt);
  double c1 = bench_compute(it);
  spin_stop=1; pthread_join(sp,NULL);
  printf("   alone: %.2f ms | with spinning sibling: %.2f ms | penalty %.1f%%\n",
         c0*1e3,c1*1e3,(c1/c0-1)*100);
  return 0;
}
