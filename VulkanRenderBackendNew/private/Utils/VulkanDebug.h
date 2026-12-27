#pragma once
#include <Utils/VulkanIncludes.h>
#include <cstdlib>
#if defined(_WIN32)
#include <Windows.h>
#endif

namespace graphics_backend
{

#define VK_RESULT_CHECK_LOG(result, log , ...) CA_ASSERT_BREAK((VkResult)result == VK_SUCCESS , log __VA_OPT__(, __VA_ARGS__ ));
#define VK_RESULT_CHECK(result) CA_ASSERT_BREAK((VkResult)result == VK_SUCCESS, "Vulkan Result Check Failed!");

	inline bool ReadVulkanEnvFlag(char const* name)
	{
#if defined(_WIN32)
		char buf[16]{};
		DWORD const n = ::GetEnvironmentVariableA(name, buf, static_cast<DWORD>(sizeof(buf)));
		return n == 1 && buf[0] == '1';
#else
		char const* val = std::getenv(name);
		return val != nullptr && val[0] == '1' && val[1] == '\0';
#endif
	}

	inline bool VerboseFrameLogsEnabled()
	{
		return ReadVulkanEnvFlag("CASCADED_VERBOSE_FRAME_LOGS");
	}

	inline bool InteractiveVsyncEnabled()
	{
		if (ReadVulkanEnvFlag("CASCADED_DISABLE_VSYNC"))
			return false;
		return ReadVulkanEnvFlag("CASCADED_VSYNC");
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