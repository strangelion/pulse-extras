/* Isolated Vulkan compute fixture. Synthetic pixels only. A watchdog
 * belongs to the calling test process; the production module never waits. */
#include "../../shared/render/vulkan/lens.h"
#include "../../shared/render/vulkan/batch2d.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
#define OK(x) do {VkResult r_=(x);if(r_!=VK_SUCCESS){fprintf(stderr,"FAIL line %d: %s = %d\n",__LINE__,#x,(int)r_);exit(1);}}while(0)
typedef struct {VkBuffer buffer;VkDeviceMemory memory;void *mapped;} Buffer;
static Buffer buffer(VkPhysicalDevice physical,VkDevice device,VkDeviceSize bytes){
    Buffer b={0};
    VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,
        .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    OK(vkCreateBuffer(device,&info,NULL,&b.buffer));
    VkMemoryRequirements req;vkGetBufferMemoryRequirements(device,b.buffer,&req);
    VkPhysicalDeviceMemoryProperties mem;vkGetPhysicalDeviceMemoryProperties(physical,&mem);
    uint32_t type=UINT32_MAX;
    for(uint32_t i=0;i<mem.memoryTypeCount;i++)
        if((req.memoryTypeBits&(1u<<i))&&(mem.memoryTypes[i].propertyFlags&
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)){type=i;break;}
    CHECK(type!=UINT32_MAX&&req.size<=16u*1024u*1024u);
    VkMemoryAllocateInfo a={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    OK(vkAllocateMemory(device,&a,NULL,&b.memory));
    OK(vkBindBufferMemory(device,b.buffer,b.memory,0));
    OK(vkMapMemory(device,b.memory,0,bytes,0,&b.mapped));
    return b;
}
static void free_buffer(VkDevice device,Buffer b){
    vkUnmapMemory(device,b.memory);vkDestroyBuffer(device,b.buffer,NULL);vkFreeMemory(device,b.memory,NULL);
}
static unsigned channel(uint32_t x){return x&255u;}
static void run(PulseVkLens *l,PulseVkLensConfig c,Buffer src,Buffer dst){
    OK(pulse_vk_lens_submit(l,c,src.buffer,64u*64u*4u,dst.buffer,33u*31u*4u));
    CHECK(pulse_vk_lens_submit(l,c,src.buffer,64u*64u*4u,dst.buffer,33u*31u*4u)==VK_NOT_READY);
    CHECK(pulse_vk_lens_destroy(l)==VK_NOT_READY);
    /* Fixture only. On timeout exit the isolated process rather than
       destroying resources the queue might still be using. */
    OK(vkWaitForFences(l->device,1,&l->fence,VK_TRUE,5000000000ull));
    OK(pulse_vk_lens_poll(l));
}
static void batch_fixture(VkPhysicalDevice physical,VkDevice device,VkQueue queue,uint32_t family,const char *path){
    FILE *f=fopen(path,"rb");CHECK(f&&fseek(f,0,SEEK_END)==0);
    long len=ftell(f);CHECK(len>=20&&len<=65536&&len%4==0&&fseek(f,0,SEEK_SET)==0);
    uint32_t *code=malloc((size_t)len);CHECK(code&&fread(code,1,(size_t)len,f)==(size_t)len);fclose(f);
    PulseVkBatch b={0};OK(pulse_vk_batch_create(&b,vkGetDeviceProcAddr,device,queue,family,code,(size_t)len));free(code);
    PulseBatchAtlas layout={.width=16,.height=16};PulseBatchRegion region,other;
    CHECK(pulse_batch_atlas_alloc(&layout,4,4,&region)&&region.x==0&&region.y==0);
    CHECK(pulse_batch_atlas_alloc(&layout,4,4,&other)&&other.x==5&&other.y==0);
    CHECK(!pulse_batch_atlas_alloc(&layout,16,1,&other));
    PulseBatchConfig c={.w=103,.h=103,.aw=16,.ah=16,.count=102,.tiles_x=13,.tiles_y=13};
    Buffer atlas=buffer(physical,device,16u*16u*4u),items=buffer(physical,device,4096u*sizeof(PulseBatchItem)),
        bins=buffer(physical,device,4096u*4u),out=buffer(physical,device,103u*103u*4u);
    uint32_t *tex=atlas.mapped;for(unsigned i=0;i<256;i++)tex[i]=0xff00ff00u;
    /* Upload a cell from a padded RGBA sheet and consume it on the GPU.
       The source rectangle is not a contiguous four-by-four image. */
    uint8_t rgba[6u*6u*4u]={0};
    for(unsigned y=1;y<5;y++)for(unsigned x=1;x<5;x++){
        size_t i=((size_t)y*6u+x)*4u;rgba[i+2]=255;rgba[i+3]=255;
    }
    CHECK(!pulse_batch_atlas_rgba(tex,256,16,16,region,rgba,sizeof(rgba)-1,6,6,1,1));
    CHECK(tex[0]==0xff00ff00u);
    CHECK(!pulse_batch_atlas_rgba(tex,256,16,16,region,(const uint8_t *)tex,1024,16,16,0,0));
    CHECK(!pulse_batch_atlas_rgba(tex,256,16,16,region,rgba,sizeof(rgba),6,6,3,1));
    CHECK(pulse_batch_atlas_rgba(tex,256,16,16,region,rgba,sizeof(rgba),6,6,1,1));
    CHECK(tex[0]==0xff0000ffu&&tex[3*16+3]==0xff0000ffu&&tex[4]==0xff00ff00u);
    const uint8_t alpha[8]={200,100,50,128,255,255,255,0};
    PulseBatchRegion edge={10,0,2,1};
    CHECK(pulse_batch_atlas_rgba(tex,256,16,16,edge,alpha,sizeof(alpha),2,1,0,0));
    CHECK(tex[10]==0x80643219u&&tex[11]==0&&tex[12]==0xff00ff00u);
    const uint8_t pbgra[8]={200,100,50,128,10,20,30,255};
    PulseBatchRegion pedge={13,0,2,1};
    CHECK(!pulse_batch_atlas_pbgra(tex,256,16,16,pedge,(const uint8_t *)tex,1024,16,16,0,0));
    CHECK(pulse_batch_atlas_pbgra(tex,256,16,16,pedge,pbgra,sizeof(pbgra),2,1,0,0));
    CHECK(tex[13]==0x80326480u&&tex[14]==0xff1e140au&&tex[15]==0xff00ff00u);
    /* Companion 192x208 cells: 20 per 1024x1024 page. V2 has 88 frames;
       a 32-frame activity strip also crosses a page boundary. */
    uint32_t page=UINT32_MAX;PulseBatchRegion cell={0};
    CHECK(pulse_batch_grid_region(1024,1024,192,208,19,&page,&cell));
    CHECK(page==0&&cell.x==772&&cell.y==627&&cell.w==192&&cell.h==208);
    CHECK(pulse_batch_grid_region(1024,1024,192,208,20,&page,&cell)&&page==1&&cell.x==0&&cell.y==0);
    CHECK(pulse_batch_grid_region(1024,1024,192,208,31,&page,&cell)&&page==1&&cell.x==193&&cell.y==418);
    CHECK(pulse_batch_grid_region(1024,1024,192,208,87,&page,&cell)&&page==4&&cell.x==386&&cell.y==209);
    CHECK(!pulse_batch_grid_region(2048,2048,192,208,0,&page,&cell));
    CHECK(!pulse_batch_grid_region(1024,1024,1024,208,0,&page,&cell));
    PulseBatchItem *p=items.mapped;memset(p,0,4096u*sizeof(*p));
    for(unsigned i=0;i<100;i++)p[i]=(PulseBatchItem){.x=(int32_t)(i%10)*10,.y=(int32_t)(i/10)*10,
        .w=8,.h=8,.clip_right=103,.clip_bottom=103,.color=0xffffffffu,.kind=1,.uw=4,.vh=4};
    p[100]=(PulseBatchItem){.x=0,.y=0,.w=8,.h=8,.clip_left=4,.clip_right=8,.clip_bottom=8,.color=0x80ff0000u};
    p[101]=(PulseBatchItem){.x=100,.y=100,.w=3,.h=3,.clip_right=103,.clip_bottom=103,.color=0xffffffffu,.radius=1};
    uint32_t scratch[169];
    uint32_t words=pulse_batch_build(c,p,bins.mapped,4096,scratch,169);CHECK(words>170);
    CHECK(!pulse_batch_build(c,p,bins.mapped,169,scratch,169));
    p[99].u=16;CHECK(!pulse_batch_build(c,p,bins.mapped,4096,scratch,169));p[99].u=0;
    words=pulse_batch_build(c,p,bins.mapped,4096,scratch,169);CHECK(words>170);
    CHECK(pulse_vk_batch_submit(&b,c,words,atlas.buffer,4,items.buffer,4096u*sizeof(*p),bins.buffer,4096u*4u,out.buffer,103u*103u*4u)==VK_ERROR_INITIALIZATION_FAILED);
    OK(pulse_vk_batch_submit(&b,c,words,atlas.buffer,16u*16u*4u,items.buffer,4096u*sizeof(*p),bins.buffer,4096u*4u,out.buffer,103u*103u*4u));
    CHECK(pulse_vk_compute_destroy(&b)==VK_NOT_READY);
    OK(vkWaitForFences(device,1,&b.fence,VK_TRUE,5000000000ull));OK(pulse_vk_compute_poll(&b));
    uint32_t *pixels=out.mapped;
    for(unsigned i=1;i<100;i++)CHECK(pixels[((i/10)*10+4)*103+(i%10)*10+4]==0xff0000ffu);
    CHECK(pixels[2*103+2]==0xff0000ffu);
    CHECK(pixels[2*103+6]==0xff80007fu);
    CHECK(pixels[9*103+9]==0&&pixels[101*103+101]==0xffffffffu);
    CHECK((pixels[100*103+100]>>24)>0&&(pixels[100*103+100]>>24)<255);
    /* Coverage masks can originate from shaped glyphs or rasterized
       paths. Use nontrivial stride and verify no neighboring atlas bleed. */
    uint8_t mask[6]={0,128,99,255,64,99};
    PulseBatchRegion glyph={5,0,2,2};
    CHECK(!pulse_batch_atlas_mask(tex,256,16,16,glyph,mask,4,3));
    CHECK(pulse_batch_atlas_mask(tex,256,16,16,glyph,mask,sizeof(mask),3));
    CHECK(tex[5]==0&&tex[6]==0x80808080u&&tex[21]==0xffffffffu&&tex[22]==0x40404040u&&tex[7]==0xff00ff00u);
    c.count=5;
    p[0]=(PulseBatchItem){.x=0,.y=0,.w=2,.h=2,.clip_right=103,.clip_bottom=103,
        .u=5,.uw=2,.vh=2,.color=0xffff0000u,.kind=PULSE_BATCH_MASK};
    p[1]=(PulseBatchItem){.x=10,.y=0,.w=11,.h=11,.clip_right=103,.clip_bottom=103,.color=0xffffffffu,.kind=PULSE_BATCH_ELLIPSE};
    p[2]=(PulseBatchItem){.x=30,.y=0,.w=11,.h=11,.clip_right=103,.clip_bottom=103,.color=0xff00ff00u,.radius=3,.kind=PULSE_BATCH_OUTLINE,.aux=2};
    p[3]=(PulseBatchItem){.x=50,.y=0,.w=11,.h=11,.clip_right=103,.clip_bottom=103,
        .u=2,.v=2,.uw=8,.vh=8,.color=0xff0000ffu,.radius=1,.kind=PULSE_BATCH_SEGMENT};
    p[4]=(PulseBatchItem){.x=70,.y=0,.w=10,.h=10,.clip_right=103,.clip_bottom=103,
        .u=0xff0000ffu,.color=0xffff0000u,.kind=PULSE_BATCH_GRADIENT};
    words=pulse_batch_build(c,p,bins.mapped,4096,scratch,169);CHECK(words>170);
    OK(pulse_vk_batch_submit(&b,c,words,atlas.buffer,16u*16u*4u,items.buffer,4096u*sizeof(*p),bins.buffer,4096u*4u,out.buffer,103u*103u*4u));
    OK(vkWaitForFences(device,1,&b.fence,VK_TRUE,5000000000ull));OK(pulse_vk_compute_poll(&b));
    CHECK(pixels[0]==0&&pixels[1]==0x80800000u&&pixels[103]==0xffff0000u&&pixels[104]==0x40400000u);
    CHECK(pixels[5*103+15]==0xffffffffu&&pixels[10]==0);
    CHECK(pixels[35]==0xff00ff00u&&pixels[5*103+35]==0);
    CHECK(pixels[5*103+55]==0xff0000ffu&&pixels[50]==0);
    CHECK(((pixels[70]>>16)&255u)>220u&&(pixels[9*103+70]&255u)>220u);
    c.count=257;
    for(unsigned i=0;i<c.count;i++)p[i]=p[0];
    CHECK(!pulse_batch_build(c,p,bins.mapped,4096,scratch,169));
    c.count=0;c.clear=0x80402010u;
    words=pulse_batch_build(c,NULL,bins.mapped,4096,scratch,169);CHECK(words==170);
    OK(pulse_vk_batch_submit(&b,c,words,atlas.buffer,16u*16u*4u,items.buffer,4096u*sizeof(*p),bins.buffer,4096u*4u,out.buffer,103u*103u*4u));
    OK(vkWaitForFences(device,1,&b.fence,VK_TRUE,5000000000ull));OK(pulse_vk_compute_poll(&b));
    CHECK(pixels[0]==0x80201008u&&pixels[103u*103u-1]==0x80201008u);
    OK(pulse_vk_compute_destroy(&b));
    free_buffer(device,out);free_buffer(device,bins);free_buffer(device,items);free_buffer(device,atlas);
    puts("Vulkan batch2d: 100 atlas sprites, ordered blending, clipping, rounded edge, masks, ellipse, outline, segment, gradient, empty clear and tile budget verified");
}
int main(int argc,char **argv){
    CHECK(argc==3);
    FILE *f=fopen(argv[1],"rb");CHECK(f);
    CHECK(fseek(f,0,SEEK_END)==0);
    long len=ftell(f);CHECK(len>=20&&len<=65536&&len%4==0);
    CHECK(fseek(f,0,SEEK_SET)==0);
    uint32_t *code=malloc((size_t)len);CHECK(code&&fread(code,1,(size_t)len,f)==(size_t)len);fclose(f);
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="Pulse lens fixture",.apiVersion=VK_API_VERSION_1_0};
    VkInstanceCreateInfo ii={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;OK(vkCreateInstance(&ii,NULL,&instance));
    uint32_t n=0;OK(vkEnumeratePhysicalDevices(instance,&n,NULL));CHECK(n&&n<=32);
    VkPhysicalDevice physicals[32];OK(vkEnumeratePhysicalDevices(instance,&n,physicals));
    VkPhysicalDevice physical=VK_NULL_HANDLE;uint32_t family=UINT32_MAX;
    for(uint32_t i=0;i<n&&!physical;i++){
        uint32_t count=0;vkGetPhysicalDeviceQueueFamilyProperties(physicals[i],&count,NULL);
        if(!count||count>128)continue;
        VkQueueFamilyProperties props[128];vkGetPhysicalDeviceQueueFamilyProperties(physicals[i],&count,props);
        for(uint32_t j=0;j<count;j++)if(props[j].queueCount&&(props[j].queueFlags&VK_QUEUE_COMPUTE_BIT)){physical=physicals[i];family=j;break;}
    }
    CHECK(physical&&family!=UINT32_MAX);
    VkPhysicalDeviceProperties properties;vkGetPhysicalDeviceProperties(physical,&properties);
    printf("Vulkan compute device: %s type=%u\n",properties.deviceName,(unsigned)properties.deviceType);
    float priority=1;
    VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
    VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&qi};
    VkDevice device;OK(vkCreateDevice(physical,&di,NULL,&device));VkQueue queue;vkGetDeviceQueue(device,family,0,&queue);CHECK(queue);
    Buffer src=buffer(physical,device,64u*64u*4u),dst=buffer(physical,device,33u*31u*4u);
    uint32_t *pixels=src.mapped,*out=dst.mapped;
    for(unsigned y=0;y<64;y++)for(unsigned x=0;x<64;x++)
        pixels[y*64+x]=0xff000000u|(x*4u<<16)|(x*4u<<8)|x*4u;
    PulseVkLens l={0};
    OK(pulse_vk_lens_create(&l,device,queue,family,code,(size_t)len));free(code);
    PulseVkLensConfig c={.source_width=64,.source_height=64,.source_stride=64,.x=16,.y=16,.width=33,.height=31,.radius=12};
    CHECK(pulse_vk_lens_config_valid(c));
    PulseVkLensConfig invalid=c;invalid.x=UINT32_MAX;CHECK(!pulse_vk_lens_config_valid(invalid));
    invalid=c;invalid.source_stride=UINT32_MAX;CHECK(!pulse_vk_lens_config_valid(invalid));
    CHECK(pulse_vk_lens_submit(&l,invalid,src.buffer,64u*64u*4u,dst.buffer,33u*31u*4u)!=VK_SUCCESS);
    CHECK(pulse_vk_lens_submit(&l,c,src.buffer,4,dst.buffer,33u*31u*4u)!=VK_SUCCESS);
    CHECK(pulse_vk_lens_submit(&l,c,src.buffer,64u*64u*4u,src.buffer,64u*64u*4u)!=VK_SUCCESS);
    memset(out,0,33u*31u*4u);
    run(&l,c,src,dst);
    unsigned baseline=channel(out[15*33+2]),center=channel(out[15*33+16]);
    CHECK(baseline==72&&center==128);
    CHECK((out[30*33+32]>>24)==255); // partial workgroup writes last pixel
    c.optics.refraction=11;run(&l,c,src,dst);
    unsigned warped=channel(out[15*33+2]);
    CHECK(warped>baseline+4&&channel(out[15*33+16])==center);
    c.x=20;c.optics.refraction=0;run(&l,c,src,dst);
    CHECK(channel(out[15*33+16])==144);
    c.x=0;c.y=0;c.optics=(PulseLensOptions){20,12,4,200,0};run(&l,c,src,dst);
    for(unsigned i=0;i<33u*31u;i++)CHECK((out[i]>>24)==255);
    printf("Vulkan lens: baseline=%u warped=%u moved center=144; 4 dispatches; edge and bounds passed\n",baseline,warped);
    OK(pulse_vk_lens_destroy(&l));CHECK(!l.device);
    free_buffer(device,dst);free_buffer(device,src);
    batch_fixture(physical,device,queue,family,argv[2]);
    vkDestroyDevice(device,NULL);vkDestroyInstance(instance,NULL);return 0;
}
