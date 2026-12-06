/* SPDX-License-Identifier: MIT */
#ifndef A5_MALI_NATIVE_H
#define A5_MALI_NATIVE_H
#include "A5MaliBridge.h"
#include "../a5xelte-gpu-translation/native_abi.h"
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
int A5MaliNativeUploadLookup(A5MaliClient *,const void *key,uint32_t length,uint64_t *handle,uint32_t *offset);
void A5MaliNativeUploadRemember(A5MaliClient *,const void *key,uint32_t length,uint64_t handle,uint32_t offset);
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
