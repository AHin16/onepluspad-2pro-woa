#include "umd.h"
#include "signature.h"

static void shader_bind(Shader *out,Shader &entry) {
 out->module=entry.module;out->dual_module=entry.dual_module;out->compute_pipeline=entry.compute_pipeline;
 out->id=entry.id;out->data=entry.data;out->owner=&entry;
 out->has_so=entry.has_so;out->so_is_vs=entry.so_is_vs;out->so_rasterized_stream=entry.so_rasterized_stream;
}
static volatile LONG g_shader_compiled_cnt=0;
static bool create_shader_impl(Device *d,Shader *s,const UINT *code,const std::vector<uint32_t> &input,const std::vector<uint32_t> &output,const std::vector<uint32_t> &patch,bool dual,unsigned stage,const vkd3d_shader_transform_feedback_info *xfb=nullptr,const std::string &xfb_key={},bool has_so=false,bool so_is_vs=false,UINT so_rast_stream=0) {
 ULONGLONG shd_t0=d->prof.enabled?prof_now():0;
 if(!code || code[1]<2 || code[1]>1048576){ApiLock lk(d);error(d,E_INVALIDARG);return false;}
 UINT input_size=(UINT)input.size(),output_size=(UINT)output.size(),patch_size=(UINT)patch.size();
 ShaderLookup lookup{{
   std::string_view((const char *)code,(size_t)code[1]*4),
   std::string_view((const char *)&stage,sizeof(stage)),
   std::string_view((const char *)&input_size,sizeof(input_size)),
   std::string_view((const char *)input.data(),input.size()*4),
   std::string_view((const char *)&output_size,sizeof(output_size)),
   std::string_view((const char *)output.data(),output.size()*4),
   std::string_view((const char *)&patch_size,sizeof(patch_size)),
   std::string_view((const char *)patch.data(),patch.size()*4),
   std::string_view((const char *)&dual,sizeof(dual)),
   std::string_view(xfb_key.data(),xfb_key.size())
 }};
 lookup.digest=lookup.hash();
 bool has_uav_read_no_fmt=false;
 {
   ApiLock lk(d);
   auto cached=d->shader_cache.find(lookup);
   if(cached!=d->shader_cache.end()) {
     auto &entry=cached->second;
     if(!entry.references){if(entry.previous)entry.previous->next=entry.next;else d->evictable=entry.next;if(entry.next)entry.next->previous=entry.previous;entry.previous=entry.next=nullptr;}
     entry.references++;shader_bind(s,entry);
     if(d->prof.enabled && shd_t0){d->prof.shd_n++;d->prof.shd_qpc+=prof_now()-shd_t0;}
     return true;
   }
   has_uav_read_no_fmt=d->has_uav_read_no_fmt;
 }

 // 阶段 2：优先查询磁盘 SPIR-V 缓存，未命中再无锁多线程并行 DXBC->SPIR-V 编译
 auto owned_data=std::make_unique<ShaderData>();
 SpvDiskKey dkey{};
 {
   uint64_t h1=1469598103934665603ull,h2=0xcbf29ce484222325ull^0x9e3779b97f4a7c15ull;
   uint32_t total_len=0;
   for(auto part:lookup.parts) {
     total_len+=(uint32_t)part.size();
     for(unsigned char byte:part) {
       h1=(h1^byte)*1099511628211ull;
       h2=(h2^((uint64_t)byte+0x55u))*0x100000001b3ull;
       h2^=(h2>>29);
     }
   }
   dkey={h1,h2,total_len,(dual?1u:0u)|(has_uav_read_no_fmt?2u:0u)};
 }
 VkShaderModule mod=VK_NULL_HANDLE,dual_mod=VK_NULL_HANDLE;
 VkPipeline comp_pipe=VK_NULL_HANDLE;
 VkResult vr=VK_SUCCESS;
 std::vector<uint32_t> cached_spv,cached_dual;
 bool disk_hit=spv_cache_lookup(d,dkey,*owned_data,cached_spv,cached_dual);
 if(disk_hit) {
   VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
   mi.codeSize=cached_spv.size()*4;mi.pCode=cached_spv.data();
   vr=d->vk.CreateShaderModule(d->device,&mi,nullptr,&mod);
   if(vr==VK_SUCCESS && dual && !cached_dual.empty()) {
     mi.codeSize=cached_dual.size()*4;mi.pCode=cached_dual.data();
     vr=d->vk.CreateShaderModule(d->device,&mi,nullptr,&dual_mod);
   }
 } else {
   uint32_t shader_tag=(((code[0]>>4)&0xf)>=5)?0x58454853u:0x52444853u;
   vkd3d_shader_dxbc_section_desc sections[4]{};
   size_t section_count=0;
   if(stage==STAGE_CS) {
     sections[section_count++]={shader_tag,{code,(size_t)code[1]*4}};
   } else if(stage==STAGE_HS || stage==STAGE_DS) {
     sections[section_count++]={0x4e475349u,{input.data(),input.size()*4}};
     sections[section_count++]={0x4e47534fu,{output.data(),output.size()*4}};
     sections[section_count++]={0x47534350u,{patch.data(),patch.size()*4}};
     sections[section_count++]={shader_tag,{code,(size_t)code[1]*4}};
   } else {
     sections[section_count++]={0x4e475349u,{input.data(),input.size()*4}};
     sections[section_count++]={0x4e47534fu,{output.data(),output.size()*4}};
     sections[section_count++]={shader_tag,{code,(size_t)code[1]*4}};
   }
   vkd3d_shader_code dxbc{},spirv{},dual_spirv{};
   int result=vkd3d_shader_serialize_dxbc(section_count,sections,&dxbc,nullptr);
   if(result<0){ApiLock lk(d);error(d,E_FAIL);return false;}

   vkd3d_shader_compile_option options[3]{};
   UINT option_count=0;
   if(has_uav_read_no_fmt) {
     options[option_count++]={VKD3D_SHADER_COMPILE_OPTION_TYPED_UAV,VKD3D_SHADER_COMPILE_OPTION_TYPED_UAV_READ_FORMAT_UNKNOWN};
   }
   options[option_count++]={VKD3D_SHADER_COMPILE_OPTION_WRITE_TESS_GEOM_POINT_SIZE,0};

   vkd3d_shader_scan_descriptor_info scan{};scan.type=VKD3D_SHADER_STRUCTURE_TYPE_SCAN_DESCRIPTOR_INFO;
   vkd3d_shader_compile_info ci{};ci.type=VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;ci.next=&scan;ci.source=dxbc;ci.source_type=VKD3D_SHADER_SOURCE_DXBC_TPF;ci.target_type=VKD3D_SHADER_TARGET_SPIRV_BINARY;ci.log_level=VKD3D_SHADER_LOG_NONE;
   ci.options=option_count?options:nullptr;ci.option_count=option_count;
   result=vkd3d_shader_scan(&ci,nullptr);

   std::vector<vkd3d_shader_resource_binding> bindings;
   std::vector<vkd3d_shader_uav_counter_binding> uav_counters;
   if(result>=0) {
     size_t count=0;
     for(UINT i=0;i<scan.descriptor_count;i++) {
       const auto &r=scan.descriptors[i];
       UINT limit=r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_CBV || r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER?16:
                  r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SRV?128:
                  r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_UAV?64:0;
       if(r.count && (!limit || r.register_index>=limit || r.count>limit-r.register_index || r.count>UINT_MAX-count)){
         umd_diag("shader scan limit fail stage=%u type=%u reg=%u cnt=%u",stage,(unsigned)r.type,r.register_index,r.count);
         ApiLock lk(d);error(d,DXGI_ERROR_UNSUPPORTED);result=-1;break;
       }
       count+=r.count;
     }
     if(result>=0)bindings.reserve(count);
   }
   UINT stage_set=(stage==STAGE_CS)?0u:stage;
   if(result>=0)for(UINT i=0;i<scan.descriptor_count;i++) {
     const auto &r=scan.descriptors[i];
     for(UINT n=0;n<r.count;n++) {
       UINT reg=r.register_index+n,set=stage_set,binding=0;bool image=r.resource_type!=VKD3D_SHADER_RESOURCE_BUFFER;
       if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_CBV && reg<16){owned_data->cb.push_back(reg);binding=reg;}
       else if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER && reg<16){owned_data->samplers.push_back(reg);binding=16+reg;}
       else if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SRV && reg<128){owned_data->textures.push_back(reg);owned_data->texel[reg]=!image;owned_data->tex_type[reg]=(uint8_t)r.resource_type;binding=(image?32:160)+reg;}
       else if(r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_UAV && reg<64) {
         owned_data->uavs.push_back(reg);owned_data->uav_texel[reg]=!image;owned_data->uav_type[reg]=(uint8_t)r.resource_type;
         if(stage==STAGE_CS){set=0;binding=(image?288:352)+reg;}
         else {set=DESC_SET_GFX_UAV;binding=(image?0:64)+reg;}
         if(r.flags&VKD3D_SHADER_DESCRIPTOR_INFO_FLAG_UAV_COUNTER) {
           owned_data->uav_counters.push_back(reg);
           vkd3d_shader_uav_counter_binding cb{};
           cb.register_space=r.register_space;cb.register_index=reg;
           cb.binding={set,(stage==STAGE_CS?416u:128u)+reg,1};
           uav_counters.push_back(cb);
         }
       } else {
         umd_diag("shader binding fail stage=%u type=%u reg=%u",stage,(unsigned)r.type,reg);
         ApiLock lk(d);error(d,DXGI_ERROR_UNSUPPORTED);result=-1;break;
       }
       vkd3d_shader_resource_binding b{};b.type=r.type;b.register_space=r.register_space;b.register_index=reg;b.shader_visibility=VKD3D_SHADER_VISIBILITY_ALL;
       b.flags=r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER?(VKD3D_SHADER_BINDING_FLAG_IMAGE|VKD3D_SHADER_BINDING_FLAG_BUFFER):
               r.type==VKD3D_SHADER_DESCRIPTOR_TYPE_CBV?VKD3D_SHADER_BINDING_FLAG_BUFFER:
               image?VKD3D_SHADER_BINDING_FLAG_IMAGE:VKD3D_SHADER_BINDING_FLAG_BUFFER;
       b.binding={set,binding,1};bindings.push_back(b);
     }
   }
   vkd3d_shader_interface_info binding_info{};binding_info.type=VKD3D_SHADER_STRUCTURE_TYPE_INTERFACE_INFO;
   binding_info.bindings=bindings.data();binding_info.binding_count=(UINT)bindings.size();
   binding_info.uav_counters=uav_counters.empty()?nullptr:uav_counters.data();binding_info.uav_counter_count=(UINT)uav_counters.size();
   vkd3d_shader_spirv_target_info target{};target.type=VKD3D_SHADER_STRUCTURE_TYPE_SPIRV_TARGET_INFO;target.environment=VKD3D_SHADER_SPIRV_ENVIRONMENT_VULKAN_1_1;
   vkd3d_shader_transform_feedback_info xfb_local{};
   if(xfb && xfb->element_count) {
     xfb_local=*xfb;xfb_local.next=&target;
     binding_info.next=&xfb_local;
   } else {
     binding_info.next=&target;
   }
   ci.next=&binding_info;
   if(result>=0)result=vkd3d_shader_compile(&ci,&spirv,nullptr);
   vkd3d_shader_free_scan_descriptor_info(&scan);
   if(result<0){
     char *msg=nullptr;
     ci.log_level=VKD3D_SHADER_LOG_WARNING;
     vkd3d_shader_compile(&ci,&spirv,&msg);
     umd_diag("shader_compile failed stage=%u ver=0x%X result=%d msg=%s",stage,code[0],result,msg?msg:"(null)");
     if(msg)vkd3d_shader_free_messages(msg);
     vkd3d_shader_free_shader_code(&dxbc);
     ApiLock lk(d);error(d,DXGI_ERROR_UNSUPPORTED);return false;
   }

   VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mi.codeSize=spirv.size;mi.pCode=(const UINT *)spirv.code;
   vr=d->vk.CreateShaderModule(d->device,&mi,nullptr,&mod);
   if(vr==VK_SUCCESS && dual) {
     target.dual_source_blending=true;
     result=vkd3d_shader_compile(&ci,&dual_spirv,nullptr);
     if(result>=0){mi.codeSize=dual_spirv.size;mi.pCode=(const UINT *)dual_spirv.code;vr=d->vk.CreateShaderModule(d->device,&mi,nullptr,&dual_mod);}
     else umd_diag("dual_shader_compile failed result=%d",result);
   }
   for(auto *slots:{&owned_data->cb,&owned_data->samplers,&owned_data->textures,&owned_data->uavs,&owned_data->uav_counters}){std::sort(slots->begin(),slots->end());slots->erase(std::unique(slots->begin(),slots->end()),slots->end());}
   if(vr==VK_SUCCESS && (!dual || dual_spirv.size)) {
     spv_cache_store(d,dkey,*owned_data,spirv.code,spirv.size,dual_spirv.code,dual_spirv.size);
   }
   vkd3d_shader_free_shader_code(&spirv);
   if(dual_spirv.code)vkd3d_shader_free_shader_code(&dual_spirv);
   vkd3d_shader_free_shader_code(&dxbc);
 }
 if(vr==VK_SUCCESS && stage==STAGE_CS) {
   VkComputePipelineCreateInfo cci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
   cci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
   cci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;cci.stage.module=mod;cci.stage.pName="main";
   cci.layout=d->compute_pipeline_layout;
   vr=d->vk.CreateComputePipelines(d->device,d->pipeline_cache,1,&cci,nullptr,&comp_pipe);
 }
 if(vr!=VK_SUCCESS){
   if(comp_pipe)d->vk.DestroyPipeline(d->device,comp_pipe,nullptr);
   if(mod)d->vk.DestroyShaderModule(d->device,mod,nullptr);
   if(dual_mod)d->vk.DestroyShaderModule(d->device,dual_mod,nullptr);
   ApiLock lk(d);check(d,vr);return false;
 }
 if(disk_hit)for(auto *slots:{&owned_data->cb,&owned_data->samplers,&owned_data->textures,&owned_data->uavs,&owned_data->uav_counters}){std::sort(slots->begin(),slots->end());slots->erase(std::unique(slots->begin(),slots->end()),slots->end());}
 for(UINT slot:owned_data->cb)owned_data->cb_mask|=1u<<slot;
 for(UINT slot:owned_data->samplers)owned_data->sampler_mask|=1u<<slot;
 for(UINT slot:owned_data->textures)owned_data->texture_mask[slot/64]|=1ull<<(slot%64);
 for(UINT slot:owned_data->uavs)owned_data->uav_mask|=1ull<<slot;
 for(UINT slot:owned_data->uav_counters)owned_data->uav_counter_mask|=1ull<<slot;

 LONG cnt=InterlockedIncrement(&g_shader_compiled_cnt);
 if(cnt%500==0)umd_diag("STATS compiled_shaders=%ld",cnt);

 // 阶段 3：短锁写回缓存（若并发已命中则复用）
 ApiLock lk(d);
 auto cached=d->shader_cache.find(lookup);
 if(cached!=d->shader_cache.end()) {
   if(comp_pipe)d->vk.DestroyPipeline(d->device,comp_pipe,nullptr);
   if(mod)d->vk.DestroyShaderModule(d->device,mod,nullptr);
   if(dual_mod)d->vk.DestroyShaderModule(d->device,dual_mod,nullptr);
   auto &entry=cached->second;
   if(!entry.references){if(entry.previous)entry.previous->next=entry.next;else d->evictable=entry.next;if(entry.next)entry.next->previous=entry.previous;entry.previous=entry.next=nullptr;}
   entry.references++;shader_bind(s,entry);
   if(d->prof.enabled && shd_t0){d->prof.shd_n++;d->prof.shd_qpc+=prof_now()-shd_t0;}
   return true;
 }
 if(d->shader_cache.size()>=16384 && d->evictable) {
   Shader *old=d->evictable;d->evictable=old->next;if(d->evictable)d->evictable->previous=nullptr;
   if(old->compute_pipeline)d->vk.DestroyPipeline(d->device,old->compute_pipeline,nullptr);
   d->vk.DestroyShaderModule(d->device,old->module,nullptr);if(old->dual_module)d->vk.DestroyShaderModule(d->device,old->dual_module,nullptr);
   d->shader_cache.erase(*old->key);
 }
 s->module=mod;s->dual_module=dual_mod;s->compute_pipeline=comp_pipe;
 s->has_so=has_so;s->so_is_vs=so_is_vs;s->so_rasterized_stream=so_rast_stream;
 if(stage==STAGE_VS && !has_so) {
   s->vs_code.assign(code,code+code[1]);
   s->vs_in=input;s->vs_out=output;
 }
 s->owned_data=std::move(owned_data);s->data=s->owned_data.get();
 ShaderKey key{{},lookup.digest};size_t bytes=0;for(auto part:lookup.parts)bytes+=part.size();key.bytes.reserve(bytes);for(auto part:lookup.parts)key.bytes.append(part);
 s->id=d->next_shader++;s->references=1;auto entry=d->shader_cache.emplace(std::move(key),std::move(*s));entry.first->second.key=&entry.first->first;shader_bind(s,entry.first->second);
 if(d->prof.enabled && shd_t0){d->prof.shd_n++;d->prof.shd_qpc+=prof_now()-shd_t0;}
 return true;
}
template<class IO> static bool create_shader(Device *d,Shader *s,const UINT *code,const IO *io,unsigned stage) {
 auto in_items=A830CollectEntries(io?io->pInputSignature:nullptr,io?io->NumInputSignatureEntries:0);
 auto out_items=A830CollectEntries(io?io->pOutputSignature:nullptr,io?io->NumOutputSignatureEntries:0);
 std::vector<A830SigItem> unused_patch;
 A830ScanTpfSignatures(code,stage,in_items,out_items,unused_patch);
 auto input=A830SerializeSignature(in_items,stage==STAGE_PS,false);
 auto output=A830SerializeSignature(out_items,stage==STAGE_PS,true);
 UINT color_outs=0;bool has_o1=false;
 for(const auto &e:out_items)if(e.reg<8 && (!e.sys || e.sys==64)){color_outs++;if(e.reg==1)has_o1=true;}
 bool dual=stage==STAGE_PS && color_outs==2 && has_o1;
 bool ok=create_shader_impl(d,s,code,input,output,{},dual,stage);
 if(!ok) {
   umd_diag("shader IO stage=%u io=%p in_cnt=%u out_cnt=%u scanned_in=%u scanned_out=%u",stage,io,io?io->NumInputSignatureEntries:0,io?io->NumOutputSignatureEntries:0,(unsigned)in_items.size(),(unsigned)out_items.size());
 }
 return ok;
}
void shader_release(Device *d,Shader *s) {
 ApiLock lk(d);
 if(s->owner && !--s->owner->references){auto entry=s->owner;entry->previous=nullptr;entry->next=d->evictable;if(d->evictable)d->evictable->previous=entry;d->evictable=entry;}
}
bool shader_create(Device *d,Shader *s,const UINT *code,const D3D10DDIARG_STAGE_IO_SIGNATURES *io,unsigned stage){return create_shader(d,s,code,io,stage);}
bool shader_create(Device *d,Shader *s,const UINT *code,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *io,unsigned stage){return create_shader(d,s,code,io,stage);}
static void build_xfb_from_decl(const SoDecl &decl,const std::vector<A830SigItem> &out_items,
                                std::vector<std::string> &name_storage,
                                std::vector<vkd3d_shader_transform_feedback_element> &elems,
                                std::string &xfb_key) {
 struct ResolvedOut { unsigned reg; std::string name; unsigned index; };
 std::vector<ResolvedOut> resolved;
 resolved.reserve(out_items.size());
 unsigned clip_index=0,cull_index=0;
 for(const auto &it:out_items) {
   std::string_view nm;unsigned sy=0,idx=0,tp=3;
   A830ResolveSigSemantic(it.sys,it.reg,false,true,clip_index,cull_index,nm,sy,idx,tp);
   resolved.push_back({it.reg,std::string(nm),idx});
 }
 name_storage.clear();name_storage.reserve(decl.entries.size());
 elems.clear();elems.reserve(decl.entries.size());
 xfb_key.clear();
 UINT num_strides=(UINT)decl.strides.size();
 xfb_key.append((const char *)&decl.rasterized_stream,sizeof(decl.rasterized_stream));
 xfb_key.append((const char *)&num_strides,sizeof(num_strides));
 if(num_strides)xfb_key.append((const char *)decl.strides.data(),num_strides*sizeof(UINT));
 for(const auto &de:decl.entries) {
   UINT mask=de.mask & 0xfu;
   uint8_t comp_idx=0,comp_cnt=0;
   if(mask) {
     while(!(mask&(1u<<comp_idx)))comp_idx++;
     UINT m=mask>>comp_idx;
     while(m&1u){comp_cnt++;m>>=1;}
   } else {
     comp_cnt=4;
   }
   vkd3d_shader_transform_feedback_element el{};
   el.stream_index=de.stream;
   el.component_index=comp_idx;
   el.component_count=comp_cnt;
   el.output_slot=(uint8_t)de.slot;
   if(de.reg!=~0u) {
     std::string sem="TEXCOORD";unsigned sidx=de.reg;
     for(const auto &ro:resolved)if(ro.reg==de.reg){sem=ro.name;sidx=ro.index;break;}
     name_storage.push_back(std::move(sem));
     el.semantic_name=name_storage.back().c_str();el.semantic_index=sidx;
   }
   elems.push_back(el);
   xfb_key.append((const char *)&de.stream,sizeof(de.stream));
   xfb_key.append((const char *)&de.slot,sizeof(de.slot));
   xfb_key.append((const char *)&de.reg,sizeof(de.reg));
   xfb_key.push_back((char)mask);
 }
}
template<class Entry,class IO>
static bool create_shader_so_impl(Device *d,Shader *s,const UINT *code,const Entry *decl,UINT num_entries,const UINT *strides,UINT num_strides,UINT rast_stream,const IO *io) {
 if(!num_entries)return code?create_shader(d,s,code,io,STAGE_GS):true;
 if(!d->has_xfb){ApiLock lk(d);soft_error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 auto so=std::make_shared<SoDecl>();
 so->rasterized_stream=rast_stream;
 if(num_strides && strides)so->strides.assign(strides,strides+num_strides);
 so->entries.reserve(num_entries);
 for(UINT i=0;i<num_entries;i++) {
   UINT stream=0;
   if constexpr(std::is_same_v<Entry,D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY>)stream=decl[i].Stream;
   so->entries.push_back({stream,decl[i].OutputSlot,decl[i].RegisterIndex,(uint8_t)(decl[i].RegisterMask&0xfu)});
 }
 if(!code) {
   // D3D11 passthrough GS with Stream Output: 运行时传 pShaderCode==nullptr，绘制时挂在当前 VS 上生成带 Xfb 的 VS 模块
   ApiLock lk(d);
   s->id=d->next_shader++;
   s->has_so=true;s->so_is_vs=true;s->so_rasterized_stream=rast_stream;
   s->so_decl=std::move(so);
   return true;
 }
 bool is_vs=((code[0]>>16)==1u || (code[0]>>16)==0xFFFEu);
 unsigned stage=is_vs?STAGE_VS:STAGE_GS;
 auto in_items=A830CollectEntries(io?io->pInputSignature:nullptr,io?io->NumInputSignatureEntries:0);
 auto out_items=A830CollectEntries(io?io->pOutputSignature:nullptr,io?io->NumOutputSignatureEntries:0);
 std::vector<A830SigItem> unused_patch;
 A830ScanTpfSignatures(code,stage,in_items,out_items,unused_patch);
 auto input=A830SerializeSignature(in_items,false,false);
 auto output=A830SerializeSignature(out_items,false,true);
 std::vector<std::string> names;
 std::vector<vkd3d_shader_transform_feedback_element> elems;
 std::string xfb_key;
 build_xfb_from_decl(*so,out_items,names,elems,xfb_key);
 vkd3d_shader_transform_feedback_info xfb{};
 xfb.type=VKD3D_SHADER_STRUCTURE_TYPE_TRANSFORM_FEEDBACK_INFO;
 xfb.elements=elems.data();
 xfb.element_count=(UINT)elems.size();
 xfb.buffer_strides=so->strides.empty()?nullptr:so->strides.data();
 xfb.buffer_stride_count=(UINT)so->strides.size();
 return create_shader_impl(d,s,code,input,output,{},false,stage,&xfb,xfb_key,true,is_vs,rast_stream);
}
VkShaderModule shader_get_vs_so_module(Device *d,Shader *vs,Shader *so_gs) {
 if(!vs || !so_gs)return VK_NULL_HANDLE;
 if(so_gs->module)return so_gs->module;
 if(!so_gs->so_decl || !vs->owner || vs->owner->vs_code.empty())return VK_NULL_HANDLE;
 Shader *vso=vs->owner;
 std::vector<A830SigItem> in_items,out_items,unused_patch;
 // 从保存的 VS 序列化输出签名和 TPF 字节码还原 out_items，确保与 VS 原始语义完全一致
 if(vso->vs_out.size()>=2) {
   UINT cnt=vso->vs_out[0];
   for(UINT i=0;i<cnt && 2+i*6+5<vso->vs_out.size();i++) {
     UINT at=2+i*6;
     out_items.push_back({vso->vs_out[at+2],vso->vs_out[at+4],vso->vs_out[at+5]&0xfu});
   }
 }
 A830ScanTpfSignatures(vso->vs_code.data(),STAGE_VS,in_items,out_items,unused_patch);
 std::vector<std::string> names;
 std::vector<vkd3d_shader_transform_feedback_element> elems;
 std::string xfb_key;
 build_xfb_from_decl(*so_gs->so_decl,out_items,names,elems,xfb_key);
 vkd3d_shader_transform_feedback_info xfb{};
 xfb.type=VKD3D_SHADER_STRUCTURE_TYPE_TRANSFORM_FEEDBACK_INFO;
 xfb.elements=elems.data();
 xfb.element_count=(UINT)elems.size();
 xfb.buffer_strides=so_gs->so_decl->strides.empty()?nullptr:so_gs->so_decl->strides.data();
 xfb.buffer_stride_count=(UINT)so_gs->so_decl->strides.size();
 Shader tmp{};
 // 注意：调用方（prepare_draw）已持有 api_lock，此处临时释放以允许 create_shader_impl 内部加锁
 LeaveCriticalSection(&d->api_lock);
 bool ok=create_shader_impl(d,&tmp,vso->vs_code.data(),vso->vs_in,vso->vs_out,{},false,STAGE_VS,&xfb,xfb_key,true,true,so_gs->so_rasterized_stream);
 EnterCriticalSection(&d->api_lock);
 return ok?tmp.module:VK_NULL_HANDLE;
}
bool shader_create_so(Device *d,Shader *s,const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *p,const D3D10DDIARG_STAGE_IO_SIGNATURES *io) {
 UINT stride=p->StreamOutputStrideInBytes;
 return create_shader_so_impl(d,s,p->pShaderCode,p->pOutputStreamDecl,p->NumEntries,stride?&stride:nullptr,stride?1u:0u,0u,io);
}
bool shader_create_so(Device *d,Shader *s,const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *p,const D3D11_1DDIARG_STAGE_IO_SIGNATURES *io) {
 return create_shader_so_impl(d,s,p->pShaderCode,p->pOutputStreamDecl,p->NumEntries,p->BufferStridesInBytes,p->NumStrides,p->RasterizedStream,io);
}
bool shader_create_tess(Device *d,Shader *s,const UINT *code,const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *io,unsigned stage) {
 if(!d->has_tessellation){ApiLock lk(d);error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 auto in_items=A830CollectEntries(io?io->pInputSignature:nullptr,io?io->NumInputSignatureEntries:0);
 auto out_items=A830CollectEntries(io?io->pOutputSignature:nullptr,io?io->NumOutputSignatureEntries:0);
 auto patch_items=A830CollectEntries(io?io->pPatchConstantSignature:nullptr,io?io->NumPatchConstantSignatureEntries:0);
 A830ScanTpfSignatures(code,stage,in_items,out_items,patch_items);
 auto input=A830SerializeSignature(in_items,false,false);
 auto output=A830SerializeSignature(out_items,false,true);
 auto patch=A830SerializeSignature(patch_items,false,stage==STAGE_HS);
 return create_shader_impl(d,s,code,input,output,patch,false,stage);
}
bool shader_create_compute(Device *d,Shader *s,const UINT *code) {
 return create_shader_impl(d,s,code,{},{},{},false,STAGE_CS);
}
