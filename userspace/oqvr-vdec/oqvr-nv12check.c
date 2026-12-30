// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-nv12check: are the colours of a decoded picture still right when the GPU reads it?
 *
 *   oqvr-nv12check [-d DEV] [-n PICTURE] FILE.h265
 *   oqvr-nv12check --selftest
 *
 * The decoder writes one picture twice: plain (NV12, or P010 for a 10-bit stream), read by the CPU (the reference), and
 * compressed (QC08C, or QC10C) into images the GPU driver allocated. The GPU then copies both planes out of its image, and samples every pixel through
 * the sampler conversions a video player uses. Each result is compared with the reference, pixel by pixel. See README.md.
 *
 * Opens the decoder's video node and the GPU (a transfer and three compute dispatches).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <linux/videodev2.h>
#include <vulkan/vulkan.h>

static const uint32_t shader_code[] =
#include "oqvr-nv12check.spv.h"
	;

#ifndef V4L2_PIX_FMT_QC08C
#define V4L2_PIX_FMT_QC08C v4l2_fourcc('Q', '0', '8', 'C')
#endif
#ifndef V4L2_PIX_FMT_QC10C
#define V4L2_PIX_FMT_QC10C v4l2_fourcc('Q', '1', '0', 'C')
#endif
#define MOD_QCOM_COMPRESSED ((5ull << 56) | 1)
#define FMT8 VK_FORMAT_G8_B8R8_2PLANE_420_UNORM
#define FMT10 VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16
#define OUT_T V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE
#define CAP_T V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE
#define NOUT 8
#define NCAP 32
#define DECODE_S 10
#define ALIGN(x, a) (((x) + (a) - 1) / (a) * (a))

/* A picture in the CPU's memory: luma w x h, then Cb and Cr in turn, w x h/2, no padding; values of 0 to VALUE_MAX. */
struct picture {
	uint32_t w, h;
	uint16_t *px;
};

/* The stream's depth, 8 or 10. In memory a 10-bit sample is the upper bits of 16. */
static uint32_t bits = 8;
#define VALUE_MAX ((1 << bits) - 1)
#define SAMPLE_BYTES (bits / 8 + (bits > 8))
#define FMT (bits > 8 ? FMT10 : FMT8)

static uint16_t sample_get(const uint8_t *p, size_t i)
{
	return bits > 8 ? (uint16_t)((p[2 * i] | p[2 * i + 1] << 8) >> (16 - bits)) : p[i];
}

/* An image the GPU reads and, for a decoded one, the decoder writes. */
struct image {
	VkImage image;
	VkDeviceMemory memory;
	int fd;
};

#define DIE(...) do { printf("nv12check: " __VA_ARGS__); printf("\n"); exit(2); } while (0)
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) DIE("%.40s: VkResult %d", #call, r_); } while (0)

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

/* ---------------------------------------------------------------- the GPU */

static VkPhysicalDevice phys;
static VkDevice dev;
static VkQueue queue;
static VkCommandPool pool;
static VkPhysicalDeviceMemoryProperties mem_props;

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want)
{
	for (uint32_t i = 0; i < mem_props.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (mem_props.memoryTypes[i].propertyFlags & want) == want)
			return i;
	DIE("no memory type 0x%x with 0x%x", bits, want);
}

static void gpu_open(int decoded)
{
	const char *ext[] = { VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
			      VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME };
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	float prio = 0.5f;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
					.pQueuePriorities = &prio };
	VkPhysicalDeviceVulkan11Features f11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
						 .samplerYcbcrConversion = VK_TRUE };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f11,
				   .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
				   .enabledExtensionCount = decoded ? 4 : 0, .ppEnabledExtensionNames = ext };
	VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkPhysicalDeviceProperties props;
	VkInstance inst;
	uint32_t n = 1;

	VK(vkCreateInstance(&ici, NULL, &inst));
	if (vkEnumeratePhysicalDevices(inst, &n, &phys) < 0 || n == 0)
		DIE("no Vulkan device");
	vkGetPhysicalDeviceProperties(phys, &props);
	vkGetPhysicalDeviceMemoryProperties(phys, &mem_props);
	printf("nv12check: GPU %s\n", props.deviceName);
	VK(vkCreateDevice(phys, &dci, NULL, &dev));	/* queue family 0: graphics, compute and copies on every driver used */
	vkGetDeviceQueue(dev, 0, 0, &queue);
	VK(vkCreateCommandPool(dev, &pci, NULL, &pool));
}

struct buffer {
	VkBuffer buffer;
	uint8_t *map;
};

static struct buffer buffer_new(VkDeviceSize size)
{
	VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
				  .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
					   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
	VkMemoryRequirements rq;
	VkDeviceMemory mem;
	struct buffer b;
	void *map;

	VK(vkCreateBuffer(dev, &ci, NULL, &b.buffer));
	vkGetBufferMemoryRequirements(dev, b.buffer, &rq);
	VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size,
				    .memoryTypeIndex = memory_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
								   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
	VK(vkAllocateMemory(dev, &ai, NULL, &mem));
	VK(vkBindBufferMemory(dev, b.buffer, mem, 0));
	VK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &map));
	b.map = map;
	return b;
}

static VkCommandBuffer cmd_begin(void)
{
	VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
					   .commandBufferCount = 1 };
	VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	VkCommandBuffer cmd;

	VK(vkAllocateCommandBuffers(dev, &ai, &cmd));
	VK(vkBeginCommandBuffer(cmd, &bi));
	return cmd;
}

static void cmd_run(VkCommandBuffer cmd)
{
	VkMemoryBarrier host = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
				 .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };

	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
	VK(vkEndCommandBuffer(cmd));
	VK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	VK(vkQueueWaitIdle(queue));
}

static void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, uint32_t from_queue)
{
	VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
				   .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
				   .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
				   .oldLayout = from, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
				   .srcQueueFamilyIndex = from_queue,
				   .dstQueueFamilyIndex = from_queue == VK_QUEUE_FAMILY_IGNORED ? from_queue : 0,
				   .image = image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };

	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL,
			     1, &b);
}

/* The two copies of a picture's planes between an image and a buffer. */
static void plane_regions(uint32_t w, uint32_t h, VkBufferImageCopy r[2])
{
	memset(r, 0, 2 * sizeof(*r));
	r[0].imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 };
	r[0].imageExtent = (VkExtent3D){ w, h, 1 };
	r[1].bufferOffset = (VkDeviceSize)w * h * SAMPLE_BYTES;
	r[1].imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 };
	r[1].imageExtent = (VkExtent3D){ w / 2, h / 2, 1 };
}

/* decoded: compressed, laid out as the decoder writes it, in memory exported as a DMA-buf. Otherwise the driver's own. */
static struct image image_new(uint32_t w, uint32_t h, uint32_t stride, uint32_t decoder_size, int decoded)
{
	/* the decoder's layout: each plane's metadata (64-byte aligned lines, 16 rows) and pixels, every one 4 KiB aligned;
	 * a compressed tile of luma is 32 x 8 pixels, with 10 bits 48 x 4 */
	uint32_t tw = bits > 8 ? 48 : 32, th = bits > 8 ? 4 : 8;
	uint32_t y_meta = ALIGN(ALIGN(ALIGN(w, tw) / tw, 64) * ALIGN(ALIGN(h, th) / th, 16), 4096);
	uint32_t y = ALIGN(stride * ALIGN(h, bits > 8 ? 16 : 32), 4096);
	VkSubresourceLayout planes[2] = { { .offset = 0, .rowPitch = stride }, { .offset = y_meta + y, .rowPitch = stride } };
	VkImageDrmFormatModifierExplicitCreateInfoEXT mod = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
		.drmFormatModifier = MOD_QCOM_COMPRESSED, .drmFormatModifierPlaneCount = 2, .pPlaneLayouts = planes };
	VkExternalMemoryImageCreateInfo ext = { .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, .pNext = &mod,
						.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
	VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = decoded ? &ext : NULL,
				 .imageType = VK_IMAGE_TYPE_2D, .format = FMT, .extent = { w, h, 1 }, .mipLevels = 1,
				 .arrayLayers = 1, .samples = 1,
				 .tiling = decoded ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_OPTIMAL,
				 .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
					  (decoded ? 0 : VK_IMAGE_USAGE_TRANSFER_DST_BIT) };
	struct image im = { .fd = -1 };
	VkMemoryRequirements rq;

	VkResult made = vkCreateImage(dev, &ci, NULL, &im.image);
	if (made == VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT)
		DIE("the GPU driver refuses the decoder's layout: line %u, second plane at %u", stride, y_meta + y);
	VK(made);
	vkGetImageMemoryRequirements(dev, im.image, &rq);
	VkMemoryDedicatedAllocateInfo ded = { .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = im.image };
	VkExportMemoryAllocateInfo exp = { .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, .pNext = &ded,
					   .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
	VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = decoded ? &exp : NULL,
				    .allocationSize = rq.size, .memoryTypeIndex = memory_type(rq.memoryTypeBits, 0) };
	VK(vkAllocateMemory(dev, &ai, NULL, &im.memory));
	VK(vkBindImageMemory(dev, im.image, im.memory, 0));
	if (decoded) {
		VkMemoryGetFdInfoKHR gi = { .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, .memory = im.memory,
					    .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
		PFN_vkGetMemoryFdKHR get_fd = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(dev, "vkGetMemoryFdKHR");

		if (rq.size < decoder_size)
			DIE("the GPU's image has %llu bytes, the decoder writes %u", (unsigned long long)rq.size, decoder_size);
		if (!get_fd)
			DIE("no vkGetMemoryFdKHR");
		VK(get_fd(dev, &gi, &im.fd));
	}
	return im;
}

/* Every pixel through a conversion of this format and model (full range, chroma between the pixels, linear). */
static void sample(VkImage image, uint32_t w, uint32_t h, VkFormat conv_format, VkSamplerYcbcrModelConversion model,
		   struct buffer out)
{
	VkSamplerYcbcrConversionCreateInfo yi = { .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO,
		.format = conv_format, .ycbcrModel = model, .ycbcrRange = VK_SAMPLER_YCBCR_RANGE_ITU_FULL,
		.xChromaOffset = VK_CHROMA_LOCATION_MIDPOINT, .yChromaOffset = VK_CHROMA_LOCATION_MIDPOINT,
		.chromaFilter = VK_FILTER_LINEAR };
	VkSamplerYcbcrConversionInfo ci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO };
	VkSamplerCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .pNext = &ci, .magFilter = VK_FILTER_LINEAR,
		.minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
	VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = &ci, .image = image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D, .format = FMT, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkSampler sampler;
	VkImageView view;

	VK(vkCreateSamplerYcbcrConversion(dev, &yi, NULL, &ci.conversion));
	VK(vkCreateSampler(dev, &si, NULL, &sampler));
	VK(vkCreateImageView(dev, &vi, NULL, &view));

	VkDescriptorSetLayoutBinding bind[2] = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &sampler },
		{ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
	VkDescriptorSetLayoutCreateInfo li = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
					       .pBindings = bind };
	VkPushConstantRange pc = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 12 };
	VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
	VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
					   .poolSizeCount = 2, .pPoolSizes = ps };
	VkShaderModuleCreateInfo mi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(shader_code),
					.pCode = shader_code };
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	VkDescriptorPool dp;
	VkDescriptorSet set;
	VkShaderModule mod;
	VkPipeline pipe;

	VK(vkCreateDescriptorSetLayout(dev, &li, NULL, &dsl));
	VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
					   .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pc };
	VK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
	VK(vkCreateDescriptorPool(dev, &dpi, NULL, &dp));
	VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp,
					    .descriptorSetCount = 1, .pSetLayouts = &dsl };
	VK(vkAllocateDescriptorSets(dev, &dai, &set));
	VK(vkCreateShaderModule(dev, &mi, NULL, &mod));
	VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
		.stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
			   .module = mod, .pName = "main" } };
	VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
	VkDescriptorImageInfo ii = { sampler, view, VK_IMAGE_LAYOUT_GENERAL };
	VkDescriptorBufferInfo bi = { out.buffer, 0, VK_WHOLE_SIZE };
	VkWriteDescriptorSet wr[2] = {
		{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
		  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii },
		{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
		  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi } };
	vkUpdateDescriptorSets(dev, 2, wr, 0, NULL);

	uint32_t size[3] = { w, h, (uint32_t)VALUE_MAX };
	VkCommandBuffer cmd = cmd_begin();
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
	vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 12, size);
	vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
	cmd_run(cmd);
}

/* ---------------------------------------------------------------- comparing */

/* One channel's difference from the reference: mean, largest, share of the picture beyond the tolerance, first such. */
struct diff {
	double sum;
	uint64_t n, bad;
	uint32_t max, x, y;
};

static void diff_add(struct diff *d, int got, int want, uint32_t tol, uint32_t x, uint32_t y)
{
	uint32_t e = (uint32_t)abs(got - want);

	if (e > tol && !d->bad++) {
		d->x = x;
		d->y = y;
	}
	d->sum += e;
	d->max = e > d->max ? e : d->max;
	d->n++;
}

static int diff_print(const char *stage, const char *channel, const struct diff *d)
{
	printf("nv12check: %s %-28s %-2s mean difference %.2f, largest %u, wrong %.2f %%", d->bad ? "FAIL" : "PASS", stage, channel,
	       d->sum / d->n, d->max, 100.0 * d->bad / d->n);
	if (d->bad)
		printf(", first at %u,%u", d->x, d->y);
	printf("\n");
	return d->bad != 0;
}

static int compare_planes(const struct picture *ref, const uint8_t *got)
{
	const uint32_t w = ref->w, h = ref->h;
	const uint16_t *rc = ref->px + (size_t)w * h;
	const uint8_t *gc = got + (size_t)w * h * SAMPLE_BYTES;
	struct diff y = { 0 }, cb = { 0 }, cr = { 0 }, swapped = { 0 };
	int bad;

	for (uint32_t j = 0; j < h; j++)
		for (uint32_t i = 0; i < w; i++)
			diff_add(&y, sample_get(got, (size_t)j * w + i), ref->px[(size_t)j * w + i], 0, i, j);
	for (uint32_t j = 0; j < h / 2; j++)
		for (uint32_t i = 0; i < w; i += 2) {
			size_t o = (size_t)j * w + i;

			diff_add(&cb, sample_get(gc, o), rc[o], 0, i / 2, j);
			diff_add(&cr, sample_get(gc, o + 1), rc[o + 1], 0, i / 2, j);
			diff_add(&swapped, sample_get(gc, o), rc[o + 1], 0, i / 2, j);
			diff_add(&swapped, sample_get(gc, o + 1), rc[o], 0, i / 2, j);
		}
	bad = diff_print("planes copied", "Y", &y);
	bad |= diff_print("planes copied", "Cb", &cb);
	bad |= diff_print("planes copied", "Cr", &cr);
	if ((cb.bad || cr.bad) && !swapped.bad)
		printf("nv12check: Cb and Cr are exchanged\n");
	return bad;
}

/* The chroma a linear filter gives at a pixel, when each chroma sample lies in the middle of its four pixels. */
static double chroma_at(const struct picture *p, uint32_t x, uint32_t y, int cr)
{
	const uint16_t *c = p->px + (size_t)p->w * p->h;
	int cw = (int)p->w / 2, ch = (int)p->h / 2;
	int x0 = (int)(x + 1) / 2 - 1, y0 = (int)(y + 1) / 2 - 1;
	double fx = x & 1 ? 0.25 : 0.75, fy = y & 1 ? 0.25 : 0.75, v = 0;

	for (int k = 0; k < 4; k++) {
		int xi = x0 + (k & 1), yi = y0 + (k >> 1);

		xi = xi < 0 ? 0 : xi >= cw ? cw - 1 : xi;
		yi = yi < 0 ? 0 : yi >= ch ? ch - 1 : yi;
		v += c[(size_t)yi * p->w + 2 * xi + cr] * (k & 1 ? fx : 1 - fx) * (k >> 1 ? fy : 1 - fy);
	}
	return v;
}

static int to_value(double v)
{
	return v < 0 ? 0 : v > VALUE_MAX ? VALUE_MAX : (int)(v + 0.5);
}

/* rgb: the picture as BT.709, full range; otherwise its Cr, Y and Cb in red, green and blue. */
static int compare_sampled(const struct picture *ref, const uint32_t *got, const char *stage, int rgb)
{
	static const char *const names[2][3] = { { "Cr", "Y", "Cb" }, { "R", "G", "B" } };
	const double mid = 1 << (bits - 1);
	const uint32_t step = 1u << (bits - 8);
	struct diff d[3] = { { 0 } };
	int bad = 0;

	for (uint32_t j = 0; j < ref->h; j++)
		for (uint32_t i = 0; i < ref->w; i++) {
			uint32_t g = got[(size_t)j * ref->w + i];
			double y = ref->px[(size_t)j * ref->w + i], cb = chroma_at(ref, i, j, 0), cr = chroma_at(ref, i, j, 1);
			double want[3] = { cr, y, cb };

			if (rgb) {
				want[0] = y + 1.5748 * (cr - mid);
				want[1] = y - 0.187324 * (cb - mid) - 0.468124 * (cr - mid);
				want[2] = y + 1.8556 * (cb - mid);
			}
			/* the filter's weights have few bits, and the matrix carries their error on; a driver may read a
			 * 10-bit sample as the 16 bits it lies in, up to one step less */
			for (int c = 0; c < 3; c++)
				diff_add(&d[c], g >> 10 * c & 1023, to_value(want[c]), rgb ? 4 * step : c == 1 ? bits > 8 : 2 * step, i, j);
		}
	for (int c = 0; c < 3; c++)
		bad |= diff_print(stage, names[rgb][c], &d[c]);
	return bad;
}

static int check_image(const struct picture *ref, struct image im)
{
	size_t planes = (size_t)ref->w * ref->h * 3 / 2 * SAMPLE_BYTES, rgba = (size_t)ref->w * ref->h * 4;
	struct buffer copy = buffer_new(planes), out = buffer_new(rgba);
	VkBufferImageCopy r[2];
	void *got = malloc(rgba);
	int bad;

	if (!got)
		DIE("no memory");
	plane_regions(ref->w, ref->h, r);
	VkCommandBuffer cmd = cmd_begin();
	if (im.fd >= 0)
		image_barrier(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_FOREIGN_EXT);
	vkCmdCopyImageToBuffer(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, copy.buffer, 2, r);
	cmd_run(cmd);
	memcpy(got, copy.map, planes);
	bad = compare_planes(ref, got);

	sample(im.image, ref->w, ref->h, FMT, VK_SAMPLER_YCBCR_MODEL_CONVERSION_RGB_IDENTITY, out);
	memcpy(got, out.map, rgba);
	bad |= compare_sampled(ref, got, "sampled as is", 0);
	if (bits == 8) {
		/* Not valid Vulkan (the view and its conversion must have one format), but programs do it. */
		sample(im.image, ref->w, ref->h, FMT10, VK_SAMPLER_YCBCR_MODEL_CONVERSION_RGB_IDENTITY, out);
		memcpy(got, out.map, rgba);
		bad |= compare_sampled(ref, got, "sampled, 10-bit conversion", 0);
	}
	sample(im.image, ref->w, ref->h, FMT, VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709, out);
	memcpy(got, out.map, rgba);
	bad |= compare_sampled(ref, got, "sampled as BT.709", 1);
	free(got);
	return bad;
}

/* ---------------------------------------------------------------- the decoder */

static int xioctl(int fd, unsigned long rq, void *a)
{
	int r;

	do
		r = ioctl(fd, rq, a);
	while (r < 0 && errno == EINTR);
	return r;
}

/* By name before opening: opening another video node (a camera) could power its hardware. */
static int decoder_open(const char *path)
{
	char p[64], name[64];

	for (int i = 0; !path && i < 32; i++) {
		FILE *f;

		snprintf(p, sizeof(p), "/sys/class/video4linux/video%d/name", i);
		f = fopen(p, "r");
		if (!f)
			continue;
		if (fgets(name, sizeof(name), f) && !strncmp(name, "qcom-venus-decoder", 18)) {
			snprintf(p, sizeof(p), "/dev/video%d", i);
			path = p;
		}
		fclose(f);
	}
	int fd = path ? open(path, O_RDWR | O_CLOEXEC) : -1;
	if (fd < 0)
		DIE("no decoder: %s", path ? strerror(errno) : "no qcom-venus-decoder video node");
	return fd;
}

/* The end of the access unit at pos: a new one starts at a parameter set, delimiter or SEI prefix after a slice, or at a
 * picture's first slice. */
static size_t unit_end(const uint8_t *d, size_t n, size_t pos)
{
	int slice = 0;

	for (size_t i = pos; i + 5 < n; i++) {
		unsigned int t;

		if (d[i] || d[i + 1] || d[i + 2] != 1)
			continue;
		t = (d[i + 3] >> 1) & 0x3f;
		if (slice && (t < 32 ? (d[i + 5] & 0x80) != 0 : t <= 35 || t == 39))
			return i > pos && !d[i - 1] ? i - 1 : i;
		slice |= t < 32;
		i += 3;
	}
	return n;
}

struct decoder {
	int fd;
	void *out[NOUT];
	size_t out_len[NOUT];
	int out_free[NOUT];
	uint32_t w, h, stride, rows, size, ncap;
	void *map[NCAP];
	struct image im[NCAP];
};

static void capture_queue(struct decoder *d, uint32_t i, int compressed)
{
	struct v4l2_plane pl = { .length = d->size };
	struct v4l2_buffer b = { .index = i, .type = CAP_T, .memory = compressed ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP,
				 .length = 1, .m.planes = &pl };

	if (compressed)
		pl.m.fd = d->im[i].fd;
	if (xioctl(d->fd, VIDIOC_QBUF, &b))
		DIE("QBUF capture %u: %s", i, strerror(errno));
}

static void capture_start(struct decoder *d, int compressed)
{
	struct v4l2_format f = { .type = CAP_T };
	struct v4l2_selection s = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE };
	struct v4l2_requestbuffers rb = { .count = 8, .type = CAP_T,
					  .memory = compressed ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP };
	uint32_t format;
	int type = CAP_T;

	if (d->ncap)
		DIE("the stream changes its size: one size only");
	if (xioctl(d->fd, VIDIOC_G_FMT, &f))
		DIE("G_FMT capture: %s", strerror(errno));
	/* the decoder proposes P010 for a 10-bit stream */
	bits = f.fmt.pix_mp.pixelformat == V4L2_PIX_FMT_P010 || f.fmt.pix_mp.pixelformat == V4L2_PIX_FMT_QC10C ? 10 : 8;
	format = bits > 8 ? (compressed ? V4L2_PIX_FMT_QC10C : V4L2_PIX_FMT_P010) :
			    (compressed ? V4L2_PIX_FMT_QC08C : V4L2_PIX_FMT_NV12);
	f.fmt.pix_mp.pixelformat = format;
	if (xioctl(d->fd, VIDIOC_S_FMT, &f) || f.fmt.pix_mp.pixelformat != format)
		DIE("S_FMT capture: %s", strerror(errno));
	d->rows = f.fmt.pix_mp.height;
	d->stride = f.fmt.pix_mp.plane_fmt[0].bytesperline;
	d->size = f.fmt.pix_mp.plane_fmt[0].sizeimage;
	d->w = f.fmt.pix_mp.width;
	d->h = f.fmt.pix_mp.height;
	if (!xioctl(d->fd, VIDIOC_G_SELECTION, &s) && s.r.width && s.r.height && !s.r.left && !s.r.top) {
		d->w = s.r.width;
		d->h = s.r.height;
	}
	if (d->w % 2 || d->h % 2)
		DIE("odd size %ux%u", d->w, d->h);
	printf("nv12check: decoder %s, %u bits: picture %ux%u in %ux%u, line %u, buffer %u bytes, colorspace %u matrix %u range %u\n",
	       compressed ? "compressed" : "plain", bits, d->w, d->h, f.fmt.pix_mp.width, d->rows, d->stride, d->size,
	       f.fmt.pix_mp.colorspace, f.fmt.pix_mp.ycbcr_enc, f.fmt.pix_mp.quantization);
	if (xioctl(d->fd, VIDIOC_REQBUFS, &rb) || rb.count > NCAP)
		DIE("REQBUFS capture: %s, %u", strerror(errno), rb.count);
	d->ncap = rb.count;
	for (uint32_t i = 0; i < d->ncap; i++) {
		if (compressed) {
			/* the image covers the decoder's whole picture, so both agree on where the second plane starts */
			d->im[i] = image_new(f.fmt.pix_mp.width, d->rows, d->stride, d->size, 1);
		} else {
			struct v4l2_plane pl = { 0 };
			struct v4l2_buffer b = { .index = i, .type = CAP_T, .memory = V4L2_MEMORY_MMAP, .length = 1,
						 .m.planes = &pl };

			if (xioctl(d->fd, VIDIOC_QUERYBUF, &b))
				DIE("QUERYBUF capture: %s", strerror(errno));
			d->map[i] = mmap(NULL, pl.length, PROT_READ, MAP_SHARED, d->fd, pl.m.mem_offset);
			if (d->map[i] == MAP_FAILED)
				DIE("mmap capture: %s", strerror(errno));
		}
		capture_queue(d, i, compressed);
	}
	if (xioctl(d->fd, VIDIOC_STREAMON, &type))
		DIE("STREAMON capture: %s", strerror(errno));
}

/* Decodes up to picture number want (from 0) and returns the buffer that holds it; the decoder is stopped then. */
static uint32_t decode(struct decoder *d, const uint8_t *data, size_t n, uint32_t want, int compressed)
{
	struct v4l2_format f = { .type = OUT_T };
	struct v4l2_requestbuffers rb = { .count = NOUT, .type = OUT_T, .memory = V4L2_MEMORY_MMAP };
	struct v4l2_event_subscription sub = { .type = V4L2_EVENT_SOURCE_CHANGE };
	uint32_t seen = 0, got = NCAP;
	int type = OUT_T, drain = 0;
	double end = now() + DECODE_S;
	size_t pos = 0;

	f.fmt.pix_mp.width = 1536;	/* a guess until the stream says; the buffers need room for its largest unit */
	f.fmt.pix_mp.height = 6144;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_HEVC;
	if (xioctl(d->fd, VIDIOC_S_FMT, &f) || xioctl(d->fd, VIDIOC_REQBUFS, &rb) || !rb.count || rb.count > NOUT)
		DIE("decoder input: %s", strerror(errno));
	for (uint32_t i = 0; i < rb.count; i++) {
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer b = { .index = i, .type = OUT_T, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &pl };

		if (xioctl(d->fd, VIDIOC_QUERYBUF, &b))
			DIE("QUERYBUF input: %s", strerror(errno));
		d->out_len[i] = pl.length;
		d->out[i] = mmap(NULL, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, pl.m.mem_offset);
		if (d->out[i] == MAP_FAILED)
			DIE("mmap input: %s", strerror(errno));
		d->out_free[i] = 1;
	}
	if (xioctl(d->fd, VIDIOC_SUBSCRIBE_EVENT, &sub) || xioctl(d->fd, VIDIOC_STREAMON, &type))
		DIE("decoder start: %s", strerror(errno));
	while (got == NCAP) {
		struct pollfd p = { d->fd, POLLIN | POLLOUT | POLLPRI, 0 };

		if (now() > end)
			DIE("the decoder gave %u pictures in %d s, not number %u", seen, DECODE_S, want);
		for (uint32_t i = 0; i < rb.count && pos < n; i++) {
			struct v4l2_plane pl = { .length = (uint32_t)d->out_len[i] };
			struct v4l2_buffer b = { .index = i, .type = OUT_T, .memory = V4L2_MEMORY_MMAP, .length = 1,
						 .m.planes = &pl };
			size_t e;

			if (!d->out_free[i])
				continue;
			e = unit_end(data, n, pos);
			if (e - pos > d->out_len[i])
				DIE("a unit of %zu bytes, buffers of %zu", e - pos, d->out_len[i]);
			memcpy(d->out[i], data + pos, e - pos);
			pl.bytesused = (uint32_t)(e - pos);
			if (xioctl(d->fd, VIDIOC_QBUF, &b))
				DIE("QBUF input: %s", strerror(errno));
			d->out_free[i] = 0;
			pos = e;
		}
		if (pos == n && !drain) {
			struct v4l2_decoder_cmd stop = { .cmd = V4L2_DEC_CMD_STOP };

			xioctl(d->fd, VIDIOC_DECODER_CMD, &stop);
			drain = 1;
		}
		if (poll(&p, 1, 20) <= 0)
			continue;
		if (p.revents & POLLPRI) {
			struct v4l2_event ev;

			if (!xioctl(d->fd, VIDIOC_DQEVENT, &ev) && ev.type == V4L2_EVENT_SOURCE_CHANGE)
				capture_start(d, compressed);
		}
		if (p.revents & POLLOUT) {
			struct v4l2_plane pl = { 0 };
			struct v4l2_buffer b = { .type = OUT_T, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &pl };

			if (!xioctl(d->fd, VIDIOC_DQBUF, &b))
				d->out_free[b.index] = 1;
		}
		if ((p.revents & POLLIN) && d->ncap) {
			struct v4l2_plane pl = { 0 };
			struct v4l2_buffer b = { .type = CAP_T, .memory = compressed ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP,
						 .length = 1, .m.planes = &pl };

			if (xioctl(d->fd, VIDIOC_DQBUF, &b))
				continue;
			if (!pl.bytesused || (b.flags & V4L2_BUF_FLAG_ERROR))
				DIE("picture %u: %u bytes, flags 0x%x", seen, pl.bytesused, b.flags);
			if (seen++ == want)
				got = b.index;
			else
				capture_queue(d, b.index, compressed);
		}
		if ((p.revents & POLLERR) && !(p.revents & (POLLIN | POLLOUT | POLLPRI)))
			usleep(1000);
	}
	xioctl(d->fd, VIDIOC_STREAMOFF, &type);
	type = CAP_T;
	xioctl(d->fd, VIDIOC_STREAMOFF, &type);
	return got;
}

/* Adler-32 from 0 of the n samples as they lie in memory, as ffmpeg's framecrc prints it for nv12 and p010le. */
static uint32_t adler(const uint16_t *p, size_t n)
{
	uint32_t a = 0, b = 0;

	for (size_t i = 0; i < n; i++) {
		uint32_t v = bits > 8 ? (uint32_t)p[i] << (16 - bits) : p[i];

		for (uint32_t k = 0; k < SAMPLE_BYTES; k++, v >>= 8) {
			a = (a + (v & 255)) % 65521;
			b = (b + a) % 65521;
		}
	}
	return b << 16 | a;
}

static int check_file(const char *path, const char *node, uint32_t want)
{
	struct decoder plain = { 0 }, comp = { 0 };
	struct picture ref;
	FILE *f = fopen(path, "rb");
	uint8_t *data, *src;
	uint32_t i;
	long n;

	if (!f || fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 0)
		DIE("cannot read %s", path);
	rewind(f);
	data = malloc((size_t)n);
	if (!data || fread(data, 1, (size_t)n, f) != (size_t)n)
		DIE("cannot read %s", path);
	fclose(f);

	plain.fd = decoder_open(node);
	i = decode(&plain, data, (size_t)n, want, 0);
	/* The reference in the size of the decoder's whole picture: the image below has that size. */
	ref.w = ALIGN(plain.w, 2);
	ref.h = plain.rows;
	ref.px = malloc((size_t)ref.w * ref.h * 3 / 2 * sizeof(*ref.px));
	if (!ref.px)
		DIE("no memory");
	src = plain.map[i];
	for (uint32_t y = 0; y < ref.h * 3 / 2; y++) {
		if (y == ref.h)
			src += (size_t)plain.stride * (ALIGN(plain.rows, 32) - ref.h);
		for (uint32_t x = 0; x < ref.w; x++)
			ref.px[(size_t)y * ref.w + x] = sample_get(src + (size_t)y * plain.stride, x);
	}
	close(plain.fd);
	printf("nv12check: picture %u plain: checksum 0x%08x\n", want, adler(ref.px, (size_t)ref.w * ref.h * 3 / 2));

	/* Turnip takes a compressed 10-bit picture for the decoder's only when it is told so */
	if (bits > 8)
		setenv("TU_TP10", "1", 1);
	gpu_open(1);
	comp.fd = decoder_open(node);
	i = decode(&comp, data, (size_t)n, want, 1);
	if (comp.w != ref.w || comp.rows != ref.h)
		DIE("the compressed picture is %ux%u, the plain one %ux%u", comp.w, comp.rows, ref.w, ref.h);
	free(data);
	int bad = check_image(&ref, comp.im[i]);
	close(comp.fd);
	return bad;
}

/* The GPU half on any Vulkan device, with a picture of 8 or 10 bits made here: right as it is, and wrong once Cb and Cr
 * are exchanged. */
static int selftest(uint32_t depth)
{
	struct picture p = { .w = 192, .h = 128 };
	size_t n = (size_t)p.w * p.h * 3 / 2;
	uint32_t seed = 1;
	int right, wrong;

	bits = depth;
	p.px = malloc(n * sizeof(*p.px));
	if (!p.px)
		DIE("no memory");
	printf("nv12check: a picture of %u bits\n", bits);
	for (size_t i = 0; i < n; i++) {
		seed = seed * 1103515245 + 12345;
		p.px[i] = (uint16_t)(i < (size_t)p.w * p.h ? 64 + (seed >> 24) / 2 : 96 + (seed >> 24) / 4);
		if (bits > 8)
			p.px[i] = (uint16_t)(p.px[i] << (bits - 8) | (seed >> 16 & 3));
	}
	struct image im = image_new(p.w, p.h, 0, 0, 0);
	struct buffer up = buffer_new(n * SAMPLE_BYTES);
	VkBufferImageCopy r[2];

	for (size_t i = 0; i < n; i++) {
		if (bits > 8) {
			up.map[2 * i] = (uint8_t)(p.px[i] << (16 - bits));
			up.map[2 * i + 1] = (uint8_t)(p.px[i] >> (bits - 8));
		} else {
			up.map[i] = (uint8_t)p.px[i];
		}
	}
	plane_regions(p.w, p.h, r);
	VkCommandBuffer cmd = cmd_begin();
	image_barrier(cmd, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_QUEUE_FAMILY_IGNORED);
	vkCmdCopyBufferToImage(cmd, up.buffer, im.image, VK_IMAGE_LAYOUT_GENERAL, 2, r);
	cmd_run(cmd);
	right = !check_image(&p, im);
	printf("nv12check: the same picture against a reference with Cb and Cr exchanged, which must fail\n");
	for (size_t i = (size_t)p.w * p.h; i < n; i += 2) {
		uint16_t cb = p.px[i];

		p.px[i] = p.px[i + 1];
		p.px[i + 1] = cb;
	}
	wrong = check_image(&p, im);
	return !(right && wrong);
}

int main(int argc, char **argv)
{
	static const struct option opts[] = { { "selftest", no_argument, NULL, 't' }, { NULL, 0, NULL, 0 } };
	const char *node = NULL;
	unsigned long want = 30;
	int c, test = 0, bad;
	char *end = "";

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((c = getopt_long(argc, argv, "d:n:", opts, NULL)) != -1) {
		if (c == 'd')
			node = optarg;
		else if (c == 'n')
			want = strtoul(optarg, &end, 10);
		else if (c == 't')
			test = 1;
		else
			end = "?";
	}
	if (*end || want > 100000 || argc - optind != !test) {
		fprintf(stderr, "usage: oqvr-nv12check [-d DEV] [-n PICTURE] FILE.h265 | --selftest\n");
		return 2;
	}
	if (test) {
		gpu_open(0);
		bad = selftest(8);
		bad |= selftest(10);
	} else {
		bad = check_file(argv[optind], node, (uint32_t)want);
	}
	printf("nv12check: result %s\n", bad ? "FAIL" : "PASS");
	return bad;
}
