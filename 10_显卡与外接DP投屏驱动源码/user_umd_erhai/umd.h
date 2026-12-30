#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define D3D10DDI_MINOR_HEADER_VERSION 2
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <winternl.h>
#include <d3d10_1.h>
#include <d3d10umddi.h>
#include <d3dkmthk.h>
#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <bit>
#include <vector>
#include <string>
#include <unordered_map>
#include <new>
#include <cstring>
#include <cstdint>
#include <type_traits>
#include <memory>
#include <span>
#include <string_view>
#include "a830_host.h"
#include "abi.h"
#include "vkd3d_shader.h"

#define VK_FUNCTIONS(X) \
 X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) \
 X(GetPhysicalDeviceFeatures2) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) \
 X(GetPhysicalDeviceFormatProperties) X(GetPhysicalDeviceImageFormatProperties) X(EnumerateDeviceExtensionProperties) \
 X(CreateDevice) X(GetDeviceProcAddr) \
 X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueSubmit) \
 X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) \
 X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(GetFenceStatus) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(GetImageSubresourceLayout) \
 X(AllocateMemory) X(FreeMemory) X(MapMemory) X(UnmapMemory) X(FlushMappedMemoryRanges) X(InvalidateMappedMemoryRanges) X(GetDeviceMemoryOpaqueCaptureAddress) \
 X(CreateImageView) X(DestroyImageView) X(CreateBufferView) X(DestroyBufferView) \
 X(CreateSampler) X(DestroySampler) X(CreateShaderModule) X(DestroyShaderModule) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateDescriptorPool) X(DestroyDescriptorPool) X(ResetDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) \
 X(CreateGraphicsPipelines) X(CreateComputePipelines) X(DestroyPipeline) \
 X(CreatePipelineCache) X(DestroyPipelineCache) X(GetPipelineCacheData) \
 X(CmdPipelineBarrier) X(CmdCopyBuffer) X(CmdUpdateBuffer) X(CmdFillBuffer) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdCopyImage) X(CmdBlitImage) X(CmdResolveImage) \
 X(CmdClearColorImage) X(CmdClearDepthStencilImage) X(CmdClearAttachments) X(CmdBeginRenderPass) X(CmdEndRenderPass) \
 X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) \
 X(CmdSetViewport) X(CmdSetScissor) X(CmdSetBlendConstants) X(CmdSetStencilReference) \
 X(CmdSetCullMode) X(CmdSetFrontFace) X(CmdSetDepthTestEnable) X(CmdSetDepthWriteEnable) X(CmdSetDepthCompareOp) \
 X(CmdSetStencilTestEnable) X(CmdSetStencilOp) X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask) \
 X(CmdSetDepthBiasEnable) X(CmdSetDepthBias) X(CmdBindVertexBuffers2) \
 X(CmdDraw) X(CmdDrawIndexed) X(CmdDrawIndirect) X(CmdDrawIndexedIndirect) \
 X(CmdDispatch) X(CmdDispatchIndirect) \
 X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) \
 X(CmdBeginQuery) X(CmdEndQuery) X(CmdWriteTimestamp) X(GetQueryPoolResults) \
 X(CmdBeginConditionalRenderingEXT) X(CmdEndConditionalRenderingEXT) \
 X(CmdBindTransformFeedbackBuffersEXT) X(CmdBeginTransformFeedbackEXT) X(CmdEndTransformFeedbackEXT) \
 X(CmdDrawIndirectByteCountEXT)

inline constexpr UINT STAGE_VS = 0;
inline constexpr UINT STAGE_PS = 1;
inline constexpr UINT STAGE_GS = 2;
inline constexpr UINT STAGE_HS = 3;
inline constexpr UINT STAGE_DS = 4;
inline constexpr UINT STAGE_CS = 5;
inline constexpr UINT GFX_STAGES = 5;
inline constexpr UINT ALL_STAGES = 6;
inline constexpr UINT DESC_SET_GFX_UAV = 5;
inline constexpr UINT DESC_SET_CS = 6;

static inline UINT fast_ctz32(uint32_t x) {
#if defined(__clang__) || defined(__GNUC__)
 return (UINT)__builtin_ctz(x);
#else
 return (UINT)std::countr_zero(x);
#endif
}
static inline UINT fast_ctz64(uint64_t x) {
#if defined(__clang__) || defined(__GNUC__)
 return (UINT)__builtin_ctzll(x);
#else
 return (UINT)std::countr_zero(x);
#endif
}

struct Dispatch {
#define DECLARE(name) PFN_vk##name name = nullptr;
 VK_FUNCTIONS(DECLARE)
#undef DECLARE
};

struct Adapter { HANDLE runtime; };
struct Device;
struct PresentImage;
struct AccessState { VkPipelineStageFlags stages = 0; VkAccessFlags mask = 0; uint64_t used = 0; bool initialized = false; };
struct MemFreeSpan { VkDeviceSize offset; VkDeviceSize size; };
struct MemBlock {
 VkDeviceMemory memory = VK_NULL_HANDLE;
 VkDeviceSize size = 0;
 void *map = nullptr;
 UINT memory_type = ~0u;
 bool is_image = false;
 bool coherent = false;
 std::vector<MemFreeSpan> free_list;
 UINT alloc_count = 0;
};
struct Storage {
 VkBuffer buffer = VK_NULL_HANDLE;
 VkImage image = VK_NULL_HANDLE;
 VkDeviceMemory memory = VK_NULL_HANDLE;
 VkDeviceSize mem_offset = 0;
 MemBlock *mem_block = nullptr;
 VkDeviceSize size = 0;
 VkDeviceSize capacity = 0;
 void *map = nullptr;
 bool coherent = false;
 bool readback = false;
 bool initialized = false;
 bool needs_init_clear = false;
 uint64_t used = 0;
 VkBufferUsageFlags usage = 0;
 UINT memory_type = ~0u;
 uint64_t address = 0;
 VkPipelineStageFlags stages = 0;
 VkAccessFlags access = 0;
 VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
 bool external = false;
 UINT levels = 1;
 std::vector<AccessState> subresources;
 bool sub_ro_uniform = false;
 bool sub_all_init = false;
 bool sub_any_write = false;
 bool no_sub_ro_fast = false;
 VkPipelineStageFlags sub_ro_stages = 0;
 VkAccessFlags sub_ro_access = 0;
 VkImageAspectFlags discarded = 0;
 uint64_t dirty_mask = 0;
 VkImageAspectFlags pending_clear = 0;
 UINT clear_level = 0, clear_layer = 0;
 VkClearColorValue clear_color{};
 VkClearDepthStencilValue clear_ds{};
 uint64_t uid = 0;
};
struct Batch;
struct Mapping { Storage staging; UINT sub = 0, mode = 0, row = 0, slice = 0; uint64_t pending = 0; };
struct View;
struct Resource {
 Storage storage;
 VkBuffer cb_ring_buffer = VK_NULL_HANDLE;
 void *cb_ring_map = nullptr;
 UINT cb_ring_offset = 0;
 uint64_t cb_ring_uid = 0;
 Storage *cb_ring_storage = nullptr;
 Batch *cb_ring_owner = nullptr;
 size_t cb_ring_idx = 0;
 uint8_t non_dyn_cb_refs[ALL_STAGES]{};
 uint8_t non_dyn_cb_stage_mask = 0;
 VkBuffer vb_ring_buffer = VK_NULL_HANDLE;
 void *vb_ring_map = nullptr;
 UINT vb_ring_offset = 0;
 Batch *vb_ring_owner = nullptr;
 size_t vb_ring_idx = 0;
 uint8_t vb_ring_detach_copies = 0;
 Storage so_counter;
 bool so_counter_valid = false;
 DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
 VkFormat vkformat = VK_FORMAT_UNDEFINED;
 UINT width = 0, height = 1, depth = 1, levels = 1, layers = 1, samples = 1;
 UINT bind = 0, dimension = 0, pitch = 0, cpu_access = 0, byte_stride = 0, misc_flags = 0;
 D3DKMT_HANDLE allocation = 0, kmresource = 0;
 bool resident = false;
 bool padded_planar = false;
 HANDLE runtime = nullptr;
 uint64_t generation = 1;
 Mapping mapping;
 std::vector<View> blit_sources,blit_targets;
 Storage exact_storage;
 uint64_t exact_submit = ~0ull;
 void *pending_vdec = nullptr;
 UINT pending_vdec_sub = ~0u;
 uint64_t inflight_vdec_mask = 0;
};
struct View {
 Resource *resource = nullptr;
 DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
 UINT level = 0, levels = 1, layer = 0, layers = 1, first = 0, count = 0;
 UINT flags = 0, view_dimension = 0;
 bool is_cube_array = false, is_uav = false, flat = false;
 VkImageView image = VK_NULL_HANDLE;
 VkImageViewType image_view_type = VK_IMAGE_VIEW_TYPE_2D;
 VkImageView alt_image = VK_NULL_HANDLE;
 VkImageViewType alt_view_type = VK_IMAGE_VIEW_TYPE_2D;
 VkImageView exact_image = VK_NULL_HANDLE;
 VkBufferView buffer = VK_NULL_HANDLE;
 struct CachedBufView { VkBuffer buf = VK_NULL_HANDLE; uint64_t storage_uid = 0; VkBufferView view = VK_NULL_HANDLE; uint64_t uid = 0; };
 std::array<CachedBufView, 4> buf_view_cache{};
 UINT buf_view_next = 0;
 Storage counter;
 VkBufferView counter_view = VK_NULL_HANDLE;
 uint64_t generation = 0;
 uint64_t img_uid = 0, alt_uid = 0, exact_uid = 0, buf_uid = 0, counter_uid = 0;
};
struct ShaderData {
 std::vector<UINT> cb,samplers,textures,uavs,uav_counters;
 UINT cb_mask = 0, sampler_mask = 0;
 std::array<uint64_t,2> texture_mask{};
 uint64_t uav_mask = 0, uav_counter_mask = 0;
 std::array<bool,128> texel{};
 std::array<bool,64> uav_texel{};
 std::array<uint8_t,128> tex_type{};
 std::array<uint8_t,64> uav_type{};
};
inline ShaderData empty_shader_data;
struct ShaderKey { std::string bytes; size_t hash; };
struct SpvDiskKey {
 uint64_t h1 = 0, h2 = 0;
 uint32_t len = 0, flags = 0;
 bool operator==(const SpvDiskKey &) const = default;
};
struct SpvDiskKeyHash {
 size_t operator()(const SpvDiskKey &k) const {
   uint64_t v=k.h1 ^ (k.h2*0x9e3779b97f4a7c15ull) ^ ((uint64_t)k.len<<17) ^ k.flags;
   return static_cast<size_t>(v ^ (v>>32));
 }
};
struct SpvDiskEntry {
 uint32_t meta_off = 0, meta_len = 0;
 uint32_t spv_off = 0, spv_len = 0;
 uint32_t dual_off = 0, dual_len = 0;
};
struct ShaderLookup {
 std::array<std::string_view,10> parts;
 size_t digest = 0;
 size_t hash() const {
   uint64_t value=1469598103934665603ull;
   for(auto part:parts)for(unsigned char byte:part)value=(value^byte)*1099511628211ull;
   return static_cast<size_t>(value);
 }
};
struct ShaderHash {
 using is_transparent=void;
 size_t operator()(const ShaderKey &key) const{return key.hash;}
 size_t operator()(const ShaderLookup &key) const{return key.digest;}
};
struct ShaderEqual {
 using is_transparent=void;
 bool operator()(const ShaderKey &a,const ShaderKey &b) const{return a.bytes==b.bytes;}
 bool operator()(const ShaderKey &a,const ShaderLookup &b) const {
   size_t offset=0;
   for(auto part:b.parts){if(part.size()>a.bytes.size()-offset || (part.size() && memcmp(a.bytes.data()+offset,part.data(),part.size())))return false;offset+=part.size();}
   return offset==a.bytes.size();
 }
 bool operator()(const ShaderLookup &a,const ShaderKey &b) const{return (*this)(b,a);}
};
struct SoDecl {
 struct Entry { UINT stream, slot, reg; uint8_t mask; };
 std::vector<Entry> entries;
 std::vector<UINT> strides;
 UINT rasterized_stream = 0;
};
struct Shader {
 VkShaderModule module = VK_NULL_HANDLE,dual_module = VK_NULL_HANDLE;
 VkPipeline compute_pipeline = VK_NULL_HANDLE;
 uint64_t id = 0;
 Shader *owner = nullptr,*previous = nullptr,*next = nullptr;
 const ShaderKey *key = nullptr;
 UINT references = 0;
 bool has_so = false;
 bool so_is_vs = false;
 UINT so_rasterized_stream = 0;
 std::shared_ptr<SoDecl> so_decl;
 std::vector<uint32_t> vs_code, vs_in, vs_out;
 ShaderData *data=&empty_shader_data;
 std::unique_ptr<ShaderData> owned_data;
};
struct Layout { std::vector<D3D10DDIARG_INPUT_ELEMENT_DESC> elements; UINT slots = 0; uint64_t id = 0; };
struct Blend { D3D11_1_DDI_BLEND_DESC desc{}; uint64_t id = 0; bool dual = false; bool logic_op = false; };
struct Depth { D3D10_DDI_DEPTH_STENCIL_DESC desc{}; uint64_t id = 0; };
struct Raster { D3D10_DDI_RASTERIZER_DESC desc{}; uint64_t id = 0; };
struct PipelineKey {
 std::array<uint64_t,9> objects{};
 std::array<UINT,32> strides{};
 std::array<VkFormat,9> formats{};
 UINT topology=0,sample_mask=0,targets=0,slots=0,samples=1,viewports=1;
 bool indexed=false,has_strides=false;
 bool operator==(const PipelineKey &o) const {
   if(topology!=o.topology || sample_mask!=o.sample_mask || targets!=o.targets || slots!=o.slots ||
      samples!=o.samples || viewports!=o.viewports || indexed!=o.indexed || has_strides!=o.has_strides)return false;
   for(UINT i=0;i<9;i++)if(objects[i]!=o.objects[i])return false;
   for(UINT i=0;i<9;i++)if(formats[i]!=o.formats[i])return false;
   if(has_strides && slots) {
     for(UINT m=slots;m;m&=m-1){UINT i=fast_ctz32(m);if(strides[i]!=o.strides[i])return false;}
   }
   return true;
 }
};
struct PipelineHash {
 size_t operator()(const PipelineKey &key) const {
   size_t hash=0;auto add=[&](size_t value){hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);};
   for(auto value:key.objects)add(value);add(key.slots);
   if(key.has_strides)for(UINT slots=key.slots;slots;slots&=slots-1)add(key.strides[fast_ctz32(slots)]);
   for(auto value:key.formats)add(value);
   add(key.topology);add(key.sample_mask);add(key.targets);add(key.samples);add(key.viewports);add(key.indexed);return hash;
 }
};
struct ImageLayoutKey {
 VkImageCreateFlags flags;VkImageType type;VkFormat format;
 UINT width,height,depth,levels,layers;VkImageUsageFlags usage;VkImageAspectFlags aspect;
 bool operator==(const ImageLayoutKey &) const = default;
};
struct ImageLayoutHash {
 size_t operator()(const ImageLayoutKey &key) const {
   size_t hash=0;for(size_t value:{(size_t)key.flags,(size_t)key.type,(size_t)key.format,(size_t)key.width,(size_t)key.height,(size_t)key.depth,(size_t)key.levels,(size_t)key.layers,(size_t)key.usage,(size_t)key.aspect})hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);
   return hash;
 }
};
struct Sampler { VkSampler handle = VK_NULL_HANDLE; uint64_t uid = 0; };
struct Query {
 D3D10DDI_QUERY type{};
 VkQueryPool pool = VK_NULL_HANDLE;
 std::vector<UINT> slots;
 bool ended = false, active = false, cached = false, in_pass_active = false;
 uint64_t serial = 0;
 uint64_t cached_u64 = 0;
 D3D11_DDI_QUERY_DATA_PIPELINE_STATISTICS cached_stats{};
};
struct VertexBinding { Resource *resource = nullptr; UINT stride = 0, offset = 0; };
struct Pipeline { VkPipeline handle; VkRenderPass pass; };
struct RenderPassKey {
 std::array<VkFormat,9> formats;
 std::array<VkImageAspectFlags,9> discarded;
 UINT targets,samples;
 bool operator==(const RenderPassKey &) const = default;
};
struct RenderPassHash {
 size_t operator()(const RenderPassKey &key) const {
   size_t hash=key.targets^(key.samples<<8);
   auto add=[&](size_t value){hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);};
   for(auto value:key.formats)add((size_t)value);
   for(auto value:key.discarded)add((size_t)value);
   return hash;
 }
};
struct FramebufferKey {
 std::array<VkImageView,9> views{};
 std::array<VkFormat,9> formats{};
 UINT count = 0,width = 0,height = 0,targets = 0,samples = 1,layers = 1;
 bool operator==(const FramebufferKey &) const = default;
};
struct FramebufferHash {
 size_t operator()(const FramebufferKey &key) const {
   size_t hash=0;
   auto add=[&](size_t value){hash^=value+0x9e3779b9u+(hash<<6)+(hash>>2);};
   for(UINT i=0;i<key.count;i++)add(std::hash<VkImageView>{}(key.views[i]));
   for(auto value:key.formats)add((size_t)value);
   add(key.count);add(key.width);add(key.height);add(key.targets);add(key.samples);add(key.layers);return hash;
 }
};
struct Framebuffer;
struct FramebufferAttachment {
 Framebuffer *owner = nullptr;
 FramebufferAttachment *previous = nullptr,*next = nullptr;
};
struct Framebuffer {
 VkFramebuffer handle;
 const FramebufferKey *key = nullptr;
 Framebuffer *previous = nullptr,*next = nullptr;
 std::array<FramebufferAttachment,9> attachments{};
};
struct FramebufferCache {
 using Map=std::unordered_map<FramebufferKey,Framebuffer,FramebufferHash>;
 Map entries;
 std::unordered_map<VkImageView,FramebufferAttachment *> views;
 Framebuffer *first = nullptr,*last = nullptr;
 auto begin(){return entries.begin();}
 auto end(){return entries.end();}
 auto find(const FramebufferKey &key){return entries.find(key);}
 size_t size() const{return entries.size();}
 Framebuffer &front(){return *first;}
 Framebuffer *first_using(VkImageView view) {
   if(!view)return nullptr;
   auto found=views.find(view);return found==views.end()?nullptr:found->second->owner;
 }
 void insert(const FramebufferKey &key,VkFramebuffer handle) {
   auto [entry,inserted]=entries.emplace(key,Framebuffer{handle});if(!inserted)return;
   auto &value=entry->second;
   value.key=&entry->first;value.previous=last;
   if(last)last->next=&value;else first=&value;last=&value;
   for(UINT i=0;i<key.count;i++) {
     auto &attachment=value.attachments[i];auto &head=views[key.views[i]];
     attachment.owner=&value;attachment.next=head;if(head)head->previous=&attachment;head=&attachment;
   }
 }
 auto erase(Map::iterator entry) {
   auto &value=entry->second;
   for(UINT i=0;i<entry->first.count;i++) {
     auto &attachment=value.attachments[i];
     if(attachment.next)attachment.next->previous=attachment.previous;
     if(attachment.previous)attachment.previous->next=attachment.next;
     else {
       auto head=views.find(entry->first.views[i]);
       if(attachment.next)head->second=attachment.next;else views.erase(head);
     }
   }
   if(value.previous)value.previous->next=value.next;else first=value.next;
   if(value.next)value.next->previous=value.previous;else last=value.previous;
   return entries.erase(entry);
 }
 void clear(){views.clear();entries.clear();first=last=nullptr;}
};
struct BoundState {
 bool dynamic = false;
 std::array<VkViewport,16> viewports{}; UINT viewport_count = 0;
 std::array<VkRect2D,16> scissors{}; UINT scissor_count = 0;
 std::array<float,4> blend{}; UINT stencil = 0;
 VkCullModeFlags cull_mode = VK_CULL_MODE_BACK_BIT;
 VkFrontFace front_face = VK_FRONT_FACE_CLOCKWISE;
 VkBool32 depth_bias_enable = VK_FALSE;
 float depth_bias_const = 0.0f, depth_bias_clamp = 0.0f, depth_bias_slope = 0.0f;
 VkBool32 depth_test = VK_FALSE, depth_write = VK_FALSE, stencil_test = VK_FALSE;
 VkCompareOp depth_op = VK_COMPARE_OP_LESS;
 VkStencilOpState stencil_front{}, stencil_back{};
 UINT vertex_mask = 0;
 std::array<VkBuffer,32> vertices{}; std::array<VkDeviceSize,32> offsets{}; std::array<VkDeviceSize,32> strides{};
 VkBuffer index = VK_NULL_HANDLE; VkDeviceSize index_offset = 0; VkIndexType index_type = VK_INDEX_TYPE_UINT16;
};
struct RetiredView { VkImageView image; VkBufferView buffer; };
struct DescPoolEntry { VkDescriptorPool pool = VK_NULL_HANDLE; UINT max_sets = 0; };
struct DescriptorCache {
 struct Slot {
   uint64_t hash = 0;
   uint32_t offset = 0;
   uint32_t len = 0;
   VkDescriptorSet set = VK_NULL_HANDLE;
 };
 std::vector<Slot> table;
 std::vector<uint64_t> key_arena;
 size_t count = 0;
 static inline uint64_t hash_words(const uint64_t *p,size_t n) {
   uint64_t h=0xcbf29ce484222325ull ^ ((uint64_t)n * 0x9e3779b97f4a7c15ull);
   for(size_t i=0;i<n;i++) {
     h=(h ^ p[i]) * 0x9e3779b97f4a7c15ull;
     h^=h>>32;
   }
   return h|1ull;
 }
 void grow() {
   size_t new_cap=table.empty()?1024u:(table.size()*2u);
   std::vector<Slot> nt(new_cap);
   size_t mask=new_cap-1u;
   for(const auto &s:table) {
     if(!s.hash)continue;
     size_t idx=(size_t)s.hash & mask;
     while(nt[idx].hash)idx=(idx+1u)&mask;
     nt[idx]=s;
   }
   table.swap(nt);
 }
 VkDescriptorSet find(const uint64_t *words,size_t n,uint64_t &out_hash) const {
   out_hash=hash_words(words,n);
   if(table.empty())return VK_NULL_HANDLE;
   size_t mask=table.size()-1u;
   size_t idx=(size_t)out_hash & mask;
   while(table[idx].hash) {
     const auto &s=table[idx];
     if(s.hash==out_hash && s.len==n) {
       const uint64_t *a=key_arena.data()+s.offset;
       size_t i=0;
       for(;i<n;i++)if(a[i]!=words[i])break;
       if(i==n)return s.set;
     }
     idx=(idx+1u)&mask;
   }
   return VK_NULL_HANDLE;
 }
 void insert(const uint64_t *words,size_t n,uint64_t h,VkDescriptorSet set) {
   if((count+1u)*10u>=table.size()*7u)grow();
   uint32_t off=(uint32_t)key_arena.size();
   key_arena.insert(key_arena.end(),words,words+n);
   size_t mask=table.size()-1u;
   size_t idx=(size_t)h & mask;
   while(table[idx].hash)idx=(idx+1u)&mask;
   table[idx]={h,off,(uint32_t)n,set};
   count++;
 }
 void clear() {
   if(table.size()>16384u)table.assign(4096u,Slot{});
   else if(!table.empty())memset(table.data(),0,table.size()*sizeof(Slot));
   key_arena.clear();
   count=0;
 }
};
struct Batch {
 VkCommandPool commands = VK_NULL_HANDLE;
 VkCommandBuffer cmd = VK_NULL_HANDLE;
 VkFence fence = VK_NULL_HANDLE;
 VkQueryPool occ_pool = VK_NULL_HANDLE;
 VkQueryPool ts_pool = VK_NULL_HANDLE;
 VkQueryPool ps_pool = VK_NULL_HANDLE;
 UINT occ_next = 0, ts_next = 0, ps_next = 0;
 bool pools_initialized = false, has_external_write = false;
 std::vector<Query *> batch_queries;
 uint64_t submitted = 0;
 std::vector<Storage> temporary,renamed;
 std::vector<RetiredView> retired_views;
 std::vector<VkSampler> retired_samplers;
 std::vector<VkQueryPool> retired_queries;
 std::vector<VkFramebuffer> retired_framebuffers;
 std::vector<DescPoolEntry> retired_desc_pools;
 Storage upload;
 VkDeviceSize upload_offset = 0,transient_bytes = 0;
 Storage cb_ring;
 VkDeviceSize cb_ring_offset = 0;
 VkDeviceSize cb_slice_base = 0;
 VkDeviceSize cb_slice_size = 0;
 bool cb_ring_overflow = false;
 std::vector<Resource *> cb_ring_users;
 Storage vb_ring;
 VkDeviceSize vb_ring_offset = 0;
 std::vector<Resource *> vb_ring_users;
 Resource blit_constants;
 UINT constants_offset = 0;
};
constexpr UINT GFX_DYN_CB[5] = {14, 14, 14, 3, 3};
constexpr UINT GFX_DYN_CB_BASE[5] = {0, 14, 28, 42, 45};
constexpr UINT GFX_DYN_CB_TOTAL = 48;
constexpr UINT CS_DYN_CB = 16;
struct Device : Batch {
 Batch pending[2];
 Storage shared_cb_ring;
 uint16_t non_dyn_cb_mask[ALL_STAGES]{};
 uint8_t non_dyn_cb_stages = 0;
 std::array<VkDescriptorSet,6> empty_desc_sets{};
 uint64_t next_submit = 1,completed = 0;
 VkPipeline bound_pipeline = VK_NULL_HANDLE;
 VkPipeline bound_compute_pipeline = VK_NULL_HANDLE;
 std::array<VkDescriptorSet,6> bound_sets{};
 VkDescriptorSet bound_compute_set = VK_NULL_HANDLE;
 std::string descriptor_key;
 std::array<bool,7> descriptor_dirty{true,true,true,true,true,true,true};
 std::array<UINT,GFX_DYN_CB_TOTAL> bound_offsets{};
 std::array<UINT,CS_DYN_CB> bound_compute_offsets{};
 uint64_t next_shader = 1, next_uid = 1;
 VkDescriptorPool persist_desc_pool = VK_NULL_HANDLE;
 UINT persist_desc_primary_sets = 0;
 UINT persist_desc_used = 0, persist_desc_cap = 0;
 std::vector<DescPoolEntry> spill_desc_pools;
 std::vector<VkDescriptorPool> free_desc_pools;
 std::vector<DescPoolEntry> pending_reset_desc_pools;
 size_t active_desc_pool = 0; // 0: primary; n: spill_desc_pools[n-1]
 bool persist_desc_reset_pending = false;
 DescriptorCache persist_desc_cache[7];
 bool pipeline_dirty = true,pipeline_indexed = false;
 bool viewport_dirty = true, scissor_dirty = true, blend_dirty = true, stencil_dirty = true;
 bool raster_dirty = true, depth_dirty = true;
 Pipeline current_pipeline{};
 std::array<VkFormat,9> pipeline_formats{};
 BoundState bound;
 VkPipelineStageFlags export_stages = 0; VkAccessFlags export_access = 0;
 FramebufferCache framebuffers;
 std::unordered_map<uint64_t,AccessState> shared_access;
 std::unordered_map<void *,PresentImage *> present_images;
 HANDLE runtime = nullptr, adapter = nullptr, context = nullptr;
 D3DKMT_HANDLE paging_queue = 0, paging_sync = 0;
 const volatile UINT64 *paging_fence = nullptr;
 D3D10DDI_HRTCORELAYER core{};
 D3DDDI_DEVICECALLBACKS callbacks{};
 D3D10DDI_CORELAYER_DEVICECALLBACKS errors{};
 PFND3D11DDI_PERFORM_AMORTIZED_PROCESSING_CB amortized = nullptr;
 bool processing = false;
 bool initializing = false;
 DXGI_DDI_BASE_CALLBACKS *present = nullptr;
 CRITICAL_SECTION lock{};
 CRITICAL_SECTION api_lock{};
 std::vector<std::unique_ptr<MemBlock>> mem_blocks;
 void *command_buffer = nullptr;
 UINT command_buffer_size = 0;
 HMODULE module = nullptr;
 Dispatch vk;
 VkInstance instance = VK_NULL_HANDLE;
 VkPhysicalDevice physical = VK_NULL_HANDLE;
 VkDevice device = VK_NULL_HANDLE;
 VkQueue queue = VK_NULL_HANDLE;
 VkPhysicalDeviceMemoryProperties memory{};
 VkPhysicalDeviceProperties properties{};
 bool has_tessellation = false, has_pipeline_stats = false, has_multi_viewport = false, has_logic_op = false;
 bool has_divisor = false, has_conditional = false, has_uav_read_no_fmt = false, has_xfb = false, has_xfb_streams = false;
 bool has_dyn_state = false;
 VkDescriptorSetLayout sets[6]{};
 VkDescriptorSetLayout compute_set_layout = VK_NULL_HANDLE;
 VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
 VkPipelineLayout compute_pipeline_layout = VK_NULL_HANDLE;
 VkPipelineCache pipeline_cache = VK_NULL_HANDLE;
 std::wstring pipeline_cache_path;
 size_t pipeline_cache_saved_size = 0;
 UINT pso_new_since_save = 0;
 ULONGLONG pso_last_save_tick = 0;
 HANDLE pso_save_thread = nullptr;
 CRITICAL_SECTION spv_cache_lock{};
 bool spv_cache_lock_init = false;
 std::wstring spv_cache_path;
 std::vector<uint8_t> spv_cache_blob;
 std::unordered_map<SpvDiskKey,SpvDiskEntry,SpvDiskKeyHash> spv_disk_cache;
 std::vector<uint8_t> spv_pending_buf;
 UINT spv_pending_cnt = 0;
 size_t spv_cache_file_bytes = 0;
 HANDLE spv_flush_thread = nullptr;
 std::array<Storage,512> buffer_cache;
 std::vector<uint16_t> buffer_order;
 std::array<uint16_t,512> buffer_free;
 UINT buffer_next=0,buffer_free_count=0;
 VkDeviceSize buffer_cache_bytes = 0;
 std::vector<Storage> image_cache;
 VkDeviceSize image_cache_bytes = 0;
 struct ViewList {
  std::array<VkImageView,9> items{};
  UINT count = 0;
  VkImageView *data() { return items.data(); }
  const VkImageView *data() const { return items.data(); }
  VkImageView *begin() { return items.data(); }
  VkImageView *end() { return items.data()+count; }
  const VkImageView *begin() const { return items.data(); }
  const VkImageView *end() const { return items.data()+count; }
  UINT size() const { return count; }
  bool empty() const { return count==0; }
  void clear() { count=0; }
  void push_back(VkImageView v) { if(count<9)items[count++]=v; }
  VkImageView &back() { return items[count-1]; }
  const VkImageView &back() const { return items[count-1]; }
  VkImageView &operator[](size_t i) { return items[i]; }
  const VkImageView &operator[](size_t i) const { return items[i]; }
  template<class It> void assign(It first,It last) {
   count=0;
   for(auto it=first;it!=last && count<9;++it)items[count++]=*it;
  }
 };
 ViewList pass_views,draw_views;
 bool cb_ring_large = false;
 bool shared_cb_ring_upgraded = false;
 ULONGLONG prof_check_tick = 0;
 std::vector<VkImageMemoryBarrier> image_barriers;
 bool barrier_batching = false;
 VkPipelineStageFlags batch_src_stages = 0, batch_dst_stages = 0;
 std::vector<VkBufferMemoryBarrier> batch_buf_barriers;
 std::vector<VkImageMemoryBarrier> batch_img_barriers;
 std::array<VkFormat,9> pass_formats{};
 bool render_pass = false;
 bool pass_targets_synced = false;
 UINT pass_targets = 0, pass_samples = 1, pass_layers = 1;
 struct PsoL1Entry { size_t hash = 0; PipelineKey key{}; Pipeline val{}; bool valid = false; };
 std::array<PsoL1Entry,64> pso_l1{};
 UINT pso_l1_next = 0;
 std::unordered_map<PipelineKey,Pipeline,PipelineHash> pipelines;
 std::unordered_map<std::string,uint64_t> state_keys;
 std::unordered_map<ImageLayoutKey,std::array<UINT,2>,ImageLayoutHash> image_layouts;
 std::vector<VkClearRect> clear_rects;
 std::unordered_map<ShaderKey,Shader,ShaderHash,ShaderEqual> shader_cache;
 Shader *evictable=nullptr;
 std::unordered_map<RenderPassKey,VkRenderPass,RenderPassHash> render_passes;
 std::array<Shader *,6> shaders{};
 std::array<std::array<Resource *,16>,6> cb{};
 std::array<std::array<UINT,16>,6> cb_first{},cb_count{};
 std::array<std::array<Sampler *,16>,6> samplers{};
 std::array<std::array<View *,128>,6> textures{};
 std::array<View *,64> cs_uavs{};
 std::array<View *,64> om_uavs{};
 std::array<VertexBinding,32> vertices{};
 UINT vertex_mask = 0;
 Resource *indices = nullptr;
 UINT index_offset = 0, index_size = 0;
 std::array<Resource *,4> so_targets{};
 std::array<UINT,4> so_offsets{};
 UINT so_mask = 0;
 Layout *layout = nullptr;
 Blend *blend = nullptr;
 Depth *depth = nullptr;
 Raster *raster = nullptr;
 std::array<View *,8> targets{};
 UINT target_count = 0;
 View *depth_view = nullptr;
 bool targets_dirty = true;
 std::array<VkFormat,9> draw_formats{};
 UINT draw_width = 0,draw_height = 0,draw_samples = 1,draw_layers = 1;
 D3D10_DDI_PRIMITIVE_TOPOLOGY topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
 std::array<D3D10_DDI_VIEWPORT,16> viewports{}; UINT viewport_count = 0;
 std::array<D3D10_DDI_RECT,16> scissors{}; UINT scissor_count = 0;
 float blend_color[4]{};
 UINT sample_mask = ~0u, stencil_ref = 0;
 Query *predicate = nullptr; BOOL predicate_value = FALSE;
 bool recording = false;
 HRESULT failure = S_OK;
 HRESULT last_error = S_OK;
 UINT last_rotation = 0;
 ULONGLONG rotation_check = 0;
 Storage dummy_buffer;
 VkBufferView dummy_buffer_view = VK_NULL_HANDLE;
 uint64_t dummy_buffer_view_uid = 0;
 Resource dummy_image;
 View dummy_view;
 Resource dummy_image_1d, dummy_image_3d;
 VkImageView dummy_views[7]{}; // 0:1D, 1:2D, 2:3D, 3:CUBE, 4:1D_ARRAY, 5:2D_ARRAY, 6:CUBE_ARRAY
 uint64_t dummy_view_uids[7]{};
 Sampler dummy_sampler;
 std::vector<Query *> active_queries;
 bool has_pending_query_begin = false;
 bool has_running_query = false;
 std::vector<Resource *> pending_clears;
 Shader blit_vertex,rotation_pixel,video_pixel;
 struct FrameProf {
   bool enabled = false;
   UINT frames = 0;
   ULONGLONG last_qpc = 0, qpc_freq = 0;
   ULONGLONG frame_qpc = 0, draw_qpc = 0, fence_qpc = 0, submit_qpc = 0, pres_cb_qpc = 0;
   ULONGLONG map_qpc = 0, upd_qpc = 0, pso_qpc = 0, shd_qpc = 0, res_qpc = 0;
   ULONGLONG prev_draw_qpc = 0, prev_fence_qpc = 0, prev_upd_qpc = 0, prev_pres_qpc = 0, prev_pso_qpc = 0, prev_shd_qpc = 0, prev_res_qpc = 0;
   UINT prev_draws = 0, prev_fast_draws = 0, prev_dalloc = 0, prev_upd_img = 0, prev_pso_new = 0, prev_shd_n = 0, prev_res_n = 0, prev_cb_ovf = 0;
   UINT prev_beg_rp = 0, prev_barriers = 0, prev_copies = 0;
   ULONGLONG max_frame_qpc = 0;
   UINT spike_cnt = 0;
   UINT draws = 0, fast_draws = 0, dispatches = 0, end_rp = 0, beg_rp = 0, barriers = 0, clears = 0, copies = 0;
   UINT flushes = 0, wait_flushes = 0, desc_alloc = 0, desc_bind = 0, pso_new = 0, shd_n = 0, res_n = 0;
   UINT desc_nondyn = 0, cb_ovf = 0;
   UINT map_n = 0, map_cbr = 0, map_ren = 0, map_img = 0, upd_n = 0, upd_cbr = 0, upd_img = 0;
 } prof;
};

struct ApiLock {
 Device *d;
 explicit ApiLock(Device *dev):d(dev){if(d)EnterCriticalSection(&d->api_lock);}
 ~ApiLock(){if(d)LeaveCriticalSection(&d->api_lock);}
 ApiLock(const ApiLock &)=delete;
 ApiLock &operator=(const ApiLock &)=delete;
};
template<class T, class H> static inline T *object(H h) { return static_cast<T *>(h.pDrvPrivate); }
static inline Device *dev(D3D10DDI_HDEVICE h) { return object<Device>(h); }
static inline Device *dev(DXGI_DDI_HDEVICE h) { return reinterpret_cast<Device *>(h); }
static inline Resource *res(D3D10DDI_HRESOURCE h) { return object<Resource>(h); }
static inline Resource *res(DXGI_DDI_HRESOURCE h) { return reinterpret_cast<Resource *>(h); }
static inline HRESULT device_error(Device *d){return FAILED(d->failure)?d->failure:(FAILED(d->last_error)?d->last_error:E_FAIL);}
void umd_diag(const char *fmt, ...);
static inline ULONGLONG prof_now(){LARGE_INTEGER q;QueryPerformanceCounter(&q);return (ULONGLONG)q.QuadPart;}
void prof_frame_end(Device *,UINT w,UINT h);
void error_at(Device *, HRESULT, const char *, int);
void soft_error_at(Device *, HRESULT, const char *, int);
#define error(d, hr) error_at((d), (hr), __FILE__, __LINE__)
#define soft_error(d, hr) soft_error_at((d), (hr), __FILE__, __LINE__)
bool check_at(Device *, VkResult, const char *, int);
#define check(d, res) check_at((d), (res), __FILE__, __LINE__)
bool flush(Device *,bool = false);
void process_amortized(Device *);
bool ready(Device *,uint64_t);
bool wait_for(Device *,uint64_t,bool);
bool begin(Device *);
void end_pass(Device *);
VkRenderPass render_pass(Device *,const std::array<VkFormat,9> &,UINT,const std::array<VkImageAspectFlags,9> & = {},UINT = 1);
bool begin_pass(Device *,VkRenderPass,std::span<const VkImageView>,const std::array<VkFormat,9> &,UINT,UINT,UINT,UINT = 1,std::span<const VkClearValue> = {},UINT = 1);
void flush_storage_clear(Device *,Storage &);
void clear_pending_add(Device *,Resource *);
void clear_pending_remove(Device *,Resource *);
bool ensure_descriptor_space(Device *,UINT needed);
bool ensure_query_pools(Device *);
VkDescriptorSet alloc_descriptor_set(Device *,VkDescriptorSetLayout,UINT cost = 1);
bool reset_descriptor_pools_at_frame_boundary(Device *);
void pump_desc_pool_resets(Device *,UINT budget = 1);
void barrier_begin(Device *);
void barrier_flush(Device *);
void access(Device *,Storage &,VkPipelineStageFlags,VkAccessFlags,bool = false,UINT = 0,UINT = VK_REMAINING_MIP_LEVELS,UINT = 0,UINT = VK_REMAINING_ARRAY_LAYERS);
inline void access_ro_fast(Device *d,Storage &s,VkPipelineStageFlags stages,VkAccessFlags mask,UINT level=0,UINT levels=VK_REMAINING_MIP_LEVELS,UINT layer=0,UINT layers=VK_REMAINING_ARRAY_LAYERS) {
 constexpr VkAccessFlags writes=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|
   VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT|
   VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT|VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
 if(!s.external && !s.needs_init_clear && !s.pending_clear && d->recording) {
   if(!s.image || (s.initialized && s.subresources.empty())) {
     if(!(s.access&writes) && (s.stages&stages)==stages && (s.access&mask)==mask){s.used=d->next_submit;s.discarded=0;return;}
   } else if(!s.no_sub_ro_fast && (s.sub_ro_uniform || (s.sub_all_init && !s.sub_any_write)) && (s.sub_ro_stages&stages)==stages && (s.sub_ro_access&mask)==mask){s.used=d->next_submit;s.discarded=0;return;}
 }
 access(d,s,stages,mask,false,level,levels,layer,layers);
}
static inline bool planar(DXGI_FORMAT f){return f==DXGI_FORMAT_NV12 || f==DXGI_FORMAT_P010;}
static inline UINT planar_linear_height_align(const Resource *r,bool external) {
 if((r->bind&D3D11_DDI_BIND_DECODER) && !external) {
   /* >4K (如 8K 7680x4320) 按 64 行对齐至 4352，确保线性 OPB Scanline >= 编码高度 4352 不踩 UV 平面 */
   if(r->height>2304u)return 64u;
   UINT aw=(r->width+127u)&~127u;
   if(r->format==DXGI_FORMAT_P010 || (aw&255u)==0)return 32u;
 }
 return 64u;
}
bool is_bc_format(DXGI_FORMAT);
unsigned block_bytes(DXGI_FORMAT);
VkFormat format(DXGI_FORMAT);
unsigned pixel_bytes(DXGI_FORMAT);
VkImageAspectFlags aspects(DXGI_FORMAT);
void fill_clear_color(DXGI_FORMAT,const FLOAT[4],VkClearColorValue &);
bool buffer_create(Device *, Storage &, VkDeviceSize, VkBufferUsageFlags, bool readback = false);
bool buffer_rename(Device *,Resource *);
void cb_ring_detach(Device *,Resource *,bool preserve_data);
void vb_ring_detach(Device *,Resource *,bool preserve_data,bool count_penalty=true);
void storage_destroy(Device *, Storage &);
void buffer_recycle(Device *,Storage &);
void storage_recycle(Device *,Storage &);
bool sync_memory(Device *,Storage &,bool,VkDeviceSize = 0,VkDeviceSize = VK_WHOLE_SIZE);
Storage *upload_space(Device *,VkDeviceSize,VkDeviceSize &);
bool clear_attachment(Device *,View *,const VkClearAttachment &);
bool image_create(Device *, Resource *, uint64_t = 0, unsigned = 0);
bool image_layout(Device *,Resource *,UINT *,UINT *);
void image_upload(Device *,Resource *,UINT,const D3D10_DDI_BOX *,const void *,UINT,UINT,const uint16_t *);
bool view_create(Device *, View *, bool = false, bool = false);
VkImageView view_get_typed(Device *, View *, VkImageViewType, uint64_t &uid_out);
inline VkImageViewType resource_type_to_vk_view(uint8_t rt) {
 switch(rt) {
  case VKD3D_SHADER_RESOURCE_TEXTURE_1D: return VK_IMAGE_VIEW_TYPE_1D;
  case VKD3D_SHADER_RESOURCE_TEXTURE_1DARRAY: return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
  case VKD3D_SHADER_RESOURCE_TEXTURE_2D:
  case VKD3D_SHADER_RESOURCE_TEXTURE_2DMS: return VK_IMAGE_VIEW_TYPE_2D;
  case VKD3D_SHADER_RESOURCE_TEXTURE_2DARRAY:
  case VKD3D_SHADER_RESOURCE_TEXTURE_2DMSARRAY: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  case VKD3D_SHADER_RESOURCE_TEXTURE_3D: return VK_IMAGE_VIEW_TYPE_3D;
  case VKD3D_SHADER_RESOURCE_TEXTURE_CUBE: return VK_IMAGE_VIEW_TYPE_CUBE;
  case VKD3D_SHADER_RESOURCE_TEXTURE_CUBEARRAY: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
  default: return VK_IMAGE_VIEW_TYPE_2D;
 }
}
inline VkImageView dummy_view_for(Device *d, VkImageViewType type, uint64_t &uid_out) {
 UINT idx=1;
 switch(type) {
  case VK_IMAGE_VIEW_TYPE_1D: idx=0;break;
  case VK_IMAGE_VIEW_TYPE_2D: idx=1;break;
  case VK_IMAGE_VIEW_TYPE_3D: idx=2;break;
  case VK_IMAGE_VIEW_TYPE_CUBE: idx=3;break;
  case VK_IMAGE_VIEW_TYPE_1D_ARRAY: idx=4;break;
  case VK_IMAGE_VIEW_TYPE_2D_ARRAY: idx=5;break;
  case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY: idx=6;break;
  default: idx=1;break;
 }
 if(d->dummy_views[idx]){uid_out=d->dummy_view_uids[idx];return d->dummy_views[idx];}
 uid_out=d->dummy_view.img_uid;return d->dummy_view.image;
}
inline VkImageView view_get_typed_fast(Device *d, View *v, VkImageViewType wanted, uint64_t &uid_out) {
 if(!v || !v->image || !v->resource || !v->resource->storage.image)return dummy_view_for(d,wanted,uid_out);
 if(v->exact_image){uid_out=v->exact_uid;return v->exact_image;}
 if(v->image_view_type==wanted){uid_out=v->img_uid;return v->image;}
 if(v->alt_image && v->alt_view_type==wanted){uid_out=v->alt_uid;return v->alt_image;}
 return view_get_typed(d,v,wanted,uid_out);
}
bool planar_exact_view(Device *, View *, VkPipelineStageFlags);
void planar_mirrors_destroy(Device *, Resource *);
void vdec_flush_pending(Device *, Resource *, UINT = ~0u, UINT = 1, bool = false);
bool uav_view_create(Device *, View *);
bool uav_init_counter(Device *, View *, UINT);
void view_destroy(Device *, View *);
View *blit_view(Device *,Resource *,UINT,bool);
void resource_changed(Device *,Resource *);
void view_changed(Device *,View *);
void set_constant_buffers(Device *,UINT,UINT,UINT,const D3D10DDI_HRESOURCE *,const UINT * = nullptr,const UINT * = nullptr);
void set_shader_stage(Device *,UINT,Shader *);
void set_samplers_stage(Device *,UINT,UINT,UINT,const D3D10DDI_HSAMPLER *);
void set_srvs_stage(Device *,UINT,UINT,UINT,const D3D10DDI_HSHADERRESOURCEVIEW *);
bool draw(Device *, UINT, UINT, INT, UINT, UINT, bool);
bool draw_indirect(Device *, Resource *, UINT, bool);
bool draw_auto(Device *);
bool dispatch(Device *, UINT, UINT, UINT);
bool dispatch_indirect(Device *, Resource *, UINT);
inline constexpr float blit_matrices[4][8]={{1,0,0,0,0,1,0,0},{0,1,0,0,-1,0,1,0},{-1,0,1,0,0,-1,1,0},{0,-1,1,0,1,0,0,0}};
HRESULT blit(Device *,View *,const std::array<View *,2> &,Shader *,const float *,UINT,const RECT &);
bool shader_create(Device *, Shader *, const UINT *, const D3D10DDIARG_STAGE_IO_SIGNATURES *, unsigned);
bool shader_create(Device *, Shader *, const UINT *, const D3D11_1DDIARG_STAGE_IO_SIGNATURES *, unsigned);
bool shader_create_so(Device *, Shader *, const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *, const D3D10DDIARG_STAGE_IO_SIGNATURES *);
bool shader_create_so(Device *, Shader *, const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *, const D3D11_1DDIARG_STAGE_IO_SIGNATURES *);
VkShaderModule shader_get_vs_so_module(Device *, Shader *vs, Shader *so_gs);
bool shader_create_tess(Device *, Shader *, const UINT *, const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *, unsigned);
bool shader_create_compute(Device *, Shader *, const UINT *);
void shader_release(Device *,Shader *);
void save_pipeline_cache(Device *, bool async = false);
bool spv_cache_lookup(Device *,const SpvDiskKey &,ShaderData &,std::vector<uint32_t> &,std::vector<uint32_t> &);
void spv_cache_store(Device *,const SpvDiskKey &,const ShaderData &,const void *,size_t,const void *,size_t);
void spv_cache_flush(Device *, bool async = false);
bool initialize(Device *);
void destroy(Device *);
bool capture_present_image(Device *,Resource *);
HRESULT WINAPI open_present_image(void *,void *,A830_IMAGE *);
HRESULT WINAPI query_present_image(void *,A830_IMAGE *);
void WINAPI close_present_image(void *,A830_IMAGE *);
bool predicate_skip(Device *);
void query_cache_batch(Device *, Batch &);
void query_draw_begin(Device *);
void query_draw_end(Device *);
void query_pass_suspend(Device *);

#define DDI(slot,name) std::remove_pointer_t<decltype(D3D10DDI_DEVICEFUNCS::slot)> name;
#define DXGI(slot,name) std::remove_pointer_t<decltype(DXGI_DDI_BASE_FUNCTIONS::slot)> name;
#include "callbacks.inc"
#undef DXGI
#undef DDI
#define DDI(slot,name) std::remove_pointer_t<decltype(D3D11_1DDI_DEVICEFUNCS::slot)> name;
#define DXGI(slot,name)
#include "callbacks.inc"
#undef DXGI
#undef DDI
void APIENTRY RelocateDeviceFuncs(D3D10DDI_HDEVICE,D3DWDDM1_3DDI_DEVICEFUNCS *);
void APIENTRY CheckMultisampleQualityLevels(D3D10DDI_HDEVICE,DXGI_FORMAT,UINT,UINT,UINT *);
HRESULT APIENTRY retrieve_video(D3D10DDI_HDEVICE,UINT32,SIZE_T,void *,SIZE_T,void *);
void d3d11_functions(D3D11_1DDI_DEVICEFUNCS *);
void wddm1_3_functions(D3DWDDM1_3DDI_DEVICEFUNCS *);
namespace VideoDecode {void Clear(Device *,void *,const FLOAT *,const D3D10_DDI_RECT *,UINT);}
HRESULT APIENTRY _ResolveSharedResource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *);
HRESULT APIENTRY _Blt1(DXGI_DDI_ARG_BLT1 *);
HRESULT APIENTRY _OfferResources(DXGI_DDI_ARG_OFFERRESOURCES *);
HRESULT APIENTRY _ReclaimResources(DXGI_DDI_ARG_RECLAIMRESOURCES *);
HRESULT APIENTRY _GetMultiplaneOverlayCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *);
HRESULT APIENTRY _GetMultiplaneOverlayGroupCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYGROUPCAPS *);
HRESULT APIENTRY _PresentMultiplaneOverlay(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *);
HRESULT APIENTRY _Present1(DXGI_DDI_ARG_PRESENT1 *);
HRESULT APIENTRY _CheckPresentDurationSupport(DXGI_DDI_ARG_CHECKPRESENTDURATIONSUPPORT *);
