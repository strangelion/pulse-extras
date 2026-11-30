/* Isolated Vulkan compute fixture. Synthetic pixels only. A watchdog
 * belongs to the calling test process; the production module never waits. */
#include "../../shared/render/vulkan/lens.h"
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
int main(int argc,char **argv){
    CHECK(argc==2);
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
    vkDestroyDevice(device,NULL);vkDestroyInstance(instance,NULL);return 0;
}
