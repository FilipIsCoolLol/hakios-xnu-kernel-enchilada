/* Qualify Turnip's host-image requirements without submitting GPU work.
 * Usage: vk_host_image_probe [driver] [--require-suballocation]
 * The stricter mode checks that HOST_ALLOCATION imports match their advertised
 * non-dedicated contract; other external handles keep their dedicated rule. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define LOAD_I(n) PFN_##n n = (PFN_##n)gipa(instance, #n); if (!n) return 2
#define LOAD_D(n) PFN_##n n = (PFN_##n)gdpa(device, #n); if (!n) return 2
#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
 printf("vk_host_image_probe: %s = %d\n", #call, r); return 2; } } while (0)
int main(int argc, char **argv)
{
 setvbuf(stdout, NULL, _IONBF, 0);
 const char *path = argc > 1 ? argv[1] : "/redwood/lib/libvulkan_freedreno.dylib";
 int strict = argc > 2 && !strcmp(argv[2], "--require-suballocation"), failed = 0;
 void *driver = dlopen(path, RTLD_NOW | RTLD_LOCAL);
 if (!driver) { printf("vk_host_image_probe: %s\n", dlerror()); return 2; }
 PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(driver,"vkGetInstanceProcAddr");
 if (!gipa) return 2;
 VkInstance instance = VK_NULL_HANDLE;
 LOAD_I(vkCreateInstance);
 VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="host-image-probe",.apiVersion=VK_API_VERSION_1_1};
 VkInstanceCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
 CHECK(vkCreateInstance(&ci,NULL,&instance));
 LOAD_I(vkDestroyInstance); LOAD_I(vkEnumeratePhysicalDevices); LOAD_I(vkGetPhysicalDeviceProperties);
 LOAD_I(vkGetPhysicalDeviceFormatProperties2);
 LOAD_I(vkGetPhysicalDeviceImageFormatProperties2); LOAD_I(vkGetPhysicalDeviceQueueFamilyProperties);
 LOAD_I(vkCreateDevice); LOAD_I(vkGetDeviceProcAddr);
 uint32_t count=1; VkPhysicalDevice gpu=VK_NULL_HANDLE;
 VkResult enumeration=vkEnumeratePhysicalDevices(instance,&count,&gpu);
 if ((enumeration != VK_SUCCESS && enumeration != VK_INCOMPLETE) || !count) return 2;
 VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(gpu,&props);
 printf("vk_host_image_probe: %s via %s\n",props.deviceName,path);
 uint32_t n=0;vkGetPhysicalDeviceQueueFamilyProperties(gpu,&n,NULL);
 VkQueueFamilyProperties *queues=calloc(n,sizeof(*queues)); if (!queues) return 2;
 vkGetPhysicalDeviceQueueFamilyProperties(gpu,&n,queues);
 uint32_t family=0;while(family<n && !(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) family++;
 free(queues);if (family==n) return 2;
 float priority=1;VkDeviceQueueCreateInfo q={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
 const char *extensions[]={VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME};
 VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&q,.enabledExtensionCount=1,.ppEnabledExtensionNames=extensions};
 VkDevice device=VK_NULL_HANDLE;CHECK(vkCreateDevice(gpu,&dc,NULL,&device));
 PFN_vkGetDeviceProcAddr gdpa=vkGetDeviceProcAddr;
 LOAD_D(vkDestroyDevice);LOAD_D(vkCreateImage);LOAD_D(vkDestroyImage);
 LOAD_D(vkGetImageMemoryRequirements2);LOAD_D(vkGetImageSubresourceLayout);
 const VkFormat formats[]={VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_R16G16B16A16_SFLOAT};
 const uint32_t widths[]={256,1125};
 for (unsigned f=0;f<3;f++) {
  VkDrmFormatModifierPropertiesListEXT legacy={.sType=VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT};
  VkDrmFormatModifierPropertiesList2EXT modern={.sType=VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT,.pNext=&legacy};
  VkFormatProperties2 props2={.sType=VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,.pNext=&modern};
  vkGetPhysicalDeviceFormatProperties2(gpu,formats[f],&props2);
  printf("vk_host_image_probe: fmt=%u modifiers count legacy=%u modern=%u\n",formats[f],legacy.drmFormatModifierCount,modern.drmFormatModifierCount);
  if (!modern.drmFormatModifierCount || modern.drmFormatModifierCount!=legacy.drmFormatModifierCount) failed=1;
  VkDrmFormatModifierPropertiesEXT old[1]={{0}};VkDrmFormatModifierProperties2EXT newer[1]={{0}};
  legacy.drmFormatModifierCount=1;legacy.pDrmFormatModifierProperties=old;
  modern.drmFormatModifierCount=1;modern.pDrmFormatModifierProperties=newer;
  vkGetPhysicalDeviceFormatProperties2(gpu,formats[f],&props2);
  printf("vk_host_image_probe: fmt=%u truncated legacy=%u modern=%u linear=%u features=%#llx\n",formats[f],legacy.drmFormatModifierCount,modern.drmFormatModifierCount,modern.drmFormatModifierCount?newer[0].drmFormatModifier==0:0,modern.drmFormatModifierCount?(unsigned long long)newer[0].drmFormatModifierTilingFeatures:0);
  if (legacy.drmFormatModifierCount!=1 || modern.drmFormatModifierCount!=1 || newer[0].drmFormatModifier!=0 || newer[0].drmFormatModifierPlaneCount!=1 || (newer[0].drmFormatModifierTilingFeatures & old[0].drmFormatModifierTilingFeatures)!=old[0].drmFormatModifierTilingFeatures) failed=1;
 }
 for (unsigned h=0;h<2;h++) for (unsigned f=0;f<3;f++) for (unsigned w=0;w<2;w++) {
  VkExternalMemoryHandleTypeFlagBits handle=h?VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT:VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
  VkPhysicalDeviceExternalImageFormatInfo ex={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,.handleType=handle};
  VkImageUsageFlags usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
  VkPhysicalDeviceImageFormatInfo2 in={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,.pNext=&ex,.format=formats[f],.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_LINEAR,.usage=usage};
  VkExternalImageFormatProperties ep={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
  VkImageFormatProperties2 out={.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,.pNext=&ep};
  VkResult r=vkGetPhysicalDeviceImageFormatProperties2(gpu,&in,&out);
  if (r!=VK_SUCCESS) {printf("vk_host_image_probe: handle=%#x fmt=%u width=%u query=%d\n",handle,formats[f],widths[w],r);if (!h) failed=1;continue;}
  VkExternalMemoryImageCreateInfo external={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,.handleTypes=handle};
  VkImageCreateInfo imageInfo={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.pNext=&external,.imageType=VK_IMAGE_TYPE_2D,.format=formats[f],.extent={widths[w],256,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_LINEAR,.usage=usage,.sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
  VkImage image;CHECK(vkCreateImage(device,&imageInfo,NULL,&image));
  VkImageMemoryRequirementsInfo2 info={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,.image=image};
  VkMemoryDedicatedRequirements dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
  VkMemoryRequirements2 req={.sType=VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,.pNext=&dedicated};
  vkGetImageMemoryRequirements2(device,&info,&req);
  VkImageSubresource sub={.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT};VkSubresourceLayout layout;
  vkGetImageSubresourceLayout(device,image,&sub,&layout);
  printf("vk_host_image_probe: handle=%#x fmt=%u width=%u features=%#x dedicated=%u preferred=%u size=%llu align=%llu pitch=%llu\n",handle,formats[f],widths[w],ep.externalMemoryProperties.externalMemoryFeatures,dedicated.requiresDedicatedAllocation,dedicated.prefersDedicatedAllocation,(unsigned long long)req.memoryRequirements.size,(unsigned long long)req.memoryRequirements.alignment,(unsigned long long)layout.rowPitch);
  if (!h && (!(ep.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) || dedicated.requiresDedicatedAllocation)) failed=1;
  if (h && !dedicated.requiresDedicatedAllocation) failed=1;
  vkDestroyImage(device,image,NULL);
 }
 vkDestroyDevice(device,NULL);vkDestroyInstance(instance,NULL);dlclose(driver);
 printf("vk_host_image_probe: contract %s\n",failed?"FAIL":"PASS");
 return strict && failed ? 1 : 0;
}
