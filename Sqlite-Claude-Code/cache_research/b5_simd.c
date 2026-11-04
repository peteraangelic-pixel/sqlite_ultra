/* b5_simd.c  (v2) - two separate questions, two separate experiments.
 *
 * PART 1  "does reordering data help?"   -> element throughput, AoS vs SoA.
 *         Same number of particles, same useful work. AoS streams 16 B per
 *         particle to use 4 B; SoA streams 4 B.  When the array is bigger
 *         than LLC you are bandwidth bound, so SoA wins ~4x. That is the
 *         real, honest version of "put data in a CPU-friendly layout".
 *
 * PART 2  "does SIMD width help?"        -> GFLOP/s at L1, compute bound.
 *         int32 / int64 / float / double, scalar vs auto-vectorised
 *         (SSE2, AVX2, AVX-512 depending on the build).
 *         Then the same kernel at 256 MB to show the bandwidth wall.
 *
 * Builds:
 *   gcc -O2 -fno-tree-vectorize -o b5_scalar b5_simd.c
 *   gcc -O2 -march=x86-64-v2 -ffast-math -o b5_sse    b5_simd.c
 *   gcc -O2 -march=x86-64-v3 -ffast-math -o b5_avx2   b5_simd.c
 *   gcc -O2 -march=x86-64-v4 -ffast-math -o b5_avx512 b5_simd.c
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

static double now(void){
  struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
  return t.tv_sec+1e-9*t.tv_nsec;
}
static uint64_t sm_state;
static uint64_t sm_next(void){
  uint64_t z=(sm_state+=0x9E3779B97F4A7C15ULL);
  z=(z^(z>>30))*0xBF58476D1CE4E5B9ULL;
  z=(z^(z>>27))*0x94D049BB133111EBULL;
  return z^(z>>31);
}
static void* xalloc(size_t b){ return aligned_alloc(64,(b+63)&~(size_t)63); }

typedef struct { float x,y,z,w; } P4;

#define SINK(v) __asm__ __volatile__("" :: "r"(v) : "memory")

/* ---------------- PART 1 ---------------- */
static double part1(size_t n,int reps){
  P4     *aos = xalloc(n*16);
  float  *sx  = xalloc(n*4);
  float  *sy  = xalloc(n*4);
  float  *sz  = xalloc(n*4);
  float  *sw  = xalloc(n*4);
  for(size_t i=0;i<n;i++){ aos[i].x=1.0f;aos[i].y=2.0f;aos[i].z=3.0f;aos[i].w=4.0f;
                           sx[i]=1.0f;sy[i]=2.0f;sz[i]=3.0f;sw[i]=4.0f; }
  double ba=1e9,bs=1e9;
  for(int r=0;r<reps;r++){
    float s=0; double t0=now();
    for(size_t i=0;i<n;i++) s+=aos[i].x;
    double t1=now(); SINK(s);
    if(t1-t0<ba) ba=t1-t0;
    float t=0; t0=now();
    for(size_t i=0;i<n;i++) t+=sx[i];
    t1=now(); SINK(t);
    if(t1-t0<bs) bs=t1-t0;
  }
  printf("  %-8s elements=%zu (%.0f MB)\n","",n,0.0);
  printf("    AoS 16B/particle : %8.1f Melem/s   (%6.1f GB/s streamed)\n",
         n/ba/1e6, n*16.0/ba/1e9);
  printf("    SoA  4B/particle : %8.1f Melem/s   (%6.1f GB/s streamed)\n",
         n/bs/1e6, n*4.0/bs/1e9);
  printf("    -> layout gain   : %8.2fx  (bandwidth-limited regime)\n", ba/bs);
  double g=ba/bs;
  free(aos);free(sx);free(sy);free(sz);free(sw);
  return g;
}

/* ---------------- PART 2 ---------------- */
/* compute-bound: y[i] = y[i]*3 + 1 style, accumulated in 4 lanes to break
   the dependency chain -> measures real ALU throughput, not latency. */
#define MK_FLOOP(T,NAME)                                                \
static double NAME(T *a,size_t n,int reps){                             \
  double best=1e9;                                                      \
  for(int r=0;r<reps;r++){                                              \
    T y0=1,y1=2,y2=3,y3=4;                                              \
    double t0=now();                                                    \
    for(size_t i=0;i+3<n;i+=4){                                         \
      y0=y0*a[i]+(T)1; y1=y1*a[i+1]+(T)1;                               \
      y2=y2*a[i+2]+(T)1; y3=y3*a[i+3]+(T)1;                             \
    }                                                                   \
    double t1=now(); SINK(y0);SINK(y1);SINK(y2);SINK(y3);               \
    if(t1-t0<best)best=t1-t0;                                           \
  }                                                                     \
  return (double)n*2.0/best/1e9;   /* 1 mul + 1 add per element */      \
}

MK_FLOOP(int32_t,i32)
MK_FLOOP(int64_t,i64)
MK_FLOOP(float,  f32)
MK_FLOOP(double, f64)

static void part2(size_t n,int reps,const char*tag){
  int32_t *a32=xalloc(n*4); int64_t*a64=xalloc(n*8);
  float   *f32a=xalloc(n*4); double *f64a=xalloc(n*8);
  for(size_t i=0;i<n;i++){ a32[i]=2;a64[i]=2; f32a[i]=1.0000001f; f64a[i]=1.0000001; }
  printf("  L1-resident, n=%zu (%.1f MB per array)\n",n,n*4/1048576.0);
  printf("    int32  %8.2f Gop/s\n", i32(a32,n,reps));
  printf("    int64  %8.2f Gop/s\n", i64(a64,n,reps));
  printf("    float  %8.2f Gop/s\n", f32(f32a,n,reps));
  printf("    double %8.2f Gop/s\n", f64(f64a,n,reps));
  free(a32);free(a64);free(f32a);free(f64a);
}

int main(void){
  printf("# b5_simd v2  build=%s\n",
#ifdef __AVX512F__
    "AVX-512"
#elif defined(__AVX2__)
    "AVX2"
#elif defined(__SSE4_2__)
    "SSE4.2"
#else
    "baseline (SSE2, no autovec)"
#endif
  );
#ifdef __FAST_MATH__
  printf("# -ffast-math ON\n");
#else
  printf("# -ffast-math OFF\n");
#endif

  printf("\n## PART 1: layout (AoS vs SoA), same useful work\n");
  printf("### working set ~2 MB (L2 is 1.25 MB)\n");  part1(128*1024,5);
  printf("### working set ~40 MB (inside L3 = 54 MB)\n"); part1(2560*1024,3);
  printf("### working set ~400 MB (DRAM)\n");            part1(25600*1024,2);

  printf("\n## PART 2: SIMD width vs numeric type, compute bound\n");
  part2(16*1024,200,"L1");
  return 0;
}
