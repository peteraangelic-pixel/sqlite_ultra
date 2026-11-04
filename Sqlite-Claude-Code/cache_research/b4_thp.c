/* b4_thp.c - the one OS-level lever that generalises to every program:
 * huge pages. Same pointer-chase workload, same data, only the page size
 * backing it differs. Also reports page-walk cost implicitly.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>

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
static long anon_huge_kb(void){
  FILE*f=fopen("/proc/meminfo","r"); char line[256]; long v=-1;
  if(!f) return -1;
  while(fgets(line,sizeof line,f)) if(!strncmp(line,"AnonHugePages:",14)) sscanf(line+14,"%ld",&v);
  fclose(f); return v;
}

static double run(int mb,int huge){
  size_t n=(size_t)mb*1024*1024/4;
  size_t bytes=n*4;
  int32_t *a=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  if(a==MAP_FAILED){perror("mmap");return -1;}
  if(huge && madvise(a,bytes,MADV_HUGEPAGE)!=0) perror("madvise");
  /* perm cycle */
  for(size_t i=0;i<n;i++) a[i]=(int32_t)i;
  sm_state=31337+n;
  for(size_t i=n-1;i>0;i--){size_t j=(size_t)(sm_next()%(uint64_t)(i+1));
    int32_t t=a[i];a[i]=a[j];a[j]=t;}
  int32_t *nx=malloc(bytes);
  for(size_t i=0;i+1<n;i++) nx[a[i]]=a[i+1];
  nx[a[n-1]]=0;
  /* warm it */
  int32_t cur=0; volatile int32_t s=0;
  for(size_t i=0;i<n;i++){cur=nx[cur]; s+=cur;}
  long steps=(long)n/2;
  cur=0; int64_t acc=0;
  double t0=now();
  for(long i=0;i<steps;i++){cur=nx[cur];acc+=cur;}
  double t1=now();
  __asm__ __volatile__(""::"r"(acc):"memory");
  printf("  %s: %7.1f ns/load  (AnonHugePages=%ld kB)\n",
         huge?"MADV_HUGEPAGE":"4 KiB pages  ",(t1-t0)/steps*1e9,anon_huge_kb());
  munmap(a,bytes); free(nx);
  return (t1-t0)/steps*1e9;
}

int main(void){
  printf("# b4_thp: dependent pointer chase, 1 chain, TLB pressure test\n");
  int mbs[]={16,64,256};
  for(int i=0;i<3;i++){
    printf("working set %d MB (pages: %d x 4K, %d x 2M)\n",
           mbs[i], mbs[i]*256, mbs[i]/2);
    double a=run(mbs[i],0);
    double b=run(mbs[i],1);
    printf("  -> huge pages gain: %.2fx\n\n",a/b);
    fflush(stdout);
  }
  return 0;
}
