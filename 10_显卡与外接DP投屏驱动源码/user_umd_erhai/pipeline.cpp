#include "umd.h"
#include "bigcore_sched.h"

static VkBlendFactor blend_factor(D3D10_DDI_BLEND b) {
 switch(b){
 case D3D10_DDI_BLEND_ZERO:return VK_BLEND_FACTOR_ZERO;case D3D10_DDI_BLEND_ONE:return VK_BLEND_FACTOR_ONE;
 case D3D10_DDI_BLEND_SRC_COLOR:return VK_BLEND_FACTOR_SRC_COLOR;case D3D10_DDI_BLEND_INV_SRC_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
 case D3D10_DDI_BLEND_SRC_ALPHA:return VK_BLEND_FACTOR_SRC_ALPHA;case D3D10_DDI_BLEND_INV_SRC_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
 case D3D10_DDI_BLEND_DEST_ALPHA:return VK_BLEND_FACTOR_DST_ALPHA;case D3D10_DDI_BLEND_INV_DEST_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
 case D3D10_DDI_BLEND_DEST_COLOR:return VK_BLEND_FACTOR_DST_COLOR;case D3D10_DDI_BLEND_INV_DEST_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
 case D3D10_DDI_BLEND_SRC_ALPHASAT:return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
 case D3D10_DDI_BLEND_BLEND_FACTOR:return VK_BLEND_FACTOR_CONSTANT_COLOR;case D3D10_DDI_BLEND_INVBLEND_FACTOR:return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
 case D3D10_DDI_BLEND_SRC1_COLOR:return VK_BLEND_FACTOR_SRC1_COLOR;case D3D10_DDI_BLEND_INV_SRC1_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
 case D3D10_DDI_BLEND_SRC1_ALPHA:return VK_BLEND_FACTOR_SRC1_ALPHA;case D3D10_DDI_BLEND_INV_SRC1_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
 default:return VK_BLEND_FACTOR_ONE;}
}
static VkLogicOp map_logic_op(D3D11_1_DDI_LOGIC_OP op) {
 switch(op) {
 case D3D11_1_DDI_LOGIC_OP_CLEAR:return VK_LOGIC_OP_CLEAR;
 case D3D11_1_DDI_LOGIC_OP_SET:return VK_LOGIC_OP_SET;
 case D3D11_1_DDI_LOGIC_OP_COPY:return VK_LOGIC_OP_COPY;
 case D3D11_1_DDI_LOGIC_OP_COPY_INVERTED:return VK_LOGIC_OP_COPY_INVERTED;
 case D3D11_1_DDI_LOGIC_OP_NOOP:return VK_LOGIC_OP_NO_OP;
 case D3D11_1_DDI_LOGIC_OP_INVERT:return VK_LOGIC_OP_INVERT;
 case D3D11_1_DDI_LOGIC_OP_AND:return VK_LOGIC_OP_AND;
 case D3D11_1_DDI_LOGIC_OP_NAND:return VK_LOGIC_OP_NAND;
 case D3D11_1_DDI_LOGIC_OP_OR:return VK_LOGIC_OP_OR;
 case D3D11_1_DDI_LOGIC_OP_NOR:return VK_LOGIC_OP_NOR;
 case D3D11_1_DDI_LOGIC_OP_XOR:return VK_LOGIC_OP_XOR;
 case D3D11_1_DDI_LOGIC_OP_EQUIV:return VK_LOGIC_OP_EQUIVALENT;
 case D3D11_1_DDI_LOGIC_OP_AND_REVERSE:return VK_LOGIC_OP_AND_REVERSE;
 case D3D11_1_DDI_LOGIC_OP_AND_INVERTED:return VK_LOGIC_OP_AND_INVERTED;
 case D3D11_1_DDI_LOGIC_OP_OR_REVERSE:return VK_LOGIC_OP_OR_REVERSE;
 case D3D11_1_DDI_LOGIC_OP_OR_INVERTED:return VK_LOGIC_OP_OR_INVERTED;
 default:return VK_LOGIC_OP_COPY;
 }
}
static VkStencilOp stencil_op(D3D10_DDI_STENCIL_OP o) {
 static const VkStencilOp ops[]={VK_STENCIL_OP_KEEP,VK_STENCIL_OP_KEEP,VK_STENCIL_OP_ZERO,VK_STENCIL_OP_REPLACE,VK_STENCIL_OP_INCREMENT_AND_CLAMP,VK_STENCIL_OP_DECREMENT_AND_CLAMP,VK_STENCIL_OP_INVERT,VK_STENCIL_OP_INCREMENT_AND_WRAP,VK_STENCIL_OP_DECREMENT_AND_WRAP};
 return (unsigned)o<9?ops[o]:VK_STENCIL_OP_KEEP;
}
static VkStencilOpState stencil(const D3D10_DDI_DEPTH_STENCILOP_DESC &s,UINT read,UINT write) {
 VkCompareOp cmp=s.StencilFunc?(VkCompareOp)(s.StencilFunc-1):VK_COMPARE_OP_ALWAYS;
 return {stencil_op(s.StencilFailOp),stencil_op(s.StencilPassOp),stencil_op(s.StencilDepthFailOp),cmp,read,write,0};
}
static VkPrimitiveTopology topology(D3D10_DDI_PRIMITIVE_TOPOLOGY t) {
 if(t>=D3D11_DDI_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST && t<=D3D11_DDI_PRIMITIVE_TOPOLOGY_32_CONTROL_POINT_PATCHLIST)
   return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
 switch(t){
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_POINTLIST:return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINELIST:return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINESTRIP:return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINELIST_ADJ:return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ:return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
 case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
 default:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;}
}

VkRenderPass render_pass(Device *d,const std::array<VkFormat,9> &formats,UINT targets,const std::array<VkImageAspectFlags,9> &discarded,UINT samples) {
 if(targets>8){error(d,E_INVALIDARG);return VK_NULL_HANDLE;}
 RenderPassKey key{formats,discarded,targets,samples};
 auto found=d->render_passes.find(key);if(found!=d->render_passes.end())return found->second;
 std::array<VkAttachmentDescription,9> attachments;std::array<VkAttachmentReference,8> colors;UINT attachment_count=0;
 VkSampleCountFlagBits sc=(VkSampleCountFlagBits)samples;
 auto load_op=[](VkImageAspectFlags flags,VkImageAspectFlags asp)->VkAttachmentLoadOp {
   if(flags&(asp<<8))return VK_ATTACHMENT_LOAD_OP_CLEAR;
   if(flags&asp)return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
   return VK_ATTACHMENT_LOAD_OP_LOAD;
 };
 for(UINT i=0;i<targets;i++) {
   VkAttachmentReference ref{VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_GENERAL};
   if(formats[i]!=VK_FORMAT_UNDEFINED){ref.attachment=attachment_count;attachments[attachment_count++]={0,formats[i],sc,load_op(discarded[i],VK_IMAGE_ASPECT_COLOR_BIT),VK_ATTACHMENT_STORE_OP_STORE,VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_DONT_CARE,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL};}
   colors[i]=ref;
 }
 VkAttachmentReference depth{VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_GENERAL};bool has_depth=formats[8]!=VK_FORMAT_UNDEFINED;
 if(has_depth){depth.attachment=attachment_count;attachments[attachment_count++]={0,formats[8],sc,load_op(discarded[8],VK_IMAGE_ASPECT_DEPTH_BIT),VK_ATTACHMENT_STORE_OP_STORE,load_op(discarded[8],VK_IMAGE_ASPECT_STENCIL_BIT),VK_ATTACHMENT_STORE_OP_STORE,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL};}
 VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=targets;sub.pColorAttachments=colors.data();sub.pDepthStencilAttachment=has_depth?&depth:nullptr;
 VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};ci.attachmentCount=attachment_count;ci.pAttachments=attachments.data();ci.subpassCount=1;ci.pSubpasses=&sub;
 VkRenderPass pass=VK_NULL_HANDLE;if(!check(d,d->vk.CreateRenderPass(d->device,&ci,nullptr,&pass)))return VK_NULL_HANDLE;
 d->render_passes.emplace(key,pass);return pass;
}
bool begin_pass(Device *d,VkRenderPass pass,std::span<const VkImageView> views,const std::array<VkFormat,9> &formats,UINT width,UINT height,UINT targets,UINT samples,std::span<const VkClearValue> clears,UINT layers) {
 if(d->barrier_batching)barrier_flush(d);
 if(!layers)layers=1;
 if(!std::equal(d->pass_views.begin(),d->pass_views.end(),views.begin(),views.end()) || d->pass_formats!=formats || d->pass_targets!=targets || d->pass_samples!=samples || d->pass_layers!=layers)end_pass(d);
 if(d->render_pass)return true;
 FramebufferKey key;key.count=(UINT)views.size();key.formats=formats;key.width=width;key.height=height;key.targets=targets;key.samples=samples;key.layers=layers;
 if(key.count>key.views.size()){error(d,E_INVALIDARG);return false;}
 std::copy(views.begin(),views.end(),key.views.begin());
 auto found=d->framebuffers.find(key);
 VkFramebuffer fb=found==d->framebuffers.end()?VK_NULL_HANDLE:found->second.handle;
 if(!fb) {
   VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fci.renderPass=pass;fci.attachmentCount=(UINT)views.size();fci.pAttachments=views.data();fci.width=width;fci.height=height;fci.layers=layers;
   if(!check(d,d->vk.CreateFramebuffer(d->device,&fci,nullptr,&fb)))return false;
   if(d->framebuffers.size()>=1024){auto old=d->framebuffers.find(*d->framebuffers.front().key);d->retired_framebuffers.push_back(old->second.handle);d->framebuffers.erase(old);}
   d->framebuffers.insert(key,fb);
 }
 VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};rp.renderPass=pass;rp.framebuffer=fb;rp.renderArea.extent={width,height};
 rp.clearValueCount=(UINT)clears.size();rp.pClearValues=clears.empty()?nullptr:clears.data();
 if(d->prof.enabled)d->prof.beg_rp++;
 d->vk.CmdBeginRenderPass(d->cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);d->render_pass=true;d->pass_targets_synced=true;d->pass_views.assign(views.begin(),views.end());d->pass_formats=formats;d->pass_targets=targets;d->pass_samples=samples;d->pass_layers=layers;return true;
}

static __declspec(noinline) VkDescriptorSet build_stage_descriptor_set(Device *d,UINT stage,Shader *shader,UINT dyn) {
 VkDescriptorSet set=alloc_descriptor_set(d,d->sets[stage]);
 if(!set)return VK_NULL_HANDLE;
 VkWriteDescriptorSet writes[160];VkDescriptorBufferInfo buffers[16];VkDescriptorImageInfo images[144];VkBufferView bviews[128];UINT count=0;
 VkDeviceSize max_ubo=d->properties.limits.maxUniformBufferRange?d->properties.limits.maxUniformBufferRange:65536u;
 for(UINT i:shader->data->cb) {
   Resource *r=d->cb[stage][i];VkDeviceSize offset=r?d->cb_first[stage][i]:0,size=r?r->width:65536;
   if(offset>=size){r=nullptr;offset=0;size=65536;}else size-=offset;
   if(r && d->cb_count[stage][i])size=std::min(size,(VkDeviceSize)d->cb_count[stage][i]);
   if(size>max_ubo)size=max_ubo;
   VkBuffer buf=r?(r->cb_ring_owner?r->cb_ring_buffer:r->storage.buffer):d->dummy_buffer.buffer;
   VkDeviceSize full_off=(r && r->cb_ring_owner)?((VkDeviceSize)r->cb_ring_offset+offset):offset;
   buffers[i]={buf,i<dyn?0:full_off,size};
   auto &write=writes[count++];write={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=set;write.dstBinding=i;write.descriptorCount=1;write.descriptorType=i<dyn?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;write.pBufferInfo=buffers+i;
 }
 for(UINT i:shader->data->samplers) {
   images[i]={d->samplers[stage][i]?d->samplers[stage][i]->handle:d->dummy_sampler.handle,VK_NULL_HANDLE,VK_IMAGE_LAYOUT_UNDEFINED};
   auto &write=writes[count++];write={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=set;write.dstBinding=16+i;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER;write.pImageInfo=images+i;
 }
 for(UINT i:shader->data->textures) {
   View *v=d->textures[stage][i];
   bool is_texel=shader->data->texel[i];
   uint64_t dummy_uid=0;
   VkImageViewType want=resource_type_to_vk_view(shader->data->tex_type[i]);
   VkImageView iv=is_texel?VK_NULL_HANDLE:view_get_typed_fast(d,v,want,dummy_uid);
   images[16+i]={VK_NULL_HANDLE,iv,VK_IMAGE_LAYOUT_GENERAL};
   bviews[i]=(v && v->buffer)?v->buffer:d->dummy_buffer_view;
   auto &write=writes[count++];write={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=set;write.dstBinding=(is_texel?160:32)+i;write.descriptorCount=1;
   write.descriptorType=is_texel?VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
   if(is_texel)write.pTexelBufferView=bviews+i;else write.pImageInfo=images+16+i;
 }
 if(count)d->vk.UpdateDescriptorSets(d->device,count,writes,0,nullptr);
 return set;
}

static bool prepare_draw(Device *d,bool indexed,Resource *indirect_buf) {
 if(!begin(d))return false;
 Shader *vs_sh=d->shaders[STAGE_VS];
 if(!vs_sh){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 /* 连续同类绘制极速快路径：同 RenderPass、同 PSO、同纹理/采样器、仅 VS/PS(无 GS/HS/DS/UAV) 时跳过 5-Stage/纹理/Barrier/动态状态遍历 */
 Shader *ps_sh=d->shaders[STAGE_PS];
 UINT fast_vp_cnt=d->has_multi_viewport?std::max(1u,d->viewport_count):1u;
 if(d->recording && d->render_pass && d->pass_targets_synced && !d->targets_dirty &&
    !indirect_buf &&
    !d->pipeline_dirty && d->pipeline_indexed==indexed &&
    d->bound_pipeline==d->current_pipeline.handle && d->bound_pipeline!=VK_NULL_HANDLE &&
    !d->shaders[STAGE_GS] && !d->shaders[STAGE_HS] && !d->shaders[STAGE_DS] &&
    !vs_sh->data->uav_mask && (!ps_sh || !ps_sh->data->uav_mask) &&
    !d->descriptor_dirty[STAGE_VS] && !d->descriptor_dirty[STAGE_PS] &&
    !d->descriptor_dirty[STAGE_GS] && !d->descriptor_dirty[STAGE_HS] &&
    !d->descriptor_dirty[STAGE_DS] && !d->descriptor_dirty[DESC_SET_GFX_UAV] &&
    d->bound_sets[STAGE_VS]!=VK_NULL_HANDLE &&
    (ps_sh?(d->bound_sets[STAGE_PS]!=VK_NULL_HANDLE):(d->empty_desc_sets[STAGE_PS] && d->bound_sets[STAGE_PS]==d->empty_desc_sets[STAGE_PS])) &&
    d->empty_desc_sets[STAGE_GS] && d->bound_sets[STAGE_GS]==d->empty_desc_sets[STAGE_GS] &&
    d->empty_desc_sets[STAGE_HS] && d->bound_sets[STAGE_HS]==d->empty_desc_sets[STAGE_HS] &&
    d->empty_desc_sets[STAGE_DS] && d->bound_sets[STAGE_DS]==d->empty_desc_sets[STAGE_DS] &&
    d->empty_desc_sets[DESC_SET_GFX_UAV] && d->bound_sets[DESC_SET_GFX_UAV]==d->empty_desc_sets[DESC_SET_GFX_UAV] &&
    !d->viewport_dirty && !d->scissor_dirty && !d->blend_dirty &&
    !d->stencil_dirty && !d->raster_dirty && !d->depth_dirty &&
    d->bound.dynamic && d->bound.viewport_count==fast_vp_cnt && d->bound.scissor_count==fast_vp_cnt &&
    (!indexed || d->indices)) {
   constexpr VkAccessFlags fast_writes=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|
     VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT|
     VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT|VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
   auto buf_ro_ready=[&](const Storage &s,VkPipelineStageFlags st,VkAccessFlags ac)->bool {
     return !s.external && !s.needs_init_clear && !s.pending_clear && s.used==d->next_submit &&
            !(s.access&fast_writes) && (s.stages&st)==st && (s.access&ac)==ac;
   };
   Batch *cur_batch=static_cast<Batch *>(d);
   bool fast_ok=!(vs_sh->data->cb_mask&~((1u<<GFX_DYN_CB[STAGE_VS])-1u)) &&
                (!ps_sh || !(ps_sh->data->cb_mask&~((1u<<GFX_DYN_CB[STAGE_PS])-1u)));
   UINT vs_off[16]{};
   UINT ps_off[16]{};
   if(fast_ok) {
     for(UINT i:vs_sh->data->cb) {
       Resource *r=d->cb[STAGE_VS][i];
       if(r && r->cb_ring_owner) {
         if(r->cb_ring_owner!=cur_batch){fast_ok=false;break;}
       } else if(!buf_ro_ready(r?r->storage:d->dummy_buffer,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,VK_ACCESS_UNIFORM_READ_BIT)) {
         fast_ok=false;break;
       }
       if(r && d->cb_first[STAGE_VS][i]<r->width)
         vs_off[i]=(r->cb_ring_owner?r->cb_ring_offset:0u)+d->cb_first[STAGE_VS][i];
     }
   }
   if(fast_ok && ps_sh) {
     for(UINT i:ps_sh->data->cb) {
       Resource *r=d->cb[STAGE_PS][i];
       if(r && r->cb_ring_owner) {
         if(r->cb_ring_owner!=cur_batch){fast_ok=false;break;}
       } else if(!buf_ro_ready(r?r->storage:d->dummy_buffer,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_UNIFORM_READ_BIT)) {
         fast_ok=false;break;
       }
       if(r && d->cb_first[STAGE_PS][i]<r->width)
         ps_off[i]=(r->cb_ring_owner?r->cb_ring_offset:0u)+d->cb_first[STAGE_PS][i];
     }
   }
   UINT layout_slots=d->layout?d->layout->slots:0;
   UINT vertex_slots=d->vertex_mask&layout_slots;
   if(fast_ok) {
     for(UINT slots=vertex_slots;slots;slots&=slots-1) {
       Resource *vr=d->vertices[fast_ctz32(slots)].resource;
       if(vr->vb_ring_owner) {
         if(vr->vb_ring_owner!=cur_batch){fast_ok=false;break;}
       } else if(!buf_ro_ready(vr->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT)) {
         fast_ok=false;break;
       }
     }
   }
   if(fast_ok && indexed) {
     Resource *ir=d->indices;
     if(ir->vb_ring_owner) {
       if(ir->vb_ring_owner!=cur_batch)fast_ok=false;
     } else if(!buf_ro_ready(ir->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_INDEX_READ_BIT)) {
       fast_ok=false;
     }
   }
   if(fast_ok) {
     bool vs_diff=memcmp(d->bound_offsets.data()+GFX_DYN_CB_BASE[STAGE_VS],vs_off,GFX_DYN_CB[STAGE_VS]*sizeof(UINT))!=0;
     bool ps_diff=ps_sh && memcmp(d->bound_offsets.data()+GFX_DYN_CB_BASE[STAGE_PS],ps_off,GFX_DYN_CB[STAGE_PS]*sizeof(UINT))!=0;
     if(vs_diff)memcpy(d->bound_offsets.data()+GFX_DYN_CB_BASE[STAGE_VS],vs_off,GFX_DYN_CB[STAGE_VS]*sizeof(UINT));
     if(ps_diff)memcpy(d->bound_offsets.data()+GFX_DYN_CB_BASE[STAGE_PS],ps_off,GFX_DYN_CB[STAGE_PS]*sizeof(UINT));
     if(vs_diff && ps_diff) {
       if(d->prof.enabled)d->prof.desc_bind++;
       d->vk.CmdBindDescriptorSets(d->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,d->pipeline_layout,0,2,d->bound_sets.data(),GFX_DYN_CB[STAGE_VS]+GFX_DYN_CB[STAGE_PS],d->bound_offsets.data());
     } else if(vs_diff) {
       if(d->prof.enabled)d->prof.desc_bind++;
       d->vk.CmdBindDescriptorSets(d->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,d->pipeline_layout,0,1,d->bound_sets.data(),GFX_DYN_CB[STAGE_VS],d->bound_offsets.data());
     } else if(ps_diff) {
       if(d->prof.enabled)d->prof.desc_bind++;
       d->vk.CmdBindDescriptorSets(d->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,d->pipeline_layout,1,1,d->bound_sets.data()+1,GFX_DYN_CB[STAGE_PS],d->bound_offsets.data()+GFX_DYN_CB_BASE[STAGE_PS]);
     }
     for(UINT slots=layout_slots;slots;slots&=slots-1) {
       UINT i=fast_ctz32(slots);
       VkBuffer b=d->dummy_buffer.buffer;VkDeviceSize offset=0;VkDeviceSize stride=0;
       if(d->vertex_mask&(1u<<i)) {
         Resource *vr=d->vertices[i].resource;
         b=vr->vb_ring_owner?vr->vb_ring_buffer:vr->storage.buffer;
         offset=(vr->vb_ring_owner?(VkDeviceSize)vr->vb_ring_offset:0ull)+d->vertices[i].offset;
         stride=d->vertices[i].stride;
       }
       if(d->has_dyn_state) {
         if(!(d->bound.vertex_mask&(1u<<i)) || d->bound.vertices[i]!=b || d->bound.offsets[i]!=offset || d->bound.strides[i]!=stride) {
           d->vk.CmdBindVertexBuffers2(d->cmd,i,1,&b,&offset,nullptr,&stride);
           d->bound.vertex_mask|=1u<<i;d->bound.vertices[i]=b;d->bound.offsets[i]=offset;d->bound.strides[i]=stride;
         }
       } else {
         if(d->bound.vertices[i]!=b || d->bound.offsets[i]!=offset){d->vk.CmdBindVertexBuffers(d->cmd,i,1,&b,&offset);d->bound.vertices[i]=b;d->bound.offsets[i]=offset;}
       }
     }
     if(indexed) {
       VkBuffer b=d->indices->vb_ring_owner?d->indices->vb_ring_buffer:d->indices->storage.buffer;
       VkDeviceSize ioff=(d->indices->vb_ring_owner?(VkDeviceSize)d->indices->vb_ring_offset:0ull)+d->index_offset;
       VkIndexType type=d->index_size==2?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32;
       if(d->bound.index!=b || d->bound.index_offset!=ioff || d->bound.index_type!=type){d->vk.CmdBindIndexBuffer(d->cmd,b,ioff,type);d->bound.index=b;d->bound.index_offset=ioff;d->bound.index_type=type;}
     }
     if(d->prof.enabled)d->prof.fast_draws++;
     return true;
   }
 }
 auto &views=d->draw_views;auto &formats=d->draw_formats;
 if(d->targets_dirty) {
  d->viewport_dirty=true;d->scissor_dirty=true;d->depth_dirty=true;
  UINT width=~0u,height=~0u,samples=1,layers=~0u;formats={};views.clear();
  for(UINT i=0;i<d->target_count;i++) {
    View *v=d->targets[i];if(!v){formats[i]=VK_FORMAT_UNDEFINED;continue;}
    if(!view_create(d,v))return false;formats[i]=format(v->format);views.push_back(v->image);samples=v->resource->samples;
    UINT shift=v->level+(planar(v->resource->format) && (v->format==DXGI_FORMAT_R8G8_UNORM || v->format==DXGI_FORMAT_R16G16_UNORM));
    width=std::min(width,std::max(1u,v->resource->width>>shift));height=std::min(height,std::max(1u,v->resource->height>>shift));
    UINT v_layers=v->layers?v->layers:1u;
    if(v->resource->dimension==D3D10DDIRESOURCE_TEXTURE3D) {
      UINT depth=std::max(1u,v->resource->depth>>v->level);
      v_layers=(v->layer<depth)?std::min(v_layers,depth-v->layer):1u;
    }
    layers=std::min(layers,v_layers);
  }
  if(d->depth_view) {
    if(!view_create(d,d->depth_view))return false;formats[8]=d->depth_view->resource->vkformat;views.push_back(d->depth_view->image);samples=d->depth_view->resource->samples;
    width=std::min(width,std::max(1u,d->depth_view->resource->width>>d->depth_view->level));height=std::min(height,std::max(1u,d->depth_view->resource->height>>d->depth_view->level));
    layers=std::min(layers,d->depth_view->layers?d->depth_view->layers:1u);
  }
  if(width==~0u) {
    // 仅有 UAV / StreamOutput 输出无 RTV/DSV 时使用当前 viewport 尺寸作为虚拟 framebuffer 尺寸
    if(d->viewport_count && d->viewports[0].Width>0 && d->viewports[0].Height>0) {
      width=(UINT)d->viewports[0].Width;height=(UINT)d->viewports[0].Height;
    } else {width=1;height=1;}
  }
  if(layers==~0u || !layers)layers=1u;
  if(d->properties.limits.maxFramebufferLayers && layers>d->properties.limits.maxFramebufferLayers)
    layers=d->properties.limits.maxFramebufferLayers;
  if(!width || !height){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
  d->pipeline_dirty|=d->draw_samples!=samples;
  d->draw_width=width;d->draw_height=height;d->draw_samples=samples;d->draw_layers=layers;d->targets_dirty=false;
 }
 UINT width=d->draw_width,height=d->draw_height,samples=d->draw_samples,layers=d->draw_layers;
 UINT vp_count=std::max(1u,d->viewport_count);
 if(!d->has_multi_viewport)vp_count=1;
 if(!d->pass_targets_synced) {
   if(!std::equal(d->pass_views.begin(),d->pass_views.end(),views.begin(),views.end()) || d->pass_formats!=formats || d->pass_targets!=d->target_count || d->pass_samples!=samples || d->pass_layers!=layers)end_pass(d);
 }

 Pipeline pipeline=d->current_pipeline;
 bool ro_depth=d->depth_view && (d->depth_view->flags&D3D11_DDI_CREATE_DSV_READ_ONLY_DEPTH);
 bool ro_stencil=d->depth_view && (d->depth_view->flags&D3D11_DDI_CREATE_DSV_READ_ONLY_STENCIL);
 Shader *so_shader=(d->shaders[STAGE_GS] && d->shaders[STAGE_GS]->has_so)?d->shaders[STAGE_GS]:nullptr;
 if(d->pipeline_dirty || d->pipeline_indexed!=indexed || d->pipeline_formats!=formats) {
   PipelineKey key;
   for(UINT i=0;i<GFX_STAGES;i++)key.objects[i]=d->shaders[i]?d->shaders[i]->id:0;
   key.objects[5]=d->layout?d->layout->id:0;
   key.objects[6]=d->blend?d->blend->id:0;
   if(d->has_dyn_state) {
     key.objects[7]=0;
     key.objects[8]=d->raster?(((d->raster->desc.FillMode==D3D10_DDI_FILL_WIREFRAME)?1ull:0ull)|(!d->raster->desc.DepthClipEnable?2ull:0ull)):0ull;
   } else {
     key.objects[7]=(d->depth?d->depth->id:0) | (ro_depth?(1ull<<62):0ull) | (ro_stencil?(1ull<<63):0ull);
     key.objects[8]=d->raster?d->raster->id:0;
   }
   key.indexed=indexed;key.topology=d->topology;key.sample_mask=d->sample_mask;key.targets=d->target_count;key.samples=samples;key.viewports=vp_count;key.formats=formats;
   key.slots=d->layout?d->layout->slots:0;
   key.has_strides=!d->has_dyn_state && key.slots!=0;
   if(key.has_strides) {
     for(UINT slots=key.slots;slots;slots&=slots-1){UINT slot=fast_ctz32(slots);key.strides[slot]=(d->vertex_mask&(1u<<slot))?d->vertices[slot].stride:0u;}
   }
   size_t kh=PipelineHash{}(key);
   bool l1_hit=false;
   {
     const auto &e=d->pso_l1[kh&63u];
     if(e.valid && e.hash==kh && e.key==key){pipeline=e.val;l1_hit=true;}
   }
   if(!l1_hit) {
   auto found=d->pipelines.find(key);
   bool dual=d->blend && d->blend->dual && d->target_count==1 && d->shaders[STAGE_PS] && d->shaders[STAGE_PS]->dual_module;
   if(d->blend && d->blend->dual && !dual)umd_diag("dual-src blend fallback target_count=%u ps=%p dual_mod=0x%llx",d->target_count,(void*)d->shaders[STAGE_PS],(unsigned long long)(d->shaders[STAGE_PS]?d->shaders[STAGE_PS]->dual_module:VK_NULL_HANDLE));
   if(found==d->pipelines.end()) {
     pipeline.pass=render_pass(d,formats,d->target_count,{},samples);if(!pipeline.pass)return false;
     std::array<VkPipelineShaderStageCreateInfo,5> stages;UINT stage_count=0;
     const VkShaderStageFlagBits stage_bits[5]={VK_SHADER_STAGE_VERTEX_BIT,VK_SHADER_STAGE_FRAGMENT_BIT,VK_SHADER_STAGE_GEOMETRY_BIT,VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT};
     bool use_tess=d->has_tessellation && d->shaders[STAGE_HS] && d->shaders[STAGE_DS];
     for(UINT i=0;i<GFX_STAGES;i++) {
       if(!d->shaders[i])continue;
       if((i==STAGE_HS || i==STAGE_DS) && !use_tess)continue;
       if(i==STAGE_GS && so_shader && so_shader->so_is_vs)continue;
       VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
       st.stage=stage_bits[i];
       if(i==STAGE_VS && so_shader && so_shader->so_is_vs) {
         st.module=shader_get_vs_so_module(d,d->shaders[STAGE_VS],so_shader);
         if(!st.module)st.module=d->shaders[STAGE_VS]->module;
       }
       else st.module=(i==STAGE_PS && dual)?d->shaders[i]->dual_module:d->shaders[i]->module;
       st.pName="main";
       stages[stage_count++]=st;
     }
     std::array<VkVertexInputBindingDescription,32> bindings;std::array<VkVertexInputAttributeDescription,32> attributes;
     std::array<VkVertexInputBindingDivisorDescriptionEXT,32> divisors;
     UINT binding_count=0,attribute_count=0,divisor_count=0;
     if(d->layout && d->layout->elements.size()>attributes.size()){error(d,E_INVALIDARG);return false;}
     std::array<bool,32> used{};
     if(d->layout)for(const auto &e:d->layout->elements){
       if(e.InputSlot>=32){error(d,E_INVALIDARG);return false;}
       if(!used[e.InputSlot]){
         bool inst=e.InputSlotClass==D3D10_DDI_INPUT_PER_INSTANCE_DATA;
         UINT stride=d->has_dyn_state?0u:((d->vertex_mask&(1u<<e.InputSlot))?d->vertices[e.InputSlot].stride:0u);
         bindings[binding_count++]={e.InputSlot,stride,inst?VK_VERTEX_INPUT_RATE_INSTANCE:VK_VERTEX_INPUT_RATE_VERTEX};
         used[e.InputSlot]=true;
         if(inst && e.InstanceDataStepRate!=1) {
           if(d->has_divisor)divisors[divisor_count++]={e.InputSlot,e.InstanceDataStepRate};
           else if(e.InstanceDataStepRate>1){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
         }
       }
       attributes[attribute_count++]={e.InputRegister,e.InputSlot,format(e.Format),e.AlignedByteOffset};
     }
     VkPipelineVertexInputDivisorStateCreateInfoEXT div_state{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT};
     div_state.vertexBindingDivisorCount=divisor_count;div_state.pVertexBindingDivisors=divisors.data();
     VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
     if(divisor_count)vertex.pNext=&div_state;
     vertex.vertexBindingDescriptionCount=binding_count;vertex.pVertexBindingDescriptions=bindings.data();
     vertex.vertexAttributeDescriptionCount=attribute_count;vertex.pVertexAttributeDescriptions=attributes.data();

     VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
     assembly.topology=topology(d->topology);
     assembly.primitiveRestartEnable=indexed && (assembly.topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || assembly.topology==VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || assembly.topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY || assembly.topology==VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY);

     VkPipelineTessellationStateCreateInfo tess{VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};
     if(use_tess) {
       UINT pts=1;
       if(d->topology>=D3D11_DDI_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST && d->topology<=D3D11_DDI_PRIMITIVE_TOPOLOGY_32_CONTROL_POINT_PATCHLIST)
         pts=(UINT)(d->topology-D3D11_DDI_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST)+1;
       tess.patchControlPoints=pts;
     }

     VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
     viewport.viewportCount=vp_count;viewport.scissorCount=vp_count;

     VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
     raster.polygonMode=VK_POLYGON_MODE_FILL;raster.cullMode=VK_CULL_MODE_BACK_BIT;raster.frontFace=VK_FRONT_FACE_CLOCKWISE;raster.lineWidth=1;
     if(d->raster){auto &r=d->raster->desc;raster.polygonMode=r.FillMode==D3D10_DDI_FILL_WIREFRAME?VK_POLYGON_MODE_LINE:VK_POLYGON_MODE_FILL;raster.cullMode=r.CullMode==D3D10_DDI_CULL_NONE?VK_CULL_MODE_NONE:r.CullMode==D3D10_DDI_CULL_FRONT?VK_CULL_MODE_FRONT_BIT:VK_CULL_MODE_BACK_BIT;raster.frontFace=r.FrontCounterClockwise?VK_FRONT_FACE_COUNTER_CLOCKWISE:VK_FRONT_FACE_CLOCKWISE;raster.depthClampEnable=!r.DepthClipEnable;raster.depthBiasEnable=r.DepthBias || r.SlopeScaledDepthBias;raster.depthBiasConstantFactor=(float)r.DepthBias;raster.depthBiasSlopeFactor=r.SlopeScaledDepthBias;raster.depthBiasClamp=r.DepthBiasClamp;}
     VkPipelineRasterizationStateStreamCreateInfoEXT rast_stream{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_STREAM_CREATE_INFO_EXT};
     if(so_shader) {
       if(so_shader->so_rasterized_stream==~0u)raster.rasterizerDiscardEnable=VK_TRUE;
       else if(so_shader->so_rasterized_stream>0 && so_shader->so_rasterized_stream<4 && d->has_xfb_streams) {
         rast_stream.rasterizationStream=so_shader->so_rasterized_stream;
         raster.pNext=&rast_stream;
       }
     }

     VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
     ms.rasterizationSamples=(VkSampleCountFlagBits)samples;ms.pSampleMask=&d->sample_mask;
     ms.alphaToCoverageEnable=d->blend && d->blend->desc.AlphaToCoverageEnable;

     VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};depth.depthCompareOp=VK_COMPARE_OP_LESS;
     if(d->depth_view){
       depth.depthTestEnable=true;depth.depthWriteEnable=!ro_depth;
       if(d->depth){
         auto &s=d->depth->desc;
         depth.depthTestEnable=s.DepthEnable;
         depth.depthWriteEnable=!ro_depth && (s.DepthWriteMask==D3D10_DDI_DEPTH_WRITE_MASK_ALL);
         depth.depthCompareOp=s.DepthFunc?(VkCompareOp)(s.DepthFunc-1):VK_COMPARE_OP_LESS;
         depth.stencilTestEnable=s.StencilEnable;
         UINT sw=ro_stencil?0u:s.StencilWriteMask;
         depth.front=stencil(s.FrontFace,s.StencilReadMask,sw);
         depth.back=stencil(s.BackFace,s.StencilReadMask,sw);
       }
     }

     std::array<VkPipelineColorBlendAttachmentState,8> blend;
     bool use_logic=d->blend && d->blend->logic_op && d->has_logic_op;
     for(UINT i=0;i<d->target_count;i++){
       VkPipelineColorBlendAttachmentState b{};b.colorWriteMask=15;
       if(d->blend){
         const auto &s=d->blend->desc;
         const auto &rt=s.IndependentBlendEnable?s.RenderTarget[i]:s.RenderTarget[0];
         b.blendEnable=rt.BlendEnable && !use_logic;
         b.srcColorBlendFactor=blend_factor(rt.SrcBlend);
         b.dstColorBlendFactor=blend_factor(rt.DestBlend);
         b.colorBlendOp=rt.BlendOp?(VkBlendOp)(rt.BlendOp-1):VK_BLEND_OP_ADD;
         b.srcAlphaBlendFactor=blend_factor(rt.SrcBlendAlpha);
         b.dstAlphaBlendFactor=blend_factor(rt.DestBlendAlpha);
         b.alphaBlendOp=rt.BlendOpAlpha?(VkBlendOp)(rt.BlendOpAlpha-1):VK_BLEND_OP_ADD;
         b.colorWriteMask=rt.RenderTargetWriteMask;
       }
       blend[i]=b;
     }
     VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
     cb.logicOpEnable=use_logic;
     if(use_logic)cb.logicOp=map_logic_op(d->blend->desc.RenderTarget[0].LogicOp);
     cb.attachmentCount=d->target_count;cb.pAttachments=blend.data();

     VkDynamicState states[16]={
       VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_BLEND_CONSTANTS,VK_DYNAMIC_STATE_STENCIL_REFERENCE,
       VK_DYNAMIC_STATE_CULL_MODE,VK_DYNAMIC_STATE_FRONT_FACE,VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE,VK_DYNAMIC_STATE_DEPTH_BIAS,
       VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
       VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,VK_DYNAMIC_STATE_STENCIL_OP,VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
       VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE
     };
     VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
     dynamic.dynamicStateCount=d->has_dyn_state?16u:4u;dynamic.pDynamicStates=states;

     VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
     ci.stageCount=stage_count;ci.pStages=stages.data();ci.pVertexInputState=&vertex;ci.pInputAssemblyState=&assembly;
     ci.pTessellationState=use_tess?&tess:nullptr;
     ci.pViewportState=&viewport;ci.pRasterizationState=&raster;ci.pMultisampleState=&ms;ci.pDepthStencilState=&depth;ci.pColorBlendState=&cb;ci.pDynamicState=&dynamic;
     ci.layout=d->pipeline_layout;ci.renderPass=pipeline.pass;
     ULONGLONG pt0=d->prof.enabled?prof_now():0;
     if(!check(d,d->vk.CreateGraphicsPipelines(d->device,d->pipeline_cache,1,&ci,nullptr,&pipeline.handle)))return false;
     if(d->prof.enabled){d->prof.pso_new++;d->prof.pso_qpc+=prof_now()-pt0;}
     d->pso_new_since_save++;
     d->pipelines.emplace(key,pipeline);
   } else pipeline=found->second;
   d->pso_l1[kh&63u]={kh,key,pipeline,true};
   }
   d->current_pipeline=pipeline;d->pipeline_dirty=false;d->pipeline_indexed=indexed;d->pipeline_formats=formats;
 }

 // 构建 5 个 Graphics Stage 描述符集 + 1 个 Graphics UAV 描述符集
 if(!ensure_descriptor_space(d,8))return false;
 struct BarrierBatchScope {
   Device *dev;
   explicit BarrierBatchScope(Device *x):dev(x){barrier_begin(dev);}
   ~BarrierBatchScope(){if(dev && dev->barrier_batching)barrier_flush(dev);}
   void flush(){barrier_flush(dev);}
 } bscope(d);
 std::array<VkDescriptorSet,6> sets{};std::array<UINT,GFX_DYN_CB_TOTAL> offsets{};
 Batch *cur_batch=static_cast<Batch *>(d);
 const VkPipelineStageFlags stage_pipe_bits[5]={
   VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
   VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT,
   VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT,
   VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT
 };
 uint64_t gfx_uav_mask=0,gfx_uav_counter_mask=0;
 std::array<bool,64> gfx_uav_texel{};
 std::array<uint8_t,64> gfx_uav_type{};
 VkPipelineStageFlags uav_stages=0;

 for(UINT stage=0;stage<GFX_STAGES;stage++) {
   Shader *shader=(stage==STAGE_VS && so_shader && so_shader->so_is_vs && so_shader->module)?so_shader:((stage==STAGE_GS && so_shader && so_shader->so_is_vs)?nullptr:d->shaders[stage]);
   if(!shader) {
     if(!d->empty_desc_sets[stage]) {
       d->empty_desc_sets[stage]=alloc_descriptor_set(d,d->sets[stage]);
       if(!d->empty_desc_sets[stage])return false;
     }
     sets[stage]=d->empty_desc_sets[stage];
     d->descriptor_dirty[stage]=false;
     continue;
   }
   UINT dyn=GFX_DYN_CB[stage],dyn_base=GFX_DYN_CB_BASE[stage];
   if((stage!=STAGE_HS && stage!=STAGE_DS) || d->has_tessellation) {
     const VkPipelineStageFlags shader_stage=stage_pipe_bits[stage];
     for(UINT i:shader->data->cb) {
       Resource *r=d->cb[stage][i];
       if(r && r->cb_ring_owner && r->cb_ring_owner!=cur_batch)cb_ring_detach(d,r,true);
       if(!r || !r->cb_ring_owner)access_ro_fast(d,r?r->storage:d->dummy_buffer,shader_stage,VK_ACCESS_UNIFORM_READ_BIT);
     }
     for(UINT i:shader->data->textures) {
       View *v=d->textures[stage][i];if(!v)v=&d->dummy_view;
       if((!v->resource || v->generation!=v->resource->generation || (!v->image && !v->buffer)) && !view_create(d,v,true))return false;
       if(v->resource && v->resource->pending_vdec){bscope.flush();vdec_flush_pending(d,v->resource,v->layer,v->layers?v->layers:1u,false);barrier_begin(d);}
       VkImageView prev_exact=v->exact_image;
       if(v->resource->padded_planar && planar_exact_view(d,v,shader_stage)) {
         if(v->exact_image!=prev_exact)d->descriptor_dirty[stage]=true;
       } else {
         if(prev_exact){v->exact_image=VK_NULL_HANDLE;d->descriptor_dirty[stage]=true;}
         access_ro_fast(d,v->resource->storage,shader_stage,VK_ACCESS_SHADER_READ_BIT,v->level,v->levels,v->layer,v->layers);
       }
     }
     for(UINT i:shader->data->cb) {
       if(i>=dyn)continue;
       Resource *r=d->cb[stage][i];
       if(r && d->cb_first[stage][i]<r->width)
         offsets[dyn_base+i]=(r->cb_ring_owner?r->cb_ring_offset:0u)+d->cb_first[stage][i];
     }
     if(shader->data->uav_mask) {
       gfx_uav_mask|=shader->data->uav_mask;
       gfx_uav_counter_mask|=shader->data->uav_counter_mask;
       for(UINT u:shader->data->uavs){gfx_uav_texel[u]=shader->data->uav_texel[u];gfx_uav_type[u]=shader->data->uav_type[u];}
       uav_stages|=shader_stage;
     }
   }
   if(d->bound_sets[stage] && !d->descriptor_dirty[stage]){sets[stage]=d->bound_sets[stage];continue;}
   uint64_t key_buf[336];UINT key_len=0;
   bool cacheable=true;
   key_buf[key_len++]=shader->id;
   {
     VkDeviceSize max_ubo=d->properties.limits.maxUniformBufferRange?d->properties.limits.maxUniformBufferRange:65536u;
     for(UINT i:shader->data->cb) {
       Resource *r=d->cb[stage][i];VkDeviceSize offset=r?d->cb_first[stage][i]:0,size=r?r->width:65536;
       if(offset>=size){r=nullptr;offset=0;size=65536;}else size-=offset;
       if(r && d->cb_count[stage][i])size=std::min(size,(VkDeviceSize)d->cb_count[stage][i]);
       if(size>max_ubo)size=max_ubo;
       uint64_t buid=r?(r->cb_ring_owner?r->cb_ring_uid:r->storage.uid):d->dummy_buffer.uid;
       key_buf[key_len++]=buid;
       if(i>=dyn) {
         if(r && r->cb_ring_owner)cacheable=false;
         VkDeviceSize full_off=(r && r->cb_ring_owner)?((VkDeviceSize)r->cb_ring_offset+offset):offset;
         key_buf[key_len++]=(uint64_t)full_off;
       }
       key_buf[key_len++]=(uint64_t)size;
     }
     for(UINT i:shader->data->samplers)key_buf[key_len++]=d->samplers[stage][i]?d->samplers[stage][i]->uid:d->dummy_sampler.uid;
     for(UINT i:shader->data->textures){
       View *v=d->textures[stage][i];
       if(shader->data->texel[i]) {
         key_buf[key_len++]=(v && v->buffer)?v->buf_uid:d->dummy_buffer_view_uid;
       } else {
         uint64_t iv_uid=0;
         VkImageViewType want=resource_type_to_vk_view(shader->data->tex_type[i]);
         view_get_typed_fast(d,v,want,iv_uid);
         key_buf[key_len++]=iv_uid;
       }
     }
   }
   d->descriptor_dirty[stage]=false;
   uint64_t key_hash=0;
   if(cacheable) {
     if(VkDescriptorSet hit=d->persist_desc_cache[stage].find(key_buf,key_len,key_hash)){sets[stage]=hit;continue;}
   } else if(d->prof.enabled) {
     d->prof.desc_nondyn++;
   }
   sets[stage]=build_stage_descriptor_set(d,stage,shader,dyn);
   if(!sets[stage])return false;
   if(cacheable)d->persist_desc_cache[stage].insert(key_buf,key_len,key_hash,sets[stage]);
 }

 // Graphics Set 5: OM UAVs
 for(uint64_t m=gfx_uav_mask;m;m&=m-1) {
   UINT u=fast_ctz64(m);
   View *v=d->om_uavs[u];
   if(v) {
     if(!uav_view_create(d,v))return false;
     access(d,v->resource->storage,uav_stages,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,false,v->level,1,v->layer,v->layers);
     if((gfx_uav_counter_mask&(1ull<<u)) && v->counter.buffer)
       access(d,v->counter,uav_stages,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
   }
 }
 if(!gfx_uav_mask) {
   if(!d->empty_desc_sets[DESC_SET_GFX_UAV]) {
     d->empty_desc_sets[DESC_SET_GFX_UAV]=alloc_descriptor_set(d,d->sets[DESC_SET_GFX_UAV]);
     if(!d->empty_desc_sets[DESC_SET_GFX_UAV])return false;
   }
   sets[DESC_SET_GFX_UAV]=d->empty_desc_sets[DESC_SET_GFX_UAV];
   d->descriptor_dirty[DESC_SET_GFX_UAV]=false;
 } else if(d->bound_sets[DESC_SET_GFX_UAV] && !d->descriptor_dirty[DESC_SET_GFX_UAV]) {
   sets[DESC_SET_GFX_UAV]=d->bound_sets[DESC_SET_GFX_UAV];
 } else {
   uint64_t key_buf[208];UINT key_len=0;
   key_buf[key_len++]=gfx_uav_mask;key_buf[key_len++]=gfx_uav_counter_mask;
   for(uint64_t m=gfx_uav_mask;m;m&=m-1) {
     UINT u=fast_ctz64(m);View *v=d->om_uavs[u];
     bool is_texel=gfx_uav_texel[u];key_buf[key_len++]=is_texel?1ull:0ull;
     if(is_texel)key_buf[key_len++]=(v && v->buffer)?v->buf_uid:d->dummy_buffer_view_uid;
     else {
       uint64_t iv_uid=0;
       VkImageViewType want=resource_type_to_vk_view(gfx_uav_type[u]);
       view_get_typed_fast(d,v,want,iv_uid);
       key_buf[key_len++]=iv_uid;
     }
     if(gfx_uav_counter_mask&(1ull<<u))key_buf[key_len++]=(v && v->counter_view)?v->counter_uid:d->dummy_buffer_view_uid;
   }
   d->descriptor_dirty[DESC_SET_GFX_UAV]=false;
   uint64_t key_hash=0;
   if(VkDescriptorSet hit=d->persist_desc_cache[DESC_SET_GFX_UAV].find(key_buf,key_len,key_hash)){sets[DESC_SET_GFX_UAV]=hit;}
   else {
     sets[DESC_SET_GFX_UAV]=alloc_descriptor_set(d,d->sets[DESC_SET_GFX_UAV]);
     if(!sets[DESC_SET_GFX_UAV])return false;
     VkWriteDescriptorSet writes[128];VkDescriptorImageInfo images[64];VkBufferView bviews[64],cviews[64];UINT count=0;
     for(uint64_t m=gfx_uav_mask;m;m&=m-1) {
       UINT u=fast_ctz64(m);View *v=d->om_uavs[u];
       bool is_texel=gfx_uav_texel[u];
       auto &w=writes[count++];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=sets[DESC_SET_GFX_UAV];w.descriptorCount=1;
       if(is_texel){
         bviews[u]=(v && v->buffer)?v->buffer:d->dummy_buffer_view;
         w.dstBinding=64+u;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;w.pTexelBufferView=bviews+u;
       } else {
         uint64_t dummy_uid=0;
         VkImageViewType want=resource_type_to_vk_view(gfx_uav_type[u]);
         VkImageView iv=view_get_typed_fast(d,v,want,dummy_uid);
         images[u]={VK_NULL_HANDLE,iv,VK_IMAGE_LAYOUT_GENERAL};
         w.dstBinding=u;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;w.pImageInfo=images+u;
       }
       if(gfx_uav_counter_mask&(1ull<<u)) {
         cviews[u]=(v && v->counter_view)?v->counter_view:d->dummy_buffer_view;
         auto &cw=writes[count++];cw={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};cw.dstSet=sets[DESC_SET_GFX_UAV];cw.dstBinding=128+u;cw.descriptorCount=1;
         cw.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;cw.pTexelBufferView=cviews+u;
       }
     }
     if(count)d->vk.UpdateDescriptorSets(d->device,count,writes,0,nullptr);
     d->persist_desc_cache[DESC_SET_GFX_UAV].insert(key_buf,key_len,key_hash,sets[DESC_SET_GFX_UAV]);
   }
 }

 if(indirect_buf)access(d,indirect_buf->storage,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
 UINT layout_slots=d->layout?d->layout->slots:0;
 UINT vertex_slots=d->vertex_mask&layout_slots;
 for(UINT slots=vertex_slots;slots;slots&=slots-1){
   auto &v=d->vertices[fast_ctz32(slots)];
   if(v.resource->vb_ring_owner && v.resource->vb_ring_owner!=cur_batch)vb_ring_detach(d,v.resource,true);
   if(!v.resource->vb_ring_owner)access_ro_fast(d,v.resource->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
 }
 if(indexed){
   if(!d->indices){end_pass(d);error(d,E_INVALIDARG);return false;}
   if(d->indices->vb_ring_owner && d->indices->vb_ring_owner!=cur_batch)vb_ring_detach(d,d->indices,true);
   if(!d->indices->vb_ring_owner)access_ro_fast(d,d->indices->storage,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_INDEX_READ_BIT);
 }
 // 若启用 Stream Output，在 RenderPass 外准备好 SO 目标与计数器缓冲的同步
 if(so_shader && d->so_mask && d->has_xfb) {
   for(UINT i=0;i<4;i++) {
     if(!(d->so_mask&(1u<<i)))continue;
     Resource *sr=d->so_targets[i];
     if(!sr || !sr->storage.buffer)continue;
     cb_ring_detach(d,sr,true);vb_ring_detach(d,sr,true);
     if(!sr->so_counter.buffer) {
       if(!buffer_create(d,sr->so_counter,64,VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT))return false;
       memset(sr->so_counter.map,0,64);sync_memory(d,sr->so_counter,false,0,64);
     }
     access(d,sr->storage,VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT,VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT);
     access(d,sr->so_counter,VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT,VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_READ_BIT_EXT|VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT);
   }
 }
 if(!(d->pass_targets_synced && d->render_pass && d->batch_buf_barriers.empty() && d->batch_img_barriers.empty())) {
 std::array<VkImageAspectFlags,9> load_ops{};bool custom_load=false;
 std::array<VkClearValue,9> clear_values{};UINT att_idx=0;
 for(UINT i=0;i<d->target_count;i++)if(View *v=d->targets[i]) {
   Storage &s=v->resource->storage;
   if(s.discarded&VK_IMAGE_ASPECT_COLOR_BIT){load_ops[i]|=VK_IMAGE_ASPECT_COLOR_BIT;custom_load=true;}
   if((s.pending_clear&VK_IMAGE_ASPECT_COLOR_BIT) && v->layers==1 && v->level==s.clear_level && v->layer==s.clear_layer) {
     load_ops[i]|=(VK_IMAGE_ASPECT_COLOR_BIT<<8);clear_values[att_idx].color=s.clear_color;
     s.pending_clear&=~VK_IMAGE_ASPECT_COLOR_BIT;if(!s.pending_clear)clear_pending_remove(d,v->resource);
     custom_load=true;
   }
   att_idx++;
 }
 if(View *v=d->depth_view) {
   Storage &s=v->resource->storage;
   if(s.discarded){load_ops[8]|=s.discarded;custom_load=true;}
   VkImageAspectFlags ds_pend=s.pending_clear&(VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT);
   if(ds_pend && v->layers==1 && v->level==s.clear_level && v->layer==s.clear_layer) {
     load_ops[8]|=(ds_pend<<8);clear_values[att_idx].depthStencil=s.clear_ds;
     s.pending_clear&=~ds_pend;if(!s.pending_clear)clear_pending_remove(d,v->resource);
     custom_load=true;
   }
   att_idx++;
 }
 bool same_rp=d->render_pass && !custom_load &&
   d->batch_buf_barriers.empty() && d->batch_img_barriers.empty() &&
   std::equal(d->pass_views.begin(),d->pass_views.end(),views.begin(),views.end()) &&
   d->pass_formats==formats && d->pass_targets==d->target_count &&
   d->pass_samples==samples && d->pass_layers==layers;
 if(!same_rp)end_pass(d);
 bool same_rp_fast=same_rp && d->batch_buf_barriers.empty() && d->batch_img_barriers.empty();
 for(UINT i=0;i<d->target_count;i++)if(View *v=d->targets[i]) {
   Storage &s=v->resource->storage;
   constexpr VkPipelineStageFlags rtv_st=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
   constexpr VkAccessFlags rtv_ac=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   if(same_rp_fast && !s.external && !s.needs_init_clear && !s.pending_clear && s.used==d->next_submit && s.subresources.empty() && s.stages==rtv_st && s.access==rtv_ac)continue;
   access(d,s,rtv_st,rtv_ac,true,v->level,1,v->layer,v->layers);
 }
 if(View *v=d->depth_view) {
   Storage &s=v->resource->storage;
   constexpr VkPipelineStageFlags dsv_st=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
   VkAccessFlags dsv_ac=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|(ro_depth && ro_stencil?0:VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
   if(!(same_rp_fast && !s.external && !s.needs_init_clear && !s.pending_clear && s.used==d->next_submit && s.subresources.empty() && s.stages==dsv_st && s.access==dsv_ac))
     access(d,s,dsv_st,dsv_ac,true,v->level,1,v->layer,v->layers);
 }
 bscope.flush();

 VkRenderPass pass=pipeline.pass;
 if(custom_load){pass=render_pass(d,formats,d->target_count,load_ops,samples);if(!pass)return false;end_pass(d);}
 std::span<const VkClearValue> clear_span=custom_load?std::span<const VkClearValue>(clear_values.data(),att_idx):std::span<const VkClearValue>{};
 if(!begin_pass(d,pass,views,formats,width,height,d->target_count,samples,clear_span,layers))return false;
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i])d->targets[i]->resource->storage.discarded=0;
 if(d->depth_view)d->depth_view->resource->storage.discarded=0;
 } else {
   bscope.flush();
 }

 if(d->bound_pipeline!=pipeline.handle){d->vk.CmdBindPipeline(d->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline.handle);d->bound_pipeline=pipeline.handle;}
 if(d->bound_sets!=sets || d->bound_offsets!=offsets){
   UINT diff_mask=0;
   for(UINT s=0;s<6;s++) {
     bool diff=(d->bound_sets[s]!=sets[s]);
     if(!diff && s<GFX_STAGES && GFX_DYN_CB[s]) {
       UINT base=GFX_DYN_CB_BASE[s],cnt=GFX_DYN_CB[s];
       for(UINT j=0;j<cnt;j++)if(d->bound_offsets[base+j]!=offsets[base+j]){diff=true;break;}
     }
     if(diff)diff_mask|=(1u<<s);
   }
   while(diff_mask) {
     UINT first=fast_ctz32(diff_mask);
     UINT last=first;
     while(last+1<6 && (diff_mask&(1u<<(last+1))))last++;
     diff_mask&=~(((1u<<(last-first+1))-1u)<<first);
     UINT dyn_cnt=0,dyn_off=(first<GFX_STAGES)?GFX_DYN_CB_BASE[first]:0;
     for(UINT s=first;s<=last && s<GFX_STAGES;s++)dyn_cnt+=GFX_DYN_CB[s];
     if(d->prof.enabled)d->prof.desc_bind++;
     d->vk.CmdBindDescriptorSets(d->cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,d->pipeline_layout,first,last-first+1,sets.data()+first,dyn_cnt,dyn_cnt?offsets.data()+dyn_off:nullptr);
   }
   d->bound_sets=sets;d->bound_offsets=offsets;
 }

 if(d->viewport_dirty || !d->bound.dynamic || d->bound.viewport_count!=vp_count) {
   std::array<VkViewport,16> vps{};
   for(UINT i=0;i<vp_count;i++) {
     if(i<d->viewport_count && d->viewports[i].Width && d->viewports[i].Height) {
       const auto &v=d->viewports[i];
       vps[i]={v.TopLeftX,v.TopLeftY+v.Height,v.Width,-v.Height,v.MinDepth,v.MaxDepth};
     } else {
       vps[i]={0,(float)height,(float)width,-(float)height,0,1};
     }
   }
   if(!d->bound.dynamic || d->bound.viewport_count!=vp_count || memcmp(d->bound.viewports.data(),vps.data(),vp_count*sizeof(VkViewport))) {
     d->vk.CmdSetViewport(d->cmd,0,vp_count,vps.data());
     d->bound.viewport_count=vp_count;memcpy(d->bound.viewports.data(),vps.data(),vp_count*sizeof(VkViewport));
   }
   d->viewport_dirty=false;
 }

 if(d->scissor_dirty || !d->bound.dynamic || d->bound.scissor_count!=vp_count) {
   std::array<VkRect2D,16> scs{};
   bool sc_en=d->raster && d->raster->desc.ScissorEnable;
   for(UINT i=0;i<vp_count;i++) {
     if(sc_en && i<d->scissor_count) {
       LONG x=std::max<LONG>(0,d->scissors[i].left),y=std::max<LONG>(0,d->scissors[i].top);
       LONG right=std::min<LONG>(width,d->scissors[i].right),bottom=std::min<LONG>(height,d->scissors[i].bottom);
       scs[i]={{x,y},{(UINT)std::max<LONG>(0,right-x),(UINT)std::max<LONG>(0,bottom-y)}};
     } else if(sc_en && d->scissor_count==0) {
       scs[i]={{0,0},{0,0}};
     } else {
       scs[i]={{0,0},{width,height}};
     }
   }
   if(!d->bound.dynamic || d->bound.scissor_count!=vp_count || memcmp(d->bound.scissors.data(),scs.data(),vp_count*sizeof(VkRect2D))) {
     d->vk.CmdSetScissor(d->cmd,0,vp_count,scs.data());
     d->bound.scissor_count=vp_count;memcpy(d->bound.scissors.data(),scs.data(),vp_count*sizeof(VkRect2D));
   }
   d->scissor_dirty=false;
 }
 if(d->blend_dirty || !d->bound.dynamic){if(!d->bound.dynamic || memcmp(d->bound.blend.data(),d->blend_color,16)){d->vk.CmdSetBlendConstants(d->cmd,d->blend_color);memcpy(d->bound.blend.data(),d->blend_color,16);}d->blend_dirty=false;}
 if(d->stencil_dirty || !d->bound.dynamic){if(!d->bound.dynamic || d->bound.stencil!=d->stencil_ref){d->vk.CmdSetStencilReference(d->cmd,VK_STENCIL_FACE_FRONT_AND_BACK,d->stencil_ref);d->bound.stencil=d->stencil_ref;}d->stencil_dirty=false;}
 if(d->has_dyn_state) {
   if(d->raster_dirty || !d->bound.dynamic) {
     VkCullModeFlags cull=VK_CULL_MODE_BACK_BIT;
     VkFrontFace front=VK_FRONT_FACE_CLOCKWISE;
     VkBool32 bias_en=VK_FALSE;
     float bias_const=0.0f,bias_clamp=0.0f,bias_slope=0.0f;
     if(d->raster) {
       const auto &r=d->raster->desc;
       cull=r.CullMode==D3D10_DDI_CULL_NONE?VK_CULL_MODE_NONE:r.CullMode==D3D10_DDI_CULL_FRONT?VK_CULL_MODE_FRONT_BIT:VK_CULL_MODE_BACK_BIT;
       front=r.FrontCounterClockwise?VK_FRONT_FACE_COUNTER_CLOCKWISE:VK_FRONT_FACE_CLOCKWISE;
       bias_en=(r.DepthBias || r.SlopeScaledDepthBias)?VK_TRUE:VK_FALSE;
       bias_const=(float)r.DepthBias;bias_clamp=r.DepthBiasClamp;bias_slope=r.SlopeScaledDepthBias;
     }
     if(!d->bound.dynamic || d->bound.cull_mode!=cull){d->vk.CmdSetCullMode(d->cmd,cull);d->bound.cull_mode=cull;}
     if(!d->bound.dynamic || d->bound.front_face!=front){d->vk.CmdSetFrontFace(d->cmd,front);d->bound.front_face=front;}
     if(!d->bound.dynamic || d->bound.depth_bias_enable!=bias_en){d->vk.CmdSetDepthBiasEnable(d->cmd,bias_en);d->bound.depth_bias_enable=bias_en;}
     if(bias_en && (!d->bound.dynamic || d->bound.depth_bias_const!=bias_const || d->bound.depth_bias_clamp!=bias_clamp || d->bound.depth_bias_slope!=bias_slope)) {
       d->vk.CmdSetDepthBias(d->cmd,bias_const,bias_clamp,bias_slope);
       d->bound.depth_bias_const=bias_const;d->bound.depth_bias_clamp=bias_clamp;d->bound.depth_bias_slope=bias_slope;
     }
     d->raster_dirty=false;
   }
   if(d->depth_dirty || !d->bound.dynamic) {
     VkBool32 d_test=VK_FALSE,d_write=VK_FALSE,s_test=VK_FALSE;
     VkCompareOp d_op=VK_COMPARE_OP_LESS;
     VkStencilOpState sf{VK_STENCIL_OP_KEEP,VK_STENCIL_OP_KEEP,VK_STENCIL_OP_KEEP,VK_COMPARE_OP_ALWAYS,0xFFu,0u,0u};
     VkStencilOpState sb=sf;
     if(d->depth_view) {
       d_test=VK_TRUE;d_write=ro_depth?VK_FALSE:VK_TRUE;
       if(d->depth) {
         const auto &s=d->depth->desc;
         d_test=s.DepthEnable?VK_TRUE:VK_FALSE;
         d_write=(!ro_depth && s.DepthWriteMask==D3D10_DDI_DEPTH_WRITE_MASK_ALL)?VK_TRUE:VK_FALSE;
         d_op=s.DepthFunc?(VkCompareOp)(s.DepthFunc-1):VK_COMPARE_OP_LESS;
         s_test=s.StencilEnable?VK_TRUE:VK_FALSE;
         UINT sw=ro_stencil?0u:s.StencilWriteMask;
         sf=stencil(s.FrontFace,s.StencilReadMask,sw);
         sb=stencil(s.BackFace,s.StencilReadMask,sw);
       }
     }
     if(!d->bound.dynamic || d->bound.depth_test!=d_test){d->vk.CmdSetDepthTestEnable(d->cmd,d_test);d->bound.depth_test=d_test;}
     if(!d->bound.dynamic || d->bound.depth_write!=d_write){d->vk.CmdSetDepthWriteEnable(d->cmd,d_write);d->bound.depth_write=d_write;}
     if(!d->bound.dynamic || d->bound.depth_op!=d_op){d->vk.CmdSetDepthCompareOp(d->cmd,d_op);d->bound.depth_op=d_op;}
     if(!d->bound.dynamic || d->bound.stencil_test!=s_test){d->vk.CmdSetStencilTestEnable(d->cmd,s_test);d->bound.stencil_test=s_test;}
     auto op_eq=[](const VkStencilOpState &a,const VkStencilOpState &b){return a.failOp==b.failOp && a.passOp==b.passOp && a.depthFailOp==b.depthFailOp && a.compareOp==b.compareOp;};
     if(s_test || !d->bound.dynamic) {
       bool same_op=op_eq(sf,sb);
       if(same_op) {
         if(!d->bound.dynamic || !op_eq(d->bound.stencil_front,sf) || !op_eq(d->bound.stencil_back,sb)) {
           d->vk.CmdSetStencilOp(d->cmd,VK_STENCIL_FACE_FRONT_AND_BACK,sf.failOp,sf.passOp,sf.depthFailOp,sf.compareOp);
           d->bound.stencil_front.failOp=d->bound.stencil_back.failOp=sf.failOp;
           d->bound.stencil_front.passOp=d->bound.stencil_back.passOp=sf.passOp;
           d->bound.stencil_front.depthFailOp=d->bound.stencil_back.depthFailOp=sf.depthFailOp;
           d->bound.stencil_front.compareOp=d->bound.stencil_back.compareOp=sf.compareOp;
         }
       } else {
         if(!d->bound.dynamic || !op_eq(d->bound.stencil_front,sf)) {
           d->vk.CmdSetStencilOp(d->cmd,VK_STENCIL_FACE_FRONT_BIT,sf.failOp,sf.passOp,sf.depthFailOp,sf.compareOp);
           d->bound.stencil_front.failOp=sf.failOp;d->bound.stencil_front.passOp=sf.passOp;d->bound.stencil_front.depthFailOp=sf.depthFailOp;d->bound.stencil_front.compareOp=sf.compareOp;
         }
         if(!d->bound.dynamic || !op_eq(d->bound.stencil_back,sb)) {
           d->vk.CmdSetStencilOp(d->cmd,VK_STENCIL_FACE_BACK_BIT,sb.failOp,sb.passOp,sb.depthFailOp,sb.compareOp);
           d->bound.stencil_back.failOp=sb.failOp;d->bound.stencil_back.passOp=sb.passOp;d->bound.stencil_back.depthFailOp=sb.depthFailOp;d->bound.stencil_back.compareOp=sb.compareOp;
         }
       }
       if(!d->bound.dynamic || d->bound.stencil_front.compareMask!=sf.compareMask || d->bound.stencil_back.compareMask!=sb.compareMask) {
         d->vk.CmdSetStencilCompareMask(d->cmd,VK_STENCIL_FACE_FRONT_AND_BACK,sf.compareMask);
         d->bound.stencil_front.compareMask=d->bound.stencil_back.compareMask=sf.compareMask;
       }
       if(!d->bound.dynamic || d->bound.stencil_front.writeMask!=sf.writeMask || d->bound.stencil_back.writeMask!=sb.writeMask) {
         d->vk.CmdSetStencilWriteMask(d->cmd,VK_STENCIL_FACE_FRONT_AND_BACK,sf.writeMask);
         d->bound.stencil_front.writeMask=d->bound.stencil_back.writeMask=sf.writeMask;
       }
     }
     d->depth_dirty=false;
   }
 }
 d->bound.dynamic=true;

 for(UINT slots=layout_slots;slots;slots&=slots-1){
   UINT i=fast_ctz32(slots);
   VkBuffer b=d->dummy_buffer.buffer;VkDeviceSize offset=0;VkDeviceSize stride=0;
   if(d->vertex_mask&(1u<<i)) {
     Resource *vr=d->vertices[i].resource;
     b=vr->vb_ring_owner?vr->vb_ring_buffer:vr->storage.buffer;
     offset=(vr->vb_ring_owner?(VkDeviceSize)vr->vb_ring_offset:0ull)+d->vertices[i].offset;
     stride=d->vertices[i].stride;
   }
   if(d->has_dyn_state) {
     if(!(d->bound.vertex_mask&(1u<<i)) || d->bound.vertices[i]!=b || d->bound.offsets[i]!=offset || d->bound.strides[i]!=stride) {
       d->vk.CmdBindVertexBuffers2(d->cmd,i,1,&b,&offset,nullptr,&stride);
       d->bound.vertex_mask|=1u<<i;d->bound.vertices[i]=b;d->bound.offsets[i]=offset;d->bound.strides[i]=stride;
     }
   } else {
     if(d->bound.vertices[i]!=b || d->bound.offsets[i]!=offset){d->vk.CmdBindVertexBuffers(d->cmd,i,1,&b,&offset);d->bound.vertices[i]=b;d->bound.offsets[i]=offset;}
   }
 }
 if(indexed){
   VkBuffer b=d->indices->vb_ring_owner?d->indices->vb_ring_buffer:d->indices->storage.buffer;
   VkDeviceSize ioff=(d->indices->vb_ring_owner?(VkDeviceSize)d->indices->vb_ring_offset:0ull)+d->index_offset;
   VkIndexType type=d->index_size==2?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32;
   if(d->bound.index!=b || d->bound.index_offset!=ioff || d->bound.index_type!=type){d->vk.CmdBindIndexBuffer(d->cmd,b,ioff,type);d->bound.index=b;d->bound.index_offset=ioff;d->bound.index_type=type;}
 }
 return true;
}

static bool xfb_begin(Device *d,VkBuffer out_cnt[4],VkDeviceSize out_cnt_off[4],UINT &out_n) {
 out_n=0;
 if(!d->has_xfb || !d->so_mask || !d->shaders[STAGE_GS] || !d->shaders[STAGE_GS]->has_so)return false;
 if(!d->vk.CmdBindTransformFeedbackBuffersEXT || !d->vk.CmdBeginTransformFeedbackEXT || !d->vk.CmdEndTransformFeedbackEXT)return false;
 VkBuffer bufs[4]{};VkDeviceSize offs[4]{},sizes[4]{};
 VkBuffer resume_cnt[4]{};VkDeviceSize resume_off[4]{};
 UINT count=0;bool any_resume=false;
 for(UINT i=0;i<4;i++) {
   if(d->so_targets[i] && d->so_targets[i]->storage.buffer)count=i+1;
 }
 if(!count)return false;
 for(UINT i=0;i<count;i++) {
   Resource *sr=d->so_targets[i];
   if(sr && sr->storage.buffer && sr->so_counter.buffer) {
     bufs[i]=sr->storage.buffer;
     UINT off=d->so_offsets[i];
     offs[i]=(off==~0u)?0u:off;
     sizes[i]=(offs[i]<sr->width)?(sr->width-offs[i]):0u;
     out_cnt[i]=sr->so_counter.buffer;out_cnt_off[i]=0;
     if(off==~0u && sr->so_counter_valid){resume_cnt[i]=sr->so_counter.buffer;resume_off[i]=0;any_resume=true;}
     else {resume_cnt[i]=VK_NULL_HANDLE;resume_off[i]=0;}
   } else {
     bufs[i]=d->dummy_buffer.buffer;offs[i]=0;sizes[i]=0;
     out_cnt[i]=VK_NULL_HANDLE;out_cnt_off[i]=0;
     resume_cnt[i]=VK_NULL_HANDLE;resume_off[i]=0;
   }
 }
 d->vk.CmdBindTransformFeedbackBuffersEXT(d->cmd,0,count,bufs,offs,sizes);
 d->vk.CmdBeginTransformFeedbackEXT(d->cmd,0,any_resume?count:0u,any_resume?resume_cnt:nullptr,any_resume?resume_off:nullptr);
 out_n=count;
 return true;
}
static void xfb_end(Device *d,const VkBuffer cnt[4],const VkDeviceSize cnt_off[4],UINT n) {
 if(!n)return;
 d->vk.CmdEndTransformFeedbackEXT(d->cmd,0,n,cnt,cnt_off);
 for(UINT i=0;i<n;i++)if(d->so_targets[i] && cnt[i])d->so_targets[i]->so_counter_valid=true;
}

bool draw(Device *d,UINT count,UINT first,INT bias,UINT instances,UINT first_instance,bool indexed) {
 a830_sched::on_draw();
 ApiLock lk(d);
 if(!count || !instances || predicate_skip(d))return true;
 ULONGLONG t0=d->prof.enabled?prof_now():0;
 if(!prepare_draw(d,indexed,nullptr))return false;
 if(d->has_pending_query_begin)query_draw_begin(d);
 VkBuffer xfb_cnt[4]{};VkDeviceSize xfb_off[4]{};UINT xfb_n=0;
 bool xfb_on=xfb_begin(d,xfb_cnt,xfb_off,xfb_n);
 if(indexed)d->vk.CmdDrawIndexed(d->cmd,count,instances,first,bias,first_instance);
 else d->vk.CmdDraw(d->cmd,count,instances,first,first_instance);
 if(xfb_on)xfb_end(d,xfb_cnt,xfb_off,xfb_n);
 if(d->prof.enabled){d->prof.draws++;d->prof.draw_qpc+=prof_now()-t0;}
 if(d->transient_bytes>=134217728 || d->retired_framebuffers.size()>=800 || d->occ_next>=3900 || d->ps_next>=240){bool ok=flush(d);if(ok)process_amortized(d);return ok;}
 return true;
}

bool draw_indirect(Device *d,Resource *args,UINT offset,bool indexed) {
 a830_sched::on_draw();
 ApiLock lk(d);
 if(!args || !args->storage.buffer){error(d,E_INVALIDARG);return false;}
 if(predicate_skip(d))return true;
 if(!prepare_draw(d,indexed,args))return false;
 if(d->has_pending_query_begin)query_draw_begin(d);
 VkBuffer xfb_cnt[4]{};VkDeviceSize xfb_off[4]{};UINT xfb_n=0;
 bool xfb_on=xfb_begin(d,xfb_cnt,xfb_off,xfb_n);
 if(indexed)d->vk.CmdDrawIndexedIndirect(d->cmd,args->storage.buffer,offset,1,20);
 else d->vk.CmdDrawIndirect(d->cmd,args->storage.buffer,offset,1,16);
 if(xfb_on)xfb_end(d,xfb_cnt,xfb_off,xfb_n);
 if(d->transient_bytes>=134217728 || d->retired_framebuffers.size()>=800 || d->occ_next>=3900 || d->ps_next>=240){bool ok=flush(d);if(ok)process_amortized(d);return ok;}
 return true;
}

bool draw_auto(Device *d) {
 ApiLock lk(d);
 if(predicate_skip(d))return true;
 Resource *vb0=d->vertices[0].resource;
 UINT stride=d->vertices[0].stride;
 if(!d->has_xfb || !d->vk.CmdDrawIndirectByteCountEXT || !vb0 || !vb0->so_counter.buffer || !stride)return true;
 access(d,vb0->so_counter,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
 if(!prepare_draw(d,false,nullptr))return false;
 if(d->has_pending_query_begin)query_draw_begin(d);
 VkBuffer xfb_cnt[4]{};VkDeviceSize xfb_off[4]{};UINT xfb_n=0;
 bool xfb_on=xfb_begin(d,xfb_cnt,xfb_off,xfb_n);
 d->vk.CmdDrawIndirectByteCountEXT(d->cmd,1,0,vb0->so_counter.buffer,0,d->vertices[0].offset,stride);
 if(xfb_on)xfb_end(d,xfb_cnt,xfb_off,xfb_n);
 if(d->transient_bytes>=134217728 || d->retired_framebuffers.size()>=800 || d->occ_next>=3900 || d->ps_next>=240){bool ok=flush(d);if(ok)process_amortized(d);return ok;}
 return true;
}

static bool prepare_compute(Device *d,Resource *indirect_buf) {
 if(!begin(d))return false;
 Shader *shader=d->shaders[STAGE_CS];
 if(!shader || !shader->compute_pipeline){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
 end_pass(d);
 if(!ensure_descriptor_space(d,4))return false;

 Batch *cur_batch=static_cast<Batch *>(d);
 struct CsBarrierScope {
   Device *dev;
   explicit CsBarrierScope(Device *x):dev(x){barrier_begin(dev);}
   ~CsBarrierScope(){if(dev && dev->barrier_batching)barrier_flush(dev);}
   void flush(){barrier_flush(dev);}
 } bscope(d);
 for(UINT i:shader->data->cb) {
   Resource *r=d->cb[STAGE_CS][i];
   if(r && r->cb_ring_owner && r->cb_ring_owner!=cur_batch)cb_ring_detach(d,r,true);
   if(!r || !r->cb_ring_owner)access(d,r?r->storage:d->dummy_buffer,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_UNIFORM_READ_BIT);
 }
 for(UINT i:shader->data->textures) {
   View *v=d->textures[STAGE_CS][i];if(!v)v=&d->dummy_view;if(!view_create(d,v,true))return false;
   if(v->resource && v->resource->pending_vdec){bscope.flush();vdec_flush_pending(d,v->resource,v->layer,v->layers?v->layers:1u,false);barrier_begin(d);}
   VkImageView prev_exact=v->exact_image;
   if(planar_exact_view(d,v,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)) {
     if(v->exact_image!=prev_exact)d->descriptor_dirty[DESC_SET_CS]=true;
   } else {
     if(prev_exact){v->exact_image=VK_NULL_HANDLE;d->descriptor_dirty[DESC_SET_CS]=true;}
     access(d,v->resource->storage,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,false,v->level,v->levels,v->layer,v->layers);
   }
 }
 for(UINT u:shader->data->uavs) {
   View *v=d->cs_uavs[u];
   if(v) {
     if(!uav_view_create(d,v))return false;
     access(d,v->resource->storage,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,false,v->level,1,v->layer,v->layers);
     if((shader->data->uav_counter_mask&(1ull<<u)) && v->counter.buffer)
       access(d,v->counter,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
   }
 }
 if(indirect_buf)access(d,indirect_buf->storage,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
 bscope.flush();

 std::array<UINT,CS_DYN_CB> offsets{};
 for(UINT i:shader->data->cb) {
   if(i>=CS_DYN_CB)continue;
   Resource *r=d->cb[STAGE_CS][i];
   if(r && d->cb_first[STAGE_CS][i]<r->width)
     offsets[i]=(r->cb_ring_owner?r->cb_ring_offset:0u)+d->cb_first[STAGE_CS][i];
 }

 VkDescriptorSet set=VK_NULL_HANDLE;
 if(d->bound_compute_set && !d->descriptor_dirty[DESC_SET_CS]) {
   set=d->bound_compute_set;
 } else {
   uint64_t key_buf[512];UINT key_len=0;
   key_buf[key_len++]=shader->id;
   VkDeviceSize max_ubo=d->properties.limits.maxUniformBufferRange?d->properties.limits.maxUniformBufferRange:65536u;
   for(UINT i:shader->data->cb) {
     Resource *r=d->cb[STAGE_CS][i];VkDeviceSize boff=r?d->cb_first[STAGE_CS][i]:0,size=r?r->width:65536;
     if(boff>=size){r=nullptr;boff=0;size=65536;}else size-=boff;
     if(r && d->cb_count[STAGE_CS][i])size=std::min(size,(VkDeviceSize)d->cb_count[STAGE_CS][i]);
     if(size>max_ubo)size=max_ubo;
     uint64_t buid=r?(r->cb_ring_owner?r->cb_ring_uid:r->storage.uid):d->dummy_buffer.uid;
     key_buf[key_len++]=buid;
     if(i>=CS_DYN_CB) {
       VkDeviceSize full_off=(r && r->cb_ring_owner)?((VkDeviceSize)r->cb_ring_offset+boff):boff;
       key_buf[key_len++]=(uint64_t)full_off;
     }
     key_buf[key_len++]=(uint64_t)size;
   }
   for(UINT i:shader->data->samplers)key_buf[key_len++]=d->samplers[STAGE_CS][i]?d->samplers[STAGE_CS][i]->uid:d->dummy_sampler.uid;
   for(UINT i:shader->data->textures) {
     View *v=d->textures[STAGE_CS][i];
     if(shader->data->texel[i]) {
       key_buf[key_len++]=(v && v->buffer)?v->buf_uid:d->dummy_buffer_view_uid;
     } else {
       uint64_t iv_uid=0;
       VkImageViewType want=resource_type_to_vk_view(shader->data->tex_type[i]);
       view_get_typed_fast(d,v,want,iv_uid);
       key_buf[key_len++]=iv_uid;
     }
   }
   for(UINT u:shader->data->uavs) {
     View *v=d->cs_uavs[u];bool is_texel=shader->data->uav_texel[u];
     if(is_texel)key_buf[key_len++]=(v && v->buffer)?v->buf_uid:d->dummy_buffer_view_uid;
     else {
       uint64_t iv_uid=0;
       VkImageViewType want=resource_type_to_vk_view(shader->data->uav_type[u]);
       if(v)view_get_typed(d,v,want,iv_uid);
       else dummy_view_for(d,want,iv_uid);
       key_buf[key_len++]=iv_uid;
     }
     if(shader->data->uav_counter_mask&(1ull<<u))key_buf[key_len++]=(v && v->counter_view)?v->counter_uid:d->dummy_buffer_view_uid;
   }
   d->descriptor_dirty[DESC_SET_CS]=false;
   uint64_t key_hash=0;
   if(VkDescriptorSet hit=d->persist_desc_cache[DESC_SET_CS].find(key_buf,key_len,key_hash)){set=hit;}
   else {
     set=alloc_descriptor_set(d,d->compute_set_layout,2);
     if(!set)return false;
     VkWriteDescriptorSet writes[288];VkDescriptorBufferInfo buffers[16];VkDescriptorImageInfo images[208];VkBufferView bviews[256];UINT count=0;
     for(UINT i:shader->data->cb) {
       Resource *r=d->cb[STAGE_CS][i];VkDeviceSize boff=r?d->cb_first[STAGE_CS][i]:0,size=r?r->width:65536;
       if(boff>=size){r=nullptr;boff=0;size=65536;}else size-=boff;
       if(r && d->cb_count[STAGE_CS][i])size=std::min(size,(VkDeviceSize)d->cb_count[STAGE_CS][i]);
       if(size>max_ubo)size=max_ubo;
       VkBuffer buf=r?(r->cb_ring_owner?r->cb_ring_buffer:r->storage.buffer):d->dummy_buffer.buffer;
       VkDeviceSize full_off=(r && r->cb_ring_owner)?((VkDeviceSize)r->cb_ring_offset+boff):boff;
       buffers[i]={buf,i<CS_DYN_CB?0:full_off,size};
       auto &w=writes[count++];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=set;w.dstBinding=i;w.descriptorCount=1;
       w.descriptorType=i<CS_DYN_CB?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;w.pBufferInfo=buffers+i;
     }
     for(UINT i:shader->data->samplers) {
       images[i]={d->samplers[STAGE_CS][i]?d->samplers[STAGE_CS][i]->handle:d->dummy_sampler.handle,VK_NULL_HANDLE,VK_IMAGE_LAYOUT_UNDEFINED};
       auto &w=writes[count++];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=set;w.dstBinding=16+i;w.descriptorCount=1;
       w.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER;w.pImageInfo=images+i;
     }
     for(UINT i:shader->data->textures) {
       View *v=d->textures[STAGE_CS][i];
       bool is_texel=shader->data->texel[i];
       uint64_t dummy_uid=0;
       VkImageViewType want=resource_type_to_vk_view(shader->data->tex_type[i]);
       VkImageView iv=is_texel?VK_NULL_HANDLE:view_get_typed_fast(d,v,want,dummy_uid);
       images[16+i]={VK_NULL_HANDLE,iv,VK_IMAGE_LAYOUT_GENERAL};
       bviews[i]=(v && v->buffer)?v->buffer:d->dummy_buffer_view;
       auto &w=writes[count++];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=set;w.dstBinding=(is_texel?160:32)+i;w.descriptorCount=1;
       w.descriptorType=is_texel?VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
       if(is_texel)w.pTexelBufferView=bviews+i;else w.pImageInfo=images+16+i;
     }
     for(UINT u:shader->data->uavs) {
       View *v=d->cs_uavs[u];bool is_texel=shader->data->uav_texel[u];
       auto &w=writes[count++];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=set;w.descriptorCount=1;
       if(is_texel) {
         bviews[128+u]=(v && v->buffer)?v->buffer:d->dummy_buffer_view;
         w.dstBinding=352+u;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;w.pTexelBufferView=bviews+128+u;
       } else {
         uint64_t dummy_uid=0;
         VkImageViewType want=resource_type_to_vk_view(shader->data->uav_type[u]);
         VkImageView iv=view_get_typed_fast(d,v,want,dummy_uid);
         images[144+u]={VK_NULL_HANDLE,iv,VK_IMAGE_LAYOUT_GENERAL};
         w.dstBinding=288+u;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;w.pImageInfo=images+144+u;
       }
       if(shader->data->uav_counter_mask&(1ull<<u)) {
         bviews[192+u]=(v && v->counter_view)?v->counter_view:d->dummy_buffer_view;
         auto &cw=writes[count++];cw={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};cw.dstSet=set;cw.dstBinding=416+u;cw.descriptorCount=1;
         cw.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;cw.pTexelBufferView=bviews+192+u;
       }
     }
     if(count)d->vk.UpdateDescriptorSets(d->device,count,writes,0,nullptr);
     d->persist_desc_cache[DESC_SET_CS].insert(key_buf,key_len,key_hash,set);
   }
 }
 if(d->bound_compute_pipeline!=shader->compute_pipeline){d->vk.CmdBindPipeline(d->cmd,VK_PIPELINE_BIND_POINT_COMPUTE,shader->compute_pipeline);d->bound_compute_pipeline=shader->compute_pipeline;}
 if(d->bound_compute_set!=set || d->bound_compute_offsets!=offsets){
   d->vk.CmdBindDescriptorSets(d->cmd,VK_PIPELINE_BIND_POINT_COMPUTE,d->compute_pipeline_layout,0,1,&set,CS_DYN_CB,offsets.data());
   d->bound_compute_set=set;d->bound_compute_offsets=offsets;
 }
 return true;
}

bool dispatch(Device *d,UINT x,UINT y,UINT z) {
 ApiLock lk(d);
 if(!x || !y || !z || predicate_skip(d))return true;
 if(!prepare_compute(d,nullptr))return false;
 d->vk.CmdDispatch(d->cmd,x,y,z);
 if(d->transient_bytes>=134217728){bool ok=flush(d);if(ok)process_amortized(d);return ok;}
 return true;
}

bool dispatch_indirect(Device *d,Resource *args,UINT offset) {
 ApiLock lk(d);
 if(!args || !args->storage.buffer){error(d,E_INVALIDARG);return false;}
 if(predicate_skip(d))return true;
 if(!prepare_compute(d,args))return false;
 d->vk.CmdDispatchIndirect(d->cmd,args->storage.buffer,offset);
 if(d->transient_bytes>=134217728){bool ok=flush(d);if(ok)process_amortized(d);return ok;}
 return true;
}
