#include "umd.h"

static uint64_t state_id(Device *d,std::string key){ApiLock lk(d);auto [entry,inserted]=d->state_keys.emplace(std::move(key),d->state_keys.size()+1);return entry->second;}
template<class T> static void append_state(std::string &key,const T &value){key.append((const char *)&value,sizeof(value));}

void set_constant_buffers(Device *d,UINT stage,UINT start,UINT count,const D3D10DDI_HRESOURCE *resources,const UINT *first,const UINT *sizes) {
 ApiLock lk(d);
 if(stage>=ALL_STAGES || start>16 || count>16-start){error(d,E_INVALIDARG);return;}
 UINT dirty_idx=stage==STAGE_CS?DESC_SET_CS:stage;
 Shader *shader=d->shaders[stage];
 UINT cb_mask=shader?shader->data->cb_mask:0u;
 bool dirty=d->descriptor_dirty[dirty_idx];
 UINT dyn=stage==STAGE_CS?CS_DYN_CB:GFX_DYN_CB[stage];
 VkDeviceSize max_ubo=d->properties.limits.maxUniformBufferRange?d->properties.limits.maxUniformBufferRange:65536u;
 auto eff_range=[&](Resource *res_ptr,UINT off,UINT cnt)->VkDeviceSize {
   if(!res_ptr || off>=res_ptr->width)return 65536u;
   VkDeviceSize sz=(VkDeviceSize)res_ptr->width-off;
   if(cnt)sz=std::min(sz,(VkDeviceSize)cnt);
   if(sz>max_ubo)sz=max_ubo;
   return sz;
 };
 for(UINT i=0;i<count;i++) {
   UINT slot=start+i,offset=first?first[i]*16:0,size=sizes?sizes[i]*16:0;Resource *r=res(resources[i]);
   Resource *old_r=d->cb[stage][slot];
   if(!dirty && (cb_mask&(1u<<slot))) {
     UINT old_off=d->cb_first[stage][slot],old_cnt=d->cb_count[stage][slot];
     bool need_dirty=old_r!=r || old_cnt!=size;
     if(!need_dirty && old_off!=offset) {
       if(slot>=dyn)need_dirty=true;
       else if(r) {
         bool old_oob=(old_off>=r->width),new_oob=(offset>=r->width);
         need_dirty=(old_oob!=new_oob) || (eff_range(r,old_off,old_cnt)!=eff_range(r,offset,size));
       }
     }
     if(need_dirty)dirty=true;
   }
   d->cb[stage][slot]=r;d->cb_first[stage][slot]=offset;d->cb_count[stage][slot]=size;
   if(slot>=dyn && old_r!=r) {
     if(old_r && old_r->non_dyn_cb_refs[stage]) {
       if(--old_r->non_dyn_cb_refs[stage]==0)old_r->non_dyn_cb_stage_mask&=(uint8_t)~(1u<<stage);
     }
     if(r) {
       if(++r->non_dyn_cb_refs[stage]==1)r->non_dyn_cb_stage_mask|=(uint8_t)(1u<<stage);
       d->non_dyn_cb_mask[stage]|=(uint16_t)(1u<<slot);
       d->non_dyn_cb_stages|=(uint8_t)(1u<<stage);
     } else {
       d->non_dyn_cb_mask[stage]&=(uint16_t)~(1u<<slot);
       if(!d->non_dyn_cb_mask[stage])d->non_dyn_cb_stages&=(uint8_t)~(1u<<stage);
     }
   }
 }
 d->descriptor_dirty[dirty_idx]=dirty;
}
void set_shader_stage(Device *d,UINT stage,Shader *p) {
 ApiLock lk(d);
 if(stage>=ALL_STAGES)return;
 if(d->shaders[stage]==p)return;
 d->shaders[stage]=p;
 if(stage==STAGE_CS) {
   d->descriptor_dirty[DESC_SET_CS]=true;
 } else {
   d->pipeline_dirty=true;
   d->descriptor_dirty[stage]=true;
   if(p && p->data->uav_mask)d->descriptor_dirty[DESC_SET_GFX_UAV]=true;
 }
}
void set_samplers_stage(Device *d,UINT stage,UINT start,UINT count,const D3D10DDI_HSAMPLER *s) {
 ApiLock lk(d);
 if(stage>=ALL_STAGES || start>16 || count>16-start){error(d,E_INVALIDARG);return;}
 UINT dirty_idx=stage==STAGE_CS?DESC_SET_CS:stage;
 Shader *shader=d->shaders[stage];
 Sampler **dst=d->samplers[stage].data()+start;
 if(!shader || d->descriptor_dirty[dirty_idx]) {
   for(UINT i=0;i<count;i++)dst[i]=object<Sampler>(s[i]);
   return;
 }
 UINT smask=shader->data->sampler_mask;
 bool dirty=false;
 for(UINT i=0;i<count;i++) {
   Sampler *p=object<Sampler>(s[i]);
   if(!dirty && (smask&(1u<<(start+i))) && dst[i]!=p)dirty=true;
   dst[i]=p;
 }
 if(dirty)d->descriptor_dirty[dirty_idx]=true;
}
void set_srvs_stage(Device *d,UINT stage,UINT start,UINT count,const D3D10DDI_HSHADERRESOURCEVIEW *v) {
 ApiLock lk(d);
 if(stage>=ALL_STAGES || start>128 || count>128-start){error(d,E_INVALIDARG);return;}
 UINT dirty_idx=stage==STAGE_CS?DESC_SET_CS:stage;
 Shader *shader=d->shaders[stage];
 View **dst=d->textures[stage].data()+start;
 if(!shader || d->descriptor_dirty[dirty_idx]) {
   for(UINT i=0;i<count;i++)dst[i]=object<View>(v[i]);
   return;
 }
 const uint64_t m0=shader->data->texture_mask[0],m1=shader->data->texture_mask[1];
 bool dirty=false;
 for(UINT i=0;i<count;i++) {
   View *p=object<View>(v[i]);
   if(!dirty && dst[i]!=p) {
     UINT slot=start+i;
     uint64_t m=(slot<64)?m0:m1;
     if(m&(1ull<<(slot&63u)))dirty=true;
   }
   dst[i]=p;
 }
 if(dirty)d->descriptor_dirty[dirty_idx]=true;
}
#define STAGE(name,index) \
void APIENTRY name##SetShader(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s){set_shader_stage(dev(h),index,object<Shader>(s));} \
void APIENTRY name##SetConstantBuffers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HRESOURCE *r){set_constant_buffers(dev(h),index,start,count,r);} \
void APIENTRY name##SetSamplers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSAMPLER *s){set_samplers_stage(dev(h),index,start,count,s);} \
void APIENTRY name##SetShaderResources(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSHADERRESOURCEVIEW *v){set_srvs_stage(dev(h),index,start,count,v);}
STAGE(Vs,STAGE_VS)
STAGE(Ps,STAGE_PS)
STAGE(Gs,STAGE_GS)
#undef STAGE

SIZE_T APIENTRY CalcPrivateShaderSize(D3D10DDI_HDEVICE,const UINT *,const D3D10DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateVertexShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,io,STAGE_VS);}
void APIENTRY CreatePixelShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,io,STAGE_PS);}
void APIENTRY CreateGeometryShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,io,STAGE_GS);}
void APIENTRY DestroyShader(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s){Shader *p=object<Shader>(s);shader_release(dev(h),p);p->~Shader();}
SIZE_T APIENTRY CalcPrivateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *,const D3D10DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *p,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D10DDIARG_STAGE_IO_SIGNATURES *io){shader_create_so(dev(h),new(s.pDrvPrivate) Shader{},p,io);}
void APIENTRY SoSetTargets(D3D10DDI_HDEVICE h,UINT count,UINT clear,const D3D10DDI_HRESOURCE *r,const UINT *offsets) {
 Device *d=dev(h);ApiLock lk(d);
 if(count>4 || clear>4-count){error(d,E_INVALIDARG);return;}
 for(UINT i=0;i<count;i++) {
   Resource *p=r?res(r[i]):nullptr;
   UINT off=offsets?offsets[i]:0u;
   d->so_targets[i]=p;d->so_offsets[i]=off;
   if(p){d->so_mask|=1u<<i;if(off!=~0u)p->so_counter_valid=false;}
   else d->so_mask&=~(1u<<i);
 }
 for(UINT i=0;i<clear;i++){UINT slot=count+i;d->so_targets[slot]=nullptr;d->so_offsets[slot]=0;d->so_mask&=~(1u<<slot);}
}
SIZE_T APIENTRY CalcPrivateSamplerSize(D3D10DDI_HDEVICE,const D3D10_DDI_SAMPLER_DESC *){return sizeof(Sampler);}
static VkSamplerAddressMode address(D3D10_DDI_TEXTURE_ADDRESS_MODE m){switch(m){case D3D10_DDI_TEXTURE_ADDRESS_WRAP:return VK_SAMPLER_ADDRESS_MODE_REPEAT;case D3D10_DDI_TEXTURE_ADDRESS_MIRROR:return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;case D3D10_DDI_TEXTURE_ADDRESS_BORDER:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;case D3D10_DDI_TEXTURE_ADDRESS_MIRRORONCE:return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;default:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;}}
void APIENTRY CreateSampler(D3D10DDI_HDEVICE h,const D3D10_DDI_SAMPLER_DESC *p,D3D10DDI_HSAMPLER hs,D3D10DDI_HRTSAMPLER) {
 Device *d=dev(h);ApiLock lk(d);auto *s=new(hs.pDrvPrivate) Sampler{};VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
 ci.magFilter=D3D10_DDI_DECODE_MAG_FILTER(p->Filter)==D3D10_DDI_FILTER_TYPE_LINEAR?VK_FILTER_LINEAR:VK_FILTER_NEAREST;ci.minFilter=D3D10_DDI_DECODE_MIN_FILTER(p->Filter)==D3D10_DDI_FILTER_TYPE_LINEAR?VK_FILTER_LINEAR:VK_FILTER_NEAREST;
 ci.mipmapMode=D3D10_DDI_DECODE_MIP_FILTER(p->Filter)==D3D10_DDI_FILTER_TYPE_LINEAR?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST;ci.addressModeU=address(p->AddressU);ci.addressModeV=address(p->AddressV);ci.addressModeW=address(p->AddressW);
 ci.mipLodBias=p->MipLODBias;ci.anisotropyEnable=D3D10_DDI_DECODE_IS_ANISOTROPIC_FILTER(p->Filter);ci.maxAnisotropy=(float)std::max(1u,p->MaxAnisotropy);ci.compareEnable=D3D10_DDI_DECODE_IS_COMPARISON_FILTER(p->Filter);ci.compareOp=p->ComparisonFunc?(VkCompareOp)(p->ComparisonFunc-1):VK_COMPARE_OP_NEVER;ci.minLod=p->MinLOD;ci.maxLod=p->MaxLOD;
 ci.borderColor=p->BorderColor[3]==0?VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK:(p->BorderColor[0]==1 && p->BorderColor[1]==1 && p->BorderColor[2]==1)?VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE:VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
 check(d,d->vk.CreateSampler(d->device,&ci,nullptr,&s->handle));
 s->uid=++d->next_uid;
}
void APIENTRY DestroySampler(D3D10DDI_HDEVICE h,D3D10DDI_HSAMPLER hs){Device *d=dev(h);ApiLock lk(d);Sampler *s=object<Sampler>(hs);if(s->handle){if((d->recording || d->submitted || d->pending[0].submitted || d->pending[1].submitted) && begin(d))d->retired_samplers.push_back(s->handle);else d->vk.DestroySampler(d->device,s->handle,nullptr);}s->~Sampler();}

SIZE_T APIENTRY CalcPrivateElementLayoutSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEELEMENTLAYOUT *){return sizeof(Layout);}
void APIENTRY CreateElementLayout(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEELEMENTLAYOUT *p,D3D10DDI_HELEMENTLAYOUT hl,D3D10DDI_HRTELEMENTLAYOUT){auto *l=new(hl.pDrvPrivate) Layout{};l->elements.assign(p->pVertexElements,p->pVertexElements+p->NumElements);std::string key(1,0);append_state(key,p->NumElements);for(const auto &e:l->elements){if(e.InputSlot<32)l->slots|=1u<<e.InputSlot;append_state(key,e.InputSlot);append_state(key,e.AlignedByteOffset);append_state(key,e.Format);append_state(key,e.InputSlotClass);append_state(key,e.InstanceDataStepRate);append_state(key,e.InputRegister);}l->id=state_id(dev(h),std::move(key));}
void APIENTRY DestroyElementLayout(D3D10DDI_HDEVICE,D3D10DDI_HELEMENTLAYOUT l){object<Layout>(l)->~Layout();}
void APIENTRY IaSetInputLayout(D3D10DDI_HDEVICE h,D3D10DDI_HELEMENTLAYOUT l){Device *d=dev(h);ApiLock lk(d);Layout *p=object<Layout>(l);d->pipeline_dirty|=d->layout!=p;d->layout=p;}
void APIENTRY IaSetTopology(D3D10DDI_HDEVICE h,D3D10_DDI_PRIMITIVE_TOPOLOGY t){Device *d=dev(h);ApiLock lk(d);d->pipeline_dirty|=d->topology!=t;d->topology=t;}
void APIENTRY IaSetVertexBuffers(D3D10DDI_HDEVICE h,UINT first,UINT count,const D3D10DDI_HRESOURCE *r,const UINT *strides,const UINT *offsets){Device *d=dev(h);ApiLock lk(d);if(first>32 || count>32-first){error(d,E_INVALIDARG);return;}for(UINT i=0;i<count;i++){UINT slot=first+i;Resource *p=res(r[i]);if(!d->has_dyn_state){bool had_res=d->vertices[slot].resource!=nullptr;bool has_res=p!=nullptr;d->pipeline_dirty|=d->layout && (d->layout->slots&(1u<<slot)) && (d->vertices[slot].stride!=strides[i] || had_res!=has_res);}d->vertices[slot]={p,strides[i],offsets[i]};if(p)d->vertex_mask|=1u<<slot;else d->vertex_mask&=~(1u<<slot);}}
void APIENTRY IaSetIndexBuffer(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE r,DXGI_FORMAT f,UINT offset){Device *d=dev(h);ApiLock lk(d);d->indices=res(r);d->index_size=f==DXGI_FORMAT_R16_UINT?2:4;d->index_offset=offset;}
void APIENTRY Draw(D3D10DDI_HDEVICE h,UINT count,UINT first){draw(dev(h),count,first,0,1,0,false);}
void APIENTRY DrawIndexed(D3D10DDI_HDEVICE h,UINT count,UINT first,INT bias){draw(dev(h),count,first,bias,1,0,true);}
void APIENTRY DrawInstanced(D3D10DDI_HDEVICE h,UINT count,UINT instances,UINT first,UINT first_instance){draw(dev(h),count,first,0,instances,first_instance,false);}
void APIENTRY DrawIndexedInstanced(D3D10DDI_HDEVICE h,UINT count,UINT instances,UINT first,INT bias,UINT first_instance){draw(dev(h),count,first,bias,instances,first_instance,true);}
void APIENTRY DrawAuto(D3D10DDI_HDEVICE h){draw_auto(dev(h));}

SIZE_T APIENTRY CalcPrivateBlendStateSize(D3D10DDI_HDEVICE,const D3D10_DDI_BLEND_DESC *){return sizeof(Blend);}
void APIENTRY CreateBlendState(D3D10DDI_HDEVICE h,const D3D10_DDI_BLEND_DESC *p,D3D10DDI_HBLENDSTATE hs,D3D10DDI_HRTBLENDSTATE) {
 auto *s=new(hs.pDrvPrivate) Blend{};
 s->desc.AlphaToCoverageEnable=p->AlphaToCoverageEnable;
 s->desc.IndependentBlendEnable=TRUE;
 for(UINT i=0;i<8;i++) {
   auto &rt=s->desc.RenderTarget[i];
   rt.BlendEnable=p->BlendEnable[i];rt.LogicOpEnable=FALSE;
   rt.SrcBlend=p->SrcBlend;rt.DestBlend=p->DestBlend;rt.BlendOp=p->BlendOp;
   rt.SrcBlendAlpha=p->SrcBlendAlpha;rt.DestBlendAlpha=p->DestBlendAlpha;rt.BlendOpAlpha=p->BlendOpAlpha;
   rt.RenderTargetWriteMask=p->RenderTargetWriteMask[i];
 }
 if(p->BlendEnable[0])for(auto factor:{p->SrcBlend,p->DestBlend,p->SrcBlendAlpha,p->DestBlendAlpha})s->dual|=factor>=D3D10_DDI_BLEND_SRC1_COLOR && factor<=D3D10_DDI_BLEND_INV_SRC1_ALPHA;
 std::string key(1,1);append_state(key,s->desc);s->id=state_id(dev(h),std::move(key));
}
void APIENTRY DestroyBlendState(D3D10DDI_HDEVICE,D3D10DDI_HBLENDSTATE hs){object<Blend>(hs)->~Blend();}
void APIENTRY SetBlendState(D3D10DDI_HDEVICE h,D3D10DDI_HBLENDSTATE hs,const FLOAT color[4],UINT mask){Device *d=dev(h);ApiLock lk(d);Blend *p=object<Blend>(hs);d->pipeline_dirty|=d->blend!=p || d->sample_mask!=mask;d->blend=p;if(memcmp(d->blend_color,color,16)){memcpy(d->blend_color,color,16);d->blend_dirty=true;}d->sample_mask=mask;}
SIZE_T APIENTRY CalcPrivateDepthStencilStateSize(D3D10DDI_HDEVICE,const D3D10_DDI_DEPTH_STENCIL_DESC *){return sizeof(Depth);}
void APIENTRY CreateDepthStencilState(D3D10DDI_HDEVICE h,const D3D10_DDI_DEPTH_STENCIL_DESC *p,D3D10DDI_HDEPTHSTENCILSTATE hs,D3D10DDI_HRTDEPTHSTENCILSTATE){auto *s=new(hs.pDrvPrivate) Depth{};s->desc=*p;std::string key(1,2);append_state(key,*p);s->id=state_id(dev(h),std::move(key));}
void APIENTRY DestroyDepthStencilState(D3D10DDI_HDEVICE,D3D10DDI_HDEPTHSTENCILSTATE hs){object<Depth>(hs)->~Depth();}
void APIENTRY SetDepthStencilState(D3D10DDI_HDEVICE h,D3D10DDI_HDEPTHSTENCILSTATE hs,UINT ref){Device *d=dev(h);ApiLock lk(d);Depth *p=object<Depth>(hs);if(d->depth!=p){if(d->has_dyn_state)d->depth_dirty=true;else d->pipeline_dirty=true;d->depth=p;}if(d->stencil_ref!=ref){d->stencil_ref=ref;d->stencil_dirty=true;}}
SIZE_T APIENTRY CalcPrivateRasterizerStateSize(D3D10DDI_HDEVICE,const D3D10_DDI_RASTERIZER_DESC *){return sizeof(Raster);}
void APIENTRY CreateRasterizerState(D3D10DDI_HDEVICE h,const D3D10_DDI_RASTERIZER_DESC *p,D3D10DDI_HRASTERIZERSTATE hs,D3D10DDI_HRTRASTERIZERSTATE){auto *s=new(hs.pDrvPrivate) Raster{};s->desc=*p;std::string key(1,3);append_state(key,*p);s->id=state_id(dev(h),std::move(key));}
void APIENTRY DestroyRasterizerState(D3D10DDI_HDEVICE,D3D10DDI_HRASTERIZERSTATE hs){object<Raster>(hs)->~Raster();}
void APIENTRY SetRasterizerState(D3D10DDI_HDEVICE h,D3D10DDI_HRASTERIZERSTATE hs){Device *d=dev(h);ApiLock lk(d);Raster *p=object<Raster>(hs);if(d->raster!=p){if(d->has_dyn_state){UINT old_st=d->raster?(((d->raster->desc.FillMode==D3D10_DDI_FILL_WIREFRAME)?1u:0u)|(!d->raster->desc.DepthClipEnable?2u:0u)):0u;UINT new_st=p?(((p->desc.FillMode==D3D10_DDI_FILL_WIREFRAME)?1u:0u)|(!p->desc.DepthClipEnable?2u:0u)):0u;if(old_st!=new_st)d->pipeline_dirty=true;d->raster_dirty=true;}else d->pipeline_dirty=true;d->scissor_dirty=true;d->raster=p;}}
void APIENTRY SetViewports(D3D10DDI_HDEVICE h,UINT count,UINT,const D3D10_DDI_VIEWPORT *v) {
 Device *d=dev(h);ApiLock lk(d);
 UINT n=(v && count)?std::min(count,d->has_multi_viewport?16u:1u):0u;
 if(n==d->viewport_count && (!n || memcmp(d->viewports.data(),v,n*sizeof(D3D10_DDI_VIEWPORT))==0))return;
 if(n) {
   UINT old_n=std::max(1u,d->viewport_count),new_n=std::max(1u,n);
   if(old_n!=new_n){d->pipeline_dirty=true;d->scissor_dirty=true;}
   d->viewport_count=n;
   memcpy(d->viewports.data(),v,n*sizeof(D3D10_DDI_VIEWPORT));
 } else {
   if(d->viewport_count>1){d->pipeline_dirty=true;d->scissor_dirty=true;}
   d->viewport_count=0;
 }
 d->viewport_dirty=true;
}
void APIENTRY SetScissorRects(D3D10DDI_HDEVICE h,UINT count,UINT,const D3D10_DDI_RECT *r) {
 Device *d=dev(h);ApiLock lk(d);
 UINT n=(r && count)?std::min(count,d->has_multi_viewport?16u:1u):0u;
 if(n==d->scissor_count && (!n || memcmp(d->scissors.data(),r,n*sizeof(D3D10_DDI_RECT))==0))return;
 d->scissor_count=n;
 if(n)memcpy(d->scissors.data(),r,n*sizeof(D3D10_DDI_RECT));
 d->scissor_dirty=true;
}
void APIENTRY SetRenderTargets(D3D10DDI_HDEVICE h,const D3D10DDI_HRENDERTARGETVIEW *views,UINT count,UINT clear,D3D10DDI_HDEPTHSTENCILVIEW depth){Device *d=dev(h);ApiLock lk(d);if(count>8 || clear>8-count){error(d,E_INVALIDARG);return;}View *dv=object<View>(depth);bool changed=(d->target_count!=count || d->depth_view!=dv);d->pipeline_dirty|=d->target_count!=count;if(d->depth_view!=dv)d->depth_dirty=true;for(UINT i=0;i<count;i++){View *v=object<View>(views[i]);if(d->targets[i]!=v){changed=true;d->targets[i]=v;}}for(UINT i=0;i<clear;i++)d->targets[count+i]=nullptr;if(changed){d->targets_dirty=true;d->pass_targets_synced=false;}d->target_count=count;d->depth_view=dv;}
void APIENTRY GenMips(D3D10DDI_HDEVICE h,D3D10DDI_HSHADERRESOURCEVIEW hv) {
 Device *d=dev(h);ApiLock lk(d);View *v=object<View>(hv);if(!v || !v->resource || !v->resource->storage.image)return;
 Resource *r=v->resource;if(!begin(d))return;
 for(UINT i=v->level+1;i<v->level+v->levels;i++) {
   access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,i-1,1,v->layer,v->layers);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,i,1,v->layer,v->layers);VkImageBlit b{};b.srcSubresource={aspects(v->format),i-1,v->layer,v->layers};b.dstSubresource={aspects(v->format),i,v->layer,v->layers};b.srcOffsets[1]={(INT)std::max(1u,r->width>>(i-1)),(INT)std::max(1u,r->height>>(i-1)),(INT)std::max(1u,r->depth>>(i-1))};b.dstOffsets[1]={(INT)std::max(1u,r->width>>i),(INT)std::max(1u,r->height>>i),(INT)std::max(1u,r->depth>>i)};
   d->vk.CmdBlitImage(d->cmd,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_LINEAR);
 }
}
