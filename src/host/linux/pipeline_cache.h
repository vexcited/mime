#ifndef MIME_LINUX_PIPELINE_CACHE_H
#define MIME_LINUX_PIPELINE_CACHE_H

#include "../vulkan/mvk_host.h"

/*
 * What the driver keeps of the pipelines it built, read from disk. It finds
 * them there several times faster than in files of its own.
 */
VkPipelineCache pipeline_cache_open(MvkConnection *vk,
                                    const VkPhysicalDeviceProperties *props);

/* Called after a build: what is new goes to disk once builds have paused. */
void pipeline_cache_built(void);

#endif
