/* Internal preparation session. No synthetic hardware fence is returned. */
/* j5y17lte upload memo entry: a buffer-texture snapshot staged in an arena.
 * session: the batch session that staged or last re-validated it (same
 * commit: the same backing object has the same bytes); hash: content hash,
 * so a later commit reuses it only if the bytes are unchanged. */
enum { A5NativeMemoMax=64 };
typedef struct {const void *key;uint64_t hash,full,handle;uint32_t length,offset;unsigned session,checks;} A5NativeUploadMemo;
typedef struct {
 uint64_t handle;uint8_t *bytes;uint32_t capacity,used,uploaded;
} A5NativeUploadArena;
typedef struct {
 A5MaliClient *client;A5MaliTransport call;void *context;
 uint8_t *packet,*compact;unsigned count,accepted;int queryValid;
 A5NativeQueryRequest query;A5NativeQueryResult mapped;
 A5MaliFence last; kern_return_t error;
 A5NativeUploadArena arenas[4];unsigned arenaResets,arenaCreates,arenaWrites,arenaReuses,awaitingUploadSubmit;
 unsigned queryHits,queryBarriers,mutationBarriers,mappingBarriers,capacityFlushes,stableQueries;
 uint64_t queryUS,transportUS,uploadUS,submitUS;
 uint64_t stagedBytes;
 char labels[A5NativeBatchMax][160];
 /* Merged passes: role/key of the last appended item, open group. */
 unsigned lastRole,groupLeader,groupCount;A5MaliNativePassKey lastKey;
 /* j5y17lte: asynchronous Batch20 (A5J5_NO_ASYNC=1 disables). The kernel
  * serializes every native call on the client lock, so the CPU keeps
  * encoding the next draws while the GPU runs this batch; the plugin only
  * joins before reusing the wire buffer, and at the end of the commit. */
 uint8_t *compact2;unsigned wireIndex;
 /* j5y17lte: items compacted at append time straight into the wire buffer
  * (wireAt bytes used; 0 = not in use). */
 uint8_t *wireBuf;size_t wireAt;
 /* j5y17lte: buffer-texture snapshots already staged in this session's
  * arenas (key: the backing object), reused by later draws of the commit.
  * Cleared whenever an arena is reset or released. */
 A5NativeUploadMemo memo[A5NativeMemoMax];unsigned memoCount;
 unsigned memoHits,memoHashHits,memoPending,memoRetries,session;
 unsigned arenaCur; /* arena being filled (rotation) */
 /* j5y17lte: every span the kernel reported in the current mapping epoch.
  * A span changes only with a remap, which changes the epoch, so a query
  * whose tokens are all known needs no kernel call (that call would wait
  * for the client lock held by the batch in flight). */
 uint32_t spanEpoch;unsigned spanSurfaceCount,spanBufferCount,spanHits;
 A5NativeSpan spanSurfaces[16],spanBuffers[8];A5NativeQueryResult spanBase;
 struct {int active;dispatch_semaphore_t done;unsigned count;const uint8_t *wire;size_t wireBytes;
  A5NativeBatchResult r;size_t size;kern_return_t kr;uint64_t begin,elapsed;
  A5NativeSubmitRequest heads[A5NativeBatchMax];char labels[A5NativeBatchMax][160];} fly;
} A5NativeBatchSession;
static _Thread_local A5NativeBatchSession *nativeBatch;
_Thread_local int a5j5MemoInvalidated,a5j5MemoBypass;
/* j5y17lte: send only the nonzero ranges of each 256 KiB job when the kernel
 * advertises A5NativeCompactCapability (A5J5_NO_COMPACT=1 disables it; the
 * GPU benchmark toggles it to compare both transports). */
int a5j5CompactDisabled=-1;
_Atomic uint64_t a5j5Stats[A5J5StatCount];
_Atomic uint64_t a5j5StatsSecond;
static _Thread_local char nativeDrawLabel[160];
/* Set by A5MaliNativeSlot for the next A5MaliSubmitNative on this thread. */
static _Thread_local int nativeSlotArmed;static _Thread_local unsigned nativeNextSlot,nativeNextRole;
static _Thread_local A5MaliNativePassKey nativeNextKey;
void A5MaliSetNativeDrawLabel(const char *label){
 if(!label)label="";strlcpy(nativeDrawLabel,label,sizeof(nativeDrawLabel));
}
/* Retain at most four 1MiB idle arenas. Large transient allocations are
 * released normally; only real terminal work can enter this pool. */
typedef struct { A5NativeUploadArena arenas[4]; A5NativeUploadMemo memo[A5NativeMemoMax]; unsigned memoCount,arenaCur; } A5NativeUploadPool;
static void a5NativeArenaQuarantine(A5NativeBatchSession*,uint64_t);
static kern_return_t a5NativeReleasePooled(A5MaliClient*c,A5NativeUploadArena*a){
 struct {A5MaliHeader header;uint64_t handle;} request={{1,sizeof(request),0,0},a->handle};
 size_t size=0;kern_return_t kr=c->call(c->context,9,&request,sizeof(request),NULL,&size);
 if(!kr&&size)kr=kIOReturnIOError;
 if(kr){for(unsigned i=0;i<4;i++)if(!c->nativeUploadQuarantine[i]){c->nativeUploadQuarantine[i]=a->handle;break;}}
 free(a->bytes);memset(a,0,sizeof(*a));return kr;
}
kern_return_t A5MaliEvictIdleNativeUpload(A5MaliClient*c){
 if(!c||!c->call||!c->nativeUploadPool||(nativeBatch&&nativeBatch->client==c))return kIOReturnNoResources;
 A5NativeUploadPool*p=c->nativeUploadPool;p->memoCount=0;
 for(unsigned i=4;i>0;i--)if(p->arenas[i-1].handle)return a5NativeReleasePooled(c,&p->arenas[i-1]);
 return kIOReturnNoResources;
}
void A5MaliDiscardNativeUploads(A5MaliClient*c){
 if(!c||!c->nativeUploadPool||(nativeBatch&&nativeBatch->client==c))return;
 A5NativeUploadPool*p=c->nativeUploadPool;
 for(unsigned i=0;i<4;i++)if(p->arenas[i].handle)(void)a5NativeReleasePooled(c,&p->arenas[i]);
 free(p);c->nativeUploadPool=NULL;
}
static kern_return_t a5NativeArenaRelease(A5NativeBatchSession*,A5NativeUploadArena*);
static kern_return_t a5NativeArenaEvict(A5NativeBatchSession*s,unsigned first){
 for(unsigned i=4;i>first;i--){A5NativeUploadArena*a=&s->arenas[i-1];if(!a->handle)continue;
  kern_return_t kr=a5NativeArenaRelease(s,a);if(kr)return kr;
  free(a->bytes);memset(a,0,sizeof(*a));s->queryValid=0;return KERN_SUCCESS;
 }
 return kIOReturnNoResources;
}
static kern_return_t a5NativeArenaUpload(A5NativeBatchSession*s){
 for(unsigned i=0;i<4;i++){
  A5NativeUploadArena*a=&s->arenas[i];
  while(a->uploaded<a->used){
   uint32_t n=a->used-a->uploaded;if(n>A5NativeBulkWriteMax)n=A5NativeBulkWriteMax;
   size_t bytes=sizeof(A5NativeBulkWriteRequest)+n;uint8_t*packet=malloc(bytes);
   if(!packet)return kIOReturnNoMemory;
   A5NativeBulkWriteRequest h={{1,(uint32_t)bytes,0,0},a->handle,a->uploaded,n};
   memcpy(packet,&h,sizeof(h));memcpy(packet+sizeof(h),a->bytes+a->uploaded,n);
   size_t size=0;kern_return_t kr=s->call(s->context,A5NativeBulkWriteSelector,packet,bytes,NULL,&size);free(packet);
   if(kr)return kr;if(size)return kIOReturnIOError;
   a->uploaded+=n;++s->arenaWrites;
  }
 }
 return KERN_SUCCESS;
}
/* Validate and record a finished Batch20 (heads/labels of its items). */
static kern_return_t a5NativeBatchComplete(A5NativeBatchSession*s,unsigned count,const A5NativeSubmitRequest*heads,
 char labels[][160],kern_return_t kr,const A5NativeBatchResult*rp,size_t size,uint64_t submitElapsed,size_t wireBytes){
 const A5NativeBatchResult r=*rp;
 s->submitUS+=submitElapsed;
 A5J5StatAdd(A5J5StatBatchUS,submitElapsed);A5J5StatAdd(A5J5StatBatches,1);
 /* j5y17lte speed work: wall time of every kernel batch and what it held. */
 {static unsigned reports;if(++reports<=1500){
  fprintf(stderr,"A5J5 batch time: us=%llu count=%u wire=%zu",(unsigned long long)submitElapsed,count,wireBytes);
  for(unsigned i=0;i<count;i++)fprintf(stderr," [%s]",labels[i][0]?labels[i]:"?");
  fprintf(stderr,"\n");}}
 if(kr||r.status){
  fprintf(stderr,"A5J5 batch failed: kr=%x status=%u count=%u completed=%u",(unsigned)kr,r.status,count,r.completedCount);
  for(unsigned i=0;i<count;i++){const A5NativeSubmitRequest*q=heads+i;
   fprintf(stderr," [%u profile=%u reads=%x writes=%x buffers=%x epoch=%u]",i,q->profileID,q->readSurfaces,q->writeSurfaces,q->readBuffers,q->mappingEpoch);}
  fprintf(stderr,"\n");
 }
 if(kr){if(kr==kIOReturnNotReady||kr==kIOReturnNotFound||kr==kIOReturnNoResources||kr==kIOReturnBadArgument)submissionMayBeActive=0;return s->error=kr;}
 if(size!=sizeof(r)||r.header.version!=1||r.header.size!=sizeof(r)||r.header.reserved0||r.header.reserved1||r.count!=count||r.reserved||r.completedCount>count||r.status>5||(!r.status&&r.completedCount!=count)||(r.status&&r.completedCount==count))return s->error=kIOReturnIOError;
 uint64_t previous=s->last.fragmentFence,previousTiler=s->last.tilerFence;
 for(unsigned i=0;i<r.completedCount;i++){
  const A5NativeSubmitRequest q=heads[i];
  const A5NativeSubmitResult *v=&r.items[i];
  /* j5y17lte: the draws of one merged pass share its fragment fence. */
  const int grouped=q.header.reserved0!=0;
  if(v->header.version!=1||v->header.size!=sizeof(*v)||v->header.reserved0||v->header.reserved1||v->status||(v->reserved&&!(s->client->gpuCommandsSupported&A5NativeTimingCapability))||!v->fragmentFence||
     (grouped?v->fragmentFence<previous:v->fragmentFence<=previous)||
     (q.profileID==0?v->tilerFence!=0:(!v->tilerFence||v->tilerFence<=previousTiler||v->tilerFence<=(grouped?0:previous)||v->fragmentFence<=v->tilerFence)))return s->error=kIOReturnIOError;
  s->last=(A5MaliFence){v->tilerFence?v->tilerFence:s->last.tilerFence,v->fragmentFence};previous=v->fragmentFence;
  if(v->tilerFence)previousTiler=v->tilerFence;
 }
 /* j5y17lte: per-draw GPU time (A5NativeTimingCapability), bounded log. */
 if(s->client->gpuCommandsSupported&A5NativeTimingCapability){static unsigned drawReports;
  for(unsigned i=0;i<r.completedCount&&drawReports<6000;i++,drawReports++)
   fprintf(stderr,"A5J5 draw gpu: frag_us=%u tiler_us=%u [%s]\n",A5NativeJobFragmentUS(r.items[i].reserved),
    A5NativeJobTilerUS(r.items[i].reserved),labels[i][0]?labels[i]:"?");}
 if(r.status){if(r.status==1||r.status==2)submissionMayBeActive=0;return s->error=r.status==1?kIOReturnBadArgument:r.status==2?kIOReturnBusy:r.status==4?kIOReturnTimeout:kIOReturnIOError;}
 submissionMayBeActive=0;return KERN_SUCCESS;
}
static void a5NativeBatchWorker(void*context){
 A5NativeBatchSession*s=context;
 s->fly.size=sizeof(s->fly.r);
 s->fly.kr=s->call(s->context,A5NativeBatchSelector,s->fly.wire,s->fly.wireBytes,&s->fly.r,&s->fly.size);
 s->fly.elapsed=A5MaliElapsedUS(s->fly.begin,A5MaliWallUS());
 dispatch_semaphore_signal(s->fly.done);
}
/* Wait for the batch in flight, then validate it. */
static kern_return_t a5NativeBatchJoin(A5NativeBatchSession*s){
 if(!s||!s->fly.active)return s?s->error:KERN_SUCCESS;
 {uint64_t j0=A5MaliWallUS();dispatch_semaphore_wait(s->fly.done,DISPATCH_TIME_FOREVER);
  A5J5StatAdd(A5J5StatJoinUS,A5MaliElapsedUS(j0,A5MaliWallUS()));A5J5StatAdd(A5J5StatJoins,1);}
 s->fly.active=0;
 kern_return_t kr=a5NativeBatchComplete(s,s->fly.count,s->fly.heads,s->fly.labels,s->fly.kr,&s->fly.r,s->fly.size,s->fly.elapsed,s->fly.wireBytes);
 return kr?kr:s->error;
}
static dispatch_queue_t a5NativeBatchQueue(void){
 static dispatch_queue_t q;static dispatch_once_t once;
 dispatch_once(&once,^{q=dispatch_queue_create("a5j5.native-batch",DISPATCH_QUEUE_SERIAL);});
 return q;
}
static kern_return_t a5NativeBatchFlush(void){
 A5NativeBatchSession*s=nativeBatch;if(!s)return KERN_SUCCESS;
 kern_return_t joined=a5NativeBatchJoin(s);if(joined)return joined;
 if(!s->count)return s->error;
 unsigned count=s->count;s->count=0;s->lastRole=0;s->groupCount=0;
 size_t bytes=sizeof(A5NativeBatchRequest)+count*(sizeof(A5NativeSubmitRequest)+A5NativeJobBytes);
 A5NativeBatchRequest h={{1,(uint32_t)bytes,0,0},count,0};memcpy(s->packet,&h,sizeof(h));
 if(a5j5CompactDisabled<0)a5j5CompactDisabled=getenv("A5J5_NO_COMPACT")!=NULL;
 const uint8_t *wire=s->packet;size_t wireBytes=bytes;
 uint8_t *compact=s->wireIndex&&s->compact2?s->compact2:s->compact;
 if(s->wireAt){
  A5NativeBatchRequest c={{1,(uint32_t)s->wireAt,0,0},count,0};memcpy(s->wireBuf,&c,sizeof(c));
  wire=s->wireBuf;wireBytes=s->wireAt;s->wireAt=0;s->wireBuf=NULL;
 }else if(compact&&!a5j5CompactDisabled&&(s->client->gpuCommandsSupported&A5NativeCompactCapability)){
  size_t at=sizeof(h);
  for(unsigned i=0;i<count;i++){
   const uint8_t *item=s->packet+sizeof(h)+i*(sizeof(A5NativeSubmitRequest)+A5NativeJobBytes);
   A5NativeSubmitRequest q;memcpy(&q,item,sizeof(q));
   uint32_t n=A5NativeCompactEncode(item+sizeof(q),compact+at+sizeof(q),A5NativeJobBytes);
   if(n){q.jobBytes=n;}else{memcpy(compact+at+sizeof(q),item+sizeof(q),A5NativeJobBytes);n=A5NativeJobBytes;}
   memcpy(compact+at,&q,sizeof(q));at+=sizeof(q)+n;
  }
  A5NativeBatchRequest c={{1,(uint32_t)at,0,0},count,0};memcpy(compact,&c,sizeof(c));
  wire=compact;wireBytes=at;
 }
 A5NativeSubmitRequest heads[A5NativeBatchMax];
 for(unsigned i=0;i<count;i++)memcpy(&heads[i],s->packet+sizeof(h)+i*(sizeof(A5NativeSubmitRequest)+A5NativeJobBytes),sizeof(heads[i]));
 /* All staged writes target fresh, disjoint arena slices. They are CPU-only
  * mutations until this point; no pending GPU job was started on failure. */
 uint64_t uploadBegin=A5MaliWallUS();
 kern_return_t upload=a5NativeArenaUpload(s);s->uploadUS+=A5MaliElapsedUS(uploadBegin,A5MaliWallUS());
 if(upload){fprintf(stderr,"A5J5 batch upload failed: kr=%x count=%u\n",(unsigned)upload,count);return s->error=upload;}
 submissionMayBeActive=1;
 static int asyncOff=-1;if(asyncOff<0)asyncOff=getenv("A5J5_NO_ASYNC")!=NULL;
 /* Asynchronous only when the wire is a compact buffer of its own (the
  * staging packet is reused by the next draws right away). */
 if(!asyncOff&&wire!=s->packet&&s->compact2){
  if(!s->fly.done)s->fly.done=dispatch_semaphore_create(0);
  s->fly.count=count;s->fly.wire=wire;s->fly.wireBytes=wireBytes;s->fly.begin=A5MaliWallUS();
  memcpy(s->fly.heads,heads,sizeof(heads[0])*count);memcpy(s->fly.labels,s->labels,sizeof(s->labels[0])*count);
  s->fly.active=1;s->wireIndex^=1u;
  dispatch_async_f(a5NativeBatchQueue(),s,a5NativeBatchWorker);
  return KERN_SUCCESS;
 }
 A5NativeBatchResult r={0};size_t size=sizeof(r);
 uint64_t submitBegin=A5MaliWallUS();
 kern_return_t kr=s->call(s->context,A5NativeBatchSelector,wire,wireBytes,&r,&size);
 return a5NativeBatchComplete(s,count,heads,s->labels,kr,&r,size,A5MaliElapsedUS(submitBegin,A5MaliWallUS()),wireBytes);
}
/* Reorder/subset a previously validated mapping without touching the kernel
 * mapping epoch. Unknown tokens still flush before Query17 can change PTEs.
 * Keep the full cached set so a target-only clear does not discard textures. */
static void a5NativeSpanRecord(A5NativeBatchSession*s,const A5NativeQueryResult*r){
 if(!r->flags)return;
 if(r->flags!=s->spanEpoch){s->spanEpoch=r->flags;s->spanSurfaceCount=s->spanBufferCount=0;}
 s->spanBase=*r;
 for(unsigned i=0;i<4;i++){
  if(r->surfaces[i].token){unsigned j=0;while(j<s->spanSurfaceCount&&s->spanSurfaces[j].token!=r->surfaces[i].token)++j;
   if(j<16){s->spanSurfaces[j]=r->surfaces[i];if(j==s->spanSurfaceCount)++s->spanSurfaceCount;}}
  if(r->buffers[i].token){unsigned j=0;while(j<s->spanBufferCount&&s->spanBuffers[j].token!=r->buffers[i].token)++j;
   if(j<8){s->spanBuffers[j]=r->buffers[i];if(j==s->spanBufferCount)++s->spanBufferCount;}}
 }
}
static int a5NativeSpanQuery(A5NativeBatchSession*s,const A5NativeQueryRequest*q,A5NativeQueryResult*out){
 static int off=-1;if(off<0)off=getenv("A5J5_NO_SPAN_CACHE")!=NULL;
 if(off||!s->spanEpoch)return 0;
 A5NativeQueryResult r=s->spanBase;
 memset(r.surfaces,0,sizeof(r.surfaces));memset(r.buffers,0,sizeof(r.buffers));r.flags=s->spanEpoch;
 for(unsigned i=0;i<4;i++){
  if(q->surfaces[i]){unsigned j=0;while(j<s->spanSurfaceCount&&s->spanSurfaces[j].token!=q->surfaces[i])++j;
   if(j==s->spanSurfaceCount)return 0;r.surfaces[i]=s->spanSurfaces[j];}
  if(q->buffers[i]){unsigned j=0;while(j<s->spanBufferCount&&s->spanBuffers[j].token!=q->buffers[i])++j;
   if(j==s->spanBufferCount)return 0;r.buffers[i]=s->spanBuffers[j];}
 }
 *out=r;++s->spanHits;return 1;
}
static int a5NativeCachedQuery(A5NativeBatchSession*s,const A5NativeQueryRequest*q,
 A5NativeQueryResult*out){
 if(!s->queryValid)return a5NativeSpanQuery(s,q,out);
 A5NativeQueryResult r=s->mapped;
 memset(r.surfaces,0,sizeof(r.surfaces));memset(r.buffers,0,sizeof(r.buffers));
 for(unsigned i=0;i<4;i++){
  if(q->surfaces[i]){unsigned j=0;while(j<4&&s->mapped.surfaces[j].token!=q->surfaces[i])++j;
   if(j==4)return a5NativeSpanQuery(s,q,out);r.surfaces[i]=s->mapped.surfaces[j];}
  if(q->buffers[i]){unsigned j=0;while(j<4&&s->mapped.buffers[j].token!=q->buffers[i])++j;
   if(j==4)return a5NativeSpanQuery(s,q,out);r.buffers[i]=s->mapped.buffers[j];}
 }
 *out=r;return 1;
}
static kern_return_t a5NativeBatchTransport(void *context,uint32_t selector,const void *in,size_t bytes,void*out,size_t*size){
 A5NativeBatchSession*s=context;if(s->error)return s->error;
 if(selector==A5NativeQuerySelector&&bytes==sizeof(s->query)&&in&&out&&size&&*size>=sizeof(s->mapped)){
  A5NativeQueryRequest q;A5NativeQueryResult r;memcpy(&q,in,sizeof(q));
  if(q.header.version==1&&q.header.size==sizeof(q)&&!q.header.reserved0&&!q.header.reserved1&&a5NativeCachedQuery(s,&q,&r)){
   ++s->queryHits;memcpy(out,&r,sizeof(r));*size=sizeof(r);return KERN_SUCCESS;
  }
  /* j5y17lte: with pending draws, first ask the kernel for a stable query
   * (A5NativeStableQueryCapability): it resolves only tokens already mapped
   * and changes no PTE, so the pending batch stays valid and keeps growing
   * instead of draining the GPU before every draw. Not ready (something
   * must be mapped) or another epoch: the original flush-then-query. */
  static int stableOff=-1;if(stableOff<0)stableOff=getenv("A5J5_NO_STABLE_QUERY")!=NULL;
  if(s->count&&!stableOff&&(s->client->gpuCommandsSupported&A5NativeStableQueryCapability)&&
     q.header.version==1&&q.header.size==sizeof(q)&&!q.header.reserved0&&!q.header.reserved1){
   A5NativeQueryRequest stable=q;stable.header.reserved0=A5NativeQueryStable;
   A5NativeQueryResult mapped={0};size_t mappedSize=sizeof(mapped);
   uint64_t stableBegin=A5MaliWallUS();
   kern_return_t kr=s->call(s->context,selector,&stable,sizeof(stable),&mapped,&mappedSize);
   s->queryUS+=A5MaliElapsedUS(stableBegin,A5MaliWallUS());
   A5NativeSubmitRequest first;memcpy(&first,s->packet+sizeof(A5NativeBatchRequest),sizeof(first));
   if(!kr&&mappedSize==sizeof(mapped)&&mapped.flags&&mapped.flags==first.mappingEpoch){
    memcpy(&s->query,&q,sizeof(q));memcpy(&s->mapped,&mapped,sizeof(mapped));s->queryValid=1;
    a5NativeSpanRecord(s,&mapped);++s->stableQueries;memcpy(out,&mapped,sizeof(mapped));*size=sizeof(mapped);return KERN_SUCCESS;
   }
  }
 }
 if(s->count){if(selector==A5NativeQuerySelector)++s->queryBarriers;else ++s->mutationBarriers;}
 kern_return_t kr=a5NativeBatchFlush();if(!kr)kr=a5NativeBatchJoin(s);if(kr)return kr;s->queryValid=0;
 if(selector!=A5NativeQuerySelector)s->spanEpoch=0; /* mutations may remap */
 size_t outputCapacity=size?*size:0;
 uint64_t transportBegin=A5MaliWallUS();
 kr=s->call(s->context,selector,in,bytes,out,size);
 uint64_t transportElapsed=A5MaliElapsedUS(transportBegin,A5MaliWallUS());
 if(selector==A5NativeQuerySelector)s->queryUS+=transportElapsed;else s->transportUS+=transportElapsed;
 /* An ordinary buffer allocation may need a physical slot occupied by this
  * session's idle arena. The flush above proved all submitted reads terminal.
  * Never evict a slice already handed to the current unsubmitted draw. */
 if(selector==8 && !s->awaitingUploadSubmit){
  for(unsigned retry=0;kr==kIOReturnNoResources && retry<4;retry++){
   kern_return_t evicted=a5NativeArenaEvict(s,0);if(evicted)break;
   if(size)*size=outputCapacity;
   kr=s->call(s->context,selector,in,bytes,out,size);
  }
 }
 if(!kr&&selector==A5NativeQuerySelector&&in&&bytes==sizeof(s->query)&&out&&size&&*size==sizeof(s->mapped)){
  memcpy(&s->query,in,bytes);memcpy(&s->mapped,out,sizeof(s->mapped));s->queryValid=1;
  a5NativeSpanRecord(s,&s->mapped);
 }
 return kr;
}
kern_return_t A5MaliBeginNativeBatch(A5MaliClient*c){
 if(nativeBatch)return kIOReturnBusy;
 if(!c||!c->call||(c->gpuCommandsSupported&(A5NativeCapability|A5NativeBatchCapability))!=(A5NativeCapability|A5NativeBatchCapability))return kIOReturnUnsupported;
 /* j5y17lte: retry releasing quarantined upload BOs. No session is active and
  * the previous one joined its batch, so the kernel (which refuses on a
  * poisoned GPU context) can now free them; a transient failure (bAT: one
  * kIOReturnBusy) no longer blocks every later commit forever. */
 for(unsigned i=0;i<4;i++)if(c->nativeUploadQuarantine[i]){
  struct {A5MaliHeader header;uint64_t handle;} request={{1,sizeof(request),0,0},c->nativeUploadQuarantine[i]};
  size_t size=0;kern_return_t kr=c->call(c->context,9,&request,sizeof(request),NULL,&size);
  if(!kr&&!size)c->nativeUploadQuarantine[i]=0;
 }
 for(unsigned i=0;i<4;i++)if(c->nativeUploadQuarantine[i])return kIOReturnNotReady;
 A5NativeBatchSession*s=calloc(1,sizeof(*s));if(!s)return kIOReturnNoMemory;
 s->packet=malloc(sizeof(A5NativeBatchRequest)+A5NativeBatchMax*(sizeof(A5NativeSubmitRequest)+A5NativeJobBytes));
 s->compact=malloc(sizeof(A5NativeBatchRequest)+A5NativeBatchMax*(sizeof(A5NativeSubmitRequest)+A5NativeJobBytes));
 s->compact2=malloc(sizeof(A5NativeBatchRequest)+A5NativeBatchMax*(sizeof(A5NativeSubmitRequest)+A5NativeJobBytes));
 if(!s->packet){free(s->compact);free(s);return kIOReturnNoMemory;}
 if(c->nativeUploadPool){
  A5NativeUploadPool*p=c->nativeUploadPool;memcpy(s->arenas,p->arenas,sizeof(s->arenas));
  memcpy(s->memo,p->memo,sizeof(s->memo));s->memoCount=p->memoCount;s->arenaCur=p->arenaCur;
  for(unsigned i=0;i<4;i++)if(s->arenas[i].handle)++s->arenaReuses;
  free(p);c->nativeUploadPool=NULL;
 }
 {static unsigned sessions;s->session=++sessions;}
 s->client=c;s->call=c->call;s->context=c->context;nativeBatch=s;c->call=a5NativeBatchTransport;c->context=s;return KERN_SUCCESS;
}
/* A5NativeCompactEncode's format, with memcpy, and on success re-zeroing the
 * copied ranges of zero (the source job scratch) so it is all zero again. */
static uint32_t a5j5CompactCopy(const uint8_t *job,uint8_t *out,uint32_t cap,uint8_t *zero){
 uint32_t used=0,records=0,rs[A5NativeCompactMaxRanges][2];
 for(uint32_t b=0;b<A5NativeJobBytes;){
  const uint64_t *w=(const uint64_t *)(const void *)(job+b);
  if(!(w[0]|w[1]|w[2]|w[3]|w[4]|w[5]|w[6]|w[7])){b+=64u;continue;}
  uint32_t start=b,last=b;
  for(b+=64u;b<A5NativeJobBytes;b+=64u){
   w=(const uint64_t *)(const void *)(job+b);
   if(w[0]|w[1]|w[2]|w[3]|w[4]|w[5]|w[6]|w[7])last=b;
   else if(b-last>128u)break;
  }
  uint32_t length=last+64u-start;
  if(records==A5NativeCompactMaxRanges||length+16u>cap-used)return 0;
  uint32_t h[4]={start,length,0,0};memcpy(out+used,h,16);memcpy(out+used+16u,job+start,length);
  rs[records][0]=start;rs[records][1]=length;used+=16u+length;++records;b=last+64u;
 }
 if(!used||used>=A5NativeJobBytes)return 0;
 if(zero)for(uint32_t i=0;i<records;i++)memset(zero+rs[i][0],0,rs[i][1]);
 return used;
}
static kern_return_t a5NativeBatchAppend(const A5NativeSubmitRequest*q,const void*jobs){
 A5NativeBatchSession*s=nativeBatch;if(s->error)return s->error;
 if(s->count){A5NativeSubmitRequest first;memcpy(&first,s->packet+sizeof(A5NativeBatchRequest),sizeof(first));
  if(s->count==A5NativeBatchMax||!A5NativeSameEpoch(&first,q)){
   if(s->count==A5NativeBatchMax)++s->capacityFlushes;else ++s->mappingBarriers;
   kern_return_t kr=a5NativeBatchFlush();if(kr)return kr;}}
 unsigned role=nativeSlotArmed?nativeNextRole:0;
 if(nativeSlotArmed&&nativeNextSlot!=s->count){nativeSlotArmed=0;return s->error=kIOReturnBadArgument;}
 if(!nativeSlotArmed&&(s->client->gpuCommandsSupported&A5NativePassCapability)&&s->count)
  {nativeSlotArmed=0;return s->error=kIOReturnBadArgument;} /* encoded for slot 0 */
 nativeSlotArmed=0;
 size_t offset=sizeof(A5NativeBatchRequest)+s->count*(sizeof(*q)+A5NativeJobBytes);
 memcpy(s->packet+offset,q,sizeof(*q));
 ((A5NativeSubmitRequest*)(void*)(s->packet+offset))->header.reserved0=role;
 if(a5j5CompactDisabled<0)a5j5CompactDisabled=getenv("A5J5_NO_COMPACT")!=NULL;
 static int appendOff=-1;if(appendOff<0)appendOff=getenv("A5J5_NO_APPEND_COMPACT")!=NULL;
 uint8_t *wire=s->wireIndex&&s->compact2?s->compact2:s->compact;
 if(!s->count){s->wireAt=0;s->wireBuf=NULL;}
 if(wire&&!appendOff&&!a5j5CompactDisabled&&(s->client->gpuCommandsSupported&A5NativeCompactCapability)&&
    (!s->count||s->wireAt)){
  /* Compact now, straight into the wire buffer: no 256 KiB packet copy and
   * no second scan at flush. */
  if(!s->count){s->wireBuf=wire;s->wireAt=sizeof(A5NativeBatchRequest);}
  A5NativeSubmitRequest item;memcpy(&item,s->packet+offset,sizeof(item));
  uint8_t *scratch=jobs==a5j5ScratchBytes?(uint8_t *)(uintptr_t)jobs:NULL;
  uint8_t *payload=s->wireBuf+s->wireAt+sizeof(item);
  uint32_t n=a5j5CompactCopy(jobs,payload,A5NativeJobBytes,scratch);
  if(n)item.jobBytes=n;
  else{memcpy(payload,jobs,A5NativeJobBytes);n=A5NativeJobBytes;if(scratch)memset(scratch,0,A5NativeJobBytes);}
  memcpy(s->wireBuf+s->wireAt,&item,sizeof(item));s->wireAt+=sizeof(item)+n;
  if(scratch)a5j5ScratchClean=1;
 }else{
  if(s->count&&s->wireAt){nativeSlotArmed=0;return s->error=kIOReturnBadArgument;}
  memcpy(s->packet+offset+sizeof(*q),jobs,A5NativeJobBytes);
 }
 if(role==A5NativePassLeader){s->groupLeader=s->count;s->groupCount=1;s->lastKey=nativeNextKey;}
 else if(role==A5NativePassFollower)++s->groupCount;
 s->lastRole=role;
 strlcpy(s->labels[s->count],nativeDrawLabel,sizeof(s->labels[0]));nativeDrawLabel[0]=0;++s->count;s->accepted=1;s->awaitingUploadSubmit=0;s->memoPending=0;return KERN_SUCCESS;
}
kern_return_t A5MaliNativeSlot(A5MaliClient *c,uint32_t epoch,const A5MaliNativePassKey *key,
 int eligible,unsigned *slot,unsigned *leaderSlot,int *follower){
 *slot=0;*leaderSlot=0;*follower=0;nativeSlotArmed=0;
 A5NativeBatchSession*s=nativeBatch;
 if(!s||s->client!=c||!(c->gpuCommandsSupported&A5NativePassCapability))return KERN_SUCCESS;
 if(s->error)return s->error;
 if(s->count){A5NativeSubmitRequest first;memcpy(&first,s->packet+sizeof(A5NativeBatchRequest),sizeof(first));
  if(s->count==A5NativeBatchMax||first.mappingEpoch!=epoch){
   if(s->count==A5NativeBatchMax)++s->capacityFlushes;else ++s->mappingBarriers;
   kern_return_t kr=a5NativeBatchFlush();if(kr)return kr;}}
 static int passOff=-1;if(passOff<0)passOff=getenv("A5J5_NO_PASS")!=NULL;
 unsigned role=0;
 if(eligible&&key&&!passOff){
  if(s->count&&s->lastRole&&s->groupCount<A5NativeBatchMax&&!memcmp(&s->lastKey,key,sizeof(*key))){
   role=A5NativePassFollower;*leaderSlot=s->groupLeader;*follower=1;
  }else role=A5NativePassLeader;
  nativeNextKey=*key;
 }
 *slot=s->count;nativeNextSlot=s->count;nativeNextRole=role;nativeSlotArmed=1;
 return KERN_SUCCESS;
}
int A5MaliNativeBatchAccepted(A5MaliClient*c){return nativeBatch&&nativeBatch->client==c&&nativeBatch->accepted;}
static void a5NativeArenaQuarantine(A5NativeBatchSession*s,uint64_t handle){
 for(unsigned i=0;i<4;i++)if(s->client->nativeUploadQuarantine[i]==handle)return;
 for(unsigned i=0;i<4;i++)if(!s->client->nativeUploadQuarantine[i]){s->client->nativeUploadQuarantine[i]=handle;return;}
}
static kern_return_t a5NativeArenaRelease(A5NativeBatchSession*s,A5NativeUploadArena*a){
 s->memoCount=0;
 if(!a->handle)return KERN_SUCCESS;
 struct {A5MaliHeader header;uint64_t handle;} request={{1,sizeof(request),0,0},a->handle};
 {kern_return_t joined=a5NativeBatchJoin(s);if(joined){a5NativeArenaQuarantine(s,a->handle);return joined;}}
 size_t size=0;kern_return_t kr=s->call(s->context,9,&request,sizeof(request),NULL,&size);
 if(!kr&&size)kr=kIOReturnIOError;
 if(kr){a5NativeArenaQuarantine(s,a->handle);return kr;}
 a->handle=0;return KERN_SUCCESS;
}
unsigned A5J5Variant(void){
 static int pinned=-2;
 /* bAD: 0 = arena memo (bAA winner); 1 = also stage NoCopy textures >= 256 KiB
  * in IOSurfaces. Rotates every 120 s; A5J5_NO_VARIANTS=1 pins 0. */
 /* bAK: variant 1 removed; pinned to 0 unless A5J5_VARIANTS=1 asks to rotate. */
 if(pinned==-2){const char*v=getenv("A5J5_VARIANT");pinned=v?atoi(v):getenv("A5J5_VARIANTS")?-1:0;}
 if(pinned>=0)return (unsigned)pinned;
 return (unsigned)((A5MaliWallUS()/120000000u)%2u);
}
int A5MaliNativeUploadLookup(A5MaliClient*c,const void*key,uint32_t length,uint64_t hash,uint64_t full,uint64_t*handle,uint32_t*offset){
 A5NativeBatchSession*s=nativeBatch;if(!s||s->client!=c||s->error)return 0;
 static int off=-1;if(off<0)off=getenv("A5J5_NO_UPLOAD_MEMO")!=NULL;if(off||a5j5MemoBypass)return 0;
 for(unsigned i=0;i<s->memoCount;i++){A5NativeUploadMemo*m=&s->memo[i];
  if(m->length!=length)continue;
  int same=m->session==s->session&&m->key==key;
  if(!same){
   if(!hash||m->hash!=hash)continue;
   /* A sparse match. full (computed by the caller under the buffer's lock,
    * every 16th lookup) verifies the whole content; a mismatch drops it. */
   if(full&&full!=m->full){m->length=0;continue;}
   ++s->memoHashHits;m->session=s->session;m->key=key;
  }
  *handle=m->handle;*offset=m->offset;++s->memoHits;s->memoPending=1;return 1;
 }
 return 0;
}
void A5MaliNativeUploadRemember(A5MaliClient*c,const void*key,uint32_t length,uint64_t hash,uint64_t full,uint64_t handle,uint32_t offset){
 A5NativeBatchSession*s=nativeBatch;if(!s||s->client!=c||!handle)return;
 unsigned i=0;for(;i<s->memoCount;i++)if((s->memo[i].key==key&&s->memo[i].session==s->session)||!s->memo[i].length)break;
 if(i==s->memoCount){
  if(s->memoCount==A5NativeMemoMax){ /* replace the oldest-validated entry */
   i=0;for(unsigned k=1;k<s->memoCount;k++)if(s->memo[k].session<s->memo[i].session)i=k;
  }else ++s->memoCount;
 }
 s->memo[i]=(A5NativeUploadMemo){key,hash,full,handle,length,offset,s->session,0};
}
/* Make arena a hold n bytes: replace a too small arena with a new kernel BO
 * (4 MiB minimum, power of two). keep: arenas [0,keep) are never evicted
 * for room (they back the draw being staged). */
static kern_return_t a5NativeArenaEnsure(A5NativeBatchSession*s,A5NativeUploadArena*a,uint32_t n,unsigned keep){
 if(n<=a->capacity)return KERN_SUCCESS;
 kern_return_t kr=a5NativeArenaRelease(s,a);if(kr)return s->error=kr;
 free(a->bytes);memset(a,0,sizeof(*a));
 uint32_t capacity=0x400000;while(capacity<n)capacity*=2; /* j5y17lte: 4 MiB minimum, fewer resets */
 a->bytes=calloc(1,capacity);if(!a->bytes)return s->error=kIOReturnNoMemory;
 struct {A5MaliHeader header;uint32_t bytes,usage;} request={{1,sizeof(request),0,0},capacity,A5MaliRead|A5MaliWrite};
 struct {A5MaliHeader header;uint64_t handle;uint32_t bytes,usage;} reply={0};size_t size=sizeof(reply);
 kr=s->call(s->context,8,&request,sizeof(request),&reply,&size);
 for(unsigned retry=0;kr==kIOReturnNoResources && retry<4-keep;retry++){
  kern_return_t evicted=a5NativeArenaEvict(s,keep);if(evicted)break;
  size=sizeof(reply);memset(&reply,0,sizeof(reply));
  kr=s->call(s->context,8,&request,sizeof(request),&reply,&size);
 }
 if(kr)return s->error=kr;
 uint32_t slot=(uint32_t)reply.handle;
 if((reply.handle>>32)&&slot>=0x101&&slot<0x108)a->handle=reply.handle; /* 7 slots (xnu 0053) */
 if(size!=sizeof(reply)||reply.header.version!=1||reply.header.size!=sizeof(reply)||reply.header.reserved0||reply.header.reserved1||!a->handle||reply.bytes!=capacity||reply.usage!=request.usage)return s->error=kIOReturnIOError;
 a->capacity=capacity;s->queryValid=0;++s->arenaCreates;
 return KERN_SUCCESS;
}
kern_return_t A5MaliStageNativeUploads(A5MaliClient*c,unsigned count,
 const A5MaliNativeUploadPart*parts,uint64_t*handles,uint32_t*offsets){
 A5NativeBatchSession*s=nativeBatch;
 if(!s||s->client!=c)return kIOReturnUnsupported;
 if(s->error)return s->error;
 if(s->awaitingUploadSubmit)return kIOReturnBusy;
 if(!count||count>4||!parts||!handles||!offsets)return kIOReturnBadArgument;
/* j5y17lte: a single upload per draw (the usual case) rotates through the
 * four arenas: when the current one is full the next one is reset alone and
 * only its memo entries are dropped, so textures staged in the other three
 * stay reusable across commits (bAO: the shared reset re-copied 30-60 MB/s).
 * A5J5_NO_ARENA_ROTATION=1 restores the reset-all behaviour. */
 static int rotateOff=-1;if(rotateOff<0)rotateOff=getenv("A5J5_NO_ARENA_ROTATION")!=NULL;
 if(count==1&&!rotateOff){
  if(!parts[0].bytes||!parts[0].length||parts[0].length>A5NativeBufferMax)return kIOReturnBadArgument;
  uint32_t n=(parts[0].length+63u)&~63u;
  unsigned idx=s->arenaCur&3u;
  A5NativeUploadArena*a=&s->arenas[idx];
  if(!a->capacity||n>a->capacity-a->used){
   if(a->capacity&&a->used){idx=(idx+1)&3u;a=&s->arenas[idx];}
   /* A memo hit of this draw may point into the arena being reset. */
   if(s->memoPending){s->memoPending=0;++s->memoRetries;a5j5MemoInvalidated=1;return kIOReturnAborted;}
   kern_return_t kr=a5NativeBatchFlush();if(kr)return kr;
   if(a->handle)for(unsigned m=0;m<s->memoCount;m++)if(s->memo[m].handle==a->handle)s->memo[m].length=0;
   a->used=a->uploaded=0;++s->arenaResets;s->arenaCur=idx;
   kr=a5NativeArenaEnsure(s,a,n,0);if(kr)return kr;
  }
  handles[0]=a->handle;offsets[0]=a->used;
  memcpy(a->bytes+a->used,parts[0].bytes,parts[0].length);
  memset(a->bytes+a->used+parts[0].length,0,n-parts[0].length);
  a->used+=n;s->stagedBytes+=parts[0].length;
  s->awaitingUploadSubmit=1;return KERN_SUCCESS;
 }
 bool reset=false,resize=false;
 for(unsigned i=0;i<count;i++){
  if(!parts[i].bytes||!parts[i].length||parts[i].length>A5NativeBufferMax)return kIOReturnBadArgument;
  A5NativeUploadArena*a=&s->arenas[i];uint32_t n=(parts[i].length+63u)&~63u;
  if(n>a->capacity)resize=true;
  if(n>a->capacity-a->used)reset=true;
 }
 /* A memo hit of this draw points into an arena a reset would overwrite:
  * the caller re-encodes the draw without the memo. */
 if((reset||resize)&&s->memoPending){s->memoPending=0;++s->memoRetries;a5j5MemoInvalidated=1;return kIOReturnAborted;}
 if(reset||resize){
  kern_return_t kr=a5NativeBatchFlush();if(kr)return kr;
  for(unsigned i=0;i<4;i++)s->arenas[i].used=s->arenas[i].uploaded=0;
  ++s->arenaResets;s->memoCount=0;
 }
 for(unsigned i=0;i<count;i++){
  A5NativeUploadArena*a=&s->arenas[i];uint32_t n=(parts[i].length+63u)&~63u;
  {kern_return_t kr=a5NativeArenaEnsure(s,a,n,count);if(kr)return kr;}
  handles[i]=a->handle;offsets[i]=a->used;
  memcpy(a->bytes+a->used,parts[i].bytes,parts[i].length);
  memset(a->bytes+a->used+parts[i].length,0,n-parts[i].length);
  a->used+=n;s->stagedBytes+=parts[i].length;
 }
 s->awaitingUploadSubmit=1;return KERN_SUCCESS;
}
kern_return_t A5MaliEndNativeBatch(A5MaliClient*c,int commit,A5MaliFence*f){
 if(f)memset(f,0,sizeof(*f));A5NativeBatchSession*s=nativeBatch;if(!s)return KERN_SUCCESS;
 if(s->client!=c)return kIOReturnBadArgument;
 kern_return_t kr=commit?a5NativeBatchFlush():s->error;
 /* The commit's last batch may still be in flight: its fences are terminal
  * only once it returned. An aborted session joins too (never free a wire
  * buffer the kernel may still be reading). */
 {kern_return_t joined=a5NativeBatchJoin(s);if(!kr)kr=joined;}
 A5NativeUploadPool*pool=(c->nativeUploadReuse&&commit&&!kr&&!submissionMayBeActive)?calloc(1,sizeof(*pool)):NULL;
 unsigned kept=0;
 for(unsigned i=0;i<4;i++){
  A5NativeUploadArena*a=&s->arenas[i];
  /* j5y17lte: keep arenas up to A5NativeBufferMax with their staged bytes,
   * so the memo can serve unchanged textures to later commits. */
  if(pool&&a->handle&&a->capacity<=A5NativeBufferMax){
   if(a->uploaded!=a->used)a->used=a->uploaded=0;
   pool->arenas[i]=*a;memset(a,0,sizeof(*a));++kept;continue;
  }
  if(a->handle){
   if(submissionMayBeActive)a5NativeArenaQuarantine(s,a->handle);
   else {kern_return_t released=a5NativeArenaRelease(s,a);if(!kr)kr=released;}
  }
  free(a->bytes);
 }
 if(kept&&!kr){
  /* Only memo entries whose arena was kept with its bytes stay valid. */
  for(unsigned m=0;m<s->memoCount;m++){
   int ok=0;for(unsigned i=0;i<4;i++)if(pool->arenas[i].handle==s->memo[m].handle&&
    s->memo[m].hash&&s->memo[m].full&&s->memo[m].length&&s->memo[m].offset+s->memo[m].length<=pool->arenas[i].used)ok=1;
   if(ok)pool->memo[pool->memoCount++]=s->memo[m];
  }
  pool->arenaCur=s->arenaCur;c->nativeUploadPool=pool;
 }
 else if(pool){
  /* A failed release of another arena poisons reuse for this connection. */
  for(unsigned i=0;i<4;i++)if(pool->arenas[i].handle){
   if(kr)a5NativeArenaQuarantine(s,pool->arenas[i].handle);
   free(pool->arenas[i].bytes);
  }
  free(pool);
 }
 if(s->arenaCreates||s->arenaReuses){static unsigned reports;
  if(++reports<=8||!(reports&63)||kr)fprintf(stderr,"A5XELTE Metal upload arena: memo_hits=%u memo_hash_hits=%u memo_retries=%u creates=%u writes=%u resets=%u staged_bytes=%llu result=%x uncertain=%u reused=%u retained=%u\n",s->memoHits,s->memoHashHits,s->memoRetries,s->arenaCreates,s->arenaWrites,s->arenaResets,(unsigned long long)s->stagedBytes,(unsigned)kr,submissionMayBeActive,s->arenaReuses,c->nativeUploadPool?kept:0);
 }
 {static unsigned reports;if(++reports<=8||!(reports&63)||kr)fprintf(stderr,
  "A5XELTE Metal native grouping: span_hits=%u queries_cached=%u stable_queries=%u query_barriers=%u mutation_barriers=%u epoch_barriers=%u capacity_flushes=%u result=%x query_us=%llu transport_us=%llu upload_us=%llu submit_us=%llu\n",
  s->spanHits,s->queryHits,s->stableQueries,s->queryBarriers,s->mutationBarriers,s->mappingBarriers,s->capacityFlushes,(unsigned)kr,(unsigned long long)s->queryUS,(unsigned long long)s->transportUS,
  (unsigned long long)s->uploadUS,(unsigned long long)s->submitUS);}
 if(f)*f=s->last;c->call=s->call;c->context=s->context;nativeBatch=NULL;free(s->packet);free(s->compact);free(s->compact2);
 if(s->fly.done)dispatch_release(s->fly.done);free(s);return kr;
}
