#include "umd.h"

static bool is_occlusion_query(D3D10DDI_QUERY t){return t==D3D10DDI_QUERY_OCCLUSION || t==D3D10DDI_QUERY_OCCLUSIONPREDICATE;}
static bool is_pipe_stats_query(D3D10DDI_QUERY t){return t==D3D10DDI_QUERY_PIPELINESTATS || t==D3D11DDI_QUERY_PIPELINESTATS;}
static bool is_so_query(D3D10DDI_QUERY t) {
 return t==D3D10DDI_QUERY_STREAMOUTPUTSTATS || t==D3D10DDI_QUERY_STREAMOVERFLOWPREDICATE ||
        (t>=D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM0 && t<=D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM3);
}

static bool query_read_pool(Device *d,Query *q) {
 if(!q->pool || q->slots.empty()){q->cached=true;return true;}
 if(q->type==D3D10DDI_QUERY_TIMESTAMP) {
   uint64_t ts=0;
   VkResult res=d->vk.GetQueryPoolResults(d->device,q->pool,q->slots[0],1,sizeof(ts),&ts,sizeof(ts),VK_QUERY_RESULT_64_BIT);
   if(res==VK_NOT_READY)return false;
   if(!check(d,res))return false;
   q->cached_u64=ts;q->cached=true;q->pool=VK_NULL_HANDLE;q->slots.clear();
   return true;
 }
 if(is_pipe_stats_query(q->type)) {
   for(UINT slot:q->slots) {
     uint64_t r[11]{};
     VkResult res=d->vk.GetQueryPoolResults(d->device,q->pool,slot,1,sizeof(r),r,sizeof(r),VK_QUERY_RESULT_64_BIT);
     if(res==VK_NOT_READY)return false;
     if(!check(d,res))return false;
     q->cached_stats.IAVertices+=r[0];q->cached_stats.IAPrimitives+=r[1];q->cached_stats.VSInvocations+=r[2];
     q->cached_stats.GSInvocations+=r[3];q->cached_stats.GSPrimitives+=r[4];q->cached_stats.CInvocations+=r[5];
     q->cached_stats.CPrimitives+=r[6];q->cached_stats.PSInvocations+=r[7];q->cached_stats.HSInvocations+=r[8];
     q->cached_stats.DSInvocations+=r[9];q->cached_stats.CSInvocations+=r[10];
   }
   q->cached=true;q->pool=VK_NULL_HANDLE;q->slots.clear();
   return true;
 }
 if(is_occlusion_query(q->type)) {
   for(UINT slot:q->slots) {
     uint64_t val=0;
     VkResult res=d->vk.GetQueryPoolResults(d->device,q->pool,slot,1,sizeof(val),&val,sizeof(val),VK_QUERY_RESULT_64_BIT);
     if(res==VK_NOT_READY)return false;
     if(!check(d,res))return false;
     q->cached_u64+=val;
   }
   q->cached=true;q->pool=VK_NULL_HANDLE;q->slots.clear();
   return true;
 }
 q->cached=true;return true;
}

void query_cache_batch(Device *d,Batch &b) {
 for(Query *q:b.batch_queries) {
   if(!q || !q->pool)continue;
   if(q->pool==b.occ_pool || q->pool==b.ts_pool || q->pool==b.ps_pool) {
     bool keep_uncached=q->active;
     query_read_pool(d,q);
     if(keep_uncached)q->cached=false;
   }
 }
 b.batch_queries.clear();
}

static void query_end_active_slot(Device *d,Query *q) {
 if(!q || !q->in_pass_active)return;
 q->in_pass_active=false;
 if(!d->render_pass || q->slots.empty())return;
 if(is_occlusion_query(q->type) && q->pool==d->occ_pool) {
   d->vk.CmdEndQuery(d->cmd,d->occ_pool,q->slots.back());
 } else if(is_pipe_stats_query(q->type) && q->pool==d->ps_pool) {
   d->vk.CmdEndQuery(d->cmd,d->ps_pool,q->slots.back());
 }
}

static void query_refresh_flags(Device *d) {
 bool running=false,pending=false;
 for(Query *q:d->active_queries) {
   if(q->in_pass_active)running=true;
   else pending=true;
 }
 d->has_running_query=running;
 d->has_pending_query_begin=pending;
}

void query_draw_begin(Device *d) {
 bool any_running=d->has_running_query;
 for(Query *q:d->active_queries) {
   if(q->in_pass_active)continue;
   if(is_occlusion_query(q->type) && d->occ_pool && d->occ_next<4096) {
     if(q->pool && q->pool!=d->occ_pool)continue;
     if(!q->pool){q->pool=d->occ_pool;d->batch_queries.push_back(q);}
     UINT slot=d->occ_next++;
     q->slots.push_back(slot);
     d->vk.CmdBeginQuery(d->cmd,d->occ_pool,slot,q->type==D3D10DDI_QUERY_OCCLUSION?VK_QUERY_CONTROL_PRECISE_BIT:0u);
     q->in_pass_active=true;
     any_running=true;
   } else if(is_pipe_stats_query(q->type) && d->ps_pool && d->ps_next<256) {
     if(q->pool && q->pool!=d->ps_pool)continue;
     if(!q->pool){q->pool=d->ps_pool;d->batch_queries.push_back(q);}
     UINT slot=d->ps_next++;
     q->slots.push_back(slot);
     d->vk.CmdBeginQuery(d->cmd,d->ps_pool,slot,0);
     q->in_pass_active=true;
     any_running=true;
   }
 }
 d->has_running_query=any_running;
 d->has_pending_query_begin=false;
}

void query_pass_suspend(Device *d) {
 for(Query *q:d->active_queries) {
   if(q->in_pass_active)query_end_active_slot(d,q);
 }
 d->has_running_query=false;
 d->has_pending_query_begin=!d->active_queries.empty();
}

void query_draw_end(Device *) {
 // 改为 RenderPass 级挂起/恢复（end_pass / QueryEnd 时统一 CmdEndQuery），单 Draw 末尾零开销
}

bool ensure_query_pools(Device *d) {
 if(d->occ_pool)return true;
 for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]}) {
   VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
   qci.queryType=VK_QUERY_TYPE_OCCLUSION;qci.queryCount=4096;
   if(!check(d,d->vk.CreateQueryPool(d->device,&qci,nullptr,&b->occ_pool)))return false;
   qci.queryType=VK_QUERY_TYPE_TIMESTAMP;qci.queryCount=2048;
   if(!check(d,d->vk.CreateQueryPool(d->device,&qci,nullptr,&b->ts_pool)))return false;
   if(d->has_pipeline_stats) {
     qci.queryType=VK_QUERY_TYPE_PIPELINE_STATISTICS;qci.queryCount=256;
     qci.pipelineStatistics=VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_VERTICES_BIT|VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_PRIMITIVES_BIT|
       VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT|VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_INVOCATIONS_BIT|
       VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_PRIMITIVES_BIT|VK_QUERY_PIPELINE_STATISTIC_CLIPPING_INVOCATIONS_BIT|
       VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT|VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT|
       VK_QUERY_PIPELINE_STATISTIC_TESSELLATION_CONTROL_SHADER_PATCHES_BIT|VK_QUERY_PIPELINE_STATISTIC_TESSELLATION_EVALUATION_SHADER_INVOCATIONS_BIT|
       VK_QUERY_PIPELINE_STATISTIC_COMPUTE_SHADER_INVOCATIONS_BIT;
     if(!check(d,d->vk.CreateQueryPool(d->device,&qci,nullptr,&b->ps_pool)))return false;
   }
   b->pools_initialized=false;
   b->occ_next=0;b->ts_next=0;b->ps_next=0;
 }
 if(d->recording) {
   end_pass(d);
   if(d->occ_pool)d->vk.CmdResetQueryPool(d->cmd,d->occ_pool,0,4096u);
   if(d->ts_pool)d->vk.CmdResetQueryPool(d->cmd,d->ts_pool,0,2048u);
   if(d->ps_pool)d->vk.CmdResetQueryPool(d->cmd,d->ps_pool,0,256u);
   d->pools_initialized=true;
 }
 return true;
}

SIZE_T APIENTRY CalcPrivateQuerySize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEQUERY *){return sizeof(Query);}
void APIENTRY CreateQuery(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEQUERY *p,D3D10DDI_HQUERY hq,D3D10DDI_HRTQUERY) {
 Device *d=dev(h);ApiLock lk(d);auto *q=new(hq.pDrvPrivate) Query{};q->type=p->Query;
 if(!is_occlusion_query(q->type) && q->type!=D3D10DDI_QUERY_TIMESTAMP && !is_pipe_stats_query(q->type) &&
    q->type!=D3D10DDI_QUERY_EVENT && q->type!=D3D10DDI_QUERY_TIMESTAMPDISJOINT && !is_so_query(q->type)) {
   umd_diag("CreateQuery unsupported type=%u",(unsigned)q->type);
   error(d,DXGI_ERROR_UNSUPPORTED);
   return;
 }
 if(is_occlusion_query(q->type) || q->type==D3D10DDI_QUERY_TIMESTAMP || is_pipe_stats_query(q->type)) {
   ensure_query_pools(d);
 }
}
void APIENTRY DestroyQuery(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq) {
 Device *d=dev(h);ApiLock lk(d);Query *q=object<Query>(hq);
 if(q->in_pass_active)query_end_active_slot(d,q);
 if(d->predicate==q)d->predicate=nullptr;
 d->active_queries.erase(std::remove(d->active_queries.begin(),d->active_queries.end(),q),d->active_queries.end());
 query_refresh_flags(d);
 for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]})
   b->batch_queries.erase(std::remove(b->batch_queries.begin(),b->batch_queries.end(),q),b->batch_queries.end());
 q->~Query();
}
void APIENTRY QueryBegin(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq) {
 Device *d=dev(h);ApiLock lk(d);Query *q=object<Query>(hq);
 if(q->in_pass_active)query_end_active_slot(d,q);
 for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]})
   b->batch_queries.erase(std::remove(b->batch_queries.begin(),b->batch_queries.end(),q),b->batch_queries.end());
 q->ended=false;q->cached=false;q->pool=VK_NULL_HANDLE;q->slots.clear();
 q->serial=0;q->cached_u64=0;q->cached_stats={};
 if(q->type==D3D10DDI_QUERY_TIMESTAMP)return;
 if((is_occlusion_query(q->type) || (is_pipe_stats_query(q->type) && d->has_pipeline_stats))) {
   if(!q->active)d->active_queries.push_back(q);
   d->has_pending_query_begin=true;
 }
 q->active=true;
}
void APIENTRY QueryEnd(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq) {
 Device *d=dev(h);ApiLock lk(d);Query *q=object<Query>(hq);
 if(q->in_pass_active)query_end_active_slot(d,q);
 if(q->active)d->active_queries.erase(std::remove(d->active_queries.begin(),d->active_queries.end(),q),d->active_queries.end());
 q->active=false;
 query_refresh_flags(d);
 if(!begin(d))return;
 if(q->type==D3D10DDI_QUERY_TIMESTAMP && d->ts_pool) {
   for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]})
     b->batch_queries.erase(std::remove(b->batch_queries.begin(),b->batch_queries.end(),q),b->batch_queries.end());
   q->cached=false;q->slots.clear();q->cached_u64=0;
   if(d->ts_next>=2048){if(!flush(d) || !begin(d))return;}
   UINT slot=d->ts_next++;
   q->pool=d->ts_pool;q->slots.push_back(slot);
   d->batch_queries.push_back(q);
   d->vk.CmdWriteTimestamp(d->cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,d->ts_pool,slot);
 }
 q->serial=d->next_submit;q->ended=true;
}
void APIENTRY QueryGetData(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq,void *data,UINT bytes,UINT flags) {
 Device *d=dev(h);ApiLock lk(d);Query *q=object<Query>(hq);
 if(!q->ended){d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return;}
 if(!q->cached) {
   if(q->serial==d->next_submit && !(flags&D3D10_DDI_GET_DATA_DO_NOT_FLUSH) && !flush(d))return;
   if(!ready(d,q->serial)){if(SUCCEEDED(d->failure))d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return;}
   if(q->pool && !query_read_pool(d,q)){if(SUCCEEDED(d->failure))d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return;}
 }
 if(!data || !bytes)return;
 if(q->type==D3D10DDI_QUERY_EVENT){if(bytes>=sizeof(BOOL))*(BOOL *)data=TRUE;}
 else if(q->type==D3D10DDI_QUERY_TIMESTAMPDISJOINT){
   if(bytes>=sizeof(D3D10_DDI_QUERY_DATA_TIMESTAMP_DISJOINT)){
     auto *v=(D3D10_DDI_QUERY_DATA_TIMESTAMP_DISJOINT *)data;
     double period=d->properties.limits.timestampPeriod>0?d->properties.limits.timestampPeriod:1.0;
     v->Frequency=(UINT64)(1000000000.0/period);v->Disjoint=FALSE;
   }
 } else if(q->type==D3D10DDI_QUERY_TIMESTAMP) {
   if(bytes>=sizeof(UINT64))*(UINT64 *)data=q->cached_u64;
 } else if(is_pipe_stats_query(q->type)) {
   memcpy(data,&q->cached_stats,std::min<size_t>(bytes,sizeof(q->cached_stats)));
 } else if(is_so_query(q->type)) {
   memset(data,0,bytes);
 } else if(q->type==D3D10DDI_QUERY_OCCLUSIONPREDICATE) {
   if(bytes>=sizeof(BOOL))*(BOOL *)data=!!q->cached_u64;
 } else if(q->type==D3D10DDI_QUERY_OCCLUSION) {
   if(bytes>=sizeof(UINT64))*(UINT64 *)data=q->cached_u64;
 }
}
void APIENTRY SetPredication(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq,BOOL value) {
 Device *d=dev(h);ApiLock lk(d);d->predicate=object<Query>(hq);d->predicate_value=value;
}
bool predicate_skip(Device *d) {
 Query *q=d->predicate;
 if(!q || !q->ended)return false;
 if(!q->cached) {
   if(!ready(d,q->serial))return false;
   if(q->pool && !query_read_pool(d,q))return false;
 }
 if(q->type==D3D10DDI_QUERY_OCCLUSIONPREDICATE) {
   bool passed=q->cached_u64!=0;
   return d->predicate_value?passed:!passed;
 }
 return false;
}
void APIENTRY CheckCounterInfo(D3D10DDI_HDEVICE,D3D10DDI_COUNTER_INFO *p){memset(p,0,sizeof(*p));}
void APIENTRY CheckCounter(D3D10DDI_HDEVICE h,D3D10DDI_QUERY,D3D10DDI_COUNTER_TYPE *,UINT *,LPSTR,UINT *,LPSTR,UINT *,LPSTR,UINT *){dev(h)->errors.pfnSetErrorCb(dev(h)->core,E_INVALIDARG);}
