/* Optional Direct2D/DirectWrite DC renderer. Owner-thread only.
 * System DLLs, no static import, no process-global factory or COM init.
 * The DC target is software: bounded transitional rendering, not GPU
 * acceleration. Failed frames are redrawn completely by the caller. */
#ifndef PULSE_RENDER_D2D_WIN32_H
#define PULSE_RENDER_D2D_WIN32_H
#include <windows.h>
#include <unknwn.h>
#include <dwrite.h>
/* MinGW d2d1.h replaces DECLARE_INTERFACE for its forward declarations.
 * Keep that workaround local to the Direct2D header, otherwise downstream
 * shell COM declarations lose their C typedefs (Zig 0.17.1). */
#pragma push_macro("DECLARE_INTERFACE")
#include <d2d1.h>
#pragma pop_macro("DECLARE_INTERFACE")
#include <stdint.h>
#include <math.h>
#include <string.h>
typedef HRESULT (WINAPI *PulseD2DCreate)(D2D1_FACTORY_TYPE,REFIID,const D2D1_FACTORY_OPTIONS *,void **);
typedef HRESULT (WINAPI *PulseDWCreate)(DWRITE_FACTORY_TYPE,REFIID,IUnknown **);
enum { PULSE_D2D_TEXT_SLOTS=32,PULSE_D2D_TEXT_LIMIT=128,PULSE_D2D_BMP_SLOTS=6 };
typedef struct {
    IDWriteTextLayout *layout;
    UINT32 length;
    int width,height;
    WCHAR text[PULSE_D2D_TEXT_LIMIT];
} PulseD2DTextEntry;
typedef struct {
    ID2D1Bitmap *bmp;
    ID2D1BitmapBrush *brush;
    uint64_t gen;
    int w,h;
} PulseD2DBmpEntry;
typedef struct {
    HMODULE d2d,dwrite;
    ID2D1Factory *factory;
    ID2D1RenderTarget *target;
    ID2D1SolidColorBrush *brush;
    ID2D1LinearGradientBrush *gradient;
    COLORREF gradient_top,gradient_bottom;
    IDWriteFactory *writer;
    IDWriteTextFormat *format;
    IDWriteTextFormat *format_left;
    int height,failed,active,scene_failed,gpu,layer_active;
    int scene_width,scene_height;
    ID2D1Layer *layer;
    ID2D1RoundedRectangleGeometry *mask;
    int mask_width,mask_height,mask_roundness;
    struct {float c,r0,r1,start,sweep;ID2D1PathGeometry *path;} sectors[64];
    unsigned sector_next;
    PulseD2DTextEntry text_cache[PULSE_D2D_TEXT_SLOTS];
    unsigned text_next;
    PulseD2DBmpEntry bmps[PULSE_D2D_BMP_SLOTS];
    uint64_t text_hits,text_misses;
} PulseD2D;
static inline void pulse_d2d_clear_text_cache(PulseD2D *d){
    for(unsigned i=0;i<PULSE_D2D_TEXT_SLOTS;i++){
        if(d->text_cache[i].layout)d->text_cache[i].layout->lpVtbl->Release(d->text_cache[i].layout);
        d->text_cache[i]=(PulseD2DTextEntry){0};
    }
    d->text_next=0;
}
static inline void pulse_d2d_clear_bmps(PulseD2D *d){
    for(unsigned i=0;i<PULSE_D2D_BMP_SLOTS;i++){
        if(d->bmps[i].brush)ID2D1BitmapBrush_Release(d->bmps[i].brush);
        if(d->bmps[i].bmp)ID2D1Bitmap_Release(d->bmps[i].bmp);
        d->bmps[i]=(PulseD2DBmpEntry){0};
    }
}
static inline void pulse_d2d_release_target(PulseD2D *d) {
    if(d->layer_active&&d->target)ID2D1RenderTarget_PopLayer(d->target);
    d->layer_active=0;
    if(d->active&&d->target)ID2D1RenderTarget_EndDraw(d->target,NULL,NULL);
    pulse_d2d_clear_bmps(d);
    if(d->layer)ID2D1Layer_Release(d->layer);
    if(d->mask)ID2D1RoundedRectangleGeometry_Release(d->mask);
    d->layer=NULL;d->mask=NULL;d->mask_width=0;d->gpu=0;
    d->active=0;
    if(d->gradient)ID2D1LinearGradientBrush_Release(d->gradient);
    d->gradient=NULL;
    if(d->brush)ID2D1SolidColorBrush_Release(d->brush);
    if(d->target)ID2D1RenderTarget_Release(d->target);
    d->brush=NULL;d->target=NULL;
}
static inline void pulse_d2d_dispose(PulseD2D *d) {
    pulse_d2d_release_target(d);
    for(unsigned i=0;i<64;i++)if(d->sectors[i].path)ID2D1PathGeometry_Release(d->sectors[i].path);
    pulse_d2d_clear_text_cache(d);
    if(d->format_left)d->format_left->lpVtbl->Release(d->format_left);
    if(d->format)d->format->lpVtbl->Release(d->format);
    if(d->writer)d->writer->lpVtbl->Release(d->writer);
    if(d->factory)ID2D1Factory_Release(d->factory);
    if(d->dwrite)FreeLibrary(d->dwrite);
    if(d->d2d)FreeLibrary(d->d2d);
    *d=(PulseD2D){0};
}
static inline D2D1_COLOR_F pulse_d2d_color(COLORREF c) {
    return (D2D1_COLOR_F){GetRValue(c)/255.0f,GetGValue(c)/255.0f,GetBValue(c)/255.0f,1.0f};
}
static inline int pulse_d2d_factories(PulseD2D *d) {
    if(d->failed)return 0;
    if(d->factory&&d->writer)return 1;
    /* Local GUID values avoid requiring a new import library. */
    static const GUID factory_iid={0x06152247,0x6f50,0x465a,{0x92,0x45,0x11,0x8b,0xfd,0x3b,0x60,0x07}};
    static const GUID writer_iid={0xb859ee5a,0xd838,0x4b5b,{0xa2,0xe8,0x1a,0xdc,0x7d,0x93,0xdb,0x48}};
    if(!d->factory||!d->writer){
    d->d2d=LoadLibraryExW(L"d2d1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    d->dwrite=LoadLibraryExW(L"dwrite.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!d->d2d||!d->dwrite)goto failed;
    PulseD2DCreate create=(PulseD2DCreate)(void *)GetProcAddress(d->d2d,"D2D1CreateFactory");
    PulseDWCreate write=(PulseDWCreate)(void *)GetProcAddress(d->dwrite,"DWriteCreateFactory");
    if(!create||!write)goto failed;
    if(FAILED(create(D2D1_FACTORY_TYPE_SINGLE_THREADED,&factory_iid,NULL,(void **)&d->factory)))goto failed;
    if(FAILED(write(DWRITE_FACTORY_TYPE_ISOLATED,&writer_iid,(IUnknown **)&d->writer)))goto failed;
    }
    return 1;
failed:
    pulse_d2d_dispose(d);d->failed=1;return 0;
}
static inline void pulse_d2d_apply_text_params(PulseD2D *d) {
    if(!d->target||!d->writer)return;
    ID2D1RenderTarget_SetTextAntialiasMode(d->target,D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    IDWriteRenderingParams *base=NULL,*custom=NULL;
    if(SUCCEEDED(d->writer->lpVtbl->CreateRenderingParams(d->writer,&base))&&base){
        float gamma=base->lpVtbl->GetGamma(base);
        float contrast=base->lpVtbl->GetEnhancedContrast(base);
        if(SUCCEEDED(d->writer->lpVtbl->CreateCustomRenderingParams(d->writer,gamma,contrast,0.0f,
            DWRITE_PIXEL_GEOMETRY_FLAT,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,&custom))&&custom){
            ID2D1RenderTarget_SetTextRenderingParams(d->target,custom);
            custom->lpVtbl->Release(custom);
        }
        base->lpVtbl->Release(base);
    }
}
static inline int pulse_d2d_init(PulseD2D *d) {
    if(d->target)return !d->gpu;
    if(!pulse_d2d_factories(d))return 0;
    D2D1_RENDER_TARGET_PROPERTIES props={0};
    props.type=D2D1_RENDER_TARGET_TYPE_SOFTWARE;
    props.pixelFormat.format=DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode=D2D1_ALPHA_MODE_IGNORE;
    props.dpiX=96.0f;props.dpiY=96.0f;
    if(FAILED(ID2D1Factory_CreateDCRenderTarget(d->factory,&props,(ID2D1DCRenderTarget **)&d->target)))goto failed;
    D2D1_COLOR_F color=pulse_d2d_color(RGB(0,0,0));
    if(FAILED(ID2D1RenderTarget_CreateSolidColorBrush(d->target,&color,NULL,&d->brush)))goto failed;
    pulse_d2d_apply_text_params(d);
    return 1;
failed:
    pulse_d2d_dispose(d);d->failed=1;return 0;
}
static inline int pulse_d2d_format(PulseD2D *d,int font_height) {
    if(font_height<=0)return 0;
    if(!d->format||d->height!=font_height){
        pulse_d2d_clear_text_cache(d);
        if(d->format_left){d->format_left->lpVtbl->Release(d->format_left);d->format_left=NULL;}
        if(d->format){d->format->lpVtbl->Release(d->format);d->format=NULL;}
        if(FAILED(d->writer->lpVtbl->CreateTextFormat(d->writer,L"Segoe UI",NULL,DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,(float)font_height,L"",&d->format)))goto failed;
        if(FAILED(d->format->lpVtbl->SetTextAlignment(d->format,DWRITE_TEXT_ALIGNMENT_CENTER))||
           FAILED(d->format->lpVtbl->SetParagraphAlignment(d->format,DWRITE_PARAGRAPH_ALIGNMENT_CENTER))||
           FAILED(d->format->lpVtbl->SetWordWrapping(d->format,DWRITE_WORD_WRAPPING_NO_WRAP)))goto failed;
        IDWriteInlineObject *ellipsis=NULL;
        DWRITE_TRIMMING trim={DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
        if(SUCCEEDED(d->writer->lpVtbl->CreateEllipsisTrimmingSign(d->writer,d->format,&ellipsis))){
            (void)d->format->lpVtbl->SetTrimming(d->format,&trim,ellipsis);
            ellipsis->lpVtbl->Release(ellipsis);
        }
        d->height=font_height;
    }
    return 1;
failed:
    pulse_d2d_dispose(d);d->failed=1;return 0;
}
static inline int pulse_d2d_begin(PulseD2D *d,HDC dc,int w,int h,int font_height) {
    if(w<=0||h<=0||(uint64_t)w*h>1048576u||!pulse_d2d_init(d)||!pulse_d2d_format(d,font_height))return 0;
    RECT bounds={0,0,w,h};
    GdiFlush();
    if(FAILED(ID2D1DCRenderTarget_BindDC((ID2D1DCRenderTarget *)d->target,dc,&bounds)))goto failed;
    ID2D1RenderTarget_BeginDraw(d->target);d->active=1;d->scene_failed=0;
    return 1;
failed:
    pulse_d2d_dispose(d);d->failed=1;return 0;
}
static inline int pulse_d2d_end(PulseD2D *d) {
    if(!d->active)return 0;
    if(d->layer_active){ID2D1RenderTarget_PopLayer(d->target);d->layer_active=0;}
    d->active=0;
    HRESULT hr=ID2D1RenderTarget_EndDraw(d->target,NULL,NULL);
    if(SUCCEEDED(hr)&&!d->scene_failed)return 1;
    /* No repeated device creation in a failing window. Next window retries. */
    pulse_d2d_dispose(d);d->failed=1;return 0;
}
static inline ID2D1Brush *pulse_d2d_brush(PulseD2D *d,COLORREF color) {
    D2D1_COLOR_F value=pulse_d2d_color(color);
    ID2D1SolidColorBrush_SetColor(d->brush,&value);
    return (ID2D1Brush *)d->brush;
}
static inline D2D1_RECT_F pulse_d2d_rect(RECT r) {
    return (D2D1_RECT_F){(float)r.left,(float)r.top,(float)r.right,(float)r.bottom};
}
static inline void pulse_d2d_clear(PulseD2D *d,COLORREF color) {
    D2D1_COLOR_F value=pulse_d2d_color(color);
    if(d->layer_active){
        D2D1_RECT_F rect={0,0,(float)d->scene_width,(float)d->scene_height};
        ID2D1RenderTarget_FillRectangle(d->target,&rect,pulse_d2d_brush(d,color));
    }else ID2D1RenderTarget_Clear(d->target,&value);
}
static inline void pulse_d2d_fill(PulseD2D *d,RECT box,COLORREF color) {
    if(box.right<=box.left||box.bottom<=box.top)return;
    D2D1_RECT_F rect=pulse_d2d_rect(box);
    ID2D1RenderTarget_FillRectangle(d->target,&rect,pulse_d2d_brush(d,color));
}
/* A target-bound brush cached by its two colors. The scene geometry can
 * change without creating new gradient resources. */
static inline int pulse_d2d_gradient_alpha(PulseD2D *d,RECT box,COLORREF top,COLORREF bottom,float opacity){
    if(box.right<=box.left||box.bottom<=box.top)return 0;
    if(!d->gradient||d->gradient_top!=top||d->gradient_bottom!=bottom){
        if(d->gradient){ID2D1LinearGradientBrush_Release(d->gradient);d->gradient=NULL;}
        D2D1_GRADIENT_STOP stops[]={{0,pulse_d2d_color(top)},{1,pulse_d2d_color(bottom)}};
        ID2D1GradientStopCollection *collection=NULL;
        if(FAILED(d->target->lpVtbl->CreateGradientStopCollection(d->target,stops,2,D2D1_GAMMA_2_2,D2D1_EXTEND_MODE_CLAMP,&collection)))return 0;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props={{0,0},{0,1}};
        HRESULT hr=ID2D1RenderTarget_CreateLinearGradientBrush(d->target,&props,NULL,collection,&d->gradient);
        ID2D1GradientStopCollection_Release(collection);
        if(FAILED(hr))return 0;
        d->gradient_top=top;d->gradient_bottom=bottom;
    }
    ID2D1LinearGradientBrush_SetOpacity(d->gradient,opacity);
    ID2D1LinearGradientBrush_SetStartPoint(d->gradient,((D2D1_POINT_2F){0,(float)box.top}));
    ID2D1LinearGradientBrush_SetEndPoint(d->gradient,((D2D1_POINT_2F){0,(float)box.bottom}));
    D2D1_RECT_F rect=pulse_d2d_rect(box);
    ID2D1RenderTarget_FillRectangle(d->target,&rect,(ID2D1Brush *)d->gradient);
    return 1;
}
static inline int pulse_d2d_gradient(PulseD2D *d,RECT box,COLORREF top,COLORREF bottom){
    return pulse_d2d_gradient_alpha(d,box,top,bottom,1.0f);
}
static inline void pulse_d2d_fill_alpha(PulseD2D *d,RECT box,COLORREF c,float alpha){
    D2D1_COLOR_F color=pulse_d2d_color(c);color.a=alpha;
    ID2D1SolidColorBrush_SetColor(d->brush,&color);
    D2D1_RECT_F rect=pulse_d2d_rect(box);
    ID2D1RenderTarget_FillRectangle(d->target,&rect,(ID2D1Brush *)d->brush);
}
static inline void pulse_d2d_round(PulseD2D *d,RECT box,float radius,COLORREF color,float stroke) {
    if(box.right<=box.left||box.bottom<=box.top)return;
    D2D1_ROUNDED_RECT rect={pulse_d2d_rect(box),radius,radius};
    ID2D1Brush *brush=pulse_d2d_brush(d,color);
    if(stroke>0)ID2D1RenderTarget_DrawRoundedRectangle(d->target,&rect,brush,stroke,NULL);
    else ID2D1RenderTarget_FillRoundedRectangle(d->target,&rect,brush);
}
static inline void pulse_d2d_round_alpha(PulseD2D *d,RECT box,float radius,COLORREF color,float alpha,float stroke) {
    if(box.right<=box.left||box.bottom<=box.top||alpha<=0.0f)return;
    D2D1_COLOR_F value=pulse_d2d_color(color);value.a=alpha>1.0f?1.0f:alpha;
    ID2D1SolidColorBrush_SetColor(d->brush,&value);
    D2D1_ROUNDED_RECT rect={pulse_d2d_rect(box),radius,radius};
    if(stroke>0)ID2D1RenderTarget_DrawRoundedRectangle(d->target,&rect,(ID2D1Brush *)d->brush,stroke,NULL);
    else ID2D1RenderTarget_FillRoundedRectangle(d->target,&rect,(ID2D1Brush *)d->brush);
}
static inline void pulse_d2d_text(PulseD2D *d,const WCHAR *text,RECT box,COLORREF color) {
    if(box.right<=box.left||box.bottom<=box.top)return;
    D2D1_RECT_F rect=pulse_d2d_rect(box);
    UINT32 len=(UINT32)lstrlenW(text);
    if(!len)return;
    int width=box.right-box.left,height=box.bottom-box.top;
    IDWriteTextLayout *layout=NULL;
    if(len<=PULSE_D2D_TEXT_LIMIT){
        for(unsigned i=0;i<PULSE_D2D_TEXT_SLOTS;i++){
            PulseD2DTextEntry *e=&d->text_cache[i];
            if(e->layout&&e->length==len&&e->width==width&&e->height==height&&
               !memcmp(e->text,text,len*sizeof(WCHAR))){
                layout=e->layout;if(d->text_hits<UINT64_MAX)++d->text_hits;break;
            }
        }
        if(!layout){
            if(d->text_misses<UINT64_MAX)++d->text_misses;
            IDWriteTextLayout *fresh=NULL;
            if(SUCCEEDED(d->writer->lpVtbl->CreateTextLayout(d->writer,text,len,d->format,(float)width,(float)height,&fresh))&&fresh){
                PulseD2DTextEntry *e=&d->text_cache[d->text_next++%PULSE_D2D_TEXT_SLOTS];
                if(e->layout)e->layout->lpVtbl->Release(e->layout);
                e->layout=fresh;e->length=len;e->width=width;e->height=height;
                memcpy(e->text,text,len*sizeof(WCHAR));layout=fresh;
            }
        }
    }
    if(layout){
        D2D1_POINT_2F origin={(float)box.left,(float)box.top};
        d->target->lpVtbl->DrawTextLayout(d->target,origin,layout,pulse_d2d_brush(d,color),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }else ID2D1RenderTarget_DrawText(d->target,text,len,d->format,&rect,
        pulse_d2d_brush(d,color),D2D1_DRAW_TEXT_OPTIONS_CLIP,DWRITE_MEASURING_MODE_NATURAL);
}
static inline void pulse_d2d_push_clip(PulseD2D *d,RECT box) {
    D2D1_RECT_F rect=pulse_d2d_rect(box);
    ID2D1RenderTarget_PushAxisAlignedClip((ID2D1RenderTarget *)d->target,&rect,D2D1_ANTIALIAS_MODE_ALIASED);
}
static inline void pulse_d2d_pop_clip(PulseD2D *d) {
    ID2D1RenderTarget_PopAxisAlignedClip((ID2D1RenderTarget *)d->target);
}
/* Native vector arc geometry, not polygon approximations. Immutable paths
 * are cached by complete geometry key in a bounded FIFO. */
static inline D2D1_POINT_2F pulse_d2d_polar(float c,float r,float degrees) {
    float a=degrees*.017453292519943295f;
    return (D2D1_POINT_2F){c+r*cosf(a),c+r*sinf(a)};
}
static inline void pulse_d2d_disk(PulseD2D *d,float c,float r,COLORREF color,float stroke) {
    if(r<=0)return;
    D2D1_ELLIPSE ellipse={{c,c},r,r};
    ID2D1Brush *brush=pulse_d2d_brush(d,color);
    ID2D1RenderTarget *target=(ID2D1RenderTarget *)d->target;
    if(stroke>0)ID2D1RenderTarget_DrawEllipse(target,&ellipse,brush,stroke,NULL);
    else ID2D1RenderTarget_FillEllipse(target,&ellipse,brush);
}
static inline void pulse_d2d_line(PulseD2D *d,D2D1_POINT_2F a,D2D1_POINT_2F b,COLORREF color,float width) {
    ID2D1RenderTarget_DrawLine((ID2D1RenderTarget *)d->target,a,b,pulse_d2d_brush(d,color),width,NULL);
}
static inline void pulse_d2d_sector(PulseD2D *d,float c,float r0,float r1,float start,float sweep,COLORREF color) {
    if(!isfinite(c)||!isfinite(r0)||!isfinite(r1)||!isfinite(start)||!isfinite(sweep)||
       r0<0||r1<=r0||sweep<=0||sweep>=360)return;
    ID2D1PathGeometry *path=NULL;
    for(unsigned i=0;i<64;i++){
        if(d->sectors[i].path&&d->sectors[i].c==c&&d->sectors[i].r0==r0&&d->sectors[i].r1==r1&&
           d->sectors[i].start==start&&d->sectors[i].sweep==sweep){path=d->sectors[i].path;break;}
    }
    if(!path){
        ID2D1GeometrySink *sink=NULL;
        if(FAILED(ID2D1Factory_CreatePathGeometry(d->factory,&path))){d->scene_failed=1;return;}
        if(FAILED(ID2D1PathGeometry_Open(path,&sink))){ID2D1PathGeometry_Release(path);d->scene_failed=1;return;}
        D2D1_ARC_SIZE size=sweep>180?D2D1_ARC_SIZE_LARGE:D2D1_ARC_SIZE_SMALL;
        D2D1_ARC_SEGMENT outer={pulse_d2d_polar(c,r1,start+sweep),{r1,r1},0,D2D1_SWEEP_DIRECTION_CLOCKWISE,size};
        ID2D1GeometrySink_BeginFigure(sink,pulse_d2d_polar(c,r1,start),D2D1_FIGURE_BEGIN_FILLED);
        ID2D1GeometrySink_AddArc(sink,&outer);
        ID2D1GeometrySink_AddLine(sink,pulse_d2d_polar(c,r0,start+sweep));
        if(r0>0){
            D2D1_ARC_SEGMENT inner={pulse_d2d_polar(c,r0,start),{r0,r0},0,D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,size};
            ID2D1GeometrySink_AddArc(sink,&inner);
        }
        ID2D1GeometrySink_EndFigure(sink,D2D1_FIGURE_END_CLOSED);
        HRESULT hr=ID2D1GeometrySink_Close(sink);ID2D1GeometrySink_Release(sink);
        if(FAILED(hr)){ID2D1PathGeometry_Release(path);d->scene_failed=1;return;}
        unsigned i=d->sector_next++%64u;
        if(d->sectors[i].path)ID2D1PathGeometry_Release(d->sectors[i].path);
        d->sectors[i].path=path;d->sectors[i].c=c;d->sectors[i].r0=r0;d->sectors[i].r1=r1;
        d->sectors[i].start=start;d->sectors[i].sweep=sweep;
    }
    ID2D1RenderTarget_FillGeometry((ID2D1RenderTarget *)d->target,(ID2D1Geometry *)path,pulse_d2d_brush(d,color),NULL);
}
/* GPU rendering into a premultiplied DXGI surface. Use a single masked
 * opacity layer so overlaps are blended before applying window opacity. */
static inline int pulse_d2d_gpu_target(PulseD2D *d,IDXGISurface *surface) {
    if(d->target||!pulse_d2d_factories(d))return 0;
    D2D1_RENDER_TARGET_PROPERTIES props={0};
    props.type=D2D1_RENDER_TARGET_TYPE_DEFAULT;
    props.pixelFormat.format=DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode=D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX=96;props.dpiY=96;
    if(FAILED(ID2D1Factory_CreateDxgiSurfaceRenderTarget(d->factory,surface,&props,&d->target)))goto failed;
    D2D1_COLOR_F color={0,0,0,1};
    if(FAILED(ID2D1RenderTarget_CreateSolidColorBrush(d->target,&color,NULL,&d->brush)))goto failed;
    if(FAILED(ID2D1RenderTarget_CreateLayer(d->target,NULL,&d->layer)))goto failed;
    pulse_d2d_apply_text_params(d);
    d->gpu=1;return 1;
failed:
    pulse_d2d_dispose(d);d->failed=1;return 0;
}
static inline int pulse_d2d_gpu_begin(PulseD2D *d,int w,int h,int roundness,BYTE alpha,int font_height) {
    if(!d->gpu||!d->target||d->active||w<=0||h<=0||!pulse_d2d_format(d,font_height))return 0;
    if(!d->mask||d->mask_width!=w||d->mask_height!=h||d->mask_roundness!=roundness){
        if(d->mask){ID2D1RoundedRectangleGeometry_Release(d->mask);d->mask=NULL;}
        float r=fminf((float)roundness*.5f,(float)(w<h?w:h)*.5f);
        D2D1_ROUNDED_RECT rounded={{0,0,(float)w,(float)h},r,r};
        if(FAILED(ID2D1Factory_CreateRoundedRectangleGeometry(d->factory,&rounded,&d->mask)))return 0;
        d->mask_width=w;d->mask_height=h;d->mask_roundness=roundness;
    }
    ID2D1RenderTarget_BeginDraw(d->target);
    D2D1_COLOR_F transparent={0,0,0,0};
    ID2D1RenderTarget_Clear(d->target,&transparent);
    D2D1_LAYER_PARAMETERS params={0};
    params.contentBounds=(D2D1_RECT_F){0,0,(float)w,(float)h};
    params.geometricMask=(ID2D1Geometry *)d->mask;
    params.maskAntialiasMode=D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
    params.maskTransform._11=1;params.maskTransform._22=1;
    params.opacity=(float)alpha/255.0f;
    ID2D1RenderTarget_PushLayer(d->target,&params,d->layer);
    d->active=1;d->layer_active=1;d->scene_failed=0;
    d->scene_width=w;d->scene_height=h;return 1;
}
static inline void pulse_d2d_text_left(PulseD2D *d,const WCHAR *text,RECT box,COLORREF color) {
    if(!d||!d->target||!d->writer||!text||!text[0]||box.right<=box.left||box.bottom<=box.top)return;
    if(!d->format_left&&d->height>0){
        if(SUCCEEDED(d->writer->lpVtbl->CreateTextFormat(d->writer,L"Segoe UI",NULL,DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,(float)d->height,L"",&d->format_left))&&d->format_left){
            (void)d->format_left->lpVtbl->SetTextAlignment(d->format_left,DWRITE_TEXT_ALIGNMENT_LEADING);
            (void)d->format_left->lpVtbl->SetParagraphAlignment(d->format_left,DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            (void)d->format_left->lpVtbl->SetWordWrapping(d->format_left,DWRITE_WORD_WRAPPING_NO_WRAP);
            IDWriteInlineObject *ellipsis=NULL;
            DWRITE_TRIMMING trim={DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            if(SUCCEEDED(d->writer->lpVtbl->CreateEllipsisTrimmingSign(d->writer,d->format_left,&ellipsis))){
                (void)d->format_left->lpVtbl->SetTrimming(d->format_left,&trim,ellipsis);
                ellipsis->lpVtbl->Release(ellipsis);
            }
        }
    }
    IDWriteTextFormat *fmt=d->format_left?d->format_left:d->format;
    if(!fmt)return;
    D2D1_RECT_F rect=pulse_d2d_rect(box);
    ID2D1RenderTarget_DrawText(d->target,text,(UINT32)lstrlenW(text),fmt,&rect,
        pulse_d2d_brush(d,color),D2D1_DRAW_TEXT_OPTIONS_CLIP,DWRITE_MEASURING_MODE_NATURAL);
}
static inline int pulse_d2d_draw_bgra(PulseD2D *d,unsigned slot,const uint8_t *bgra,int bw,int bh,uint64_t gen,RECT dest,float radius,float alpha) {
    if(!d||!d->target||!bgra||bw<=0||bh<=0||slot>=PULSE_D2D_BMP_SLOTS||dest.right<=dest.left||dest.bottom<=dest.top||alpha<=0.0f)return 0;
    PulseD2DBmpEntry *e=&d->bmps[slot];
    if(!e->bmp||!e->brush||e->gen!=gen||e->w!=bw||e->h!=bh){
        if(e->brush){ID2D1BitmapBrush_Release(e->brush);e->brush=NULL;}
        if(e->bmp){ID2D1Bitmap_Release(e->bmp);e->bmp=NULL;}
        D2D1_SIZE_U sz={(UINT32)bw,(UINT32)bh};
        D2D1_BITMAP_PROPERTIES props={{DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED},96.0f,96.0f};
        if(FAILED(d->target->lpVtbl->CreateBitmap(d->target,sz,bgra,(UINT32)bw*4u,&props,&e->bmp))||!e->bmp)return 0;
        D2D1_BITMAP_BRUSH_PROPERTIES bprops={D2D1_EXTEND_MODE_CLAMP,D2D1_EXTEND_MODE_CLAMP,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR};
        if(FAILED(d->target->lpVtbl->CreateBitmapBrush(d->target,e->bmp,&bprops,NULL,&e->brush))||!e->brush){
            ID2D1Bitmap_Release(e->bmp);e->bmp=NULL;return 0;
        }
        e->gen=gen;e->w=bw;e->h=bh;
    }
    float dw=(float)(dest.right-dest.left),dh=(float)(dest.bottom-dest.top);
    D2D1_MATRIX_3X2_F xf={0};
    xf._11=dw/(float)bw;xf._22=dh/(float)bh;xf._31=(float)dest.left;xf._32=(float)dest.top;
    ID2D1BitmapBrush_SetTransform(e->brush,&xf);
    ID2D1BitmapBrush_SetOpacity(e->brush,alpha>1.0f?1.0f:alpha);
    D2D1_ROUNDED_RECT rr={pulse_d2d_rect(dest),radius,radius};
    ID2D1RenderTarget_FillRoundedRectangle(d->target,&rr,(ID2D1Brush *)e->brush);
    return 1;
}
enum {
    PULSE_ICON_PLAY=1,PULSE_ICON_PAUSE=2,PULSE_ICON_PREV=3,PULSE_ICON_NEXT=4,
    PULSE_ICON_VOLUME=5,PULSE_ICON_MUTE=6,PULSE_ICON_BATTERY=7,PULSE_ICON_BOLT=8,
    PULSE_ICON_WHEEL=9,PULSE_ICON_GEAR=10,PULSE_ICON_CLOSE=11,PULSE_ICON_CHEV_L=12,
    PULSE_ICON_CHEV_R=13,PULSE_ICON_MUSIC=14,PULSE_ICON_TIMER=15,PULSE_ICON_CLOUD=16,
    PULSE_ICON_FOLDER=17,PULSE_ICON_TRASH=18
};
static inline void pulse_d2d_tri(PulseD2D *d,D2D1_POINT_2F p0,D2D1_POINT_2F p1,D2D1_POINT_2F p2,COLORREF color) {
    if(!d||!d->factory||!d->target)return;
    ID2D1PathGeometry *path=NULL;
    ID2D1GeometrySink *sink=NULL;
    if(FAILED(ID2D1Factory_CreatePathGeometry(d->factory,&path))||!path)return;
    if(SUCCEEDED(ID2D1PathGeometry_Open(path,&sink))&&sink){
        ID2D1GeometrySink_BeginFigure(sink,p0,D2D1_FIGURE_BEGIN_FILLED);
        ID2D1GeometrySink_AddLine(sink,p1);
        ID2D1GeometrySink_AddLine(sink,p2);
        ID2D1GeometrySink_EndFigure(sink,D2D1_FIGURE_END_CLOSED);
        if(SUCCEEDED(ID2D1GeometrySink_Close(sink))){
            ID2D1RenderTarget_FillGeometry(d->target,(ID2D1Geometry *)path,pulse_d2d_brush(d,color),NULL);
        }
        ID2D1GeometrySink_Release(sink);
    }
    ID2D1PathGeometry_Release(path);
}
static inline void pulse_d2d_icon(PulseD2D *d,int kind,RECT box,COLORREF color,float stroke) {
    if(!d||!d->target||box.right<=box.left||box.bottom<=box.top)return;
    float cx=(float)(box.left+box.right)*0.5f,cy=(float)(box.top+box.bottom)*0.5f;
    float s=fminf((float)(box.right-box.left),(float)(box.bottom-box.top))*0.42f;
    if(s<3.0f)return;
    if(stroke<1.2f)stroke=1.2f;
    ID2D1Brush *br=pulse_d2d_brush(d,color);
    switch(kind){
        case PULSE_ICON_PLAY:
            pulse_d2d_tri(d,(D2D1_POINT_2F){cx-s*0.55f,cy-s*0.85f},(D2D1_POINT_2F){cx+s*0.85f,cy},(D2D1_POINT_2F){cx-s*0.55f,cy+s*0.85f},color);
            break;
        case PULSE_ICON_PAUSE:{
            D2D1_ROUNDED_RECT l={{cx-s*0.62f,cy-s*0.78f,cx-s*0.18f,cy+s*0.78f},s*0.15f,s*0.15f};
            D2D1_ROUNDED_RECT r={{cx+s*0.18f,cy-s*0.78f,cx+s*0.62f,cy+s*0.78f},s*0.15f,s*0.15f};
            ID2D1RenderTarget_FillRoundedRectangle(d->target,&l,br);
            ID2D1RenderTarget_FillRoundedRectangle(d->target,&r,br);
            break;
        }
        case PULSE_ICON_PREV:{
            D2D1_ROUNDED_RECT bar={{cx-s*0.82f,cy-s*0.72f,cx-s*0.52f,cy+s*0.72f},s*0.10f,s*0.10f};
            ID2D1RenderTarget_FillRoundedRectangle(d->target,&bar,br);
            pulse_d2d_tri(d,(D2D1_POINT_2F){cx+s*0.78f,cy-s*0.75f},(D2D1_POINT_2F){cx-s*0.38f,cy},(D2D1_POINT_2F){cx+s*0.78f,cy+s*0.75f},color);
            break;
        }
        case PULSE_ICON_NEXT:{
            D2D1_ROUNDED_RECT bar={{cx+s*0.52f,cy-s*0.72f,cx+s*0.82f,cy+s*0.72f},s*0.10f,s*0.10f};
            ID2D1RenderTarget_FillRoundedRectangle(d->target,&bar,br);
            pulse_d2d_tri(d,(D2D1_POINT_2F){cx-s*0.78f,cy-s*0.75f},(D2D1_POINT_2F){cx+s*0.38f,cy},(D2D1_POINT_2F){cx-s*0.78f,cy+s*0.75f},color);
            break;
        }
        case PULSE_ICON_VOLUME:
        case PULSE_ICON_MUTE:{
            D2D1_ROUNDED_RECT spk={{cx-s*0.88f,cy-s*0.35f,cx-s*0.42f,cy+s*0.35f},s*0.10f,s*0.10f};
            ID2D1RenderTarget_FillRoundedRectangle(d->target,&spk,br);
            pulse_d2d_tri(d,(D2D1_POINT_2F){cx-s*0.55f,cy},(D2D1_POINT_2F){cx+s*0.05f,cy-s*0.72f},(D2D1_POINT_2F){cx+s*0.05f,cy+s*0.72f},color);
            if(kind==PULSE_ICON_MUTE){
                pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.30f,cy-s*0.42f},(D2D1_POINT_2F){cx+s*0.90f,cy+s*0.42f},color,stroke);
                pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.90f,cy-s*0.42f},(D2D1_POINT_2F){cx+s*0.30f,cy+s*0.42f},color,stroke);
            }else{
                pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.38f,cy-s*0.36f},(D2D1_POINT_2F){cx+s*0.38f,cy+s*0.36f},color,stroke);
                pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.74f,cy-s*0.62f},(D2D1_POINT_2F){cx+s*0.74f,cy+s*0.62f},color,stroke);
            }
            break;
        }
        case PULSE_ICON_BATTERY:{
            D2D1_ROUNDED_RECT body={{cx-s*0.92f,cy-s*0.52f,cx+s*0.68f,cy+s*0.52f},s*0.20f,s*0.20f};
            D2D1_ROUNDED_RECT cap={{cx+s*0.72f,cy-s*0.24f,cx+s*0.94f,cy+s*0.24f},s*0.08f,s*0.08f};
            ID2D1RenderTarget_DrawRoundedRectangle(d->target,&body,br,stroke,NULL);
            ID2D1RenderTarget_FillRoundedRectangle(d->target,&cap,br);
            break;
        }
        case PULSE_ICON_BOLT:
            pulse_d2d_tri(d,(D2D1_POINT_2F){cx+s*0.18f,cy-s*0.92f},(D2D1_POINT_2F){cx-s*0.55f,cy+s*0.08f},(D2D1_POINT_2F){cx+s*0.10f,cy+s*0.08f},color);
            pulse_d2d_tri(d,(D2D1_POINT_2F){cx-s*0.18f,cy+s*0.92f},(D2D1_POINT_2F){cx+s*0.55f,cy-s*0.08f},(D2D1_POINT_2F){cx-s*0.10f,cy-s*0.08f},color);
            break;
        case PULSE_ICON_WHEEL:{
            D2D1_ELLIPSE o={{cx,cy},s*0.82f,s*0.82f},in={{cx,cy},s*0.28f,s*0.28f};
            ID2D1RenderTarget_DrawEllipse(d->target,&o,br,stroke,NULL);
            ID2D1RenderTarget_FillEllipse(d->target,&in,br);
            break;
        }
        case PULSE_ICON_GEAR:{
            D2D1_ELLIPSE o={{cx,cy},s*0.54f,s*0.54f},in={{cx,cy},s*0.22f,s*0.22f};
            ID2D1RenderTarget_DrawEllipse(d->target,&o,br,stroke*1.15f,NULL);
            ID2D1RenderTarget_FillEllipse(d->target,&in,br);
            static const float gx[6]={1.0f,0.5f,-0.5f,-1.0f,-0.5f,0.5f};
            static const float gy[6]={0.0f,0.866f,0.866f,0.0f,-0.866f,-0.866f};
            for(int t=0;t<6;t++){
                pulse_d2d_line(d,(D2D1_POINT_2F){cx+gx[t]*s*0.56f,cy+gy[t]*s*0.56f},(D2D1_POINT_2F){cx+gx[t]*s*0.92f,cy+gy[t]*s*0.92f},color,stroke*1.25f);
            }
            break;
        }
        case PULSE_ICON_CLOSE:
            pulse_d2d_line(d,(D2D1_POINT_2F){cx-s*0.60f,cy-s*0.60f},(D2D1_POINT_2F){cx+s*0.60f,cy+s*0.60f},color,stroke);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.60f,cy-s*0.60f},(D2D1_POINT_2F){cx-s*0.60f,cy+s*0.60f},color,stroke);
            break;
        case PULSE_ICON_CHEV_L:
            pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.32f,cy-s*0.62f},(D2D1_POINT_2F){cx-s*0.38f,cy},color,stroke);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx-s*0.38f,cy},(D2D1_POINT_2F){cx+s*0.32f,cy+s*0.62f},color,stroke);
            break;
        case PULSE_ICON_CHEV_R:
            pulse_d2d_line(d,(D2D1_POINT_2F){cx-s*0.32f,cy-s*0.62f},(D2D1_POINT_2F){cx+s*0.38f,cy},color,stroke);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.38f,cy},(D2D1_POINT_2F){cx-s*0.32f,cy+s*0.62f},color,stroke);
            break;
        case PULSE_ICON_MUSIC:{
            D2D1_ELLIPSE n1={{cx-s*0.42f,cy+s*0.52f},s*0.30f,s*0.24f},n2={{cx+s*0.42f,cy+s*0.38f},s*0.30f,s*0.24f};
            ID2D1RenderTarget_FillEllipse(d->target,&n1,br);
            ID2D1RenderTarget_FillEllipse(d->target,&n2,br);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx-s*0.16f,cy+s*0.46f},(D2D1_POINT_2F){cx-s*0.16f,cy-s*0.68f},color,stroke);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx+s*0.68f,cy+s*0.32f},(D2D1_POINT_2F){cx+s*0.68f,cy-s*0.80f},color,stroke);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx-s*0.16f,cy-s*0.68f},(D2D1_POINT_2F){cx+s*0.68f,cy-s*0.80f},color,stroke*1.4f);
            break;
        }
        case PULSE_ICON_TIMER:{
            D2D1_ELLIPSE c={{cx,cy+s*0.08f},s*0.72f,s*0.72f};
            ID2D1RenderTarget_DrawEllipse(d->target,&c,br,stroke,NULL);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx-s*0.26f,cy-s*0.84f},(D2D1_POINT_2F){cx+s*0.26f,cy-s*0.84f},color,stroke);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx,cy+s*0.08f},(D2D1_POINT_2F){cx,cy-s*0.36f},color,stroke);
            pulse_d2d_line(d,(D2D1_POINT_2F){cx,cy+s*0.08f},(D2D1_POINT_2F){cx+s*0.34f,cy+s*0.24f},color,stroke);
            break;
        }
        case PULSE_ICON_CLOUD:{
            D2D1_ELLIPSE c1={{cx-s*0.36f,cy+s*0.12f},s*0.42f,s*0.38f},c2={{cx+s*0.10f,cy-s*0.12f},s*0.50f,s*0.48f},c3={{cx+s*0.48f,cy+s*0.16f},s*0.36f,s*0.34f};
            ID2D1RenderTarget_FillEllipse(d->target,&c1,br);
            ID2D1RenderTarget_FillEllipse(d->target,&c2,br);
            ID2D1RenderTarget_FillEllipse(d->target,&c3,br);
            D2D1_RECT_F base={cx-s*0.42f,cy+s*0.10f,cx+s*0.52f,cy+s*0.50f};
            ID2D1RenderTarget_FillRectangle(d->target,&base,br);
            break;
        }
        case PULSE_ICON_FOLDER:{
            D2D1_ROUNDED_RECT tab={{cx-s*0.82f,cy-s*0.62f,cx-s*0.12f,cy-s*0.16f},s*0.14f,s*0.14f};
            D2D1_ROUNDED_RECT body={{cx-s*0.82f,cy-s*0.36f,cx+s*0.82f,cy+s*0.64f},s*0.18f,s*0.18f};
            ID2D1RenderTarget_FillRoundedRectangle(d->target,&tab,br);
            ID2D1RenderTarget_DrawRoundedRectangle(d->target,&body,br,stroke,NULL);
            break;
        }
        case PULSE_ICON_TRASH:{
            pulse_d2d_line(d,(D2D1_POINT_2F){cx-s*0.72f,cy-s*0.46f},(D2D1_POINT_2F){cx+s*0.72f,cy-s*0.46f},color,stroke);
            D2D1_ROUNDED_RECT bin={{cx-s*0.54f,cy-s*0.46f,cx+s*0.54f,cy+s*0.72f},s*0.14f,s*0.14f};
            ID2D1RenderTarget_DrawRoundedRectangle(d->target,&bin,br,stroke,NULL);
            break;
        }
        default: break;
    }
}
#endif
