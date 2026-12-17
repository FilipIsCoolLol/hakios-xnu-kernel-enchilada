/* M4: panel-sized Vulkan render/readback followed by the existing CPU-copy show path.
 * Derived from the hardware-verified M3 test. This does not implement DPU scanout. */
/*
 * The fourth Vulkan round: a graphics pipeline and panel presentation. Two of our shaders (tri.vert and
 * tri.frag, compiled to SPIR-V and embedded as src/tri_vert_spv.h / src/tri_frag_spv.h) are made
 * into a pipeline; the GPU renders a green triangle into a panel-sized 1080x2400 image (cleared to
 * another color first), copies the image into a buffer, and the CPU reads the pixels back: the
 * three corners must be the clear color, the middle must be the triangle's green, and the number
 * of covered pixels must be close to the triangle's area. As in vk_test and vk_compute_test,
 * everything goes through Turnip (libvulkan_freedreno.dylib) and the HakiosGPU service.
 */
#include <dlfcn.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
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

#include "tri_vert_spv.h"
#include "tri_frag_spv.h"

#define DRIVER "/redwood/lib/libvulkan_freedreno.dylib"
#define WIDTH 1080u
#define HEIGHT 2400u

/* the triangle's green (0.2, 0.6, 0.3) and the clear color (0.05, 0.05, 0.1), as BGRA8 bytes
 * with a tolerance of two counts for the UNORM rounding. */
#define TRI_B 77
#define TRI_G 153
#define TRI_R 51
#define CLEAR_B 26
#define CLEAR_G 13
#define CLEAR_R 13
#define TOL 2

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance instance;
static VkDevice device;

#define ICHECK(name) PFN_##name name = (PFN_##name)gipa(instance, #name); if (name == NULL) { \
	printf("vk_present_test: the driver has no %s\n", #name); return 1; }
#define CHECK(what, call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { \
	printf("vk_present_test: %s failed: VkResult %d\n", what, r_); return 1; } } while (0)

static void
where(const char *what, uintptr_t a)
{
	Dl_info info;

	if (dladdr((void *)a, &info) && info.dli_fname != NULL)
		printf("vk_present_test:   %s %#lx = %s+%#lx (%s+%#lx)\n", what, (unsigned long)a,
		    info.dli_fname, (unsigned long)(a - (uintptr_t)info.dli_fbase),
		    info.dli_sname ? info.dli_sname : "?", (unsigned long)(a - (uintptr_t)info.dli_saddr));
	else
		printf("vk_present_test:   %s %#lx\n", what, (unsigned long)a);
}

static void
crashed(int sig, siginfo_t *si, void *context)
{
	ucontext_t *uc = context;

	printf("vk_present_test: signal %d at address %p\n", sig, si->si_addr);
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

static uint32_t
memory_type(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits, VkMemoryPropertyFlags want)
{
	for (uint32_t i = 0; i < mp->memoryTypeCount; i++) {
		if ((bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & want) == want) {
			return i;
		}
	}
	return UINT32_MAX;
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
		printf("vk_present_test: %s does not load: %s\n", DRIVER, dlerror());
		return 1;
	}
	gipa = (PFN_vkGetInstanceProcAddr)dlsym(driver, "vk_icdGetInstanceProcAddr");
	if (gipa == NULL) {
		printf("vk_present_test: no vk_icdGetInstanceProcAddr in the driver\n");
		return 1;
	}

	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vk_present_test",
	    .apiVersion = VK_API_VERSION_1_1 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");

	if (create_instance == NULL) {
		printf("vk_present_test: the driver has no vkCreateInstance\n");
		return 1;
	}
	CHECK("vkCreateInstance", create_instance(&ici, NULL, &instance));

	/* every entry point comes from the driver's instance dispatcher, so only now (with a real
	 * instance) can the pointers be fetched; gipa(NULL, ...) answers NULL past the globals */
	ICHECK(vkEnumeratePhysicalDevices);
	ICHECK(vkGetPhysicalDeviceProperties);
	ICHECK(vkGetPhysicalDeviceMemoryProperties);
	ICHECK(vkGetPhysicalDeviceFormatProperties);
	ICHECK(vkCreateDevice);
	ICHECK(vkGetDeviceQueue);
	ICHECK(vkCreateBuffer);
	ICHECK(vkGetBufferMemoryRequirements);
	ICHECK(vkCreateImage);
	ICHECK(vkGetImageMemoryRequirements);
	ICHECK(vkAllocateMemory);
	ICHECK(vkBindBufferMemory);
	ICHECK(vkBindImageMemory);
	ICHECK(vkMapMemory);
	ICHECK(vkCreateCommandPool);
	ICHECK(vkAllocateCommandBuffers);
	ICHECK(vkBeginCommandBuffer);
	ICHECK(vkCreateShaderModule);
	ICHECK(vkCreateImageView);
	ICHECK(vkCreateRenderPass);
	ICHECK(vkCmdBeginRenderPass);
	ICHECK(vkCmdEndRenderPass);
	ICHECK(vkCreateFramebuffer);
	ICHECK(vkCreatePipelineLayout);
	ICHECK(vkCreateGraphicsPipelines);
	ICHECK(vkCmdBindPipeline);
	ICHECK(vkCmdDraw);
	ICHECK(vkCmdCopyImageToBuffer);
	ICHECK(vkEndCommandBuffer);
	ICHECK(vkCreateFence);
	ICHECK(vkQueueSubmit);
	ICHECK(vkWaitForFences);
	ICHECK(vkDestroyShaderModule);

	uint32_t count = 1;
	VkPhysicalDevice gpu = VK_NULL_HANDLE;
	VkResult er = vkEnumeratePhysicalDevices(instance, &count, &gpu);
	if ((er != VK_SUCCESS && er != VK_INCOMPLETE) || count == 0) {
		printf("vk_present_test: no physical device (VkResult %d, %u devices)\n", er, count);
		return 1;
	}
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(gpu, &props);
	printf("vk_present_test: device \"%s\"\n", props.deviceName);

	VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
	VkFormatProperties fp;
	vkGetPhysicalDeviceFormatProperties(gpu, format, &fp);
	if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) == 0) {
		printf("vk_present_test: BGRA8 is not a color attachment format on this device\n");
		return 1;
	}

	float priority = 1.0f;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
	    .queueCount = 1, .pQueuePriorities = &priority };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
	    .pQueueCreateInfos = &qci };
	CHECK("vkCreateDevice", vkCreateDevice(gpu, &dci, NULL, &device));
	VkQueue queue;
	vkGetDeviceQueue(device, 0, 0, &queue);

	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties(gpu, &mp);

	/* the offscreen image: color attachment first, then the source of a copy */
	VkImageCreateInfo ici2 = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
	    .format = format, .extent = { WIDTH, HEIGHT, 1 }, .mipLevels = 1, .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
	    .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
	    .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
	VkImage image;
	CHECK("vkCreateImage", vkCreateImage(device, &ici2, NULL, &image));
	VkMemoryRequirements ireq;
	vkGetImageMemoryRequirements(device, image, &ireq);
	uint32_t itype = memory_type(&mp, ireq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (itype == UINT32_MAX) {
		itype = memory_type(&mp, ireq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
	}
	if (itype == UINT32_MAX) {
		printf("vk_present_test: no memory type for the image (bits %#x)\n", ireq.memoryTypeBits);
		return 1;
	}
	VkMemoryAllocateInfo imai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	    .allocationSize = ireq.size, .memoryTypeIndex = itype };
	VkDeviceMemory imem;
	CHECK("vkAllocateMemory", vkAllocateMemory(device, &imai, NULL, &imem));
	CHECK("vkBindImageMemory", vkBindImageMemory(device, image, imem, 0));

	/* the framebuffer takes views, not raw images */
	VkImageViewCreateInfo ivci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
	    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {
	    VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	CHECK("vkCreateImageView", vkCreateImageView(device, &ivci, NULL, &view));

	/* the readback buffer: host-visible and coherent, one pixel straight across */
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = WIDTH * HEIGHT * 4,
	    .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer buffer;
	CHECK("vkCreateBuffer", vkCreateBuffer(device, &bci, NULL, &buffer));
	VkMemoryRequirements breq;
	vkGetBufferMemoryRequirements(device, buffer, &breq);
	uint32_t btype = memory_type(&mp, breq.memoryTypeBits,
	    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	if (btype == UINT32_MAX) {
		printf("vk_present_test: no host-visible coherent memory type for the readback buffer\n");
		return 1;
	}
	VkMemoryAllocateInfo bmai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	    .allocationSize = breq.size, .memoryTypeIndex = btype };
	VkDeviceMemory bmem;
	CHECK("vkAllocateMemory", vkAllocateMemory(device, &bmai, NULL, &bmem));
	CHECK("vkBindBufferMemory", vkBindBufferMemory(device, buffer, bmem, 0));
	uint8_t *pixels;
	CHECK("vkMapMemory", vkMapMemory(device, bmem, 0, VK_WHOLE_SIZE, 0, (void **)&pixels));
	memset(pixels, 0xaa, WIDTH * HEIGHT * 4);

	VkShaderModule vmod, fmod;
	VkShaderModuleCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	    .codeSize = sizeof(tri_vert_spv), .pCode = tri_vert_spv };
	VkShaderModuleCreateInfo smci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	    .codeSize = sizeof(tri_frag_spv), .pCode = tri_frag_spv };
	CHECK("vkCreateShaderModule(vert)", vkCreateShaderModule(device, &vci, NULL, &vmod));
	CHECK("vkCreateShaderModule(frag)", vkCreateShaderModule(device, &smci, NULL, &fmod));

	VkAttachmentDescription att = { .format = format, .samples = VK_SAMPLE_COUNT_1_BIT,
	    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
	    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	    .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
	VkAttachmentReference aref = { .attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
	    .colorAttachmentCount = 1, .pColorAttachments = &aref };
	VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
	    .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub };
	VkRenderPass pass;
	CHECK("vkCreateRenderPass", vkCreateRenderPass(device, &rpci, NULL, &pass));
	VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
	    .attachmentCount = 1, .pAttachments = &view, .width = WIDTH, .height = HEIGHT, .layers = 1 };
	VkFramebuffer fb;
	CHECK("vkCreateFramebuffer", vkCreateFramebuffer(device, &fbci, NULL, &fb));

	VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	VkPipelineLayout pipe_layout;
	CHECK("vkCreatePipelineLayout", vkCreatePipelineLayout(device, &plci, NULL, &pipe_layout));

	VkPipelineShaderStageCreateInfo stages[2] = {
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vmod, .pName = "main" },
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fmod, .pName = "main" },
	};
	VkViewport viewport = { 0.0f, 0.0f, (float)WIDTH, (float)HEIGHT, 0.0f, 1.0f };
	VkRect2D scissor = { { 0, 0 }, { WIDTH, HEIGHT } };
	VkPipelineVertexInputStateCreateInfo vin = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo ia = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
	VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
	    .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor };
	VkPipelineRasterizationStateCreateInfo rs = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f };
	VkPipelineMultisampleStateCreateInfo ms = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
	VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
	VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
	    .attachmentCount = 1, .pAttachments = &cba };
	VkGraphicsPipelineCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
	    .stageCount = 2, .pStages = stages, .pVertexInputState = &vin, .pInputAssemblyState = &ia,
	    .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms,
	    .pColorBlendState = &cb, .layout = pipe_layout, .renderPass = pass, .subpass = 0 };
	VkPipeline pipe;
	double t0 = now_ms();
	CHECK("vkCreateGraphicsPipelines", vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pci, NULL, &pipe));
	double t1 = now_ms();
	printf("vk_present_test: graphics pipeline compiled (2 shaders -> NIR -> IR3) in %.1f ms\n", t1 - t0);

	VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0 };
	VkCommandPool pool;
	CHECK("vkCreateCommandPool", vkCreateCommandPool(device, &cpci, NULL, &pool));
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
	    .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
	VkCommandBuffer cbh;
	CHECK("vkAllocateCommandBuffers", vkAllocateCommandBuffers(device, &cai, &cbh));

	VkClearValue clear = { .color = { .float32 = { 0.05f, 0.05f, 0.1f, 1.0f } } };
	VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
	    .framebuffer = fb, .renderArea = { { 0, 0 }, { WIDTH, HEIGHT } }, .clearValueCount = 1,
	    .pClearValues = &clear };
	VkBufferImageCopy copy = { .bufferOffset = 0, .bufferRowLength = 0, .bufferImageHeight = 0,
	    .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
	    .imageOffset = { 0, 0, 0 }, .imageExtent = { WIDTH, HEIGHT, 1 } };
	VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK("vkBeginCommandBuffer", vkBeginCommandBuffer(cbh, &begin));
	vkCmdBeginRenderPass(cbh, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(cbh, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
	vkCmdDraw(cbh, 3, 1, 0, 0);
	vkCmdEndRenderPass(cbh);            /* the render pass's finalLayout is TRANSFER_SRC */
	vkCmdCopyImageToBuffer(cbh, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
	CHECK("vkEndCommandBuffer", vkEndCommandBuffer(cbh));

	VkFenceCreateInfo fence_ci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence;
	CHECK("vkCreateFence", vkCreateFence(device, &fence_ci, NULL, &fence));
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cbh };
	double t2 = now_ms();
	CHECK("vkQueueSubmit", vkQueueSubmit(queue, 1, &si, fence));
	CHECK("vkWaitForFences", vkWaitForFences(device, 1, &fence, VK_TRUE, 10000000000ull));
	double t3 = now_ms();

	/* the check: corners (and the whole background) are the clear color, everything the
	 * triangle covers is exactly its green, and the covered count is near the triangle's area
	 * (approximately 24.5% of the panel-sized image). */
	uint32_t green = 0, clearc = 0, other = 0, first_other = UINT32_MAX;
	for (uint32_t i = 0; i < WIDTH * HEIGHT; i++) {
		const uint8_t *p = pixels + i * 4;
		bool is_green = abs(p[0] - TRI_B) <= TOL && abs(p[1] - TRI_G) <= TOL && abs(p[2] - TRI_R) <= TOL;
		bool is_clear = abs(p[0] - CLEAR_B) <= TOL && abs(p[1] - CLEAR_G) <= TOL && abs(p[2] - CLEAR_R) <= TOL;
		if (is_green) green++;
		else if (is_clear) clearc++;
		else {
			other++;
			if (first_other == UINT32_MAX) first_other = i;
		}
	}
	const uint8_t *middle = pixels + ((HEIGHT / 2) * WIDTH + WIDTH / 2) * 4;
	bool center_green = abs(middle[0] - TRI_B) <= TOL && abs(middle[1] - TRI_G) <= TOL && abs(middle[2] - TRI_R) <= TOL;
	uint32_t corner = 0;
	corner += abs(pixels[0] - CLEAR_B) <= TOL && abs(pixels[1] - CLEAR_G) <= TOL && abs(pixels[2] - CLEAR_R) <= TOL;
	corner += abs(pixels[(WIDTH - 1) * 4] - CLEAR_B) <= TOL && abs(pixels[(WIDTH - 1) * 4 + 1] - CLEAR_G) <= TOL &&
	    abs(pixels[(WIDTH - 1) * 4 + 2] - CLEAR_R) <= TOL;
	corner += abs(pixels[(HEIGHT - 1) * WIDTH * 4] - CLEAR_B) <= TOL &&
	    abs(pixels[(HEIGHT - 1) * WIDTH * 4 + 1] - CLEAR_G) <= TOL &&
	    abs(pixels[(HEIGHT - 1) * WIDTH * 4 + 2] - CLEAR_R) <= TOL;
	corner += abs(pixels[(HEIGHT - 1) * WIDTH * 4 + (WIDTH - 1) * 4] - CLEAR_B) <= TOL &&
	    abs(pixels[(HEIGHT - 1) * WIDTH * 4 + (WIDTH - 1) * 4 + 1] - CLEAR_G) <= TOL &&
	    abs(pixels[(HEIGHT - 1) * WIDTH * 4 + (WIDTH - 1) * 4 + 2] - CLEAR_R) <= TOL;

	printf("vk_present_test: %u green, %u clear, %u other pixels (first other at %u); "
	    "center green: %s; corners clear: %u of 4\n", green, clearc, other, first_other,
	    center_green ? "yes" : "no", corner);
	printf("vk_present_test: render+copy+wait took %.2f ms (pipeline %.1f ms)\n", t3 - t2, t1 - t0);
	if (first_other != UINT32_MAX) {
		const uint8_t *p = pixels + first_other * 4;
		printf("vk_present_test: pixel %u = %02x %02x %02x %02x (BGRA)\n", first_other, p[0], p[1], p[2], p[3]);
	}
	/* a wrong render fails in more ways than one; only all three checks together pass */
	bool ok = center_green && corner == 4 && other == 0 && (uint64_t)green * 100 >= (uint64_t)WIDTH * HEIGHT * 20 &&
	    (uint64_t)green * 100 <= (uint64_t)WIDTH * HEIGHT * 30 && clearc > WIDTH * HEIGHT / 2;
	printf("vk_present_test: render/readback %s\n", ok ? "PASS" : "FAIL");
	if (!ok) return 1;
	/* Existing 0x7f display path: the image was GPU-rendered, but the
	 * kernel still copies these pixels to the firmware framebuffer. */
	io_service_t service = IOServiceGetMatchingService(0, IOServiceMatching("HakiosGPU"));
	io_connect_t connection = 0;
	if (!service) { printf("vk_present_test: FAIL: no HakiosGPU service\n"); return 1; }
	kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
	IOObjectRelease(service);
	if (kr != KERN_SUCCESS) { printf("vk_present_test: FAIL: service open %#x\n", kr); return 1; }
	struct { uint64_t pixels; uint32_t width, height, row_bytes, pad; } show = {
	    (uint64_t)(uintptr_t)pixels, WIDTH, HEIGHT, WIDTH * 4, 0 };
	double show_start = now_ms();
	double show_total = 0;
	for (unsigned frame = 0; frame < 25; ++frame) {
		double start = now_ms();
		kr = IOConnectCallStructMethod(connection, 0x7f, &show, sizeof(show), NULL, NULL);
		show_total += now_ms() - start;
		if (kr != KERN_SUCCESS) break;
		usleep(200000);
	}
	printf("vk_present_test: show returned %#x; elapsed %.2f ms, successful-copy mean %.2f ms over 25 requests (CPU-copy presentation)\n", kr, now_ms() - show_start, show_total / 25);
	IOServiceClose(connection);
	printf("vk_present_test: presentation %s; visual confirmation required\n", kr == KERN_SUCCESS ? "PASS" : "FAIL");
	return kr == KERN_SUCCESS ? 0 : 1;
}
