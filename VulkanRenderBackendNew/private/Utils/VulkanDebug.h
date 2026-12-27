#pragma once
#include <Utils/VulkanIncludes.h>
#include <cstdlib>

namespace graphics_backend
{

#define VK_RESULT_CHECK_LOG(result, log , ...) CA_ASSERT_BREAK((VkResult)result == VK_SUCCESS , log __VA_OPT__(, __VA_ARGS__ ));
#define VK_RESULT_CHECK(result) CA_ASSERT_BREAK((VkResult)result == VK_SUCCESS, "Vulkan Result Check Failed!");

	inline bool VerboseFrameLogsEnabled()
	{
		char const* val = std::getenv("CASCADED_VERBOSE_FRAME_LOGS");
		return val != nullptr && val[0] == '1' && val[1] == '\0';
	}

	inline bool InteractiveVsyncEnabled()
	{
		char const* disabled = std::getenv("CASCADED_DISABLE_VSYNC");
		if (disabled != nullptr && disabled[0] == '1' && disabled[1] == '\0')
			return false;
		char const* enabled = std::getenv("CASCADED_VSYNC");
		return enabled != nullptr && enabled[0] == '1' && enabled[1] == '\0';
	}

	template<typename T>
	void SetVKObjectDebugName(vk::Device device, T vkObj, const char* name)
	{
#ifndef NDEBUG
		if (device && vkObj && name)
		{
			using nativeType = typename T::NativeType;
			nativeType c_handle = vkObj;
			uint64_t handle = reinterpret_cast<uint64_t>(c_handle);
			vk::DebugUtilsObjectNameInfoEXT nameInfo;
			nameInfo.objectType = T::objectType;
			nameInfo.objectHandle = handle;
			nameInfo.pObjectName = name;
			device.setDebugUtilsObjectNameEXT(nameInfo);
		}
#endif
	}

}