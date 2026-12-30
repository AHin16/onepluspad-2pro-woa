#include "umd.h"

SIZE_T APIENTRY CalcPrivateResourceSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATERESOURCE *){return sizeof(Resource);}
void APIENTRY CreateResource(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATERESOURCE *p,D3D10DDI_HRESOURCE r,D3D10DDI_HRTRESOURCE rt) {
 ApiLock lk(dev(h));
 D3D10DDIARG_CREATERESOURCE desc{};
 desc.pMipInfoList=p->pMipInfoList;desc.pInitialDataUP=p->pInitialDataUP;desc.ResourceDimension=p->ResourceDimension;
 desc.Usage=p->Usage;desc.BindFlags=p->BindFlags;desc.MapFlags=p->MapFlags;desc.MiscFlags=p->MiscFlags;
 desc.Format=p->Format;desc.SampleDesc=p->SampleDesc;desc.MipLevels=p->MipLevels;desc.ArraySize=p->ArraySize;desc.pPrimaryDesc=p->pPrimaryDesc;
 CreateResource(h,&desc,r,rt);
 res(r)->byte_stride=p->ByteStride;
}
static inline UINT clamp_layers_d11(UINT first,UINT count,UINT total) {
 UINT rem=(first<total)?(total-first):1u;
 if(!count || count==~0u)return rem;
 return std::min(count,rem);
}
SIZE_T APIENTRY CalcPrivateShaderResourceViewSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATESHADERRESOURCEVIEW *){return sizeof(View);}
void APIENTRY CreateShaderResourceView(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATESHADERRESOURCEVIEW *p,D3D10DDI_HSHADERRESOURCEVIEW hv,D3D10DDI_HRTSHADERRESOURCEVIEW) {
 ApiLock lk(dev(h));auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;v->view_dimension=p->ResourceDimension;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER) {
   v->first=p->Buffer.FirstElement;v->count=p->Buffer.NumElements;
 } else if(p->ResourceDimension==D3D11DDIRESOURCE_BUFFEREX) {
   v->first=p->BufferEx.FirstElement;v->count=p->BufferEx.NumElements;v->flags=p->BufferEx.Flags;
 } else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE1D) {
   v->level=p->Tex1D.MostDetailedMip;v->levels=p->Tex1D.MipLevels;v->layer=p->Tex1D.FirstArraySlice;v->layers=clamp_layers_d11(v->layer,p->Tex1D.ArraySize,v->resource->layers);
 } else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE3D) {
   v->level=p->Tex3D.MostDetailedMip;v->levels=p->Tex3D.MipLevels;v->layer=0;v->layers=1;
 } else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURECUBE) {
   v->level=p->TexCube.MostDetailedMip;v->levels=p->TexCube.MipLevels;
   v->layer=p->TexCube.First2DArrayFace;
   UINT rem_cubes=(v->layer<v->resource->layers)?std::max(1u,(v->resource->layers-v->layer)/6u):1u;
   UINT cubes=(!p->TexCube.NumCubes || p->TexCube.NumCubes==~0u)?rem_cubes:std::min(p->TexCube.NumCubes,rem_cubes);
   v->layers=cubes*6;
   v->is_cube_array=cubes>1 || p->TexCube.First2DArrayFace>0;
 } else {
   v->level=p->Tex2D.MostDetailedMip;v->levels=p->Tex2D.MipLevels;v->layer=p->Tex2D.FirstArraySlice;v->layers=clamp_layers_d11(v->layer,p->Tex2D.ArraySize,v->resource->layers);
 }
 if(p->ResourceDimension!=D3D10DDIRESOURCE_BUFFER && p->ResourceDimension!=D3D11DDIRESOURCE_BUFFEREX && (v->levels==~0u || !v->levels))
   v->levels=v->resource->levels>v->level?(v->resource->levels-v->level):1u;
 view_create(dev(h),v,true);
}
SIZE_T APIENTRY CalcPrivateDepthStencilViewSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *){return sizeof(View);}
void APIENTRY CreateDepthStencilView(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *p,D3D10DDI_HDEPTHSTENCILVIEW hv,D3D10DDI_HRTDEPTHSTENCILVIEW) {
 ApiLock lk(dev(h));auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;v->view_dimension=p->ResourceDimension;v->flags=p->Flags;
 if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE1D){v->level=p->Tex1D.MipSlice;v->layer=p->Tex1D.FirstArraySlice;v->layers=clamp_layers_d11(v->layer,p->Tex1D.ArraySize,v->resource->layers);}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURECUBE){v->level=p->TexCube.MipSlice;v->layer=p->TexCube.FirstArraySlice;v->layers=clamp_layers_d11(v->layer,p->TexCube.ArraySize,v->resource->layers);}
 else {v->level=p->Tex2D.MipSlice;v->layer=p->Tex2D.FirstArraySlice;v->layers=clamp_layers_d11(v->layer,p->Tex2D.ArraySize,v->resource->layers);}
 view_create(dev(h),v);
}
void APIENTRY ResourceCopyRegion(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE dst,UINT ds,UINT x,UINT y,UINT z,D3D10DDI_HRESOURCE src,UINT ss,const D3D10_DDI_BOX *box,UINT){ResourceCopyRegion(h,dst,ds,x,y,z,src,ss,box);}
void APIENTRY ResourceUpdateSubResourceUP(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE r,UINT sub,const D3D10_DDI_BOX *box,const void *data,UINT pitch,UINT slice,UINT){ResourceUpdateSubResourceUP(h,r,sub,box,data,pitch,slice);}
void APIENTRY SetRenderTargets(D3D10DDI_HDEVICE h,const D3D10DDI_HRENDERTARGETVIEW *v,UINT count,UINT clear,D3D10DDI_HDEPTHSTENCILVIEW depth,const D3D11DDI_HUNORDEREDACCESSVIEW *uav_views,const UINT *init_counts,UINT uav_start,UINT uavs,UINT range_start,UINT range_size) {
 Device *d=dev(h);ApiLock lk(d);
 SetRenderTargets(h,v,count,clear,depth);
 UINT r_end=std::min(64u,range_start+range_size);
 for(UINT i=range_start;i<r_end;i++) {
   if(d->om_uavs[i]){d->om_uavs[i]=nullptr;d->descriptor_dirty[DESC_SET_GFX_UAV]=true;}
 }
 for(UINT i=0;i<uavs && uav_start+i<64;i++) {
   View *uv=uav_views?object<View>(uav_views[i]):nullptr;
   if(d->om_uavs[uav_start+i]!=uv){d->om_uavs[uav_start+i]=uv;d->descriptor_dirty[DESC_SET_GFX_UAV]=true;}
   if(uv && init_counts && init_counts[i]!=~0u)uav_init_counter(d,uv,init_counts[i]);
 }
}
#define CONSTANTS(stage,index) \
void APIENTRY stage##SetConstantBuffers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HRESOURCE *r,const UINT *first,const UINT *sizes) { \
 set_constant_buffers(dev(h),index,start,count,r,first,sizes); \
}
CONSTANTS(Vs,STAGE_VS)
CONSTANTS(Ps,STAGE_PS)
CONSTANTS(Gs,STAGE_GS)
CONSTANTS(Hs,STAGE_HS)
CONSTANTS(Ds,STAGE_DS)
CONSTANTS(Cs,STAGE_CS)
#undef CONSTANTS
SIZE_T APIENTRY CalcPrivateBlendStateSize(D3D10DDI_HDEVICE,const D3D11_1_DDI_BLEND_DESC *){return sizeof(Blend);}
void APIENTRY CreateBlendState(D3D10DDI_HDEVICE h,const D3D11_1_DDI_BLEND_DESC *p,D3D10DDI_HBLENDSTATE hs,D3D10DDI_HRTBLENDSTATE) {
 Device *d=dev(h);ApiLock lk(d);auto *s=new(hs.pDrvPrivate) Blend{};s->desc=*p;
 for(UINT i=0;i<8;i++) {
   if(p->RenderTarget[i].LogicOpEnable) {
     if(!d->has_logic_op){error(d,DXGI_ERROR_UNSUPPORTED);return;}
     s->logic_op=true;
   }
 }
 if(p->RenderTarget[0].BlendEnable) {
   const auto &rt=p->RenderTarget[0];
   for(auto factor:{rt.SrcBlend,rt.DestBlend,rt.SrcBlendAlpha,rt.DestBlendAlpha})
     s->dual|=factor>=D3D10_DDI_BLEND_SRC1_COLOR && factor<=D3D10_DDI_BLEND_INV_SRC1_ALPHA;
 }
 std::string key(1,1);key.append((const char *)p,sizeof(*p));
 auto [entry,inserted]=d->state_keys.emplace(std::move(key),d->state_keys.size()+1);
 s->id=entry->second;
}
SIZE_T APIENTRY CalcPrivateRasterizerStateSize(D3D10DDI_HDEVICE,const D3D11_1_DDI_RASTERIZER_DESC *){return sizeof(Raster);}
void APIENTRY CreateRasterizerState(D3D10DDI_HDEVICE h,const D3D11_1_DDI_RASTERIZER_DESC *p,D3D10DDI_HRASTERIZERSTATE s,D3D10DDI_HRTRASTERIZERSTATE rt) {
 D3D10_DDI_RASTERIZER_DESC desc{};desc.FillMode=p->FillMode;desc.CullMode=p->CullMode;desc.FrontCounterClockwise=p->FrontCounterClockwise;
 desc.DepthBias=p->DepthBias;desc.DepthBiasClamp=p->DepthBiasClamp;desc.SlopeScaledDepthBias=p->SlopeScaledDepthBias;desc.DepthClipEnable=p->DepthClipEnable;
 desc.ScissorEnable=p->ScissorEnable;desc.MultisampleEnable=p->MultisampleEnable;desc.AntialiasedLineEnable=p->AntialiasedLineEnable;CreateRasterizerState(h,&desc,s,rt);
}
SIZE_T APIENTRY CalcPrivateShaderSize(D3D10DDI_HDEVICE,const UINT *,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateVertexShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,0);}
void APIENTRY CreatePixelShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,1);}
void APIENTRY CreateGeometryShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *p){shader_create(dev(h),new(s.pDrvPrivate) Shader{},code,p,2);}
SIZE_T APIENTRY CalcPrivateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *){return sizeof(Shader);}
void APIENTRY CreateGeometryShaderWithStreamOutput(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *p,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *io) {
 shader_create_so(dev(h),new(s.pDrvPrivate) Shader{},p,io);
}
static void APIENTRY Discard(D3D10DDI_HDEVICE,D3D11DDI_HANDLETYPE,void *,const D3D10_DDI_RECT *,UINT) {
 // 始终保留 LOAD_OP_LOAD，避免 Adreno 830 TBDR 局部/透明绘制将未初始化 GMEM 瓦片写回纹理
}
static bool direct_flip_format_compat(DXGI_FORMAT a,DXGI_FORMAT b) {
 if(a==b)return true;
 auto is_bgra=[](DXGI_FORMAT f) {
   return f==DXGI_FORMAT_B8G8R8A8_UNORM || f==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
          f==DXGI_FORMAT_B8G8R8A8_TYPELESS || f==DXGI_FORMAT_B8G8R8X8_UNORM ||
          f==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f==DXGI_FORMAT_B8G8R8X8_TYPELESS;
 };
 auto is_rgba=[](DXGI_FORMAT f) {
   return f==DXGI_FORMAT_R8G8B8A8_UNORM || f==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
          f==DXGI_FORMAT_R8G8B8A8_TYPELESS;
 };
 auto is_rgb10=[](DXGI_FORMAT f) {
   return f==DXGI_FORMAT_R10G10B10A2_UNORM || f==DXGI_FORMAT_R10G10B10A2_TYPELESS;
 };
 return (is_bgra(a) && is_bgra(b)) || (is_rgba(a) && is_rgba(b)) || (is_rgb10(a) && is_rgb10(b));
}
static void APIENTRY CheckDirectFlipSupport(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE h1,D3D10DDI_HRESOURCE h2,UINT flags,BOOL *supported) {
 if(!supported)return;
 *supported=FALSE;
 Device *d=dev(h);ApiLock lk(d);
 Resource *r1=res(h1),*r2=res(h2);
 /* 硬件 DPU 仅支持 VSync 锁存翻页，拒绝 Immediate DirectFlip */
 if(!flags &&
    r1 && r2 && r1->allocation && r2->allocation &&
    r1->storage.external && r2->storage.external &&
    r1->dimension==D3D10DDIRESOURCE_TEXTURE2D && r2->dimension==D3D10DDIRESOURCE_TEXTURE2D &&
    r1->samples<=1 && r2->samples<=1 && r1->levels<=1 && r2->levels<=1 && r1->layers<=1 && r2->layers<=1 &&
    r1->width && r1->height && r1->width==r2->width && r1->height==r2->height &&
    r1->pitch && r1->pitch==r2->pitch &&
    direct_flip_format_compat(r1->format,r2->format))
   *supported=TRUE;
}
static void APIENTRY SetResourceMinLOD(D3D10DDI_HDEVICE,D3D10DDI_HRESOURCE,FLOAT){}
#define SHADER(stage) \
static void APIENTRY stage##SetShaderWithIfaces(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s,UINT count,const UINT *,const D3D11DDIARG_POINTERDATA *){if(count){error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}stage##SetShader(h,s);}
SHADER(Vs)
SHADER(Ps)
SHADER(Gs)
#undef SHADER
static void APIENTRY ClearView(D3D10DDI_HDEVICE h,D3D11DDI_HANDLETYPE type,void *handle,const FLOAT color[4],const D3D10_DDI_RECT *rects,UINT count) {
 ApiLock lk(dev(h));if(type==D3D11_1DDI_HT_VIDEODECODEROUTPUTVIEW){VideoDecode::Clear(dev(h),handle,color,rects,count);return;}
 if(type!=D3D10DDI_HT_RENDERTARGETVIEW){soft_error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}
 Device *d=dev(h);if(predicate_skip(d))return;
 D3D10DDI_HRENDERTARGETVIEW hv{handle};if(!count){FLOAT value[4];memcpy(value,color,sizeof(value));ClearRenderTargetView(h,hv,value);return;}
 auto *v=(View *)handle;Resource *r=v->resource;
 UINT width=std::max(1u,r->width>>v->level),height=std::max(1u,r->height>>v->level);auto &areas=d->clear_rects;areas.clear();areas.reserve(count);
 UINT ly=v->layers?v->layers:1u;
 for(UINT i=0;i<count;i++) {
   LONG left=std::max(0L,rects[i].left),top=std::max(0L,rects[i].top),right=std::min((LONG)width,rects[i].right),bottom=std::min((LONG)height,rects[i].bottom);
   if(right>left && bottom>top)areas.push_back({{{left,top},{(UINT)(right-left),(UINT)(bottom-top)}},0,ly});
 }
 if(areas.empty())return;
 if(areas.size()==1 && r->samples==1 && areas[0].rect.offset.x==0 && areas[0].rect.offset.y==0 && areas[0].rect.extent.width==width && areas[0].rect.extent.height==height) {
   FLOAT value[4];memcpy(value,color,sizeof(value));ClearRenderTargetView(h,hv,value);return;
 }
 if(!view_create(d,v) || !begin(d))return;
 if(!v->image){soft_error(d,DXGI_ERROR_UNSUPPORTED);return;}
 std::array<VkImageView,1> views{v->image};std::array<VkFormat,9> formats{};formats[0]=format(v->format);
 VkRenderPass pass=render_pass(d,formats,1,{},r->samples);if(!pass)return;
 if(!std::equal(d->pass_views.begin(),d->pass_views.end(),views.begin(),views.end()) || d->pass_formats!=formats || d->pass_targets!=1 || d->pass_samples!=r->samples || d->pass_layers!=ly)end_pass(d);
 access(d,r->storage,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true,v->level,1,v->layer,v->layers);
 if(!begin_pass(d,pass,views,formats,width,height,1,r->samples,{},ly))return;
 VkClearAttachment clear{};clear.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
 fill_clear_color(v->format,color,clear.clearValue.color);
 d->vk.CmdClearAttachments(d->cmd,1,&clear,(UINT)areas.size(),areas.data());
 r->storage.discarded=0;
 end_pass(d);
}
static void APIENTRY DrawIndexedInstancedIndirect(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE buf,UINT offset){draw_indirect(dev(h),res(buf),offset,true);}
static void APIENTRY DrawInstancedIndirect(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE buf,UINT offset){draw_indirect(dev(h),res(buf),offset,false);}
static SIZE_T APIENTRY CalcPrivateTessellationShaderSize(D3D10DDI_HDEVICE,const UINT *,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *){return sizeof(Shader);}
static void APIENTRY CreateHullShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *io){shader_create_tess(dev(h),new(s.pDrvPrivate) Shader{},code,io,STAGE_HS);}
static void APIENTRY CreateDomainShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *io){shader_create_tess(dev(h),new(s.pDrvPrivate) Shader{},code,io,STAGE_DS);}
static void APIENTRY CreateComputeShader(D3D10DDI_HDEVICE h,const UINT *code,D3D10DDI_HSHADER s,D3D10DDI_HRTSHADER){shader_create_compute(dev(h),new(s.pDrvPrivate) Shader{},code);}
static void APIENTRY HsSetShader(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s){set_shader_stage(dev(h),STAGE_HS,object<Shader>(s));}
static void APIENTRY DsSetShader(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s){set_shader_stage(dev(h),STAGE_DS,object<Shader>(s));}
static void APIENTRY CsSetShader(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s){set_shader_stage(dev(h),STAGE_CS,object<Shader>(s));}
static void APIENTRY HsSetShaderWithIfaces(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s,UINT count,const UINT *,const D3D11DDIARG_POINTERDATA *){if(count){error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}HsSetShader(h,s);}
static void APIENTRY DsSetShaderWithIfaces(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s,UINT count,const UINT *,const D3D11DDIARG_POINTERDATA *){if(count){error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}DsSetShader(h,s);}
static void APIENTRY CsSetShaderWithIfaces(D3D10DDI_HDEVICE h,D3D10DDI_HSHADER s,UINT count,const UINT *,const D3D11DDIARG_POINTERDATA *){if(count){error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}CsSetShader(h,s);}
static void APIENTRY HsSetShaderResources(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSHADERRESOURCEVIEW *v){set_srvs_stage(dev(h),STAGE_HS,start,count,v);}
static void APIENTRY DsSetShaderResources(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSHADERRESOURCEVIEW *v){set_srvs_stage(dev(h),STAGE_DS,start,count,v);}
static void APIENTRY CsSetShaderResources(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSHADERRESOURCEVIEW *v){set_srvs_stage(dev(h),STAGE_CS,start,count,v);}
static void APIENTRY HsSetSamplers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSAMPLER *s){set_samplers_stage(dev(h),STAGE_HS,start,count,s);}
static void APIENTRY DsSetSamplers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSAMPLER *s){set_samplers_stage(dev(h),STAGE_DS,start,count,s);}
static void APIENTRY CsSetSamplers(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D10DDI_HSAMPLER *s){set_samplers_stage(dev(h),STAGE_CS,start,count,s);}
static SIZE_T APIENTRY CalcPrivateUnorderedAccessViewSize(D3D10DDI_HDEVICE,const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *){return sizeof(View);}
static void APIENTRY CreateUnorderedAccessView(D3D10DDI_HDEVICE h,const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *p,D3D11DDI_HUNORDEREDACCESSVIEW hv,D3D11DDI_HRTUNORDEREDACCESSVIEW) {
 ApiLock lk(dev(h));auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;v->view_dimension=p->ResourceDimension;v->is_uav=true;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER) {
   v->first=p->Buffer.FirstElement;v->count=p->Buffer.NumElements;v->flags=p->Buffer.Flags;
 } else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE1D) {
   v->level=p->Tex1D.MipSlice;v->layer=p->Tex1D.FirstArraySlice;v->layers=clamp_layers_d11(v->layer,p->Tex1D.ArraySize,v->resource->layers);
 } else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE3D) {
   v->level=p->Tex3D.MipSlice;v->layer=p->Tex3D.FirstW;v->layers=clamp_layers_d11(v->layer,p->Tex3D.WSize,std::max(1u,v->resource->depth>>v->level));
 } else {
   v->level=p->Tex2D.MipSlice;v->layer=p->Tex2D.FirstArraySlice;v->layers=clamp_layers_d11(v->layer,p->Tex2D.ArraySize,v->resource->layers);
 }
 uav_view_create(dev(h),v);
}
static void APIENTRY DestroyUnorderedAccessView(D3D10DDI_HDEVICE h,D3D11DDI_HUNORDEREDACCESSVIEW hv) {
 Device *d=dev(h);ApiLock lk(d);View *v=object<View>(hv);
 for(UINT i=0;i<64;i++){
   if(d->cs_uavs[i]==v){d->cs_uavs[i]=nullptr;d->descriptor_dirty[DESC_SET_CS]=true;}
   if(d->om_uavs[i]==v){d->om_uavs[i]=nullptr;d->descriptor_dirty[DESC_SET_GFX_UAV]=true;}
 }
 view_destroy(d,v);v->~View();
}
static void clear_uav_buffer(Device *d,View *v,const uint32_t vals[4]) {
 Resource *r=v->resource;
 bool is_raw=(v->flags&D3D11_DDI_BUFFER_UAV_FLAG_RAW)!=0;
 bool is_structured=(v->format==DXGI_FORMAT_UNKNOWN && r->byte_stride>0);
 VkDeviceSize stride=is_raw?4:(is_structured?r->byte_stride:pixel_bytes(v->format));
 if(!stride)stride=4;
 VkDeviceSize offset=(VkDeviceSize)v->first*stride;
 VkDeviceSize range=(VkDeviceSize)v->count*stride;
 if(offset>=r->storage.capacity)return;
 if(!range || offset+range>r->storage.capacity)range=r->storage.capacity-offset;
 range&=~3ull;
 if(!range)return;
 access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 if(stride==4 || (vals[0]==vals[1] && vals[0]==vals[2] && vals[0]==vals[3])) {
   d->vk.CmdFillBuffer(d->cmd,r->storage.buffer,offset,range,vals[0]);
   return;
 }
 VkDeviceSize up_off=0;Storage *staging=upload_space(d,range,up_off);if(!staging)return;
 auto *dst=(uint32_t *)((char *)staging->map+up_off);
 UINT comps=(UINT)std::min<VkDeviceSize>(4,std::max<VkDeviceSize>(1,stride/4));
 for(VkDeviceSize i=0;i<range/4;i++)dst[i]=vals[i%comps];
 if(!sync_memory(d,*staging,false,up_off,range))return;
 access(d,*staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
 VkBufferCopy copy{up_off,offset,range};
 d->vk.CmdCopyBuffer(d->cmd,staging->buffer,r->storage.buffer,1,&copy);
}
static void APIENTRY ClearUnorderedAccessViewUint(D3D10DDI_HDEVICE h,D3D11DDI_HUNORDEREDACCESSVIEW hv,const UINT color[4]) {
 Device *d=dev(h);ApiLock lk(d);if(predicate_skip(d))return;
 View *v=object<View>(hv);if(!v || !v->resource || !uav_view_create(d,v) || !begin(d))return;
 if(v->resource->storage.buffer){clear_uav_buffer(d,v,color);return;}
 access(d,v->resource->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v->level,1,v->layer,v->layers);
 VkClearColorValue c{};memcpy(c.uint32,color,16);
 VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,v->level,1,v->resource->dimension==D3D10DDIRESOURCE_TEXTURE3D?0u:v->layer,v->resource->dimension==D3D10DDIRESOURCE_TEXTURE3D?1u:v->layers};
 d->vk.CmdClearColorImage(d->cmd,v->resource->storage.image,VK_IMAGE_LAYOUT_GENERAL,&c,1,&range);
}
static void APIENTRY ClearUnorderedAccessViewFloat(D3D10DDI_HDEVICE h,D3D11DDI_HUNORDEREDACCESSVIEW hv,const FLOAT color[4]) {
 Device *d=dev(h);ApiLock lk(d);if(predicate_skip(d))return;
 View *v=object<View>(hv);if(!v || !v->resource || !uav_view_create(d,v) || !begin(d))return;
 if(v->resource->storage.buffer){uint32_t u[4];memcpy(u,color,16);clear_uav_buffer(d,v,u);return;}
 access(d,v->resource->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v->level,1,v->layer,v->layers);
 VkClearColorValue c{};memcpy(c.float32,color,16);
 VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,v->level,1,v->resource->dimension==D3D10DDIRESOURCE_TEXTURE3D?0u:v->layer,v->resource->dimension==D3D10DDIRESOURCE_TEXTURE3D?1u:v->layers};
 d->vk.CmdClearColorImage(d->cmd,v->resource->storage.image,VK_IMAGE_LAYOUT_GENERAL,&c,1,&range);
}
static void APIENTRY CsSetUnorderedAccessViews(D3D10DDI_HDEVICE h,UINT start,UINT count,const D3D11DDI_HUNORDEREDACCESSVIEW *v,const UINT *init_counts) {
 Device *d=dev(h);ApiLock lk(d);
 if(start>64 || count>64-start){error(d,E_INVALIDARG);return;}
 for(UINT i=0;i<count;i++) {
   View *uv=v?object<View>(v[i]):nullptr;
   if(d->cs_uavs[start+i]!=uv){d->cs_uavs[start+i]=uv;d->descriptor_dirty[DESC_SET_CS]=true;}
   if(uv && init_counts && init_counts[i]!=~0u)uav_init_counter(d,uv,init_counts[i]);
 }
}
static void APIENTRY Dispatch(D3D10DDI_HDEVICE h,UINT x,UINT y,UINT z){dispatch(dev(h),x,y,z);}
static void APIENTRY DispatchIndirect(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE buf,UINT offset){dispatch_indirect(dev(h),res(buf),offset);}
static void APIENTRY CopyStructureCount(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE dst_h,UINT dst_offset,D3D11DDI_HUNORDEREDACCESSVIEW src_h) {
 Device *d=dev(h);ApiLock lk(d);Resource *dst=res(dst_h);View *src=object<View>(src_h);
 if(!dst || !dst->storage.buffer || !src || !begin(d))return;
 if(!src->counter.buffer && !uav_view_create(d,src))return;
 if(!src->counter.buffer)return;
 end_pass(d);
 access(d,src->counter,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
 access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 VkBufferCopy copy{0,dst_offset,4};
 d->vk.CmdCopyBuffer(d->cmd,src->counter.buffer,dst->storage.buffer,1,&copy);
}
static void APIENTRY UpdateTileMappings(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE,UINT,const D3DWDDM1_3DDI_TILED_RESOURCE_COORDINATE *,const D3DWDDM1_3DDI_TILE_REGION_SIZE *,D3D10DDI_HRESOURCE,UINT,const UINT *,const UINT *,const UINT *,UINT){umd_diag("UpdateTileMappings unsup");soft_error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY CopyTileMappings(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE,const D3DWDDM1_3DDI_TILED_RESOURCE_COORDINATE *,D3D10DDI_HRESOURCE,const D3DWDDM1_3DDI_TILED_RESOURCE_COORDINATE *,const D3DWDDM1_3DDI_TILE_REGION_SIZE *,UINT){soft_error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY CopyTiles(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE,const D3DWDDM1_3DDI_TILED_RESOURCE_COORDINATE *,const D3DWDDM1_3DDI_TILE_REGION_SIZE *,D3D10DDI_HRESOURCE,UINT64,UINT){soft_error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY UpdateTiles(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE,const D3DWDDM1_3DDI_TILED_RESOURCE_COORDINATE *,const D3DWDDM1_3DDI_TILE_REGION_SIZE *,const VOID *,UINT){soft_error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY TiledResourceBarrier(D3D10DDI_HDEVICE,D3D11DDI_HANDLETYPE,VOID *,D3D11DDI_HANDLETYPE,VOID *){}
static void APIENTRY GetMipPacking(D3D10DDI_HDEVICE,D3D10DDI_HRESOURCE,UINT *packed,UINT *tiles){if(packed)*packed=0;if(tiles)*tiles=0;}
static void APIENTRY ResizeTilePool(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE,UINT64){soft_error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY SetMarker(D3D10DDI_HDEVICE){}
static void APIENTRY SetMarkerMode(D3D10DDI_HDEVICE,D3DWDDM1_3DDI_MARKER_TYPE,UINT){}

template<class T> static void fill_d3d11_functions(T *f) {
 f->pfnResourceConvert=ResourceCopy;f->pfnResourceConvertRegion=ResourceCopyRegion;
 f->pfnDrawIndexedInstancedIndirect=DrawIndexedInstancedIndirect;f->pfnDrawInstancedIndirect=DrawInstancedIndirect;
 f->pfnHsSetShaderResources=HsSetShaderResources;f->pfnHsSetShader=HsSetShader;f->pfnHsSetSamplers=HsSetSamplers;f->pfnHsSetConstantBuffers=HsSetConstantBuffers;
 f->pfnDsSetShaderResources=DsSetShaderResources;f->pfnDsSetShader=DsSetShader;f->pfnDsSetSamplers=DsSetSamplers;f->pfnDsSetConstantBuffers=DsSetConstantBuffers;
 f->pfnCreateHullShader=CreateHullShader;f->pfnCreateDomainShader=CreateDomainShader;f->pfnCalcPrivateTessellationShaderSize=CalcPrivateTessellationShaderSize;
 f->pfnVsSetShaderWithIfaces=VsSetShaderWithIfaces;f->pfnPsSetShaderWithIfaces=PsSetShaderWithIfaces;f->pfnGsSetShaderWithIfaces=GsSetShaderWithIfaces;
 f->pfnHsSetShaderWithIfaces=HsSetShaderWithIfaces;f->pfnDsSetShaderWithIfaces=DsSetShaderWithIfaces;f->pfnCsSetShaderWithIfaces=CsSetShaderWithIfaces;
 f->pfnCreateComputeShader=CreateComputeShader;f->pfnCsSetShader=CsSetShader;f->pfnCsSetShaderResources=CsSetShaderResources;f->pfnCsSetSamplers=CsSetSamplers;f->pfnCsSetConstantBuffers=CsSetConstantBuffers;
 f->pfnCalcPrivateUnorderedAccessViewSize=CalcPrivateUnorderedAccessViewSize;f->pfnCreateUnorderedAccessView=CreateUnorderedAccessView;f->pfnDestroyUnorderedAccessView=DestroyUnorderedAccessView;
 f->pfnClearUnorderedAccessViewUint=ClearUnorderedAccessViewUint;f->pfnClearUnorderedAccessViewFloat=ClearUnorderedAccessViewFloat;f->pfnCsSetUnorderedAccessViews=CsSetUnorderedAccessViews;
 f->pfnDispatch=Dispatch;f->pfnDispatchIndirect=DispatchIndirect;f->pfnCopyStructureCount=CopyStructureCount;
 f->pfnSetResourceMinLOD=SetResourceMinLOD;f->pfnDiscard=Discard;f->pfnAssignDebugBinary=nullptr;
 f->pfnDynamicConstantBufferMapNoOverwrite=ResourceMap;f->pfnCheckDirectFlipSupport=CheckDirectFlipSupport;f->pfnClearView=ClearView;
}
void d3d11_functions(D3D11_1DDI_DEVICEFUNCS *f) { fill_d3d11_functions(f); }
void wddm1_3_functions(D3DWDDM1_3DDI_DEVICEFUNCS *f) {
 fill_d3d11_functions(f);
 f->pfnUpdateTileMappings=UpdateTileMappings;
 f->pfnCopyTileMappings=CopyTileMappings;
 f->pfnCopyTiles=CopyTiles;
 f->pfnUpdateTiles=UpdateTiles;
 f->pfnTiledResourceBarrier=TiledResourceBarrier;
 f->pfnGetMipPacking=GetMipPacking;
 f->pfnResizeTilePool=ResizeTilePool;
 f->pfnSetMarker=SetMarker;
 f->pfnSetMarkerMode=SetMarkerMode;
}
