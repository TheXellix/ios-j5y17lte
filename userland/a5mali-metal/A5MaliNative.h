/* SPDX-License-Identifier: MIT */
#ifndef A5_MALI_NATIVE_H
#define A5_MALI_NATIVE_H
#include "A5MaliBridge.h"
#include "../a5xelte-gpu-translation/native_abi.h"
#include <string.h>
/* Release only terminal, idle pooled upload BOs. Call with the device lock.
 * No active session/current unsubmitted snapshot may be evicted. */
#ifdef __cplusplus
extern "C" {
#endif
/* j5y17lte: the calling thread's 256 KiB job scratch. When a batched
 * submit compacts it, the copied ranges are re-zeroed and a5j5ScratchClean
 * set, so the next encoder may skip its full memset. */
extern _Thread_local void *a5j5ScratchBytes;
extern _Thread_local int a5j5ScratchClean;
/* Buffer-texture snapshot already staged in the current batch session.
 * A5MaliStageNativeUploads returns kIOReturnAborted with
 * a5j5MemoInvalidated set when it must reset an arena a memo hit of the
 * current draw points into; re-encode the draw with a5j5MemoBypass set. */
extern _Thread_local int a5j5MemoInvalidated,a5j5MemoBypass;
/* hash: content hash of the snapshot (0: unknown, same-commit match only). */
/* cpu: the bytes, for an occasional full check of a cross-commit match. */
int A5MaliNativeUploadLookup(A5MaliClient *,const void *key,uint32_t length,uint64_t hash,const void *cpu,uint64_t *handle,uint32_t *offset);
void A5MaliNativeUploadRemember(A5MaliClient *,const void *key,uint32_t length,uint64_t hash,uint64_t fullHash,uint64_t handle,uint32_t offset);
/* j5y17lte variants: every 120 s the provider rotates runtime switches so
 * one boot compares them (A5J5_VARIANT=N pins one; A5J5_NO_VARIANTS=1 keeps
 * 0). 0: all optimizations; 1: full content hash on every reuse; 2: no
 * cross-commit upload memo. */
unsigned A5J5Variant(void);
/* Sparse fingerprint: length plus 512 words spread over the bytes. */
static inline uint64_t A5J5SparseHash(const void *p,size_t n){
    const uint8_t *b=(const uint8_t *)p;uint64_t h=0x9ae16a3b2f90404fULL^n;const uint64_t k=0x9e3779b97f4a7c15ULL;
    if(n<8)return n+1;
    size_t step=n/512;if(step<8)step=8;
    for(size_t i=0;i+8<=n;i+=step){uint64_t w;memcpy(&w,b+i,8);h=(h^w)*k;h^=h>>31;}
    uint64_t w;memcpy(&w,b+n-8,8);h=(h^w)*k;h^=h>>29;return h?h:1;
}
/* Fast 64-bit content hash (never 0). */
static inline uint64_t A5J5ContentHash(const void *p,size_t n){
    const uint8_t *b=(const uint8_t *)p;uint64_t h0=0x243f6a8885a308d3ULL^n,h1=0x13198a2e03707344ULL,h2=0xa4093822299f31d0ULL,h3=0x082efa98ec4e6c89ULL;
    const uint64_t k=0x9e3779b97f4a7c15ULL;size_t i=0;
    for(;i+32<=n;i+=32){uint64_t w[4];memcpy(w,b+i,32);
        h0=(h0^w[0])*k;h1=(h1^w[1])*k;h2=(h2^w[2])*k;h3=(h3^w[3])*k;}
    for(;i<n;i++)h0=(h0^b[i])*k;
    uint64_t h=h0^(h1>>17)^(h1<<47)^(h2>>31)^(h2<<33)^(h3>>43)^(h3<<21);
    h^=h>>29;h*=0xbf58476d1ce4e5b9ULL;h^=h>>32;return h?h:1;
}
kern_return_t A5MaliEvictIdleNativeUpload(A5MaliClient *client);
void A5MaliDiscardNativeUploads(A5MaliClient *client);
kern_return_t A5MaliQueryNative(A5MaliClient *,
    const A5NativeQueryRequest *,A5NativeQueryResult *);
kern_return_t A5MaliSubmitNative(A5MaliClient *,
    const A5NativeSubmitRequest *,const void *encodedJobs,A5MaliFence *);
/* Internal worker outcome: validation/query failures did not launch GPU work.
 * After Submit18 begins, only a valid terminal-fence reply proves retirement.
 * Reset once before a command buffer starts on its actual worker thread. */
void A5MaliBeginNativeSubmissionTracking(void);
/* Internal command-buffer preparation: zero fence means queued, never complete.
 * End flushes actual hardware and restores the original transport. */
kern_return_t A5MaliBeginNativeBatch(A5MaliClient *);
kern_return_t A5MaliEndNativeBatch(A5MaliClient *,int commit,A5MaliFence *);
/* j5y17lte: diagnostic label of the next submitted native job (copied). */
void A5MaliSetNativeDrawLabel(const char *label);
/* j5y17lte merged render passes (A5NativePassCapability). Call after the
 * draw's Query17 and before encoding it: returns the job slot the next
 * A5MaliSubmitNative will take (flushing first when it cannot join the
 * batch) and whether it continues the open pass on the same target, then
 * leaderSlot names the slot whose framebuffer descriptor it must tile into.
 * Without the capability or a batch: slot 0, no pass. */
typedef struct { uint64_t target; uint32_t format,width,height; } A5MaliNativePassKey;
kern_return_t A5MaliNativeSlot(A5MaliClient *c,uint32_t epoch,const A5MaliNativePassKey *key,
    int eligible,unsigned *slot,unsigned *leaderSlot,int *follower);
int A5MaliNativeBatchAccepted(A5MaliClient *);
typedef struct {
    const void *bytes;
    uint32_t length;
} A5MaliNativeUploadPart;
/* Internal immutable draw snapshots. Returns real retained kernel handles and
 * disjoint byte offsets. Bulk writes precede GPU START at the next flush.
 * Unsupported means no batch session: caller uses the legacy upload path. */
kern_return_t A5MaliStageNativeUploads(A5MaliClient *,unsigned count,
    const A5MaliNativeUploadPart *,uint64_t *handles,uint32_t *offsets);
int A5MaliNativeSubmissionMayBeActive(void);
#ifdef __cplusplus
}
#endif
#endif
