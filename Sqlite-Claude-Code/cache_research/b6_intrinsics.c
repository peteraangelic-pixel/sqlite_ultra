/* b6_intrinsics.c - clean SIMD width measurement.
 * One operation only: accumulate 4 independent vector registers (to hide
 * latency), 8 elements per register per iteration. Nothing else is timed.
 * Reports Gop/s and ops/cycle, so lanes x clock is directly readable.
 *
 * Explicit intrinsics => the compiler cannot silently scalarise or fuse
 * anything, which is what ruined the auto-vectorised version of this test.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <immintrin.h>

static double now(void){
  struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
  return t.tv_sec+1e-9*t.tv_nsec;
}
#define SINK(v) __asm__ __volatile__("" :: "x"(v) : "memory")

static double gops(double ops,double secs){ return ops/secs/1e9; }

int main(void){
  const size_t N = 4096;            /* 16 KB per array: L1 resident */
  const int REPS = 20000;
  int32_t *i32a = aligned_alloc(64,N*4);
  float   *f32a = aligned_alloc(64,N*4);
  double  *f64a = aligned_alloc(64,N*8);
  for(size_t i=0;i<N;i++){ i32a[i]=1; f32a[i]=1.0f; f64a[i]=1.0; }

  double clk = 2.6e9;               /* nominal, for ops/cycle column */
  printf("# b6_intrinsics: N=%zu elements, %d reps, L1 resident\n",N,REPS);
  printf("%-34s %10s %10s %8s\n","kernel","Gop/s","ops/cycle","lanes");

  /* ---- SSE2 int32 x4 ---- */
  { double t0=now(); int64_t s=0;
    __m128i a0=_mm_set1_epi32(1),a1=a0,a2=a0,a3=a0;
    for(int r=0;r<REPS;r++) for(size_t i=0;i+15<N;i+=16){
      a0=_mm_add_epi32(a0,_mm_load_si128((__m128i*)(i32a+i)));
      a1=_mm_add_epi32(a1,_mm_load_si128((__m128i*)(i32a+i+4)));
      a2=_mm_add_epi32(a2,_mm_load_si128((__m128i*)(i32a+i+8)));
      a3=_mm_add_epi32(a3,_mm_load_si128((__m128i*)(i32a+i+12)));
    }
    a0=_mm_add_epi32(_mm_add_epi32(a0,a1),_mm_add_epi32(a2,a3)); SINK(a0);
    double t1=now(); s=(long)REPS*N; s=s; 
    printf("%-34s %10.2f %10.2f %8d\n","SSE2   int32 add",gops((double)REPS*N,t1-t0),gops((double)REPS*N,t1-t0)*1e9/clk,4); }

  /* ---- SSE fp32 mul+add ---- */
  { double t0=now();
    __m128 a0=_mm_set1_ps(1),a1=a0,a2=a0,a3=a0;
    for(int r=0;r<REPS;r++) for(size_t i=0;i+15<N;i+=16){
      a0=_mm_add_ps(a0,_mm_load_ps(f32a+i));
      a1=_mm_add_ps(a1,_mm_load_ps(f32a+i+4));
      a2=_mm_add_ps(a2,_mm_load_ps(f32a+i+8));
      a3=_mm_add_ps(a3,_mm_load_ps(f32a+i+12));
    }
    a0=_mm_add_ps(_mm_add_ps(a0,a1),_mm_add_ps(a2,a3)); SINK(a0);
    double t1=now();
    printf("%-34s %10.2f %10.2f %8d\n","SSE    fp32 add",gops((double)REPS*N,t1-t0),gops((double)REPS*N,t1-t0)*1e9/clk,4); }

  /* ---- AVX2 int32 x8 ---- */
  { double t0=now();
    __m256i a0=_mm256_set1_epi32(1),a1=a0,a2=a0,a3=a0;
    for(int r=0;r<REPS;r++) for(size_t i=0;i+31<N;i+=32){
      a0=_mm256_add_epi32(a0,_mm256_load_si256((__m256i*)(i32a+i)));
      a1=_mm256_add_epi32(a1,_mm256_load_si256((__m256i*)(i32a+i+8)));
      a2=_mm256_add_epi32(a2,_mm256_load_si256((__m256i*)(i32a+i+16)));
      a3=_mm256_add_epi32(a3,_mm256_load_si256((__m256i*)(i32a+i+24)));
    }
    a0=_mm256_add_epi32(_mm256_add_epi32(a0,a1),_mm256_add_epi32(a2,a3)); SINK(a0);
    double t1=now();
    printf("%-34s %10.2f %10.2f %8d\n","AVX2   int32 add",gops((double)REPS*N,t1-t0),gops((double)REPS*N,t1-t0)*1e9/clk,8); }

  /* ---- AVX2 fp32 FMA ---- */
#ifdef __FMA__
  { double t0=now();
    __m256 a0=_mm256_set1_ps(1),a1=a0,a2=a0,a3=a0;
    for(int r=0;r<REPS;r++) for(size_t i=0;i+31<N;i+=32){
      a0=_mm256_fmadd_ps(_mm256_load_ps(f32a+i),   _mm256_set1_ps(1.0000001f), a0);
      a1=_mm256_fmadd_ps(_mm256_load_ps(f32a+i+8), _mm256_set1_ps(1.0000001f), a1);
      a2=_mm256_fmadd_ps(_mm256_load_ps(f32a+i+16),_mm256_set1_ps(1.0000001f), a2);
      a3=_mm256_fmadd_ps(_mm256_load_ps(f32a+i+24),_mm256_set1_ps(1.0000001f), a3);
    }
    a0=_mm256_add_ps(_mm256_add_ps(a0,a1),_mm256_add_ps(a2,a3)); SINK(a0);
    double t1=now();
    double fl=(double)REPS*N*2.0;
    printf("%-34s %10.2f %10.2f %8d\n","AVX2   fp32 FMA (2 flops)",fl/(t1-t0)/1e9,fl/(t1-t0)/clk,8); }
#endif

  /* ---- AVX2 fp64 FMA ---- */
#ifdef __FMA__
  { double t0=now();
    __m256d a0=_mm256_set1_pd(1),a1=a0,a2=a0,a3=a0;
    for(int r=0;r<REPS;r++) for(size_t i=0;i+15<N;i+=16){
      a0=_mm256_fmadd_pd(_mm256_load_pd(f64a+i),   _mm256_set1_pd(1.0000001), a0);
      a1=_mm256_fmadd_pd(_mm256_load_pd(f64a+i+4), _mm256_set1_pd(1.0000001), a1);
      a2=_mm256_fmadd_pd(_mm256_load_pd(f64a+i+8), _mm256_set1_pd(1.0000001), a2);
      a3=_mm256_fmadd_pd(_mm256_load_pd(f64a+i+12),_mm256_set1_pd(1.0000001), a3);
    }
    a0=_mm256_add_pd(_mm256_add_pd(a0,a1),_mm256_add_pd(a2,a3)); SINK(a0);
    double t1=now();
    double fl=(double)REPS*N*2.0;
    printf("%-34s %10.2f %10.2f %8d\n","AVX2   fp64 FMA (2 flops)",fl/(t1-t0)/1e9,fl/(t1-t0)/clk,4); }
#endif

  /* ---- AVX-512 fp32 FMA ---- */
#ifdef __AVX512F__
  { double t0=now();
    __m512 a0=_mm512_set1_ps(1),a1=a0,a2=a0,a3=a0;
    for(int r=0;r<REPS;r++) for(size_t i=0;i+63<N;i+=64){
      a0=_mm512_fmadd_ps(_mm512_load_ps(f32a+i),   _mm512_set1_ps(1.0000001f), a0);
      a1=_mm512_fmadd_ps(_mm512_load_ps(f32a+i+16),_mm512_set1_ps(1.0000001f), a1);
      a2=_mm512_fmadd_ps(_mm512_load_ps(f32a+i+32),_mm512_set1_ps(1.0000001f), a2);
      a3=_mm512_fmadd_ps(_mm512_load_ps(f32a+i+48),_mm512_set1_ps(1.0000001f), a3);
    }
    a0=_mm512_add_ps(_mm512_add_ps(a0,a1),_mm512_add_ps(a2,a3)); SINK(a0);
    double t1=now();
    double fl=(double)REPS*N*2.0;
    printf("%-34s %10.2f %10.2f %8d\n","AVX-512 fp32 FMA (2 flops)",fl/(t1-t0)/1e9,fl/(t1-t0)/clk,16); }
#endif

  printf("\n# 'lanes' = elements per instruction. ops/cycle ~ lanes x ports.\n");
  printf("# These are pure ALU numbers with data already in L1.\n");
  return 0;
}
