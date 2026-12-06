/* Explicit opt-in desktop lens. Capture is never started by profile import.
 * Owner thread, one DXGI duplication, bounded cropped GPU textures only.
 * No CPU mapping, screenshot encoding, logging, storage or networking. */
#ifndef PULSE_RENDER_LIQUID_WIN32_H
#define PULSE_RENDER_LIQUID_WIN32_H
#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <d3dcommon.h>
#include <string.h>
#include "d2d_win32.h"
#include "policy.h"
#ifdef PULSE_ENABLE_VULKAN
#include "vulkan/live_win32.h"
#endif
#define PULSE_LIQUID_PROP L"PulseExtras.Render.LiquidConsent.v1"
#define PULSE_LIQUID_ERROR_PROP L"PulseExtras.Render.LiquidError.v1"
#define PULSE_LIQUID_MASK_PROP L"PulseExtras.Render.LiquidMasked.v1"
#define PULSE_LIQUID_NO_VK_PROP L"PulseExtras.Render.LiquidNoVulkan.v1"

static inline void pulse_liquid_note_mask(HWND w,int masked) {
    if(masked){
        if(!GetPropW(w,PULSE_LIQUID_MASK_PROP))
            (void)SetPropW(w,PULSE_LIQUID_MASK_PROP,(HANDLE)(uintptr_t)1);
    }else if(GetPropW(w,PULSE_LIQUID_MASK_PROP))RemovePropW(w,PULSE_LIQUID_MASK_PROP);
}

static inline void pulse_liquid_note(HWND w,HRESULT hr) {
    HANDLE status=(HANDLE)(uintptr_t)(uint32_t)hr;
    HANDLE previous=GetPropW(w,PULSE_LIQUID_ERROR_PROP);
    if(previous==status)return;
    if(hr)(void)SetPropW(w,PULSE_LIQUID_ERROR_PROP,status);
    else RemovePropW(w,PULSE_LIQUID_ERROR_PROP);
}
#define PULSE_LIQUID_EXTRA_PAD 64u
#define PULSE_LIQUID_AFFINITY 0x11u
static inline uint64_t pulse_liquid_now_ms(void) {
    LARGE_INTEGER freq={0},now={0};
    if(QueryPerformanceFrequency(&freq)&&freq.QuadPart>0&&QueryPerformanceCounter(&now)&&now.QuadPart>=0){
        uint64_t c=(uint64_t)now.QuadPart,f=(uint64_t)freq.QuadPart;
        return (c/f)*1000u+((c%f)*1000u)/f;
    }
    return (uint64_t)GetTickCount64();
}
typedef HRESULT (WINAPI *PulseShaderCompile)(const void *,SIZE_T,LPCSTR,const void *,void *,LPCSTR,LPCSTR,UINT,UINT,ID3D10Blob **,ID3D10Blob **);
typedef struct {float shape[4],crop[4],sampling[4],effects[4];} PulseLiquidParams;
_Static_assert(sizeof(PulseLiquidParams)==64,"liquid constant buffer ABI");
typedef struct {
    IDXGIOutputDuplication *dup;
    HMONITOR monitor;
    RECT desktop,crop,window;
    ID3D11Texture2D *input,*output;
    ID3D11ShaderResourceView *srv;
    ID3D11RenderTargetView *rtv;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11SamplerState *sampler;
    ID3D11Buffer *constants;
    ID3D11DeviceContext1 *ctx1;
    ID3DDeviceContextState *state;
    ID2D1Bitmap *bitmap;
    ID2D1RenderTarget *bitmap_target;
    UINT iw,ih,ow,oh,last_w,last_h;
    ULONGLONG retry_at,last_poll,miss_since,last_reconnect,fade_start,last_change;
    uint32_t valid,ready,failed,idle_polls,poll_interval,masked_input,state_checked;
    PulseLiquidParams last_params;
#ifdef PULSE_ENABLE_VULKAN
    PulseVkLive *vk_live;
    uint64_t vk_generation,vk_sampled_at,vk_stable_since;
    UINT vk_sw,vk_sh,vk_w,vk_h;
    uint32_t vk_checked,vk_disabled,vk_ready;
#endif
} PulseLiquid;
static const char pulse_liquid_hlsl[]=
    "cbuffer Lens : register(b0) { float4 shape; float4 crop; float4 sampling; float4 effects; };\n"
    "Texture2D backdrop:register(t0); SamplerState linearSampler:register(s0);\n"
    "float4 vsMain(uint id:SV_VertexID):SV_POSITION { float2 p=float2((id<<1)&2,id&2); return float4(p*float2(2,-2)+float2(-1,1),0,1); }\n"
    "float3 readAt(float2 p){ return backdrop.SampleLevel(linearSampler,clamp(p,float2(.5,.5),crop.zw-.5)/sampling.xy,0).rgb; }\n"
    "float4 psMain(float4 position:SV_POSITION):SV_TARGET {\n"
    " float2 p=position.xy; float2 halfSize=shape.xy*.5; float2 local=p-halfSize;\n"
    " float r=min(shape.z,min(halfSize.x,halfSize.y)); float2 q=abs(local)-max(halfSize-r,0);\n"
    " float2 outside=max(q,0); float len=length(outside); float sd=len+min(max(q.x,q.y),0)-r;\n"
    " float2 n=len>.001?outside/len:((q.x>q.y)?float2(1,0):float2(0,1)); n*=sign(local);\n"
    " float edge=saturate(1+sd/max(3,r*.65+4)); float bevel=edge*edge*(3-2*edge);\n"
    " float2 origin=crop.xy+p; float2 delta=-n*shape.w*bevel;\n"
    " float2 room=lerp(origin-.5,crop.zw-.5-origin,step(0,delta));\n"
    " float2 gain=saturate(room/(abs(delta)+sampling.z+sampling.w+1)); gain=gain*gain*(3-2*gain);\n"
    " float2 warped=origin+delta*gain; float2 border=min(warped-.5,crop.zw-.5-warped);\n"
    " float blur=min(sampling.z*(.35+.65*edge),max(0,min(border.x,border.y)));\n"
    " float3 center=readAt(warped),c=center;\n"
    " if(blur>.001) c=center*.40+(readAt(warped+float2(blur,0))+readAt(warped-float2(blur,0))+readAt(warped+float2(0,blur))+readAt(warped-float2(0,blur)))*.15;\n"
    " if(sampling.w>0){ float2 dispersion=n*sampling.w*bevel*saturate(border/(sampling.w+1));\n"
    "   float2 pair=center.rb; if(any(dispersion!=0)) pair=float2(readAt(warped+dispersion).r,readAt(warped-dispersion).b); c.rb=lerp(c.rb,pair,.55); }\n"
    " float facing=dot(n,normalize(float2(-.65,-1))); float key=max(0,facing),fill=max(0,-facing);\n"
    " float rim=pow(edge,3)*(.26*key*key*key+.12*fill*fill*fill);\n"
    " c=lerp(c,float3(1,1,1),min(.55,rim*effects.x)); return float4(saturate(c),1); }\n";
static inline void pulse_liquid_bitmap_release(PulseLiquid *l) {
    if(l->bitmap)ID2D1Bitmap_Release(l->bitmap);
    l->bitmap=NULL;l->bitmap_target=NULL;
}
static inline void pulse_liquid_images_release(PulseLiquid *l) {
#ifdef PULSE_ENABLE_VULKAN
    pulse_vk_live_release(&l->vk_live);l->vk_ready=0;l->vk_stable_since=0;
#endif
    pulse_liquid_bitmap_release(l);
    if(l->srv)l->srv->lpVtbl->Release(l->srv);
    if(l->rtv)l->rtv->lpVtbl->Release(l->rtv);
    if(l->input)l->input->lpVtbl->Release(l->input);
    if(l->output)l->output->lpVtbl->Release(l->output);
    l->srv=NULL;l->rtv=NULL;l->input=NULL;l->output=NULL;
    l->iw=l->ih=l->ow=l->oh=l->last_w=l->last_h=0;l->valid=0;l->ready=0;l->last_poll=0;l->idle_polls=0;l->poll_interval=0;
}
static inline void pulse_liquid_dup_release(PulseLiquid *l) {
    if(l->dup)l->dup->lpVtbl->Release(l->dup);
    l->dup=NULL;l->monitor=NULL;l->miss_since=0;
}
static inline void pulse_liquid_capture_release(PulseLiquid *l) {
    pulse_liquid_dup_release(l);
    l->masked_input=0;
    pulse_liquid_images_release(l);
}
static inline void pulse_liquid_dispose(PulseLiquid *l) {
    pulse_liquid_capture_release(l);
    if(l->state)l->state->lpVtbl->Release(l->state);
    if(l->ctx1)l->ctx1->lpVtbl->Release(l->ctx1);
    if(l->vs)l->vs->lpVtbl->Release(l->vs);
    if(l->ps)l->ps->lpVtbl->Release(l->ps);
    if(l->sampler)l->sampler->lpVtbl->Release(l->sampler);
    if(l->constants)l->constants->lpVtbl->Release(l->constants);
    *l=(PulseLiquid){0};
}
static inline int pulse_liquid_consent(HWND w) {
    if(!IsWindow(w)||GetWindowThreadProcessId(w,NULL)!=GetCurrentThreadId())return 0;
    DWORD affinity=0;
    if(!SetWindowDisplayAffinity(w,PULSE_LIQUID_AFFINITY)||
       !GetWindowDisplayAffinity(w,&affinity)||affinity!=PULSE_LIQUID_AFFINITY)return 0;
    if(SetPropW(w,PULSE_LIQUID_PROP,(HANDLE)(uintptr_t)1))return 1;
    SetWindowDisplayAffinity(w,0);return 0;
}
static inline int pulse_liquid_enabled(HWND w) {
    return GetPropW(w,PULSE_LIQUID_PROP)!=NULL;
}
static inline int pulse_liquid_admitted(HWND w) {
    HIGHCONTRASTW hc={.cbSize=sizeof(hc)};DWORD affinity=0;
    return pulse_liquid_enabled(w)&&IsWindowVisible(w)&&!IsIconic(w)&&!GetSystemMetrics(SM_REMOTESESSION)&&
        !(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON))&&
        GetWindowDisplayAffinity(w,&affinity)&&affinity==PULSE_LIQUID_AFFINITY;
}
static inline int pulse_liquid_shaders(PulseLiquid *l,ID3D11Device *device) {
    if(l->failed)return 0;
    if(l->vs&&l->ps&&l->sampler&&l->constants)return 1;
    if(!pulse_render_d3d_supports_lens((uint32_t)device->lpVtbl->GetFeatureLevel(device))){l->failed=1;return 0;}
    HMODULE dll=LoadLibraryExW(L"d3dcompiler_47.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    PulseShaderCompile compile=dll?(PulseShaderCompile)(void *)GetProcAddress(dll,"D3DCompile"):NULL;
    ID3D10Blob *vs=NULL,*ps=NULL;
    int ok=0;
    if(!compile)goto done;
    if(FAILED(compile(pulse_liquid_hlsl,sizeof(pulse_liquid_hlsl)-1,"pulse-liquid",NULL,NULL,"vsMain","vs_4_0",0,0,&vs,NULL))||
       FAILED(compile(pulse_liquid_hlsl,sizeof(pulse_liquid_hlsl)-1,"pulse-liquid",NULL,NULL,"psMain","ps_4_0",0,0,&ps,NULL)))goto done;
    if(FAILED(device->lpVtbl->CreateVertexShader(device,vs->lpVtbl->GetBufferPointer(vs),vs->lpVtbl->GetBufferSize(vs),NULL,&l->vs))||
       FAILED(device->lpVtbl->CreatePixelShader(device,ps->lpVtbl->GetBufferPointer(ps),ps->lpVtbl->GetBufferSize(ps),NULL,&l->ps)))goto done;
    D3D11_SAMPLER_DESC sampler={0};
    sampler.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc=D3D11_COMPARISON_NEVER;sampler.MaxAnisotropy=1;sampler.MaxLOD=0;
    if(FAILED(device->lpVtbl->CreateSamplerState(device,&sampler,&l->sampler)))goto done;
    D3D11_BUFFER_DESC cb={0};
    cb.ByteWidth=sizeof(PulseLiquidParams);cb.Usage=D3D11_USAGE_DEFAULT;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    if(FAILED(device->lpVtbl->CreateBuffer(device,&cb,NULL,&l->constants)))goto done;
    ok=1;
done:
    if(vs)vs->lpVtbl->Release(vs);
    if(ps)ps->lpVtbl->Release(ps);
    if(dll)FreeLibrary(dll);
    if(!ok){pulse_liquid_dispose(l);l->failed=1;}
    return ok;
}
static inline int pulse_liquid_allocate_ex(PulseLiquid *l,ID3D11Device *device,UINT iw,UINT ih,UINT ow,UINT oh,int preserve_input) {
    PulseRenderCapacity in=pulse_render_gpu_capacity(iw,ih,l->iw,l->ih);
    PulseRenderCapacity out=pulse_render_gpu_capacity(ow,oh,l->ow,l->oh);
    if(!in.width||!out.width)return 0;
    D3D11_TEXTURE2D_DESC desc={0};
    desc.MipLevels=1;desc.ArraySize=1;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_DEFAULT;
    int keep_input=preserve_input&&l->input&&l->valid&&iw<=l->iw&&ih<=l->ih;
    if(!keep_input&&(!l->input||in.width!=l->iw||in.height!=l->ih)){
        if(l->srv)l->srv->lpVtbl->Release(l->srv);
        if(l->input)l->input->lpVtbl->Release(l->input);
        l->srv=NULL;l->input=NULL;l->valid=0;l->ready=0;
#ifdef PULSE_ENABLE_VULKAN
        l->vk_ready=0;l->vk_stable_since=0;l->vk_sw=0;l->vk_sh=0;++l->vk_generation;
#endif
        desc.Width=in.width;desc.Height=in.height;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device->lpVtbl->CreateTexture2D(device,&desc,NULL,&l->input))||
           FAILED(device->lpVtbl->CreateShaderResourceView(device,(ID3D11Resource *)l->input,NULL,&l->srv)))goto failed;
        l->iw=in.width;l->ih=in.height;
    }
    if(!l->output||out.width!=l->ow||out.height!=l->oh){
        pulse_liquid_bitmap_release(l);
        if(l->rtv)l->rtv->lpVtbl->Release(l->rtv);
        if(l->output)l->output->lpVtbl->Release(l->output);
        l->rtv=NULL;l->output=NULL;l->ready=0;l->last_w=l->last_h=0;
#ifdef PULSE_ENABLE_VULKAN
        l->vk_ready=0;l->vk_stable_since=0;l->vk_w=0;l->vk_h=0;++l->vk_generation;
#endif
        desc.Width=out.width;desc.Height=out.height;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device->lpVtbl->CreateTexture2D(device,&desc,NULL,&l->output))||
           FAILED(device->lpVtbl->CreateRenderTargetView(device,(ID3D11Resource *)l->output,NULL,&l->rtv)))goto failed;
        l->ow=out.width;l->oh=out.height;
    }
    return 1;
failed:
    pulse_liquid_images_release(l);return 0;
}
static inline int pulse_liquid_allocate(PulseLiquid *l,ID3D11Device *device,UINT iw,UINT ih,UINT ow,UINT oh) {
    return pulse_liquid_allocate_ex(l,device,iw,ih,ow,oh,0);
}
static inline void pulse_liquid_ensure_state(PulseLiquid *l,ID3D11Device *device,ID3D11DeviceContext *ctx) {
    if(l->state_checked)return;
    l->state_checked=1;
    static const GUID dev1_iid={0xa04bfb29,0x08ef,0x43d6,{0xa4,0x9c,0xa9,0xbd,0xbd,0xcb,0xe6,0x86}};
    static const GUID ctx1_iid={0xbb2c6faa,0xb5fb,0x4082,{0x8e,0x6b,0x38,0x8b,0x8c,0xfa,0x90,0xe1}};
    static const GUID dev_iid={0xdb6f6ddb,0xac77,0x4e88,{0x82,0x53,0x81,0x9d,0xf9,0xbb,0xf1,0x40}};
    ID3D11Device1 *d1=NULL;
    if(FAILED(device->lpVtbl->QueryInterface(device,&dev1_iid,(void **)&d1))||!d1)return;
    if(SUCCEEDED(ctx->lpVtbl->QueryInterface(ctx,&ctx1_iid,(void **)&l->ctx1))&&l->ctx1){
        D3D_FEATURE_LEVEL fl=device->lpVtbl->GetFeatureLevel(device);
        if(FAILED(d1->lpVtbl->CreateDeviceContextState(d1,0,&fl,1,D3D11_SDK_VERSION,&dev_iid,NULL,&l->state))||!l->state){
            l->ctx1->lpVtbl->Release(l->ctx1);
            l->ctx1=NULL;
        }
    }
    d1->lpVtbl->Release(d1);
}
static inline int pulse_liquid_render(PulseLiquid *l,ID3D11Device *device,ID3D11DeviceContext *ctx,const PulseLiquidParams *params) {
    if(!l->srv||!l->rtv||!pulse_liquid_shaders(l,device))return 0;
    if(params->shape[0]<=0||params->shape[1]<=0||params->shape[0]>l->ow||params->shape[1]>l->oh)return 0;
    pulse_liquid_ensure_state(l,device,ctx);
    ID3DDeviceContextState *prev_state=NULL;
    int isolated=(l->ctx1!=NULL&&l->state!=NULL);
    if(isolated)l->ctx1->lpVtbl->SwapDeviceContextState(l->ctx1,l->state,&prev_state);
    else ctx->lpVtbl->ClearState(ctx);
    D3D11_VIEWPORT viewport={0,0,params->shape[0],params->shape[1],0,1};
    ID3D11ShaderResourceView *null_srv=NULL;
    ID3D11RenderTargetView *null_rtv=NULL;
    ctx->lpVtbl->UpdateSubresource(ctx,(ID3D11Resource *)l->constants,0,NULL,params,0,0);
    ctx->lpVtbl->IASetInputLayout(ctx,NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx,l->vs,NULL,0);
    ctx->lpVtbl->PSSetShader(ctx,l->ps,NULL,0);
    ctx->lpVtbl->PSSetShaderResources(ctx,0,1,&l->srv);
    ctx->lpVtbl->PSSetSamplers(ctx,0,1,&l->sampler);
    ctx->lpVtbl->PSSetConstantBuffers(ctx,0,1,&l->constants);
    ctx->lpVtbl->RSSetState(ctx,NULL);
    ctx->lpVtbl->RSSetViewports(ctx,1,&viewport);
    ctx->lpVtbl->OMSetBlendState(ctx,NULL,NULL,0xffffffffu);
    ctx->lpVtbl->OMSetDepthStencilState(ctx,NULL,0);
    ctx->lpVtbl->OMSetRenderTargets(ctx,1,&l->rtv,NULL);
    ctx->lpVtbl->Draw(ctx,3,0);
    ctx->lpVtbl->PSSetShaderResources(ctx,0,1,&null_srv);
    ctx->lpVtbl->OMSetRenderTargets(ctx,1,&null_rtv,NULL);
    if(isolated){
        l->ctx1->lpVtbl->SwapDeviceContextState(l->ctx1,prev_state,NULL);
        if(prev_state)prev_state->lpVtbl->Release(prev_state);
    }else{
        ctx->lpVtbl->ClearState(ctx);
    }
    return SUCCEEDED(device->lpVtbl->GetDeviceRemovedReason(device));
}
static inline HRESULT pulse_liquid_connect(PulseLiquid *l,ID3D11Device *device,HMONITOR monitor) {
    static const GUID dxgi_iid={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
    static const GUID output_iid={0x00cddea8,0x939b,0x4b83,{0xa3,0x40,0xa6,0x85,0x22,0x66,0x66,0xcc}};
    IDXGIDevice *dxgi=NULL;IDXGIAdapter *adapter=NULL;
    HRESULT hr=device->lpVtbl->QueryInterface(device,&dxgi_iid,(void **)&dxgi);
    if(FAILED(hr))goto done;
    hr=dxgi->lpVtbl->GetAdapter(dxgi,&adapter);
    if(FAILED(hr))goto done;
    hr=DXGI_ERROR_NOT_FOUND;
    for(UINT i=0;i<32;i++){
        IDXGIOutput *output=NULL;
        if(FAILED(adapter->lpVtbl->EnumOutputs(adapter,i,&output)))break;
        DXGI_OUTPUT_DESC desc={0};
        int matches=SUCCEEDED(output->lpVtbl->GetDesc(output,&desc))&&desc.Monitor==monitor&&desc.AttachedToDesktop;
        if(matches){
            hr=DXGI_ERROR_UNSUPPORTED;
            IDXGIOutput1 *o1=NULL;
            if(desc.Rotation==DXGI_MODE_ROTATION_IDENTITY){
                hr=output->lpVtbl->QueryInterface(output,&output_iid,(void **)&o1);
                if(SUCCEEDED(hr)){
                    hr=o1->lpVtbl->DuplicateOutput(o1,(IUnknown *)device,&l->dup);
                    if(SUCCEEDED(hr)){l->monitor=monitor;l->desktop=desc.DesktopCoordinates;}
                    o1->lpVtbl->Release(o1);
                }
            }
        }
        output->lpVtbl->Release(output);
        if(matches)break;
    }
done:
    if(adapter)adapter->lpVtbl->Release(adapter);
    if(dxgi)dxgi->lpVtbl->Release(dxgi);
    return hr;
}
static inline int pulse_liquid_prepare(PulseLiquid *l,HWND w,ID3D11Device *device,ID3D11DeviceContext *ctx,
                                       int width,int height,int diameter,uint32_t quality,PulseLensOptions optics,int pressured) {
    int was_ready=l->ready!=0;
    int can_keep=(was_ready&&l->output&&l->last_w>0&&l->last_h>0&&!l->masked_input&&l->last_w<=l->ow&&l->last_h<=l->oh);
    l->ready=0;
    if(!pulse_liquid_admitted(w)||width<=0||height<=0||width>2048||height>2048){
        pulse_liquid_note(w,pulse_liquid_enabled(w)?DXGI_ERROR_UNSUPPORTED:S_OK);
        pulse_liquid_note_mask(w,0);
        pulse_liquid_capture_release(l);return 0;
    }
    ULONGLONG now=pulse_liquid_now_ms();
    if(l->failed||now<l->retry_at){
        l->poll_interval=66;
        if(can_keep){l->ready=1;return 1;}
        return 0;
    }
    HMONITOR monitor=MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST);
    RECT r={0};
    if(!GetWindowRect(w,&r)){pulse_liquid_note(w,E_HANDLE);return 0;}
    if(l->dup&&monitor!=l->monitor){pulse_liquid_capture_release(l);can_keep=0;}
    if(!pulse_liquid_shaders(l,device)){pulse_liquid_note(w,E_FAIL);return 0;}
    if(!l->dup){
        HRESULT hr=pulse_liquid_connect(l,device,monitor);
        if(FAILED(hr)){
            pulse_liquid_note(w,hr);l->retry_at=now+2000;l->poll_interval=66;
            if(can_keep){l->ready=1;return 1;}
            return 0;
        }
    }
    /* Single-output, unrotated capture only. Do not drop capture on a transient
     * 1-frame client/window size mismatch while resizing on the same monitor. */
    if(r.left<l->desktop.left||r.top<l->desktop.top||r.right>l->desktop.right||r.bottom>l->desktop.bottom){
        pulse_liquid_note(w,DXGI_ERROR_UNSUPPORTED);pulse_liquid_capture_release(l);return 0;
    }
    if(r.right-r.left!=width||r.bottom-r.top!=height){
        if(can_keep){l->ready=1;return 1;}
        return 0;
    }
    PulseRenderRect display={l->desktop.left,l->desktop.top,l->desktop.right,l->desktop.bottom};
    PulseRenderRect window={r.left,r.top,r.right,r.bottom};
    optics=pulse_render_lens_clamp(optics);
    uint32_t margin=pulse_render_lens_margin(optics);
    PulseRenderRect wanted=pulse_render_crop(display,window,margin+PULSE_LIQUID_EXTRA_PAD);
    PulseRenderRect required=pulse_render_crop(display,window,margin);
    PulseRenderRect cached={l->crop.left,l->crop.top,l->crop.right,l->crop.bottom};
    int covered=l->valid&&!l->masked_input&&pulse_render_contains(cached,required);
    /* Do not allocate a replacement input on a timeout. Sample the
     * existing crop at new desktop coordinates when it covers the lens. */
    DXGI_OUTDUPL_FRAME_INFO info={0};IDXGIResource *resource=NULL;
    int moving=!EqualRect(&l->window,&r);
    int recent_change=l->last_change&&now>=l->last_change&&now-l->last_change<=350u;
    if(moving)l->idle_polls=0;
    const int active_motion=moving||recent_change;
    l->poll_interval=pulse_render_lens_interval_active(optics.refresh,quality,l->idle_polls,pressured,active_motion);
    /* A moving crop miss needs a chance to pick up each desktop present.
     * Bound nonblocking acquire attempts even when input repaints faster. */
    uint32_t minimum_poll=covered?l->poll_interval:(active_motion?8u:16u);
    int poll=!l->last_poll||now-l->last_poll>=minimum_poll;
    if(poll){
        l->last_poll=now;
        HRESULT hr=l->dup->lpVtbl->AcquireNextFrame(l->dup,0,&info,&resource);
        if(hr==DXGI_ERROR_WAIT_TIMEOUT){
            if(l->idle_polls<32u)++l->idle_polls;
            if(!covered){
                if(!l->miss_since)l->miss_since=now;
                /* Reconnect only the duplication object so existing output stays
                 * visible with zero flash while waiting for a fresh desktop frame. */
                if(now-l->miss_since>=120&&(!l->last_reconnect||now-l->last_reconnect>=500)){
                    pulse_liquid_dup_release(l);l->last_reconnect=now;
                }
                if(can_keep){l->ready=1;return 1;}
                pulse_liquid_note(w,hr);return 0;
            }
        }else if(FAILED(hr)){
            pulse_liquid_note(w,hr);pulse_liquid_dup_release(l);l->retry_at=now+2000;
            if(can_keep){l->ready=1;return 1;}
            return 0;
        }else{
            static const GUID texture_iid={0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};
            ID3D11Texture2D *desktop=NULL;
            const int masked=info.ProtectedContentMaskedOut!=0;
            const int desktop_changed=(info.LastPresentTime.QuadPart!=0)&&(info.AccumulatedFrames>0||info.TotalMetadataBufferSize>0||!covered);
            const int fresh=pulse_render_lens_copy(l->masked_input,masked,desktop_changed);
            const int reuse=pulse_render_lens_reuse(covered,masked,desktop_changed);
            if(masked){l->valid=0;l->masked_input=1;can_keep=0;pulse_liquid_note_mask(w,1);}
            if(desktop_changed){l->idle_polls=0;l->last_change=now;}
            else if(l->idle_polls<32u)++l->idle_polls;
#ifdef PULSE_ENABLE_VULKAN
            if(masked){
                /* An older result may predate the OS mask. Only D3D can
                 * produce this sanitized frame in the current draw. */
                pulse_vk_live_release(&l->vk_live);l->vk_ready=0;l->vk_stable_since=0;
            }
#endif
            UINT cw=(UINT)(wanted.right-wanted.left),ch=(UINT)(wanted.bottom-wanted.top);
            if(!reuse&&fresh&&resource&&SUCCEEDED(resource->lpVtbl->QueryInterface(resource,&texture_iid,(void **)&desktop))){
                D3D11_TEXTURE2D_DESC desc={0};desktop->lpVtbl->GetDesc(desktop,&desc);
                D3D11_BOX box={(UINT)(wanted.left-l->desktop.left),(UINT)(wanted.top-l->desktop.top),0,
                               (UINT)(wanted.right-l->desktop.left),(UINT)(wanted.bottom-l->desktop.top),1};
                if(desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM&&desc.SampleDesc.Count==1&&box.right<=desc.Width&&box.bottom<=desc.Height&&
                   pulse_liquid_shaders(l,device)&&pulse_liquid_allocate(l,device,cw,ch,(UINT)width,(UINT)height)){
                    ctx->lpVtbl->CopySubresourceRegion(ctx,(ID3D11Resource *)l->input,0,0,0,0,(ID3D11Resource *)desktop,0,&box);
                    l->crop=(RECT){wanted.left,wanted.top,wanted.right,wanted.bottom};l->valid=1;covered=1;
                    l->masked_input=(uint32_t)masked;
#ifdef PULSE_ENABLE_VULKAN
                    ++l->vk_generation;l->vk_sampled_at=GetTickCount64();
#endif
                    was_ready=0;
                }
                desktop->lpVtbl->Release(desktop);
            }
            if(resource)resource->lpVtbl->Release(resource);
            hr=l->dup->lpVtbl->ReleaseFrame(l->dup);
            if(FAILED(hr)){
                pulse_liquid_note(w,hr);pulse_liquid_dup_release(l);l->retry_at=now+2000;
                if(can_keep){l->ready=1;return 1;}
                return 0;
            }
            if(!l->valid){
                /* Distinguish a masked frame from DuplicateOutput denial. */
                pulse_liquid_note(w,l->masked_input?HRESULT_FROM_WIN32(ERROR_CONTENT_BLOCKED):E_FAIL);
                /* A pointer-only event cannot refresh the image. Leave its
                 * contents invalid and reuse only the allocation on a copy. */
                if(fresh){
                    pulse_liquid_images_release(l);
                    l->last_poll=now;
                    l->poll_interval=pulse_render_lens_interval_active(optics.refresh,quality,0,pressured,1);
                }
                return 0;
            }
        }
    }
    if(!covered||!l->valid){
        if(can_keep){l->ready=1;return 1;}
        return 0;
    }
    l->miss_since=0;
    UINT cw=(UINT)(l->crop.right-l->crop.left),ch=(UINT)(l->crop.bottom-l->crop.top);
    if(!pulse_liquid_allocate_ex(l,device,cw,ch,(UINT)width,(UINT)height,1)||!l->valid)return 0;
    PulseLiquidParams params={{(float)width,(float)height,(float)diameter*.5f,(float)optics.refraction},
        {(float)(r.left-l->crop.left),(float)(r.top-l->crop.top),(float)cw,(float)ch},
        {(float)l->iw,(float)l->ih,(float)optics.blur,(float)optics.dispersion},{(float)optics.highlight/100.0f,0,0,0}};
    recent_change=l->last_change&&now>=l->last_change&&now-l->last_change<=350u;
    l->poll_interval=pulse_render_lens_interval_active(optics.refresh,quality,l->idle_polls,pressured,moving||recent_change);
    int unchanged=was_ready&&memcmp(&params,&l->last_params,sizeof(params))==0;
    l->ready=0;
#ifdef PULSE_ENABLE_VULKAN
    if(!l->vk_checked){l->vk_checked=1;l->vk_disabled=!pulse_vk_live_requested();}
    int vk_suppressed=(GetPropW(w,PULSE_LIQUID_NO_VK_PROP)!=NULL);
    /* The D3D cache can only be reused if D3D rendered its pixels. */
    unchanged=unchanged&&!l->vk_ready;
    l->vk_ready=0;
    if(!l->vk_disabled&&!vk_suppressed&&!l->masked_input){
        if(l->vk_sw!=cw||l->vk_sh!=ch||l->vk_w!=(UINT)width||l->vk_h!=(UINT)height){
            /* Keep the Vulkan device open; recycle only its session once geometry settles. */
            l->vk_stable_since=now;l->vk_ready=0;
            l->vk_sw=cw;l->vk_sh=ch;l->vk_w=(UINT)width;l->vk_h=(UINT)height;
        }
        if(!l->vk_stable_since)l->vk_stable_since=now;
        if(now-l->vk_stable_since>=250u){
            PulseVkLiveFrame frame={.sw=cw,.sh=ch,.x=(uint32_t)params.crop[0],.y=(uint32_t)params.crop[1],
                .w=(uint32_t)width,.h=(uint32_t)height,.radius=(uint32_t)(diameter/2),
                .crop_left=l->crop.left,.crop_top=l->crop.top,.optics=optics,
                .generation=l->vk_generation,.sampled_at=l->vk_sampled_at};
            int result=pulse_vk_live_try(&l->vk_live,device,l->input,l->output,&frame);
            if(result>0){l->vk_ready=1;l->ready=1;}
            else if(result<0)l->vk_disabled=1;
        }
    }
#endif
    if(!l->ready)l->ready=unchanged?1u:(uint32_t)pulse_liquid_render(l,device,ctx,&params);
    if(l->ready){
        pulse_liquid_note_mask(w,l->masked_input);
        pulse_liquid_note(w,S_OK);
        l->last_params=params;l->window=r;
        l->last_w=(UINT)width;l->last_h=(UINT)height;
        if(!l->fade_start)l->fade_start=now;
    }
    return l->ready!=0;
}
static inline int pulse_liquid_draw(PulseLiquid *l,PulseD2D *d,int width,int height,int scale,float opacity) {
    if(!l->ready||!l->output||!d->active||!d->gpu)return 0;
    if(l->bitmap_target!=d->target)pulse_liquid_bitmap_release(l);
    if(!l->bitmap){
        static const GUID surface_iid={0xcafcb56c,0x6ac3,0x4889,{0xbf,0x47,0x9e,0x23,0xbb,0xd2,0x60,0xec}};
        IDXGISurface *surface=NULL;
        if(FAILED(l->output->lpVtbl->QueryInterface(l->output,&surface_iid,(void **)&surface)))return 0;
        D2D1_BITMAP_PROPERTIES props={0};
        props.pixelFormat.format=DXGI_FORMAT_B8G8R8A8_UNORM;props.pixelFormat.alphaMode=D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.dpiX=96;props.dpiY=96;
        HRESULT hr=d->target->lpVtbl->CreateSharedBitmap(d->target,&surface_iid,surface,&props,&l->bitmap);
        surface->lpVtbl->Release(surface);
        if(FAILED(hr))return 0;
        l->bitmap_target=d->target;
    }
    float sw=(l->last_w>0&&l->last_w<=l->ow)?(float)l->last_w:(float)width;
    float sh=(l->last_h>0&&l->last_h<=l->oh)?(float)l->last_h:(float)height;
    D2D1_RECT_F src={0,0,sw,sh},dst={0,0,(float)(width*scale),(float)(height*scale)};
    d->target->lpVtbl->DrawBitmap(d->target,l->bitmap,&dst,opacity,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,&src);
    return 1;
}
#endif
