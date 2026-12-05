#include <math.h>
#include "PsyX/PsyX_rt.h"

/* An app container cannot load the Vulkan loader, and its only device is ANGLE. */
#if defined(_WIN32) && !defined(PSYX_UWP) && defined(__has_include)
#  if __has_include(<vulkan/vulkan.h>)
#    define PSYX_RT_ENABLED 1
#  endif
#endif

#ifdef PSYX_RT_ENABLED

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

#include "../platform.h"
#include "PsyX/PsyX_render.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "rt/PsyX_rt_spv.inc"

/* The loader is opened at run time so a PC without Vulkan still starts the
 * game; nothing here is imported at link time. */
#define RT_VK_INSTANCE_FUNCS(X) \
	X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties2) \
	X(vkGetPhysicalDeviceFeatures2) X(vkGetPhysicalDeviceQueueFamilyProperties) \
	X(vkGetPhysicalDeviceMemoryProperties) X(vkEnumerateDeviceExtensionProperties) \
	X(vkCreateDevice) X(vkGetDeviceProcAddr)

#define RT_VK_DEVICE_FUNCS(X) \
	X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateCommandPool) \
	X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) \
	X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkQueueSubmit) X(vkCreateFence) \
	X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateBuffer) X(vkDestroyBuffer) \
	X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) \
	X(vkMapMemory) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) \
	X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateSampler) \
	X(vkDestroySampler) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
	X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) \
	X(vkDestroyPipelineLayout) X(vkCreateComputePipelines) X(vkDestroyPipeline) \
	X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) \
	X(vkUpdateDescriptorSets) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) \
	X(vkCmdPushConstants) X(vkCmdDispatch) X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) \
	X(vkGetBufferDeviceAddress) X(vkCreateSemaphore) X(vkDestroySemaphore) \
	X(vkGetMemoryWin32HandleKHR) X(vkGetSemaphoreWin32HandleKHR) \
	X(vkCreateAccelerationStructureKHR) X(vkDestroyAccelerationStructureKHR) \
	X(vkGetAccelerationStructureBuildSizesKHR) X(vkCmdBuildAccelerationStructuresKHR) \
	X(vkGetAccelerationStructureDeviceAddressKHR)

#define RT_DECLARE(name) static PFN_##name name;
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
static PFN_vkCreateInstance vkCreateInstance;
RT_VK_INSTANCE_FUNCS(RT_DECLARE)
RT_VK_DEVICE_FUNCS(RT_DECLARE)
#undef RT_DECLARE

/* GL_EXT_memory_object / GL_EXT_semaphore and their win32 halves. glad was
 * generated without them, so they are resolved here. */
#define RT_GL_HANDLE_TYPE_OPAQUE_WIN32   0x9587
#define RT_GL_DEDICATED_MEMORY_OBJECT    0x9581
#define RT_GL_DEVICE_LUID                0x9599
#define RT_GL_LAYOUT_SHADER_READ_ONLY    0x9591

typedef void (APIENTRY *RtGlCreateMemoryObjects)(GLsizei, GLuint*);
typedef void (APIENTRY *RtGlDeleteMemoryObjects)(GLsizei, const GLuint*);
typedef void (APIENTRY *RtGlMemoryObjectParameteriv)(GLuint, GLenum, const GLint*);
typedef void (APIENTRY *RtGlImportMemoryWin32Handle)(GLuint, GLuint64, GLenum, void*);
typedef void (APIENTRY *RtGlTexStorageMem2D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLuint, GLuint64);
typedef void (APIENTRY *RtGlGenSemaphores)(GLsizei, GLuint*);
typedef void (APIENTRY *RtGlDeleteSemaphores)(GLsizei, const GLuint*);
typedef void (APIENTRY *RtGlImportSemaphoreWin32Handle)(GLuint, GLenum, void*);
typedef void (APIENTRY *RtGlWaitSemaphore)(GLuint, GLuint, const GLuint*, GLuint, const GLuint*, const GLenum*);
typedef void (APIENTRY *RtGlSignalSemaphore)(GLuint, GLuint, const GLuint*, GLuint, const GLuint*, const GLenum*);
typedef void (APIENTRY *RtGlGetUnsignedBytev)(GLenum, GLubyte*);

static RtGlCreateMemoryObjects        rtglCreateMemoryObjects;
static RtGlDeleteMemoryObjects        rtglDeleteMemoryObjects;
static RtGlMemoryObjectParameteriv    rtglMemoryObjectParameteriv;
static RtGlImportMemoryWin32Handle    rtglImportMemoryWin32Handle;
static RtGlTexStorageMem2D            rtglTexStorageMem2D;
static RtGlGenSemaphores              rtglGenSemaphores;
static RtGlDeleteSemaphores           rtglDeleteSemaphores;
static RtGlImportSemaphoreWin32Handle rtglImportSemaphoreWin32Handle;
static RtGlWaitSemaphore              rtglWaitSemaphore;
static RtGlSignalSemaphore            rtglSignalSemaphore;
static RtGlGetUnsignedBytev           rtglGetUnsignedBytev;

/* Every vertex the frame can hold, as triangles. Fixed, so the acceleration
 * structures are sized once and a frame never reallocates. */
#define RT_MAX_TRIS (MAX_VERTEX_BUFFER_SIZE / 3)

struct RtPrim
{
	float    uv[6];
	uint32_t pageClut;
	uint32_t flags;
	uint32_t rgbFog[3];
	uint32_t pad;
};

/* The static world is the loaded map cells, far more than a frame draws. */
#define RT_MAX_WORLD_TRIS (1 << 18)

struct RtBuffer
{
	VkBuffer        buffer;
	VkDeviceMemory  memory;
	void*           mapped;
	VkDeviceAddress address;
};

struct RtImage
{
	VkImage        image;
	VkDeviceMemory memory;
	VkImageView    view;
	VkDeviceSize   size;
	GLuint         glMemory;
	GLuint         glTexture;
	HANDLE         handle;
};

struct RtTracePush
{
	float    lightPos[4];
	float    conePos[4];
	float    coneDir[4];
	int32_t  size[2];
	int32_t  spp;
	uint32_t frame;
	float    bias;
	float    biasRel;
	float    lightNear;
	float    innerCos;
	float    flColor[4];
	float    fogColor[4];
	int32_t  flags[4];
	float    viewToWorld[12];
	float    ao[4];
	float    gi[4];       /* x: the bounce light's strength */
};

struct RtTemporalPush
{
	int32_t size[2];
	int32_t historyValid;
	int32_t maxFrames;
	float   toPrev[12];
	float   prevProj[4];
	int32_t gi;
	int32_t pad[3];
};

struct RtGiBlurPush
{
	int32_t size[2];
	int32_t dir[2];
	int32_t radius;
	int32_t useFrames;
};

struct RtBlurPush
{
	int32_t size[2];
	int32_t dir[2];
	int32_t radius;
	int32_t roughStep;
	int32_t aoRadius;
	int32_t useFrames;
};

static struct
{
	int   state;            /* 0 = untried, 1 = ready, -1 = unavailable */
	char  status[256];

	HMODULE          loader;
	VkInstance       instance;
	VkPhysicalDevice physical;
	VkDevice         device;
	VkQueue          queue;
	uint32_t         queueFamily;
	VkPhysicalDeviceMemoryProperties memProps;
	uint32_t         scratchAlign;

	VkCommandPool    pool;
	VkCommandBuffer  cmd;
	VkFence          fence;
	int              fencePending;

	VkSemaphore      semGlReady, semVkDone;
	GLuint           glSemReady, glSemDone;

	RtBuffer         verts, prims, vramStaging, instances;
	RtBuffer         blasStore, blasScratch, tlasStore, tlasScratch;
	VkAccelerationStructureKHR blas, tlas;
	int              numTris;

	/* Static world: its own triangles in world space, rebuilt only when the
	 * game hands over a new set, placed each frame by the world-to-view
	 * transform. Allocated on first use. */
	RtBuffer         worldVerts, worldPrims, worldStore, worldScratch;
	VkAccelerationStructureKHR worldBlas;
	VkDeviceAddress  blasAddress, worldBlasAddress;
	int              worldTris;
	int              worldDirty;
	float            worldToView[12];
	float            worldAmbient[3];

	RtImage          gbuf, mask, raw, tmp, vram, atlas;
	/* Frame blending: the blended result, and two each of its history and of
	 * the G-buffer it was made over, swapped every frame. */
	RtImage          acc, hist[2], pos[2], frames;
	/* Bounce light: traced, blended over frames (two histories, swapped with
	 * the others), blurred into the image the renderer reads. */
	RtImage          giRaw, giHist[2], giTmp, gi;
	int              giInUse;
	int              histParity, histValid;
	float            prevWorldToView[12];
	float            prevProj[4];
	int              privateLayoutsSet;
	int              width, height;
	VkSampler        sampler, linearSampler;

	VkDescriptorSetLayout traceLayout, blurLayout, temporalLayout, giBlurLayout;
	VkPipelineLayout tracePipeLayout, blurPipeLayout, temporalPipeLayout, giBlurPipeLayout;
	VkPipeline       tracePipe, blurPipe, temporalPipe, giBlurPipe;
	VkDescriptorPool descPool;
	VkDescriptorSet  traceSet, blurSetH, blurSetV, blurSetHAcc, temporalSet[2], giBlurSetH[2], giBlurSetV;

	uint32_t         frame;
} rt;

static int RtFail(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(rt.status, sizeof(rt.status), fmt, ap);
	va_end(ap);
	rt.state = -1;
	eprintf("[RT] unavailable: %s\n", rt.status);
	return 0;
}

static int RtFindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags flags, uint32_t* out)
{
	for (uint32_t i = 0; i < rt.memProps.memoryTypeCount; i++)
	{
		if ((typeBits & (1u << i)) && (rt.memProps.memoryTypes[i].propertyFlags & flags) == flags)
		{
			*out = i;
			return 1;
		}
	}
	return 0;
}

static int RtCreateBuffer(RtBuffer* b, VkDeviceSize size, VkBufferUsageFlags usage, int hostVisible)
{
	VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	VkMemoryRequirements req;
	VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	VkMemoryAllocateFlagsInfo fi = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO };

	memset(b, 0, sizeof(*b));
	bi.size = size;
	bi.usage = usage;
	if (vkCreateBuffer(rt.device, &bi, NULL, &b->buffer) != VK_SUCCESS)
		return 0;
	vkGetBufferMemoryRequirements(rt.device, b->buffer, &req);
	ai.allocationSize = req.size;
	if (!RtFindMemoryType(req.memoryTypeBits,
	                      hostVisible ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
	                                  : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
	                      &ai.memoryTypeIndex))
		return 0;
	if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)
	{
		fi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
		ai.pNext = &fi;
	}
	if (vkAllocateMemory(rt.device, &ai, NULL, &b->memory) != VK_SUCCESS)
		return 0;
	if (vkBindBufferMemory(rt.device, b->buffer, b->memory, 0) != VK_SUCCESS)
		return 0;
	if (hostVisible && vkMapMemory(rt.device, b->memory, 0, VK_WHOLE_SIZE, 0, &b->mapped) != VK_SUCCESS)
		return 0;
	if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)
	{
		VkBufferDeviceAddressInfo di = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
		di.buffer = b->buffer;
		b->address = vkGetBufferDeviceAddress(rt.device, &di);
	}
	return 1;
}

static void RtDestroyBuffer(RtBuffer* b)
{
	if (b->buffer) vkDestroyBuffer(rt.device, b->buffer, NULL);
	if (b->memory) vkFreeMemory(rt.device, b->memory, NULL);
	memset(b, 0, sizeof(*b));
}

/* shared = the memory is exported and imported into a GL texture of glFormat. */
static int RtCreateImage(RtImage* im, int w, int h, VkFormat format, VkImageUsageFlags usage,
                         int shared, GLenum glFormat)
{
	VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	VkExternalMemoryImageCreateInfo ext = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
	VkMemoryRequirements req;
	VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	VkExportMemoryAllocateInfo exp = { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO };
	VkMemoryDedicatedAllocateInfo ded = { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
	VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };

	memset(im, 0, sizeof(*im));
	ii.imageType = VK_IMAGE_TYPE_2D;
	ii.format = format;
	ii.extent.width = (uint32_t)w;
	ii.extent.height = (uint32_t)h;
	ii.extent.depth = 1;
	ii.mipLevels = 1;
	ii.arrayLayers = 1;
	ii.samples = VK_SAMPLE_COUNT_1_BIT;
	ii.tiling = VK_IMAGE_TILING_OPTIMAL;
	ii.usage = usage;
	ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (shared)
	{
		ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
		ii.pNext = &ext;
	}
	if (vkCreateImage(rt.device, &ii, NULL, &im->image) != VK_SUCCESS)
		return 0;

	vkGetImageMemoryRequirements(rt.device, im->image, &req);
	ai.allocationSize = req.size;
	im->size = req.size;
	if (!RtFindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &ai.memoryTypeIndex))
		return 0;
	if (shared)
	{
		ded.image = im->image;
		exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
		exp.pNext = &ded;
		ai.pNext = &exp;
	}
	if (vkAllocateMemory(rt.device, &ai, NULL, &im->memory) != VK_SUCCESS)
		return 0;
	if (vkBindImageMemory(rt.device, im->image, im->memory, 0) != VK_SUCCESS)
		return 0;

	vi.image = im->image;
	vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vi.format = format;
	vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	vi.subresourceRange.levelCount = 1;
	vi.subresourceRange.layerCount = 1;
	if (vkCreateImageView(rt.device, &vi, NULL, &im->view) != VK_SUCCESS)
		return 0;

	if (shared)
	{
		VkMemoryGetWin32HandleInfoKHR hi = { VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR };
		GLint dedicated = GL_TRUE;
		GLint prevTex = 0;

		hi.memory = im->memory;
		hi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
		if (vkGetMemoryWin32HandleKHR(rt.device, &hi, &im->handle) != VK_SUCCESS || im->handle == NULL)
			return 0;

		while (glGetError() != GL_NO_ERROR) {}
		rtglCreateMemoryObjects(1, &im->glMemory);
		rtglMemoryObjectParameteriv(im->glMemory, RT_GL_DEDICATED_MEMORY_OBJECT, &dedicated);
		/* The handle stays open as long as the texture: the driver did not
		 * share the memory when it was closed straight after the import. */
		rtglImportMemoryWin32Handle(im->glMemory, (GLuint64)req.size, RT_GL_HANDLE_TYPE_OPAQUE_WIN32, im->handle);

		glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
		glGenTextures(1, &im->glTexture);
		glBindTexture(GL_TEXTURE_2D, im->glTexture);
		rtglTexStorageMem2D(GL_TEXTURE_2D, 1, glFormat, w, h, im->glMemory, 0);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);
		if (glGetError() != GL_NO_ERROR)
			return 0;
	}
	return 1;
}

static void RtDestroyImage(RtImage* im)
{
	if (im->glTexture) glDeleteTextures(1, &im->glTexture);
	if (im->glMemory)  rtglDeleteMemoryObjects(1, &im->glMemory);
	if (im->handle)    CloseHandle(im->handle);
	if (im->view)      vkDestroyImageView(rt.device, im->view, NULL);
	if (im->image)     vkDestroyImage(rt.device, im->image, NULL);
	if (im->memory)    vkFreeMemory(rt.device, im->memory, NULL);
	memset(im, 0, sizeof(*im));
}

/* The previous trace has to be off the GPU before its command buffer, its
 * scene buffers or its images are touched again. It normally is long before
 * the next frame asks. */
static int RtWaitIdle(void)
{
	if (rt.fencePending)
	{
		if (vkWaitForFences(rt.device, 1, &rt.fence, VK_TRUE, 5000000000ull) != VK_SUCCESS)
			return RtFail("the GPU stopped answering the ray tracer");
		vkResetFences(rt.device, 1, &rt.fence);
		rt.fencePending = 0;
	}
	return 1;
}

static int RtLoadGl(void* (*getProc)(const char*))
{
	GLint count = 0;
	int haveMem = 0, haveMemWin = 0, haveSem = 0, haveSemWin = 0;

	glGetIntegerv(GL_NUM_EXTENSIONS, &count);
	for (GLint i = 0; i < count; i++)
	{
		const char* e = (const char*)glGetStringi(GL_EXTENSIONS, (GLuint)i);
		if (e == NULL) continue;
		if (!strcmp(e, "GL_EXT_memory_object"))       haveMem = 1;
		if (!strcmp(e, "GL_EXT_memory_object_win32")) haveMemWin = 1;
		if (!strcmp(e, "GL_EXT_semaphore"))           haveSem = 1;
		if (!strcmp(e, "GL_EXT_semaphore_win32"))     haveSemWin = 1;
	}
	if (!(haveMem && haveMemWin && haveSem && haveSemWin))
		return RtFail("the OpenGL driver cannot share images with Vulkan (GL_EXT_memory_object_win32 / GL_EXT_semaphore_win32)");

	rtglCreateMemoryObjects        = (RtGlCreateMemoryObjects)getProc("glCreateMemoryObjectsEXT");
	rtglDeleteMemoryObjects        = (RtGlDeleteMemoryObjects)getProc("glDeleteMemoryObjectsEXT");
	rtglMemoryObjectParameteriv    = (RtGlMemoryObjectParameteriv)getProc("glMemoryObjectParameterivEXT");
	rtglImportMemoryWin32Handle    = (RtGlImportMemoryWin32Handle)getProc("glImportMemoryWin32HandleEXT");
	rtglTexStorageMem2D            = (RtGlTexStorageMem2D)getProc("glTexStorageMem2DEXT");
	rtglGenSemaphores              = (RtGlGenSemaphores)getProc("glGenSemaphoresEXT");
	rtglDeleteSemaphores           = (RtGlDeleteSemaphores)getProc("glDeleteSemaphoresEXT");
	rtglImportSemaphoreWin32Handle = (RtGlImportSemaphoreWin32Handle)getProc("glImportSemaphoreWin32HandleEXT");
	rtglWaitSemaphore              = (RtGlWaitSemaphore)getProc("glWaitSemaphoreEXT");
	rtglSignalSemaphore            = (RtGlSignalSemaphore)getProc("glSignalSemaphoreEXT");
	rtglGetUnsignedBytev           = (RtGlGetUnsignedBytev)getProc("glGetUnsignedBytevEXT");

	if (!rtglCreateMemoryObjects || !rtglDeleteMemoryObjects || !rtglMemoryObjectParameteriv ||
	    !rtglImportMemoryWin32Handle || !rtglTexStorageMem2D || !rtglGenSemaphores ||
	    !rtglDeleteSemaphores || !rtglImportSemaphoreWin32Handle || !rtglWaitSemaphore ||
	    !rtglSignalSemaphore)
		return RtFail("the OpenGL driver lists the interop extensions but not their functions");
	return 1;
}

static int RtHasExtension(const VkExtensionProperties* list, uint32_t count, const char* name)
{
	for (uint32_t i = 0; i < count; i++)
		if (!strcmp(list[i].extensionName, name))
			return 1;
	return 0;
}

static const char* const s_rtDeviceExtensions[] = {
	VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
	VK_KHR_RAY_QUERY_EXTENSION_NAME,
	VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
	VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
	VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME,
};
#define RT_NUM_DEVICE_EXTENSIONS (sizeof(s_rtDeviceExtensions) / sizeof(s_rtDeviceExtensions[0]))

/* Images can only be shared with the GPU the GL context runs on, so that one
 * is chosen by its LUID; a laptop's other GPU being able to trace rays does
 * not help. */
static int RtPickDevice(void)
{
	VkPhysicalDevice devices[16];
	uint32_t count = 16;
	GLubyte glLuid[8] = { 0 };
	int haveGlLuid = 0;
	char seen[160] = "";

	if (rtglGetUnsignedBytev)
	{
		while (glGetError() != GL_NO_ERROR) {}
		rtglGetUnsignedBytev(RT_GL_DEVICE_LUID, glLuid);
		haveGlLuid = (glGetError() == GL_NO_ERROR);
	}

	if (vkEnumeratePhysicalDevices(rt.instance, &count, devices) < 0 || count == 0)
		return RtFail("no Vulkan GPU found");

	for (uint32_t d = 0; d < count; d++)
	{
		VkPhysicalDeviceIDProperties id = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
		VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
		VkPhysicalDeviceProperties2 props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		VkExtensionProperties exts[512];
		uint32_t extCount = 512;
		VkQueueFamilyProperties families[16];
		uint32_t familyCount = 16;
		int ok = 1;

		props.pNext = &id;
		id.pNext = &asProps;
		vkGetPhysicalDeviceProperties2(devices[d], &props);

		if (haveGlLuid && (!id.deviceLUIDValid || memcmp(id.deviceLUID, glLuid, 8) != 0))
			continue;

		if (strlen(seen) + strlen(props.properties.deviceName) + 3 < sizeof(seen))
		{
			if (seen[0]) strcat(seen, ", ");
			strcat(seen, props.properties.deviceName);
		}

		if (props.properties.apiVersion < VK_API_VERSION_1_2)
			continue;
		vkEnumerateDeviceExtensionProperties(devices[d], NULL, &extCount, exts);
		for (size_t e = 0; e < RT_NUM_DEVICE_EXTENSIONS; e++)
			ok &= RtHasExtension(exts, extCount, s_rtDeviceExtensions[e]);
		if (!ok)
			continue;

		VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
		VkPhysicalDeviceAccelerationStructureFeaturesKHR fas = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
		VkPhysicalDeviceRayQueryFeaturesKHR frq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
		VkPhysicalDeviceFeatures2 feats = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
		feats.pNext = &f12;
		f12.pNext = &fas;
		fas.pNext = &frq;
		vkGetPhysicalDeviceFeatures2(devices[d], &feats);
		if (!f12.bufferDeviceAddress || !fas.accelerationStructure || !frq.rayQuery)
			continue;

		vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &familyCount, families);
		for (uint32_t q = 0; q < familyCount; q++)
		{
			if (families[q].queueFlags & VK_QUEUE_COMPUTE_BIT)
			{
				rt.physical = devices[d];
				rt.queueFamily = q;
				rt.scratchAlign = asProps.minAccelerationStructureScratchOffsetAlignment;
				vkGetPhysicalDeviceMemoryProperties(devices[d], &rt.memProps);
				eprintf("[RT] device: %s (Vulkan %u.%u.%u)\n", props.properties.deviceName,
				        VK_VERSION_MAJOR(props.properties.apiVersion),
				        VK_VERSION_MINOR(props.properties.apiVersion),
				        VK_VERSION_PATCH(props.properties.apiVersion));
				return 1;
			}
		}
	}

	if (seen[0])
		return RtFail("this GPU does not trace rays (%s: needs VK_KHR_ray_query)", seen);
	return RtFail("the GPU OpenGL runs on is not visible to Vulkan");
}

static int RtCreateDevice(void)
{
	VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
	VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	float priority = 1.0f;
	VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
	VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
	VkPhysicalDeviceAccelerationStructureFeaturesKHR fas = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
	VkPhysicalDeviceRayQueryFeaturesKHR frq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
	VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };

	if (rt.loader == NULL)
		rt.loader = LoadLibraryA("vulkan-1.dll");
	if (rt.loader == NULL)
		return RtFail("Vulkan is not installed (vulkan-1.dll)");
	vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)(void*)GetProcAddress(rt.loader, "vkGetInstanceProcAddr");
	if (vkGetInstanceProcAddr == NULL)
		return RtFail("vulkan-1.dll has no vkGetInstanceProcAddr");
	vkCreateInstance = (PFN_vkCreateInstance)vkGetInstanceProcAddr(NULL, "vkCreateInstance");
	if (vkCreateInstance == NULL)
		return RtFail("vulkan-1.dll has no vkCreateInstance");

	app.pApplicationName = "PsyCross RT";
	app.apiVersion = VK_API_VERSION_1_2;
	ici.pApplicationInfo = &app;
	if (vkCreateInstance(&ici, NULL, &rt.instance) != VK_SUCCESS)
		return RtFail("Vulkan 1.2 instance could not be created");

#define RT_LOAD(name) \
	name = (PFN_##name)vkGetInstanceProcAddr(rt.instance, #name); \
	if (name == NULL) return RtFail("Vulkan loader is missing " #name);
	RT_VK_INSTANCE_FUNCS(RT_LOAD)
#undef RT_LOAD

	if (!RtPickDevice())
		return 0;

	qci.queueFamilyIndex = rt.queueFamily;
	qci.queueCount = 1;
	qci.pQueuePriorities = &priority;
	f12.bufferDeviceAddress = VK_TRUE;
	fas.accelerationStructure = VK_TRUE;
	frq.rayQuery = VK_TRUE;
	f12.pNext = &fas;
	fas.pNext = &frq;
	dci.pNext = &f12;
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &qci;
	dci.enabledExtensionCount = (uint32_t)RT_NUM_DEVICE_EXTENSIONS;
	dci.ppEnabledExtensionNames = s_rtDeviceExtensions;
	if (vkCreateDevice(rt.physical, &dci, NULL, &rt.device) != VK_SUCCESS)
		return RtFail("Vulkan device with ray query could not be created");

#define RT_LOAD(name) \
	name = (PFN_##name)vkGetDeviceProcAddr(rt.device, #name); \
	if (name == NULL) return RtFail("Vulkan device is missing " #name);
	RT_VK_DEVICE_FUNCS(RT_LOAD)
#undef RT_LOAD

	vkGetDeviceQueue(rt.device, rt.queueFamily, 0, &rt.queue);
	return 1;
}

static int RtCreateSharedSemaphore(VkSemaphore* sem, GLuint* glSem)
{
	VkExportSemaphoreCreateInfo exp = { VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO };
	VkSemaphoreCreateInfo si = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	VkSemaphoreGetWin32HandleInfoKHR hi = { VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR };
	HANDLE handle = NULL;

	exp.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	si.pNext = &exp;
	if (vkCreateSemaphore(rt.device, &si, NULL, sem) != VK_SUCCESS)
		return 0;
	hi.semaphore = *sem;
	hi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	if (vkGetSemaphoreWin32HandleKHR(rt.device, &hi, &handle) != VK_SUCCESS || handle == NULL)
		return 0;

	while (glGetError() != GL_NO_ERROR) {}
	rtglGenSemaphores(1, glSem);
	rtglImportSemaphoreWin32Handle(*glSem, RT_GL_HANDLE_TYPE_OPAQUE_WIN32, handle);
	CloseHandle(handle);
	return glGetError() == GL_NO_ERROR;
}

static void RtTriangleGeometry(VkAccelerationStructureGeometryKHR* geom, VkDeviceAddress verts, uint32_t tris)
{
	memset(geom, 0, sizeof(*geom));
	geom->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	geom->geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
	geom->geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
	geom->geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
	geom->geometry.triangles.vertexData.deviceAddress = verts;
	geom->geometry.triangles.vertexStride = 12;
	geom->geometry.triangles.maxVertex = tris * 3 - 1;
	geom->geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
}

static const VkBufferUsageFlags s_rtStoreUsage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
static const VkBufferUsageFlags s_rtScratchUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

static int RtCreateBottomLevel(uint32_t maxTris, VkBuildAccelerationStructureFlagsKHR flags,
                               RtBuffer* store, RtBuffer* scratch,
                               VkAccelerationStructureKHR* as, VkDeviceAddress* address)
{
	VkAccelerationStructureGeometryKHR geom;
	VkAccelerationStructureBuildGeometryInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
	VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
	VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
	VkAccelerationStructureDeviceAddressInfoKHR ai = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };

	RtTriangleGeometry(&geom, 0, maxTris);
	info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	info.flags = flags;
	info.geometryCount = 1;
	info.pGeometries = &geom;
	vkGetAccelerationStructureBuildSizesKHR(rt.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &maxTris, &sizes);
	if (!RtCreateBuffer(store, sizes.accelerationStructureSize, s_rtStoreUsage, 0) ||
	    !RtCreateBuffer(scratch, sizes.buildScratchSize + rt.scratchAlign, s_rtScratchUsage, 0))
		return 0;
	ci.buffer = store->buffer;
	ci.size = sizes.accelerationStructureSize;
	ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	if (vkCreateAccelerationStructureKHR(rt.device, &ci, NULL, as) != VK_SUCCESS)
		return 0;
	ai.accelerationStructure = *as;
	*address = vkGetAccelerationStructureDeviceAddressKHR(rt.device, &ai);
	return 1;
}

static int RtCreateAccelerationStructures(void)
{
	VkAccelerationStructureGeometryKHR geom;
	VkAccelerationStructureBuildGeometryInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
	VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
	VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
	uint32_t maxInstances = 2;

	if (!RtCreateBottomLevel(RT_MAX_TRIS, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
	                         &rt.blasStore, &rt.blasScratch, &rt.blas, &rt.blasAddress))
		return 0;

	memset(&geom, 0, sizeof(geom));
	geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
	info.geometryCount = 1;
	info.pGeometries = &geom;
	vkGetAccelerationStructureBuildSizesKHR(rt.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &maxInstances, &sizes);
	if (!RtCreateBuffer(&rt.tlasStore, sizes.accelerationStructureSize, s_rtStoreUsage, 0) ||
	    !RtCreateBuffer(&rt.tlasScratch, sizes.buildScratchSize + rt.scratchAlign, s_rtScratchUsage, 0))
		return 0;
	ci.buffer = rt.tlasStore.buffer;
	ci.size = sizes.accelerationStructureSize;
	ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	return vkCreateAccelerationStructureKHR(rt.device, &ci, NULL, &rt.tlas) == VK_SUCCESS;
}

static int RtCreatePipeline(const uint32_t* code, size_t bytes, VkPipelineLayout layout, VkPipeline* out)
{
	VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	VkComputePipelineCreateInfo pi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
	VkShaderModule module;
	VkResult r;

	mi.codeSize = bytes;
	mi.pCode = code;
	if (vkCreateShaderModule(rt.device, &mi, NULL, &module) != VK_SUCCESS)
		return 0;
	pi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	pi.stage.module = module;
	pi.stage.pName = "main";
	pi.layout = layout;
	r = vkCreateComputePipelines(rt.device, VK_NULL_HANDLE, 1, &pi, NULL, out);
	vkDestroyShaderModule(rt.device, module, NULL);
	return r == VK_SUCCESS;
}

static int RtCreatePipelines(void)
{
	const VkDescriptorSetLayoutBinding traceBindings[] = {
		{ 0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
	};
	const VkDescriptorSetLayoutBinding blurBindings[] = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
	};
	const VkDescriptorSetLayoutBinding temporalBindings[] = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 10, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,         1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
	};
	const VkDescriptorSetLayoutBinding giBlurBindings[] = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
	};
	const VkDescriptorPoolSize poolSizes[] = {
		{ VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 },
		{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     33 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              18 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             2 },
	};
	VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 0 };
	VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	VkDescriptorSetLayout layouts[9];
	VkDescriptorSet sets[9];

	si.magFilter = VK_FILTER_NEAREST;
	si.minFilter = VK_FILTER_NEAREST;
	si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	if (vkCreateSampler(rt.device, &si, NULL, &rt.sampler) != VK_SUCCESS)
		return 0;
	si.magFilter = VK_FILTER_LINEAR;
	si.minFilter = VK_FILTER_LINEAR;
	if (vkCreateSampler(rt.device, &si, NULL, &rt.linearSampler) != VK_SUCCESS)
		return 0;

	li.bindingCount = 8;
	li.pBindings = traceBindings;
	if (vkCreateDescriptorSetLayout(rt.device, &li, NULL, &rt.traceLayout) != VK_SUCCESS)
		return 0;
	li.bindingCount = 4;
	li.pBindings = blurBindings;
	if (vkCreateDescriptorSetLayout(rt.device, &li, NULL, &rt.blurLayout) != VK_SUCCESS)
		return 0;
	li.bindingCount = 11;
	li.pBindings = temporalBindings;
	if (vkCreateDescriptorSetLayout(rt.device, &li, NULL, &rt.temporalLayout) != VK_SUCCESS)
		return 0;
	li.bindingCount = 4;
	li.pBindings = giBlurBindings;
	if (vkCreateDescriptorSetLayout(rt.device, &li, NULL, &rt.giBlurLayout) != VK_SUCCESS)
		return 0;

	pli.setLayoutCount = 1;
	pli.pushConstantRangeCount = 1;
	pli.pPushConstantRanges = &range;
	pli.pSetLayouts = &rt.traceLayout;
	range.size = sizeof(RtTracePush);
	{
		VkPhysicalDeviceProperties2 props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		vkGetPhysicalDeviceProperties2(rt.physical, &props);
		if (props.properties.limits.maxPushConstantsSize < sizeof(RtTracePush))
			return RtFail("the GPU takes %u bytes of shader constants, the tracer needs %u",
			              (unsigned)props.properties.limits.maxPushConstantsSize, (unsigned)sizeof(RtTracePush));
	}
	if (vkCreatePipelineLayout(rt.device, &pli, NULL, &rt.tracePipeLayout) != VK_SUCCESS)
		return 0;
	pli.pSetLayouts = &rt.blurLayout;
	range.size = sizeof(RtBlurPush);
	if (vkCreatePipelineLayout(rt.device, &pli, NULL, &rt.blurPipeLayout) != VK_SUCCESS)
		return 0;
	pli.pSetLayouts = &rt.temporalLayout;
	range.size = sizeof(RtTemporalPush);
	if (vkCreatePipelineLayout(rt.device, &pli, NULL, &rt.temporalPipeLayout) != VK_SUCCESS)
		return 0;
	pli.pSetLayouts = &rt.giBlurLayout;
	range.size = sizeof(RtGiBlurPush);
	if (vkCreatePipelineLayout(rt.device, &pli, NULL, &rt.giBlurPipeLayout) != VK_SUCCESS)
		return 0;

	if (!RtCreatePipeline(s_spv_rt_trace, sizeof(s_spv_rt_trace), rt.tracePipeLayout, &rt.tracePipe) ||
	    !RtCreatePipeline(s_spv_rt_blur, sizeof(s_spv_rt_blur), rt.blurPipeLayout, &rt.blurPipe) ||
	    !RtCreatePipeline(s_spv_rt_temporal, sizeof(s_spv_rt_temporal), rt.temporalPipeLayout, &rt.temporalPipe) ||
	    !RtCreatePipeline(s_spv_rt_giblur, sizeof(s_spv_rt_giblur), rt.giBlurPipeLayout, &rt.giBlurPipe))
		return 0;

	dpi.maxSets = 9;
	dpi.poolSizeCount = 4;
	dpi.pPoolSizes = poolSizes;
	if (vkCreateDescriptorPool(rt.device, &dpi, NULL, &rt.descPool) != VK_SUCCESS)
		return 0;
	layouts[0] = rt.traceLayout;
	layouts[1] = rt.blurLayout;
	layouts[2] = rt.blurLayout;
	layouts[3] = rt.blurLayout;
	layouts[4] = rt.temporalLayout;
	layouts[5] = rt.temporalLayout;
	layouts[6] = rt.giBlurLayout;
	layouts[7] = rt.giBlurLayout;
	layouts[8] = rt.giBlurLayout;
	dai.descriptorPool = rt.descPool;
	dai.descriptorSetCount = 9;
	dai.pSetLayouts = layouts;
	if (vkAllocateDescriptorSets(rt.device, &dai, sets) != VK_SUCCESS)
		return 0;
	rt.traceSet = sets[0];
	rt.blurSetH = sets[1];
	rt.blurSetV = sets[2];
	rt.blurSetHAcc = sets[3];
	rt.temporalSet[0] = sets[4];
	rt.temporalSet[1] = sets[5];
	rt.giBlurSetH[0] = sets[6];
	rt.giBlurSetH[1] = sets[7];
	rt.giBlurSetV = sets[8];
	return 1;
}

static void RtWriteImage(VkWriteDescriptorSet* w, VkDescriptorImageInfo* info, VkDescriptorSet set,
                         uint32_t binding, VkDescriptorType type, VkImageView view, VkImageLayout layout)
{
	memset(w, 0, sizeof(*w));
	info->sampler = rt.sampler;
	info->imageView = view;
	info->imageLayout = layout;
	w->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	w->dstSet = set;
	w->dstBinding = binding;
	w->descriptorCount = 1;
	w->descriptorType = type;
	w->pImageInfo = info;
}

static void RtUpdateDescriptors(void)
{
	VkWriteDescriptorSet w[13];
	VkDescriptorImageInfo ii[10];
	VkDescriptorBufferInfo bi, bw;
	VkWriteDescriptorSetAccelerationStructureKHR as = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
	const VkDescriptorType sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	const VkDescriptorType storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	const VkImageLayout ro = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	const VkImageLayout gen = VK_IMAGE_LAYOUT_GENERAL;

	memset(&w[0], 0, sizeof(w[0]));
	as.accelerationStructureCount = 1;
	as.pAccelerationStructures = &rt.tlas;
	w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	w[0].pNext = &as;
	w[0].dstSet = rt.traceSet;
	w[0].dstBinding = 0;
	w[0].descriptorCount = 1;
	w[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

	RtWriteImage(&w[1], &ii[0], rt.traceSet, 1, sampled, rt.gbuf.view, ro);
	RtWriteImage(&w[2], &ii[1], rt.traceSet, 2, storage, rt.raw.view, gen);

	memset(&w[3], 0, sizeof(w[3]));
	bi.buffer = rt.prims.buffer;
	bi.offset = 0;
	bi.range = VK_WHOLE_SIZE;
	w[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	w[3].dstSet = rt.traceSet;
	w[3].dstBinding = 3;
	w[3].descriptorCount = 1;
	w[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	w[3].pBufferInfo = &bi;

	RtWriteImage(&w[4], &ii[2], rt.traceSet, 4, sampled, rt.vram.view, ro);

	RtWriteImage(&w[5], &ii[3], rt.blurSetH, 0, sampled, rt.gbuf.view, ro);
	RtWriteImage(&w[6], &ii[4], rt.blurSetH, 1, sampled, rt.raw.view, gen);
	RtWriteImage(&w[7], &ii[5], rt.blurSetH, 2, storage, rt.tmp.view, gen);

	RtWriteImage(&w[8], &ii[6], rt.blurSetV, 0, sampled, rt.gbuf.view, ro);
	RtWriteImage(&w[9], &ii[7], rt.blurSetV, 1, sampled, rt.tmp.view, gen);
	RtWriteImage(&w[10], &ii[8], rt.blurSetV, 2, storage, rt.mask.view, gen);

	/* Until a world is handed over the binding still has to name a buffer. */
	memset(&w[11], 0, sizeof(w[11]));
	bw.buffer = rt.worldPrims.buffer ? rt.worldPrims.buffer : rt.prims.buffer;
	bw.offset = 0;
	bw.range = VK_WHOLE_SIZE;
	w[11].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	w[11].dstSet = rt.traceSet;
	w[11].dstBinding = 5;
	w[11].descriptorCount = 1;
	w[11].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	w[11].pBufferInfo = &bw;

	/* Likewise the atlas, until a replacement texture first needs it. */
	if (rt.atlas.view)
		RtWriteImage(&w[12], &ii[9], rt.traceSet, 6, sampled, rt.atlas.view, ro);
	else
		RtWriteImage(&w[12], &ii[9], rt.traceSet, 6, sampled, rt.raw.view, gen);
	ii[9].sampler = rt.linearSampler;

	vkUpdateDescriptorSets(rt.device, 13, w, 0, NULL);

	if (rt.acc.view)
	{
		VkWriteDescriptorSet t[48];
		VkDescriptorImageInfo ti[48];
		int n = 0;

		RtWriteImage(&t[n], &ti[n], rt.blurSetHAcc, 0, sampled, rt.gbuf.view, ro); n++;
		RtWriteImage(&t[n], &ti[n], rt.blurSetHAcc, 1, sampled, rt.acc.view, gen); n++;
		RtWriteImage(&t[n], &ti[n], rt.blurSetHAcc, 2, storage, rt.tmp.view, gen); n++;
		RtWriteImage(&t[n], &ti[n], rt.blurSetHAcc, 3, sampled, rt.frames.view, gen); n++;
		RtWriteImage(&t[n], &ti[n], rt.blurSetH, 3, sampled, rt.frames.view, gen); n++;
		RtWriteImage(&t[n], &ti[n], rt.blurSetV, 3, sampled, rt.frames.view, gen); n++;
		/* Set k reads history k and writes history 1-k. */
		for (int k = 0; k < 2; k++)
		{
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 0, sampled, rt.gbuf.view, ro); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 1, sampled, rt.raw.view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 2, sampled, rt.hist[k].view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 3, sampled, rt.pos[k].view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 4, storage, rt.hist[1 - k].view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 5, storage, rt.pos[1 - k].view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 6, storage, rt.acc.view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 7, storage, rt.frames.view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 8, sampled, rt.giRaw.view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 9, sampled, rt.giHist[k].view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.temporalSet[k], 10, storage, rt.giHist[1 - k].view, gen); n++;
			/* Set k blurs the history that blending set 1-k wrote: history k. */
			RtWriteImage(&t[n], &ti[n], rt.giBlurSetH[k], 0, sampled, rt.gbuf.view, ro); n++;
			RtWriteImage(&t[n], &ti[n], rt.giBlurSetH[k], 1, sampled, rt.giHist[k].view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.giBlurSetH[k], 2, storage, rt.giTmp.view, gen); n++;
			RtWriteImage(&t[n], &ti[n], rt.giBlurSetH[k], 3, sampled, rt.frames.view, gen); n++;
		}
		RtWriteImage(&t[n], &ti[n], rt.giBlurSetV, 0, sampled, rt.gbuf.view, ro); n++;
		RtWriteImage(&t[n], &ti[n], rt.giBlurSetV, 1, sampled, rt.giTmp.view, gen); n++;
		RtWriteImage(&t[n], &ti[n], rt.giBlurSetV, 2, storage, rt.gi.view, gen); n++;
		RtWriteImage(&t[n], &ti[n], rt.giBlurSetV, 3, sampled, rt.frames.view, gen); n++;
		RtWriteImage(&t[n], &ti[n], rt.traceSet, 7, storage, rt.giRaw.view, gen); n++;
		vkUpdateDescriptorSets(rt.device, (uint32_t)n, t, 0, NULL);
	}
}

int PsyX_RT_Init(void* (*glGetProc)(const char* name))
{
	VkCommandPoolCreateInfo cpi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	const VkBufferUsageFlags asInput = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

	LARGE_INTEGER t0, t1, tf;

	if (rt.state != 0)
		return rt.state > 0;

	QueryPerformanceCounter(&t0);
	if (!RtLoadGl(glGetProc) || !RtCreateDevice())
		return 0;

	cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cpi.queueFamilyIndex = rt.queueFamily;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	if (vkCreateCommandPool(rt.device, &cpi, NULL, &rt.pool) != VK_SUCCESS)
		return RtFail("command pool");
	cai.commandPool = rt.pool;
	if (vkAllocateCommandBuffers(rt.device, &cai, &rt.cmd) != VK_SUCCESS ||
	    vkCreateFence(rt.device, &fci, NULL, &rt.fence) != VK_SUCCESS)
		return RtFail("command buffer");

	if (!RtCreateSharedSemaphore(&rt.semGlReady, &rt.glSemReady) ||
	    !RtCreateSharedSemaphore(&rt.semVkDone, &rt.glSemDone))
		return RtFail("the OpenGL driver refused the shared semaphores");

	if (!RtCreateBuffer(&rt.verts, (VkDeviceSize)RT_MAX_TRIS * 36, asInput, 1) ||
	    !RtCreateBuffer(&rt.prims, (VkDeviceSize)RT_MAX_TRIS * sizeof(RtPrim), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 1) ||
	    !RtCreateBuffer(&rt.vramStaging, VRAM_WIDTH * VRAM_HEIGHT * 2, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1) ||
	    !RtCreateBuffer(&rt.instances, sizeof(VkAccelerationStructureInstanceKHR) * 2, asInput, 1))
		return RtFail("out of memory for the scene buffers");

	if (!RtCreateAccelerationStructures())
		return RtFail("out of GPU memory for the acceleration structures");

	if (!RtCreateImage(&rt.vram, VRAM_WIDTH, VRAM_HEIGHT, VK_FORMAT_R16_UINT,
	                   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0, 0))
		return RtFail("out of GPU memory for the VRAM copy");

	if (!RtCreatePipelines())
		return RtFail("the ray query shaders could not be built");

	rt.state = 1;
	snprintf(rt.status, sizeof(rt.status), "ready");
	/* Nearly all of it is the driver compiling the ray query shaders, which
	 * it does once per version of them and then keeps. */
	QueryPerformanceCounter(&t1);
	QueryPerformanceFrequency(&tf);
	eprintf("[RT] ready in %lld ms: KHR ray query beside OpenGL, %d triangles max\n",
	        (long long)((t1.QuadPart - t0.QuadPart) * 1000 / tf.QuadPart), (int)RT_MAX_TRIS);
	return 1;
}

int PsyX_RT_Probe(void* (*glGetProc)(const char* name))
{
	static int s_probed = -1;
	VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
	VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	int ok;

	if (rt.state != 0)
		return rt.state > 0;
	if (s_probed >= 0)
		return s_probed;
	s_probed = 0;

	/* Without the GL side the device is picked by its extensions alone: the
	 * player is on another renderer and would switch to native GL for it. */
	if (glGetProc && !RtLoadGl(glGetProc))
		return 0;
	if (rt.loader == NULL)
		rt.loader = LoadLibraryA("vulkan-1.dll");
	if (rt.loader == NULL)
	{
		eprintf("[RT] probe: Vulkan is not installed (vulkan-1.dll)\n");
		return 0;
	}
	vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)(void*)GetProcAddress(rt.loader, "vkGetInstanceProcAddr");
	if (vkGetInstanceProcAddr == NULL)
		return 0;
	vkCreateInstance = (PFN_vkCreateInstance)vkGetInstanceProcAddr(NULL, "vkCreateInstance");
	app.pApplicationName = "PsyCross RT";
	app.apiVersion = VK_API_VERSION_1_2;
	ici.pApplicationInfo = &app;
	if (vkCreateInstance == NULL || vkCreateInstance(&ici, NULL, &rt.instance) != VK_SUCCESS)
		return 0;

	ok = 1;
#define RT_LOAD(name) 	name = (PFN_##name)vkGetInstanceProcAddr(rt.instance, #name); 	if (name == NULL) ok = 0;
	RT_VK_INSTANCE_FUNCS(RT_LOAD)
#undef RT_LOAD
	/* RtPickDevice marks the tracer failed when no GPU qualifies, which is
	 * what starting it would conclude too. */
	if (ok)
		ok = RtPickDevice();
	if (vkDestroyInstance)
		vkDestroyInstance(rt.instance, NULL);
	rt.instance = VK_NULL_HANDLE;
	rt.physical = VK_NULL_HANDLE;
	s_probed = ok;
	eprintf("[RT] probe: %s\n", ok ? "this GPU traces rays" : rt.status);
	return ok;
}

const char* PsyX_RT_Status(void)
{
	return rt.state == 0 ? "not started" : rt.status;
}

int PsyX_RT_SetSize(int width, int height)
{
	const VkImageUsageFlags sharedUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
	                                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
	                                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	const VkImageUsageFlags privateUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;

	if (rt.state != 1 || width <= 0 || height <= 0)
		return 0;
	if (rt.width == width && rt.height == height)
		return 1;

	if (!RtWaitIdle())
		return 0;
	/* GL may still have queued draws that sample the old mask. */
	glFinish();
	RtDestroyImage(&rt.gbuf);
	RtDestroyImage(&rt.mask);
	RtDestroyImage(&rt.raw);
	RtDestroyImage(&rt.tmp);
	RtDestroyImage(&rt.acc);
	RtDestroyImage(&rt.frames);
	RtDestroyImage(&rt.giRaw);
	RtDestroyImage(&rt.giTmp);
	RtDestroyImage(&rt.gi);
	for (int k = 0; k < 2; k++)
	{
		RtDestroyImage(&rt.hist[k]);
		RtDestroyImage(&rt.pos[k]);
		RtDestroyImage(&rt.giHist[k]);
	}
	rt.histValid = 0;
	rt.width = rt.height = 0;

	if (!RtCreateImage(&rt.gbuf, width, height, VK_FORMAT_R32G32B32A32_SFLOAT, sharedUsage, 1, GL_RGBA32F) ||
	    !RtCreateImage(&rt.mask, width, height, VK_FORMAT_R8G8B8A8_UNORM, sharedUsage, 1, GL_RGBA8) ||
	    !RtCreateImage(&rt.raw, width, height, VK_FORMAT_R8G8B8A8_UNORM, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.tmp, width, height, VK_FORMAT_R8G8B8A8_UNORM, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.acc, width, height, VK_FORMAT_R8G8B8A8_UNORM, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.frames, width, height, VK_FORMAT_R16_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.giRaw, width, height, VK_FORMAT_R16G16B16A16_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.giTmp, width, height, VK_FORMAT_R16G16B16A16_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.giHist[0], width, height, VK_FORMAT_R16G16B16A16_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.giHist[1], width, height, VK_FORMAT_R16G16B16A16_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.gi, width, height, VK_FORMAT_R16G16B16A16_SFLOAT, sharedUsage, 1, GL_RGBA16F) ||
	    !RtCreateImage(&rt.hist[0], width, height, VK_FORMAT_R16G16B16A16_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.hist[1], width, height, VK_FORMAT_R16G16B16A16_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.pos[0], width, height, VK_FORMAT_R32G32B32A32_SFLOAT, privateUsage, 0, 0) ||
	    !RtCreateImage(&rt.pos[1], width, height, VK_FORMAT_R32G32B32A32_SFLOAT, privateUsage, 0, 0))
		return RtFail("the %dx%d shared targets could not be created", width, height);

	rt.width = width;
	rt.height = height;
	rt.privateLayoutsSet = 0;
	RtUpdateDescriptors();
	eprintf("[RT] targets: %dx%d\n", width, height);
	return 1;
}

unsigned PsyX_RT_AtlasTexture(void)
{
	const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
	                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
	                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

	if (rt.state != 1)
		return 0;
	if (rt.atlas.glTexture == 0)
	{
		if (!RtWaitIdle())
			return 0;
		if (!RtCreateImage(&rt.atlas, PSYX_RT_ATLAS_SIZE, PSYX_RT_ATLAS_SIZE, VK_FORMAT_R8G8B8A8_UNORM, usage, 1, GL_RGBA8))
		{
			RtDestroyImage(&rt.atlas);
			eprintf("[RT] no room for the texture atlas; replacement textures reflect untextured\n");
			return 0;
		}
		if (rt.width > 0)
			RtUpdateDescriptors();
		eprintf("[RT] texture atlas: %dx%d, %d cells\n", PSYX_RT_ATLAS_SIZE, PSYX_RT_ATLAS_SIZE,
		        (PSYX_RT_ATLAS_SIZE / PSYX_RT_ATLAS_CELL) * (PSYX_RT_ATLAS_SIZE / PSYX_RT_ATLAS_CELL));
	}
	return rt.atlas.glTexture;
}

unsigned PsyX_RT_GBufferTexture(void) { return rt.gbuf.glTexture; }
unsigned PsyX_RT_MaskTexture(void)    { return rt.mask.glTexture; }
unsigned PsyX_RT_GiTexture(void)      { return rt.gi.glTexture; }

/* The trace sends a second ray per mirrored pixel for additive prims only on
 * a frame that has any. */
static int s_glowTris = 0;

void PsyX_RT_BeginCasters(void)
{
	/* The previous trace reads the buffers the casters are written into. */
	if (rt.state == 1)
		RtWaitIdle();
	rt.numTris = 0;
	s_glowTris = 0;
}

int PsyX_RT_CasterCount(void)
{
	return rt.numTris;
}

int PsyX_RT_ViewUp(float up[3])
{
	const float* m = rt.worldToView;
	const float  len = sqrtf(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]);

	if (!(len > 1e-6f))
		return 0;
	up[0] = m[1] / len;
	up[1] = m[5] / len;
	up[2] = m[9] / len;
	return 1;
}

/* A triangle's face normal, 10 bits an axis, in the space its positions are in. */
static uint32_t RtPackNormal(const float* a, const float* b, const float* c)
{
	const float e0[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
	const float e1[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
	float n[3] = { e0[1] * e1[2] - e0[2] * e1[1], e0[2] * e1[0] - e0[0] * e1[2], e0[0] * e1[1] - e0[1] * e1[0] };
	const float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	uint32_t packed = 0;

	if (!(len > 1e-12f))
		return 512u | (512u << 10) | (1023u << 20);
	for (int i = 0; i < 3; i++)
		packed |= (uint32_t)((int)(n[i] / len * 511.0f + 512.5f) & 1023) << (i * 10);
	return packed;
}

void PsyX_RT_AddCaster(const float* p0, const float* p1, const float* p2,
                       const float* uv6, unsigned pageClut, unsigned flags, const unsigned* rgbFog3)
{
	float* v;
	RtPrim* p;

	if (rt.state != 1 || rt.numTris >= (int)RT_MAX_TRIS)
		return;
	v = (float*)rt.verts.mapped + rt.numTris * 9;
	memcpy(v, p0, 12);
	memcpy(v + 3, p1, 12);
	memcpy(v + 6, p2, 12);
	p = (RtPrim*)rt.prims.mapped + rt.numTris;
	memcpy(p->uv, uv6, sizeof(p->uv));
	p->pageClut = pageClut;
	p->flags = flags;
	memcpy(p->rgbFog, rgbFog3, sizeof(p->rgbFog));
	p->pad = RtPackNormal(p0, p1, p2);
	if (flags & PSYX_RT_PRIM_GLOW)
		s_glowTris++;
	rt.numTris++;
}

int PsyX_RT_SetWorld(const float* positions, const PsyXRtWorldPrim* prims, int count)
{
	if (rt.state != 1)
		return 0;
	if (count > RT_MAX_WORLD_TRIS)
		count = RT_MAX_WORLD_TRIS;
	if (!RtWaitIdle())
		return 0;

	if (count > 0 && rt.worldBlas == VK_NULL_HANDLE)
	{
		const VkBufferUsageFlags asInput = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

		if (!RtCreateBuffer(&rt.worldVerts, (VkDeviceSize)RT_MAX_WORLD_TRIS * 36, asInput, 1) ||
		    !RtCreateBuffer(&rt.worldPrims, (VkDeviceSize)RT_MAX_WORLD_TRIS * sizeof(RtPrim), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 1) ||
		    !RtCreateBottomLevel(RT_MAX_WORLD_TRIS, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
		                         &rt.worldStore, &rt.worldScratch, &rt.worldBlas, &rt.worldBlasAddress))
			return RtFail("out of GPU memory for the static world");
		if (rt.width > 0)
			RtUpdateDescriptors();
		eprintf("[RT] static world: room for %d triangles\n", (int)RT_MAX_WORLD_TRIS);
	}

	if (count > 0)
	{
		RtPrim* dst = (RtPrim*)rt.worldPrims.mapped;

		memcpy(rt.worldVerts.mapped, positions, (size_t)count * 36);
		for (int i = 0; i < count; i++)
		{
			memcpy(dst[i].uv, prims[i].uv, sizeof(dst[i].uv));
			dst[i].pageClut = prims[i].pageClut;
			dst[i].flags = prims[i].flags;
			memcpy(dst[i].rgbFog, prims[i].rgbFog, sizeof(dst[i].rgbFog));
			dst[i].pad = RtPackNormal(positions + i * 9, positions + i * 9 + 3, positions + i * 9 + 6);
		}
	}
	rt.worldTris = count;
	rt.worldDirty = 1;
	return 1;
}

void PsyX_RT_SetWorldToView(const float* m12)
{
	memcpy(rt.worldToView, m12, sizeof(rt.worldToView));
}

int PsyX_RT_WorldTriangles(void)
{
	return rt.worldTris;
}

void PsyX_RT_SetWorldAmbient(const float* rgb)
{
	memcpy(rt.worldAmbient, rgb, sizeof(rt.worldAmbient));
}

static void RtImageBarrier(VkImage image, VkImageLayout from, VkImageLayout to,
                           VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                           VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage)
{
	VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };

	b.srcAccessMask = srcAccess;
	b.dstAccessMask = dstAccess;
	b.oldLayout = from;
	b.newLayout = to;
	b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = image;
	b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	b.subresourceRange.levelCount = 1;
	b.subresourceRange.layerCount = 1;
	vkCmdPipelineBarrier(rt.cmd, srcStage, dstStage, 0, 0, NULL, 0, NULL, 1, &b);
}

static void RtMemoryBarrier(VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                            VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage)
{
	VkMemoryBarrier b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };

	b.srcAccessMask = srcAccess;
	b.dstAccessMask = dstAccess;
	vkCmdPipelineBarrier(rt.cmd, srcStage, dstStage, 0, 1, &b, 0, NULL, 0, NULL);
}

static VkDeviceAddress RtAlignUp(VkDeviceAddress a, uint32_t align)
{
	return align ? (a + align - 1) / align * align : a;
}

static void RtRecordBuild(void)
{
	VkAccelerationStructureGeometryKHR geom;
	VkAccelerationStructureBuildGeometryInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
	VkAccelerationStructureBuildRangeInfoKHR range = { 0 };
	const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
	const VkPipelineStageFlags asStage = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
	VkAccelerationStructureInstanceKHR inst[2];
	const int world = (rt.worldTris > 0 && rt.worldBlas != VK_NULL_HANDLE);

	RtTriangleGeometry(&geom, rt.verts.address, (uint32_t)rt.numTris);
	info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
	info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	info.dstAccelerationStructure = rt.blas;
	info.geometryCount = 1;
	info.pGeometries = &geom;
	info.scratchData.deviceAddress = RtAlignUp(rt.blasScratch.address, rt.scratchAlign);
	range.primitiveCount = (uint32_t)rt.numTris;
	vkCmdBuildAccelerationStructuresKHR(rt.cmd, 1, &info, &ranges);

	if (world && rt.worldDirty)
	{
		RtTriangleGeometry(&geom, rt.worldVerts.address, (uint32_t)rt.worldTris);
		info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
		info.dstAccelerationStructure = rt.worldBlas;
		info.scratchData.deviceAddress = RtAlignUp(rt.worldScratch.address, rt.scratchAlign);
		range.primitiveCount = (uint32_t)rt.worldTris;
		vkCmdBuildAccelerationStructuresKHR(rt.cmd, 1, &info, &ranges);
		rt.worldDirty = 0;
	}

	RtMemoryBarrier(VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
	                asStage, asStage);

	/* Mask 1 = this frame's triangles (view space as drawn), mask 2 = the
	 * static world, placed by the frame's world-to-view transform. Shadow
	 * rays use only the first: the world's own copy of a lit surface sits a
	 * rounding step away from the drawn one and would shadow it. */
	memset(inst, 0, sizeof(inst));
	inst[0].transform.matrix[0][0] = 1.0f;
	inst[0].transform.matrix[1][1] = 1.0f;
	inst[0].transform.matrix[2][2] = 1.0f;
	inst[0].mask = 1;
	inst[0].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
	inst[0].accelerationStructureReference = rt.blasAddress;
	if (world)
	{
		memcpy(inst[1].transform.matrix, rt.worldToView, sizeof(rt.worldToView));
		inst[1].mask = 2;
		inst[1].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
		inst[1].accelerationStructureReference = rt.worldBlasAddress;
	}
	memcpy(rt.instances.mapped, inst, sizeof(inst));

	memset(&geom, 0, sizeof(geom));
	geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	geom.geometry.instances.data.deviceAddress = rt.instances.address;
	info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
	info.dstAccelerationStructure = rt.tlas;
	info.scratchData.deviceAddress = RtAlignUp(rt.tlasScratch.address, rt.scratchAlign);
	range.primitiveCount = world ? 2 : 1;
	vkCmdBuildAccelerationStructuresKHR(rt.cmd, 1, &info, &ranges);

	RtMemoryBarrier(VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
	                asStage, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
}

int PsyX_RT_Trace(const PsyXRtParams* params, const unsigned short* vram)
{
	VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	VkBufferImageCopy copy;
	RtTracePush tp;
	RtBlurPush bp;
	const VkPipelineStageFlags compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
	const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
	const uint32_t gx = (uint32_t)(rt.width + 7) / 8, gy = (uint32_t)(rt.height + 7) / 8;
	const GLenum glLayouts[4] = { RT_GL_LAYOUT_SHADER_READ_ONLY, RT_GL_LAYOUT_SHADER_READ_ONLY, RT_GL_LAYOUT_SHADER_READ_ONLY,
	                              RT_GL_LAYOUT_SHADER_READ_ONLY };
	GLuint glGive[2], glTake[4];
	const int atlas = (rt.atlas.glTexture != 0);

	LARGE_INTEGER t0, t1, t2, t3, t4, tf;
	static int s_slowLogs = 0;

	if (rt.state != 1 || rt.width == 0 || rt.numTris <= 0)
		return 0;
	/* Bounce light is one or two rays a pixel: unusable unblended. */
	const int gi = params->gi && params->flashlightOn;
	const int blend = (params->denoise || gi) && params->projValid;

	QueryPerformanceCounter(&t0);
	if (!RtWaitIdle())
		return 0;
	QueryPerformanceCounter(&t1);
	memcpy(rt.vramStaging.mapped, vram, VRAM_WIDTH * VRAM_HEIGHT * 2);

	vkResetCommandBuffer(rt.cmd, 0);
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(rt.cmd, &bi);

	RtImageBarrier(rt.vram.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
	               0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
	memset(&copy, 0, sizeof(copy));
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 1;
	copy.imageExtent.width = VRAM_WIDTH;
	copy.imageExtent.height = VRAM_HEIGHT;
	copy.imageExtent.depth = 1;
	vkCmdCopyBufferToImage(rt.cmd, rt.vramStaging.buffer, rt.vram.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
	RtImageBarrier(rt.vram.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
	               VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, compute);

	if (!rt.privateLayoutsSet)
	{
		RtImageBarrier(rt.raw.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		RtImageBarrier(rt.tmp.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		RtImageBarrier(rt.acc.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		RtImageBarrier(rt.frames.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		RtImageBarrier(rt.giRaw.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		RtImageBarrier(rt.giTmp.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		RtImageBarrier(rt.giHist[0].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		RtImageBarrier(rt.giHist[1].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		for (int k = 0; k < 2; k++)
		{
			RtImageBarrier(rt.hist[k].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
			               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
			RtImageBarrier(rt.pos[k].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
			               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
		}
		rt.histValid = 0;
		rt.privateLayoutsSet = 1;
	}
	/* Fully rewritten below, so whatever GL left in it is dropped. */
	RtImageBarrier(rt.mask.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
	               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
	if (gi)
		RtImageBarrier(rt.gi.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
		               0, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);

	RtRecordBuild();

	memset(&tp, 0, sizeof(tp));
	memcpy(tp.lightPos, params->lightPos, 12);
	tp.lightPos[3] = params->lensRadius;
	memcpy(tp.conePos, params->conePos, 12);
	tp.conePos[3] = params->outerCos;
	memcpy(tp.coneDir, params->coneDir, 12);
	tp.coneDir[3] = params->range;
	tp.size[0] = rt.width;
	tp.size[1] = rt.height;
	tp.spp = params->spp;
	tp.frame = rt.frame++;
	tp.bias = params->bias;
	tp.biasRel = params->biasRel;
	tp.lightNear = params->lightNear;
	tp.innerCos = params->innerCos;
	memcpy(tp.flColor, params->flColor, 12);
	tp.flColor[3] = params->classicStyle ? 1.0f : 0.0f;
	memcpy(tp.fogColor, params->fogColor, 12);
	tp.fogColor[3] = params->fogStrength;
	tp.flags[0] = (params->shadows ? 1 : 0) | (params->reflections ? 2 : 0) | (params->flashlightOn ? 4 : 0) | (params->pointLight ? 8 : 0) | (params->lampOn ? 16 : 0) |
	              ((params->reflections && s_glowTris > 0) ? 32 : 0) |
	              (blend ? 64 : 0) | (gi ? 128 : 0);
	tp.flags[1] = (int32_t)params->reflectReach;
	tp.ao[0] = (float)params->aoSamples;
	tp.ao[1] = params->aoRadius;
	tp.ao[2] = gi ? (float)params->giSamples : 0.0f;
	tp.ao[3] = params->giReach;
	tp.gi[0] = params->giStrength;
	/* Water ripples by the world position of each point of it, so the
	 * waves stay on the water as the camera moves: the inverse of the
	 * world's view transform. Without one (no world sent) it stays flat. */
	{
		const float* m = rt.worldToView;
		const double det = (double)m[0] * (m[5] * m[10] - m[6] * m[9]) - (double)m[1] * (m[4] * m[10] - m[6] * m[8]) +
		                   (double)m[2] * (m[4] * m[9] - m[5] * m[8]);
		if (params->waveClut != 0 && fabs(det) > 1e-9)
		{
			double inv[9];
			inv[0] = (m[5] * m[10] - m[6] * m[9]) / det;
			inv[1] = (m[2] * m[9] - m[1] * m[10]) / det;
			inv[2] = (m[1] * m[6] - m[2] * m[5]) / det;
			inv[3] = (m[6] * m[8] - m[4] * m[10]) / det;
			inv[4] = (m[0] * m[10] - m[2] * m[8]) / det;
			inv[5] = (m[2] * m[4] - m[0] * m[6]) / det;
			inv[6] = (m[4] * m[9] - m[5] * m[8]) / det;
			inv[7] = (m[1] * m[8] - m[0] * m[9]) / det;
			inv[8] = (m[0] * m[5] - m[1] * m[4]) / det;
			for (int r = 0; r < 3; r++)
			{
				for (int c = 0; c < 3; c++)
					tp.viewToWorld[r * 4 + c] = (float)inv[r * 3 + c];
				tp.viewToWorld[r * 4 + 3] = (float)-(inv[r * 3 + 0] * m[3] + inv[r * 3 + 1] * m[7] + inv[r * 3 + 2] * m[11]);
			}
			tp.flags[3] = params->waveClut;
		}
	}
	{
		uint32_t packed = 0;
		for (int i = 0; i < 3; i++)
		{
			float c = rt.worldAmbient[i] < 0.0f ? 0.0f : (rt.worldAmbient[i] > 1.0f ? 1.0f : rt.worldAmbient[i]);
			packed |= (uint32_t)(c * 255.0f + 0.5f) << (i * 8);
		}
		tp.flags[2] = (int32_t)packed;
	}
	vkCmdBindPipeline(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.tracePipe);
	vkCmdBindDescriptorSets(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.tracePipeLayout, 0, 1, &rt.traceSet, 0, NULL);
	vkCmdPushConstants(rt.cmd, rt.tracePipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(tp), &tp);
	vkCmdDispatch(rt.cmd, gx, gy, 1);

	RtMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, compute, compute);

	if (blend)
	{
		RtTemporalPush mp;
		const float* c = rt.worldToView;
		const float* pv = rt.prevWorldToView;
		const double det = (double)c[0] * (c[5] * c[10] - c[6] * c[9]) - (double)c[1] * (c[4] * c[10] - c[6] * c[8]) +
		                   (double)c[2] * (c[4] * c[9] - c[5] * c[8]);

		memset(&mp, 0, sizeof(mp));
		mp.size[0] = rt.width;
		mp.size[1] = rt.height;
		mp.maxFrames = 12;
		memcpy(mp.prevProj, rt.prevProj, sizeof(mp.prevProj));
		/* This frame's view to the last one's: back to the world through this
		 * frame's camera, then out through the last frame's. Without a world
		 * placed yet the camera is taken as still. */
		if (fabs(det) > 1e-9)
		{
			double inv[12];
			inv[0] = (c[5] * c[10] - c[6] * c[9]) / det;
			inv[1] = (c[2] * c[9] - c[1] * c[10]) / det;
			inv[2] = (c[1] * c[6] - c[2] * c[5]) / det;
			inv[4] = (c[6] * c[8] - c[4] * c[10]) / det;
			inv[5] = (c[0] * c[10] - c[2] * c[8]) / det;
			inv[6] = (c[2] * c[4] - c[0] * c[6]) / det;
			inv[8] = (c[4] * c[9] - c[5] * c[8]) / det;
			inv[9] = (c[1] * c[8] - c[0] * c[9]) / det;
			inv[10] = (c[0] * c[5] - c[1] * c[4]) / det;
			for (int r = 0; r < 3; r++)
				inv[r * 4 + 3] = -(inv[r * 4 + 0] * c[3] + inv[r * 4 + 1] * c[7] + inv[r * 4 + 2] * c[11]);
			for (int r = 0; r < 3; r++)
			{
				for (int k = 0; k < 4; k++)
				{
					double v = pv[r * 4 + 0] * inv[0 * 4 + k] + pv[r * 4 + 1] * inv[1 * 4 + k] + pv[r * 4 + 2] * inv[2 * 4 + k];
					if (k == 3)
						v += pv[r * 4 + 3];
					mp.toPrev[r * 4 + k] = (float)v;
				}
			}
		}
		else
		{
			mp.toPrev[0] = mp.toPrev[5] = mp.toPrev[10] = 1.0f;
		}
		mp.historyValid = rt.histValid;
		mp.gi = gi;
		/* Bounce history from a frame without bounce light is not history. */
		if (gi && !rt.giInUse)
			mp.historyValid = 0;
		vkCmdBindPipeline(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.temporalPipe);
		vkCmdBindDescriptorSets(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.temporalPipeLayout, 0, 1,
		                        &rt.temporalSet[rt.histParity], 0, NULL);
		vkCmdPushConstants(rt.cmd, rt.temporalPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(mp), &mp);
		vkCmdDispatch(rt.cmd, gx, gy, 1);
		RtMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, compute, compute);

		if (gi)
		{
			/* Blending set p wrote bounce history 1-p; blur set 1-p reads it. */
			RtGiBlurPush gp;
			const int fresh = 1 - rt.histParity;

			gp.size[0] = rt.width;
			gp.size[1] = rt.height;
			gp.dir[0] = 1;
			gp.dir[1] = 0;
			gp.radius = (rt.height + 90) / 180;
			gp.useFrames = 1;
			vkCmdBindPipeline(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.giBlurPipe);
			vkCmdBindDescriptorSets(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.giBlurPipeLayout, 0, 1,
			                        &rt.giBlurSetH[fresh], 0, NULL);
			vkCmdPushConstants(rt.cmd, rt.giBlurPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(gp), &gp);
			vkCmdDispatch(rt.cmd, gx, gy, 1);
			RtMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, compute, compute);
			gp.dir[0] = 0;
			gp.dir[1] = 1;
			vkCmdBindDescriptorSets(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.giBlurPipeLayout, 0, 1,
			                        &rt.giBlurSetV, 0, NULL);
			vkCmdPushConstants(rt.cmd, rt.giBlurPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(gp), &gp);
			vkCmdDispatch(rt.cmd, gx, gy, 1);
			RtImageBarrier(rt.gi.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			               VK_ACCESS_SHADER_WRITE_BIT, 0, compute, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
		}
		rt.giInUse = gi;
		rt.histParity ^= 1;
		rt.histValid = 1;
		memcpy(rt.prevProj, params->proj, sizeof(rt.prevProj));
		/* An all-zero transform (no world yet) is the still camera above. */
		if (fabs(det) > 1e-9)
			memcpy(rt.prevWorldToView, rt.worldToView, sizeof(rt.prevWorldToView));
		else
		{
			memset(rt.prevWorldToView, 0, sizeof(rt.prevWorldToView));
			rt.prevWorldToView[0] = rt.prevWorldToView[5] = rt.prevWorldToView[10] = 1.0f;
		}
	}
	else
	{
		rt.histValid = 0;
		rt.giInUse = 0;
	}

	bp.size[0] = rt.width;
	bp.size[1] = rt.height;
	bp.dir[0] = 1;
	bp.dir[1] = 0;
	bp.radius = params->shadows ? params->blurRadius : 0;
	/* A fixed fraction of the picture, so a rough surface looks the same at
	 * any render size. */
	bp.roughStep = params->reflections ? ((rt.height + 180) / 360) : 0;
	/* Few rays a pixel leave grain; this is what takes it out. */
	bp.aoRadius = (params->aoSamples > 0) ? 4 : 0;
	bp.useFrames = blend;
	vkCmdBindPipeline(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.blurPipe);
	vkCmdBindDescriptorSets(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.blurPipeLayout, 0, 1,
	                        blend ? &rt.blurSetHAcc : &rt.blurSetH, 0, NULL);
	vkCmdPushConstants(rt.cmd, rt.blurPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(bp), &bp);
	vkCmdDispatch(rt.cmd, gx, gy, 1);

	RtMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, compute, compute);

	bp.dir[0] = 0;
	bp.dir[1] = 1;
	vkCmdBindDescriptorSets(rt.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rt.blurPipeLayout, 0, 1, &rt.blurSetV, 0, NULL);
	vkCmdPushConstants(rt.cmd, rt.blurPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(bp), &bp);
	vkCmdDispatch(rt.cmd, gx, gy, 1);

	RtImageBarrier(rt.mask.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
	               VK_ACCESS_SHADER_WRITE_BIT, 0, compute, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);

	if (vkEndCommandBuffer(rt.cmd) != VK_SUCCESS)
		return RtFail("command recording failed");

	/* GL hands the G-buffer over once its draws have landed; Vulkan hands both
	 * images back when the mask is written. Neither side blocks the CPU. */
	glGive[0] = rt.gbuf.glTexture;
	glGive[1] = rt.atlas.glTexture;
	glTake[0] = rt.gbuf.glTexture;
	glTake[1] = rt.mask.glTexture;
	glTake[2] = rt.atlas.glTexture;
	glTake[atlas ? 3 : 2] = rt.gi.glTexture;
	QueryPerformanceCounter(&t2);
	rtglSignalSemaphore(rt.glSemReady, 0, NULL, atlas ? 2 : 1, glGive, glLayouts);
	glFlush();
	QueryPerformanceCounter(&t3);

	si.waitSemaphoreCount = 1;
	si.pWaitSemaphores = &rt.semGlReady;
	si.pWaitDstStageMask = &waitStage;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &rt.cmd;
	si.signalSemaphoreCount = 1;
	si.pSignalSemaphores = &rt.semVkDone;
	if (vkQueueSubmit(rt.queue, 1, &si, rt.fence) != VK_SUCCESS)
		return RtFail("the trace could not be submitted");
	rt.fencePending = 1;

	rtglWaitSemaphore(rt.glSemDone, 0, NULL, (atlas ? 3 : 2) + (gi ? 1 : 0), glTake, glLayouts);
	QueryPerformanceCounter(&t4);
	QueryPerformanceFrequency(&tf);
	if (s_slowLogs < 30 && (t4.QuadPart - t0.QuadPart) * 1000 / tf.QuadPart >= 20)
	{
		s_slowLogs++;
		eprintf("[RT] slow trace call: wait-prev=%lldms record=%lldms gl-signal=%lldms submit+gl-wait=%lldms tris=%d\n",
		        (long long)((t1.QuadPart - t0.QuadPart) * 1000 / tf.QuadPart),
		        (long long)((t2.QuadPart - t1.QuadPart) * 1000 / tf.QuadPart),
		        (long long)((t3.QuadPart - t2.QuadPart) * 1000 / tf.QuadPart),
		        (long long)((t4.QuadPart - t3.QuadPart) * 1000 / tf.QuadPart), rt.numTris);
	}
	return 1;
}

void PsyX_RT_Shutdown(void)
{
	if (rt.device)
	{
		vkDeviceWaitIdle(rt.device);
		RtDestroyImage(&rt.gbuf);
		RtDestroyImage(&rt.mask);
		RtDestroyImage(&rt.raw);
		RtDestroyImage(&rt.tmp);
		RtDestroyImage(&rt.acc);
		RtDestroyImage(&rt.frames);
		RtDestroyImage(&rt.giRaw);
		RtDestroyImage(&rt.giTmp);
		RtDestroyImage(&rt.gi);
		for (int k = 0; k < 2; k++)
		{
			RtDestroyImage(&rt.hist[k]);
			RtDestroyImage(&rt.pos[k]);
			RtDestroyImage(&rt.giHist[k]);
		}
		RtDestroyImage(&rt.vram);
		RtDestroyImage(&rt.atlas);
		if (rt.glSemReady) rtglDeleteSemaphores(1, &rt.glSemReady);
		if (rt.glSemDone)  rtglDeleteSemaphores(1, &rt.glSemDone);
		if (rt.tracePipe) vkDestroyPipeline(rt.device, rt.tracePipe, NULL);
		if (rt.blurPipe)  vkDestroyPipeline(rt.device, rt.blurPipe, NULL);
		if (rt.temporalPipe) vkDestroyPipeline(rt.device, rt.temporalPipe, NULL);
		if (rt.giBlurPipe) vkDestroyPipeline(rt.device, rt.giBlurPipe, NULL);
		if (rt.giBlurPipeLayout) vkDestroyPipelineLayout(rt.device, rt.giBlurPipeLayout, NULL);
		if (rt.giBlurLayout) vkDestroyDescriptorSetLayout(rt.device, rt.giBlurLayout, NULL);
		if (rt.temporalPipeLayout) vkDestroyPipelineLayout(rt.device, rt.temporalPipeLayout, NULL);
		if (rt.temporalLayout) vkDestroyDescriptorSetLayout(rt.device, rt.temporalLayout, NULL);
		if (rt.tracePipeLayout) vkDestroyPipelineLayout(rt.device, rt.tracePipeLayout, NULL);
		if (rt.blurPipeLayout)  vkDestroyPipelineLayout(rt.device, rt.blurPipeLayout, NULL);
		if (rt.traceLayout) vkDestroyDescriptorSetLayout(rt.device, rt.traceLayout, NULL);
		if (rt.blurLayout)  vkDestroyDescriptorSetLayout(rt.device, rt.blurLayout, NULL);
		if (rt.descPool) vkDestroyDescriptorPool(rt.device, rt.descPool, NULL);
		if (rt.sampler)  vkDestroySampler(rt.device, rt.sampler, NULL);
		if (rt.linearSampler) vkDestroySampler(rt.device, rt.linearSampler, NULL);
		if (rt.tlas) vkDestroyAccelerationStructureKHR(rt.device, rt.tlas, NULL);
		if (rt.blas) vkDestroyAccelerationStructureKHR(rt.device, rt.blas, NULL);
		if (rt.worldBlas) vkDestroyAccelerationStructureKHR(rt.device, rt.worldBlas, NULL);
		RtDestroyBuffer(&rt.worldVerts);
		RtDestroyBuffer(&rt.worldPrims);
		RtDestroyBuffer(&rt.worldStore);
		RtDestroyBuffer(&rt.worldScratch);
		RtDestroyBuffer(&rt.verts);
		RtDestroyBuffer(&rt.prims);
		RtDestroyBuffer(&rt.vramStaging);
		RtDestroyBuffer(&rt.instances);
		RtDestroyBuffer(&rt.blasStore);
		RtDestroyBuffer(&rt.blasScratch);
		RtDestroyBuffer(&rt.tlasStore);
		RtDestroyBuffer(&rt.tlasScratch);
		if (rt.semGlReady) vkDestroySemaphore(rt.device, rt.semGlReady, NULL);
		if (rt.semVkDone)  vkDestroySemaphore(rt.device, rt.semVkDone, NULL);
		if (rt.fence) vkDestroyFence(rt.device, rt.fence, NULL);
		if (rt.pool)  vkDestroyCommandPool(rt.device, rt.pool, NULL);
		vkDestroyDevice(rt.device, NULL);
	}
	if (rt.instance)
		vkDestroyInstance(rt.instance, NULL);
	if (rt.loader)
		FreeLibrary(rt.loader);
	memset(&rt, 0, sizeof(rt));
}

#else  /* !PSYX_RT_ENABLED */

int         PsyX_RT_Init(void* (*glGetProc)(const char* name)) { (void)glGetProc; return 0; }
const char* PsyX_RT_Status(void) { return "not built into this version"; }
void        PsyX_RT_Shutdown(void) {}
int         PsyX_RT_Probe(void* (*glGetProc)(const char* name)) { (void)glGetProc; return 0; }
int         PsyX_RT_SetSize(int width, int height) { (void)width; (void)height; return 0; }
unsigned    PsyX_RT_GBufferTexture(void) { return 0; }
unsigned    PsyX_RT_MaskTexture(void) { return 0; }
unsigned    PsyX_RT_GiTexture(void) { return 0; }
unsigned    PsyX_RT_AtlasTexture(void) { return 0; }
void        PsyX_RT_BeginCasters(void) {}
int         PsyX_RT_CasterCount(void) { return 0; }
int         PsyX_RT_ViewUp(float up[3]) { (void)up; return 0; }
void        PsyX_RT_AddCaster(const float* p0, const float* p1, const float* p2,
                              const float* uv6, unsigned pageClut, unsigned flags, const unsigned* rgbFog3)
{ (void)p0; (void)p1; (void)p2; (void)uv6; (void)pageClut; (void)flags; (void)rgbFog3; }
int         PsyX_RT_SetWorld(const float* positions, const PsyXRtWorldPrim* prims, int count) { (void)positions; (void)prims; (void)count; return 0; }
void        PsyX_RT_SetWorldToView(const float* m12) { (void)m12; }
int         PsyX_RT_WorldTriangles(void) { return 0; }
void        PsyX_RT_SetWorldAmbient(const float* rgb) { (void)rgb; }
int         PsyX_RT_Trace(const PsyXRtParams* params, const unsigned short* vram) { (void)params; (void)vram; return 0; }

#endif
