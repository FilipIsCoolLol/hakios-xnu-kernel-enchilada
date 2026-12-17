/*
 * The second Vulkan round: a compute shader of our own, compiled to SPIR-V (src/add.comp with
 * glslangValidator, embedded as src/add_spv.h) and dispatched by the GPU (vkCmdDispatch): 256
 * invocations, each adding its index to an input word and writing an output word. The result is
 * checked word by word. As in vk_test, everything goes through Turnip (libvulkan_freedreno.dylib)
 * and the HakiosGPU service: SPIR-V -> NIR -> IR3 on the CPU, then a dispatch on the ring, waited
 * for with a fence (a syncobj of tools/mesa/hakios-drm).
 */
#include <dlfcn.h>
#include <signal.h>
#include <sys/ucontext.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "add_spv.h"

#define DRIVER "/redwood/lib/libvulkan_freedreno.dylib"
#define WORDS 256u

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance instance;
static VkDevice device;

#define I(name) PFN_##name name = (PFN_##name)gipa(instance, #name)
#define ICHECK(name) PFN_##name name = (PFN_##name)gipa(instance, #name); if (name == NULL) { \
	printf("vk_compute_test: the driver has no %s\n", #name); return 1; }
#define CHECK(what, call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { \
	printf("vk_compute_test: %s failed: VkResult %d\n", what, r_); return 1; } } while (0)

static void
where(const char *what, uintptr_t a)
{
	Dl_info info;

	if (dladdr((void *)a, &info) && info.dli_fname != NULL)
		printf("vk_compute_test:   %s %#lx = %s+%#lx (%s+%#lx)\n", what, (unsigned long)a,
		    info.dli_fname, (unsigned long)(a - (uintptr_t)info.dli_fbase),
		    info.dli_sname ? info.dli_sname : "?", (unsigned long)(a - (uintptr_t)info.dli_saddr));
	else
		printf("vk_compute_test:   %s %#lx\n", what, (unsigned long)a);
}

static void
crashed(int sig, siginfo_t *si, void *context)
{
	ucontext_t *uc = context;

	printf("vk_compute_test: signal %d at address %p\n", sig, si->si_addr);
	where("pc", (uintptr_t)uc->uc_mcontext->__ss.__pc);
	where("lr", (uintptr_t)uc->uc_mcontext->__ss.__lr);
	uintptr_t fp = (uintptr_t)uc->uc_mcontext->__ss.__fp;
	for (int i = 0; i < 16 && fp != 0 && (fp & 7) == 0; i++) {
		where("frame", ((uintptr_t *)fp)[1]);
		fp = ((uintptr_t *)fp)[0];
	}
	fflush(stdout);
	_exit(128 + sig);
}

static double
now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int
main(void)
{
	struct sigaction sa = { .sa_sigaction = crashed, .sa_flags = SA_SIGINFO };
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGILL, &sa, NULL);
	sigaction(SIGABRT, &sa, NULL);
	sigaction(SIGTRAP, &sa, NULL);
	setvbuf(stdout, NULL, _IONBF, 0);
	dup2(1, 2);
	setenv("TU_DEBUG", "startup", 0);
	void *driver = dlopen(DRIVER, RTLD_NOW | RTLD_LOCAL);

	if (driver == NULL) {
		printf("vk_compute_test: %s does not load: %s\n", DRIVER, dlerror());
		return 1;
	}
	gipa = (PFN_vkGetInstanceProcAddr)dlsym(driver, "vk_icdGetInstanceProcAddr");
	if (gipa == NULL) {
		printf("vk_compute_test: no vk_icdGetInstanceProcAddr in the driver\n");
		return 1;
	}

	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vk_compute_test",
	    .apiVersion = VK_API_VERSION_1_1 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");

	if (create_instance == NULL) {
		printf("vk_compute_test: the driver has no vkCreateInstance\n");
		return 1;
	}
	CHECK("vkCreateInstance", create_instance(&ici, NULL, &instance));

	/* Every entry point comes from the driver's instance dispatcher, so only now (with a real
	 * instance) can the pointers be fetched; gipa(NULL, ...) answers NULL past the globals. */
	ICHECK(vkEnumeratePhysicalDevices);
	ICHECK(vkGetPhysicalDeviceProperties);
	ICHECK(vkGetPhysicalDeviceMemoryProperties);
	ICHECK(vkCreateDevice);
	ICHECK(vkGetDeviceQueue);
	ICHECK(vkCreateBuffer);
	ICHECK(vkGetBufferMemoryRequirements);
	ICHECK(vkAllocateMemory);
	ICHECK(vkBindBufferMemory);
	ICHECK(vkMapMemory);
	ICHECK(vkCreateCommandPool);
	ICHECK(vkAllocateCommandBuffers);
	ICHECK(vkBeginCommandBuffer);
	ICHECK(vkCreateShaderModule);
	ICHECK(vkCreateDescriptorSetLayout);
	ICHECK(vkCreateDescriptorPool);
	ICHECK(vkCreatePipelineLayout);
	ICHECK(vkCreateComputePipelines);
	ICHECK(vkAllocateDescriptorSets);
	ICHECK(vkUpdateDescriptorSets);
	ICHECK(vkCmdBindPipeline);
	ICHECK(vkCmdBindDescriptorSets);
	ICHECK(vkCmdDispatch);
	ICHECK(vkEndCommandBuffer);
	ICHECK(vkCreateFence);
	ICHECK(vkQueueSubmit);
	ICHECK(vkWaitForFences);
	ICHECK(vkDestroyShaderModule);

	uint32_t count = 1;
	VkPhysicalDevice gpu = VK_NULL_HANDLE;
	VkResult er = vkEnumeratePhysicalDevices(instance, &count, &gpu);
	if ((er != VK_SUCCESS && er != VK_INCOMPLETE) || count == 0) {
		printf("vk_compute_test: no physical device (VkResult %d, %u devices)\n", er, count);
		return 1;
	}
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(gpu, &props);
	printf("vk_compute_test: device \"%s\"\n", props.deviceName);

	float priority = 1.0f;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
	    .queueCount = 1, .pQueuePriorities = &priority };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
	    .pQueueCreateInfos = &qci };
	CHECK("vkCreateDevice", vkCreateDevice(gpu, &dci, NULL, &device));
	VkQueue queue;
	vkGetDeviceQueue(device, 0, 0, &queue);

	/* the two buffers: in[i] = 0x1000 - i given by the CPU, out[i] checked as in[i] + i */
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = WORDS * 4,
	    .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer bufs[2];
	VkDeviceMemory mems[2];
	uint32_t *maps[2];
	VkMemoryRequirements req;
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
	for (int b = 0; b < 2; b++) {
		CHECK("vkCreateBuffer", vkCreateBuffer(device, &bci, NULL, &bufs[b]));
		vkGetBufferMemoryRequirements(device, bufs[b], &req);
		uint32_t type = UINT32_MAX;
		for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
			const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) {
				type = i;
				break;
			}
		}
		if (type == UINT32_MAX) {
			printf("vk_compute_test: no host-visible coherent memory type\n");
			return 1;
		}
		VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		    .allocationSize = req.size, .memoryTypeIndex = type };
		CHECK("vkAllocateMemory", vkAllocateMemory(device, &mai, NULL, &mems[b]));
		CHECK("vkBindBufferMemory", vkBindBufferMemory(device, bufs[b], mems[b], 0));
		CHECK("vkMapMemory", vkMapMemory(device, mems[b], 0, VK_WHOLE_SIZE, 0, (void **)&maps[b]));
	}
	for (uint32_t i = 0; i < WORDS; i++) {
		maps[0][i] = 0x1000u - i;
		maps[1][i] = 0;
	}

	VkShaderModuleCreateInfo smci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	    .codeSize = sizeof(add_spv), .pCode = add_spv };
	VkShaderModule shader;
	CHECK("vkCreateShaderModule", vkCreateShaderModule(device, &smci, NULL, &shader));

	VkDescriptorSetLayoutBinding binds[2] = {
		{ .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
		    .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
		{ .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
		    .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
	};
	VkDescriptorSetLayoutCreateInfo dlci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	    .bindingCount = 2, .pBindings = binds };
	VkDescriptorSetLayout set_layout;
	CHECK("vkCreateDescriptorSetLayout", vkCreateDescriptorSetLayout(device, &dlci, NULL, &set_layout));
	VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
	    .setLayoutCount = 1, .pSetLayouts = &set_layout };
	VkPipelineLayout pipe_layout;
	CHECK("vkCreatePipelineLayout", vkCreatePipelineLayout(device, &plci, NULL, &pipe_layout));
	VkComputePipelineCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
	    .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		       .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader, .pName = "main" },
	    .layout = pipe_layout };
	VkPipeline pipe;
	double t0 = now_ms();
	CHECK("vkCreateComputePipelines", vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pci, NULL, &pipe));
	double t1 = now_ms();
	printf("vk_compute_test: pipeline compiled (SPIR-V -> NIR -> IR3) in %.1f ms\n", t1 - t0);

	VkDescriptorPoolSize psize = { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 2 };
	VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
	    .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &psize };
	VkDescriptorPool pool_desc;
	CHECK("vkCreateDescriptorPool", vkCreateDescriptorPool(device, &dpci, NULL, &pool_desc));
	VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
	    .descriptorPool = pool_desc, .descriptorSetCount = 1, .pSetLayouts = &set_layout };
	VkDescriptorSet dset;
	CHECK("vkAllocateDescriptorSets", vkAllocateDescriptorSets(device, &dsai, &dset));
	VkDescriptorBufferInfo binfo[2] = {
		{ .buffer = bufs[0], .offset = 0, .range = VK_WHOLE_SIZE },
		{ .buffer = bufs[1], .offset = 0, .range = VK_WHOLE_SIZE },
	};
	VkWriteDescriptorSet writes[2] = {
		{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = dset, .dstBinding = 0,
		    .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		    .pBufferInfo = &binfo[0] },
		{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = dset, .dstBinding = 1,
		    .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		    .pBufferInfo = &binfo[1] },
	};
	vkUpdateDescriptorSets(device, 2, writes, 0, NULL);

	VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0 };
	VkCommandPool pool;
	CHECK("vkCreateCommandPool", vkCreateCommandPool(device, &cpci, NULL, &pool));
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
	    .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	VkCommandBuffer cb;
	CHECK("vkAllocateCommandBuffers", vkAllocateCommandBuffers(device, &cai, &cb));
	VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK("vkBeginCommandBuffer", vkBeginCommandBuffer(cb, &begin));
	vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
	vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_layout, 0, 1, &dset, 0, NULL);
	vkCmdDispatch(cb, WORDS / 64, 1, 1);
	CHECK("vkEndCommandBuffer", vkEndCommandBuffer(cb));

	VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence;
	CHECK("vkCreateFence", vkCreateFence(device, &fci, NULL, &fence));
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
	CHECK("vkQueueSubmit", vkQueueSubmit(queue, 1, &si, fence));
	CHECK("vkWaitForFences", vkWaitForFences(device, 1, &fence, VK_TRUE, 10000000000ull));

	uint32_t right = 0, first_wrong = UINT32_MAX;
	for (uint32_t i = 0; i < WORDS; i++) {
		uint32_t want = 0x1000u - i + i;      /* in[i] + i; the i's cancel: 0x1000 */
		if (maps[1][i] == want) right++;
		else if (first_wrong == UINT32_MAX) first_wrong = i;
	}
	printf("vk_compute_test: the GPU wrote %u of %u words right (%s) in %.2f ms\n", right, WORDS,
	    right == WORDS ? "out[i] = in[i] + i" : "WRONG", t1 - t0);
	if (first_wrong != UINT32_MAX)
		printf("vk_compute_test: word %u is %#x, want %#x\n", first_wrong, maps[1][first_wrong],
		    0x1000u - first_wrong + first_wrong);
	printf("vk_compute_test: %s\n", right == WORDS ? "PASS" : "FAIL");
	return right == WORDS ? 0 : 1;
}
