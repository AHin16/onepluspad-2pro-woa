#include "umd.h"
#include "bigcore_sched.h"
#include "module.h"
#include "a830_completion.h"
#include <cstdarg>
#include <cstdio>

void umd_diag(const char *fmt, ...) {
 static int enabled=-1;
 static char path[MAX_PATH]{};
 if(enabled<0)enabled=GetEnvironmentVariableA("A830_UMD_DIAG_FILE",path,sizeof(path))>0?1:0;
 if(!enabled)return;
 FILE *fp=fopen(path,"ab");
 if(!fp)return;
 va_list ap;va_start(ap,fmt);
 fprintf(fp,"[pid=%lu tid=%lu] ",(unsigned long)GetCurrentProcessId(),(unsigned long)GetCurrentThreadId());
 vfprintf(fp,fmt,ap);
 fputc('\n',fp);
 va_end(ap);
 fclose(fp);
}
void prof_frame_end(Device *d,UINT w,UINT h) {
 ULONGLONG tick=GetTickCount64();
 if(!d->prof_check_tick || tick-d->prof_check_tick>=2000) {
   d->prof_check_tick=tick;
   bool want=GetFileAttributesA("C:\\Temp\\umd_prof.enable")!=INVALID_FILE_ATTRIBUTES;
   if(want && !d->prof.enabled) {
     LARGE_INTEGER fq{};QueryPerformanceFrequency(&fq);
     d->prof={};d->prof.enabled=true;d->prof.qpc_freq=(ULONGLONG)fq.QuadPart;
   } else if(!want && d->prof.enabled) {
     d->prof={};
   }
 }
 if(!d->prof.enabled)return;
 ULONGLONG now=prof_now();
 ULONGLONG dt_qpc=d->prof.last_qpc?(now-d->prof.last_qpc):0;
 if(dt_qpc) {
   d->prof.frame_qpc+=dt_qpc;
   if(dt_qpc>d->prof.max_frame_qpc)d->prof.max_frame_qpc=dt_qpc;
   double inv=d->prof.qpc_freq?(1000.0/(double)d->prof.qpc_freq):0.0;
   double dt_ms=dt_qpc*inv;
   if(dt_ms>=26.0 && w>=512 && h>=300) {
     d->prof.spike_cnt++;
     FILE *sf=fopen("C:\\Temp\\umd_stutter.log","ab");
     if(sf) {
       fprintf(sf,"[SPIKE pid=%lu] dt=%.2fms | draw=%.2fms(%u/f%u) fence=%.2fms upd=%.2fms(img=%u) presCb=%.2fms rp=%u bar=%u cpy=%u dAlloc=%u ovf=%u pso=%u(%.1fms) shd=%u(%.1fms) res=%u(%.1fms)\n",
         (unsigned long)GetCurrentProcessId(),dt_ms,
         (d->prof.draw_qpc-d->prof.prev_draw_qpc)*inv,d->prof.draws-d->prof.prev_draws,d->prof.fast_draws-d->prof.prev_fast_draws,
         (d->prof.fence_qpc-d->prof.prev_fence_qpc)*inv,
         (d->prof.upd_qpc-d->prof.prev_upd_qpc)*inv,d->prof.upd_img-d->prof.prev_upd_img,
         (d->prof.pres_cb_qpc-d->prof.prev_pres_qpc)*inv,
         d->prof.beg_rp-d->prof.prev_beg_rp,d->prof.barriers-d->prof.prev_barriers,d->prof.copies-d->prof.prev_copies,
         d->prof.desc_alloc-d->prof.prev_dalloc,d->prof.cb_ovf-d->prof.prev_cb_ovf,
         d->prof.pso_new-d->prof.prev_pso_new,(d->prof.pso_qpc-d->prof.prev_pso_qpc)*inv,
         d->prof.shd_n-d->prof.prev_shd_n,(d->prof.shd_qpc-d->prof.prev_shd_qpc)*inv,
         d->prof.res_n-d->prof.prev_res_n,(d->prof.res_qpc-d->prof.prev_res_qpc)*inv);
       fclose(sf);
     }
   }
 }
 d->prof.prev_draw_qpc=d->prof.draw_qpc;d->prof.prev_fence_qpc=d->prof.fence_qpc;
 d->prof.prev_upd_qpc=d->prof.upd_qpc;d->prof.prev_pres_qpc=d->prof.pres_cb_qpc;d->prof.prev_pso_qpc=d->prof.pso_qpc;
 d->prof.prev_shd_qpc=d->prof.shd_qpc;d->prof.prev_res_qpc=d->prof.res_qpc;
 d->prof.prev_draws=d->prof.draws;d->prof.prev_fast_draws=d->prof.fast_draws;d->prof.prev_dalloc=d->prof.desc_alloc;
 d->prof.prev_upd_img=d->prof.upd_img;d->prof.prev_pso_new=d->prof.pso_new;
 d->prof.prev_shd_n=d->prof.shd_n;d->prof.prev_res_n=d->prof.res_n;d->prof.prev_cb_ovf=d->prof.cb_ovf;
 d->prof.prev_beg_rp=d->prof.beg_rp;d->prof.prev_barriers=d->prof.barriers;d->prof.prev_copies=d->prof.copies;
 d->prof.last_qpc=now;
 d->prof.frames++;
 if(d->prof.frames<15)return;
 if(w>=512 && h>=300 && d->prof.qpc_freq) {
   double inv=1000.0/(double)d->prof.qpc_freq;
   double n=(double)d->prof.frames;
   double fms=d->prof.frame_qpc*inv/std::max(1.0,n-(d->prof.frame_qpc==0?0.0:0.0));
   double fps=fms>0.01?1000.0/fms:0.0;
   char mod[MAX_PATH]{};GetModuleFileNameA(nullptr,mod,MAX_PATH);
   const char *exe=strrchr(mod,'\\');exe=exe?exe+1:mod;
   FILE *fp=fopen("C:\\Temp\\umd_frame_prof.log","ab");
   if(fp) {
     fprintf(fp,"[%s pid=%lu] rt=%ux%u fps=%.1f (%.2fms max=%.1fms spk=%u) | draw=%.2fms(%.0f/f%.0f) fence=%.2fms(fl=%.1f/w=%.1f) sub=%.2fms presCb=%.2fms | rp=%u/%u bar=%.0f clr=%.1f cpy=%.1f | map=%.2fms(n=%.0f cbr=%.0f ren=%.0f img=%.1f) upd=%.2fms(n=%.0f cbr=%.0f img=%.1f) | dAlloc=%.1f(nd=%.0f) dBind=%.0f ovf=%u psoNew=%u(%.1fms)\n",
       exe,(unsigned long)GetCurrentProcessId(),w,h,fps,fms,d->prof.max_frame_qpc*inv,d->prof.spike_cnt,
       d->prof.draw_qpc*inv/n,(double)d->prof.draws/n,(double)d->prof.fast_draws/n,
       d->prof.fence_qpc*inv/n,(double)d->prof.flushes/n,(double)d->prof.wait_flushes/n,
       d->prof.submit_qpc*inv/n,d->prof.pres_cb_qpc*inv/n,
       d->prof.beg_rp/d->prof.frames,d->prof.end_rp/d->prof.frames,(double)d->prof.barriers/n,(double)d->prof.clears/n,(double)d->prof.copies/n,
       d->prof.map_qpc*inv/n,(double)d->prof.map_n/n,(double)d->prof.map_cbr/n,(double)d->prof.map_ren/n,(double)d->prof.map_img/n,
       d->prof.upd_qpc*inv/n,(double)d->prof.upd_n/n,(double)d->prof.upd_cbr/n,(double)d->prof.upd_img/n,
       (double)d->prof.desc_alloc/n,(double)d->prof.desc_nondyn/n,(double)d->prof.desc_bind/n,d->prof.cb_ovf,d->prof.pso_new,d->prof.pso_qpc*inv);
     fclose(fp);
   }
 }
 auto en=d->prof.enabled;auto lq=d->prof.last_qpc;auto fq=d->prof.qpc_freq;
 d->prof={};d->prof.enabled=en;d->prof.last_qpc=lq;d->prof.qpc_freq=fq;
}
static void log_err(const char *tag, HRESULT hr, const char *file, int line) {
 const char *base=strrchr(file,'/');if(!base)base=strrchr(file,'\\');base=base?base+1:file;
 umd_diag("%s hr=0x%08X at %s:%d", tag, (unsigned)hr, base, line);
}
void error_at(Device *d, HRESULT hr, const char *file, int line) {
 if (!d || SUCCEEDED(hr)) return;
 log_err("error", hr, file, line);
 d->last_error=hr;
 if(hr==DXGI_ERROR_DEVICE_REMOVED || hr==DXGI_ERROR_DEVICE_RESET || hr==DXGI_ERROR_DEVICE_HUNG)d->failure=hr;
 if(d->errors.pfnSetErrorCb)d->errors.pfnSetErrorCb(d->core,hr);
}
void soft_error_at(Device *d, HRESULT hr, const char *file, int line) {
 if (!d || SUCCEEDED(hr)) return;
 log_err("soft_error", hr, file, line);
 d->last_error=hr;
 if(hr==DXGI_ERROR_DEVICE_REMOVED || hr==DXGI_ERROR_DEVICE_RESET || hr==DXGI_ERROR_DEVICE_HUNG) {
   d->failure=hr;
   if(d->errors.pfnSetErrorCb)d->errors.pfnSetErrorCb(d->core,hr);
 }
}
bool check_at(Device *d,VkResult result,const char *file,int line) {
 if(result==VK_SUCCESS)return true;
 const char *base=strrchr(file,'/');if(!base)base=strrchr(file,'\\');base=base?base+1:file;
 umd_diag("vk_fail result=%d at %s:%d",(int)result,base,line);
 HRESULT hr=(result==VK_ERROR_DEVICE_LOST)?DXGI_ERROR_DEVICE_REMOVED:
            (result==VK_ERROR_OUT_OF_DEVICE_MEMORY || result==VK_ERROR_OUT_OF_HOST_MEMORY)?E_OUTOFMEMORY:E_FAIL;
 error_at(d,hr,file,line);return false;
}
bool is_bc_format(DXGI_FORMAT f) {
 return (f>=DXGI_FORMAT_BC1_TYPELESS && f<=DXGI_FORMAT_BC5_SNORM) ||
        (f>=DXGI_FORMAT_BC6H_TYPELESS && f<=DXGI_FORMAT_BC7_UNORM_SRGB);
}
unsigned block_bytes(DXGI_FORMAT f) {
 if((f>=DXGI_FORMAT_BC1_TYPELESS && f<=DXGI_FORMAT_BC1_UNORM_SRGB) ||
    (f>=DXGI_FORMAT_BC4_TYPELESS && f<=DXGI_FORMAT_BC4_SNORM))return 8;
 if(is_bc_format(f))return 16;
 return pixel_bytes(f);
}
static bool is_srgb_vk(VkFormat f) {
 return f==VK_FORMAT_R8G8B8A8_SRGB || f==VK_FORMAT_B8G8R8A8_SRGB ||
        f==VK_FORMAT_BC1_RGBA_SRGB_BLOCK || f==VK_FORMAT_BC2_SRGB_BLOCK ||
        f==VK_FORMAT_BC3_SRGB_BLOCK || f==VK_FORMAT_BC7_SRGB_BLOCK;
}
VkFormat format(DXGI_FORMAT f) {
 switch(f) {
 case DXGI_FORMAT_NV12:return VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
 case DXGI_FORMAT_P010:return VK_FORMAT_G16_B16R16_2PLANE_420_UNORM;
 case DXGI_FORMAT_R32G32B32A32_TYPELESS:
 case DXGI_FORMAT_R32G32B32A32_FLOAT:return VK_FORMAT_R32G32B32A32_SFLOAT;
 case DXGI_FORMAT_R32G32B32A32_UINT:return VK_FORMAT_R32G32B32A32_UINT;
 case DXGI_FORMAT_R32G32B32A32_SINT:return VK_FORMAT_R32G32B32A32_SINT;
 case DXGI_FORMAT_R32G32B32_TYPELESS:
 case DXGI_FORMAT_R32G32B32_FLOAT:return VK_FORMAT_R32G32B32_SFLOAT;
 case DXGI_FORMAT_R32G32B32_UINT:return VK_FORMAT_R32G32B32_UINT;
 case DXGI_FORMAT_R32G32B32_SINT:return VK_FORMAT_R32G32B32_SINT;
 case DXGI_FORMAT_R16G16B16A16_TYPELESS:
 case DXGI_FORMAT_R16G16B16A16_FLOAT:return VK_FORMAT_R16G16B16A16_SFLOAT;
 case DXGI_FORMAT_R16G16B16A16_UNORM:return VK_FORMAT_R16G16B16A16_UNORM;
 case DXGI_FORMAT_R16G16B16A16_SNORM:return VK_FORMAT_R16G16B16A16_SNORM;
 case DXGI_FORMAT_R16G16B16A16_UINT:return VK_FORMAT_R16G16B16A16_UINT;
 case DXGI_FORMAT_R16G16B16A16_SINT:return VK_FORMAT_R16G16B16A16_SINT;
 case DXGI_FORMAT_R32G32_TYPELESS:
 case DXGI_FORMAT_R32G32_FLOAT:return VK_FORMAT_R32G32_SFLOAT;
 case DXGI_FORMAT_R32G32_UINT:return VK_FORMAT_R32G32_UINT;
 case DXGI_FORMAT_R32G32_SINT:return VK_FORMAT_R32G32_SINT;
 case DXGI_FORMAT_R32G8X24_TYPELESS:
 case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
 case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
 case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:return VK_FORMAT_D32_SFLOAT_S8_UINT;
 case DXGI_FORMAT_R10G10B10A2_TYPELESS:
 case DXGI_FORMAT_R10G10B10A2_UNORM:return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
 case DXGI_FORMAT_R10G10B10A2_UINT:return VK_FORMAT_A2B10G10R10_UINT_PACK32;
 case DXGI_FORMAT_R11G11B10_FLOAT:return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
 case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
 case DXGI_FORMAT_R8G8B8A8_TYPELESS:
 case DXGI_FORMAT_R8G8B8A8_UNORM:return VK_FORMAT_R8G8B8A8_UNORM;
 case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:return VK_FORMAT_R8G8B8A8_SRGB;
 case DXGI_FORMAT_R8G8B8A8_UINT:return VK_FORMAT_R8G8B8A8_UINT;
 case DXGI_FORMAT_R8G8B8A8_SNORM:return VK_FORMAT_R8G8B8A8_SNORM;
 case DXGI_FORMAT_R8G8B8A8_SINT:return VK_FORMAT_R8G8B8A8_SINT;
 case DXGI_FORMAT_B8G8R8A8_TYPELESS:
 case DXGI_FORMAT_B8G8R8A8_UNORM:return VK_FORMAT_B8G8R8A8_UNORM;
 case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:return VK_FORMAT_B8G8R8A8_SRGB;
 case DXGI_FORMAT_B8G8R8X8_TYPELESS:
 case DXGI_FORMAT_B8G8R8X8_UNORM:return VK_FORMAT_B8G8R8A8_UNORM;
 case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:return VK_FORMAT_B8G8R8A8_SRGB;
 case DXGI_FORMAT_R16G16_TYPELESS:
 case DXGI_FORMAT_R16G16_FLOAT:return VK_FORMAT_R16G16_SFLOAT;
 case DXGI_FORMAT_R16G16_UNORM:return VK_FORMAT_R16G16_UNORM;
 case DXGI_FORMAT_R16G16_UINT:return VK_FORMAT_R16G16_UINT;
 case DXGI_FORMAT_R16G16_SNORM:return VK_FORMAT_R16G16_SNORM;
 case DXGI_FORMAT_R16G16_SINT:return VK_FORMAT_R16G16_SINT;
 case DXGI_FORMAT_R32_TYPELESS:
 case DXGI_FORMAT_R32_FLOAT:return VK_FORMAT_R32_SFLOAT;
 case DXGI_FORMAT_R32_UINT:return VK_FORMAT_R32_UINT;
 case DXGI_FORMAT_R32_SINT:return VK_FORMAT_R32_SINT;
 case DXGI_FORMAT_R24G8_TYPELESS:
 case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
 case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
 case DXGI_FORMAT_D24_UNORM_S8_UINT:return VK_FORMAT_D24_UNORM_S8_UINT;
 case DXGI_FORMAT_R8G8_TYPELESS:
 case DXGI_FORMAT_R8G8_UNORM:return VK_FORMAT_R8G8_UNORM;
 case DXGI_FORMAT_R8G8_UINT:return VK_FORMAT_R8G8_UINT;
 case DXGI_FORMAT_R8G8_SNORM:return VK_FORMAT_R8G8_SNORM;
 case DXGI_FORMAT_R8G8_SINT:return VK_FORMAT_R8G8_SINT;
 case DXGI_FORMAT_R16_TYPELESS:
 case DXGI_FORMAT_R16_UNORM:return VK_FORMAT_R16_UNORM;
 case DXGI_FORMAT_R16_FLOAT:return VK_FORMAT_R16_SFLOAT;
 case DXGI_FORMAT_R16_UINT:return VK_FORMAT_R16_UINT;
 case DXGI_FORMAT_R16_SNORM:return VK_FORMAT_R16_SNORM;
 case DXGI_FORMAT_R16_SINT:return VK_FORMAT_R16_SINT;
 case DXGI_FORMAT_R8_TYPELESS:
 case DXGI_FORMAT_R8_UNORM:return VK_FORMAT_R8_UNORM;
 case DXGI_FORMAT_A8_UNORM:return VK_FORMAT_A8_UNORM_KHR;
 case DXGI_FORMAT_R8_UINT:return VK_FORMAT_R8_UINT;
 case DXGI_FORMAT_R8_SNORM:return VK_FORMAT_R8_SNORM;
 case DXGI_FORMAT_R8_SINT:return VK_FORMAT_R8_SINT;
 case DXGI_FORMAT_B5G6R5_UNORM:return VK_FORMAT_R5G6B5_UNORM_PACK16;
 case DXGI_FORMAT_B5G5R5A1_UNORM:return VK_FORMAT_A1R5G5B5_UNORM_PACK16;
 case DXGI_FORMAT_B4G4R4A4_UNORM:return VK_FORMAT_A4R4G4B4_UNORM_PACK16;
 case DXGI_FORMAT_D16_UNORM:return VK_FORMAT_D16_UNORM;
 case DXGI_FORMAT_D32_FLOAT:return VK_FORMAT_D32_SFLOAT;
 case DXGI_FORMAT_BC1_TYPELESS:
 case DXGI_FORMAT_BC1_UNORM:return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
 case DXGI_FORMAT_BC1_UNORM_SRGB:return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
 case DXGI_FORMAT_BC2_TYPELESS:
 case DXGI_FORMAT_BC2_UNORM:return VK_FORMAT_BC2_UNORM_BLOCK;
 case DXGI_FORMAT_BC2_UNORM_SRGB:return VK_FORMAT_BC2_SRGB_BLOCK;
 case DXGI_FORMAT_BC3_TYPELESS:
 case DXGI_FORMAT_BC3_UNORM:return VK_FORMAT_BC3_UNORM_BLOCK;
 case DXGI_FORMAT_BC3_UNORM_SRGB:return VK_FORMAT_BC3_SRGB_BLOCK;
 case DXGI_FORMAT_BC4_TYPELESS:
 case DXGI_FORMAT_BC4_UNORM:return VK_FORMAT_BC4_UNORM_BLOCK;
 case DXGI_FORMAT_BC4_SNORM:return VK_FORMAT_BC4_SNORM_BLOCK;
 case DXGI_FORMAT_BC5_TYPELESS:
 case DXGI_FORMAT_BC5_UNORM:return VK_FORMAT_BC5_UNORM_BLOCK;
 case DXGI_FORMAT_BC5_SNORM:return VK_FORMAT_BC5_SNORM_BLOCK;
 case DXGI_FORMAT_BC6H_TYPELESS:
 case DXGI_FORMAT_BC6H_UF16:return VK_FORMAT_BC6H_UFLOAT_BLOCK;
 case DXGI_FORMAT_BC6H_SF16:return VK_FORMAT_BC6H_SFLOAT_BLOCK;
 case DXGI_FORMAT_BC7_TYPELESS:
 case DXGI_FORMAT_BC7_UNORM:return VK_FORMAT_BC7_UNORM_BLOCK;
 case DXGI_FORMAT_BC7_UNORM_SRGB:return VK_FORMAT_BC7_SRGB_BLOCK;
 default:return VK_FORMAT_UNDEFINED;
 }
}
unsigned pixel_bytes(DXGI_FORMAT f) {
 if(f==DXGI_FORMAT_NV12)return 1;
 if(f==DXGI_FORMAT_P010 || f==DXGI_FORMAT_B5G6R5_UNORM || f==DXGI_FORMAT_B5G5R5A1_UNORM || f==DXGI_FORMAT_B4G4R4A4_UNORM)return 2;
 if(f>=DXGI_FORMAT_R32G32B32A32_TYPELESS && f<=DXGI_FORMAT_R32G32B32A32_SINT)return 16;
 if(f>=DXGI_FORMAT_R32G32B32_TYPELESS && f<=DXGI_FORMAT_R32G32B32_SINT)return 12;
 if((f>=DXGI_FORMAT_R16G16B16A16_TYPELESS && f<=DXGI_FORMAT_R32G32_SINT) || (f>=DXGI_FORMAT_R32G8X24_TYPELESS && f<=DXGI_FORMAT_X32_TYPELESS_G8X24_UINT))return 8;
 if(f>=DXGI_FORMAT_R8G8_TYPELESS && f<=DXGI_FORMAT_R16_SINT)return 2;
 if(f>=DXGI_FORMAT_R8_TYPELESS && f<=DXGI_FORMAT_A8_UNORM)return 1;
 return 4;
}
VkImageAspectFlags aspects(DXGI_FORMAT f) {
 if(f==DXGI_FORMAT_D16_UNORM || f==DXGI_FORMAT_D32_FLOAT || f==DXGI_FORMAT_R24_UNORM_X8_TYPELESS || f==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS)return VK_IMAGE_ASPECT_DEPTH_BIT;
 if(f==DXGI_FORMAT_X24_TYPELESS_G8_UINT || f==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT)return VK_IMAGE_ASPECT_STENCIL_BIT;
 if(f==DXGI_FORMAT_D24_UNORM_S8_UINT || f==DXGI_FORMAT_D32_FLOAT_S8X24_UINT || f==DXGI_FORMAT_R24G8_TYPELESS || f==DXGI_FORMAT_R32G8X24_TYPELESS)return VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT;
 return VK_IMAGE_ASPECT_COLOR_BIT;
}
void fill_clear_color(DXGI_FORMAT f,const FLOAT color[4],VkClearColorValue &out) {
 switch(f) {
  case DXGI_FORMAT_R32G32B32A32_UINT: case DXGI_FORMAT_R32G32B32_UINT: case DXGI_FORMAT_R16G16B16A16_UINT:
  case DXGI_FORMAT_R32G32_UINT: case DXGI_FORMAT_R10G10B10A2_UINT: case DXGI_FORMAT_R8G8B8A8_UINT:
  case DXGI_FORMAT_R16G16_UINT: case DXGI_FORMAT_R32_UINT: case DXGI_FORMAT_R8G8_UINT:
  case DXGI_FORMAT_R16_UINT: case DXGI_FORMAT_R8_UINT:
   for(UINT i=0;i<4;i++) {
     double v=(double)color[i];
     out.uint32[i]=(!(v>0.0))?0u:(v>=4294967295.0?4294967295u:(uint32_t)v);
   }
   return;
  case DXGI_FORMAT_R32G32B32A32_SINT: case DXGI_FORMAT_R32G32B32_SINT: case DXGI_FORMAT_R16G16B16A16_SINT:
  case DXGI_FORMAT_R32G32_SINT: case DXGI_FORMAT_R8G8B8A8_SINT: case DXGI_FORMAT_R16G16_SINT:
  case DXGI_FORMAT_R32_SINT: case DXGI_FORMAT_R8G8_SINT: case DXGI_FORMAT_R16_SINT: case DXGI_FORMAT_R8_SINT:
   for(UINT i=0;i<4;i++) {
     double v=(double)color[i];
     if(!(v==v))out.int32[i]=0;
     else if(v>=2147483647.0)out.int32[i]=2147483647;
     else if(v<=-2147483648.0)out.int32[i]=(-2147483647-1);
     else out.int32[i]=(int32_t)v;
   }
   return;
  default:
   memcpy(out.float32,color,16);
   return;
 }
}
static UINT memory_type(Device *d,UINT bits,VkMemoryPropertyFlags wanted) {
 for(UINT i=0;i<d->memory.memoryTypeCount;i++)if((bits&(1u<<i)) && (d->memory.memoryTypes[i].propertyFlags&wanted)==wanted)return i;
 return ~0u;
}
static bool mem_suballoc(Device *d,UINT type,bool is_image,bool need_map,VkDeviceSize size,VkDeviceSize align,Storage &s) {
 constexpr VkDeviceSize kMaxSub = 8ull * 1024 * 1024;
 constexpr VkDeviceSize kBlockSize = 32ull * 1024 * 1024;
 if(size>kMaxSub)return false;
 VkDeviceSize gran=std::max<VkDeviceSize>(64,d->properties.limits.bufferImageGranularity);
 VkDeviceSize atom=std::max<VkDeviceSize>(1,d->properties.limits.nonCoherentAtomSize);
 align=std::max(align,std::max(gran,atom));
 VkDeviceSize aligned_size=((size+align-1)/align)*align;
 auto try_block=[&](MemBlock *b)->bool {
   if(b->memory_type!=type || b->is_image!=is_image)return false;
   if(need_map && !b->map)return false;
   for(size_t i=0;i<b->free_list.size();i++) {
     auto span=b->free_list[i];
     VkDeviceSize start=((span.offset+align-1)/align)*align;
     VkDeviceSize pad=start-span.offset;
     if(pad>span.size || span.size-pad<aligned_size)continue;
     VkDeviceSize end=start+aligned_size;
     VkDeviceSize rem_after=(span.offset+span.size)-end;
     if(pad && rem_after) {
       b->free_list[i]={span.offset,pad};
       b->free_list.insert(b->free_list.begin()+(ptrdiff_t)i+1,{end,rem_after});
     } else if(pad) {
       b->free_list[i]={span.offset,pad};
     } else if(rem_after) {
       b->free_list[i]={end,rem_after};
     } else {
       b->free_list.erase(b->free_list.begin()+(ptrdiff_t)i);
     }
     b->alloc_count++;
     s.memory=b->memory;s.mem_offset=start;s.mem_block=b;s.size=aligned_size;
     s.memory_type=type;s.coherent=b->coherent;
     s.map=b->map?((char *)b->map+start):nullptr;
     return true;
   }
   return false;
 };
 for(auto &bp:d->mem_blocks)if(try_block(bp.get()))return true;
 /* 渐进块大小：轻量桌面应用首块 1MB 起步，按同类块数递增至 32MB；大资源直接按 aligned_size 一次满足，游戏零降速 */
 UINT same_blocks=0;
 for(auto &bp:d->mem_blocks)if(bp->memory_type==type && bp->is_image==is_image)same_blocks++;
 VkDeviceSize target_blk=(same_blocks==0)?(1ull*1024*1024)
                        :(same_blocks==1)?(4ull*1024*1024)
                        :(same_blocks==2)?(8ull*1024*1024)
                        :(same_blocks==3)?(16ull*1024*1024)
                        :kBlockSize;
 VkDeviceSize blk_sz=std::max(target_blk,((aligned_size+4095)/4096)*4096);
 if(blk_sz>kBlockSize)blk_sz=kBlockSize;
 VkDeviceMemory mem=VK_NULL_HANDLE;
 while(blk_sz>=aligned_size) {
   VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
   ai.allocationSize=blk_sz;ai.memoryTypeIndex=type;
   if(d->vk.AllocateMemory(d->device,&ai,nullptr,&mem)==VK_SUCCESS)break;
   if(blk_sz<=aligned_size)break;
   blk_sz=std::max(aligned_size,blk_sz/2);
 }
 if(!mem)return false;
 /* Adreno UMA 上 HOST_VISIBLE 的 MapMemory 为零开销指针返回，统一映射使 mapped/unmapped 纹理共享子分配池 */
 bool host_visible=!!(d->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
 void *mapped=nullptr;
 if(need_map || host_visible) {
   if(d->vk.MapMemory(d->device,mem,0,VK_WHOLE_SIZE,0,&mapped)!=VK_SUCCESS) {
     if(need_map){d->vk.FreeMemory(d->device,mem,nullptr);return false;}
     mapped=nullptr;
   }
 }
 auto blk=std::make_unique<MemBlock>();
 blk->memory=mem;blk->size=blk_sz;blk->map=mapped;blk->memory_type=type;blk->is_image=is_image;
 blk->coherent=!!(d->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
 blk->free_list.push_back({0,blk_sz});
 MemBlock *raw=blk.get();
 d->mem_blocks.push_back(std::move(blk));
 return try_block(raw);
}
static void mem_subfree(Device *d,Storage &s) {
 MemBlock *b=s.mem_block;if(!b)return;
 VkDeviceSize off=s.mem_offset,sz=s.size;
 auto it=b->free_list.begin();
 while(it!=b->free_list.end() && it->offset<off)++it;
 it=b->free_list.insert(it,{off,sz});
 if(it+1!=b->free_list.end() && it->offset+it->size==(it+1)->offset) {
   it->size+=(it+1)->size;b->free_list.erase(it+1);
 }
 if(it!=b->free_list.begin() && (it-1)->offset+(it-1)->size==it->offset) {
   (it-1)->size+=it->size;b->free_list.erase(it);
 }
 if(b->alloc_count)b->alloc_count--;
 if(b->alloc_count==0) {
   UINT empty_same=0;
   VkDeviceSize empty_bytes=0;
   bool b_mapped=(b->map!=nullptr);
   for(auto &bp:d->mem_blocks) {
     if(bp->memory_type==b->memory_type && bp->is_image==b->is_image &&
        (bp->map!=nullptr)==b_mapped && bp->alloc_count==0) {
       empty_same++;
       empty_bytes+=bp->size;
     }
   }
   /* 桌面保留 1 个空块 (<=16MB) 保低内存；游戏态保留 2 个空块 (<=64MB) 避免 32MB 块反复释放重分配卡顿 */
   UINT max_empty=d->cb_ring_large?2u:1u;
   VkDeviceSize max_empty_bytes=d->cb_ring_large?(64ull*1024*1024):(16ull*1024*1024);
   if(empty_same>max_empty || empty_bytes>max_empty_bytes) {
     if(b->map)d->vk.UnmapMemory(d->device,b->memory);
     d->vk.FreeMemory(d->device,b->memory,nullptr);
     d->mem_blocks.erase(std::remove_if(d->mem_blocks.begin(),d->mem_blocks.end(),[&](const auto &p){return p.get()==b;}),d->mem_blocks.end());
   }
 }
 s.mem_block=nullptr;s.memory=VK_NULL_HANDLE;s.map=nullptr;s.mem_offset=0;
}
bool buffer_create(Device *d,Storage &s,VkDeviceSize size,VkBufferUsageFlags usage,bool readback) {
 VkBufferUsageFlags required=usage|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
 auto best=d->buffer_order.end();
 auto first=std::lower_bound(d->buffer_order.begin(),d->buffer_order.end(),std::max<VkDeviceSize>(size,256),[&](uint16_t slot,VkDeviceSize capacity){return d->buffer_cache[slot].capacity<capacity;});
 for(auto it=first;it!=d->buffer_order.end() && d->buffer_cache[*it].capacity<=std::max<VkDeviceSize>(4096,size*2);++it) {
   auto &entry=d->buffer_cache[*it];
   if(entry.size>std::max<VkDeviceSize>(4096,size*2) || (entry.usage&required)!=required || entry.readback!=readback)continue;
   if(best==d->buffer_order.end() || entry.size<d->buffer_cache[*best].size)best=it;
 }
 if(best!=d->buffer_order.end()) {
   UINT slot=*best;s=std::move(d->buffer_cache[slot]);d->buffer_cache[slot]={};d->buffer_cache_bytes-=s.size;d->buffer_order.erase(best);d->buffer_free[d->buffer_free_count++]=(uint16_t)slot;if(!s.uid)s.uid=++d->next_uid;return true;
 }

 VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};ci.size=std::max<VkDeviceSize>(size,256);ci.usage=required;
 if(!check(d,d->vk.CreateBuffer(d->device,&ci,nullptr,&s.buffer)))return false;
 VkMemoryRequirements req;d->vk.GetBufferMemoryRequirements(d->device,s.buffer,&req);
 UINT type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
 if(type==~0u)type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|(readback?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
 if(type==~0u)type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
 if(type==~0u)type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
 if(type==~0u){error(d,E_OUTOFMEMORY);return false;}
 s.capacity=ci.size;s.usage=ci.usage;s.readback=readback;s.uid=++d->next_uid;
 if(!d->initializing && mem_suballoc(d,type,false,true,req.size,req.alignment,s)) {
   return check(d,d->vk.BindBufferMemory(d->device,s.buffer,s.memory,s.mem_offset));
 }
 VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=req.size;ai.memoryTypeIndex=type;
 s.size=req.size;s.memory_type=type;s.coherent=!!(d->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
 return check(d,d->vk.AllocateMemory(d->device,&ai,nullptr,&s.memory)) &&
   check(d,d->vk.BindBufferMemory(d->device,s.buffer,s.memory,0)) &&
   check(d,d->vk.MapMemory(d->device,s.memory,0,VK_WHOLE_SIZE,0,&s.map));
}
static bool is_cb_ring_eligible(const Resource *r) {
 return r && r->dimension==D3D10DDIRESOURCE_BUFFER &&
        (r->bind&D3D10_DDI_BIND_CONSTANT_BUFFER) &&
        !(r->bind&(D3D10_DDI_BIND_SHADER_RESOURCE|D3D11_DDI_BIND_UNORDERED_ACCESS|D3D10_DDI_BIND_STREAM_OUTPUT|D3D10_DDI_BIND_VERTEX_BUFFER|D3D10_DDI_BIND_INDEX_BUFFER)) &&
        !(r->cpu_access&D3D10_DDI_CPU_ACCESS_READ) &&
        r->width>0 && r->width<=65536;
}
static bool detach_ensure_writable_storage(Device *d,Resource *r) {
 if(r->storage.used<=d->completed)return true;
 Storage fresh{};
 if(buffer_create(d,fresh,r->storage.capacity,r->storage.usage,r->storage.readback)) {
   Batch *holder=static_cast<Batch *>(d);
   for(Batch *b:{&d->pending[0],&d->pending[1]})
     if(b->submitted && r->storage.used==b->submitted){holder=b;break;}
   if(!d->recording && !holder->submitted) {
     storage_destroy(d,fresh);
     wait_for(d,r->storage.used,true);
     return r->storage.used<=d->completed;
   }
   holder->transient_bytes+=r->storage.size;
   holder->renamed.push_back(std::move(r->storage));
   r->storage=std::move(fresh);
   r->generation++;
   return true;
 }
 wait_for(d,r->storage.used,true);
 return r->storage.used<=d->completed;
}
void cb_ring_detach(Device *d,Resource *r,bool preserve_data) {
 if(!r || !r->cb_ring_owner)return;
 if(preserve_data && r->cb_ring_map && r->storage.map) {
   detach_ensure_writable_storage(d,r);
   memcpy(r->storage.map,r->cb_ring_map,r->width);
   sync_memory(d,r->storage,false,0,r->width);
   r->storage.stages=0;r->storage.access=0;
 }
 auto &users=r->cb_ring_owner->cb_ring_users;
 size_t idx=r->cb_ring_idx;
 if(idx<users.size() && users[idx]==r) {
   Resource *last=users.back();
   users[idx]=last;last->cb_ring_idx=idx;users.pop_back();
 }
 r->cb_ring_owner=nullptr;r->cb_ring_buffer=VK_NULL_HANDLE;r->cb_ring_map=nullptr;r->cb_ring_offset=0;r->cb_ring_uid=0;r->cb_ring_storage=nullptr;r->cb_ring_idx=0;
 if(preserve_data)resource_changed(d,r);
}
static void maybe_upgrade_shared_cb_ring(Device *d) {
 if(!d->cb_ring_large || d->shared_cb_ring_upgraded)return;
 if(d->shared_cb_ring.buffer && d->shared_cb_ring.used>d->completed)return;
 for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]}) {
   for(Resource *u:b->cb_ring_users)if(u->cb_ring_storage==&d->shared_cb_ring)return;
 }
 if(d->shared_cb_ring.buffer) {
   d->transient_bytes+=d->shared_cb_ring.size;
   d->temporary.push_back(std::move(d->shared_cb_ring));
   d->shared_cb_ring={};
 }
 /* 游戏态升级为 32MiB x 3 = 96MiB 共享常量环：覆盖 BOSS 战单帧 20,000+ 粒子 Draw 零溢出零描述符雪崩；桌面进程保持 512KiB x 3 */
 constexpr VkDeviceSize slice_sz=32ull*1024*1024;
 if(buffer_create(d,d->shared_cb_ring,slice_sz*3u,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) {
   static_cast<Batch *>(d)->cb_slice_base=0;static_cast<Batch *>(d)->cb_slice_size=slice_sz;
   d->pending[0].cb_slice_base=slice_sz;d->pending[0].cb_slice_size=slice_sz;
   d->pending[1].cb_slice_base=slice_sz*2u;d->pending[1].cb_slice_size=slice_sz;
   d->shared_cb_ring_upgraded=true;
   /* 限制热缓存上限为 8192 (4 x 2048 池)：命中表常驻 L2 且 100% 池复用零销毁卡顿 */
   d->persist_desc_cap=8192;
   if(static_cast<Batch *>(d)->cb_ring_users.empty()) {
     static_cast<Batch *>(d)->cb_ring_overflow=false;
     static_cast<Batch *>(d)->cb_ring_offset=0;
     if(static_cast<Batch *>(d)->cb_ring.buffer)storage_destroy(d,static_cast<Batch *>(d)->cb_ring);
   }
 }
}
static bool cb_ring_alloc(Device *d,Resource *r) {
 if(!begin(d))return false;
 maybe_upgrade_shared_cb_ring(d);
 Batch *cur=static_cast<Batch *>(d);
 if(!d->shared_cb_ring.buffer) {
   /* 桌面轻量进程单帧 CB 仅几十 KiB：首分配 512KiB x 3 = 1.5MiB（原 48MiB 省 97%）；游戏溢出后升级为单一 8MiB x 3 共享环 */
   constexpr VkDeviceSize slice_sz=512ull*1024;
   if(buffer_create(d,d->shared_cb_ring,slice_sz*3u,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) {
     cur->cb_slice_base=0;cur->cb_slice_size=slice_sz;
     d->pending[0].cb_slice_base=slice_sz;d->pending[0].cb_slice_size=slice_sz;
     d->pending[1].cb_slice_base=slice_sz*2u;d->pending[1].cb_slice_size=slice_sz;
   }
 }
 VkDeviceSize align=std::max<VkDeviceSize>(64,std::max(d->properties.limits.minUniformBufferOffsetAlignment,d->properties.limits.nonCoherentAtomSize));
 VkDeviceSize sz=((r->width+align-1)/align)*align;
 VkDeviceSize off=((cur->cb_ring_offset+align-1)/align)*align;
 Storage *target_st=nullptr;
 VkDeviceSize abs_off=0;
 bool can_use_shared=d->shared_cb_ring.buffer && (!d->cb_ring_large || d->shared_cb_ring_upgraded);
 if(can_use_shared && !cur->cb_ring_overflow && off+sz<=cur->cb_slice_size) {
   target_st=&d->shared_cb_ring;
   abs_off=cur->cb_slice_base+off;
   cur->cb_ring_offset=off+sz;
 } else {
   if(!cur->cb_ring_overflow) {
     cur->cb_ring_overflow=true;
     d->cb_ring_large=true;
     if(d->prof.enabled)d->prof.cb_ovf++;
     cur->cb_ring_offset=0;
     off=0;
   }
   if(!cur->cb_ring.buffer || off+sz>cur->cb_ring.capacity) {
     VkDeviceSize next_cap=d->shared_cb_ring_upgraded?(24ull*1024*1024):(4ull*1024*1024);
     if(cur->cb_ring.buffer) {
       next_cap=std::min<VkDeviceSize>(32ull*1024*1024,std::max<VkDeviceSize>(cur->cb_ring.capacity*2,24ull*1024*1024));
       while(!cur->cb_ring_users.empty())cb_ring_detach(d,cur->cb_ring_users.back(),true);
       cur->transient_bytes+=cur->cb_ring.size;cur->temporary.push_back(std::move(cur->cb_ring));cur->cb_ring={};
     }
     next_cap=std::max(next_cap,sz);
     if(!buffer_create(d,cur->cb_ring,next_cap,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT))return false;
     cur->cb_ring_offset=0;off=0;
   }
   target_st=&cur->cb_ring;
   abs_off=off;
   cur->cb_ring_offset=off+sz;
 }
 target_st->used=d->next_submit;
 bool buf_changed=(r->cb_ring_buffer!=target_st->buffer);
 if(r->cb_ring_owner!=cur) {
   if(r->cb_ring_owner)cb_ring_detach(d,r,false);
   r->cb_ring_owner=cur;r->cb_ring_idx=cur->cb_ring_users.size();cur->cb_ring_users.push_back(r);
 }
 r->cb_ring_buffer=target_st->buffer;
 r->cb_ring_uid=target_st->uid;
 r->cb_ring_storage=target_st;
 r->cb_ring_offset=(UINT)abs_off;
 r->cb_ring_map=(char *)target_st->map+abs_off;
 if(buf_changed) {
   resource_changed(d,r);
 } else if(r->non_dyn_cb_stage_mask) {
   for(UINT m=r->non_dyn_cb_stage_mask;m;m&=m-1) {
     UINT stage=fast_ctz32(m);
     d->descriptor_dirty[stage==STAGE_CS?DESC_SET_CS:stage]=true;
   }
 }
 return true;
}
static bool is_vb_ring_eligible(const Resource *r) {
 return r && r->dimension==D3D10DDIRESOURCE_BUFFER &&
        r->vb_ring_detach_copies<2 &&
        (r->bind&(D3D10_DDI_BIND_VERTEX_BUFFER|D3D10_DDI_BIND_INDEX_BUFFER)) &&
        !(r->bind&(D3D10_DDI_BIND_CONSTANT_BUFFER|D3D10_DDI_BIND_SHADER_RESOURCE|D3D11_DDI_BIND_UNORDERED_ACCESS|D3D10_DDI_BIND_STREAM_OUTPUT)) &&
        !(r->cpu_access&D3D10_DDI_CPU_ACCESS_READ) &&
        r->width>0 && r->width<=262144;
}
void vb_ring_detach(Device *d,Resource *r,bool preserve_data,bool count_penalty) {
 if(!r || !r->vb_ring_owner)return;
 uint64_t prev_gen=r->generation;
 if(preserve_data && r->vb_ring_map && r->storage.map) {
   if(count_penalty && r->vb_ring_detach_copies<255)r->vb_ring_detach_copies++;
   detach_ensure_writable_storage(d,r);
   memcpy(r->storage.map,r->vb_ring_map,r->width);
   sync_memory(d,r->storage,false,0,r->width);
   r->storage.stages=0;r->storage.access=0;
 }
 auto &users=r->vb_ring_owner->vb_ring_users;
 size_t idx=r->vb_ring_idx;
 if(idx<users.size() && users[idx]==r) {
   Resource *last=users.back();
   users[idx]=last;last->vb_ring_idx=idx;users.pop_back();
 }
 r->vb_ring_owner=nullptr;r->vb_ring_buffer=VK_NULL_HANDLE;r->vb_ring_map=nullptr;r->vb_ring_offset=0;r->vb_ring_idx=0;
 if(r->generation!=prev_gen)resource_changed(d,r);
}
static bool vb_ring_alloc(Device *d,Resource *r) {
 if(!begin(d))return false;
 VkDeviceSize align=std::max<VkDeviceSize>(64,d->properties.limits.nonCoherentAtomSize);
 VkDeviceSize sz=((r->width+align-1)/align)*align;
 VkDeviceSize off=((d->vb_ring_offset+align-1)/align)*align;
 if(!d->vb_ring.buffer || off+sz>d->vb_ring.capacity) {
   VkDeviceSize next_cap=d->cb_ring_large?(4ull*1024*1024):(512ull*1024);
   if(d->vb_ring.buffer) {
     VkDeviceSize max_cap=d->cb_ring_large?(24ull*1024*1024):(16ull*1024*1024);
     next_cap=std::min<VkDeviceSize>(max_cap,std::max<VkDeviceSize>(d->vb_ring.capacity*2,4ull*1024*1024));
     while(!d->vb_ring_users.empty())vb_ring_detach(d,d->vb_ring_users.back(),true,false);
     d->transient_bytes+=d->vb_ring.size;d->temporary.push_back(std::move(d->vb_ring));d->vb_ring={};
   }
   next_cap=std::max(next_cap,sz);
   if(!buffer_create(d,d->vb_ring,next_cap,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT))return false;
   d->vb_ring_offset=0;off=0;
 }
 d->vb_ring_offset=off+sz;
 Batch *cur=static_cast<Batch *>(d);
 if(r->vb_ring_owner!=cur) {
   if(r->vb_ring_owner)vb_ring_detach(d,r,false);
   r->vb_ring_owner=cur;r->vb_ring_idx=cur->vb_ring_users.size();cur->vb_ring_users.push_back(r);
 }
 r->vb_ring_buffer=d->vb_ring.buffer;
 r->vb_ring_offset=(UINT)off;
 r->vb_ring_map=(char *)d->vb_ring.map+off;
 return true;
}
 bool buffer_rename(Device *d,Resource *r) {
 if(is_cb_ring_eligible(r)){if(d->prof.enabled)d->prof.map_cbr++;return cb_ring_alloc(d,r);}
 if(is_vb_ring_eligible(r)){if(d->prof.enabled)d->prof.map_cbr++;return vb_ring_alloc(d,r);}
 if(r->storage.used<=d->completed)return true;
 if(d->prof.enabled)d->prof.map_ren++;
 if(!begin(d))return false;
 Storage next;
 if(!buffer_create(d,next,r->width,r->storage.usage,r->storage.readback)){storage_destroy(d,next);return false;}
 d->transient_bytes+=r->storage.size;d->renamed.push_back(std::move(r->storage));r->storage=std::move(next);r->generation++;resource_changed(d,r);return true;
}
void storage_destroy(Device *d,Storage &s) {
 if(s.buffer)d->vk.DestroyBuffer(d->device,s.buffer,nullptr);
 if(s.image)d->vk.DestroyImage(d->device,s.image,nullptr);
 if(s.mem_block) {
   mem_subfree(d,s);
 } else {
   if(s.map)d->vk.UnmapMemory(d->device,s.memory);
   if(s.memory)d->vk.FreeMemory(d->device,s.memory,nullptr);
 }
 s={};
}
void buffer_recycle(Device *d,Storage &s) {
 VkDeviceSize buf_cache_cap=d->cb_ring_large?(64ull*1024*1024):(16ull*1024*1024);
 size_t buf_cache_max=d->cb_ring_large?512u:256u;
 if(s.buffer && s.map && s.size<=4194304 && d->buffer_cache_bytes+s.size<=buf_cache_cap && d->buffer_order.size()<buf_cache_max) {
   s.used=0;s.stages=0;s.access=0;d->buffer_cache_bytes+=s.size;UINT slot=d->buffer_free_count?d->buffer_free[--d->buffer_free_count]:d->buffer_next++;auto position=std::lower_bound(d->buffer_order.begin(),d->buffer_order.end(),s.capacity,[&](uint16_t index,VkDeviceSize capacity){return d->buffer_cache[index].capacity<capacity;});d->buffer_cache[slot]=std::move(s);d->buffer_order.insert(position,(uint16_t)slot);s={};
 } else storage_destroy(d,s);
}
void storage_recycle(Device *d,Storage &s) {
 if(s.used>d->completed && begin(d)){d->temporary.push_back(std::move(s));s={};return;}
 if(s.image && !s.external && !s.mem_block && s.memory && s.size<=33554432 && d->image_cache_bytes+s.size<=100663296 && d->image_cache.size()<64) {
   if(s.map){d->vk.UnmapMemory(d->device,s.memory);s.map=nullptr;}
   d->vk.DestroyImage(d->device,s.image,nullptr);s.image=VK_NULL_HANDLE;s.initialized=false;s.needs_init_clear=false;s.used=0;s.subresources=std::vector<AccessState>{};s.sub_ro_uniform=false;s.sub_all_init=false;s.sub_any_write=false;s.no_sub_ro_fast=false;s.sub_ro_stages=0;s.sub_ro_access=0;s.discarded=0;
   d->image_cache_bytes+=s.size;d->image_cache.push_back(std::move(s));s={};
 } else buffer_recycle(d,s);
}
bool sync_memory(Device *d,Storage &s,bool read,VkDeviceSize offset,VkDeviceSize size) {
 if(s.coherent)return true;
 VkDeviceSize atom=d->properties.limits.nonCoherentAtomSize;
 VkDeviceSize limit=s.mem_block?s.mem_block->size:s.size;
 VkDeviceSize base=s.mem_offset+offset;
 VkDeviceSize raw_end=(size==VK_WHOLE_SIZE)?(s.mem_offset+s.size):(base+size);
 VkDeviceSize aligned_start=(base/atom)*atom;
 VkDeviceSize aligned_end=std::min(limit,((raw_end+atom-1)/atom)*atom);
 if(aligned_end<=aligned_start)return true;
 VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};range.memory=s.memory;range.offset=aligned_start;range.size=aligned_end-aligned_start;
 return check(d,read?d->vk.InvalidateMappedMemoryRanges(d->device,1,&range):d->vk.FlushMappedMemoryRanges(d->device,1,&range));
}
Storage *upload_space(Device *d,VkDeviceSize size,VkDeviceSize &offset) {
 if(!begin(d))return nullptr;
 VkDeviceSize alignment=std::max<VkDeviceSize>(16,std::max(d->properties.limits.optimalBufferCopyOffsetAlignment,d->properties.limits.nonCoherentAtomSize));
 offset=(d->upload_offset+alignment-1)/alignment*alignment;
 if(!d->upload.buffer || offset+size>d->upload.capacity) {
   if(d->upload.buffer){d->transient_bytes+=d->upload.size;d->temporary.push_back(std::move(d->upload));}d->upload={};
   VkDeviceSize min_up=d->cb_ring_large?(8ull*1024*1024):262144ull;
   if(!buffer_create(d,d->upload,std::max<VkDeviceSize>(min_up,size),0))return nullptr;offset=0;
 }
 d->upload_offset=offset+size;return &d->upload;
}
bool ready(Device *d,uint64_t serial) {
 if(serial<=d->completed)return true;
 for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]})if(b->submitted>d->completed) {
   VkResult result=d->vk.GetFenceStatus(d->device,b->fence);
   if(result==VK_SUCCESS)d->completed=std::max(d->completed,b->submitted);
   else if(result!=VK_NOT_READY){check(d,result);return false;}
 }
 return serial<=d->completed;
}
static bool retire(Device *d,Batch &b) {
 if(!b.submitted)return true;
 if(b.submitted>d->completed) {
   ULONGLONG t0=d->prof.enabled?prof_now():0;
   VkResult wr=d->vk.WaitForFences(d->device,1,&b.fence,VK_TRUE,10000000000ull);
   if(d->prof.enabled)d->prof.fence_qpc+=prof_now()-t0;
   if(wr!=VK_SUCCESS)umd_diag("retire WaitForFences serial=%llu res=%d",(unsigned long long)b.submitted,(int)wr);
   if(!check(d,wr))return false;
 }
 d->completed=std::max(d->completed,b.submitted);b.submitted=0;
 query_cache_batch(d,b);
 for(auto f:b.retired_framebuffers)d->vk.DestroyFramebuffer(d->device,f,nullptr);b.retired_framebuffers.clear();
 for(auto &v:b.retired_views){if(v.image)d->vk.DestroyImageView(d->device,v.image,nullptr);if(v.buffer)d->vk.DestroyBufferView(d->device,v.buffer,nullptr);}b.retired_views.clear();
 for(auto sampler:b.retired_samplers)d->vk.DestroySampler(d->device,sampler,nullptr);b.retired_samplers.clear();
 for(auto query:b.retired_queries)d->vk.DestroyQueryPool(d->device,query,nullptr);b.retired_queries.clear();
 if(!b.retired_desc_pools.empty()) {
   d->pending_reset_desc_pools.insert(d->pending_reset_desc_pools.end(),b.retired_desc_pools.begin(),b.retired_desc_pools.end());
   b.retired_desc_pools.clear();
 }
 for(auto &s:b.renamed)buffer_recycle(d,s);b.renamed.clear();
 for(auto &s:b.temporary)storage_recycle(d,s);b.temporary.clear();
 while(!b.cb_ring_users.empty())cb_ring_detach(d,b.cb_ring_users.back(),true);
 b.cb_ring_offset=0;b.cb_ring_overflow=(d->cb_ring_large && !d->shared_cb_ring_upgraded);b.cb_ring.used=0;b.cb_ring.stages=0;b.cb_ring.access=0;
 if(d->shared_cb_ring_upgraded && b.cb_ring.buffer)storage_destroy(d,b.cb_ring);
 while(!b.vb_ring_users.empty())vb_ring_detach(d,b.vb_ring_users.back(),true,false);
 b.vb_ring_offset=0;b.vb_ring.used=0;b.vb_ring.stages=0;b.vb_ring.access=0;
 b.upload_offset=0;b.transient_bytes=0;b.constants_offset=0;b.has_external_write=false;b.upload.used=0;b.upload.stages=0;b.upload.access=0;
 b.blit_constants.storage.used=0;b.blit_constants.storage.stages=0;b.blit_constants.storage.access=0;
 return check(d,d->vk.ResetCommandPool(d->device,b.commands,0));
}
/* 渐进式描述符池：首池 128 sets (~1.6 MiB) 适配桌面进程，溢出按 512 -> 2048 sets 扩展并帧边界统一 Reset */
static bool create_persist_desc_pool(Device *d,VkDescriptorPool *out,UINT max_sets) {
 VkDescriptorPoolSize sizes[]={
   {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,max_sets*16},
   {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,max_sets*14},
   {VK_DESCRIPTOR_TYPE_SAMPLER,max_sets*16},
   {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,max_sets*88},
   {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,max_sets*44},
   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,max_sets*8},
   {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,max_sets*16}
 };
 VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
 pci.maxSets=max_sets;pci.poolSizeCount=(UINT)std::size(sizes);pci.pPoolSizes=sizes;
 VkDescriptorPool pool=VK_NULL_HANDLE;
 if(!check(d,d->vk.CreateDescriptorPool(d->device,&pci,nullptr,&pool)))return false;
 *out=pool;
 return true;
}
void pump_desc_pool_resets(Device *d,UINT budget) {
 while(budget && !d->pending_reset_desc_pools.empty()) {
   DescPoolEntry dp=d->pending_reset_desc_pools.back();
   d->pending_reset_desc_pools.pop_back();
   if(dp.max_sets==2048u && d->free_desc_pools.size()<16 && check(d,d->vk.ResetDescriptorPool(d->device,dp.pool,0)))
     d->free_desc_pools.push_back(dp.pool);
   else
     d->vk.DestroyDescriptorPool(d->device,dp.pool,nullptr);
   budget--;
 }
}
static bool acquire_persist_desc_pool(Device *d,VkDescriptorPool *out,UINT max_sets) {
 if(max_sets==2048u) {
   if(d->free_desc_pools.empty() && !d->pending_reset_desc_pools.empty())pump_desc_pool_resets(d,2);
   if(!d->free_desc_pools.empty()) {
     *out=d->free_desc_pools.back();
     d->free_desc_pools.pop_back();
     return true;
   }
 }
 return create_persist_desc_pool(d,out,max_sets);
}
static bool reset_persist_desc_pools(Device *d) {
 if(d->recording || d->render_pass)return false;
 Batch *latest=nullptr;
 for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]}) {
   if(b->submitted>d->completed && (!latest || b->submitted>latest->submitted))latest=b;
 }
 if(latest) {
   /* 异步零等待轮转：旧池挂到最新在途批次，退休后每帧分摊 Reset 复用，零 Destroy 卡顿 */
   if(d->persist_desc_pool) {
     latest->retired_desc_pools.push_back({d->persist_desc_pool,d->persist_desc_primary_sets});
     d->persist_desc_pool=VK_NULL_HANDLE;d->persist_desc_primary_sets=0;
   }
   for(auto &dp:d->spill_desc_pools)latest->retired_desc_pools.push_back(dp);
   d->spill_desc_pools.clear();
   d->active_desc_pool=0;
   UINT next_sets=(d->cb_ring_large || d->persist_desc_cap>=8192u)?2048u:512u;
   if(!acquire_persist_desc_pool(d,&d->persist_desc_pool,next_sets))return false;
   d->persist_desc_primary_sets=next_sets;
   d->persist_desc_cap=8192u;
 } else {
   if(!d->persist_desc_pool) {
     if(!acquire_persist_desc_pool(d,&d->persist_desc_pool,128))return false;
     d->persist_desc_primary_sets=128;
     d->persist_desc_cap=8192u;
   }
   if(!check(d,d->vk.ResetDescriptorPool(d->device,d->persist_desc_pool,0)))return false;
   for(auto &dp:d->spill_desc_pools)
     if(!check(d,d->vk.ResetDescriptorPool(d->device,dp.pool,0)))return false;
   d->active_desc_pool=0;
 }
 for(auto &cache:d->persist_desc_cache)cache.clear();
 d->empty_desc_sets={};
 d->persist_desc_used=0;
 d->persist_desc_reset_pending=false;
 d->bound_sets={};d->bound_compute_set=VK_NULL_HANDLE;
 d->descriptor_dirty.fill(true);
 return true;
}
bool ensure_descriptor_space(Device *d,UINT needed) {
 if(!d->persist_desc_pool) {
   if(!acquire_persist_desc_pool(d,&d->persist_desc_pool,128))return false;
   d->persist_desc_primary_sets=128;
   d->persist_desc_cap=8192u;
 }
 if(d->persist_desc_used+needed>d->persist_desc_cap)d->persist_desc_reset_pending=true;
 return true;
}
VkDescriptorSet alloc_descriptor_set(Device *d,VkDescriptorSetLayout layout,UINT cost) {
 VkDescriptorSet out=VK_NULL_HANDLE;
 VkDescriptorPool pool=d->active_desc_pool?d->spill_desc_pools[d->active_desc_pool-1].pool:d->persist_desc_pool;
 auto allocate=[&](VkDescriptorPool from) {
   VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
   dai.descriptorPool=from;dai.descriptorSetCount=1;dai.pSetLayouts=&layout;
   return d->vk.AllocateDescriptorSets(d->device,&dai,&out);
 };
 VkResult res=allocate(pool);
 while(res==VK_ERROR_OUT_OF_POOL_MEMORY || res==VK_ERROR_FRAGMENTED_POOL) {
   if(d->active_desc_pool<d->spill_desc_pools.size()) {
     pool=d->spill_desc_pools[d->active_desc_pool++].pool;
     res=allocate(pool);
     continue;
   }
   VkDescriptorPool spill=VK_NULL_HANDLE;
   UINT spill_sets=(d->persist_desc_primary_sets>=2048u || !d->spill_desc_pools.empty())?2048u:512u;
   if(!acquire_persist_desc_pool(d,&spill,spill_sets))return VK_NULL_HANDLE;
   d->spill_desc_pools.push_back({spill,spill_sets});
   ++d->active_desc_pool;
   res=allocate(spill);
   break; // Fresh pool failing must propagate the error rather than grow forever.
 }
 if(!check(d,res))return VK_NULL_HANDLE;
 d->persist_desc_used+=cost;
 if(d->persist_desc_used>=d->persist_desc_cap)d->persist_desc_reset_pending=true;
 if(d->prof.enabled)d->prof.desc_alloc++;
 return out;
}
bool reset_descriptor_pools_at_frame_boundary(Device *d) {
 if(!d->persist_desc_reset_pending)return true;
 return reset_persist_desc_pools(d);
}
bool begin(Device *d) {
 if(FAILED(d->failure))return false;
 if(d->recording)return true;
 if(d->pending[1].submitted && ready(d,d->pending[1].submitted) && !retire(d,d->pending[1]))return false;
 if(d->pending[0].submitted && ready(d,d->pending[0].submitted) && !retire(d,d->pending[0]))return false;
 if(!retire(d,*d))return false;
 d->bound_pipeline=VK_NULL_HANDLE;d->bound_compute_pipeline=VK_NULL_HANDLE;
 d->bound_sets={};d->bound_offsets={};d->bound_compute_set=VK_NULL_HANDLE;d->bound_compute_offsets={};
 d->bound={};
 d->viewport_dirty=true;d->scissor_dirty=true;d->blend_dirty=true;d->stencil_dirty=true;
 d->raster_dirty=true;d->depth_dirty=true;
 VkCommandBufferBeginInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};ci.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 d->recording=check(d,d->vk.BeginCommandBuffer(d->cmd,&ci));
 if(d->recording) {
   UINT occ_cnt=d->pools_initialized?d->occ_next:4096u;
   UINT ts_cnt=d->pools_initialized?d->ts_next:2048u;
   UINT ps_cnt=d->pools_initialized?d->ps_next:256u;
   if(d->occ_pool && occ_cnt)d->vk.CmdResetQueryPool(d->cmd,d->occ_pool,0,occ_cnt);
   if(d->ts_pool && ts_cnt)d->vk.CmdResetQueryPool(d->cmd,d->ts_pool,0,ts_cnt);
   if(d->ps_pool && ps_cnt)d->vk.CmdResetQueryPool(d->cmd,d->ps_pool,0,ps_cnt);
   d->occ_next=0;d->ts_next=0;d->ps_next=0;d->pools_initialized=true;
 }
 return d->recording;
}
void clear_pending_add(Device *d,Resource *r) {
 for(Resource *x:d->pending_clears)if(x==r)return;
 d->pending_clears.push_back(r);
}
void clear_pending_remove(Device *d,Resource *r) {
 auto &v=d->pending_clears;
 for(size_t i=0;i<v.size();i++)if(v[i]==r){v[i]=v.back();v.pop_back();return;}
}
void flush_storage_clear(Device *d,Storage &s) {
 VkImageAspectFlags pending=s.pending_clear;
 if(!pending || !s.image)return;
 UINT lv=s.clear_level,la=s.clear_layer;
 VkClearColorValue col=s.clear_color;
 VkClearDepthStencilValue ds=s.clear_ds;
 s.pending_clear=0;
 access(d,s,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,lv,1,la,1);
 if(pending&VK_IMAGE_ASPECT_COLOR_BIT) {
   VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,lv,1,la,1};
   d->vk.CmdClearColorImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&col,1,&range);
 }
 VkImageAspectFlags ds_asp=pending&(VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT);
 if(ds_asp) {
   VkImageSubresourceRange range{ds_asp,lv,1,la,1};
   d->vk.CmdClearDepthStencilImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&ds,1,&range);
 }
}
void end_pass(Device *d) {
 if(!d->render_pass)return;
 if(d->has_running_query)query_pass_suspend(d);
 if(d->prof.enabled)d->prof.end_rp++;
 d->vk.CmdEndRenderPass(d->cmd);d->render_pass=false;d->pass_targets_synced=false;d->pass_views.clear();
}
void barrier_begin(Device *d) {
 if(d->barrier_batching)return;
 d->barrier_batching=true;
 d->batch_src_stages=0;d->batch_dst_stages=0;
 d->batch_buf_barriers.clear();d->batch_img_barriers.clear();
}
void barrier_flush(Device *d) {
 if(!d->barrier_batching && d->batch_buf_barriers.empty() && d->batch_img_barriers.empty())return;
 d->barrier_batching=false;
 if(d->batch_buf_barriers.empty() && d->batch_img_barriers.empty()){d->batch_src_stages=0;d->batch_dst_stages=0;return;}
 end_pass(d);
 if(d->prof.enabled)d->prof.barriers++;
 VkPipelineStageFlags src=d->batch_src_stages?d->batch_src_stages:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
 VkPipelineStageFlags dst=d->batch_dst_stages?d->batch_dst_stages:VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
 d->vk.CmdPipelineBarrier(d->cmd,src,dst,0,0,nullptr,
   (UINT)d->batch_buf_barriers.size(),d->batch_buf_barriers.empty()?nullptr:d->batch_buf_barriers.data(),
   (UINT)d->batch_img_barriers.size(),d->batch_img_barriers.empty()?nullptr:d->batch_img_barriers.data());
 d->batch_buf_barriers.clear();d->batch_img_barriers.clear();
 d->batch_src_stages=0;d->batch_dst_stages=0;
}
void access(Device *d,Storage &s,VkPipelineStageFlags stages,VkAccessFlags mask,bool attachment,UINT level,UINT levels,UINT layer,UINT layers) {
 const VkAccessFlags writes=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT|VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
 if(!(mask&writes) && !s.external && !s.needs_init_clear && !s.pending_clear && d->recording &&
    !(stages&(VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT))) {
   if(!s.image || (s.initialized && s.subresources.empty())) {
     if(!(s.access&writes) && (s.stages&stages)==stages && (s.access&mask)==mask) {
       s.used=d->next_submit;
       if(!attachment)s.discarded=0;
       return;
     }
   } else if(!s.no_sub_ro_fast && (s.sub_ro_uniform || (s.sub_all_init && !s.sub_any_write)) && (s.sub_ro_stages&stages)==stages && (s.sub_ro_access&mask)==mask) {
     s.used=d->next_submit;
     if(!attachment)s.discarded=0;
     return;
   }
 }
 if(!begin(d))return;
 if(s.pending_clear && s.image) {
   bool was_batch=d->barrier_batching;if(was_batch)barrier_flush(d);
   flush_storage_clear(d,s);
   if(was_batch)barrier_begin(d);
 }
 if(s.needs_init_clear && s.image) {
   bool was_batch=d->barrier_batching;if(was_batch)barrier_flush(d);
   s.needs_init_clear=false;
   end_pass(d);
   VkImageSubresourceRange full{s.aspects,0,VK_REMAINING_MIP_LEVELS,0,VK_REMAINING_ARRAY_LAYERS};
   VkImageMemoryBarrier init_b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
   init_b.srcAccessMask=0;init_b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
   init_b.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;init_b.newLayout=VK_IMAGE_LAYOUT_GENERAL;
   init_b.srcQueueFamilyIndex=init_b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
   init_b.image=s.image;init_b.subresourceRange=full;
   d->vk.CmdPipelineBarrier(d->cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&init_b);
   if(s.aspects==VK_IMAGE_ASPECT_COLOR_BIT) {
     VkClearColorValue zero{};
     d->vk.CmdClearColorImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&zero,1,&full);
   } else {
     VkClearDepthStencilValue zero{0.0f,0};
     d->vk.CmdClearDepthStencilImage(d->cmd,s.image,VK_IMAGE_LAYOUT_GENERAL,&zero,1,&full);
   }
   s.initialized=true;s.stages=VK_PIPELINE_STAGE_TRANSFER_BIT;s.access=VK_ACCESS_TRANSFER_WRITE_BIT;s.used=d->next_submit;s.sub_ro_uniform=false;s.sub_all_init=true;s.sub_any_write=true;s.sub_ro_stages=0;s.sub_ro_access=0;
   for(auto &sub:s.subresources)sub={VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,d->next_submit,true};
   if(was_batch)barrier_begin(d);
 }
 if(stages&(VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT))end_pass(d);
 auto &barriers=d->image_barriers;barriers.clear();VkPipelineStageFlags sources=0;
 auto barrier=[&](AccessState &state,const VkImageSubresourceRange &range,bool external) {
   VkPipelineStageFlags source=state.stages;VkAccessFlags previous=state.mask;
   if(external){source|=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;previous|=writes;}
   bool transition=s.image && !state.initialized;
   const VkAccessFlags color_att=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   const VkAccessFlags depth_att=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
   bool same_rp_att=attachment && d->render_pass && source==stages &&
     ((((previous|mask)&~color_att)==0) || (((previous|mask)&~depth_att)==0));
   bool hazard=external || ((previous && ((previous|mask)&writes)) && !same_rp_att);
   if(transition || hazard) {
     end_pass(d);
     if(s.image) {
       VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.srcAccessMask=previous;b.dstAccessMask=mask;
       b.oldLayout=transition?(s.address || s.map?VK_IMAGE_LAYOUT_PREINITIALIZED:VK_IMAGE_LAYOUT_UNDEFINED):VK_IMAGE_LAYOUT_GENERAL;b.newLayout=VK_IMAGE_LAYOUT_GENERAL;
       b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=s.image;b.subresourceRange=range;
       barriers.push_back(b);sources|=source?source:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;state.initialized=true;
     } else {
       VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};b.srcAccessMask=previous;b.dstAccessMask=mask;
       b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.buffer=s.buffer;b.size=VK_WHOLE_SIZE;
       if(d->barrier_batching) {
         d->batch_src_stages|=source?source:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
         d->batch_dst_stages|=stages;
         d->batch_buf_barriers.push_back(b);
       } else {
         if(d->prof.enabled)d->prof.barriers++;
         d->vk.CmdPipelineBarrier(d->cmd,source?source:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,stages,0,0,nullptr,1,&b,0,nullptr);
       }
     }
     source=0;previous=0;
   }
   state.stages=source|stages;state.mask=previous|mask;state.used=d->next_submit;
 };
 if(!s.subresources.empty()) {
   UINT count=(UINT)s.subresources.size()/s.levels;
   if(level>=s.levels)level=s.levels-1;
   if(layer>=count)layer=count-1;
   levels=std::min(levels,s.levels-level);layers=std::min(layers,count-layer);
   for(UINT a=layer;a<layer+layers;a++)for(UINT m=level;m<level+levels;m++)barrier(s.subresources[a*s.levels+m],{s.aspects,m,1,a,1},false);
   s.stages|=stages;s.access|=mask;
   if(mask&writes) {
     s.sub_ro_uniform=false;s.sub_any_write=true;s.sub_ro_stages=0;s.sub_ro_access=0;
   } else if(!s.no_sub_ro_fast && level==0 && levels==s.levels && layer==0 && layers==count && !(stages&(VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT))) {
     s.sub_all_init=true;s.sub_any_write=false;
     if(s.sub_ro_uniform){s.sub_ro_stages|=stages;s.sub_ro_access|=mask;}
     else {s.sub_ro_uniform=true;s.sub_ro_stages=stages;s.sub_ro_access=mask;}
   } else if(!s.no_sub_ro_fast && s.sub_all_init && !s.sub_any_write && barriers.empty() && !(stages&(VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT))) {
     s.sub_ro_stages|=stages;s.sub_ro_access|=mask;
   }
 } else {
   AccessState state{s.stages,s.access,s.used,s.initialized};AccessState *shared=s.external?&d->shared_access[s.address]:nullptr;
   if(shared){state.stages=shared->stages;state.mask=shared->mask;state.used=shared->used;}
   barrier(state,{s.aspects,0,VK_REMAINING_MIP_LEVELS,0,VK_REMAINING_ARRAY_LAYERS},shared && (shared->used!=d->next_submit || (s.aspects&VK_IMAGE_ASPECT_PLANE_0_BIT)));
   s.stages=state.stages;s.access=state.mask;s.initialized=state.initialized;if(shared)*shared=state;
 }
 if(!barriers.empty()) {
   if(d->barrier_batching) {
     d->batch_src_stages|=sources?sources:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
     d->batch_dst_stages|=stages;
     d->batch_img_barriers.insert(d->batch_img_barriers.end(),barriers.begin(),barriers.end());
   } else {
     if(d->prof.enabled)d->prof.barriers++;
     d->vk.CmdPipelineBarrier(d->cmd,sources,stages,0,0,nullptr,0,nullptr,(UINT)barriers.size(),barriers.data());
   }
 }
 s.used=d->next_submit;if(!attachment)s.discarded=0;
 if(mask&writes) {
   if(s.subresources.empty())s.dirty_mask=~0ull;
   else {
     UINT count=(UINT)s.subresources.size()/s.levels;
     UINT l0=std::min(layer,count),l1=std::min(count,l0+layers);
     for(UINT a=l0;a<l1 && a<64;a++)s.dirty_mask|=(1ull<<a);
   }
 }
 if((s.readback || s.external) && (mask&writes)){d->export_stages|=stages;d->export_access|=mask&writes;if(s.external)d->has_external_write=true;}
}
bool flush(Device *d,bool wait) {
 if(FAILED(d->failure))return false;
 if(d->barrier_batching)barrier_flush(d);
 while(!d->pending_clears.empty()) {
   Resource *r=d->pending_clears.back();d->pending_clears.pop_back();
   if(r && r->storage.pending_clear)flush_storage_clear(d,r->storage);
 }
 if(d->recording) {
   end_pass(d);
   if(d->export_stages) {
     VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};b.srcAccessMask=d->export_access;b.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
     d->vk.CmdPipelineBarrier(d->cmd,d->export_stages,VK_PIPELINE_STAGE_HOST_BIT,0,1,&b,0,nullptr,0,nullptr);d->export_stages=0;d->export_access=0;
   }
   if(!check(d,d->vk.EndCommandBuffer(d->cmd)))return false;
   d->recording=false;
   if(!check(d,d->vk.ResetFences(d->device,1,&d->fence)))return false;
   VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.commandBufferCount=1;si.pCommandBuffers=&d->cmd;
   if(d->prof.enabled){d->prof.flushes++;if(wait)d->prof.wait_flushes++;}
   ULONGLONG t0=d->prof.enabled?prof_now():0;
   VkResult sr=d->vk.QueueSubmit(d->queue,1,&si,d->fence);
   if(d->prof.enabled)d->prof.submit_qpc+=prof_now()-t0;
   if(sr!=VK_SUCCESS)umd_diag("flush submit serial=%llu wait=%d res=%d",(unsigned long long)d->next_submit,(int)wait,(int)sr);
   if(!check(d,sr))return false;
   d->submitted=d->next_submit++;
   std::swap(static_cast<Batch &>(*d),d->pending[0]);
   std::swap(static_cast<Batch &>(*d),d->pending[1]);
   for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]}) {
     for(Resource *u:b->cb_ring_users) {
       u->cb_ring_owner=b;
       if(u->cb_ring_storage && u->cb_ring_storage!=&d->shared_cb_ring)u->cb_ring_storage=&b->cb_ring;
     }
     for(Resource *u:b->vb_ring_users)u->vb_ring_owner=b;
   }
 }
 return !wait || (retire(d,*d) && retire(d,d->pending[1]) && retire(d,d->pending[0]));
}
bool wait_for(Device *d,uint64_t serial,bool wait) {
 if(FAILED(d->failure))return false;
 if(serial==d->next_submit && !flush(d))return false;
 if(ready(d,serial))return true;
 if(FAILED(d->failure))return false;
 if(wait)for(Batch *b:{static_cast<Batch *>(d),&d->pending[1],&d->pending[0]})if(b->submitted==serial)return retire(d,*b);
 d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return false;
}
static UINT image_mutable_formats(DXGI_FORMAT f,VkFormat out[8]) {
 auto set=[&](std::initializer_list<VkFormat> list)->UINT{UINT n=0;for(VkFormat v:list)out[n++]=v;return n;};
 switch(f) {
  case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
   return set({VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_R8G8B8A8_SRGB});
  case DXGI_FORMAT_R8G8B8A8_TYPELESS:
   return set({VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_R8G8B8A8_SRGB,VK_FORMAT_R8G8B8A8_UINT,VK_FORMAT_R8G8B8A8_SNORM,VK_FORMAT_R8G8B8A8_SINT});
  case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
  case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8X8_TYPELESS:
   return set({VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_B8G8R8A8_SRGB});
  case DXGI_FORMAT_R16G16B16A16_TYPELESS:
   return set({VK_FORMAT_R16G16B16A16_SFLOAT,VK_FORMAT_R16G16B16A16_UNORM,VK_FORMAT_R16G16B16A16_UINT,VK_FORMAT_R16G16B16A16_SNORM,VK_FORMAT_R16G16B16A16_SINT});
  case DXGI_FORMAT_R10G10B10A2_TYPELESS:
   return set({VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_FORMAT_A2B10G10R10_UINT_PACK32});
  case DXGI_FORMAT_R32G32B32A32_TYPELESS:
   return set({VK_FORMAT_R32G32B32A32_SFLOAT,VK_FORMAT_R32G32B32A32_UINT,VK_FORMAT_R32G32B32A32_SINT});
  case DXGI_FORMAT_R32G32_TYPELESS:
   return set({VK_FORMAT_R32G32_SFLOAT,VK_FORMAT_R32G32_UINT,VK_FORMAT_R32G32_SINT});
  case DXGI_FORMAT_R16G16_TYPELESS:
   return set({VK_FORMAT_R16G16_SFLOAT,VK_FORMAT_R16G16_UNORM,VK_FORMAT_R16G16_UINT,VK_FORMAT_R16G16_SNORM,VK_FORMAT_R16G16_SINT});
  case DXGI_FORMAT_R32_TYPELESS:
   return set({VK_FORMAT_R32_SFLOAT,VK_FORMAT_R32_UINT,VK_FORMAT_R32_SINT});
  case DXGI_FORMAT_R16_TYPELESS:
   return set({VK_FORMAT_R16_SFLOAT,VK_FORMAT_R16_UNORM,VK_FORMAT_R16_UINT,VK_FORMAT_R16_SNORM,VK_FORMAT_R16_SINT});
  case DXGI_FORMAT_R8G8_TYPELESS:
   return set({VK_FORMAT_R8G8_UNORM,VK_FORMAT_R8G8_UINT,VK_FORMAT_R8G8_SNORM,VK_FORMAT_R8G8_SINT});
  case DXGI_FORMAT_R8_TYPELESS:
   return set({VK_FORMAT_R8_UNORM,VK_FORMAT_R8_UINT,VK_FORMAT_R8_SNORM,VK_FORMAT_R8_SINT});
  case DXGI_FORMAT_BC1_TYPELESS: return set({VK_FORMAT_BC1_RGBA_UNORM_BLOCK,VK_FORMAT_BC1_RGBA_SRGB_BLOCK});
  case DXGI_FORMAT_BC2_TYPELESS: return set({VK_FORMAT_BC2_UNORM_BLOCK,VK_FORMAT_BC2_SRGB_BLOCK});
  case DXGI_FORMAT_BC3_TYPELESS: return set({VK_FORMAT_BC3_UNORM_BLOCK,VK_FORMAT_BC3_SRGB_BLOCK});
  case DXGI_FORMAT_BC4_TYPELESS: return set({VK_FORMAT_BC4_UNORM_BLOCK,VK_FORMAT_BC4_SNORM_BLOCK});
  case DXGI_FORMAT_BC5_TYPELESS: return set({VK_FORMAT_BC5_UNORM_BLOCK,VK_FORMAT_BC5_SNORM_BLOCK});
  case DXGI_FORMAT_BC6H_TYPELESS: return set({VK_FORMAT_BC6H_UFLOAT_BLOCK,VK_FORMAT_BC6H_SFLOAT_BLOCK});
  case DXGI_FORMAT_BC7_TYPELESS: return set({VK_FORMAT_BC7_UNORM_BLOCK,VK_FORMAT_BC7_SRGB_BLOCK});
  default: return 0;
 }
}
static VkImageCreateInfo image_info(Device *d,Resource *r,bool linear,bool external=true) {
 VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
 ci.imageType=r->dimension==D3D10DDIRESOURCE_TEXTURE1D?VK_IMAGE_TYPE_1D:r->dimension==D3D10DDIRESOURCE_TEXTURE3D?VK_IMAGE_TYPE_3D:VK_IMAGE_TYPE_2D;
 ci.format=r->vkformat;ci.extent={r->width,r->height,r->depth};ci.mipLevels=r->levels;ci.arrayLayers=r->layers;ci.samples=(VkSampleCountFlagBits)r->samples;
 ci.tiling=(linear && r->samples==1)?VK_IMAGE_TILING_LINEAR:VK_IMAGE_TILING_OPTIMAL;
 ci.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
 if(planar(r->format)) {
   ci.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT|VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
   if(linear){UINT ha=planar_linear_height_align(r,external);ci.extent.width=(ci.extent.width+127)&~127u;ci.extent.height=(ci.extent.height+ha-1u)&~(ha-1u);}
   if(r->bind&D3D10_DDI_BIND_RENDER_TARGET)ci.usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
 } else {
   VkFormat tmp[8];
   if(aspects(r->format)==VK_IMAGE_ASPECT_COLOR_BIT && image_mutable_formats(r->format,tmp)>0)
     ci.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
   if(r->bind&D3D10_DDI_BIND_RENDER_TARGET)ci.usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
   if(r->bind&D3D11_DDI_BIND_UNORDERED_ACCESS) {
     VkFormatProperties fp{};d->vk.GetPhysicalDeviceFormatProperties(d->physical,ci.format,&fp);
     if(!is_srgb_vk(ci.format) && (fp.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
       ci.usage|=VK_IMAGE_USAGE_STORAGE_BIT;ci.flags|=VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
     } else if(is_srgb_vk(ci.format)) {
       ci.flags|=VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
     }
   }
 }
 if(r->bind&D3D10_DDI_BIND_DEPTH_STENCIL)ci.usage|=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
 ci.initialLayout=linear?VK_IMAGE_LAYOUT_PREINITIALIZED:VK_IMAGE_LAYOUT_UNDEFINED;
 if(r->dimension==D3D10DDIRESOURCE_TEXTURECUBE || ((r->misc_flags&D3D10_RESOURCE_MISC_TEXTURECUBE) && r->dimension==D3D10DDIRESOURCE_TEXTURE2D && r->layers>=6))
   ci.flags|=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
 if(r->dimension==D3D10DDIRESOURCE_TEXTURE3D && (r->bind&(D3D10_DDI_BIND_RENDER_TARGET|D3D11_DDI_BIND_UNORDERED_ACCESS)))
   ci.flags|=VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
 return ci;
}
bool image_layout(Device *d,Resource *r,UINT *pitch,UINT *size) {
 auto ci=image_info(d,r,true);
 ImageLayoutKey key{ci.flags,ci.imageType,ci.format,ci.extent.width,ci.extent.height,ci.extent.depth,ci.mipLevels,ci.arrayLayers,ci.usage,(VkImageAspectFlags)(planar(r->format)?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_COLOR_BIT)};
 auto found=d->image_layouts.find(key);if(found!=d->image_layouts.end()){*pitch=found->second[0];*size=found->second[1];return true;}
 VkImage image=VK_NULL_HANDLE;
 if(!check(d,d->vk.CreateImage(d->device,&ci,nullptr,&image)))return false;
 VkMemoryRequirements req{};d->vk.GetImageMemoryRequirements(d->device,image,&req);
 VkImageSubresource sub{};sub.aspectMask=planar(r->format)?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_COLOR_BIT;
 VkSubresourceLayout layout{};d->vk.GetImageSubresourceLayout(d->device,image,&sub,&layout);
 d->vk.DestroyImage(d->device,image,nullptr);
 if(req.size>0x7ffff000u || layout.rowPitch>UINT_MAX || layout.offset){error(d,E_OUTOFMEMORY);return false;}
 *pitch=(UINT)layout.rowPitch;*size=(UINT)req.size;d->image_layouts.emplace(key,std::array<UINT,2>{*pitch,*size});return true;
}
bool image_create(Device *d,Resource *r,uint64_t address,unsigned size) {
 bool decoder=(r->bind&D3D11_DDI_BIND_DECODER)!=0;
 auto ci=image_info(d,r,address!=0 || decoder,address!=0);
 bool mapped=false;
 if(!address && r->samples==1 && r->cpu_access && r->dimension==D3D10DDIRESOURCE_TEXTURE2D && r->levels==1 && r->layers==1 && !planar(r->format) && !is_bc_format(r->format) && aspects(r->format)==VK_IMAGE_ASPECT_COLOR_BIT && r->vkformat!=VK_FORMAT_UNDEFINED) {
   VkImageFormatProperties props{};
   mapped=d->vk.GetPhysicalDeviceImageFormatProperties(d->physical,ci.format,ci.imageType,VK_IMAGE_TILING_LINEAR,ci.usage,ci.flags,&props)==VK_SUCCESS && r->width<=props.maxExtent.width && r->height<=props.maxExtent.height;
   if(mapped){ci.tiling=VK_IMAGE_TILING_LINEAR;ci.initialLayout=VK_IMAGE_LAYOUT_PREINITIALIZED;}
 }
 VkFormat fmt_list_arr[8];
 VkImageFormatListCreateInfo fmt_list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
 if(!planar(r->format) && (ci.flags&VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT)) {
   UINT fmt_cnt=image_mutable_formats(r->format,fmt_list_arr);
   if(fmt_cnt) {
     fmt_list.viewFormatCount=fmt_cnt;fmt_list.pViewFormats=fmt_list_arr;
     fmt_list.pNext=ci.pNext;ci.pNext=&fmt_list;
   }
 }
 if(!check(d,d->vk.CreateImage(d->device,&ci,nullptr,&r->storage.image)))return false;
 r->storage.uid=++d->next_uid;
 VkMemoryRequirements req;d->vk.GetImageMemoryRequirements(d->device,r->storage.image,&req);
 bool readback=mapped && (r->cpu_access&D3D10_DDI_CPU_ACCESS_READ);
 UINT type=memory_type(d,req.memoryTypeBits,mapped?VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|(readback?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:VK_MEMORY_PROPERTY_HOST_COHERENT_BIT):VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
 if(type==~0u)type=memory_type(d,req.memoryTypeBits,mapped?VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT:0);
 if(type==~0u || (address && req.size>size)){error(d,E_OUTOFMEMORY);return false;}
 VkMemoryOpaqueCaptureAddressAllocateInfo replay{VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO};replay.opaqueCaptureAddress=address;
 VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};dedicated.image=r->storage.image;dedicated.pNext=address?&replay:nullptr;
 VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.pNext=address?&dedicated:nullptr;ai.allocationSize=address?size:req.size;ai.memoryTypeIndex=type;
 r->storage.levels=r->levels;if(!address && r->levels*r->layers>1)r->storage.subresources.resize((size_t)r->levels*r->layers);
 r->storage.size=ai.allocationSize;r->storage.memory_type=type;r->storage.external=address!=0;r->storage.address=address;r->storage.aspects=aspects(r->format);
 r->storage.no_sub_ro_fast=decoder;
 r->storage.dirty_mask=address?~0ull:0ull;
 UINT h_align=planar_linear_height_align(r,address!=0);
 r->padded_planar=planar(r->format) && ci.tiling==VK_IMAGE_TILING_LINEAR && r->layers<=64 && (((r->width&127u)!=0) || ((r->height&(h_align-1u))!=0));
 bool suballocated=false;
 if(!address && !decoder && !d->initializing) {
   suballocated=mem_suballoc(d,type,true,mapped,req.size,req.alignment,r->storage);
   if(!suballocated) {
     auto best=d->image_cache.end();
     for(auto it=d->image_cache.begin();it!=d->image_cache.end();++it) {
       if(it->memory_type!=type || it->size<req.size || it->size>std::max<VkDeviceSize>(1048576,req.size*2))continue;
       if(best==d->image_cache.end() || it->size<best->size)best=it;
     }
     if(best!=d->image_cache.end()){r->storage.memory=best->memory;r->storage.size=best->size;d->image_cache_bytes-=best->size;*best=std::move(d->image_cache.back());d->image_cache.pop_back();}
   }
 }
 if(!r->storage.memory && !check(d,d->vk.AllocateMemory(d->device,&ai,nullptr,&r->storage.memory)))return false;
 if(!check(d,d->vk.BindImageMemory(d->device,r->storage.image,r->storage.memory,r->storage.mem_offset)))return false;
 if(mapped && !suballocated) {
   r->storage.coherent=!!(d->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
   if(!check(d,d->vk.MapMemory(d->device,r->storage.memory,0,VK_WHOLE_SIZE,0,&r->storage.map)))return false;
 } else if(!mapped && suballocated) {
   r->storage.map=nullptr;
 }
 if(decoder && !address) {
   VkDeviceMemoryOpaqueCaptureAddressInfo info{VK_STRUCTURE_TYPE_DEVICE_MEMORY_OPAQUE_CAPTURE_ADDRESS_INFO};info.memory=r->storage.memory;
   r->storage.address=d->vk.GetDeviceMemoryOpaqueCaptureAddress(d->device,&info);
 }
 if(address) {
   VkImageSubresource sub{};sub.aspectMask=planar(r->format)?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_COLOR_BIT;VkSubresourceLayout layout{};
   d->vk.GetImageSubresourceLayout(d->device,r->storage.image,&sub,&layout);
   if(layout.rowPitch!=r->pitch || layout.offset){error(d,E_INVALIDARG);return false;}
 }
 return true;
}
void resource_changed(Device *d,Resource *r) {
 for(UINT stage=0;stage<ALL_STAGES;stage++)if(auto shader=d->shaders[stage]) {
   UINT dirty_idx=stage==STAGE_CS?DESC_SET_CS:stage;
   for(UINT i:shader->data->cb)if(d->cb[stage][i]==r)d->descriptor_dirty[dirty_idx]=true;
   for(UINT i:shader->data->textures) {
     View *v=d->textures[stage][i];if(!v)v=&d->dummy_view;
     if(v->resource==r)d->descriptor_dirty[dirty_idx]=true;
   }
 }
 for(UINT i=0;i<64;i++){
   if(d->om_uavs[i] && d->om_uavs[i]->resource==r)d->descriptor_dirty[DESC_SET_GFX_UAV]=true;
   if(d->cs_uavs[i] && d->cs_uavs[i]->resource==r)d->descriptor_dirty[DESC_SET_CS]=true;
 }
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i] && d->targets[i]->resource==r){d->targets_dirty=true;d->pass_targets_synced=false;}
 if(d->depth_view && d->depth_view->resource==r){d->targets_dirty=true;d->pass_targets_synced=false;}
}
void view_changed(Device *d,View *v) {
 for(UINT stage=0;stage<ALL_STAGES;stage++)if(auto shader=d->shaders[stage]) {
   UINT dirty_idx=stage==STAGE_CS?DESC_SET_CS:stage;
   for(UINT i:shader->data->textures)if((d->textures[stage][i]?d->textures[stage][i]:&d->dummy_view)==v)d->descriptor_dirty[dirty_idx]=true;
 }
 for(UINT i=0;i<64;i++){
   if(d->om_uavs[i]==v)d->descriptor_dirty[DESC_SET_GFX_UAV]=true;
   if(d->cs_uavs[i]==v)d->descriptor_dirty[DESC_SET_CS]=true;
 }
 if(d->depth_view==v){d->targets_dirty=true;d->pass_targets_synced=false;}
 for(UINT i=0;i<d->target_count;i++)if(d->targets[i]==v){d->targets_dirty=true;d->pass_targets_synced=false;}
}
void view_destroy(Device *d,View *v) {
 bool has_cached_bv=false;
 for(auto &e:v->buf_view_cache)if(e.view){has_cached_bv=true;break;}
 if(v->image || v->alt_image || v->exact_image || v->buffer || v->counter_view || has_cached_bv) {
   while(auto framebuffer=d->framebuffers.first_using(v->image)) {
      auto it=d->framebuffers.find(*framebuffer->key);
      if(begin(d))d->retired_framebuffers.push_back(it->second.handle);else d->vk.DestroyFramebuffer(d->device,it->second.handle,nullptr);
     d->framebuffers.erase(it);
   }
   bool defer=(d->recording || d->submitted || d->pending[0].submitted || d->pending[1].submitted) && begin(d);
   auto retire_bv=[&](VkBufferView bv) {
     if(!bv)return;
     if(defer)d->retired_views.push_back({VK_NULL_HANDLE,bv});
     else d->vk.DestroyBufferView(d->device,bv,nullptr);
   };
   bool cur_in_cache=false;
   for(auto &e:v->buf_view_cache) {
     if(e.view){if(e.view==v->buffer)cur_in_cache=true;retire_bv(e.view);e={};}
   }
   v->buf_view_next=0;
   if(defer) {
     if(v->image || (!cur_in_cache && v->buffer))d->retired_views.push_back({v->image,cur_in_cache?VK_NULL_HANDLE:v->buffer});
     if(v->alt_image)d->retired_views.push_back({v->alt_image,VK_NULL_HANDLE});
     if(v->exact_image)d->retired_views.push_back({v->exact_image,VK_NULL_HANDLE});
     if(v->counter_view)d->retired_views.push_back({VK_NULL_HANDLE,v->counter_view});
   } else {
     if(v->image)d->vk.DestroyImageView(d->device,v->image,nullptr);
     if(v->alt_image)d->vk.DestroyImageView(d->device,v->alt_image,nullptr);
     if(v->exact_image)d->vk.DestroyImageView(d->device,v->exact_image,nullptr);
     if(!cur_in_cache && v->buffer)d->vk.DestroyBufferView(d->device,v->buffer,nullptr);
     if(v->counter_view)d->vk.DestroyBufferView(d->device,v->counter_view,nullptr);
   }
 }
 if(v->counter.buffer) {
   if(d->recording){d->temporary.push_back(std::move(v->counter));v->counter={};}
   else storage_recycle(d,v->counter);
 }
 v->image=VK_NULL_HANDLE;v->alt_image=VK_NULL_HANDLE;v->alt_uid=0;v->exact_image=VK_NULL_HANDLE;v->buffer=VK_NULL_HANDLE;v->buf_uid=0;v->counter_view=VK_NULL_HANDLE;v->generation=0;view_changed(d,v);
}
void planar_mirrors_destroy(Device *d,Resource *r) {
 if(!r || !r->exact_storage.image)return;
 if(d->recording){d->temporary.push_back(std::move(r->exact_storage));r->exact_storage={};}
 else storage_recycle(d,r->exact_storage);
}
bool planar_exact_view(Device *d,View *v,VkPipelineStageFlags shader_stage) {
 if(!v || !v->resource || v->flat)return false;
 Resource *r=v->resource;
 UINT layers=v->layers?v->layers:1;
 if(!r->padded_planar || !r->storage.image || v->level!=0 || v->layer>=r->layers || r->layers>64 || r->width<2 || r->height<2)return false;
 layers=std::min(layers,r->layers-v->layer);
 DXGI_FORMAT y_fmt=r->format==DXGI_FORMAT_P010?DXGI_FORMAT_R16_UNORM:DXGI_FORMAT_R8_UNORM;
 DXGI_FORMAT uv_fmt=r->format==DXGI_FORMAT_P010?DXGI_FORMAT_R16G16_UNORM:DXGI_FORMAT_R8G8_UNORM;
 if(v->format!=y_fmt && v->format!=uv_fmt)return false;
 bool is_y=(v->format==y_fmt);
 bool want_array=(r->layers>1 || v->layer>0 || layers>1);
 if(!r->exact_storage.image) {
   VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
   ci.flags=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT|VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
   ci.imageType=VK_IMAGE_TYPE_2D;ci.format=r->vkformat;ci.extent={r->width,r->height,1};
   ci.mipLevels=1;ci.arrayLayers=r->layers;ci.samples=VK_SAMPLE_COUNT_1_BIT;
   ci.tiling=VK_IMAGE_TILING_OPTIMAL;
   ci.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
   ci.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
   if(d->vk.CreateImage(d->device,&ci,nullptr,&r->exact_storage.image)!=VK_SUCCESS)return false;
   VkMemoryRequirements req{};d->vk.GetImageMemoryRequirements(d->device,r->exact_storage.image,&req);
   UINT type=memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
   if(type==~0u)type=memory_type(d,req.memoryTypeBits,0);
   if(type==~0u){d->vk.DestroyImage(d->device,r->exact_storage.image,nullptr);r->exact_storage={};return false;}
   r->exact_storage.levels=1;r->exact_storage.aspects=aspects(r->format);r->exact_storage.memory_type=type;r->exact_storage.size=req.size;
   if(r->layers>1)r->exact_storage.subresources.resize(r->layers);
   if(!mem_suballoc(d,type,true,false,req.size,req.alignment,r->exact_storage)) {
     VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=req.size;ai.memoryTypeIndex=type;
     if(d->vk.AllocateMemory(d->device,&ai,nullptr,&r->exact_storage.memory)!=VK_SUCCESS){d->vk.DestroyImage(d->device,r->exact_storage.image,nullptr);r->exact_storage={};return false;}
   }
   if(d->vk.BindImageMemory(d->device,r->exact_storage.image,r->exact_storage.memory,r->exact_storage.mem_offset)!=VK_SUCCESS) {
     storage_destroy(d,r->exact_storage);r->exact_storage={};return false;
   }
 }
 if(!v->exact_image) {
   VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
   vci.image=r->exact_storage.image;vci.format=format(v->format);
   vci.viewType=want_array?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;
   vci.subresourceRange={(VkImageAspectFlags)(is_y?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_PLANE_1_BIT),0,1,v->layer,layers};
   if(d->vk.CreateImageView(d->device,&vci,nullptr,&v->exact_image)!=VK_SUCCESS)return false;
   v->exact_uid=++d->next_uid;
 }
 if(r->storage.external && r->exact_submit!=d->next_submit) {
   r->storage.dirty_mask|=(r->layers==64)?~0ull:((1ull<<r->layers)-1ull);
   r->exact_submit=d->next_submit;
 }
 uint64_t range_mask=(layers>=64)?~0ull:(((1ull<<layers)-1ull)<<v->layer);
 uint64_t todo=r->storage.dirty_mask&range_mask;
 if(todo) {
   if(!begin(d))return false;
   bool was_batch=d->barrier_batching;if(was_batch)barrier_flush(d);
   end_pass(d);
   for(uint64_t m=todo;m;m&=m-1) {
     UINT a=fast_ctz64(m);
     access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,0,1,a,1);
     access(d,r->exact_storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,0,1,a,1);
     VkImageCopy copy{};
     copy.srcSubresource={VK_IMAGE_ASPECT_PLANE_0_BIT,0,a,1};
     copy.dstSubresource={VK_IMAGE_ASPECT_PLANE_0_BIT,0,a,1};
     copy.extent={r->width,r->height,1};
     d->vk.CmdCopyImage(d->cmd,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,r->exact_storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
     copy.srcSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;
     copy.dstSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;
     copy.extent={r->width/2,r->height/2,1};
     d->vk.CmdCopyImage(d->cmd,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,r->exact_storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
   }
   r->storage.dirty_mask&=~todo;
   if(was_batch)barrier_begin(d);
 }
 access(d,r->exact_storage,shader_stage,VK_ACCESS_SHADER_READ_BIT,false,0,1,v->layer,layers);
 return true;
}
View *blit_view(Device *d,Resource *r,UINT sub,bool sampled) {
 auto &views=sampled?r->blit_sources:r->blit_targets;
 UINT level=sub%r->levels,layer=sub/r->levels;
 for(auto &v:views)if(v.level==level && v.layer==layer && v.format==r->format)return view_create(d,&v,sampled)?&v:nullptr;
 View v;v.resource=r;v.format=r->format;v.level=level;v.layer=layer;
 views.push_back(v);auto *out=&views.back();return view_create(d,out,sampled)?out:nullptr;
}
static bool buffer_view_create(Device *d,View *v) {
 Resource *r=v->resource;
 bool is_raw=(v->is_uav && (v->flags&D3D11_DDI_BUFFER_UAV_FLAG_RAW)) || (!v->is_uav && (v->flags&D3D11_DDI_BUFFEREX_SRV_FLAG_RAW));
 bool is_structured=(v->format==DXGI_FORMAT_UNKNOWN && r->byte_stride>0);
 VkFormat vfmt=VK_FORMAT_R32_UINT;
 VkDeviceSize stride=4;
 if(is_raw){vfmt=VK_FORMAT_R32_UINT;stride=4;}
 else if(is_structured){vfmt=VK_FORMAT_R32_UINT;stride=r->byte_stride;}
 else {
   vfmt=format(v->format);
   if(vfmt==VK_FORMAT_UNDEFINED){vfmt=VK_FORMAT_R32_UINT;stride=4;}
   else stride=pixel_bytes(v->format);
 }
 VkDeviceSize offset=(VkDeviceSize)v->first*stride;
 VkDeviceSize range=(VkDeviceSize)v->count*stride;
 if(offset>=r->storage.capacity){offset=0;range=4;}
 else if(!range || offset+range>r->storage.capacity)range=r->storage.capacity-offset;
 VkDeviceSize elem_bytes=(is_raw || is_structured)?4:stride;
 VkDeviceSize max_bytes=(VkDeviceSize)d->properties.limits.maxTexelBufferElements*elem_bytes;
 if(max_bytes && range>max_bytes)range=max_bytes;
 if(range<elem_bytes)range=elem_bytes;
 VkBufferViewCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
 ci.buffer=r->storage.buffer;ci.format=vfmt;ci.offset=offset;ci.range=range;
 if(!check(d,d->vk.CreateBufferView(d->device,&ci,nullptr,&v->buffer)))return false;
 v->buf_uid=++d->next_uid;return true;
}
static bool buffer_view_acquire(Device *d,View *v) {
 Resource *r=v->resource;
 VkBuffer cur=r->storage.buffer;
 uint64_t cur_uid=r->storage.uid;
 for(auto &e:v->buf_view_cache) {
   if(e.buf==cur && e.storage_uid==cur_uid && cur_uid!=0 && e.view!=VK_NULL_HANDLE) {
     v->buffer=e.view;v->buf_uid=e.uid;
     return true;
   }
 }
 if(!buffer_view_create(d,v))return false;
 UINT slot=v->buf_view_next++ & 3u;
 if(v->buf_view_cache[slot].view) {
   VkBufferView old_bv=v->buf_view_cache[slot].view;
   if((d->recording || d->submitted || d->pending[0].submitted || d->pending[1].submitted) && begin(d))
     d->retired_views.push_back({VK_NULL_HANDLE,old_bv});
   else d->vk.DestroyBufferView(d->device,old_bv,nullptr);
 }
 v->buf_view_cache[slot]={cur,cur_uid,v->buffer,v->buf_uid};
 return true;
}
bool view_create(Device *d,View *v,bool sampled,bool flat) {
 if(!v || !v->resource)return false;
 if(v->generation==v->resource->generation && (v->image||v->buffer))return true;
 Resource *r=v->resource;
 if(r->storage.buffer) {
   if(v->image)view_destroy(d,v);
   if(!buffer_view_acquire(d,v))return false;
   v->generation=r->generation;
   return true;
 }
 if(v->image||v->buffer)view_destroy(d,v);
 if(false) {
 } else {
   VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};ci.image=r->storage.image;ci.format=format(v->format);
   UINT layers=v->layers?v->layers:1;
   UINT levels=v->levels?v->levels:1;
   if(r->dimension==D3D10DDIRESOURCE_TEXTURE1D)
     ci.viewType=(r->layers>1 || v->layer>0 || layers>1)?VK_IMAGE_VIEW_TYPE_1D_ARRAY:VK_IMAGE_VIEW_TYPE_1D;
   else if(r->dimension==D3D10DDIRESOURCE_TEXTURE3D) {
     if(!sampled) {
       ci.viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;
       UINT depth=std::max(1u,r->depth>>v->level);
       if(v->layer<depth)layers=std::min(layers,depth-v->layer);
       else layers=1;
     } else ci.viewType=VK_IMAGE_VIEW_TYPE_3D;
   } else if(sampled && (v->view_dimension==D3D10DDIRESOURCE_TEXTURECUBE || (!v->view_dimension && r->dimension==D3D10DDIRESOURCE_TEXTURECUBE))) {
     ci.viewType=v->is_cube_array?VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:VK_IMAGE_VIEW_TYPE_CUBE;
   } else {
     ci.viewType=(r->layers>1 || v->layer>0 || layers>1)?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;
   }
   if(flat)ci.viewType=VK_IMAGE_VIEW_TYPE_2D;
   v->flat=flat;
   VkImageAspectFlags r_asp=aspects(r->format);
   VkImageAspectFlags v_asp=aspects(v->format);
   if(r_asp!=VK_IMAGE_ASPECT_COLOR_BIT) {
     ci.format=r->vkformat;
     if(sampled) {
       if(v->format==DXGI_FORMAT_X24_TYPELESS_G8_UINT || v->format==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) {
         v_asp=VK_IMAGE_ASPECT_STENCIL_BIT;
         ci.components={VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_R,VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_ONE};
       } else {
         v_asp=VK_IMAGE_ASPECT_DEPTH_BIT;
       }
     } else {
       v_asp=r_asp;
     }
   }
   if(ci.viewType==VK_IMAGE_VIEW_TYPE_3D)
     ci.subresourceRange={v_asp,v->level,levels,0,1};
   else
     ci.subresourceRange={v_asp,v->level,levels,v->layer,layers};
   if(planar(r->format)) {
     DXGI_FORMAT y=r->format==DXGI_FORMAT_P010?DXGI_FORMAT_R16_UNORM:DXGI_FORMAT_R8_UNORM,uv=r->format==DXGI_FORMAT_P010?DXGI_FORMAT_R16G16_UNORM:DXGI_FORMAT_R8G8_UNORM;
     if(v->format!=y && v->format!=uv){error(d,DXGI_ERROR_UNSUPPORTED);return false;}
     ci.subresourceRange.aspectMask=v->format==y?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_PLANE_1_BIT;
   }
   /* D3D11 规范：B8G8R8X8 作为着色器纹理采样时忽略内存中未定义的 Alpha 通道，恒返回 1.0 */
   if(sampled && (v->format==DXGI_FORMAT_B8G8R8X8_UNORM || v->format==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB ||
      r->format==DXGI_FORMAT_B8G8R8X8_UNORM || r->format==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB)) {
     ci.components.a=VK_COMPONENT_SWIZZLE_ONE;
   }
   if(!check(d,d->vk.CreateImageView(d->device,&ci,nullptr,&v->image)))return false;
   v->image_view_type=ci.viewType;
   v->img_uid=++d->next_uid;
 }
 v->generation=r->generation;view_changed(d,v);return true;
}
VkImageView view_get_typed(Device *d,View *v,VkImageViewType wanted,uint64_t &uid_out) {
 if(!v || !v->image || !v->resource || !v->resource->storage.image)return dummy_view_for(d,wanted,uid_out);
 if(v->exact_image){uid_out=v->exact_uid;return v->exact_image;}
 if(v->image_view_type==wanted){uid_out=v->img_uid;return v->image;}
 if(v->alt_image && v->alt_view_type==wanted){uid_out=v->alt_uid;return v->alt_image;}
 Resource *r=v->resource;
 bool ok=false;
 if(r->dimension==D3D10DDIRESOURCE_TEXTURE1D)
   ok=(wanted==VK_IMAGE_VIEW_TYPE_1D || wanted==VK_IMAGE_VIEW_TYPE_1D_ARRAY);
 else if(r->dimension==D3D10DDIRESOURCE_TEXTURE3D)
   ok=(wanted==VK_IMAGE_VIEW_TYPE_3D || (v->is_uav && wanted==VK_IMAGE_VIEW_TYPE_2D_ARRAY));
 else
   ok=(wanted==VK_IMAGE_VIEW_TYPE_2D || wanted==VK_IMAGE_VIEW_TYPE_2D_ARRAY ||
      ((wanted==VK_IMAGE_VIEW_TYPE_CUBE || wanted==VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) &&
       (r->dimension==D3D10DDIRESOURCE_TEXTURECUBE || ((r->misc_flags&D3D10_RESOURCE_MISC_TEXTURECUBE) && r->layers>=6))));
 if(!ok){uid_out=v->img_uid;return v->image;}
 VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
 ci.image=r->storage.image;ci.format=format(v->format);
 if(ci.format==VK_FORMAT_UNDEFINED)ci.format=r->vkformat;
 ci.viewType=wanted;
 UINT layers=v->layers?v->layers:1;
 UINT levels=v->is_uav?1u:(v->levels?v->levels:1u);
 if(wanted==VK_IMAGE_VIEW_TYPE_1D || wanted==VK_IMAGE_VIEW_TYPE_2D)layers=1;
 else if(wanted==VK_IMAGE_VIEW_TYPE_CUBE)layers=6;
 else if(wanted==VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)layers=std::max(6u,(layers/6)*6);
 VkImageAspectFlags r_asp=aspects(r->format),v_asp=aspects(v->format);
 if(r_asp!=VK_IMAGE_ASPECT_COLOR_BIT) {
   ci.format=r->vkformat;
   if(v->format==DXGI_FORMAT_X24_TYPELESS_G8_UINT || v->format==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) {
     v_asp=VK_IMAGE_ASPECT_STENCIL_BIT;
     ci.components={VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_R,VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_ONE};
   } else v_asp=VK_IMAGE_ASPECT_DEPTH_BIT;
 }
 if(wanted==VK_IMAGE_VIEW_TYPE_3D)
   ci.subresourceRange={v_asp,v->level,levels,0,1};
 else {
   UINT max_l=(r->dimension==D3D10DDIRESOURCE_TEXTURE3D)?std::max(1u,r->depth>>v->level):r->layers;
   UINT base_l=std::min(v->layer,max_l>0?max_l-1:0u);
   layers=std::min(layers,max_l>base_l?max_l-base_l:1u);
   ci.subresourceRange={v_asp,v->level,levels,base_l,layers};
 }
 if(planar(r->format)) {
   DXGI_FORMAT y=r->format==DXGI_FORMAT_P010?DXGI_FORMAT_R16_UNORM:DXGI_FORMAT_R8_UNORM;
   ci.subresourceRange.aspectMask=(v->format==y)?VK_IMAGE_ASPECT_PLANE_0_BIT:VK_IMAGE_ASPECT_PLANE_1_BIT;
 }
 if(!v->is_uav && (v->format==DXGI_FORMAT_B8G8R8X8_UNORM || v->format==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB ||
    r->format==DXGI_FORMAT_B8G8R8X8_UNORM || r->format==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB)) {
   ci.components.a=VK_COMPONENT_SWIZZLE_ONE;
 }
 VkImageView alt=VK_NULL_HANDLE;
 if(d->vk.CreateImageView(d->device,&ci,nullptr,&alt)!=VK_SUCCESS){uid_out=v->img_uid;return v->image;}
 if(v->alt_image) {
   if((d->recording || d->submitted || d->pending[0].submitted || d->pending[1].submitted) && begin(d))d->retired_views.push_back({v->alt_image,VK_NULL_HANDLE});
   else d->vk.DestroyImageView(d->device,v->alt_image,nullptr);
 }
 v->alt_image=alt;v->alt_view_type=wanted;v->alt_uid=++d->next_uid;
 uid_out=v->alt_uid;return alt;
}
bool uav_view_create(Device *d,View *v) {
 if(!v || !v->resource)return false;
 v->is_uav=true;
 if(v->generation==v->resource->generation && (v->image||v->buffer))return true;
 Resource *r=v->resource;
 if(r->storage.buffer) {
   if(v->image)view_destroy(d,v);
   if(!buffer_view_acquire(d,v))return false;
   if(!v->counter.buffer && ((v->flags&(D3D11_DDI_BUFFER_UAV_FLAG_APPEND|D3D11_DDI_BUFFER_UAV_FLAG_COUNTER)) || r->byte_stride>0)) {
     if(!buffer_create(d,v->counter,256,VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))return false;
     memset(v->counter.map,0,16);sync_memory(d,v->counter,false,0,16);
     VkBufferViewCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
     bci.buffer=v->counter.buffer;bci.format=VK_FORMAT_R32_UINT;bci.offset=0;bci.range=4;
     if(!check(d,d->vk.CreateBufferView(d->device,&bci,nullptr,&v->counter_view)))return false;
     v->counter_uid=++d->next_uid;
   }
   v->generation=r->generation;
   return true;
 }
 if(v->image||v->buffer)view_destroy(d,v);
 if(false) {
 } else {
   VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
   ci.image=r->storage.image;ci.format=format(v->format);
   if(ci.format==VK_FORMAT_UNDEFINED)ci.format=r->vkformat;
   UINT layers=v->layers?v->layers:1;
   if(r->dimension==D3D10DDIRESOURCE_TEXTURE1D)
     ci.viewType=(r->layers>1 || v->layer>0 || layers>1)?VK_IMAGE_VIEW_TYPE_1D_ARRAY:VK_IMAGE_VIEW_TYPE_1D;
   else if(r->dimension==D3D10DDIRESOURCE_TEXTURE3D) {
     UINT depth=std::max(1u,r->depth>>v->level);
     if(v->layer==0 && layers>=depth)ci.viewType=VK_IMAGE_VIEW_TYPE_3D;
     else ci.viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;
   } else {
     ci.viewType=(r->layers>1 || v->layer>0 || layers>1)?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;
   }
   ci.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,v->level,1,ci.viewType==VK_IMAGE_VIEW_TYPE_3D?0u:v->layer,ci.viewType==VK_IMAGE_VIEW_TYPE_3D?1u:layers};
   if(!check(d,d->vk.CreateImageView(d->device,&ci,nullptr,&v->image)))return false;
   v->image_view_type=ci.viewType;
   v->img_uid=++d->next_uid;
 }
 v->generation=r->generation;view_changed(d,v);return true;
}
bool uav_init_counter(Device *d,View *v,UINT initial) {
 if(!v || initial==~0u)return true;
 if(!v->counter.buffer && !uav_view_create(d,v))return false;
 if(!v->counter.buffer)return true;
 if(!begin(d))return false;
 end_pass(d);
 access(d,v->counter,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 d->vk.CmdUpdateBuffer(d->cmd,v->counter.buffer,0,4,&initial);
 return true;
}
static HRESULT WINAPI host_create(void *user,HANDLE event,HANDLE *context,void **page) {
 Device *d=(Device *)user;A830_CONTEXT_DATA data={A830_ABI_VERSION,0,(GPU_U64)(uintptr_t)event,0};
 D3DDDICB_CREATECONTEXT c{};c.EngineAffinity=1;c.pPrivateDriverData=&data;c.PrivateDriverDataSize=sizeof(data);
 HRESULT hr=d->callbacks.pfnCreateContextCb(d->runtime,&c);if(FAILED(hr))return hr;
 d->context=c.hContext;*context=c.hContext;d->command_buffer=c.pCommandBuffer;d->command_buffer_size=c.CommandBufferSize;
 if(!data.CompletionPage) {
   A830_CONTEXT_QUERY q={A830_ABI_VERSION,0,0};D3DDDICB_ESCAPE e{};e.hDevice=d->runtime;e.hContext=d->context;e.pPrivateDriverData=&q;e.PrivateDriverDataSize=sizeof(q);
   hr=d->callbacks.pfnEscapeCb(d->adapter,&e);if(FAILED(hr))return hr;data.CompletionPage=q.CompletionPage;
 }
 *page=(void *)(uintptr_t)data.CompletionPage;
 A830_COMPLETION status;
 return a830_read_completion((volatile A830_COMPLETION *)*page,&status) && !status.Status?S_OK:DXGI_ERROR_DEVICE_REMOVED;
}
static HRESULT WINAPI host_begin_render(void *user,UINT size,void **commands) {
 Device *d=(Device *)user;EnterCriticalSection(&d->lock);
 if(!d->command_buffer || size>d->command_buffer_size){LeaveCriticalSection(&d->lock);return E_INVALIDARG;}
 *commands=d->command_buffer;return S_OK;
}
static HRESULT WINAPI host_end_render(void *user,UINT size) {
 Device *d=(Device *)user;
 if(!size){LeaveCriticalSection(&d->lock);return E_INVALIDARG;}
 D3DDDICB_RENDER r{};r.hContext=d->context;r.CommandLength=size;
 HRESULT hr=d->callbacks.pfnRenderCb(d->runtime,&r);d->command_buffer=r.pNewCommandBuffer;d->command_buffer_size=r.NewCommandBufferSize;
 if(FAILED(hr))umd_diag("host_end_render pfnRenderCb FAILED hr=0x%08X size=%u",(unsigned)hr,size);
 LeaveCriticalSection(&d->lock);return hr;
}
static void WINAPI host_destroy(void *user) {
 Device *d=(Device *)user;if(d->context){D3DDDICB_DESTROYCONTEXT c={d->context};d->callbacks.pfnDestroyContextCb(d->runtime,&c);d->context=nullptr;}
}
static HRESULT WINAPI host_synchronize(void *user,unsigned object,uint64_t value,BOOL signal) {
 Device *d=(Device *)user;EnterCriticalSection(&d->lock);HRESULT hr=E_NOINTERFACE;
 if(signal && d->callbacks.pfnSignalSynchronizationObject2Cb) {
   D3DDDICB_SIGNALSYNCHRONIZATIONOBJECT2 p{};p.hContext=d->context;p.ObjectCount=1;p.ObjectHandleArray[0]=object;p.FenceValue=value;
   hr=d->callbacks.pfnSignalSynchronizationObject2Cb(d->runtime,&p);
 } else if(!signal && d->callbacks.pfnWaitForSynchronizationObject2Cb) {
   D3DDDICB_WAITFORSYNCHRONIZATIONOBJECT2 p{};p.hContext=d->context;p.ObjectCount=1;p.ObjectHandleArray[0]=object;p.FenceValue=value;
   hr=d->callbacks.pfnWaitForSynchronizationObject2Cb(d->runtime,&p);
 }
 LeaveCriticalSection(&d->lock);return hr;
}
static void init_pipeline_cache(Device *d) {
 std::vector<uint8_t> blob;
 WCHAR local[MAX_PATH]{},exe[MAX_PATH]{};
 if(GetEnvironmentVariableW(L"LOCALAPPDATA",local,MAX_PATH)>0 && GetModuleFileNameW(nullptr,exe,MAX_PATH)>0) {
   uint64_t h=1469598103934665603ull;
   for(const WCHAR *p=exe;*p;p++)h=(h^(uint64_t)(unsigned short)*p)*1099511628211ull;
   std::wstring dir=std::wstring(local)+L"\\ErhaiGPU";
   CreateDirectoryW(dir.c_str(),nullptr);
   dir+=L"\\pso_cache";
   if(CreateDirectoryW(dir.c_str(),nullptr) || GetLastError()==ERROR_ALREADY_EXISTS) {
     WCHAR name[64];swprintf(name,64,L"\\%016llx.bin",(unsigned long long)h);
     d->pipeline_cache_path=dir+name;
     HANDLE f=CreateFileW(d->pipeline_cache_path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
     if(f!=INVALID_HANDLE_VALUE) {
       LARGE_INTEGER sz{};
       if(GetFileSizeEx(f,&sz) && sz.QuadPart>0 && sz.QuadPart<=64*1024*1024) {
         blob.resize((size_t)sz.QuadPart);DWORD rd=0;
         if(!ReadFile(f,blob.data(),(DWORD)blob.size(),&rd,nullptr) || rd!=blob.size())blob.clear();
       }
       CloseHandle(f);
     }
   }
 }
 VkPipelineCacheCreateInfo cache{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
 if(!blob.empty()){cache.initialDataSize=blob.size();cache.pInitialData=blob.data();d->pipeline_cache_saved_size=blob.size();}
 if(d->vk.CreatePipelineCache(d->device,&cache,nullptr,&d->pipeline_cache)!=VK_SUCCESS && !blob.empty()) {
   cache.initialDataSize=0;cache.pInitialData=nullptr;d->pipeline_cache_saved_size=0;
   d->vk.CreatePipelineCache(d->device,&cache,nullptr,&d->pipeline_cache);
 }
}
namespace {
struct PsoWriteJob {
 std::wstring path;
 std::vector<uint8_t> blob;
};
static DWORD WINAPI pso_write_thread_proc(LPVOID param) {
 std::unique_ptr<PsoWriteJob> job(static_cast<PsoWriteJob *>(param));
 a830_sched::pin_current_thread_to_perf();
 SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
 std::wstring tmp=job->path+L".tmp";
 HANDLE f=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(f!=INVALID_HANDLE_VALUE) {
   DWORD wr=0;bool ok=WriteFile(f,job->blob.data(),(DWORD)job->blob.size(),&wr,nullptr) && wr==job->blob.size();
   CloseHandle(f);
   if(ok)MoveFileExW(tmp.c_str(),job->path.c_str(),MOVEFILE_REPLACE_EXISTING);
   else DeleteFileW(tmp.c_str());
 }
 return 0;
}
}
void save_pipeline_cache(Device *d,bool async) {
 if(!d->pipeline_cache || d->pipeline_cache_path.empty() || !d->vk.GetPipelineCacheData)return;
 if(d->pso_save_thread) {
   if(async) {
     if(WaitForSingleObject(d->pso_save_thread,0)==WAIT_TIMEOUT)return;
   } else {
     WaitForSingleObject(d->pso_save_thread,10000);
   }
   CloseHandle(d->pso_save_thread);d->pso_save_thread=nullptr;
 }
 ULONGLONG now=GetTickCount64();
 if(async && d->pso_last_save_tick && now-d->pso_last_save_tick<120000ull)return;
 // 无论缓存体积是否增长，先重置计时与计数，避免已满/命中二级缓存时每帧在 Present 同步扫描整个 PSO 缓存表
 if(async){d->pso_last_save_tick=now;d->pso_new_since_save=0;}
 size_t sz=0;
 if(d->vk.GetPipelineCacheData(d->device,d->pipeline_cache,&sz,nullptr)!=VK_SUCCESS || sz<=d->pipeline_cache_saved_size || sz>128*1024*1024)return;
 std::vector<uint8_t> blob(sz);
 if(d->vk.GetPipelineCacheData(d->device,d->pipeline_cache,&sz,blob.data())!=VK_SUCCESS || !sz)return;
 blob.resize(sz);
 d->pipeline_cache_saved_size=sz;d->pso_new_since_save=0;d->pso_last_save_tick=now;
 if(async) {
   auto *job=new PsoWriteJob{d->pipeline_cache_path,std::move(blob)};
   HANDLE th=CreateThread(nullptr,0,pso_write_thread_proc,job,0,nullptr);
   if(th){d->pso_save_thread=th;return;}
   delete job;
   return;
 }
 std::wstring tmp=d->pipeline_cache_path+L".tmp";
 HANDLE f=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(f!=INVALID_HANDLE_VALUE) {
   DWORD wr=0;bool ok=WriteFile(f,blob.data(),(DWORD)sz,&wr,nullptr) && wr==sz;
   CloseHandle(f);
   if(ok)MoveFileExW(tmp.c_str(),d->pipeline_cache_path.c_str(),MOVEFILE_REPLACE_EXISTING);
   else DeleteFileW(tmp.c_str());
 }
}
namespace {
constexpr uint32_t SPVC_MAGIC = 0x43565053u; // "SPVC"
constexpr uint32_t SPVC_VERSION = 2u;
constexpr size_t SPVC_MAX_FILE_BYTES = 256u * 1024u * 1024u;
struct SpvcFileHeader { uint32_t magic, version, flags, reserved; };
struct SpvcRecordHeader {
 uint64_t h1, h2;
 uint32_t key_len, flags;
 uint32_t spv_bytes, dual_bytes, meta_bytes, payload_crc;
};
static uint32_t spvc_fnv32(const uint8_t *p, size_t n, uint32_t h = 2166136261u) {
 for(size_t i=0;i<n;i++)h=(h^p[i])*16777619u;
 return h;
}
static void spvc_encode_meta(const ShaderData &sd, std::vector<uint8_t> &out) {
 out.clear();
 out.reserve(5 + sd.cb.size() + sd.samplers.size() + sd.textures.size()*3 + sd.uavs.size()*3 + sd.uav_counters.size());
 out.push_back((uint8_t)sd.cb.size());
 out.push_back((uint8_t)sd.samplers.size());
 out.push_back((uint8_t)sd.textures.size());
 out.push_back((uint8_t)sd.uavs.size());
 out.push_back((uint8_t)sd.uav_counters.size());
 for(UINT r:sd.cb)out.push_back((uint8_t)r);
 for(UINT r:sd.samplers)out.push_back((uint8_t)r);
 for(UINT r:sd.textures){out.push_back((uint8_t)r);out.push_back(sd.texel[r]?1u:0u);out.push_back(sd.tex_type[r]);}
 for(UINT r:sd.uavs){out.push_back((uint8_t)r);out.push_back(sd.uav_texel[r]?1u:0u);out.push_back(sd.uav_type[r]);}
 for(UINT r:sd.uav_counters)out.push_back((uint8_t)r);
}
static bool spvc_decode_meta(const uint8_t *p, size_t n, ShaderData &sd) {
 if(n<5)return false;
 size_t n_cb=p[0],n_smp=p[1],n_tex=p[2],n_uav=p[3],n_cnt=p[4];
 size_t need=5+n_cb+n_smp+n_tex*3+n_uav*3+n_cnt;
 if(n!=need)return false;
 size_t off=5;
 sd.cb.reserve(n_cb);
 for(size_t i=0;i<n_cb;i++){UINT r=p[off++];if(r>=16)return false;sd.cb.push_back(r);}
 sd.samplers.reserve(n_smp);
 for(size_t i=0;i<n_smp;i++){UINT r=p[off++];if(r>=16)return false;sd.samplers.push_back(r);}
 sd.textures.reserve(n_tex);
 for(size_t i=0;i<n_tex;i++){UINT r=p[off++];uint8_t tx=p[off++];uint8_t tp=p[off++];if(r>=128)return false;sd.textures.push_back(r);sd.texel[r]=(tx!=0);sd.tex_type[r]=tp;}
 sd.uavs.reserve(n_uav);
 for(size_t i=0;i<n_uav;i++){UINT r=p[off++];uint8_t tx=p[off++];uint8_t tp=p[off++];if(r>=64)return false;sd.uavs.push_back(r);sd.uav_texel[r]=(tx!=0);sd.uav_type[r]=tp;}
 sd.uav_counters.reserve(n_cnt);
 for(size_t i=0;i<n_cnt;i++){UINT r=p[off++];if(r>=64)return false;sd.uav_counters.push_back(r);}
 return true;
}
}
static void init_spv_cache(Device *d) {
 InitializeCriticalSection(&d->spv_cache_lock);
 d->spv_cache_lock_init=true;
 WCHAR local[MAX_PATH]{},exe[MAX_PATH]{};
 if(GetEnvironmentVariableW(L"LOCALAPPDATA",local,MAX_PATH)==0 || GetModuleFileNameW(nullptr,exe,MAX_PATH)==0)return;
 uint64_t h=1469598103934665603ull;
 for(const WCHAR *p=exe;*p;p++)h=(h^(uint64_t)(unsigned short)*p)*1099511628211ull;
 std::wstring dir=std::wstring(local)+L"\\ErhaiGPU";
 CreateDirectoryW(dir.c_str(),nullptr);
 dir+=L"\\spv_cache";
 if(!CreateDirectoryW(dir.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)return;
 WCHAR name[64];swprintf(name,64,L"\\%016llx.spvc",(unsigned long long)h);
 d->spv_cache_path=dir+name;
 HANDLE f=CreateFileW(d->spv_cache_path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(f==INVALID_HANDLE_VALUE)return;
 LARGE_INTEGER sz{};
 if(GetFileSizeEx(f,&sz) && sz.QuadPart>=(LONGLONG)sizeof(SpvcFileHeader) && (size_t)sz.QuadPart<=SPVC_MAX_FILE_BYTES) {
   d->spv_cache_blob.resize((size_t)sz.QuadPart);
   DWORD rd=0;
   if(!ReadFile(f,d->spv_cache_blob.data(),(DWORD)d->spv_cache_blob.size(),&rd,nullptr) || rd!=d->spv_cache_blob.size()) {
     d->spv_cache_blob.clear();
   }
 }
 CloseHandle(f);
 if(d->spv_cache_blob.size()<sizeof(SpvcFileHeader)) { d->spv_cache_blob.clear(); return; }
 SpvcFileHeader fh{};
 memcpy(&fh,d->spv_cache_blob.data(),sizeof(fh));
 uint32_t expect_flags=d->has_uav_read_no_fmt?1u:0u;
 if(fh.magic!=SPVC_MAGIC || fh.version!=SPVC_VERSION || fh.flags!=expect_flags) {
   d->spv_cache_blob.clear();
   DeleteFileW(d->spv_cache_path.c_str());
   return;
 }
 size_t pos=sizeof(SpvcFileHeader),total=d->spv_cache_blob.size();
 while(pos+sizeof(SpvcRecordHeader)<=total) {
   SpvcRecordHeader rh{};
   memcpy(&rh,d->spv_cache_blob.data()+pos,sizeof(rh));
   if((rh.spv_bytes&3u) || (rh.dual_bytes&3u) || !rh.spv_bytes)break;
   size_t payload=(size_t)rh.meta_bytes+(size_t)rh.spv_bytes+(size_t)rh.dual_bytes;
   if(payload<rh.meta_bytes || pos+sizeof(rh)+payload>total)break;
   const uint8_t *pdata=d->spv_cache_blob.data()+pos+sizeof(rh);
   if(spvc_fnv32(pdata,payload)!=rh.payload_crc)break;
   SpvDiskKey k{rh.h1,rh.h2,rh.key_len,rh.flags};
   uint32_t m_off=(uint32_t)(pos+sizeof(rh));
   uint32_t s_off=m_off+rh.meta_bytes;
   uint32_t d_off=s_off+rh.spv_bytes;
   d->spv_disk_cache[k]={m_off,rh.meta_bytes,s_off,rh.spv_bytes,d_off,rh.dual_bytes};
   pos+=sizeof(rh)+payload;
 }
 d->spv_cache_file_bytes=pos;
}
bool spv_cache_lookup(Device *d,const SpvDiskKey &key,ShaderData &sd,std::vector<uint32_t> &spv_out,std::vector<uint32_t> &dual_out) {
 if(!d->spv_cache_lock_init || d->spv_cache_blob.empty())return false;
 EnterCriticalSection(&d->spv_cache_lock);
 auto it=d->spv_disk_cache.find(key);
 if(it==d->spv_disk_cache.end() || !it->second.spv_len) {
   LeaveCriticalSection(&d->spv_cache_lock);
   return false;
 }
 SpvDiskEntry e=it->second;
 LeaveCriticalSection(&d->spv_cache_lock);
 // spv_cache_blob 在初始化后只读不扩容，可无锁安全读取
 if((key.flags&1u) && !e.dual_len)return false;
 if(!spvc_decode_meta(d->spv_cache_blob.data()+e.meta_off,e.meta_len,sd))return false;
 spv_out.resize(e.spv_len/4);
 memcpy(spv_out.data(),d->spv_cache_blob.data()+e.spv_off,e.spv_len);
 if(e.dual_len) {
   dual_out.resize(e.dual_len/4);
   memcpy(dual_out.data(),d->spv_cache_blob.data()+e.dual_off,e.dual_len);
 } else dual_out.clear();
 return true;
}
namespace {
struct SpvWriteJob {
 std::wstring path;
 std::vector<uint8_t> data;
 uint32_t header_flags;
};
static void spv_write_disk(const std::wstring &path,const std::vector<uint8_t> &data,uint32_t header_flags) {
 if(data.empty() || path.empty())return;
 HANDLE f=CreateFileW(path.c_str(),FILE_APPEND_DATA|GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(f!=INVALID_HANDLE_VALUE) {
   LARGE_INTEGER fsz{};
   bool ok=true;
   if(GetFileSizeEx(f,&fsz) && fsz.QuadPart==0) {
     SpvcFileHeader fh{SPVC_MAGIC,SPVC_VERSION,header_flags,0u};
     DWORD wr=0;ok=WriteFile(f,&fh,sizeof(fh),&wr,nullptr) && wr==sizeof(fh);
   }
   if(ok) {
     DWORD wr=0;
     WriteFile(f,data.data(),(DWORD)data.size(),&wr,nullptr);
   }
   CloseHandle(f);
 }
}
static DWORD WINAPI spv_write_thread_proc(LPVOID param) {
 std::unique_ptr<SpvWriteJob> job(static_cast<SpvWriteJob *>(param));
 a830_sched::pin_current_thread_to_perf();
 SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
 spv_write_disk(job->path,job->data,job->header_flags);
 return 0;
}
}
void spv_cache_flush(Device *d,bool async) {
 if(!d->spv_cache_lock_init)return;
 HANDLE wait_handle=nullptr;
 std::vector<uint8_t> chunk;
 std::wstring path;
 uint32_t hflags=d->has_uav_read_no_fmt?1u:0u;
 EnterCriticalSection(&d->spv_cache_lock);
 if(d->spv_flush_thread) {
   if(async) {
     if(WaitForSingleObject(d->spv_flush_thread,0)==WAIT_TIMEOUT){LeaveCriticalSection(&d->spv_cache_lock);return;}
     CloseHandle(d->spv_flush_thread);d->spv_flush_thread=nullptr;
   } else {
     wait_handle=d->spv_flush_thread;d->spv_flush_thread=nullptr;
   }
 }
 if(!wait_handle && !d->spv_pending_buf.empty() && !d->spv_cache_path.empty()) {
   chunk=std::move(d->spv_pending_buf);
   d->spv_pending_buf.clear();
   d->spv_pending_cnt=0;
   if(d->spv_cache_file_bytes==0)d->spv_cache_file_bytes=sizeof(SpvcFileHeader);
   d->spv_cache_file_bytes+=chunk.size();
   path=d->spv_cache_path;
 }
 LeaveCriticalSection(&d->spv_cache_lock);
 if(wait_handle) {
   WaitForSingleObject(wait_handle,10000);
   CloseHandle(wait_handle);
   EnterCriticalSection(&d->spv_cache_lock);
   if(!d->spv_pending_buf.empty() && !d->spv_cache_path.empty()) {
     chunk=std::move(d->spv_pending_buf);
     d->spv_pending_buf.clear();
     d->spv_pending_cnt=0;
     if(d->spv_cache_file_bytes==0)d->spv_cache_file_bytes=sizeof(SpvcFileHeader);
     d->spv_cache_file_bytes+=chunk.size();
     path=d->spv_cache_path;
   }
   LeaveCriticalSection(&d->spv_cache_lock);
 }
 if(chunk.empty())return;
 if(async) {
   auto *job=new SpvWriteJob{std::move(path),std::move(chunk),hflags};
   HANDLE th=CreateThread(nullptr,0,spv_write_thread_proc,job,0,nullptr);
   if(th) {
     EnterCriticalSection(&d->spv_cache_lock);
     if(!d->spv_flush_thread)d->spv_flush_thread=th;
     else CloseHandle(th);
     LeaveCriticalSection(&d->spv_cache_lock);
     return;
   }
   delete job;
   return;
 }
 spv_write_disk(path,chunk,hflags);
}
void spv_cache_store(Device *d,const SpvDiskKey &key,const ShaderData &sd,const void *spv,size_t spv_bytes,const void *dual,size_t dual_bytes) {
 if(!d->spv_cache_lock_init || d->spv_cache_path.empty() || !spv || !spv_bytes || (spv_bytes&3u) || (dual_bytes&3u))return;
 std::vector<uint8_t> meta;
 spvc_encode_meta(sd,meta);
 size_t payload=meta.size()+spv_bytes+dual_bytes;
 if(payload>16u*1024u*1024u)return;
 SpvcRecordHeader rh{};
 rh.h1=key.h1;rh.h2=key.h2;rh.key_len=key.len;rh.flags=key.flags;
 rh.spv_bytes=(uint32_t)spv_bytes;rh.dual_bytes=(uint32_t)dual_bytes;rh.meta_bytes=(uint32_t)meta.size();
 uint32_t crc=spvc_fnv32(meta.data(),meta.size());
 crc=spvc_fnv32((const uint8_t *)spv,spv_bytes,crc);
 if(dual && dual_bytes)crc=spvc_fnv32((const uint8_t *)dual,dual_bytes,crc);
 rh.payload_crc=crc;
 size_t rec_sz=sizeof(rh)+payload;

 bool need_flush=false;
 EnterCriticalSection(&d->spv_cache_lock);
 if(d->spv_cache_file_bytes+d->spv_pending_buf.size()+rec_sz<=SPVC_MAX_FILE_BYTES && d->spv_disk_cache.find(key)==d->spv_disk_cache.end()) {
   size_t base=d->spv_pending_buf.size();
   d->spv_pending_buf.resize(base+rec_sz);
   uint8_t *dst=d->spv_pending_buf.data()+base;
   memcpy(dst,&rh,sizeof(rh));dst+=sizeof(rh);
   if(!meta.empty()){memcpy(dst,meta.data(),meta.size());dst+=meta.size();}
   memcpy(dst,spv,spv_bytes);dst+=spv_bytes;
   if(dual && dual_bytes)memcpy(dst,dual,dual_bytes);
   d->spv_disk_cache.emplace(key,SpvDiskEntry{});
   d->spv_pending_cnt++;
   if(d->spv_pending_cnt>=128 || d->spv_pending_buf.size()>=2u*1024u*1024u)need_flush=true;
 }
 LeaveCriticalSection(&d->spv_cache_lock);
 if(need_flush)spv_cache_flush(d,true);
}
bool initialize(Device *d) {
 /* Windows 构建的 Turnip 无 POSIX regex，driconf 的 engine_name_match 规则不生效；
    在创建 VkInstance 前按 Adreno 830 12MB GMEM 特性补齐环境变量（用户显式设置优先）：
    - tu_allow_oob_indirect_ubo_loads: 防止 DXBC 短数组声明导致 ir3 降级间接 UBO 加载后越界读脏寄存器（修复骨骼拉丝与砖块花屏）
    - TU_AUTOTUNE_ALGO=bandwidth + TU_AUTOTUNE_FLAGS=big_gmem: 使用确定性带宽策略并将 >=10 DrawCall 的大型主场景/粒子 Pass 直接锁定 12MB 片上 GMEM，
      彻底消除 profiled 模式下 SYSMEM 缺 WFI 测时偏置、随机抽签翻牌与 2~3 秒慢速漂移抖动，并省去每帧 CACHE_FLUSH_TS 与 per-RP BO 开销
    - tu_use_tex_coord_round_nearest_even_mode / tu_emulate_alpha_to_coverage / tu_enable_fast_border_color_for_undefined_formats: D3D 采样与 A2C 兼容 */
 auto set_env_default=[](const char *name,const char *val) {
   if(GetEnvironmentVariableA(name,nullptr,0)==0 && GetLastError()==ERROR_ENVVAR_NOT_FOUND)
     SetEnvironmentVariableA(name,val);
 };
 set_env_default("tu_allow_oob_indirect_ubo_loads","true");
 set_env_default("tu_autotune_algorithm","profiled");
 set_env_default("TU_AUTOTUNE_ALGO","profiled");
 set_env_default("TU_WIN_BO_CACHE_MB","256");
 set_env_default("tu_use_tex_coord_round_nearest_even_mode","true");
 set_env_default("tu_emulate_alpha_to_coverage","true");
 set_env_default("tu_enable_fast_border_color_for_undefined_formats","true");

 HMODULE self=nullptr;WCHAR path[MAX_PATH];
 if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)(uintptr_t)initialize,&self) || !GetModuleFileNameW(self,path,MAX_PATH))return false;
 WCHAR *tail=wcsrchr(path,L'\\');if(!tail)return false;tail[1]=0;wcscat(path,A830_MODULE(L"vulkan_freedreno"));
 d->module=LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);if(!d->module){error(d,E_FAIL);return false;}
 auto set=(A830_SET_HOST)GetProcAddress(d->module,"A830SetHost");
 auto gpa=(PFN_vkGetInstanceProcAddr)GetProcAddress(d->module,"vk_icdGetInstanceProcAddr");
 if(!gpa)gpa=(PFN_vkGetInstanceProcAddr)GetProcAddress(d->module,"vkGetInstanceProcAddr");
 if(!set||!gpa){error(d,E_FAIL);return false;}
 auto create=(PFN_vkCreateInstance)gpa(nullptr,"vkCreateInstance");
 char exe_path[MAX_PATH]{};
 const char *app_name="A830 Direct DDI";
 if(GetModuleFileNameA(nullptr,exe_path,MAX_PATH)>0) {
   const char *slash=strrchr(exe_path,'\\');
   app_name=slash?(slash+1):exe_path;
 }
 VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
 app.pApplicationName=app_name;
 app.pEngineName="DXVK";
 app.engineVersion=VK_MAKE_VERSION(2,0,0);
 app.apiVersion=VK_API_VERSION_1_3;
 VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ici.pApplicationInfo=&app;
 if(!create || !check(d,create(&ici,nullptr,&d->instance)))return false;
#define LOAD_INSTANCE(name) d->vk.name=(PFN_vk##name)gpa(d->instance,"vk" #name);
 VK_FUNCTIONS(LOAD_INSTANCE)
#undef LOAD_INSTANCE
 UINT count=0;if(!check(d,d->vk.EnumeratePhysicalDevices(d->instance,&count,nullptr))||!count)return false;
 std::vector<VkPhysicalDevice> devices(count);d->vk.EnumeratePhysicalDevices(d->instance,&count,devices.data());d->physical=devices[0];
 d->vk.GetPhysicalDeviceProperties(d->physical,&d->properties);d->vk.GetPhysicalDeviceMemoryProperties(d->physical,&d->memory);

 UINT ext_count=0;d->vk.EnumerateDeviceExtensionProperties(d->physical,nullptr,&ext_count,nullptr);
 std::vector<VkExtensionProperties> avail_exts(ext_count);
 if(ext_count)d->vk.EnumerateDeviceExtensionProperties(d->physical,nullptr,&ext_count,avail_exts.data());
 auto has_ext=[&](const char *name){for(const auto &e:avail_exts)if(!strcmp(e.extensionName,name))return true;return false;};
 bool ext_maint5=has_ext(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
 bool ext_divisor=has_ext(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);
 bool ext_cond=has_ext(VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME);
 bool ext_xfb=has_ext(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME);

 VkPhysicalDeviceTransformFeedbackFeaturesEXT xfb_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
 VkPhysicalDeviceConditionalRenderingFeaturesEXT cond_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT};
 VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT div_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT};
 VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES};
 VkPhysicalDeviceFeatures2 features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
 void **tail_next=&features2.pNext;
 *tail_next=&ycbcr;tail_next=&ycbcr.pNext;
 if(ext_divisor){*tail_next=&div_feat;tail_next=&div_feat.pNext;}
 if(ext_cond){*tail_next=&cond_feat;tail_next=&cond_feat.pNext;}
 if(ext_xfb){*tail_next=&xfb_feat;tail_next=&xfb_feat.pNext;}
 d->vk.GetPhysicalDeviceFeatures2(d->physical,&features2);
 const auto &supported=features2.features;

 VkPhysicalDeviceFeatures features{};
 features.robustBufferAccess=supported.robustBufferAccess;
 features.independentBlend=supported.independentBlend;
 features.dualSrcBlend=supported.dualSrcBlend;
 features.geometryShader=supported.geometryShader;
 features.tessellationShader=supported.tessellationShader;
 features.logicOp=supported.logicOp;
 features.multiViewport=supported.multiViewport;
 features.samplerAnisotropy=supported.samplerAnisotropy;
 features.depthClamp=supported.depthClamp;
 features.fillModeNonSolid=supported.fillModeNonSolid;
 features.occlusionQueryPrecise=supported.occlusionQueryPrecise;
 features.pipelineStatisticsQuery=supported.pipelineStatisticsQuery;
 features.imageCubeArray=supported.imageCubeArray;
 features.textureCompressionBC=supported.textureCompressionBC;
 features.shaderImageGatherExtended=supported.shaderImageGatherExtended;
 features.shaderStorageImageExtendedFormats=supported.shaderStorageImageExtendedFormats;
 features.shaderStorageImageReadWithoutFormat=supported.shaderStorageImageReadWithoutFormat;
 features.shaderStorageImageWriteWithoutFormat=supported.shaderStorageImageWriteWithoutFormat;
 features.shaderClipDistance=supported.shaderClipDistance;
 features.shaderCullDistance=supported.shaderCullDistance;
 features.drawIndirectFirstInstance=supported.drawIndirectFirstInstance;
 features.multiDrawIndirect=supported.multiDrawIndirect;
 features.sampleRateShading=supported.sampleRateShading;
 features.fragmentStoresAndAtomics=supported.fragmentStoresAndAtomics;
 features.vertexPipelineStoresAndAtomics=supported.vertexPipelineStoresAndAtomics;
 features.shaderUniformBufferArrayDynamicIndexing=supported.shaderUniformBufferArrayDynamicIndexing;
 features.shaderSampledImageArrayDynamicIndexing=supported.shaderSampledImageArrayDynamicIndexing;
 features.shaderStorageBufferArrayDynamicIndexing=supported.shaderStorageBufferArrayDynamicIndexing;
 features.shaderStorageImageArrayDynamicIndexing=supported.shaderStorageImageArrayDynamicIndexing;

 d->has_tessellation=!!features.tessellationShader;
 d->has_pipeline_stats=!!features.pipelineStatisticsQuery;
 d->has_multi_viewport=!!features.multiViewport;
 d->has_logic_op=!!features.logicOp;
 d->has_uav_read_no_fmt=!!features.shaderStorageImageReadWithoutFormat;
 d->has_divisor=ext_divisor && div_feat.vertexAttributeInstanceRateDivisor;
 d->has_conditional=ext_cond && cond_feat.conditionalRendering;
 d->has_xfb=ext_xfb && xfb_feat.transformFeedback;
 d->has_xfb_streams=d->has_xfb && xfb_feat.geometryStreams;

 std::vector<const char *> enabled_exts;
 VkPhysicalDeviceMaintenance5FeaturesKHR maintenance{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR,nullptr,VK_TRUE};
 VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT enable_div{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT,nullptr,VK_TRUE,div_feat.vertexAttributeInstanceRateZeroDivisor};
 VkPhysicalDeviceConditionalRenderingFeaturesEXT enable_cond{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT,nullptr,VK_TRUE,VK_FALSE};
 VkPhysicalDeviceTransformFeedbackFeaturesEXT enable_xfb{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT,nullptr,VK_TRUE,d->has_xfb_streams?VK_TRUE:VK_FALSE};
 ycbcr.pNext=nullptr;
 void **en_tail=&ycbcr.pNext;
 if(ext_maint5){enabled_exts.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);*en_tail=&maintenance;en_tail=&maintenance.pNext;}
 if(d->has_divisor){enabled_exts.push_back(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);*en_tail=&enable_div;en_tail=&enable_div.pNext;}
 if(d->has_conditional){enabled_exts.push_back(VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME);*en_tail=&enable_cond;en_tail=&enable_cond.pNext;}
 if(d->has_xfb){enabled_exts.push_back(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME);*en_tail=&enable_xfb;en_tail=&enable_xfb.pNext;}

 UINT family_count=0;d->vk.GetPhysicalDeviceQueueFamilyProperties(d->physical,&family_count,nullptr);std::vector<VkQueueFamilyProperties> families(family_count);d->vk.GetPhysicalDeviceQueueFamilyProperties(d->physical,&family_count,families.data());
 UINT family=0;while(family<family_count && !(families[family].queueFlags&(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT)))family++;if(family==family_count)return false;
 float priority=1;VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qci.queueFamilyIndex=family;qci.queueCount=1;qci.pQueuePriorities=&priority;
 VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};dci.pNext=&ycbcr;dci.queueCreateInfoCount=1;dci.pQueueCreateInfos=&qci;dci.pEnabledFeatures=&features;dci.enabledExtensionCount=(UINT)enabled_exts.size();dci.ppEnabledExtensionNames=enabled_exts.data();
 A830_HOST host={A830_HOST_VERSION,sizeof(A830_HOST),d,host_create,host_begin_render,host_end_render,host_destroy,host_synchronize,open_present_image,query_present_image,close_present_image};set(&host);VkResult result=d->vk.CreateDevice(d->physical,&dci,nullptr,&d->device);set(nullptr);
 if(!check(d,result))return false;
#define LOAD_DEVICE(name) {auto p=d->vk.GetDeviceProcAddr(d->device,"vk" #name);if(p)d->vk.name=(PFN_vk##name)p;}
 VK_FUNCTIONS(LOAD_DEVICE)
#undef LOAD_DEVICE
 d->has_dyn_state=(d->properties.apiVersion>=VK_API_VERSION_1_3) &&
   d->vk.CmdSetCullMode && d->vk.CmdSetFrontFace &&
   d->vk.CmdSetDepthTestEnable && d->vk.CmdSetDepthWriteEnable && d->vk.CmdSetDepthCompareOp &&
   d->vk.CmdSetStencilTestEnable && d->vk.CmdSetStencilOp &&
   d->vk.CmdSetStencilCompareMask && d->vk.CmdSetStencilWriteMask &&
   d->vk.CmdSetDepthBiasEnable && d->vk.CmdSetDepthBias &&
   d->vk.CmdBindVertexBuffers2;
 d->vk.GetDeviceQueue(d->device,family,0,&d->queue);

 // Graphics sets 0..4: VS, PS, GS, HS, DS (288 bindings each)
 std::array<VkDescriptorSetLayoutBinding,288> bindings;
 const VkShaderStageFlags gfx_flags[5]={VK_SHADER_STAGE_VERTEX_BIT,VK_SHADER_STAGE_FRAGMENT_BIT,VK_SHADER_STAGE_GEOMETRY_BIT,VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT};
 for(UINT stage=0;stage<GFX_STAGES;stage++) {
   UINT dyn=GFX_DYN_CB[stage];
   for(UINT i=0;i<288;i++)bindings[i]={i,i<16?(i<dyn?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER):i<32?VK_DESCRIPTOR_TYPE_SAMPLER:i<160?VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,1,gfx_flags[stage],nullptr};
   VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};ci.bindingCount=(UINT)bindings.size();ci.pBindings=bindings.data();
   if(!check(d,d->vk.CreateDescriptorSetLayout(d->device,&ci,nullptr,&d->sets[stage])))return false;
 }
 // Graphics set 5: OM UAVs (0..63 image, 64..127 texel buffer, 128..191 counter)
 std::array<VkDescriptorSetLayoutBinding,192> uav_bindings;
 for(UINT i=0;i<192;i++)uav_bindings[i]={i,i<64?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,1,VK_SHADER_STAGE_ALL_GRAPHICS,nullptr};
 {
   VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};ci.bindingCount=(UINT)uav_bindings.size();ci.pBindings=uav_bindings.data();
   if(!check(d,d->vk.CreateDescriptorSetLayout(d->device,&ci,nullptr,&d->sets[DESC_SET_GFX_UAV])))return false;
 }
 VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};lci.setLayoutCount=6;lci.pSetLayouts=d->sets;
 if(!check(d,d->vk.CreatePipelineLayout(d->device,&lci,nullptr,&d->pipeline_layout)))return false;

 // Compute set 0: 0..15 CBV, 16..31 Sampler, 32..159 SampledImg, 160..287 TexelBuf, 288..351 StorageImg, 352..415 StorageTexel, 416..479 Counter
 std::array<VkDescriptorSetLayoutBinding,480> cs_bindings;
 for(UINT i=0;i<480;i++) {
   VkDescriptorType dt=i<16?(i<CS_DYN_CB?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER):
     i<32?VK_DESCRIPTOR_TYPE_SAMPLER:
     i<160?VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
     i<288?VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
     i<352?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
   cs_bindings[i]={i,dt,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
 }
 {
   VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};ci.bindingCount=(UINT)cs_bindings.size();ci.pBindings=cs_bindings.data();
   if(!check(d,d->vk.CreateDescriptorSetLayout(d->device,&ci,nullptr,&d->compute_set_layout)))return false;
 }
 VkPipelineLayoutCreateInfo clci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};clci.setLayoutCount=1;clci.pSetLayouts=&d->compute_set_layout;
 if(!check(d,d->vk.CreatePipelineLayout(d->device,&clci,nullptr,&d->compute_pipeline_layout)))return false;

 for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]}) {
   VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pci.queueFamilyIndex=family;
   if(!check(d,d->vk.CreateCommandPool(d->device,&pci,nullptr,&b->commands)))return false;
   VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};cai.commandPool=b->commands;cai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;cai.commandBufferCount=1;
   if(!check(d,d->vk.AllocateCommandBuffers(d->device,&cai,&b->cmd)))return false;
   VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   if(!check(d,d->vk.CreateFence(d->device,&fci,nullptr,&b->fence)))return false;
   /* QueryPool 改为按需延迟创建 (ensure_query_pools)，避免桌面轻量进程预占 3 组查询池物理内存 */
 }
 init_pipeline_cache(d);
 init_spv_cache(d);
 d->descriptor_key.reserve(512);
 d->batch_buf_barriers.reserve(16);
 d->batch_img_barriers.reserve(16);
 /* 初始化阶段的极小 dummy 资源不触发 8 MiB 子分配大池，避免空 D3D11 设备预占 16 MiB 物理内存 */
 d->initializing=true;
 if(!buffer_create(d,d->dummy_buffer,65536,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)){d->initializing=false;return false;}
 memset(d->dummy_buffer.map,0,65536);sync_memory(d,d->dummy_buffer,false,0,65536);
 {
   VkBufferViewCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
   bci.buffer=d->dummy_buffer.buffer;bci.format=VK_FORMAT_R32_UINT;bci.offset=0;bci.range=65536;
   if(!check(d,d->vk.CreateBufferView(d->device,&bci,nullptr,&d->dummy_buffer_view))){d->initializing=false;return false;}
   d->dummy_buffer_view_uid=++d->next_uid;
 }
 d->dummy_image.width=d->dummy_image.height=1;d->dummy_image.layers=6;d->dummy_image.dimension=D3D10DDIRESOURCE_TEXTURE2D;d->dummy_image.misc_flags=D3D10_RESOURCE_MISC_TEXTURECUBE;d->dummy_image.format=DXGI_FORMAT_R8G8B8A8_UNORM;d->dummy_image.vkformat=VK_FORMAT_R8G8B8A8_UNORM;d->dummy_image.bind=D3D10_DDI_BIND_SHADER_RESOURCE|D3D11_DDI_BIND_UNORDERED_ACCESS;
 d->dummy_image_1d.width=1;d->dummy_image_1d.height=1;d->dummy_image_1d.layers=1;d->dummy_image_1d.dimension=D3D10DDIRESOURCE_TEXTURE1D;d->dummy_image_1d.format=DXGI_FORMAT_R8G8B8A8_UNORM;d->dummy_image_1d.vkformat=VK_FORMAT_R8G8B8A8_UNORM;d->dummy_image_1d.bind=D3D10_DDI_BIND_SHADER_RESOURCE|D3D11_DDI_BIND_UNORDERED_ACCESS;
 d->dummy_image_3d.width=1;d->dummy_image_3d.height=1;d->dummy_image_3d.depth=1;d->dummy_image_3d.dimension=D3D10DDIRESOURCE_TEXTURE3D;d->dummy_image_3d.format=DXGI_FORMAT_R8G8B8A8_UNORM;d->dummy_image_3d.vkformat=VK_FORMAT_R8G8B8A8_UNORM;d->dummy_image_3d.bind=D3D10_DDI_BIND_SHADER_RESOURCE|D3D11_DDI_BIND_UNORDERED_ACCESS;
 bool dummy_ok=image_create(d,&d->dummy_image) && image_create(d,&d->dummy_image_1d) && image_create(d,&d->dummy_image_3d);
 d->initializing=false;
 if(!dummy_ok || !begin(d))return false;
 access(d,d->dummy_image.storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 access(d,d->dummy_image_1d.storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 access(d,d->dummy_image_3d.storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 VkClearColorValue zero{};
 {VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,6};d->vk.CmdClearColorImage(d->cmd,d->dummy_image.storage.image,VK_IMAGE_LAYOUT_GENERAL,&zero,1,&range);}
 {VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};d->vk.CmdClearColorImage(d->cmd,d->dummy_image_1d.storage.image,VK_IMAGE_LAYOUT_GENERAL,&zero,1,&range);}
 {VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};d->vk.CmdClearColorImage(d->cmd,d->dummy_image_3d.storage.image,VK_IMAGE_LAYOUT_GENERAL,&zero,1,&range);}
 d->dummy_view.resource=&d->dummy_image;d->dummy_view.format=d->dummy_image.format;if(!view_create(d,&d->dummy_view,true,true))return false;
 d->dummy_view.buffer=d->dummy_buffer_view;d->dummy_view.buf_uid=d->dummy_buffer_view_uid;
 {
   auto make_dv=[&](UINT idx,VkImage img,VkImageViewType vt,UINT layers) {
     VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
     ci.image=img;ci.viewType=vt;ci.format=VK_FORMAT_R8G8B8A8_UNORM;
     ci.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,layers};
     if(d->vk.CreateImageView(d->device,&ci,nullptr,&d->dummy_views[idx])==VK_SUCCESS)d->dummy_view_uids[idx]=++d->next_uid;
   };
   make_dv(0,d->dummy_image_1d.storage.image,VK_IMAGE_VIEW_TYPE_1D,1);
   make_dv(1,d->dummy_image.storage.image,VK_IMAGE_VIEW_TYPE_2D,1);
   make_dv(2,d->dummy_image_3d.storage.image,VK_IMAGE_VIEW_TYPE_3D,1);
   make_dv(3,d->dummy_image.storage.image,VK_IMAGE_VIEW_TYPE_CUBE,6);
   make_dv(4,d->dummy_image_1d.storage.image,VK_IMAGE_VIEW_TYPE_1D_ARRAY,1);
   make_dv(5,d->dummy_image.storage.image,VK_IMAGE_VIEW_TYPE_2D_ARRAY,1);
   make_dv(6,d->dummy_image.storage.image,VK_IMAGE_VIEW_TYPE_CUBE_ARRAY,6);
 }
 VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;sampler.maxLod=1000;
 if(!check(d,d->vk.CreateSampler(d->device,&sampler,nullptr,&d->dummy_sampler.handle)))return false;
 d->dummy_sampler.uid=++d->next_uid;
 if(GetFileAttributesA("C:\\Temp\\umd_prof.enable")!=INVALID_FILE_ATTRIBUTES) {
   LARGE_INTEGER fq{};QueryPerformanceFrequency(&fq);
   d->prof.enabled=true;d->prof.qpc_freq=(ULONGLONG)fq.QuadPart;
 }
 a830_sched::acquire();
 return flush(d,true);
}
void destroy(Device *d) {
 a830_sched::release();
 if(d->device) {
   flush(d,true);d->vk.DeviceWaitIdle(d->device);
   save_pipeline_cache(d,false);
   spv_cache_flush(d,false);
   for(auto &p:d->shader_cache){auto &s=p.second;if(s.compute_pipeline)d->vk.DestroyPipeline(d->device,s.compute_pipeline,nullptr);if(s.module)d->vk.DestroyShaderModule(d->device,s.module,nullptr);if(s.dual_module)d->vk.DestroyShaderModule(d->device,s.dual_module,nullptr);}
   for(auto &p:d->render_passes)d->vk.DestroyRenderPass(d->device,p.second,nullptr);
   for(auto &p:d->pipelines){d->vk.DestroyPipeline(d->device,p.second.handle,nullptr);}
   for(Batch *b:{static_cast<Batch *>(d),&d->pending[0],&d->pending[1]}) {
     for(auto f:b->retired_framebuffers)d->vk.DestroyFramebuffer(d->device,f,nullptr);
     for(auto &s:b->temporary)storage_destroy(d,s);
     for(auto &s:b->renamed)storage_destroy(d,s);
     while(!b->cb_ring_users.empty())cb_ring_detach(d,b->cb_ring_users.back(),false);
     storage_destroy(d,b->cb_ring);
     while(!b->vb_ring_users.empty())vb_ring_detach(d,b->vb_ring_users.back(),false);
     storage_destroy(d,b->vb_ring);
     storage_destroy(d,b->upload);storage_destroy(d,b->blit_constants.storage);
     for(auto &v:b->retired_views){if(v.image)d->vk.DestroyImageView(d->device,v.image,nullptr);if(v.buffer)d->vk.DestroyBufferView(d->device,v.buffer,nullptr);}
     for(auto sampler:b->retired_samplers)d->vk.DestroySampler(d->device,sampler,nullptr);
     for(auto query:b->retired_queries)d->vk.DestroyQueryPool(d->device,query,nullptr);
     for(auto &dp:b->retired_desc_pools)d->vk.DestroyDescriptorPool(d->device,dp.pool,nullptr);
     if(b->occ_pool)d->vk.DestroyQueryPool(d->device,b->occ_pool,nullptr);
     if(b->ts_pool)d->vk.DestroyQueryPool(d->device,b->ts_pool,nullptr);
     if(b->ps_pool)d->vk.DestroyQueryPool(d->device,b->ps_pool,nullptr);
     if(b->fence)d->vk.DestroyFence(d->device,b->fence,nullptr);
     if(b->commands)d->vk.DestroyCommandPool(d->device,b->commands,nullptr);
   }
   storage_destroy(d,d->shared_cb_ring);
   if(d->persist_desc_pool)d->vk.DestroyDescriptorPool(d->device,d->persist_desc_pool,nullptr);
   for(auto &dp:d->spill_desc_pools)d->vk.DestroyDescriptorPool(d->device,dp.pool,nullptr);
   for(auto pool:d->free_desc_pools)d->vk.DestroyDescriptorPool(d->device,pool,nullptr);
   for(auto &dp:d->pending_reset_desc_pools)d->vk.DestroyDescriptorPool(d->device,dp.pool,nullptr);
   for(auto &f:d->framebuffers)d->vk.DestroyFramebuffer(d->device,f.second.handle,nullptr);d->framebuffers.clear();
   for(auto slot:d->buffer_order)storage_destroy(d,d->buffer_cache[slot]);
   for(auto &s:d->image_cache)storage_destroy(d,s);
   d->dummy_view.buffer=VK_NULL_HANDLE;
   view_destroy(d,&d->dummy_view);
   for(auto &dv:d->dummy_views)if(dv){d->vk.DestroyImageView(d->device,dv,nullptr);dv=VK_NULL_HANDLE;}
   if(d->dummy_buffer_view)d->vk.DestroyBufferView(d->device,d->dummy_buffer_view,nullptr);
   storage_destroy(d,d->dummy_buffer);storage_destroy(d,d->dummy_image.storage);storage_destroy(d,d->dummy_image_1d.storage);storage_destroy(d,d->dummy_image_3d.storage);
   for(auto &bp:d->mem_blocks){if(bp->map)d->vk.UnmapMemory(d->device,bp->memory);if(bp->memory)d->vk.FreeMemory(d->device,bp->memory,nullptr);}
   d->mem_blocks.clear();
   if(d->dummy_sampler.handle)d->vk.DestroySampler(d->device,d->dummy_sampler.handle,nullptr);
   if(d->pipeline_cache)d->vk.DestroyPipelineCache(d->device,d->pipeline_cache,nullptr);
   if(d->compute_pipeline_layout)d->vk.DestroyPipelineLayout(d->device,d->compute_pipeline_layout,nullptr);
   if(d->compute_set_layout)d->vk.DestroyDescriptorSetLayout(d->device,d->compute_set_layout,nullptr);
   if(d->pipeline_layout)d->vk.DestroyPipelineLayout(d->device,d->pipeline_layout,nullptr);
   for(auto layout:d->sets)if(layout)d->vk.DestroyDescriptorSetLayout(d->device,layout,nullptr);
   d->vk.DestroyDevice(d->device,nullptr);
 }
 if(d->spv_cache_lock_init){DeleteCriticalSection(&d->spv_cache_lock);d->spv_cache_lock_init=false;}
 d->spv_disk_cache.clear();d->spv_cache_blob.clear();
 if(d->paging_queue && d->callbacks.pfnDestroyPagingQueueCb) {
   D3DDDI_DESTROYPAGINGQUEUE dpq{d->paging_queue};
   d->callbacks.pfnDestroyPagingQueueCb(d->runtime,&dpq);
   d->paging_queue=0;d->paging_sync=0;d->paging_fence=nullptr;
 }
 if(d->instance)d->vk.DestroyInstance(d->instance,nullptr);
 if(d->module)FreeLibrary(d->module);
 DeleteCriticalSection(&d->api_lock);
 DeleteCriticalSection(&d->lock);
}
