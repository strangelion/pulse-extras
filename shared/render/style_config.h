/* Shared, reusable visual style & material configuration for Pulse apps/extensions.
 * Portable across C11 and Zig (40-byte fixed ABI). No OS handles, consent state,
 * or window-specific placement; covers palette, material, opacity, corner radius,
 * render quality, and Liquid Glass optical parameters + presets + text codec. */
#ifndef PULSE_RENDER_STYLE_CONFIG_H
#define PULSE_RENDER_STYLE_CONFIG_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "policy.h"

typedef struct {
    uint32_t palette;         /* 0=follow, 1=graphite, 2=ocean, 3=indigo, 4=jade, 5=rose, 6=amber, 7=ivory */
    uint32_t material;        /* 0=solid, 6=system acrylic, 7=mica, 8=liquid glass, 9=mica alt */
    uint32_t opacity;         /* 180..255 */
    uint32_t radius;          /* 0..80 DIP */
    uint32_t render_quality;  /* 0=auto, 1=economy, 2=standard, 3=high, 4=ultra */
    uint32_t lens_refraction; /* 0..20 px */
    uint32_t lens_blur;       /* 0..12 px */
    uint32_t lens_dispersion; /* 0..4 px */
    uint32_t lens_highlight;  /* 0..200 % */
    uint32_t lens_refresh;    /* 0=adaptive, 1=economy, 2=normal, 3=fast */
} PulseStyleConfig;

_Static_assert(sizeof(PulseStyleConfig)==40,"PulseStyleConfig ABI");

typedef enum {
    PULSE_STYLE_PRESET_DEFAULT=0,
    PULSE_STYLE_PRESET_LIQUID_FROST=1,
    PULSE_STYLE_PRESET_CLEAR_GLASS=2,
    PULSE_STYLE_PRESET_ACRYLIC_DARK=3,
    PULSE_STYLE_PRESET_MICA_IVORY=4,
    PULSE_STYLE_PRESET_ECONOMY_SOLID=5,
    PULSE_STYLE_PRESET_COUNT=6
} PulseStylePreset;

static inline PulseStyleConfig pulse_style_default(void) {
    return (PulseStyleConfig){0,0,255,18,0,11,3,2,100,0};
}

static inline PulseStyleConfig pulse_style_preset(uint32_t preset) {
    switch(preset){
        case PULSE_STYLE_PRESET_LIQUID_FROST:
            return (PulseStyleConfig){2,PULSE_MATERIAL_LIQUID,244,20,0,12,5,2,120,0};
        case PULSE_STYLE_PRESET_CLEAR_GLASS:
            return (PulseStyleConfig){0,PULSE_MATERIAL_LIQUID,232,22,3,15,2,3,150,3};
        case PULSE_STYLE_PRESET_ACRYLIC_DARK:
            return (PulseStyleConfig){1,PULSE_MATERIAL_SYSTEM_ACRYLIC,240,18,0,11,3,2,100,0};
        case PULSE_STYLE_PRESET_MICA_IVORY:
            return (PulseStyleConfig){7,PULSE_MATERIAL_MICA,250,18,0,11,3,2,100,0};
        case PULSE_STYLE_PRESET_ECONOMY_SOLID:
            return (PulseStyleConfig){1,PULSE_MATERIAL_CLASSIC,255,14,1,0,0,0,0,1};
        default:
            return pulse_style_default();
    }
}

static inline int pulse_style_valid(PulseStyleConfig c) {
    int mat_ok=(c.material==0)||(c.material>=6&&c.material<=9);
    return c.palette<=7&&mat_ok&&c.opacity>=180&&c.opacity<=255&&c.radius<=80&&
           c.render_quality<=4&&c.lens_refraction<=20&&c.lens_blur<=12&&
           c.lens_dispersion<=4&&c.lens_highlight<=200&&c.lens_refresh<=3;
}

static inline PulseStyleConfig pulse_style_clamp(PulseStyleConfig c) {
    if(c.palette>7)c.palette=0;
    if(c.material!=0&&(c.material<6||c.material>9))c.material=0;
    if(c.opacity<180)c.opacity=180;
    if(c.opacity>255)c.opacity=255;
    if(c.radius>80)c.radius=80;
    if(c.render_quality>4)c.render_quality=0;
    if(c.lens_refraction>20)c.lens_refraction=20;
    if(c.lens_blur>12)c.lens_blur=12;
    if(c.lens_dispersion>4)c.lens_dispersion=4;
    if(c.lens_highlight>200)c.lens_highlight=200;
    if(c.lens_refresh>3)c.lens_refresh=0;
    return c;
}

static inline PulseLensOptions pulse_style_lens_options(PulseStyleConfig c) {
    c=pulse_style_clamp(c);
    return (PulseLensOptions){c.lens_refraction,c.lens_blur,c.lens_dispersion,c.lens_highlight,c.lens_refresh};
}

static inline PulseMaterialVisual pulse_style_material(PulseStyleConfig c,uint32_t inherited_theme) {
    c=pulse_style_clamp(c);
    return pulse_render_material(c.palette,inherited_theme,c.material);
}

/* Portable text format: "PULSE-STYLE/1 <10 comma-separated uint32 fields>". */
static inline size_t pulse_style_format(PulseStyleConfig c,char *out,size_t cap) {
    if(!out||!cap||!pulse_style_valid(c))return 0;
    int n=snprintf(out,cap,"PULSE-STYLE/1 %u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
        c.palette,c.material,c.opacity,c.radius,c.render_quality,
        c.lens_refraction,c.lens_blur,c.lens_dispersion,c.lens_highlight,c.lens_refresh);
    return (n>0&&(size_t)n<cap)?(size_t)n:0;
}

static inline int pulse_style_parse(const char *text,size_t len,PulseStyleConfig *out) {
    if(!text||!out||len<16||len>128)return 0;
    const char prefix[]="PULSE-STYLE/1 ";
    size_t plen=sizeof(prefix)-1;
    if(len<=plen||memcmp(text,prefix,plen)!=0)return 0;
    uint32_t vals[10]={0};
    size_t pos=plen;
    for(unsigned i=0;i<10;i++){
        if(pos>=len||text[pos]<'0'||text[pos]>'9')return 0;
        uint64_t acc=0;
        unsigned digits=0;
        while(pos<len&&text[pos]>='0'&&text[pos]<='9'){
            if(++digits>4)return 0;
            acc=acc*10u+(uint64_t)(text[pos++]-'0');
        }
        vals[i]=(uint32_t)acc;
        if(i<9){
            if(pos>=len||text[pos]!=',')return 0;
            ++pos;
        }
    }
    while(pos<len&&(text[pos]=='\r'||text[pos]=='\n'||text[pos]==' '))++pos;
    if(pos!=len)return 0;
    PulseStyleConfig parsed={vals[0],vals[1],vals[2],vals[3],vals[4],vals[5],vals[6],vals[7],vals[8],vals[9]};
    if(!pulse_style_valid(parsed))return 0;
    *out=parsed;
    return 1;
}
#endif
