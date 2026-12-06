/* SPDX-License-Identifier: MIT
 * CPU wall-clock diagnostics. These are never exposed as GPU timestamps.
 */
#ifndef A5_MALI_TIMING_H
#define A5_MALI_TIMING_H
#include <stdint.h>
#include <time.h>
static inline uint64_t A5MaliWallUS(void)
{
    struct timespec value;
    if(clock_gettime(CLOCK_MONOTONIC,&value))return 0;
    return (uint64_t)value.tv_sec*UINT64_C(1000000)+(uint64_t)value.tv_nsec/1000;
}
static inline uint64_t A5MaliElapsedUS(uint64_t before,uint64_t after)
{ return before && after>=before ? after-before : 0; }
/* Independent of success/failure receipt budgets. Keep late interactive
 * activity observable without logging each draw or filling the disk ring. */
static inline int A5MaliTimingSample(unsigned serial)
{ return serial && (serial<=8 || (serial<=16384 && serial%64==0)); }
/* j5y17lte speed work: per-second totals of where command buffers spend
 * time, printed once a second while commits happen (A5J5 stats). */
#include <stdatomic.h>
#include <stdio.h>
#include <sys/resource.h>
enum { A5J5StatCommits, A5J5StatDraws, A5J5StatExecUS, A5J5StatBatchUS, A5J5StatBatches,
       A5J5StatWaitUS, A5J5StatWaits, A5J5StatEncodeUS,
       A5J5StatWorkUS, A5J5StatQueryUS, A5J5StatAllocUS, A5J5StatJobUS, A5J5StatSubmitUS, A5J5StatLabelUS,
       A5J5StatPrepIndexUS, A5J5StatPrepImageUS, A5J5StatPrepBufferUS, A5J5StatPrepUploadUS,
       A5J5StatPrepDescUS, A5J5StatPrepTotalUS, A5J5StatJoinUS, A5J5StatJoins, A5J5StatSlotUS, A5J5StatCopyNoCopyKB, A5J5StatCopySharedKB, A5J5StatCopyOtherKB, A5J5StatCopies,
       A5J5StatCount };
extern _Atomic uint64_t a5j5Stats[A5J5StatCount];
unsigned A5J5Variant(void);
extern _Atomic uint64_t a5j5StatsSecond;
static inline void A5J5StatAdd(unsigned k,uint64_t v){ atomic_fetch_add_explicit(&a5j5Stats[k],v,memory_order_relaxed); }
static inline void A5J5StatTick(void)
{
    uint64_t now=A5MaliWallUS()/1000000u,was=atomic_load_explicit(&a5j5StatsSecond,memory_order_relaxed);
    if(now==was||!atomic_compare_exchange_strong(&a5j5StatsSecond,&was,now))return;
    uint64_t v[A5J5StatCount];
    for(unsigned i=0;i<A5J5StatCount;i++)v[i]=atomic_exchange_explicit(&a5j5Stats[i],0,memory_order_relaxed);
    /* Process CPU (all threads) since the previous report. */
    static _Atomic uint64_t lastCPU;struct rusage ru;uint64_t cpu=0;
    if(!getrusage(RUSAGE_SELF,&ru))cpu=(uint64_t)ru.ru_utime.tv_sec*1000000u+(uint64_t)ru.ru_utime.tv_usec+
        (uint64_t)ru.ru_stime.tv_sec*1000000u+(uint64_t)ru.ru_stime.tv_usec;
    uint64_t prevCPU=atomic_exchange_explicit(&lastCPU,cpu,memory_order_relaxed);
    if(was&&v[A5J5StatCommits])
        fprintf(stderr,"A5J5 stats: secs=%llu commits=%llu draws=%llu exec_ms=%llu batch_ms=%llu batches=%llu encode_ms=%llu wait_ms=%llu waits=%llu cpu_ms=%llu\n",
            (unsigned long long)(now-was),(unsigned long long)v[0],(unsigned long long)v[1],(unsigned long long)(v[2]/1000),
            (unsigned long long)(v[3]/1000),(unsigned long long)v[4],(unsigned long long)(v[7]/1000),
            (unsigned long long)(v[5]/1000),(unsigned long long)v[6],
            (unsigned long long)(prevCPU&&cpu>=prevCPU?(cpu-prevCPU)/1000:0));
    if(was&&v[A5J5StatCommits])
        fprintf(stderr,"A5J5 stats draw-cpu: work_ms=%llu query_ms=%llu alloc_ms=%llu job_ms=%llu submit_ms=%llu label_ms=%llu\n",
            (unsigned long long)(v[A5J5StatWorkUS]/1000),(unsigned long long)(v[A5J5StatQueryUS]/1000),
            (unsigned long long)(v[A5J5StatAllocUS]/1000),(unsigned long long)(v[A5J5StatJobUS]/1000),
            (unsigned long long)(v[A5J5StatSubmitUS]/1000),(unsigned long long)(v[A5J5StatLabelUS]/1000));
    if(was&&v[A5J5StatCommits])
        fprintf(stderr,"A5J5 stats draw-prep: index_ms=%llu image_ms=%llu buffer_ms=%llu upload_ms=%llu desc_ms=%llu block_ms=%llu\n",
            (unsigned long long)(v[A5J5StatPrepIndexUS]/1000),(unsigned long long)(v[A5J5StatPrepImageUS]/1000),
            (unsigned long long)(v[A5J5StatPrepBufferUS]/1000),(unsigned long long)(v[A5J5StatPrepUploadUS]/1000),
            (unsigned long long)(v[A5J5StatPrepDescUS]/1000),(unsigned long long)(v[A5J5StatPrepTotalUS]/1000));
    if(was&&v[A5J5StatCommits])
        fprintf(stderr,"A5J5 stats draw-wait: join_ms=%llu joins=%llu slot_ms=%llu variant=%u copies=%llu nocopy_kb=%llu shared_kb=%llu other_kb=%llu\n",
            (unsigned long long)(v[A5J5StatJoinUS]/1000),(unsigned long long)v[A5J5StatJoins],
            (unsigned long long)(v[A5J5StatSlotUS]/1000),A5J5Variant(),(unsigned long long)v[A5J5StatCopies],
            (unsigned long long)v[A5J5StatCopyNoCopyKB],(unsigned long long)v[A5J5StatCopySharedKB],(unsigned long long)v[A5J5StatCopyOtherKB]);
}
#endif
