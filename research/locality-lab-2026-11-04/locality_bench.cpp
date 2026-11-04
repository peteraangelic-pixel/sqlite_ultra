#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <immintrin.h>
#include <cpuid.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

struct alignas(32) Item { unsigned char bytes[32]; };
struct alignas(64) Record { Item hot; unsigned char pad[32]; uint32_t next; unsigned char tail[60]; };
static_assert(sizeof(Record)==128 && sizeof(Item)==32);
static volatile double sink=0;
static std::atomic<int> affinity_errors{0};
static std::vector<DWORD_PTR> physical;
static DWORD_PTR sibling=0;
static DWORD_PTR helper_sibling=0;
static bool have_avx2=false;
static LARGE_INTEGER frequency;
double now(){ LARGE_INTEGER v; QueryPerformanceCounter(&v); return double(v.QuadPart)/frequency.QuadPart; }
struct CPU { double user, kernel; };
CPU cpu(){
  FILETIME a,b,k,u; if(!GetProcessTimes(GetCurrentProcess(),&a,&b,&k,&u)) throw std::runtime_error("GetProcessTimes");
  auto cv=[](FILETIME t){ return double((uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime)*1e-4; };
  return {cv(u),cv(k)};
}
void pin(DWORD_PTR mask){ if(mask && !SetThreadAffinityMask(GetCurrentThread(),mask)) ++affinity_errors; }
void topology(){
  QueryPerformanceFrequency(&frequency);
  DWORD n=0; GetLogicalProcessorInformationEx(RelationAll,nullptr,&n);
  std::vector<unsigned char> buf(n);
  if(!GetLogicalProcessorInformationEx(RelationAll,reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),&n))
    throw std::runtime_error("GetLogicalProcessorInformationEx");
  DWORD_PTR allowed=0,system=0; GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system);
  unsigned logical=0;
  for(size_t off=0;off<n;){
    auto p=reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()+off);
    if(!p->Size) throw std::runtime_error("topology size");
    if(p->Relationship==RelationProcessorCore){
      for(unsigned j=0;j<p->Processor.GroupCount;j++) if(p->Processor.GroupMask[j].Group==0){
        DWORD_PTR mask=p->Processor.GroupMask[j].Mask & allowed;
        logical+=__builtin_popcountll(mask);
        if(mask){
          DWORD_PTR first=mask&(~mask+1); physical.push_back(first);
          if(physical.size()==1){ DWORD_PTR rest=mask^first; sibling=rest&(~rest+1); }
          if(physical.size()==2){ DWORD_PTR rest=mask^first; helper_sibling=rest&(~rest+1); }
        }
      }
    }
    if(p->Relationship==RelationCache){
      auto &c=p->Cache;
      std::cerr<<"cache L"<<int(c.Level)<<" bytes="<<c.CacheSize<<" line="<<c.LineSize<<" type="<<c.Type
               <<" group="<<c.GroupMask.Group<<" mask="<<c.GroupMask.Mask<<"\n";
    }
    off+=p->Size;
  }
  if(physical.empty()) throw std::runtime_error("No allowed group-0 physical cores");
  unsigned a,b,c,d; char brand[49]={0};
  if(__get_cpuid_max(0x80000000,nullptr)>=0x80000004)
    for(unsigned i=0;i<3;i++){ __cpuid(0x80000002+i,a,b,c,d); std::memcpy(brand+16*i,&a,4);std::memcpy(brand+16*i+4,&b,4);std::memcpy(brand+16*i+8,&c,4);std::memcpy(brand+16*i+12,&d,4); }
  __builtin_cpu_init(); have_avx2=__builtin_cpu_supports("avx2");
  MEMORYSTATUSEX m{}; m.dwLength=sizeof(m); GlobalMemoryStatusEx(&m);
  std::cerr<<"cpu="<<brand<<"\nphysical_cores_group0="<<physical.size()<<" logical_allowed_group0="<<logical
    <<" avx2_os_supported="<<have_avx2<<" smt_sibling="<<sibling
    <<" ram_bytes="<<m.ullTotalPhys<<" available_bytes="<<m.ullAvailPhys<<"\n";
  std::cerr<<"main_mask="<<physical[0]<<" helper1_mask="<<(physical.size()>1?physical[1]:0)
    <<" helper2_mask="<<(physical.size()>2?physical[2]:0)<<" compiler="<<__VERSION__<<"\n";
  pin(physical[0]);
}

struct Access {
  const Record *src; const uint32_t *order; const Item *packed; int mode; size_t first; uint32_t current;
  __attribute__((always_inline)) const Item &get(size_t i){
    if(mode==0) return packed[i];
    if(mode==1) return src[order[first+i]].hot;
    if(mode==2) return src[first+i].hot;
    if(mode==4){
      const Record &r=src[order[first+i]];
      asm volatile("" : : "r"(r.next) : "memory");
      return r.hot;
    }
    const Record &r=src[current]; current=r.next; return r.hot;
  }
};

// Scalar auto-vectorization is disabled at build time; packed SIMD is explicit.
template<int Kind> __attribute__((noinline)) double calc(Access ac,size_t n,int rounds,bool prefetch){
  constexpr bool integer=Kind<=3;
  constexpr bool fp32=Kind>=4 && Kind<=6;
  uint32_t ui[8]={}; float sf[8]={}; double sd[4]={};
  __m128i si0=_mm_setzero_si128(),si1=si0;
  __m128 f0=_mm_setzero_ps(),f1=f0;
  __m128d d0=_mm_setzero_pd(),d1=d0;
  for(size_t i=0;i<n;i++){
    if(prefetch && i+24<n) _mm_prefetch(reinterpret_cast<const char*>(&ac.src[ac.order[ac.first+i+24]]),_MM_HINT_T0);
    const Item &item=ac.get(i);
    if constexpr(Kind==0){
      uint32_t v[8]; std::memcpy(v,item.bytes,32);
      for(int r=0;r<rounds;r++) for(unsigned j=0;j<8;j++) v[j]=((v[j]+(v[j]<<1))>>2)+16384u;
      for(unsigned j=0;j<8;j++) ui[j]+=v[j];
    } else if constexpr(Kind==1){
      uint32_t v[8]; const uint32_t add[2]={16384,16384};
      // Explicit MMX, not compiler-lowered __m64 intrinsics. No x87 use before EMMS.
      asm volatile("movq 0(%0), %%mm0\n\tmovq 8(%0), %%mm1\n\tmovq 16(%0), %%mm2\n\tmovq 24(%0), %%mm3\n\tmovq (%3), %%mm7\n\tmovl %2, %%eax\n\t1:\n\t"
        "movq %%mm0, %%mm4\n\tpslld $1, %%mm4\n\tpaddd %%mm4, %%mm0\n\tpsrld $2, %%mm0\n\tpaddd %%mm7, %%mm0\n\t"
        "movq %%mm1, %%mm4\n\tpslld $1, %%mm4\n\tpaddd %%mm4, %%mm1\n\tpsrld $2, %%mm1\n\tpaddd %%mm7, %%mm1\n\t"
        "movq %%mm2, %%mm4\n\tpslld $1, %%mm4\n\tpaddd %%mm4, %%mm2\n\tpsrld $2, %%mm2\n\tpaddd %%mm7, %%mm2\n\t"
        "movq %%mm3, %%mm4\n\tpslld $1, %%mm4\n\tpaddd %%mm4, %%mm3\n\tpsrld $2, %%mm3\n\tpaddd %%mm7, %%mm3\n\t"
        "decl %%eax\n\tjnz 1b\n\tmovq %%mm0, 0(%1)\n\tmovq %%mm1, 8(%1)\n\tmovq %%mm2, 16(%1)\n\tmovq %%mm3, 24(%1)"
        : : "r"(item.bytes),"r"(v),"r"(rounds),"r"(add) : "eax","mm0","mm1","mm2","mm3","mm4","mm7","memory","cc");
      for(unsigned j=0;j<8;j++) ui[j]+=v[j];
    } else if constexpr(Kind==2){
      __m128i x=_mm_loadu_si128(reinterpret_cast<const __m128i*>(item.bytes));
      __m128i y=_mm_loadu_si128(reinterpret_cast<const __m128i*>(item.bytes+16));
      for(int r=0;r<rounds;r++){
        x=_mm_add_epi32(_mm_srli_epi32(_mm_add_epi32(x,_mm_slli_epi32(x,1)),2),_mm_set1_epi32(16384));
        y=_mm_add_epi32(_mm_srli_epi32(_mm_add_epi32(y,_mm_slli_epi32(y,1)),2),_mm_set1_epi32(16384));
      }
      si0=_mm_add_epi32(si0,x); si1=_mm_add_epi32(si1,y);
    } else if constexpr(Kind==4){
      float v[8]; std::memcpy(v,item.bytes,32);
      for(int r=0;r<rounds;r++) for(unsigned j=0;j<8;j++) v[j]=v[j]*0.75f+0.125f;
      for(unsigned j=0;j<8;j++) sf[j]+=v[j];
    } else if constexpr(Kind==5){
      __m128 x=_mm_loadu_ps(reinterpret_cast<const float*>(item.bytes));
      __m128 y=_mm_loadu_ps(reinterpret_cast<const float*>(item.bytes+16));
      for(int r=0;r<rounds;r++){
        x=_mm_add_ps(_mm_mul_ps(x,_mm_set1_ps(0.75f)),_mm_set1_ps(0.125f));
        y=_mm_add_ps(_mm_mul_ps(y,_mm_set1_ps(0.75f)),_mm_set1_ps(0.125f));
      }
      f0=_mm_add_ps(f0,x); f1=_mm_add_ps(f1,y);
    } else if constexpr(Kind==7){
      double v[4]; std::memcpy(v,item.bytes,32);
      for(int r=0;r<rounds;r++) for(unsigned j=0;j<4;j++) v[j]=v[j]*0.75+0.125;
      for(unsigned j=0;j<4;j++) sd[j]+=v[j];
    } else if constexpr(Kind==8){
      __m128d x=_mm_loadu_pd(reinterpret_cast<const double*>(item.bytes));
      __m128d y=_mm_loadu_pd(reinterpret_cast<const double*>(item.bytes+16));
      for(int r=0;r<rounds;r++){
        x=_mm_add_pd(_mm_mul_pd(x,_mm_set1_pd(0.75)),_mm_set1_pd(0.125));
        y=_mm_add_pd(_mm_mul_pd(y,_mm_set1_pd(0.75)),_mm_set1_pd(0.125));
      }
      d0=_mm_add_pd(d0,x); d1=_mm_add_pd(d1,y);
    }
  }
  if constexpr(Kind==1) _mm_empty();
  if constexpr(Kind==2){ _mm_storeu_si128(reinterpret_cast<__m128i*>(ui),si0);_mm_storeu_si128(reinterpret_cast<__m128i*>(ui+4),si1); }
  if constexpr(Kind==5){ _mm_storeu_ps(sf,f0);_mm_storeu_ps(sf+4,f1); }
  if constexpr(Kind==8){ _mm_storeu_pd(sd,d0);_mm_storeu_pd(sd+2,d1); }
  double out=0;
  if constexpr(integer) for(auto v:ui) out+=v;
  else if constexpr(fp32) for(auto v:sf) out+=v;
  else for(auto v:sd) out+=v;
  return out;
}

template<int Kind> __attribute__((target("avx2"),noinline)) double calc_avx(Access ac,size_t n,int rounds,bool prefetch){
  __m256i ai=_mm256_setzero_si256(); __m256 af=_mm256_setzero_ps(); __m256d ad=_mm256_setzero_pd();
  for(size_t i=0;i<n;i++){
    if(prefetch && i+24<n) _mm_prefetch(reinterpret_cast<const char*>(&ac.src[ac.order[ac.first+i+24]]),_MM_HINT_T0);
    const Item &item=ac.get(i);
    if constexpr(Kind==3){
      __m256i x=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(item.bytes));
      for(int r=0;r<rounds;r++) x=_mm256_add_epi32(_mm256_srli_epi32(_mm256_add_epi32(x,_mm256_slli_epi32(x,1)),2),_mm256_set1_epi32(16384));
      ai=_mm256_add_epi32(ai,x);
    } else if constexpr(Kind==6){
      __m256 x=_mm256_loadu_ps(reinterpret_cast<const float*>(item.bytes));
      for(int r=0;r<rounds;r++) x=_mm256_add_ps(_mm256_mul_ps(x,_mm256_set1_ps(0.75f)),_mm256_set1_ps(0.125f));
      af=_mm256_add_ps(af,x);
    } else {
      __m256d x=_mm256_loadu_pd(reinterpret_cast<const double*>(item.bytes));
      for(int r=0;r<rounds;r++) x=_mm256_add_pd(_mm256_mul_pd(x,_mm256_set1_pd(0.75)),_mm256_set1_pd(0.125));
      ad=_mm256_add_pd(ad,x);
    }
  }
  double out=0;
  if constexpr(Kind==3){ uint32_t v[8];_mm256_storeu_si256(reinterpret_cast<__m256i*>(v),ai);for(auto x:v) out+=x; }
  else if constexpr(Kind==6){ float v[8];_mm256_storeu_ps(v,af);for(auto x:v) out+=x; }
  else { double v[4];_mm256_storeu_pd(v,ad);for(auto x:v) out+=x; }
  return out;
}
using Fn=double(*)(Access,size_t,int,bool);
const char *names[]={"q16_scalar","q16_mmx","q16_sse2","q16_avx2","f32_scalar","f32_sse","f32_avx","f64_scalar","f64_sse2","f64_avx"};
Fn funcs[]={calc<0>,calc<1>,calc<2>,calc_avx<3>,calc<4>,calc<5>,calc_avx<6>,calc<7>,calc<8>,calc_avx<9>};

struct Result { double wall=0,pack=0,compute=0,user=0,kernel=0,sum=0; size_t stage=0; bool valid=true; };
struct alignas(64) Slot {
  std::unique_ptr<Item[]> data; size_t capacity; std::atomic<int> state{0};
  explicit Slot(size_t n):data(new Item[n]),capacity(n){ std::memset(data.get(),0,n*sizeof(Item)); }
};
bool wait_for(std::atomic<int> &s,int value,const std::atomic<bool> &cancel){
  unsigned k=0;
  while(s.load(std::memory_order_acquire)!=value){
    if(cancel.load(std::memory_order_relaxed))return false;
    _mm_pause();if(++k==1024){ SwitchToThread();k=0; }
  }
  return !cancel.load(std::memory_order_relaxed);
}
struct Lab {
  size_t n; int kind,rounds,passes; std::vector<Record> source; std::vector<uint32_t> order;
  std::vector<Item> packed; std::vector<unsigned char> eviction;
  Fn fn; bool verify_copies; bool inject_copy_failure=false;
  Lab(size_t count,int k,int r,int p,uint32_t seed,bool verify=false):n(count),kind(k),rounds(r),passes(p),source(n),order(n),packed(n),eviction(96*1024*1024),fn(funcs[k]),verify_copies(verify){
    std::mt19937 gen(seed); std::iota(order.begin(),order.end(),0);std::shuffle(order.begin(),order.end(),gen);
    for(size_t i=0;i<n;i++){
      if(k<=3){ uint32_t v[8];for(auto &x:v)x=gen()%65536;std::memcpy(source[i].hot.bytes,v,32); }
      else if(k<=6){ float v[8];for(auto &x:v)x=float(gen()%1024)/1024;std::memcpy(source[i].hot.bytes,v,32); }
      else { double v[4];for(auto &x:v)x=double(gen()%1024)/1024;std::memcpy(source[i].hot.bytes,v,32); }
    }
    for(size_t i=0;i<n;i++) source[order[i]].next=order[(i+1)%n];
    for(size_t i=0;i<eviction.size();i+=64) eviction[i]=uint8_t(i/64);
    pack(packed.data(),0,n);
    verify_pack(packed.data(),0,n);
  }
  void cool(){ uint64_t v=0;for(size_t i=0;i<eviction.size();i+=64){ eviction[i]++;v+=eviction[i]; } sink=double(v); }
  void pack(Item *dest,size_t first,size_t count){ for(size_t i=0;i<count;i++) dest[i]=source[order[first+i]].hot; }
  void verify_pack(const Item *dest,size_t first,size_t count){
    if(!verify_copies)return;
    if(inject_copy_failure)throw std::runtime_error("injected copy-validation failure");
    for(size_t i=0;i<count;i++)if(std::memcmp(&dest[i],&source[order[first+i]].hot,sizeof(Item)))throw std::runtime_error("order-sensitive packed-data validation failed");
  }
  Access access(int mode,size_t first=0,const Item *ptr=nullptr){ return {source.data(),order.data(),ptr,mode,first,order[0]}; }
  double consume(Access ac,size_t count,bool prefetch=false){
    // Fixed reduction blocks avoid unsigned-sum overflow and bound FP32 error.
    double s=0;
    for(size_t b=0;b<count;b+=1024){
      size_t len=std::min<size_t>(1024,count-b);
      Access sub=ac;
      if(ac.mode==0) sub.packed+=b; else if(ac.mode==1||ac.mode==2||ac.mode==4) sub.first+=b;
      // Known block heads bound reduction error; within each 1024-record block
      // the next address depends on the preceding record (no order-array read).
      if(ac.mode==3) sub.current=order[b];
      s+=fn(sub,len,rounds,prefetch);
    }
    return s;
  }
  double reference(){
    Fn saved=fn;fn=funcs[kind<=3?0:(kind<=6?4:7)]; double s=consume(access(1),n)*passes;fn=saved;return s;
  }
  Result run(const std::string &mode,size_t stage){
    int helpers=(mode=="pipeline_2"||mode=="pipeline_helper_smt")?2:1;
    bool pipe=mode.rfind("pipeline_",0)==0, tiled=mode=="tiled";
    bool parallel=mode=="direct_2"||mode=="direct_3";
    size_t slotcount=pipe?size_t(helpers*2):1;
    size_t capacity=std::max<size_t>(64,stage/sizeof(Item)/slotcount);
    capacity=std::min(n,capacity/64*64);
    std::vector<std::unique_ptr<Slot>> slots;
    if(pipe||tiled) for(size_t i=0;i<slotcount;i++) slots.emplace_back(new Slot(capacity));
    std::vector<Record> rearranged;
    if(mode=="gather_full"||mode=="full_only"){
      rearranged.resize(n);
      for(size_t i=0;i<n;i++) rearranged[i]=source[order[i]];
    }
    pack(packed.data(),0,n); cool();
    Result r;
    r.stage=(pipe||tiled)?capacity*sizeof(Item)*slotcount:((mode=="pack"||mode=="pack_chain"||mode=="packed_only")?n*sizeof(Item):((mode=="gather_full"||mode=="full_only")?n*sizeof(Record):0));
    CPU c0=cpu();double start=now();
    if(pipe){
      size_t blocks=(n+capacity-1)/capacity;
      std::vector<std::thread> workers;
      std::vector<double> packtime(helpers);
      std::atomic<bool> cancel{false};
      try {
      for(int h=0;h<helpers;h++) workers.emplace_back([&,h]{
        double localpack=0;
        pin(mode=="pipeline_smt"?sibling:(mode=="pipeline_helper_smt"?(h==0?physical[1]:helper_sibling):physical[h+1]));
        for(size_t b=h;b<blocks;b+=helpers){
          Slot &slot=*slots[h*2+(b/helpers)%2];if(!wait_for(slot.state,0,cancel))return;
          double t=now();pack(slot.data.get(),b*capacity,std::min(capacity,n-b*capacity));localpack+=now()-t;
          slot.state.store(1,std::memory_order_release);
        }
        packtime[h]=localpack;
      });
      for(size_t b=0;b<blocks;b++){
        Slot &slot=*slots[(b%helpers)*2+(b/helpers)%2];if(!wait_for(slot.state,1,cancel))break;
        verify_pack(slot.data.get(),b*capacity,std::min(capacity,n-b*capacity));
        double t=now();for(int p=0;p<passes;p++) r.sum+=consume(access(0,0,slot.data.get()),std::min(capacity,n-b*capacity));
        r.compute+=now()-t;slot.state.store(0,std::memory_order_release);
      }
      }catch(...){
        cancel.store(true,std::memory_order_relaxed);
        for(auto &w:workers)if(w.joinable())w.join();
        throw;
      }
      for(auto &w:workers) w.join();
      r.pack=std::accumulate(packtime.begin(),packtime.end(),0.0);
    }else if(parallel){
      int threads=mode=="direct_2"?2:3;
      std::vector<std::thread> workers;std::vector<double> sums(threads);
      try {
      for(int h=1;h<threads;h++) workers.emplace_back([&,h]{
        pin(physical[h]);size_t begin=n*h/threads,end=n*(h+1)/threads;
        for(int p=0;p<passes;p++) sums[h]+=consume(access(1,begin),end-begin);
      });
      for(int p=0;p<passes;p++) sums[0]+=consume(access(1),n/threads);
      }catch(...){
        for(auto &w:workers)if(w.joinable())w.join();
        throw;
      }
      for(auto &w:workers) w.join();
      r.sum=std::accumulate(sums.begin(),sums.end(),0.0);
      r.compute=now()-start;
    }else if(tiled){
      for(size_t b=0;b<n;b+=capacity){
        size_t len=std::min(capacity,n-b);double t=now();pack(slots[0]->data.get(),b,len);r.pack+=now()-t;
        verify_pack(slots[0]->data.get(),b,len);
        t=now();for(int p=0;p<passes;p++) r.sum+=consume(access(0,0,slots[0]->data.get()),len);r.compute+=now()-t;
      }
    }else if(mode=="gather_full"||mode=="full_only"){
      if(mode=="gather_full"){
        double t=now();for(size_t i=0;i<n;i++)rearranged[i]=source[order[i]];r.pack=now()-t;
      }
      if(verify_copies)for(size_t i=0;i<n;i++)if(std::memcmp(&rearranged[i],&source[order[i]],sizeof(Record)))throw std::runtime_error("full-record validation failed");
      Access full={rearranged.data(),order.data(),nullptr,2,0,0};
      double t=now();for(int p=0;p<passes;p++)r.sum+=consume(full,n);r.compute=now()-t;
    }else if(mode=="pack"||mode=="pack_chain"){
      double t=now();
      if(mode=="pack") pack(packed.data(),0,n);
      else { uint32_t at=order[0];for(size_t i=0;i<n;i++){packed[i]=source[at].hot;at=source[at].next;} }
      verify_pack(packed.data(),0,n);
      r.pack=now()-t;t=now();for(int p=0;p<passes;p++)r.sum+=consume(access(0,0,packed.data()),n);r.compute=now()-t;
    }else{
      int amode=mode=="linear"?2:(mode=="packed_only"?0:(mode=="dependent"?3:(mode=="indexed_two_lines"?4:1)));
      double t=now();for(int p=0;p<passes;p++)r.sum+=consume(access(amode,0,packed.data()),n,mode=="prefetch");r.compute=now()-t;
    }
    r.wall=(now()-start)*1000;CPU c1=cpu();r.user=c1.user-c0.user;r.kernel=c1.kernel-c0.kernel;
    r.pack*=1000;r.compute*=1000;sink=r.sum;return r;
  }
};

int main(int argc,char **argv){try{
  topology();
  if(argc==2 && std::string(argv[1])=="--info") return 0;
  if(argc==2 && std::string(argv[1])=="--self-test"){
    Lab lab(4096,0,3,2,42,true);
    double ref=lab.reference();
    for(const auto &m:{"direct","indexed_two_lines","dependent","pack_chain","gather_full","tiled"})
      if(lab.run(m,32768).sum!=ref)throw std::runtime_error("self-test checksum");
    if(physical.size()>=2){
      std::string mode=physical.size()>=3?"pipeline_2":"pipeline_1";
      if(lab.run(mode,32768).sum!=ref)throw std::runtime_error("pipeline self-test checksum");
      lab.inject_copy_failure=true;bool caught=false;
      try{lab.run(mode,32768);}catch(const std::runtime_error &e){caught=std::string(e.what())=="injected copy-validation failure";}
      if(!caught)throw std::runtime_error("cancellation self-test");
    }
    std::cerr<<"SELF-TEST OK (copy order, checksums, pipeline cancellation)\n";return 0;
  }
  size_t bytes=128*1024*1024,stage=256*1024;int reps=5,passes=1,rounds=1;uint32_t seed=173;
  std::string kernel="q16_scalar",modes="direct,linear,prefetch,pack,packed_only",out="results.csv",suite="manual";
  for(int i=1;i<argc;i++){
    std::string arg=argv[i];if(i+1==argc)throw std::runtime_error("option value missing");std::string v=argv[++i];
    if(arg=="--bytes")bytes=std::stoull(v);else if(arg=="--stage")stage=std::stoull(v);else if(arg=="--reps")reps=std::stoi(v);
    else if(arg=="--passes")passes=std::stoi(v);else if(arg=="--rounds")rounds=std::stoi(v);else if(arg=="--seed")seed=std::stoul(v);
    else if(arg=="--kernel")kernel=v;else if(arg=="--modes")modes=v;else if(arg=="--out")out=v;else if(arg=="--suite")suite=v;
    else throw std::runtime_error("unknown option "+arg);
  }
  int k=0;while(k<10 && kernel!=names[k])k++;if(k==10)throw std::runtime_error("unknown kernel");
  if((k==3||k==6||k==9)&&!have_avx2)throw std::runtime_error("AVX2/OS unavailable");
  if(bytes<128||bytes/128>UINT32_MAX||reps<1||rounds<1||rounds>1024||passes<1||passes>1024)throw std::runtime_error("invalid dimensions");
  if(stage<8192||stage>uint64_t(4)*1024*1024*1024)throw std::runtime_error("stage must be between 8 KiB and 4 GiB");
  std::vector<std::string> methods;
  for(size_t b=0;b<modes.size();){size_t e=modes.find(',',b);if(e==std::string::npos)e=modes.size();methods.push_back(modes.substr(b,e-b));b=e+1;}
  const std::vector<std::string> known={"direct","linear","prefetch","pack","packed_only","dependent","pack_chain","tiled","pipeline_1","pipeline_2","pipeline_smt","direct_2","direct_3","gather_full","full_only","pipeline_helper_smt","indexed_two_lines"};
  for(const auto &m:methods){
    if(std::find(known.begin(),known.end(),m)==known.end())throw std::runtime_error("unknown mode "+m);
    if((m=="pipeline_2"||m=="direct_3")&&physical.size()<3)throw std::runtime_error("need 3 physical cores");
    if((m=="pipeline_1"||m=="direct_2")&&physical.size()<2)throw std::runtime_error("need 2 physical cores");
    if(m=="pipeline_smt"&&!sibling)throw std::runtime_error("SMT sibling unavailable");
    if(m=="pipeline_helper_smt"&&(!helper_sibling||physical.size()<2))throw std::runtime_error("helper SMT pair unavailable");
  }
  MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);GlobalMemoryStatusEx(&mem);
  if(bytes*3+stage+128*1024*1024>mem.ullAvailPhys/2)throw std::runtime_error("conservative memory safety limit");
  bool exists=GetFileAttributesA(out.c_str())!=INVALID_FILE_ATTRIBUTES;
  std::ofstream csv(out,std::ios::app);if(!csv)throw std::runtime_error("cannot open CSV");
  if(!exists)csv<<"suite,kernel,source_bytes,hot_bytes,passes,rounds,mode,stage_bytes,repeat,seed,wall_ms,pack_ms,compute_ms,user_ms,kernel_ms,checksum,valid,actual_stage_bytes\n";
  // Seed varies across trials; all methods in a trial share exactly the same data.
  for(int rep=-1;rep<reps;rep++){
    Lab lab(bytes/sizeof(Record),k,rounds,passes,seed+uint32_t(rep+1),rep==-1);double ref=lab.reference();
    std::vector<std::string> ordered=methods;std::mt19937 gen(seed+rep+72);std::shuffle(ordered.begin(),ordered.end(),gen);
    for(const auto &mode:ordered){
      Result r=lab.run(mode,stage);
      double tolerance=k<=3?0:(k<=6?5e-6:1e-11);
      r.valid=std::abs(r.sum-ref)<=std::max(1.0,std::abs(ref))*tolerance;
      if(!r.valid){std::cerr<<"VALIDATION FAILURE "<<mode<<" got="<<std::setprecision(17)<<r.sum<<" expected="<<ref<<"\n";return 2;}
      if(rep>=0){csv<<suite<<','<<kernel<<','<<lab.n*sizeof(Record)<<','<<lab.n*sizeof(Item)<<','<<passes<<','<<rounds<<','<<mode<<','<<stage<<','<<rep<<','<<seed+rep+1<<','
        <<std::setprecision(12)<<r.wall<<','<<r.pack<<','<<r.compute<<','<<r.user<<','<<r.kernel<<','<<r.sum<<','<<r.valid<<','<<r.stage<<'\n';csv.flush();}
    }
  }
  std::cerr<<"OK suite="<<suite<<" kernel="<<kernel<<" source="<<bytes<<" passes="<<passes<<" rounds="<<rounds<<" reps="<<reps<<" affinity_errors="<<affinity_errors<<"\n";
  return affinity_errors?3:0;
}catch(const std::exception &e){std::cerr<<"ERROR "<<e.what()<<'\n';return 1;}}
