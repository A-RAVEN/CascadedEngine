#include <Utils/BackendProbes.h>
#ifdef CA_SHADER_LIFETIME_PROBES
bool ConsumeGraphSyncSubmitFault() noexcept;
#endif
#include <GraphSubmissionProbe.h>
#include <ShaderGraphValidation.h>
#include <RenderBackend_Vulkan.h>
#include <GPUGraph/VulkanGPUTiming.h>
#include <Utils/VulkanDebug.h>
#include <string>
#include <cstring>
#include <cstdio>
#include <chrono>
#include <cstddef>
#include <memory>
#include <cstdlib>
#include <condition_variable>
#include <thread>
#include <VulkanObjects/VulkanBuffer.h>
#include <VulkanObjects/VulkanTexture.h>
#include <VulkanObjects/VulkanWindowHandle.h>
#include <VulkanObjects/VulkanShaderStruct.h>
// editor-web-render-spike 5.2：非绑定面的 Vulkan 共享图像适配器（不进 CodeGen、不改后端头/绑定面）。
#include "WebRenderSpike/VulkanWebRenderSpike.h"


#include <windows.h>
#include <dxgi1_2.h>
#include <filesystem>

#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>

// SDK 1.4+: defaultDispatchLoaderDynamic moved to vk::detail:: namespace
namespace vk::detail {
	DispatchLoaderDynamic defaultDispatchLoaderDynamic;
}

GRAPH_DEPENDENCY_PROBE_EXPORT()

#if defined(CA_SHADER_LIFETIME_PROBES)
extern "C" __declspec(dllexport) bool TestGraphResourceReuse(graphics_backend::CRenderBackend* backend) noexcept
{
	using namespace graphics_backend;
	if (!backend) return false;
	try
	{
		alignas(VulkanBuffer) std::byte storage[sizeof(VulkanBuffer)];
		auto construct = [&] {
			auto destroy = [](VulkanBuffer* buffer) { std::destroy_at(buffer); };
			return std::unique_ptr<VulkanBuffer, decltype(destroy)>(
				std::construct_at(reinterpret_cast<VulkanBuffer*>(storage)), destroy);
		};
		auto old = construct();
		auto const identity = reinterpret_cast<uintptr_t>(old.get());
		auto const generation = NextGraphGeneration();
		auto point = [identity](uint64_t gen, EGPUQueueType queue, uint64_t value) {
			GPUCompletionSet set;
			set.owner = identity;
			set.generation = gen;
			set.Add({queue, value});
			return set;
		};
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;
		auto const oldDirect = point(generation, direct, 9);
		old->GraphAccess().Publish(false, oldDirect);
		old->GraphAccess().Publish(false, point(generation, compute, 7));
		old->GraphAccess().Publish(false, point(generation, direct, 4));
		auto const dependencies = old->GraphAccess().Dependencies(true);
		auto const bothReaders = dependencies.Value(direct) == 9 && dependencies.Value(compute) == 7
			&& !dependencies.Value(EGPUQueueType::eCopy) && old->GraphAccess().Dependencies(false).Empty();
		auto state = VulkanResourceState::InitializedBufferState();
		state.accessFlags = vk::AccessFlagBits::eShaderRead;
		state.stageFlags = vk::PipelineStageFlagBits::eComputeShader;
		state.queueType = EGPUQueueType::eCompute;
		old->SetResourceState(state);
		old->SetPipelineStageFlags(state.stageFlags);
		old->SetAccessFlags(state.accessFlags);
		auto const dirty = old->GetResourceState().queueType == EGPUQueueType::eCompute
			&& old->GetResourceState().accessFlags == state.accessFlags
			&& old->GetResourceState().stageFlags == state.stageFlags
			&& old->GetAccessFlags() == state.accessFlags && old->GetPipelineStageFlags() == state.stageFlags;
		old.reset();
		auto recreated = construct();
		auto const nextIdentity = reinterpret_cast<uintptr_t>(recreated.get());
		auto const nextGeneration = NextGraphGeneration();
		auto const resetAccess = recreated->GraphAccess().Dependencies(true).Empty();
		auto const resetState = [&] {
			auto const expected = VulkanResourceState::InitializedBufferState();
			auto const& actual = recreated->GetResourceState();
			return actual.accessFlags == expected.accessFlags && actual.stageFlags == expected.stageFlags
				&& actual.imageLayout == expected.imageLayout && actual.queueType == expected.queueType
				&& actual.isImage == expected.isImage && recreated->GetAccessFlags() == expected.accessFlags
				&& recreated->GetPipelineStageFlags() == expected.stageFlags;
		}();
		recreated->GraphAccess().Publish(false, point(nextGeneration, direct, 9));
		bool rejected = false;
		try
		{
			recreated->GraphAccess().Publish(false, oldDirect);
		}
		catch (std::invalid_argument const&)
		{
			rejected = true;
		}
		auto const current = recreated->GraphAccess().Dependencies(true);
		auto const cleanGeneration = current.owner == nextIdentity && current.generation == nextGeneration
			&& current.Value(direct) == 9 && !current.Value(compute);
		GS_EVENT("lifetime_reuse old=%llu next=%llu old_gen=%llu next_gen=%llu direct=%llu compute=%llu readers=%u dirty=%u reset_access=%u reset_state=%u stale_rejected=%u clean_generation=%u",
			gs_trace::id(identity), gs_trace::id(nextIdentity), gs_trace::id(generation), gs_trace::id(nextGeneration),
			gs_trace::id(dependencies.Value(direct)), gs_trace::id(dependencies.Value(compute)), unsigned(bothReaders),
			unsigned(dirty), unsigned(resetAccess), unsigned(resetState), unsigned(rejected), unsigned(cleanGeneration));
		return identity == nextIdentity && bothReaders && dirty && resetAccess && resetState && rejected && cleanGeneration;
	}
	catch (...)
	{
		return false;
	}
}
#endif

#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
static thread_local graphics_backend::GraphSubmissionResult lastOrdinaryGraphResult;
extern "C" __declspec(dllexport) void TestOrdinaryGraphResult(
	graphics_backend::GraphSubmissionResult* out) noexcept
{
	if (out) *out = lastOrdinaryGraphResult;
}
#endif

#if defined(CA_SHADER_LIFETIME_PROBES)
extern "C" __declspec(dllexport) uint32_t TestShaderPipelineMask(
	graphics_backend::CRenderBackend* backend, uint64_t versionId) noexcept
{
	return backend ? static_cast<graphics_backend::RenderBackend_Vulkan*>(backend)->ShaderPipelineMask(versionId) : 0;
}
#endif

#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
extern "C" __declspec(dllexport) bool TestGraphQueueGate(
	graphics_backend::CRenderBackend* backend, int action) noexcept
{
	return backend && static_cast<graphics_backend::RenderBackend_Vulkan*>(backend)->TestQueueGate(action);
}
#endif

// Global validation log file + setter (exported for GetProcAddress in Main.cpp)
static FILE* g_ValidationLogFile = nullptr;

extern "C" __declspec(dllexport) void SetValidationLogFile(FILE* file)
{
	g_ValidationLogFile = file;
}

#if defined(_WIN32)
extern "C" __declspec(dllexport) void InstallGraphSubmissionProbe(graph_probe::Sink sink)
{
	graph_probe::sink = sink;
}
#endif

namespace graphics_backend
{
	namespace
	{
		// editor-web-render-spike 5.2：渲染原型的非绑定面实例。Vulkan 模块每个进程只有一个 CRenderBackend
		// 实例（`CA_MODULE_INSTANCE` 只登记一次），所以登记状态放文件作用域静态量，**不改被 CodeGen 解析的
		// `RenderBackend_Vulkan.h`**，也不改后端渲染/分配路径。
		std::unique_ptr<VulkanWebRenderSpikeProvider> g_WebRenderSpikeProvider;
		cacore::IModuleManager* g_WebRenderSpikeModuleManager = nullptr;

	}

	static castl::vector<const char*> GetInstanceExtensionNames()
	{
		return castl::vector<const char*>{
			VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
				VK_KHR_SURFACE_EXTENSION_NAME,
#if defined( VK_USE_PLATFORM_ANDROID_KHR )
				VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_IOS_MVK )
				VK_MVK_IOS_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_MACOS_MVK )
				VK_MVK_MACOS_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_MIR_KHR )
				VK_KHR_MIR_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_VI_NN )
				VK_NN_VI_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_WAYLAND_KHR )
				VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_WIN32_KHR )
				VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_XCB_KHR )
				VK_KHR_XCB_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_XLIB_KHR )
				VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#elif defined( VK_USE_PLATFORM_XLIB_XRANDR_EXT )
				VK_EXT_ACQUIRE_XLIB_DISPLAY_EXTENSION_NAME,
#endif
		};
	}

	static castl::vector<const char*> GetDeviceExtensionNames(bool includeGplLibraries)
	{
		castl::vector<const char*> extensions{
			// VK_KHR_MAINTENANCE_4 removed: promoted to Vulkan 1.3 core, and no code path
			// uses any maintenance4 command/feature. Requesting it is redundant dead config.
			VK_KHR_SWAPCHAIN_EXTENSION_NAME,
		};
		// F1b: GPL extension names are requested ONLY when the selected device actually
		// exposes them — requesting an unsupported extension makes vkCreateDevice return
		// VK_ERROR_EXTENSION_NOT_PRESENT (hard init failure instead of monolithic fallback).
		if (includeGplLibraries)
		{
			extensions.push_back(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
			extensions.push_back(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
		}
		return extensions;
	}

	static bool DeviceHasExtension(vk::PhysicalDevice device, char const* extensionName)
	{
		auto deviceExtensions = device.enumerateDeviceExtensionProperties();
		for (auto const& ext : deviceExtensions)
		{
			if (strcmp(ext.extensionName, extensionName) == 0)
				return true;
		}
		return false;
	}

	VKAPI_ATTR VkBool32 VKAPI_CALL debugUtilsMessengerCallback(VkDebugUtilsMessageSeverityFlagBitsEXT       messageSeverity,
		VkDebugUtilsMessageTypeFlagsEXT              messageTypes,
		VkDebugUtilsMessengerCallbackDataEXT const* pCallbackData,
		void* /*pUserData*/)
	{
#if !defined( NDEBUG )
		if (pCallbackData->messageIdNumber == 648835635)
		{
			// UNASSIGNED-khronos-Validation-debug-build-warning-message
			return VK_FALSE;
		}
		if (pCallbackData->messageIdNumber == 767975156)
		{
			// UNASSIGNED-BestPractices-vkCreateInstance-specialuse-extension
			return VK_FALSE;
		}
#endif

		if (pCallbackData->pMessageIdName != NULL)
		{
			castl::stringstream messageStream;
			messageStream << vk::to_string(static_cast<vk::DebugUtilsMessageSeverityFlagBitsEXT>(messageSeverity)) << ": "
				<< vk::to_string(static_cast<vk::DebugUtilsMessageTypeFlagsEXT>(messageTypes)) << ":\n";
			messageStream << std::string("\t") << "messageIDName   = <" << pCallbackData->pMessageIdName << ">\n";
			messageStream << std::string("\t") << "messageIdNumber = " << pCallbackData->messageIdNumber << "\n";
			messageStream << std::string("\t") << "message         = <" << pCallbackData->pMessage << ">\n";
			if (0 < pCallbackData->queueLabelCount)
			{
				messageStream << std::string("\t") << "Queue Labels:\n";
				for (uint32_t i = 0; i < pCallbackData->queueLabelCount; i++)
				{
					messageStream << std::string("\t\t") << "labelName = <" << pCallbackData->pQueueLabels[i].pLabelName << ">\n";
				}
			}
			if (0 < pCallbackData->cmdBufLabelCount)
			{
				messageStream << std::string("\t") << "CommandBuffer Labels:\n";
				for (uint32_t i = 0; i < pCallbackData->cmdBufLabelCount; i++)
				{
					messageStream << std::string("\t\t") << "labelName = <" << pCallbackData->pCmdBufLabels[i].pLabelName << ">\n";
				}
			}
			if (0 < pCallbackData->objectCount)
			{
				messageStream << std::string("\t") << "Objects:\n";
				for (uint32_t i = 0; i < pCallbackData->objectCount; i++)
				{
					messageStream << std::string("\t\t") << "Object " << i << "\n";
					messageStream << std::string("\t\t\t") << "objectType   = " << vk::to_string(static_cast<vk::ObjectType>(pCallbackData->pObjects[i].objectType))
						<< "\n";
					messageStream << std::string("\t\t\t") << "objectHandle = " << pCallbackData->pObjects[i].objectHandle << "\n";
					if (pCallbackData->pObjects[i].pObjectName)
					{
						messageStream << std::string("\t\t\t") << "objectName   = <" << pCallbackData->pObjects[i].pObjectName << ">\n";
					}
				}
			}
			// Task 4.3: Write to validation log file if set
			if (g_ValidationLogFile)
			{
				fprintf(g_ValidationLogFile, "%s\n", messageStream.str().c_str());
				fflush(g_ValidationLogFile);
			}
			CA_LOG_ERR("///////////////////\n{}\n///////////////////", messageStream.str());
			if (messageSeverity == VkDebugUtilsMessageSeverityFlagBitsEXT::VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
			{
#if BREAK_ON_VULKAN_ERROR
				__debugbreak();
#endif
			}
		}

		return VK_FALSE;
	}


	void RenderBackend_Vulkan::Init(cacore::IModuleManager* pModuleManager)
	{
		m_MemoryStats.Open("vulkan");
		caprof::Bind(pModuleManager->GetInstance<caprof::IRuntime>());
		p_ResourceManager = pModuleManager->GetInstance<resource_management::ResourceManagingSystem>();

		// Register shader importer (compiles .slang → SPIR-V into VulkanShaderLibrary.shLib)
		{
			auto shaderCompiler = pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
			auto p_ResourceImporter = pModuleManager->GetInstance<resource_management::ResourceImportingSystem>();
			if (shaderCompiler && p_ResourceImporter)
			{
				m_ShaderImporter.SetCompiler(shaderCompiler);
				p_ResourceImporter->AddImporter(&m_ShaderImporter);

			}
		}

		VULKAN_HPP_DEFAULT_DISPATCHER.init();

		// cef-realtime-web-panel 1.2：隔离检查的**可核读数** —— 产品后端实际加载的 vulkan-1.dll
		// 必须是系统那份，不能是 bin/cef 里 CEF 自带的那份（落位脚本已排除，这里读实际路径）。
		{
			HMODULE vulkanModule = ::GetModuleHandleA("vulkan-1.dll");
			char vulkanPath[MAX_PATH] = {};
			if (vulkanModule != nullptr && ::GetModuleFileNameA(vulkanModule, vulkanPath, MAX_PATH) > 0)
			{
				CA_LOG_INFO("RenderBackend_Vulkan: vulkan-1.dll 加载路径={}", vulkanPath);
			}
			else
			{
				CA_LOG_WARN("RenderBackend_Vulkan: 取不到 vulkan-1.dll 的加载路径（GetLastError={}）", ::GetLastError());
			}
		}

		vk::ApplicationInfo application_info(
			"Test Backend"
			, 1
			, "Test Engine"
			, 0
			, VULKAN_API_VERSION_IN_USE);

#ifndef NDEBUG
		const castl::vector<const char*> g_validationLayers{
			"VK_LAYER_KHRONOS_validation"
		};
#endif

		auto extensions = GetInstanceExtensionNames();
		char const* maintenanceExtension = nullptr;
		auto const instanceExtensions = vk::enumerateInstanceExtensionProperties();
		auto enableSurfaceMaintenance = [&](char const* name)
		{
			for (auto const& extension : instanceExtensions)
			{
				if (std::strcmp(extension.extensionName, name) != 0) continue;
				extensions.push_back(name);
				return true;
			}
			return false;
		};
		bool const surfaceCapabilities = enableSurfaceMaintenance(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
		bool const surfaceMaintenanceKHR = surfaceCapabilities && enableSurfaceMaintenance(VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
		bool const surfaceMaintenanceEXT = surfaceCapabilities && enableSurfaceMaintenance(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
#ifndef NDEBUG
		vk::InstanceCreateInfo instance_info({}, &application_info, g_validationLayers, extensions);

		vk::DebugUtilsMessengerCreateInfoEXT debugUtilsExt{ {},
			vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning
			| vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
			vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral
			| vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance
			| vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation,
			&debugUtilsMessengerCallback };
		instance_info.setPNext(&debugUtilsExt);
#else
		vk::InstanceCreateInfo instance_info({}, &application_info, {}, extensions);
#endif
		try
		{
			m_VulkanInstance = vk::createInstance(instance_info);
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Failed to create Vulkan instance: {}", e.what());
			m_MemoryStats.Close();
			m_Released = true;  // Init failed: destructor's Release() must not re-run cleanup
			return;
		}
		VULKAN_HPP_DEFAULT_DISPATCHER.init(m_VulkanInstance);
#ifndef NDEBUG
		m_DebugMessenger = m_VulkanInstance.createDebugUtilsMessengerEXT(debugUtilsExt);
#endif
		//Init Device
		auto physicalDevices = m_VulkanInstance.enumeratePhysicalDevices();
		if (physicalDevices.empty())
		{
			CA_LOG_ERR("RenderBackend_Vulkan: No Vulkan physical devices found");
			m_MemoryStats.Close();
			m_VulkanInstance.destroyDebugUtilsMessengerEXT(m_DebugMessenger);
			m_VulkanInstance.destroy();
			m_VulkanInstance = nullptr;
			m_Released = true;  // Init failed: destructor's Release() must not re-run cleanup
			return;
		}
		// F1a: capability-based device selection — prefer a device that exposes
		// VK_EXT_graphics_pipeline_library instead of blindly taking front().
		m_PhysicalDevice = physicalDevices.front();
		for (auto const& candidate : physicalDevices)
		{
			if (DeviceHasExtension(candidate, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME))
			{
				m_PhysicalDevice = candidate;
				break;
			}
		}
		// F1b: only request GPL extensions on devices that expose them.
		bool gplExtensionAvailable = DeviceHasExtension(m_PhysicalDevice, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
		auto const* disabledImport = std::getenv("CASCADED_DISABLE_EXTERNAL_TEXTURE_IMPORT");
		m_ExternalTextureImportEnabled = (!disabledImport || std::strcmp(disabledImport, "1") != 0)
			&& DeviceHasExtension(m_PhysicalDevice, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
		InitSubObj(&m_QueueContext);
		auto deviceExts = GetDeviceExtensionNames(gplExtensionAvailable);
		bool const memoryBudgetEnabled = DeviceHasExtension(m_PhysicalDevice, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
		if (memoryBudgetEnabled)
			deviceExts.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
		m_CalibratedTimestampsKHR = false;
		m_CalibratedTimestampsEXT = false;
		m_CalibratedQpcSupported = false;
		m_CalibratedTimestampsUnavailableReason = "vk_calibrated_timestamps_extension_absent";
#if defined(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)
		if (DeviceHasExtension(m_PhysicalDevice, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME))
		{
			m_CalibratedTimestampsKHR = true;
			deviceExts.push_back(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
		}
#endif
#if defined(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)
		if (!m_CalibratedTimestampsKHR && DeviceHasExtension(m_PhysicalDevice, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME))
		{
			m_CalibratedTimestampsEXT = true;
			deviceExts.push_back(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
		}
#endif
		if (m_ExternalTextureImportEnabled)
			deviceExts.push_back(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
		QueueContext::QueueCreationInfo queueCreationInfo{};
		m_QueueContext.InitQueueCreationInfo(m_PhysicalDevice, queueCreationInfo);

		// Feature enablement MUST follow a vkGetPhysicalDeviceFeatures2 query — enabling a
		// feature the device does not support makes vkCreateDevice return
		// VK_ERROR_FEATURE_NOT_PRESENT (vkCreateDevice refpage). dynamicRendering is a
		// Vulkan 1.3 core feature (always supported at apiVersion 1.3), while
		// graphicsPipelineLibrary is a mandatory feature of VK_EXT_graphics_pipeline_library
		// (extension support implies feature support per spec Feature Requirements) — the
		// query is kept defensively and gates m_PipelineLibrarySupported. Feature-unsupported
		// devices fall back to the monolithic pipeline path (m_PipelineLibrarySupported=false).
		if (surfaceMaintenanceKHR && DeviceHasExtension(m_PhysicalDevice, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME))
			maintenanceExtension = VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;
		else if (surfaceMaintenanceEXT && DeviceHasExtension(m_PhysicalDevice, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME))
			maintenanceExtension = VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;

		bool const sliced3DAvailable = DeviceHasExtension(m_PhysicalDevice, VK_EXT_IMAGE_SLICED_VIEW_OF_3D_EXTENSION_NAME);
		vk::PhysicalDeviceImageSlicedViewOf3DFeaturesEXT sliced3DFeatures{};
		vk::PhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenanceFeatures{};
		vk::PhysicalDeviceFeatures deviceFeatures{};
		// The constant-color vertex shader declares SPIR-V DrawParameters.
		// Carry only this queried Vulkan 1.1 feature into device creation.
		vk::PhysicalDeviceShaderDrawParametersFeatures drawParameters{};
		void** featureTail = &drawParameters.pNext;
		if (maintenanceExtension)
		{
			*featureTail = &maintenanceFeatures;
			featureTail = &maintenanceFeatures.pNext;
		}
		if (sliced3DAvailable)
		{
			*featureTail = &sliced3DFeatures;
			featureTail = &sliced3DFeatures.pNext;
		}
		vk::PhysicalDeviceVulkan13Features vulkan13Features{};
		vk::PhysicalDeviceTimelineSemaphoreFeatures timelineFeatures{};
		timelineFeatures.pNext = &drawParameters;
		vulkan13Features.pNext = &timelineFeatures;
		vk::PhysicalDeviceGraphicsPipelineLibraryFeaturesEXT gplFeatures{};
		gplFeatures.pNext = &vulkan13Features;
		{
			vk::PhysicalDeviceFeatures2 features2{};
			features2.pNext = &gplFeatures;
			m_PhysicalDevice.getFeatures2(&features2);
			// unify-depth-clamp-switch: enable the base depthClamp feature (used by depthClampEnable=true in
			// VulkanGraphExecutor). Copy what the device supports so a non-supporting device keeps it off.
			deviceFeatures.depthClamp = features2.features.depthClamp;
			m_PipelineLibrarySupported = (gplFeatures.graphicsPipelineLibrary == VK_TRUE);
			CA_LOG_INFO("RenderBackend_Vulkan: queried device features — graphicsPipelineLibrary={}, dynamicRendering={}, imageSlicedViewOf3D={}",
				static_cast<bool>(gplFeatures.graphicsPipelineLibrary),
				static_cast<bool>(vulkan13Features.dynamicRendering),
				static_cast<bool>(sliced3DFeatures.imageSlicedViewOf3D));
		}

		m_PresentFencesSupported = maintenanceExtension && maintenanceFeatures.swapchainMaintenance1;
		m_SlicedVolumeViewsSupported = sliced3DAvailable && (sliced3DFeatures.imageSlicedViewOf3D == VK_TRUE);
		drawParameters.pNext = nullptr;
		featureTail = &drawParameters.pNext;
		if (m_PresentFencesSupported)
		{
			deviceExts.push_back(maintenanceExtension);
			*featureTail = &maintenanceFeatures;
			featureTail = &maintenanceFeatures.pNext;
		}
		if (m_SlicedVolumeViewsSupported)
		{
			deviceExts.push_back(VK_EXT_IMAGE_SLICED_VIEW_OF_3D_EXTENSION_NAME);
			*featureTail = &sliced3DFeatures;
			featureTail = &sliced3DFeatures.pNext;
		}
		*featureTail = nullptr;
		CA_LOG_INFO("RenderBackend_Vulkan: present fences {}, sliced 3D views {}",
			m_PresentFencesSupported ? maintenanceExtension : "unavailable",
			m_SlicedVolumeViewsSupported ? VK_EXT_IMAGE_SLICED_VIEW_OF_3D_EXTENSION_NAME : "unavailable");

		if (auto const* disabled = std::getenv("CASCADED_TEST_DISABLE_TIMELINE");
			disabled && std::strcmp(disabled, "1") == 0)
			timelineFeatures.timelineSemaphore = VK_FALSE;

		vk::DeviceCreateInfo deviceCreateInfo({}, queueCreationInfo.queueCreateInfoList, {}, deviceExts);
		deviceCreateInfo.pNext = &gplFeatures;
		deviceCreateInfo.pEnabledFeatures = &deviceFeatures;

		try
		{
		m_Device = m_PhysicalDevice.createDevice(deviceCreateInfo);
		VULKAN_HPP_DEFAULT_DISPATCHER.init(m_Device);
		vk::PhysicalDeviceMaintenance3Properties allocationLimits{};
		vk::PhysicalDeviceProperties2 physicalProperties{};
		physicalProperties.pNext = &allocationLimits;
		m_PhysicalDevice.getProperties2(&physicalProperties);
		m_DeviceLimits = physicalProperties.properties.limits;
		m_MaxMemoryAllocationSize = allocationLimits.maxMemoryAllocationSize;
		m_GraphGeneration = NextGraphGeneration();
		if (m_CalibratedTimestampsKHR || m_CalibratedTimestampsEXT)
		{
			bool hasDeviceDomain = false;
			bool hasQpcDomain = false;
#if defined(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)
			if (m_CalibratedTimestampsKHR)
			{
				auto fnDomains = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR>(
					VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(static_cast<VkInstance>(m_VulkanInstance), "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR"));
				uint32_t domainCount = 0;
				if (fnDomains && fnDomains(static_cast<VkPhysicalDevice>(m_PhysicalDevice), &domainCount, nullptr) == VK_SUCCESS && domainCount > 0)
				{
					std::vector<VkTimeDomainKHR> domains(domainCount);
					if (fnDomains(static_cast<VkPhysicalDevice>(m_PhysicalDevice), &domainCount, domains.data()) == VK_SUCCESS)
					{
						for (auto d : domains)
						{
							if (d == VK_TIME_DOMAIN_DEVICE_KHR) hasDeviceDomain = true;
							if (d == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR) hasQpcDomain = true;
						}
					}
				}
			}
#endif
#if defined(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)
			if (!m_CalibratedTimestampsKHR && m_CalibratedTimestampsEXT)
			{
				auto fnDomains = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsEXT>(
					VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(static_cast<VkInstance>(m_VulkanInstance), "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT"));
				uint32_t domainCount = 0;
				if (fnDomains && fnDomains(static_cast<VkPhysicalDevice>(m_PhysicalDevice), &domainCount, nullptr) == VK_SUCCESS && domainCount > 0)
				{
					std::vector<VkTimeDomainEXT> domains(domainCount);
					if (fnDomains(static_cast<VkPhysicalDevice>(m_PhysicalDevice), &domainCount, domains.data()) == VK_SUCCESS)
					{
						for (auto d : domains)
						{
							if (d == VK_TIME_DOMAIN_DEVICE_EXT) hasDeviceDomain = true;
							if (d == VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_EXT) hasQpcDomain = true;
						}
					}
				}
			}
#endif
			m_CalibratedQpcSupported = hasDeviceDomain && hasQpcDomain;
			m_CalibratedTimestampsUnavailableReason = m_CalibratedQpcSupported
				? ""
				: "vk_calibrated_time_domains_missing_device_or_qpc";
			CA_LOG_INFO("RenderBackend_Vulkan: calibrated timestamps ext={} qpcSupported={}",
				m_CalibratedTimestampsKHR ? "KHR" : "EXT", m_CalibratedQpcSupported);
		}
		else
		{
			CA_LOG_INFO("RenderBackend_Vulkan: calibrated timestamps extension absent (will report uncalibrated)");
		}
		if (timelineFeatures.timelineSemaphore)
		{
			vk::PhysicalDeviceTimelineSemaphoreProperties timelineProperties{};
			vk::PhysicalDeviceProperties2 properties{};
			properties.pNext = &timelineProperties;
			m_PhysicalDevice.getProperties2(&properties);
			m_MaxTimelineDifference = timelineProperties.maxTimelineSemaphoreValueDifference;
			vk::SemaphoreTypeCreateInfo type(vk::SemaphoreType::eTimeline, 0);
			vk::SemaphoreCreateInfo info{};
			info.pNext = &type;
			Timeline(EGPUQueueType::eDirect).semaphore = m_Device.createSemaphore(info);
			if (m_QueueContext.GetComputeQueueFamily() >= 0 &&
				m_QueueContext.GetComputeQueueFamily() != m_QueueContext.GetGraphicsQueueFamily())
				Timeline(EGPUQueueType::eCompute).semaphore = m_Device.createSemaphore(info);
		}

		//Init Object Containers
		InitSubObj(&m_DescriptorSetLayoutContainer);

		// Init Sampler Manager
		InitSubObj(&m_SamplerManager);

		// Init Memory Manager
		InitSubObj(&m_MemoryManager);
		m_MemoryManager.Init(memoryBudgetEnabled);

		// Init Command List Manager
		InitSubObj(&m_CommandListManager);
		m_CommandListManager.Init();

		// Pipeline library support was determined above via vkGetPhysicalDeviceFeatures2
		// (graphicsPipelineLibrary feature query) — feature support, not extension
		// presence, gates the GPL path.

		// Init Pipeline Cache (try to load from disk)
		{
			vk::PipelineCacheCreateInfo cacheInfo{};
			castl::vector<uint8_t> cacheData;
			FILE* cacheFile = fopen("pipeline_cache.bin", "rb");
			if (cacheFile)
			{
				fseek(cacheFile, 0, SEEK_END);
				long fileSize = ftell(cacheFile);
				fseek(cacheFile, 0, SEEK_SET);
				if (fileSize > 0)
				{
					cacheData.resize(fileSize);
					fread(cacheData.data(), 1, fileSize, cacheFile);
					cacheInfo.initialDataSize = cacheData.size();
					cacheInfo.pInitialData = cacheData.data();
				}
				fclose(cacheFile);
			}
			try
			{
				m_PipelineCache = m_Device.createPipelineCache(cacheInfo);
			}
			catch (vk::SystemError const& e)
			{
				CA_LOG_WARN("RenderBackend_Vulkan: Failed to load pipeline cache from disk, creating empty: {}", e.what());
				cacheInfo.initialDataSize = 0;
				cacheInfo.pInitialData = nullptr;
				try
				{
					m_PipelineCache = m_Device.createPipelineCache(cacheInfo);
				}
				catch (vk::SystemError const& e2)
				{
					CA_LOG_ERR("RenderBackend_Vulkan: Failed to create empty pipeline cache: {}", e2.what());
					m_PipelineCache = nullptr;
				}
			}
			CA_LOG_INFO("RenderBackend_Vulkan: Pipeline cache created (loaded {} bytes from disk)", cacheData.size());
		}

		// Init GPU Frame Manager
		InitSubObj(&m_GPUFrameManager);
		m_GPUFrameManager.Init(GraphSlotCount);
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Init failed: {}", e.what());
			m_MemoryStats.Close();
			// Stepped cleanup in reverse initialization order (no full Release())
			if (m_PipelineCache) { m_Device.destroyPipelineCache(m_PipelineCache); m_PipelineCache = nullptr; }
			// G2/REL-2 (design D2 补遗): guard each subobject's Release() by whether it was
			// initialized (pApp set). On an early exception (e.g. vkCreateDevice throws) the later
			// subobjects were never InitSubObj'ed, so pApp is null and Release() would null-deref
			// via GetDevice() (see VulkanCommandListManager::Release).
			// GPU frame manager Release() is a safe no-op when m_FrameContexts is empty (never
			// initialized), so no GetApp() guard is needed for it — but it was previously omitted
			// entirely on this path, leaking the frame manager (REL-2).
			if (m_CommandListManager.GetApp()) m_CommandListManager.Release();
			if (m_MemoryManager.GetApp()) m_MemoryManager.Release();
			if (m_SamplerManager.GetApp()) m_SamplerManager.Release();
			if (m_DescriptorSetLayoutContainer.GetApp()) m_DescriptorSetLayoutContainer.Release();
			m_GPUFrameManager.Release();
			for (auto& timeline : m_GraphTimelines)
			{
				if (timeline.semaphore) m_Device.destroySemaphore(timeline.semaphore);
				timeline.semaphore = nullptr;
			}
			if (m_Device) { m_Device.destroy(); m_Device = nullptr; }
			if (m_DebugMessenger) { m_VulkanInstance.destroyDebugUtilsMessengerEXT(m_DebugMessenger); m_DebugMessenger = nullptr; }
			if (m_VulkanInstance) { m_VulkanInstance.destroy(); m_VulkanInstance = nullptr; }
			m_Released = true;  // Init failed: destructor's Release() must not re-run cleanup
			return;
		}

		// editor-web-render-spike 5.2：把非绑定面的 Vulkan 共享图像适配器按实例名 "WebRenderSpike" 登记一次。
		// 适配器在 `Create` 时才建自己的 VkDevice（同一物理设备、启用 external memory 扩展）；本后端设备
		// 的创建参数与渲染/分配路径一律不动。测试用
		// `GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"))` 取到它。
		// 两个模块共用这个历史入口，保留先注册的提供者。
		if (pModuleManager->GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike")) == nullptr)
		{
			g_WebRenderSpikeProvider = std::make_unique<VulkanWebRenderSpikeProvider>(this);
			g_WebRenderSpikeModuleManager = pModuleManager;
			pModuleManager->AddInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"),
				g_WebRenderSpikeProvider.get());
		}

		CA_LOG_INFO("VulkanRenderBackend initialized successfully");
	}

	gpu_memory::Snapshot RenderBackend_Vulkan::CaptureMemory(gpu_memory::Mode mode, std::string_view phase) noexcept
	{
		return m_MemoryStats.Capture(mode, phase, [this](gpu_memory::Snapshot& snapshot) {
			// Timeline completion and retirement are distinct. Probe the points without
			// collecting the executor or changing the stored cycle and its owners.
			{
				std::unique_lock gate(m_GraphExecutionMutex, std::try_to_lock);
				if (!gate)
				{
					snapshot.status = gpu_memory::Status::Changed;
					snapshot.reason = "submission-busy";
					return;
				}
				for (auto const& frame : m_DeferredGraphs)
				{
					if (!frame.executor) continue;
					auto const slot = frame.executor->MemorySlot();
					auto const state = WaitGraphPoints(frame.points, 0); // counter reads only
					for (auto& context : snapshot.contexts)
						if (context.slot == slot)
							context.state = state == GPUWaitStatus::Complete ? "completed" :
								state == GPUWaitStatus::Pending ? "submitted" : "unknown";
				}
			}
			m_MemoryManager.CaptureStatistics(snapshot);
			snapshot.gaps = {
				"swapchain-storage-and-driver-internal-objects",
				"web-render-spike-owns-an-independent-device",
				"external-import-owned-by-producer",
				"persistent-allocations-held-by-graphs-are-included-until-the-last-owner-releases-them",
				"image-logical-byte-count-unavailable"
			};
		});
	}
#if defined(CA_SHADER_LIFETIME_PROBES)
	uint32_t RenderBackend_Vulkan::ShaderPipelineMask(uint64_t versionId) noexcept
	{
		std::lock_guard lock(m_GraphExecutionMutex);
		auto it = m_ShaderCaches.find(versionId);
		if (it == m_ShaderCaches.end()) return 0;
		auto const& cache = it->second;
		return (cache.graphics.HasPipelines() && cache.graphicsCache.GetCacheSize() ? 1u : 0u)
			| (cache.compute.empty() ? 0u : 2u);
	}
#endif

#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
	bool RenderBackend_Vulkan::TestQueueGate(int action) noexcept
	{
		try
		{
#ifndef NDEBUG
			if (action == 4)
			{
				std::lock_guard lock(m_GraphExecutionMutex);
				if (!m_Device || !HasGraphTimeline()) return false;
				m_TestFailNextGraphWait = true;
				return true;
			}
#endif
			if (action == 0 || action == 3)
			{
				std::lock_guard submissionLock(m_GraphExecutionMutex);
				std::lock_guard gateLock(m_TestGateMutex);
				if (!m_Device || !HasGraphTimeline() || m_TestGateSemaphore) return false;
				auto const graphics = m_QueueContext.GetGraphicsQueueFamily();
				auto const family = action == 3 ? m_QueueContext.GetComputeQueueFamily() : graphics;
				if (family < 0 || (action == 3 && (family == graphics || !Timeline(EGPUQueueType::eCompute).semaphore)))
					return false;

				vk::SemaphoreTypeCreateInfo type(vk::SemaphoreType::eTimeline, 0);
				vk::SemaphoreCreateInfo createInfo{};
				createInfo.pNext = &type;
				vk::Semaphore semaphore;
				vk::Fence fence;
				try
				{
					semaphore = m_Device.createSemaphore(createInfo);
					fence = m_Device.createFence(vk::FenceCreateInfo{});
					uint64_t const value = 1;
					vk::TimelineSemaphoreSubmitInfo values(1, &value, 0, nullptr);
					vk::PipelineStageFlags stage = vk::PipelineStageFlagBits::eAllCommands;
					vk::SubmitInfo submit{};
					submit.pNext = &values;
					submit.waitSemaphoreCount = 1;
					submit.pWaitSemaphores = &semaphore;
					submit.pWaitDstStageMask = &stage;
					m_Device.getQueue(family, 0).submit(submit, fence);
				}
				catch (...)
				{
					if (fence) m_Device.destroyFence(fence);
					if (semaphore) m_Device.destroySemaphore(semaphore);
					throw;
				}
				m_TestGateSemaphore = semaphore;
				m_TestGateFence = fence;
				m_TestGateSignaled = false;
				GS_EVENT("gate action=%u fence=%llu family=%u ok=1", unsigned(action),
					gs_trace::id(static_cast<VkSemaphore>(semaphore)), unsigned(family));
				return true;
			}

			// The watchdog must be able to open the gate while a synchronous
			// submission holds the graph mutex and is waiting for completion.
			std::lock_guard gateLock(m_TestGateMutex);
			if (!m_TestGateSemaphore) return false;
			if (action == 1)
			{
				if (!m_TestGateSignaled)
				{
					m_Device.signalSemaphore(vk::SemaphoreSignalInfo(m_TestGateSemaphore, 1));
					m_TestGateSignaled = true;
					GS_EVENT("gate action=1 fence=%llu ok=1", gs_trace::id(static_cast<VkSemaphore>(m_TestGateSemaphore)));
				}
				return true;
			}
			if (action == 2)
			{
				try
				{
					if (m_Device.getFenceStatus(m_TestGateFence) != vk::Result::eSuccess) return false;
				}
				catch (vk::DeviceLostError const&) {}
				GS_EVENT("gate action=2 fence=%llu ok=1", gs_trace::id(static_cast<VkSemaphore>(m_TestGateSemaphore)));
				m_Device.destroyFence(m_TestGateFence);
				m_Device.destroySemaphore(m_TestGateSemaphore);
				m_TestGateFence = nullptr;
				m_TestGateSemaphore = nullptr;
				return true;
			}
		}
		catch (...) {}
		return false;
	}
#endif

	void RenderBackend_Vulkan::ExecuteGraph(TaskScheduler* scheduler, castl::shared_ptr<GPUGraph> const& graph)
	{
		auto const result = ExecuteGraphDeferred(scheduler, graph);
		if (result.Failed())
			CA_LOG_WARN("Vulkan ordinary graph failed: status={}, error={}, accepted={}",
				static_cast<int>(result.status), static_cast<int>(result.error), result.submissions);
	}

	GraphSubmissionResult RenderBackend_Vulkan::ExecuteGraphTracked(
		TaskScheduler* scheduler, castl::shared_ptr<GPUGraph> const& graph)
	{
		(void)scheduler;
		std::unique_lock lock(m_GraphExecutionMutex);
		return ExecuteGraphImpl(graph, lock, false);
	}

	GraphSubmissionResult RenderBackend_Vulkan::ExecuteGraphDeferred(
		TaskScheduler* scheduler, castl::shared_ptr<GPUGraph> const& graph)
	{
		(void)scheduler;
		std::unique_lock lock(m_GraphExecutionMutex);
		auto const result = ExecuteGraphImpl(graph, lock, CanDeferGraph(graph), nullptr, true);
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		lastOrdinaryGraphResult = result;
#endif
		return result;
	}

	ExternalTextureCapabilities RenderBackend_Vulkan::QueryExternalTextures() const
	{
		ExternalTextureCapabilities caps{};
		if (!m_Device || !m_PhysicalDevice) return caps;
		vk::PhysicalDeviceIDProperties id{};
		vk::PhysicalDeviceProperties2 properties{};
		properties.pNext = &id;
		m_PhysicalDevice.getProperties2(&properties);
		caps.vendorId = properties.properties.vendorID;
		caps.deviceId = properties.properties.deviceID;
		static_assert(sizeof(caps.adapterLuid) == VK_LUID_SIZE);
		if (id.deviceLUIDValid)
			std::memcpy(&caps.adapterLuid, id.deviceLUID.data(), sizeof(caps.adapterLuid));
		caps.supported = m_ExternalTextureImportEnabled && caps.adapterLuid != 0;
		if (caps.supported)
			EnsureExternalDescriptorDevice(caps.adapterLuid);
		return caps;
	}

	bool RenderBackend_Vulkan::EnsureExternalDescriptorDevice(uint64_t adapterLuid) const
	{
		using Microsoft::WRL::ComPtr;
		std::lock_guard lock(m_ExternalDescriptorMutex);
		if (m_ExternalDescriptorDevice) return true;
		ComPtr<IDXGIFactory1> factory;
		if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) return false;
		for (UINT index = 0; ; ++index)
		{
			ComPtr<IDXGIAdapter1> adapter;
			if (FAILED(factory->EnumAdapters1(index, adapter.GetAddressOf()))) return false;
			DXGI_ADAPTER_DESC1 desc{};
			uint64_t luid{};
			if (FAILED(adapter->GetDesc1(&desc))) continue;
			std::memcpy(&luid, &desc.AdapterLuid, sizeof(luid));
			if (luid != adapterLuid) continue;

			ComPtr<ID3D11Device> device;
			CA_LOG("External texture descriptor device create adapter={}", index);
			if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
				D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, nullptr)) ||
				FAILED(device.As(&m_ExternalDescriptorDevice)))
				return false;
			return true;
		}
	}

	bool RenderBackend_Vulkan::ValidateExternalTextureDescription(ExternalTextureSource const& source)
	{
		using Microsoft::WRL::ComPtr;
		auto const caps = QueryExternalTextures();
		if (!caps.supported || source.adapterLuid != caps.adapterLuid)
			return false;
		if (!EnsureExternalDescriptorDevice(caps.adapterLuid))
			return false;

		ComPtr<ID3D11Texture2D> texture;
		auto const handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(source.handle));
		if (FAILED(m_ExternalDescriptorDevice->OpenSharedResource1(handle, IID_PPV_ARGS(texture.GetAddressOf()))))
			return false;
		D3D11_TEXTURE2D_DESC desc{};
		texture->GetDesc(&desc);
		auto const format = source.format == ETextureFormat::E_B8G8R8A8_UNORM
			? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
		return desc.Width == source.width && desc.Height == source.height && desc.Format == format &&
			desc.MipLevels == 1 && desc.ArraySize == 1 && desc.SampleDesc.Count == 1 && desc.SampleDesc.Quality == 0;
	}

	bool RenderBackend_Vulkan::CanDeferGraph(castl::shared_ptr<GPUGraph> const& graph) const
	{
		// GPU completion cannot establish that an unextended swapchain's
		// presentation engine has released its images or semaphores.
		return graph && HasGraphTimeline() && (!graph->HasPresentation() || HasPresentFences());
	}

	GPUFencePoint RenderBackend_Vulkan::SubmitGraphBatch(vk::Queue queue, EGPUQueueType type,
		vk::SubmitInfo const& source, vk::Fence fence, GPUCompletionSet const& dependencies, bool recordList)
	{
#if defined(CA_SHADER_LIFETIME_PROBES)
		auto submitNative = [&](vk::SubmitInfo const& info, uint64_t const* waits, uint64_t const* signals)
		{
			bool const injected = recordList && type == EGPUQueueType::eDirect && !dependencies.Empty() &&
				info.waitSemaphoreCount && info.signalSemaphoreCount && ::ConsumeGraphSyncSubmitFault();
			if (!gs_trace::enabled() && !injected)
			{
				queue.submit(info, fence);
				return;
			}
			static std::atomic<unsigned long long> nextSubmit{0};
			auto const submission = ++nextSubmit;
			auto const q = static_cast<unsigned>(type);
			auto const family = static_cast<unsigned>(type == EGPUQueueType::eCompute
				? m_QueueContext.GetComputeQueueFamily() : m_QueueContext.GetGraphicsQueueFamily());
			auto record = [&](unsigned ok)
			{
				GS_EVENT("submit q=%u queue=%llu family=%u submit=%llu ok=%u", q,
					gs_trace::id(static_cast<VkQueue>(queue)), family, submission, ok);
				if (recordList)
				{
					for (uint32_t i = 0; i < info.commandBufferCount; ++i)
						GS_EVENT("list q=%u submit=%llu cmd=%llu order=%u ok=%u queue=%llu family=%u",
							q, submission, gs_trace::id(static_cast<VkCommandBuffer>(info.pCommandBuffers[i])),
							i, ok, gs_trace::id(static_cast<VkQueue>(queue)), family);
				}
				for (uint32_t i = 0; i < info.waitSemaphoreCount; ++i)
				{
					auto const value = waits ? waits[i] : 0;
					GS_EVENT("wait q=%u fence=%llu gen=%llu value=%llu ok=%u kind=%u stage=%llu submit=%llu",
						q, gs_trace::id(static_cast<VkSemaphore>(info.pWaitSemaphores[i])), gs_trace::id(m_GraphGeneration),
						gs_trace::id(value), ok, unsigned(value != 0),
						gs_trace::id(static_cast<VkPipelineStageFlags>(info.pWaitDstStageMask[i])), submission);
				}
				for (uint32_t i = 0; i < info.signalSemaphoreCount; ++i)
				{
					auto const value = signals ? signals[i] : 0;
					GS_EVENT("signal q=%u fence=%llu gen=%llu value=%llu ok=%u kind=%u submit=%llu",
						q, gs_trace::id(static_cast<VkSemaphore>(info.pSignalSemaphores[i])), gs_trace::id(m_GraphGeneration),
						gs_trace::id(value), ok, unsigned(value != 0), submission);
				}
				if (fence)
					GS_EVENT("signal q=%u fence=%llu gen=%llu value=0 ok=%u kind=2 submit=%llu",
						q, gs_trace::id(static_cast<VkFence>(fence)), gs_trace::id(m_GraphGeneration), ok, submission);
			};
			if (injected)
			{
				GS_EVENT("fault stage=submit q=%u submit=%llu", q, submission);
				record(0);
				throw std::runtime_error("Injected combined Vulkan submit failure");
			}
			try { queue.submit(info, fence); }
			catch (...) { record(0); throw; }
			record(1);
		};
#endif
		if (!HasGraphTimeline())
		{
#if defined(CA_SHADER_LIFETIME_PROBES)
			submitNative(source, nullptr, nullptr);
#else
			queue.submit(source, fence);
#endif
			return {};
		}

		auto& timeline = Timeline(type);
		auto const published = timeline.value.load(std::memory_order_relaxed);
		if (!timeline.semaphore || published >= UINT64_MAX - 1)
			throw std::runtime_error("Vulkan graph timeline is unavailable or exhausted");
		auto const next = published + 1;
		if (next > m_MaxTimelineDifference &&
			next - m_Device.getSemaphoreCounterValue(timeline.semaphore) > m_MaxTimelineDifference)
			throw std::runtime_error("Vulkan graph timeline exceeds maxTimelineSemaphoreValueDifference");

		castl::vector<vk::Semaphore> waitSemaphores, signalSemaphores;
		castl::vector<vk::PipelineStageFlags> waitStages;
		castl::vector<uint64_t> waitValues, signalValues;
		for (uint32_t i = 0; i < source.waitSemaphoreCount; ++i)
		{
			waitSemaphores.push_back(source.pWaitSemaphores[i]);
			waitStages.push_back(source.pWaitDstStageMask[i]);
			waitValues.push_back(0);
		}
		for (auto other : {EGPUQueueType::eDirect, EGPUQueueType::eCompute})
		{
			auto const value = dependencies.Value(other);
			if (!value || other == type) continue;
			auto const& predecessor = Timeline(other);
			if (dependencies.owner != reinterpret_cast<uintptr_t>(this) ||
				dependencies.generation != m_GraphGeneration ||
				!predecessor.semaphore || value > predecessor.value.load(std::memory_order_acquire) ||
				(value > m_MaxTimelineDifference &&
					value - std::min(value, m_Device.getSemaphoreCounterValue(predecessor.semaphore)) > m_MaxTimelineDifference))
				throw std::runtime_error("Unpublished or stale Vulkan graph dependency");
			graph_probe::Span queueWait(CA_GRAPH_STAGE("queueWait"));
			waitSemaphores.push_back(predecessor.semaphore);
			waitStages.push_back(vk::PipelineStageFlagBits::eAllCommands);
			waitValues.push_back(value);
		}
		for (uint32_t i = 0; i < source.signalSemaphoreCount; ++i)
		{
			signalSemaphores.push_back(source.pSignalSemaphores[i]);
			signalValues.push_back(0);
		}
		signalSemaphores.push_back(timeline.semaphore);
		signalValues.push_back(next);

		vk::TimelineSemaphoreSubmitInfo values(waitValues, signalValues);
		auto submission = source;
		submission.pNext = &values;
		submission.setWaitSemaphores(waitSemaphores).setWaitDstStageMask(waitStages).setSignalSemaphores(signalSemaphores);
#if defined(CA_SHADER_LIFETIME_PROBES)
		submitNative(submission, waitValues.data(), signalValues.data());
#else
		queue.submit(submission, fence);
#endif
		timeline.value.store(next, std::memory_order_release);
		for (auto producer : {EGPUQueueType::eDirect, EGPUQueueType::eCompute})
		{
			auto const value = dependencies.Value(producer);
			if (value && producer != type)
				CA_GRAPH_DEPENDENCY_WAIT(type, producer, value);
		}
		CA_GRAPH_DEPENDENCY_SIGNAL(type, next);
		return {type, next};
	}

	GPUWaitStatus RenderBackend_Vulkan::WaitGraphPoints(GPUCompletionSet const& points, uint64_t timeoutNs)
	{
		if (points.Empty()) return GPUWaitStatus::Complete;
		std::shared_lock lifetime(m_GraphDeviceLifetime);
		if (!m_Device || m_Released) return GPUWaitStatus::Invalid;
		if (points.owner != reinterpret_cast<uintptr_t>(this) ||
			points.generation != m_GraphGeneration || points.Value(EGPUQueueType::eCopy))
			return GPUWaitStatus::Invalid;

		std::array<vk::Semaphore, 2> handles{};
		std::array<uint64_t, 2> values{};
		uint32_t count = 0;
		for (auto queue : {EGPUQueueType::eDirect, EGPUQueueType::eCompute})
		{
			auto value = points.Value(queue);
			if (!value) continue;
			auto semaphore = Timeline(queue).semaphore;
			if (!semaphore || value > Timeline(queue).value.load(std::memory_order_acquire))
				return GPUWaitStatus::Invalid;
			handles[count] = semaphore;
			values[count++] = value;
		}
		try
		{
			if (!timeoutNs)
			{
				for (uint32_t i = 0; i < count; ++i)
					if (m_Device.getSemaphoreCounterValue(handles[i]) < values[i]) return GPUWaitStatus::Pending;
				return GPUWaitStatus::Complete;
			}
			vk::SemaphoreWaitInfo info({}, count, handles.data(), values.data());
			auto const status = m_Device.waitSemaphores(info, timeoutNs);
			return status == vk::Result::eSuccess ? GPUWaitStatus::Complete : GPUWaitStatus::Timeout;
		}
		catch (vk::DeviceLostError const&)
		{
			return GPUWaitStatus::DeviceLost;
		}
		catch (vk::SystemError const&)
		{
			return GPUWaitStatus::Failed;
		}
	}

	namespace
	{
		template<size_t SlotCount>
		constexpr size_t PreferredAvailableContext(std::array<bool, SlotCount> const& available, size_t preferred)
		{
			for (size_t offset = 0; offset < SlotCount; ++offset)
			{
				auto const slot = (preferred + offset) % SlotCount;
				if (available[slot]) return slot;
			}
			return SlotCount;
		}

		static_assert(PreferredAvailableContext(std::array{false, true}, 0) == 1);
		static_assert(PreferredAvailableContext(std::array{true, false}, 1) == 0);
		static_assert(PreferredAvailableContext(std::array{true, true}, 1) == 1);
		static_assert(PreferredAvailableContext(std::array{false, false}, 0) == 2);
	}

	GPUWaitStatus RenderBackend_Vulkan::RetireDeferred(
		std::unique_lock<std::mutex>& lock, bool drain, size_t* selected)
	{
		auto const generation = m_GraphGeneration;
		auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		for (;;)
		{
			if (!m_Device || m_Released || m_GraphGeneration != generation)
				return GPUWaitStatus::Invalid;
			if (m_GraphExecutionFailure != GraphError::None)
				return m_GraphExecutionFailure == GraphError::DeviceLost ? GPUWaitStatus::DeviceLost : GPUWaitStatus::Failed;

			GPUCompletionSet waitFor;
			auto const preferred = m_GPUFrameManager.NextContextIndex();
			std::array<bool, GraphSlotCount> available{};
			for (size_t offset = 0; offset < m_DeferredGraphs.size(); ++offset)
			{
				auto const slot = (preferred + offset) % m_DeferredGraphs.size();
				auto& frame = m_DeferredGraphs[slot];
				if (frame.executor)
				{
					auto const state = WaitGraphPoints(frame.points, 0);
					if (state == GPUWaitStatus::Complete)
					{
						auto mutation = m_MemoryStats.Mutate();
						frame.executor->ReleaseCompleted(frame.points);
						GS_EVENT("retire slot=%llu device=%llu gen=%llu direct=%llu compute=%llu",
							gs_trace::id(slot), gs_trace::id(this), gs_trace::id(frame.points.generation),
							gs_trace::id(frame.points.Value(EGPUQueueType::eDirect)), gs_trace::id(frame.points.Value(EGPUQueueType::eCompute)));
						frame = {};
					}
					else if (state != GPUWaitStatus::Pending)
						return state;
					else if (drain || waitFor.Empty())
						waitFor.Merge(frame.points);
				}
				available[slot] = !frame.executor;
			}
			RetireShaderCaches();
			auto const freeSlot = PreferredAvailableContext(available, preferred);
			if ((!drain && freeSlot != m_DeferredGraphs.size()) || waitFor.Empty())
			{
				if (selected) *selected = freeSlot;
				return GPUWaitStatus::Complete;
			}

			auto const remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(
				deadline - std::chrono::steady_clock::now()).count();
			if (remaining <= 0) return GPUWaitStatus::Timeout;
			lock.unlock();
			GPUWaitStatus status;
			{
				graph_probe::Span wait(drain ? CA_GRAPH_STAGE("drainWait") : CA_GRAPH_STAGE("contextWait"));
				status = WaitGraphPoints(waitFor, static_cast<uint64_t>(remaining));
				GS_EVENT("contextwait drain=%u status=%u direct=%llu compute=%llu",
					unsigned(drain), unsigned(status), gs_trace::id(waitFor.Value(EGPUQueueType::eDirect)),
					gs_trace::id(waitFor.Value(EGPUQueueType::eCompute)));
			}
			lock.lock();
			if (status != GPUWaitStatus::Complete) return status;
		}
	}

	bool RenderBackend_Vulkan::PrepareImmediateAccess(std::unique_lock<std::mutex>& lock)
	{
		return m_GraphExecutionFailure == GraphError::None &&
			RetireDeferred(lock, true) == GPUWaitStatus::Complete &&
			m_GraphExecutionFailure == GraphError::None;
	}

	GraphSubmissionResult RenderBackend_Vulkan::ExecuteGraphImpl(
		castl::shared_ptr<GPUGraph> const& graph, std::unique_lock<std::mutex>& lock, bool deferred,
		std::unique_ptr<VulkanGPUTiming>* timing, bool ordinary)
	{
		auto mutation = m_MemoryStats.Mutate();
		graph_probe::Span call(graph_probe::Role(graph), graph.get());
		graph_probe::Span phase(CA_GRAPH_STAGE("validate"));
		GraphSubmissionResult result;
#if defined(CA_SHADER_LIFETIME_PROBES)
		GS_BEGIN("device=%llu gen=%llu slot=%llu graph=%llu deferred=%u",
			gs_trace::id(this), gs_trace::id(m_GraphGeneration), gs_trace::id(UINT64_MAX),
			gs_trace::id(graph.get()), unsigned(deferred));
		IV_EVENT("interval_scope version=1");
		if (gs_trace::enabled() && m_PhysicalDevice && gs_trace::execution.load() == 1)
		{
			auto const info = m_PhysicalDevice.getProperties();
			GS_EVENT("adapter vendor=%u chip=%u driver=%u api=%u timeline=%u luid=%llu", info.vendorID, info.deviceID,
				info.driverVersion, info.apiVersion, unsigned(HasGraphTimeline()), gs_trace::id(QueryExternalTextures().adapterLuid));
		}
		struct TraceEnd
		{
			GraphSubmissionResult const& result;
			~TraceEnd()
			{
				GS_EVENT("end status=%u error=%u submits=%u deferred=%u", unsigned(result.status),
					unsigned(result.error), unsigned(result.submissions), unsigned(result.deferred));
			}
		} traceEnd{ result };
#endif
		if (!graph)
		{
			result.Fail(GraphError::Validation);
			return result;
		}
		if (m_GraphExecutionFailure != GraphError::None)
		{
			result.Fail(m_GraphExecutionFailure);
			if (result.status != GraphStatus::DeviceLost) result.status = GraphStatus::Rejected;
			return result;
		}
		if (!m_Device || m_Released)
		{
			result.Fail(GraphError::Acquire);
			return result;
		}
		if (!ValidateShaderGraph(this, *graph))
		{
			result.Fail(GraphError::Validation);
			return result;
		}
		{
			bool validImages = true;
			graph->GetImageManager().Foreach([&](ResourceHandleKeyData const& key, GPUTextureDescriptor const& desc) {
				if (!validImages) return;
				std::string err;
				if (!vulkan_texture_view::ValidateTextureDescriptor(desc, ETextureAccessTypeFlags{}, &err))
				{
					CA_LOG_ERR("Vulkan graph validation: texture '{}' rejected ({})", key.name.c_str(), err);
					validImages = false;
				}
			});
			if (!validImages)
			{
				result.Fail(GraphError::Validation);
				return result;
			}
		}
		if (graph->GetGraphStages().empty() && graph->GetFinalizePass().isEmpty())
		{
			result.status = GraphStatus::Empty;
			return result;
		}
		bool const borrowed = HasBorrowedTextures(*graph);
		if (borrowed)
		{
			if (!ClaimBorrowedTextures(*graph) || !QueryExternalTextures().supported)
			{
				result.Fail(GraphError::Validation);
				return result;
			}
			deferred = false;
		}
		size_t slot = 0;
		auto const retired = RetireDeferred(lock, !deferred && !borrowed, &slot);
		if (retired != GPUWaitStatus::Complete)
		{
			if (retired == GPUWaitStatus::DeviceLost)
			{
				m_GraphExecutionFailure = GraphError::DeviceLost;
				result.Fail(GraphError::DeviceLost);
			}
			else if (m_GraphExecutionFailure != GraphError::None)
			{
				result.Fail(m_GraphExecutionFailure);
				result.status = GraphStatus::Rejected;
			}
			else
				result.Fail(retired == GPUWaitStatus::Timeout ? GraphError::Timeout : GraphError::Wait);
			return result;
		}

		// Exactly one maintenance pass per admission. RetireDeferred can retry or run on reads.
		m_GPUFrameManager.TrimIdleUploadCache();
		phase.Next(CA_GRAPH_STAGE("setup"));
		auto executor = std::make_unique<VulkanGraphExecutor>();
		InitSubObj(executor.get());
		executor->Submission().points.owner = reinterpret_cast<uintptr_t>(this);
		executor->Submission().points.generation = m_GraphGeneration;
		executor->Submission().deferred = deferred;
#ifndef NDEBUG
		if (!deferred)
		{
			executor->InjectGraphWaitFailure(m_TestFailNextGraphWait);
			m_TestFailNextGraphWait = false;
		}
#endif
		if (timing)
			executor->SetTimingRecorder(timing->get());
		try
		{
			phase.Next(CA_GRAPH_STAGE("slot"));
			auto frameContext = m_GPUFrameManager.AquireFrameContext(slot);
			GS_EVENT("slot slot=%llu context=%llu", gs_trace::id(slot), gs_trace::id(frameContext.get()));
			{ graph_probe::Span acquired(CA_GRAPH_STAGE("backendContext"), reinterpret_cast<void*>(slot + 1)); }
			phase.Next(CA_GRAPH_STAGE("executor"));
			executor->CompileAndExecute(graph, std::move(frameContext));
		}
		catch (vk::DeviceLostError const&)
		{
			executor->Submission().Fail(GraphError::DeviceLost);
		}
		catch (std::exception const& error)
		{
			CA_LOG_ERR("Vulkan graph execution failed: {}", error.what());
			executor->Submission().Fail(GraphError::Unknown);
		}
		catch (...)
		{
			executor->Submission().Fail(GraphError::Unknown);
		}
		phase.Next(CA_GRAPH_STAGE("release"));
		executor->FinishRecording();
		result = executor->Submission();
		if (borrowed && result.submittedMask != result.completedMask && result.status != GraphStatus::DeviceLost)
		{
			// A callback cannot return a live borrow. Recover completion of the
			// accepted prefix before releasing imports or reporting an error.
			auto const status = result.points.Empty()
				? executor->WaitBorrowedGraphicsFence() : WaitGraphPoints(result.points, 5000000000ULL);
			if (status == GPUWaitStatus::DeviceLost)
				result.Fail(GraphError::DeviceLost);
			else if (status == GPUWaitStatus::Complete)
				result.completedMask = result.submittedMask;
			else
				std::terminate();
		}
		if (borrowed)
			executor->ReleaseExternalTextures();
		bool const unconfirmed = result.deferred ? result.submittedMask != result.signaledMask ||
			(result.submissions && result.points.Empty()) : result.submittedMask != result.completedMask;
		if (unconfirmed && !result.Failed()) result.Fail(GraphError::Wait);
		if (executor->NeedsQuarantine() || unconfirmed || result.status == GraphStatus::DeviceLost)
		{
			executor->SetMemoryContextState("unknown");
			m_GraphExecutionFailure = result.error;
			m_QuarantinedExecutor = std::move(executor);
			if (timing)
				m_QuarantinedTiming = std::move(*timing);
		}
		else if (result.deferred && !result.points.Empty())
		{
			executor->SetMemoryContextState("submitted");
			m_DeferredGraphs[slot] = {std::move(executor), result.points};
		}
		else
		{
			executor->ReleaseCompleted(result.points);
		}
		if (ordinary && result.deferred && result.status == GraphStatus::Success &&
			!result.Failed() && !result.points.Empty() && result.signaledMask == result.submittedMask)
		{
			graph_probe::Span submitted(CA_GRAPH_STAGE("deferredSubmit"));
		}
		return result;
	}

	// vulkan-gpu-queries（能力 `gpu-graph-timing`）任务 3.1：Vulkan 的逐 pass GPU 计时。
	// 能力按队列查询：队列族存在且 timestampValidBits > 0 才算支持。没有独立计算队列（回退到图形族）时
	// eCompute 报假 —— 那种情况下计算 pass 实际记录在 direct 命令缓冲区上（design D4）。
	GPUTimingCapabilities RenderBackend_Vulkan::GetTimingCapabilities(EGPUQueueType queue) const
	{
		int family = -1;
		if (queue == EGPUQueueType::eDirect)
		{
			family = m_QueueContext.GetGraphicsQueueFamily();
		}
		else if (queue == EGPUQueueType::eCompute)
		{
			if (!HasGraphTimeline()) return GPUTimingCapabilities{};
			int const computeFamily = m_QueueContext.GetComputeQueueFamily();
			if (computeFamily < 0 || computeFamily == m_QueueContext.GetGraphicsQueueFamily())
			{
				return GPUTimingCapabilities{};
			}
			family = computeFamily;
		}
		else
		{
			return GPUTimingCapabilities{};
		}
		if (family < 0)
		{
			return GPUTimingCapabilities{};
		}
		auto const queueFamilies = m_PhysicalDevice.getQueueFamilyProperties();
		if (family >= static_cast<int>(queueFamilies.size()))
		{
			return GPUTimingCapabilities{};
		}
		GPUTimingCapabilities result{};
		result.passTimestamps = queueFamilies[family].timestampValidBits > 0;
		return result;
	}

	namespace
	{
		std::atomic<uint32_t> s_VulkanBackendGeneration{ 0 };

		uint64_t VkQpcTicksToNanoseconds(uint64_t ticks, uint64_t frequency) noexcept
		{
			if (frequency == 0) return 0;
			uint64_t const sec = ticks / frequency;
			uint64_t const rem = ticks % frequency;
			return sec * 1000000000ull + (rem * 1000000000ull) / frequency;
		}
	}

	RenderBackend_Vulkan::RenderBackend_Vulkan()
		: ShaderLibraryMounts("vulkan")
		, m_BackendGeneration(s_VulkanBackendGeneration.fetch_add(1u, std::memory_order_relaxed) + 1u)
	{
	}

	GPUBackendIdentity RenderBackend_Vulkan::GetBackendIdentity() const
	{
		GPUBackendIdentity id{};
		id.instanceId = reinterpret_cast<uint64_t>(this);
		id.generation = m_BackendGeneration;
		id.backendName = "vulkan";
		return id;
	}

	GPUClockCalibrationSample RenderBackend_Vulkan::SampleClockCalibration(EGPUQueueType queue)
	{
		GPUClockCalibrationSample sample{};
		sample.queue = queue;
		sample.valid = false;
		if (!m_Device || !m_PhysicalDevice)
		{
			sample.unavailableReason = "device_uninitialized";
			return sample;
		}
		if (!GetTimingCapabilities(queue).passTimestamps)
		{
			sample.unavailableReason = "queue_timestamps_unsupported";
			return sample;
		}
		if (!m_CalibratedQpcSupported || (!m_CalibratedTimestampsKHR && !m_CalibratedTimestampsEXT))
		{
			sample.unavailableReason = m_CalibratedTimestampsUnavailableReason.empty()
				? "vk_calibrated_timestamps_unsupported"
				: m_CalibratedTimestampsUnavailableReason;
			return sample;
		}
		if (!(m_DeviceLimits.timestampPeriod > 0.0f))
		{
			sample.unavailableReason = "invalid_timestamp_period";
			return sample;
		}

		int family = (queue == EGPUQueueType::eCompute)
			? m_QueueContext.GetComputeQueueFamily()
			: m_QueueContext.GetGraphicsQueueFamily();
		uint32_t validBits = 64u;
		auto const queueFamilies = m_PhysicalDevice.getQueueFamilyProperties();
		if (family >= 0 && family < static_cast<int>(queueFamilies.size()) && queueFamilies[family].timestampValidBits > 0)
		{
			validBits = queueFamilies[family].timestampValidBits;
		}
		uint64_t const mask = (validBits >= 64u) ? ~0ull : ((1ull << validBits) - 1ull);

		LARGE_INTEGER qpcFreq{};
		if (!::QueryPerformanceFrequency(&qpcFreq) || qpcFreq.QuadPart <= 0)
		{
			sample.unavailableReason = "qpc_frequency_unavailable";
			return sample;
		}
		uint64_t const cpuFreq = static_cast<uint64_t>(qpcFreq.QuadPart);

		uint64_t rawTimestamps[2]{ 0, 0 };
		uint64_t vkMaxDeviation = 0;
		VkResult res = VK_ERROR_EXTENSION_NOT_PRESENT;
		LARGE_INTEGER qpcBefore{}, qpcAfter{};
		::QueryPerformanceCounter(&qpcBefore);
#if defined(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)
		if (m_CalibratedTimestampsKHR)
		{
			auto fnGet = reinterpret_cast<PFN_vkGetCalibratedTimestampsKHR>(
				VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr(static_cast<VkDevice>(m_Device), "vkGetCalibratedTimestampsKHR"));
			if (fnGet)
			{
				VkCalibratedTimestampInfoKHR infos[2]{};
				infos[0].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
				infos[0].timeDomain = VK_TIME_DOMAIN_DEVICE_KHR;
				infos[1].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
				infos[1].timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR;
				res = fnGet(static_cast<VkDevice>(m_Device), 2u, infos, rawTimestamps, &vkMaxDeviation);
			}
		}
#endif
#if defined(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)
		if (res != VK_SUCCESS && m_CalibratedTimestampsEXT)
		{
			auto fnGet = reinterpret_cast<PFN_vkGetCalibratedTimestampsEXT>(
				VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr(static_cast<VkDevice>(m_Device), "vkGetCalibratedTimestampsEXT"));
			if (fnGet)
			{
				VkCalibratedTimestampInfoEXT infos[2]{};
				infos[0].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT;
				infos[0].timeDomain = VK_TIME_DOMAIN_DEVICE_EXT;
				infos[1].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT;
				infos[1].timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_EXT;
				res = fnGet(static_cast<VkDevice>(m_Device), 2u, infos, rawTimestamps, &vkMaxDeviation);
			}
		}
#endif
		::QueryPerformanceCounter(&qpcAfter);
		if (res != VK_SUCCESS || rawTimestamps[1] == 0)
		{
			sample.unavailableReason = "vk_get_calibrated_timestamps_failed";
			return sample;
		}

		uint64_t const beforeNs = VkQpcTicksToNanoseconds(
			qpcBefore.QuadPart > 0 ? static_cast<uint64_t>(qpcBefore.QuadPart) : 0ull, cpuFreq);
		uint64_t const afterNs = VkQpcTicksToNanoseconds(
			qpcAfter.QuadPart > 0 ? static_cast<uint64_t>(qpcAfter.QuadPart) : 0ull, cpuFreq);
		uint64_t const cpuNs = VkQpcTicksToNanoseconds(rawTimestamps[1], cpuFreq);
		uint64_t const gpuTicks = rawTimestamps[0] & mask;
		uint64_t const gpuNs = static_cast<uint64_t>(
			static_cast<double>(gpuTicks) * static_cast<double>(m_DeviceLimits.timestampPeriod) + 0.5);
		uint64_t const bracketNs = (afterNs >= beforeNs) ? (afterNs - beforeNs) : 0ull;
		constexpr uint64_t kHalfValidityWindowNs = 10000000000ull; // +/- 10s drift validity window

		sample.valid = true;
		sample.cpuTimestampNs = cpuNs;
		sample.gpuTimestampNs = gpuNs;
		sample.maxDeviationNs = (vkMaxDeviation > bracketNs) ? vkMaxDeviation : bracketNs;
		sample.validRangeBeginCpuNs = (cpuNs > kHalfValidityWindowNs) ? (cpuNs - kHalfValidityWindowNs) : 0ull;
		sample.validRangeEndCpuNs = cpuNs + kHalfValidityWindowNs;
		sample.unavailableReason.clear();
		return sample;
	}

	std::unique_ptr<IGPUGraphTiming> RenderBackend_Vulkan::ExecuteGraphTimed(
		TaskScheduler* scheduler
		, castl::shared_ptr<GPUGraph> const& graph)
	{
		(void)scheduler;
		std::unique_lock lock(m_GraphExecutionMutex);
		if (!graph || m_GraphExecutionFailure != GraphError::None || !ValidateShaderGraph(this, *graph))
			return nullptr;

		auto pTiming = VulkanGPUTiming::Create(this, *graph, ++m_TimingSubmissionCounter);
		if (!pTiming || !ExecuteGraphImpl(graph, lock, false, &pTiming).IsComplete())
			return nullptr;

		// SubmitBatches 已等待所提交的队列完成；Finish 里再显式 waitIdle + 失效映射内存后读回（design D10）。
		if (!pTiming->Finish(this))
		{
			return nullptr;
		}
		return pTiming;
	}
	RenderBackend_Vulkan::~RenderBackend_Vulkan()
	{
		// Mirror D3D12 (~RenderBackend_D3D12 calls Release()): without this destructor, Release()
		// is never called, so the backend's vk::Device/vk::Instance and any backend-owned window
		// surfaces are leaked. The module manager (CAModuleManager::~CAModuleManager) now destroys
		// module instances in REVERSE registration order, so VulkanRenderBackend (index 2) is
		// destroyed AFTER IMGUIContext (index 7): IMGUIContext's window handles are released while
		// the backend is still alive (device valid), and this destructor then destroys the
		// device/instance as the final teardown step (no device users remain). This is the fix that
		// eliminates the forward-order UAF (backend freed before IMGUIContext destroyed its handles,
		// whose CleanupSwapchain then deref'd the freed backend via GetDevice()).
		//
		// IMPORTANT: unlike D3D12, Vulkan's vk::* wrappers THROW vk::SystemError (e.g. a
		// device-lost from vkDeviceWaitIdle during teardown). A throw escaping a noexcept
		// destructor calls std::terminate -> abort. The destructor MUST swallow exceptions
		// (the backend is being torn down; there is no caller to propagate to).
		try
		{
			Release();
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("RenderBackend_Vulkan::~RenderBackend_Vulkan: Release() threw during teardown: {}", e.what());
		}
		catch (...)
		{
			CA_LOG_ERR("RenderBackend_Vulkan::~RenderBackend_Vulkan: Release() threw an unknown exception during teardown");
		}
		caprof::Bind(nullptr);
	}

	void RenderBackend_Vulkan::Release()
	{
		m_MemoryStats.Close();
		// Backend-level idempotency guard (design D2): Release() may be reached from the
		// destructor, and on Init-failure the cleanup already ran. Prevents double-destroy and,
		// critically, prevents the WaitIdle() at the top from null-derefing an un-initialized GPU
		// frame manager (GetDevice() = pApp->GetVulkanDevice() with pApp unset) on the Init-fail
		// path.
		std::unique_lock submissionLock(m_GraphExecutionMutex);
		if (m_Released) return;
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		TestQueueGate(1);
#endif
		std::unique_lock deviceLifetime(m_GraphDeviceLifetime);
		m_Released = true;
		m_ExternalDescriptorDevice.Reset();

		// editor-web-render-spike 5.2：先注销/销毁非绑定面 Vulkan 适配器（它持有自己的 VkDevice；
		// 其对象早于后端设备/实例销毁，避免注册表留悬空指针）。
		if (g_WebRenderSpikeModuleManager != nullptr)
		{
			auto* current = g_WebRenderSpikeModuleManager->GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"));
			if (current == g_WebRenderSpikeProvider.get())
				g_WebRenderSpikeModuleManager->RemoveInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"));
			g_WebRenderSpikeModuleManager = nullptr;
		}
		g_WebRenderSpikeProvider.reset();

		// D1: GPU idle BEFORE any device-object destruction — in-flight present/acquire
		// referencing swapchain imageViews (destroyed by window CleanupSwapchain) or
		// framebuffers would otherwise be a use-after-free during their destruction.
		// D6: guard GetApp() — m_GPUFrameManager may never have been InitSubObj'ed on a
		// pre-device Init-failure path (then pApp is null and GetDevice() derefs it → NULL DEREF).
		if (m_GPUFrameManager.GetApp())
		{
			// D2: vkDeviceWaitIdle returns VkResult, so it THROWS vk::SystemError on any failure —
			// VK_ERROR_DEVICE_LOST, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_HOST_MEMORY,
			// VK_ERROR_UNKNOWN, VK_ERROR_VALIDATION_FAILED. The base-class catch below covers all of them.
			// Per-step try/catch (NOT a single outer catch): m_Released is already true above, so an
			// outer catch would early-return on a second Release() and leave the window/device/instance
			// teardown half-done. Catch here so we still proceed to window cleanup + device destroy.
			try
			{
				m_GPUFrameManager.WaitIdle();
			}
			catch (vk::SystemError const& e)
			{
				CA_LOG_WARN("RenderBackend_Vulkan: Release() WaitIdle threw ({}); continuing", e.what());
			}
			catch (...)
			{
				CA_LOG_WARN("RenderBackend_Vulkan: Release() WaitIdle threw unknown; continuing");
			}
		}

#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		TestQueueGate(2);
#endif
		DrainInFlightReadbacksLocked();
		for (auto& frame : m_DeferredGraphs)
		{
			if (frame.executor) frame.executor->Release();
			frame = {};
		}
		for (auto& timeline : m_GraphTimelines)
		{
			if (timeline.semaphore) m_Device.destroySemaphore(timeline.semaphore);
			timeline.semaphore = nullptr;
			timeline.value.store(0, std::memory_order_release);
		}

		if (m_QuarantinedExecutor)
		{
			m_QuarantinedExecutor->Release();
			m_QuarantinedExecutor.reset();
			m_QuarantinedTiming.reset();
		}

		// Destroy framebuffers BEFORE window handles — framebuffers reference
		// swapchain image views owned by window handles; destroying windows first
		// would leave dangling view references in the framebuffers.
		ClearFramebufferCache();

		// Release all window handles before destroying device/instance
		for (auto& [window, weakHandle] : m_WindowHandles)
		{
			if (auto handle = weakHandle.lock())
			{
				static_cast<VulkanWindowHandle*>(handle.get())->Release();
			}
		}
		m_WindowHandles.clear();

		// Release GPU Frame Manager (frame contexts: fences/semaphores/descriptor pool)
		m_GPUFrameManager.Release();

		// Serialize pipeline cache to disk before destroying
		if (m_PipelineCache)
		{
			try
			{
				auto cacheData = m_Device.getPipelineCacheData(m_PipelineCache);
				if (!cacheData.empty())
				{
					FILE* cacheFile = fopen("pipeline_cache.bin", "wb");
					if (cacheFile)
					{
						fwrite(cacheData.data(), 1, cacheData.size(), cacheFile);
						fclose(cacheFile);
						CA_LOG_INFO("RenderBackend_Vulkan: Pipeline cache serialized to disk ({} bytes)", cacheData.size());
					}
				}
				m_Device.destroyPipelineCache(m_PipelineCache);
				m_PipelineCache = nullptr;
			}
			catch (vk::SystemError const& e)
			{
				CA_LOG_WARN("RenderBackend_Vulkan: Failed to serialize pipeline cache: {}", e.what());
			}
		}

		m_ShaderCaches.clear();

		// Cleanup cross-frame caches (framebuffers already destroyed above)
		{
			auto device = m_Device;
			for (auto& [hash, renderPass] : m_RenderPassCache)
			{
				if (renderPass)
				{
					device.destroyRenderPass(renderPass);
					IV_EVENT("rp_destroy rp=%llu", gs_trace::id(static_cast<VkRenderPass>(renderPass)));
				}
			}
			m_RenderPassCache.clear();
		}

		// Release command list manager
		// D6: guard GetApp() — m_CommandListManager may not be initialized on pre-device Init-fail.
		if (m_CommandListManager.GetApp())
			m_CommandListManager.Release();

		// Release sampler manager
		// D6: guard GetApp() — m_SamplerManager may not be initialized on pre-device Init-fail.
		if (m_SamplerManager.GetApp())
			m_SamplerManager.Release();

		// Release memory manager
		m_MemoryManager.Release();

		// Release descriptor set layout container
		m_DescriptorSetLayoutContainer.Release();

		// Destroy device
		if (m_Device)
		{
			// D2: vkDeviceWaitIdle returns VkResult → can throw vk::SystemError (device-lost,
			// out-of-device/host-memory, unknown, validation-failed; e.g. during teardown after a GPU
			// fault). Per-step catch so device destroy still runs below
			// (an uncaught throw here would skip m_Device.destroy() → leak, and m_Released is already
			// true so a second Release() would early-return leaving it half-torn-down).
			try
			{
				m_Device.waitIdle();
			}
			catch (vk::SystemError const& e)
			{
				CA_LOG_WARN("RenderBackend_Vulkan: Release() device.waitIdle threw ({}); continuing", e.what());
			}
			catch (...)
			{
				CA_LOG_WARN("RenderBackend_Vulkan: Release() device.waitIdle threw unknown; continuing");
			}
			m_Device.destroy();
			m_Device = nullptr;
		}

		// Destroy debug messenger
		if (m_DebugMessenger)
		{
			m_VulkanInstance.destroyDebugUtilsMessengerEXT(m_DebugMessenger);
			m_DebugMessenger = nullptr;
		}

		// Destroy instance
		if (m_VulkanInstance)
		{
			m_VulkanInstance.destroy();
			m_VulkanInstance = nullptr;
		}

		CA_LOG_INFO("VulkanRenderBackend released");
	}
	castl::shared_ptr<GPUBuffer> RenderBackend_Vulkan::CreateGPUBuffer(GPUBufferDescriptor const& descriptor, EBufferUsageFlags usageFlags)
	{
		// L1 (design D5, [AUDIT-1]/[AUDIT-7]): object dies → its VMA allocation is released.
		// std::make_shared has no deleter overload (castl::shared_ptr = std::shared_ptr), so a
		// `new` + two-arg-deleter shared_ptr is required. The deleter keeps the concrete
		// VulkanBuffer* (the GPUBuffer interface exposes no Release()), calls Release() to free the
		// allocation, then deletes the object. The L3a sweep in VulkanMemoryManager::Release is
		// complementary: it catches any allocation whose object is still alive at backend teardown.
		VulkanBuffer* raw = new VulkanBuffer();
		InitSubObj(raw);
		raw->Init(descriptor, usageFlags);
		auto owned = castl::shared_ptr<GPUBuffer>(raw, [](VulkanBuffer* p) { p->Release(); delete p; });
		raw->m_RecordingOwner = owned;
		RegisterResource(*raw, usageFlags);
		return owned;
	}
	castl::shared_ptr<GPUTexture> RenderBackend_Vulkan::CreateGPUTexture(GPUTextureDescriptor const& inDescriptor, ETextureAccessTypeFlags accessType)
	{
		auto owned = castl::shared_ptr<VulkanTexture>(new VulkanTexture(), [](VulkanTexture* p) { p->Release(); delete p; });
		InitSubObj(owned.get());
		owned->Init(inDescriptor, accessType);
		if (!owned->GetImage() || !owned->GetImageView()) return nullptr;
		owned->m_RecordingOwner = owned;
		RegisterResource(*owned, accessType);
		return owned;
	}
	castl::shared_ptr<ShaderStruct> RenderBackend_Vulkan::CreateShaderStruct(cacore::NameHash const& structType)
	{
		auto ref = ShaderReference::Parse(structType.Get());
		auto version = AcquireShaderLibrary(ref.library);
		if (!version) return nullptr;
		auto layout = ResolveShaderLayoutAt(version, ref.entry);
		if (layout) return CreateShaderStructAt(layout);
		auto const& structs = FindLibrary(version)->m_ShaderStructs;
		auto found = structs.find(ref.entry);
		if (found == structs.end()) return nullptr;
		auto shaderStruct = castl::make_shared<VulkanShaderStruct>();
		InitSubObj(shaderStruct.get());
		shaderStruct->Init(&found->second);
		AttachLayout(*shaderStruct, this, ref.library, {}, version);
		return shaderStruct;
	}

	castl::shared_ptr<ShaderStruct> RenderBackend_Vulkan::CreateShaderStructAt(ShaderLayoutRef const& layout)
	{
		if (!layout || !OwnsShaderLibrary(layout.generation) || layout.generation->name != layout.library ||
			layout.layout.get() != FindTargetLayoutAt(layout.generation, layout.module))
			throw std::invalid_argument(layout.library + "::" + layout.module + " stale or foreign shader layout");
		auto const& node = layout.Root();
		if (node.kind != "struct" || node.path.starts_with("entries."))
			throw std::invalid_argument(node.path + " not a parameter type");
		auto const* library = FindLibrary(layout.generation);
		auto module = std::filesystem::path(layout.module).replace_extension();
		auto const& structs = library->m_ShaderFiles.at(module).reflectionData.m_ShaderStructs;
		auto found = structs.find(node.typeName.c_str());
		if (found == structs.end()) throw std::invalid_argument(node.path + " is not a published shader block");
		auto const* pData = &found->second;
		auto shaderStruct = castl::make_shared<VulkanShaderStruct>();
		InitSubObj(shaderStruct.get());
		shaderStruct->Init(pData);
		AttachLayout(*shaderStruct, this, layout.library, layout);
		return shaderStruct;
	}

	// csharp-render-shader-constants 任务 1.1：未命中返回空指针且不打断。这里**故意**不调
	// `ShaderLibrary::GetShaderStruct` / `GetShaderRootStruct`：它们未命中先执行 `CA_LOG_ERR_BREAK`。
	ShaderCompilerSlang::ShaderStructData const* RenderBackend_Vulkan::FindShaderStructData(
		cacore::NameHash const& structType)
	{
		auto ref = ShaderReference::Parse(structType.Get());
		auto version = AcquireShaderLibrary(ref.library);
		auto* library = FindLibrary(version);
		if (!library) return nullptr;
		auto found = library->m_ShaderStructs.find(ref.entry);
		return found == library->m_ShaderStructs.end() ? nullptr : StableStruct(version, &found->second);
	}

	ShaderCompilerSlang::ShaderStructData const* RenderBackend_Vulkan::FindShaderRootStructData(
		cacore::PathHash const& shaderPath)
	{
		auto ref = ShaderReference::Parse(shaderPath.Get());
		auto version = AcquireShaderLibrary(ref.library);
		auto* library = FindLibrary(version);
		if (!library) return nullptr;
		auto found = library->m_ShaderRootStructs.find(ref.entry);
		return found == library->m_ShaderRootStructs.end() ? nullptr : StableStruct(version, &found->second);
	}

	VulkanShaderFileInfo const* RenderBackend_Vulkan::GetShaderFileInfo(
		ShaderInfo const& shaderInfo, ShaderLibraryVersion const& version) const
	{
		auto ref = ShaderReference::Parse(shaderInfo.path.Get());
		if (!version || ref.library != version->name) return nullptr;
		auto* library = FindLibrary(version);
		if (!library) return nullptr;
		auto found = library->m_ShaderFiles.find(ref.entry);
		return found == library->m_ShaderFiles.end() ? nullptr : &found->second;
	}
	castl::shared_ptr<WindowHandle> RenderBackend_Vulkan::GetWindowHandle(castl::shared_ptr<cawindow::IWindow> window)
	{
		if (!window)
			return nullptr;

		// Check for existing handle
		auto it = m_WindowHandles.find(window.get());
		if (it != m_WindowHandles.end())
		{
			auto existing = it->second.lock();
			if (existing)
				return existing;
		}

		// Create new handle
		auto windowHandle = castl::make_shared<VulkanWindowHandle>();
		InitSubObj(windowHandle.get());
		windowHandle->Init(window);
		windowHandle->m_RecordingOwner = windowHandle;
		RegisterResource(*windowHandle, ETextureAccessTypeFlags(ETextureAccessType::eRT));

		m_WindowHandles[window.get()] = windowHandle;
		return windowHandle;
	}
	void RenderBackend_Vulkan::WaitIdle()
	{
		graph_probe::Span idle(CA_GRAPH_STAGE("idle"));
		std::unique_lock lock(m_GraphExecutionMutex);
		m_Device.waitIdle();
		ReleaseCompletedGraphContexts();
		RetireShaderCaches();
	}

	// The caller holds the submission lock and has already waited for the device.
	void RenderBackend_Vulkan::ReleaseCompletedGraphContexts()
	{
		auto mutation = m_MemoryStats.Mutate();
		for (auto& frame : m_DeferredGraphs)
		{
			if (frame.executor)
			{
				frame.executor->ReleaseCompleted(frame.points);
				GS_EVENT("retire slot=%llu device=%llu gen=%llu direct=%llu compute=%llu",
					gs_trace::id(&frame - m_DeferredGraphs.data()), gs_trace::id(this), gs_trace::id(frame.points.generation),
					gs_trace::id(frame.points.Value(EGPUQueueType::eDirect)), gs_trace::id(frame.points.Value(EGPUQueueType::eCompute)));
			}
			frame = {};
		}
	}

	bool RenderBackend_Vulkan::AnyWindowRunning()
	{
		for (auto it = m_WindowHandles.begin(); it != m_WindowHandles.end(); )
		{
			auto handle = it->second.lock();
			if (!handle)
			{
				// Remove expired handles
				it = m_WindowHandles.erase(it);
			}
			else if (handle->IsValid())
			{
				return true;
			}
			else
			{
				++it;
			}
		}
		return false;
	}
}

// --- Cross-frame cache methods (moved from VulkanGraphExecutor) ---

namespace graphics_backend
{

RenderBackend_Vulkan::ShaderCache::ShaderCache(RenderBackend_Vulkan& backend, ShaderLibraryVersion const& version)
	: generation(version)
{
	backend.InitSubObj(&graphics);
	graphics.Init();
	backend.InitSubObj(&graphicsCache);
	graphicsCache.Init();
}

RenderBackend_Vulkan::ShaderCache::~ShaderCache()
{
	graphicsCache.Release();
	graphics.Release();
}

RenderBackend_Vulkan::ShaderCache& RenderBackend_Vulkan::GetShaderCache(ShaderLibraryVersion const& version)
{
	if (!OwnsShaderLibrary(version)) throw std::invalid_argument("Missing or foreign Vulkan shader version");
	return m_ShaderCaches.try_emplace(version->id, *this, version).first->second;
}

void RenderBackend_Vulkan::RetireShaderCaches()
{
	std::erase_if(m_ShaderCaches, [](auto const& pair) { return pair.second.generation.expired(); });
}

vk::Pipeline RenderBackend_Vulkan::GetOrCreateComputePipeline(ShaderLibraryVersion const& version,
	cacore::PathHash const& path, vk::ComputePipelineCreateInfo const& createInfo)
{
	// Each immutable module maps an entry point to a single program and layout.
	auto& compute = GetShaderCache(version).compute;
	auto key = std::make_pair(std::string(path.Get()), std::string(createInfo.stage.pName));
	auto it = compute.find(key);
	if (it != compute.end()) return it->second.get();

	auto result = m_Device.createComputePipelineUnique(m_PipelineCache, createInfo);
	if (result.result != vk::Result::eSuccess || !result.value)
		throw std::runtime_error("Vulkan compute pipeline creation failed");
	return compute.emplace(std::move(key), std::move(result.value)).first->second.get();
}

vk::ShaderModule RenderBackend_Vulkan::GetOrCreateShaderModule(ShaderLibraryVersion const& version, cahash::sha256_hash::result_type const& programHash)
{
	auto& cache = GetShaderCache(version).modules;
	auto it = cache.find(programHash);
	if (it != cache.end())
		return it->second.get();

	if (p_ResourceManager == nullptr)
		return vk::ShaderModule(nullptr);

	auto shaderLibrary = FindLibrary(version);
	if (shaderLibrary == nullptr)
		return vk::ShaderModule(nullptr);

	VulkanShaderCode const* shaderCode = shaderLibrary->GetShaderCode(programHash);
	if (shaderCode == nullptr || shaderCode->spirvCode.empty())
		return vk::ShaderModule(nullptr);

	vk::ShaderModuleCreateInfo moduleInfo{};
	moduleInfo.codeSize = shaderCode->spirvCode.size() * sizeof(uint32_t);
	moduleInfo.pCode = shaderCode->spirvCode.data();

	try
	{
		auto shaderModule = m_Device.createShaderModuleUnique(moduleInfo);
#ifndef NDEBUG
		std::string smName = "ShaderMod:" + std::to_string(reinterpret_cast<uintptr_t>(static_cast<VkShaderModule>(*shaderModule)));
		SetVKObjectDebugName(m_Device, *shaderModule, smName.c_str());
#endif
		return cache.emplace(programHash, std::move(shaderModule)).first->second.get();
	}
	catch (vk::SystemError const& e)
	{
		CA_LOG_ERR("RenderBackend_Vulkan: Failed to create shader module: {}", e.what());
		return vk::ShaderModule(nullptr);
	}
}

vk::DescriptorSetLayout RenderBackend_Vulkan::GetOrCreateDescriptorSetLayout(ShaderLibraryVersion const& version, VulkanDescriptorSetLayoutInfo const& setLayoutInfo)
{
	size_t hash = setLayoutInfo.GetHash();
	auto& cache = GetShaderCache(version).setLayouts;
	auto it = cache.find(hash);
	if (it != cache.end())
		return it->second.get();

	castl::vector<vk::DescriptorSetLayoutBinding> vkBindings;
	auto createInfo = setLayoutInfo.GetCreateInfo(vkBindings);

	try
	{
		auto layout = m_Device.createDescriptorSetLayoutUnique(createInfo);
		return cache.emplace(hash, std::move(layout)).first->second.get();
	}
	catch (vk::SystemError const& e)
	{
		CA_LOG_ERR("RenderBackend_Vulkan: Failed to create descriptor set layout: {}", e.what());
		return vk::DescriptorSetLayout(nullptr);
	}
}

vk::PipelineLayout RenderBackend_Vulkan::GetOrCreatePipelineLayout(ShaderLibraryVersion const& version, VulkanShaderResourceBindingInfo const& bindingInfo)
{
	size_t hash = 0;
	for (auto const& setLayoutInfo : bindingInfo.setLayoutInfos)
	{
		hash = cacore::hash_combine(hash, setLayoutInfo.setIndex);
		for (auto const& binding : setLayoutInfo.bindings)
		{
			hash = cacore::hash_combine(hash, binding.descriptorType);
			hash = cacore::hash_combine(hash, binding.binding);
			hash = cacore::hash_combine(hash, binding.descriptorCount);
			hash = cacore::hash_combine(hash, binding.stageFlags);
		}
	}

	auto& cache = GetShaderCache(version).pipelineLayouts;
	auto it = cache.find(hash);
	if (it != cache.end())
		return it->second.get();

	castl::vector<VulkanDescriptorSetLayoutInfo const*> sortedSetLayouts;
	sortedSetLayouts.reserve(bindingInfo.setLayoutInfos.size());
	for (auto const& setLayoutInfo : bindingInfo.setLayoutInfos)
		sortedSetLayouts.push_back(&setLayoutInfo);
	castl::sort(sortedSetLayouts.begin(), sortedSetLayouts.end(),
		[](VulkanDescriptorSetLayoutInfo const* a, VulkanDescriptorSetLayoutInfo const* b)
		{ return a->setIndex < b->setIndex; });

	castl::vector<vk::DescriptorSetLayout> setLayouts;
	for (auto const* pSetLayoutInfo : sortedSetLayouts)
	{
		// pSetLayouts is indexed by descriptor set number. Empty spaces
		// still need a layout even though there is no set to allocate/bind.
		if (pSetLayoutInfo->setIndex >= m_DeviceLimits.maxBoundDescriptorSets ||
			pSetLayoutInfo->setIndex < setLayouts.size())
			throw std::invalid_argument("Invalid Vulkan descriptor set index");
		while (setLayouts.size() < pSetLayoutInfo->setIndex)
		{
			auto empty = GetOrCreateDescriptorSetLayout(version, {});
			if (!empty) return vk::PipelineLayout(nullptr);
			setLayouts.push_back(empty);
		}
		auto layout = GetOrCreateDescriptorSetLayout(version, *pSetLayoutInfo);
		if (!layout) return vk::PipelineLayout(nullptr);
		setLayouts.push_back(layout);
	}

	vk::PipelineLayoutCreateInfo pipelineLayoutInfo{};
	pipelineLayoutInfo.setLayoutCount = static_cast<uint32_t>(setLayouts.size());
	pipelineLayoutInfo.pSetLayouts = setLayouts.data();

	try
	{
		auto pipelineLayout = m_Device.createPipelineLayoutUnique(pipelineLayoutInfo);
#ifndef NDEBUG
		std::string plName = "PipelineLayout:" + std::to_string(hash);
		SetVKObjectDebugName(m_Device, *pipelineLayout, plName.c_str());
#endif
		return cache.emplace(hash, std::move(pipelineLayout)).first->second.get();
	}
	catch (vk::SystemError const& e)
	{
		CA_LOG_ERR("RenderBackend_Vulkan: Failed to create pipeline layout: {}", e.what());
		return vk::PipelineLayout(nullptr);
	}
}

vk::RenderPass RenderBackend_Vulkan::GetOrCreateRenderPass(RenderPassCacheKey const& key)
{
	size_t hash = 0;
	for (auto const& fmt : key.colorFormats)
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(fmt));
	if (key.hasDepth)
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(key.depthFormat));
	hash = cacore::hash_combine(hash, key.hasDepth);
	for (auto op : key.loadOps) hash = cacore::hash_combine(hash, static_cast<uint32_t>(op));
	for (auto op : key.storeOps) hash = cacore::hash_combine(hash, static_cast<uint32_t>(op));

	auto it = m_RenderPassCache.find(hash);
	if (it != m_RenderPassCache.end())
		return it->second;

	castl::vector<vk::AttachmentDescription> attachments;
	castl::vector<vk::AttachmentReference> colorRefs;
	vk::AttachmentReference depthRef{};

	for (size_t i = 0; i < key.colorFormats.size(); ++i)
	{
		vk::AttachmentDescription attachment{};
		attachment.format = key.colorFormats[i];
		attachment.samples = vk::SampleCountFlagBits::e1;
		attachment.loadOp = key.loadOps[i];
		attachment.storeOp = key.storeOps[i];
		attachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
		attachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
		attachment.initialLayout = vk::ImageLayout::eColorAttachmentOptimal;
		attachment.finalLayout = vk::ImageLayout::eColorAttachmentOptimal;
		attachments.push_back(attachment);
		colorRefs.push_back({ static_cast<uint32_t>(i), vk::ImageLayout::eColorAttachmentOptimal });
	}

	if (key.hasDepth)
	{
		vk::AttachmentDescription depthAttachment{};
		depthAttachment.format = key.depthFormat;
		depthAttachment.samples = vk::SampleCountFlagBits::e1;
		depthAttachment.loadOp = key.loadOps[key.colorFormats.size()];
		depthAttachment.storeOp = key.storeOps[key.colorFormats.size()];
		bool const hasStencil =
			key.depthFormat == vk::Format::eD24UnormS8Uint ||
			key.depthFormat == vk::Format::eD32SfloatS8Uint ||
			key.depthFormat == vk::Format::eD16UnormS8Uint;
		depthAttachment.stencilLoadOp = hasStencil ? depthAttachment.loadOp : vk::AttachmentLoadOp::eDontCare;
		depthAttachment.stencilStoreOp = hasStencil ? depthAttachment.storeOp : vk::AttachmentStoreOp::eDontCare;
		depthAttachment.initialLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
		depthAttachment.finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
		attachments.push_back(depthAttachment);
		depthRef.attachment = static_cast<uint32_t>(attachments.size() - 1);
		depthRef.layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
	}

	vk::SubpassDescription subpass{};
	subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
	subpass.colorAttachmentCount = static_cast<uint32_t>(colorRefs.size());
	subpass.pColorAttachments = colorRefs.data();
	if (key.hasDepth)
		subpass.pDepthStencilAttachment = &depthRef;

	vk::RenderPassCreateInfo renderPassInfo{};
	renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
	renderPassInfo.pAttachments = attachments.data();
	renderPassInfo.subpassCount = 1;
	renderPassInfo.pSubpasses = &subpass;

	auto renderPass = m_Device.createRenderPassUnique(renderPassInfo);
#ifdef CA_SHADER_LIFETIME_PROBES
	if (transient_interval_trace::enabled())
	{
		auto const rp = gs_trace::id(static_cast<VkRenderPass>(*renderPass));
		IV_EVENT("rp_create rp=%llu attachments=%u", rp, renderPassInfo.attachmentCount);
		for (uint32_t i = 0; i < renderPassInfo.attachmentCount; ++i)
		{
			auto const& a = renderPassInfo.pAttachments[i];
			IV_EVENT("rp_attachment rp=%llu slot=%u format=%u samples=%u load=%u store=%u stencilLoad=%u stencilStore=%u initial=%u final=%u",
				rp, i, unsigned(a.format), unsigned(a.samples), unsigned(a.loadOp), unsigned(a.storeOp),
				unsigned(a.stencilLoadOp), unsigned(a.stencilStoreOp), unsigned(a.initialLayout), unsigned(a.finalLayout));
		}
		for (uint32_t s = 0; s < renderPassInfo.subpassCount; ++s)
		{
			auto const& sub = renderPassInfo.pSubpasses[s];
			for (uint32_t i = 0; i < sub.colorAttachmentCount; ++i)
				IV_EVENT("rp_color rp=%llu subpass=%u slot=%u attachment=%u layout=%u", rp, s, i,
					sub.pColorAttachments[i].attachment, unsigned(sub.pColorAttachments[i].layout));
		}
	}
#endif
#ifndef NDEBUG
	std::string rpName = "RenderPass:" + std::to_string(key.colorFormats.size()) + "c" + (key.hasDepth ? "+d" : "");
	SetVKObjectDebugName(m_Device, *renderPass, rpName.c_str());
#endif
	m_RenderPassCache.emplace(hash, *renderPass);
	return renderPass.release();
}

#ifdef CA_SHADER_LIFETIME_PROBES
static thread_local unsigned framebufferCountdown = 0;
extern "C" __declspec(dllexport) bool FailFramebufferCreationForTest(unsigned ordinal) noexcept
{
	if (!gs_trace::enabled() || !ordinal || framebufferCountdown) return false;
	framebufferCountdown = ordinal;
	return true;
}
#endif

vk::UniqueFramebuffer RenderBackend_Vulkan::CreateFramebuffer(vk::FramebufferCreateInfo const& info, bool graphOwned)
{
	GS_EVENT("fb_attempt width=%u height=%u", info.width, info.height);
#ifdef CA_SHADER_LIFETIME_PROBES
	if (framebufferCountdown && !--framebufferCountdown)
	{
		GS_EVENT("fb_inject width=%u height=%u", info.width, info.height);
		throw vk::OutOfDeviceMemoryError("Injected framebuffer creation failure");
	}
#endif
	auto framebuffer = m_Device.createFramebufferUnique(info);
#if defined(CA_SHADER_LIFETIME_PROBES)
	if (framebuffer && gs_trace::enabled())
		for (uint32_t i = 0; i < info.attachmentCount; ++i)
			GS_EVENT("fb_bind fb=%llu view=%llu index=%u owned=%u",
				gs_trace::id(static_cast<VkFramebuffer>(*framebuffer)),
				gs_trace::id(static_cast<VkImageView>(info.pAttachments[i])), i, unsigned(graphOwned));
#endif
	return framebuffer;
}

vk::Framebuffer RenderBackend_Vulkan::GetOrCreateFramebuffer(vk::RenderPass renderPass,
	castl::vector<vk::ImageView> const& attachments, uint32_t width, uint32_t height,
	castl::vector<VulkanFramebufferRegistration>& inserted)
{
	size_t hash = 0;
	hash = cacore::hash_combine(hash, reinterpret_cast<uintptr_t>(static_cast<VkRenderPass>(renderPass)));
	for (auto const& view : attachments)
		hash = cacore::hash_combine(hash, reinterpret_cast<uintptr_t>(static_cast<VkImageView>(view)));
	hash = cacore::hash_combine(hash, width);
	hash = cacore::hash_combine(hash, height);

	std::lock_guard lock(m_FramebufferMutex);
	auto const [first, last] = m_FramebufferCache.equal_range(hash);
	for (auto it = first; it != last; ++it)
	{
		auto const& entry = it->second;
		if (entry.pass == renderPass && entry.width == width && entry.height == height && entry.views == attachments)
		{
			GS_EVENT("fb_hit width=%u height=%u fb=%llu", width, height, gs_trace::id(static_cast<VkFramebuffer>(entry.handle)));
			return entry.handle;
		}
	}

	vk::FramebufferCreateInfo framebufferInfo{};
	framebufferInfo.renderPass = renderPass;
	framebufferInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
	framebufferInfo.pAttachments = attachments.data();
	framebufferInfo.width = width;
	framebufferInfo.height = height;
	framebufferInfo.layers = 1;

	auto framebuffer = CreateFramebuffer(framebufferInfo, false);
	if (!framebuffer) return {};
#ifndef NDEBUG
	std::string fbName = "Framebuf:" + std::to_string(width) + "x" + std::to_string(height);
	SetVKObjectDebugName(m_Device, *framebuffer, fbName.c_str());
#endif
	VulkanFramebufferRegistration const token{hash, *framebuffer};
	inserted.push_back(token);
	m_FramebufferCache.emplace(hash, CachedFramebuffer{renderPass, attachments, width, height, *framebuffer});
	framebuffer.release(); // cache now owns the native object
	try
	{
		for (auto view : attachments)
			m_FramebufferUsers.emplace(static_cast<VkImageView>(view), token);
	}
	catch (...)
	{
		RemoveCachedFramebuffer(token, 3);
		throw;
	}
	return token.handle;
}

// All callers hold the framebuffer lock. Remove every attachment dependency before publishing reuse.
void RenderBackend_Vulkan::RemoveCachedFramebuffer(VulkanFramebufferRegistration token, unsigned reason, vk::ImageView cause) noexcept
{
	auto const [first, last] = m_FramebufferCache.equal_range(token.hash);
	auto it = std::find_if(first, last, [&](auto const& item) { return item.second.handle == token.handle; });
	if (it == last) return;
	for (auto view : it->second.views)
	{
		auto [user, end] = m_FramebufferUsers.equal_range(static_cast<VkImageView>(view));
		while (user != end)
			if (user->second == token) user = m_FramebufferUsers.erase(user);
			else ++user;
	}
	m_Device.destroyFramebuffer(token.handle);
	GS_EVENT("fb_destroy fb=%llu reason=%u view=%llu", gs_trace::id(static_cast<VkFramebuffer>(token.handle)),
		reason, gs_trace::id(static_cast<VkImageView>(cause)));
	if (reason == 3) GS_EVENT("fb_rollback");
	m_FramebufferCache.erase(it);
}

void RenderBackend_Vulkan::InvalidateFramebuffers(vk::ImageView view) noexcept
{
	std::lock_guard lock(m_FramebufferMutex);
	for (;;)
	{
		auto it = m_FramebufferUsers.find(static_cast<VkImageView>(view));
		if (it == m_FramebufferUsers.end()) break;
		RemoveCachedFramebuffer(it->second, 2, view);
	}
}

// Graph execution is serialized. No earlier graph could use a cache miss
// recorded by this executor and none of its commands reached a queue.
void RenderBackend_Vulkan::RollbackFramebuffers(castl::vector<VulkanFramebufferRegistration> const& inserted) noexcept
{
	std::lock_guard lock(m_FramebufferMutex);
	for (auto token : inserted)
		RemoveCachedFramebuffer(token, 3);
}

void RenderBackend_Vulkan::ClearFramebufferCache()
{
	std::lock_guard lock(m_FramebufferMutex);
	if (m_FramebufferCache.empty())
		return;
	m_FramebufferUsers.clear();
	for (auto const& [hash, entry] : m_FramebufferCache)
	{
		m_Device.destroyFramebuffer(entry.handle);
		GS_EVENT("fb_destroy fb=%llu reason=4 view=0", gs_trace::id(static_cast<VkFramebuffer>(entry.handle)));
	}
	m_FramebufferCache.clear();
	CA_LOG_INFO("RenderBackend_Vulkan: Framebuffer cache cleared");
}

	// --- add-render-readback: Vulkan GPU→host async readback ---

	// Shared state between VulkanReadbackToken and RenderBackend_Vulkan::m_InFlightReadbacks.
	// Lock hierarchy (strict, prevents ABBA deadlocks):
	//   RenderBackend_Vulkan::m_GraphExecutionMutex -> m_GraphDeviceLifetime -> state.mutex
	// Blocking waits run outside both m_GraphExecutionMutex and state.mutex.
	struct VulkanAsyncReadbackState
	{
		std::mutex mutex;
		RenderBackend_Vulkan* backend = nullptr;
		vk::Device device{};
		bool useTimeline = false;
		GPUCompletionSet completionPoints{};
		vk::Fence fence{};
		vk::CommandBuffer cmdBuffer{};
		vk::Buffer stagingBuffer{};
		VmaAllocation stagingAlloc = VK_NULL_HANDLE;
		VmaAllocationInfo stageInfo{};
		castl::shared_ptr<GPUTexture> sourceImage;
		castl::shared_ptr<GPUBuffer> sourceBuffer;
		std::span<uint8_t> dst;
		uint64_t byteSize = 0;
		bool filled = false;
		bool failed = false;
		bool released = false;
		uint32_t activeFenceWaiters = 0;
		std::condition_variable fenceWaitCv;

		VulkanAsyncReadbackState(RenderBackend_Vulkan* owner, std::span<uint8_t> target)
			: backend(owner), dst(target) {}

		~VulkanAsyncReadbackState()
		{
			Reset();
		}

		bool IsReady()
		{
			RenderBackend_Vulkan* owner = nullptr;
			bool timeline = false;
			GPUCompletionSet points{};
			{
				std::lock_guard lock(mutex);
				if (filled) return true;
				if (failed || released || !backend) return false;
				owner = backend;
				timeline = useTimeline;
				points = completionPoints;
			}
			if (timeline)
			{
				return owner->WaitGraphPoints(points, 0) == GPUWaitStatus::Complete;
			}
			return owner->QueryReadbackFence(*this);
		}

		void Wait()
		{
			RenderBackend_Vulkan* owner = nullptr;
			bool timeline = false;
			GPUCompletionSet points{};
			{
				std::lock_guard lock(mutex);
				if (filled || failed || released || !backend) return;
				owner = backend;
				timeline = useTimeline;
				points = completionPoints;
			}
			bool waitOk = true;
			if (timeline)
			{
				waitOk = (owner->WaitGraphPoints(points, UINT64_MAX) == GPUWaitStatus::Complete);
			}
			else
			{
				waitOk = owner->WaitReadbackFence(*this);
			}
			owner->CompleteAsyncReadback(*this, true, waitOk);
		}

		void Reset() noexcept
		{
			RenderBackend_Vulkan* owner = nullptr;
			bool timeline = false;
			GPUCompletionSet points{};
			{
				std::lock_guard lock(mutex);
				if (filled || failed || released || !backend) return;
				owner = backend;
				timeline = useTimeline;
				points = completionPoints;
			}
			bool waitOk = true;
			if (timeline)
			{
				try { waitOk = (owner->WaitGraphPoints(points, UINT64_MAX) == GPUWaitStatus::Complete); }
				catch (...) { waitOk = false; }
			}
			else
			{
				waitOk = owner->WaitReadbackFence(*this);
			}
			owner->CompleteAsyncReadback(*this, false, waitOk);
		}
	};

	bool RenderBackend_Vulkan::QueryReadbackFence(VulkanAsyncReadbackState& state) noexcept
	{
		std::shared_lock lifetime(m_GraphDeviceLifetime);
		std::lock_guard stateLock(state.mutex);
		if (state.filled) return true;
		if (m_Released || state.failed || state.released || !state.fence || !m_Device) return false;
		try
		{
			return m_Device.getFenceStatus(state.fence) == vk::Result::eSuccess;
		}
		catch (...)
		{
			return false;
		}
	}

	bool RenderBackend_Vulkan::WaitReadbackFence(VulkanAsyncReadbackState& state) noexcept
	{
		std::shared_lock lifetime(m_GraphDeviceLifetime);
		vk::Fence localFence{};
		vk::Device localDevice{};
		{
			std::lock_guard stateLock(state.mutex);
			if (state.filled) return true;
			if (m_Released || state.failed || state.released || !state.fence || !m_Device) return false;
			++state.activeFenceWaiters;
			localFence = state.fence;
			localDevice = m_Device;
		}
		bool waitOk = false;
		try
		{
			waitOk = (localDevice.waitForFences(localFence, VK_TRUE, UINT64_MAX) == vk::Result::eSuccess);
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("VulkanReadbackToken waitForFences failed: {}", e.what());
			waitOk = false;
		}
		catch (...)
		{
			waitOk = false;
		}
		{
			std::lock_guard stateLock(state.mutex);
			if (state.activeFenceWaiters > 0) --state.activeFenceWaiters;
			if (state.activeFenceWaiters == 0) state.fenceWaitCv.notify_all();
		}
		return waitOk;
	}

	void RenderBackend_Vulkan::RegisterAsyncReadbackLocked(std::shared_ptr<VulkanAsyncReadbackState> const& state)
	{
		std::erase_if(m_InFlightReadbacks, [](auto const& weak) { return weak.expired(); });
		m_InFlightReadbacks.push_back(state);
	}

	void RenderBackend_Vulkan::CompleteAsyncReadback(VulkanAsyncReadbackState& state, bool copyToDst, bool waitOk) noexcept
	{
		std::unique_lock submissionLock(m_GraphExecutionMutex);
		std::unique_lock stateLock(state.mutex);
		if (state.released || state.filled || state.failed)
			return;
		if (m_Released)
		{
			state.released = true;
			state.backend = nullptr;
			return;
		}
		if (!waitOk)
		{
			// GPU wait was not confirmed complete: quarantine all in-flight handles/resources
			// until RenderBackend_Vulkan::Release() drains the device to avoid GPU UAF / VUID violations.
			CA_LOG_ERR("VulkanReadbackToken GPU wait failed; quarantining in-flight readback resources until release");
			state.failed = true;
			state.released = true;
			m_QuarantinedReadbacks.push_back(QuarantinedReadback{
				state.fence,
				state.cmdBuffer,
				state.stagingBuffer,
				state.stagingAlloc,
				std::move(state.sourceImage),
				std::move(state.sourceBuffer),
			});
			state.fence = nullptr;
			state.cmdBuffer = nullptr;
			state.stagingBuffer = nullptr;
			state.stagingAlloc = VK_NULL_HANDLE;
			state.device = nullptr;
			state.backend = nullptr;
			if (m_GraphExecutionFailure == GraphError::None)
				m_GraphExecutionFailure = GraphError::Wait;
			return;
		}
		if (copyToDst)
		{
			if (!state.stagingAlloc || !state.stageInfo.pMappedData)
			{
				CA_LOG_ERR("VulkanReadbackToken::Wait() missing mapped staging allocation");
				state.failed = true;
			}
			else if (state.byteSize > state.dst.size())
			{
				CA_LOG_ERR("VulkanReadbackToken::Wait() dst shrank: {} < {} bytes; skipping write "
					"(contract: keep dst alive & unchanged until Wait() returns)", state.dst.size(), state.byteSize);
				state.failed = true;
			}
			else
			{
				if (auto allocator = m_MemoryManager.GetAllocator())
					vmaInvalidateAllocation(allocator, state.stagingAlloc, 0, state.byteSize);
				memcpy(state.dst.data(), state.stageInfo.pMappedData, static_cast<size_t>(state.byteSize));
				state.filled = true;
			}
		}
		else
		{
			state.released = true;
		}

		// Ensure no concurrent WaitReadbackFence() thread still references state.fence before destroying it.
		if (state.activeFenceWaiters > 0)
			state.fenceWaitCv.wait(stateLock, [&] { return state.activeFenceWaiters == 0; });

		if (state.fence && m_Device)
		{
			try { m_Device.destroyFence(state.fence); } catch (...) {}
			state.fence = nullptr;
		}
		if (state.cmdBuffer && m_CommandListManager.GetApp())
		{
			m_CommandListManager.FreeCommandBuffer(m_CommandListManager.GetGraphicsPool(), state.cmdBuffer);
			state.cmdBuffer = nullptr;
		}
		if (state.stagingAlloc)
		{
			m_MemoryManager.FreeBuffer(state.stagingBuffer, state.stagingAlloc);
			state.stagingBuffer = nullptr;
			state.stagingAlloc = VK_NULL_HANDLE;
		}
		state.sourceImage.reset();
		state.sourceBuffer.reset();
		state.device = nullptr;
		state.backend = nullptr;
	}

	void RenderBackend_Vulkan::DrainInFlightReadbacksLocked() noexcept
	{
		for (auto const& weak : m_InFlightReadbacks)
		{
			auto state = weak.lock();
			if (!state) continue;
			std::lock_guard stateLock(state->mutex);
			state->backend = nullptr;
			if (state->released) continue;
			state->released = true;
			if (state->fence && m_Device)
			{
				try { m_Device.destroyFence(state->fence); } catch (...) {}
				state->fence = nullptr;
			}
			if (state->cmdBuffer && m_CommandListManager.GetApp())
			{
				m_CommandListManager.FreeCommandBuffer(m_CommandListManager.GetGraphicsPool(), state->cmdBuffer);
				state->cmdBuffer = nullptr;
			}
			if (state->stagingAlloc)
			{
				m_MemoryManager.FreeBuffer(state->stagingBuffer, state->stagingAlloc);
				state->stagingBuffer = nullptr;
				state->stagingAlloc = VK_NULL_HANDLE;
			}
			state->sourceImage.reset();
			state->sourceBuffer.reset();
			state->device = nullptr;
		}
		m_InFlightReadbacks.clear();
		for (auto& q : m_QuarantinedReadbacks)
		{
			if (q.fence && m_Device)
			{
				try { m_Device.destroyFence(q.fence); } catch (...) {}
				q.fence = nullptr;
			}
			if (q.cmdBuffer && m_CommandListManager.GetApp())
			{
				m_CommandListManager.FreeCommandBuffer(m_CommandListManager.GetGraphicsPool(), q.cmdBuffer);
				q.cmdBuffer = nullptr;
			}
			if (q.stagingAlloc)
			{
				m_MemoryManager.FreeBuffer(q.stagingBuffer, q.stagingAlloc);
				q.stagingBuffer = nullptr;
				q.stagingAlloc = VK_NULL_HANDLE;
			}
			q.sourceImage.reset();
			q.sourceBuffer.reset();
		}
		m_QuarantinedReadbacks.clear();
	}

	class VulkanReadbackToken : public IReadbackToken
	{
	public:
		explicit VulkanReadbackToken(std::shared_ptr<VulkanAsyncReadbackState> state)
			: m_State(std::move(state)) {}
		~VulkanReadbackToken() override { Reset(); }

		void Wait() override
		{
			if (m_State) m_State->Wait();
		}

		bool IsReady() const override
		{
			return m_State && m_State->IsReady();
		}

		void Reset() override
		{
			if (m_State) m_State->Reset();
		}

	private:
		std::shared_ptr<VulkanAsyncReadbackState> m_State;
	};

	// --- editor-window-panel（⑩ 展示证明）：窗口 backbuffer 呈现前捕获 ---
	//
	// 语义：`Readback(Backbuffer)` 只**登记**请求并返回 token；真正的 GPU 拷贝发生在该窗口
	// `PresentWindows` 调 `CaptureRequestedBackbuffer`（vkQueuePresentKHR 之前）时，调用方顺序是
	// `Readback → 跑一帧（含 Present）→ token->Wait()`。dst 得到的是**格式原生字节序**（B8G8R8A8 → BGRA）。
	class VulkanBackbufferReadbackToken : public IReadbackToken
	{
	public:
		VulkanBackbufferReadbackToken(RenderBackend_Vulkan* backend, castl::shared_ptr<WindowHandle> window,
			std::shared_ptr<BackbufferReadbackState> state)
			: m_Backend(backend), m_Window(std::move(window)), m_State(std::move(state))
		{
		}

		~VulkanBackbufferReadbackToken() override { Reset(); }

		void Wait() override
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			while (!m_State->Ready.load())
			{
				if (m_State->Failed.load())
				{
					CA_LOG_ERR("VulkanBackbufferReadbackToken: {}", m_State->Error);
					return;
				}
				if (std::chrono::steady_clock::now() >= deadline)
				{
					CA_LOG_ERR("VulkanBackbufferReadbackToken: 等待 Present 前捕获超时（需要跑一帧含 Present 的图）");
					return;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		}

		bool IsReady() const override { return m_State->Ready.load(); }

		void Reset() override
		{
			if (m_State && !m_State->Ready.load() && m_Backend != nullptr)
			{
				m_Backend->CancelBackbufferReadback(m_State.get());
			}
		}

	private:
		RenderBackend_Vulkan* m_Backend = nullptr;
		castl::shared_ptr<WindowHandle> m_Window; // 保活：捕获发生在后续帧的 Present 上
		std::shared_ptr<BackbufferReadbackState> m_State;
	};

	std::unique_ptr<IReadbackToken> RenderBackend_Vulkan::BeginBackbufferReadback(ImageHandle const& image,
		std::span<uint8_t> dst)
	{
		VulkanWindowHandle* window = image.GetWindowPtr<VulkanWindowHandle>();
		if (window == nullptr || !window->IsValid())
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(backbuffer) 窗口无效或已释放");
			return nullptr;
		}
		// This is the usage actually selected when creating the swapchain.
		bool const selected = window->SupportsBackbufferTransferSrc();
		bool transferSrc = selected;
#if defined(_DEBUG) && !defined(NDEBUG)
		if (auto flag = std::getenv("CASCADED_READBACK_FORCE_NO_BB_TRANSFER"); flag && std::strcmp(flag, "1") == 0)
			transferSrc = false;
#endif
		CA_LOG_INFO("RenderBackend_Vulkan: Readback(backbuffer) TRANSFER_SRC selected={} effective={} source={}",
		            int(selected), int(transferSrc), selected != transferSrc ? "simulation" : "swapchain");
		if (!transferSrc)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(backbuffer) 被拒绝：缺少 TRANSFER_SRC 用法 source={}",
			           selected != transferSrc ? "simulation" : "swapchain");
			return nullptr;
		}
		auto const& desc = window->GetBackbufferDescriptor();
		uint64_t byteSize = GetImageByteSize(desc.width, desc.height, desc.format);
		if (byteSize == 0)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(backbuffer) 格式 {} 不支持紧凑回读", (int)desc.format);
			return nullptr;
		}
		if (dst.size() < byteSize)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(backbuffer) dst too small: {} < {} bytes", dst.size(), byteSize);
			return nullptr;
		}
		auto state = std::make_shared<BackbufferReadbackState>();
		state->Dst = dst;
		{
			std::lock_guard<std::mutex> lock(m_BackbufferReadbackMutex);
			if (m_BackbufferReadbacks.find(window) != m_BackbufferReadbacks.end())
			{
				CA_LOG_ERR("RenderBackend_Vulkan: Readback(backbuffer) 该窗口已有未完成的捕获请求");
				return nullptr;
			}
			m_BackbufferReadbacks[window] = state;
		}
		CA_LOG_INFO("RenderBackend_Vulkan: 已登记 backbuffer 呈现前捕获（{}x{}，{} 字节）", desc.width, desc.height,
		            byteSize);
		return std::make_unique<VulkanBackbufferReadbackToken>(this, image.GetWindowHandle(), state);
	}

	void RenderBackend_Vulkan::CancelBackbufferReadback(BackbufferReadbackState* state)
	{
		if (state == nullptr)
		{
			return;
		}
		std::lock_guard<std::mutex> lock(m_BackbufferReadbackMutex);
		for (auto it = m_BackbufferReadbacks.begin(); it != m_BackbufferReadbacks.end(); ++it)
		{
			if (it->second.get() == state)
			{
				m_BackbufferReadbacks.erase(it);
				return;
			}
		}
	}

	void RenderBackend_Vulkan::CaptureRequestedBackbuffer(VulkanWindowHandle* window)
	{
		std::shared_ptr<BackbufferReadbackState> state;
		{
			std::lock_guard<std::mutex> lock(m_BackbufferReadbackMutex);
			auto it = m_BackbufferReadbacks.find(window);
			if (it == m_BackbufferReadbacks.end())
			{
				return;
			}
			state = it->second;
			m_BackbufferReadbacks.erase(it);
		}
		auto fail = [&state](std::string const& reason)
		{
			state->Error = reason;
			state->Failed = true;
			CA_LOG_ERR("RenderBackend_Vulkan: backbuffer 呈现前捕获失败：{}", reason);
		};
		if (!window->IsValid())
		{
			fail("窗口无效");
			return;
		}
		if (!window->SupportsBackbufferTransferSrc())
		{
			fail("surface 不支持 TRANSFER_SRC");
			return;
		}
		auto const& desc = window->GetBackbufferDescriptor();
		uint64_t byteSize = GetImageByteSize(desc.width, desc.height, desc.format);
		if (byteSize == 0 || state->Dst.size() < byteSize)
		{
			fail("格式或目标字节数不支持");
			return;
		}
		vk::Image image = window->GetCurrentImage();
		if (!image)
		{
			fail("当前交换链 image 为空（本帧未 acquire）");
			return;
		}
		// 本帧渲染批次已提交但可能未完成：捕获只发生在有请求时，这里同步等完成再拷贝。
		try
		{
			m_Device.waitIdle();
		}
		catch (vk::SystemError const& e)
		{
			fail(std::string("waitIdle 失败：") + e.what());
			return;
		}
		vk::BufferCreateInfo stagingCI{};
		stagingCI.size = byteSize;
		stagingCI.usage = vk::BufferUsageFlagBits::eTransferDst;
		stagingCI.sharingMode = vk::SharingMode::eExclusive;
		VmaAllocationCreateInfo stagingAllocCI{};
		stagingAllocCI.usage = VMA_MEMORY_USAGE_AUTO;
		stagingAllocCI.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
		VmaAllocationInfo stagingInfo{};
		vk::Buffer stagingBuffer{};
		VmaAllocation stagingAlloc = m_MemoryManager.AllocateBuffer(stagingCI, stagingAllocCI, stagingBuffer,
			&stagingInfo, nullptr, gpu_memory::Purpose::Readback);
		if (!stagingBuffer || stagingAlloc == VK_NULL_HANDLE)
		{
			fail("staging buffer 分配失败");
			return;
		}
		vk::Fence fence{};
		try
		{
			fence = m_Device.createFence(vk::FenceCreateInfo{});
		}
		catch (vk::SystemError const& e)
		{
			m_MemoryManager.FreeBuffer(stagingBuffer, stagingAlloc);
			fail(std::string("createFence 失败：") + e.what());
			return;
		}
		vk::CommandBuffer cmd = m_CommandListManager.AllocateCommandBuffer(m_CommandListManager.GetGraphicsPool());
		m_CommandListManager.BeginCommandBuffer(cmd);
		vk::ImageMemoryBarrier toSrc{};
		toSrc.oldLayout = vk::ImageLayout::ePresentSrcKHR;
		toSrc.newLayout = vk::ImageLayout::eTransferSrcOptimal;
		toSrc.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toSrc.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toSrc.image = image;
		toSrc.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
		toSrc.subresourceRange.baseMipLevel = 0;
		toSrc.subresourceRange.levelCount = 1;
		toSrc.subresourceRange.baseArrayLayer = 0;
		toSrc.subresourceRange.layerCount = 1;
		toSrc.srcAccessMask = vk::AccessFlagBits::eMemoryRead;
		toSrc.dstAccessMask = vk::AccessFlagBits::eTransferRead;
		cmd.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer,
		                    vk::DependencyFlags{}, {}, {}, toSrc);
		vk::BufferImageCopy region{};
		region.bufferOffset = 0;
		region.bufferRowLength = 0;
		region.bufferImageHeight = 0;
		region.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
		region.imageSubresource.mipLevel = 0;
		region.imageSubresource.baseArrayLayer = 0;
		region.imageSubresource.layerCount = 1;
		region.imageOffset = vk::Offset3D{ 0, 0, 0 };
		region.imageExtent = vk::Extent3D(desc.width, desc.height, 1);
		cmd.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, stagingBuffer, region);
		CA_LOG_INFO("RenderBackend_Vulkan: backbuffer copyImageToBuffer recorded");
		vk::ImageMemoryBarrier back{};
		back.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
		back.newLayout = vk::ImageLayout::ePresentSrcKHR;
		back.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		back.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		back.image = image;
		back.subresourceRange = toSrc.subresourceRange;
		back.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
		back.dstAccessMask = vk::AccessFlagBits::eNone;
		cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eBottomOfPipe,
		                    vk::DependencyFlags{}, {}, {}, back);
		m_CommandListManager.EndCommandBuffer(cmd);
		try
		{
			m_QueueContext.SubmitCommands(m_QueueContext.GetGraphicsQueueFamily(), 0, cmd, fence);
			m_Device.waitForFences(fence, VK_TRUE, UINT64_MAX);
		}
		catch (vk::SystemError const& e)
		{
			fail(std::string("提交/等待拷贝失败：") + e.what());
		}
		m_Device.destroyFence(fence);
		m_CommandListManager.FreeCommandBuffer(m_CommandListManager.GetGraphicsPool(), cmd);
		if (!state->Failed.load())
		{
			if (stagingInfo.pMappedData == nullptr)
			{
				fail("staging 未映射（pMappedData 为空）");
			}
			else
			{
				memcpy(state->Dst.data(), stagingInfo.pMappedData, static_cast<size_t>(byteSize));
				state->Ready = true;
				CA_LOG_INFO("RenderBackend_Vulkan: backbuffer 呈现前捕获完成（{}x{}，{} 字节）", desc.width, desc.height,
				            byteSize);
			}
		}
		m_MemoryManager.FreeBuffer(stagingBuffer, stagingAlloc);
	}

	std::unique_ptr<IReadbackToken> RenderBackend_Vulkan::Readback(ImageHandle const& image, std::span<uint8_t> dst)
	{
		if (!MatchesResourceOwner(image, this)) return nullptr;
		// editor-window-panel（⑩ 展示证明）：窗口 backbuffer → 登记"Present 前捕获"，由 PresentWindows 执行。
		if (image.GetType() == ImageHandle::ImageType::Backbuffer)
		{
			return BeginBackbufferReadback(image, dst);
		}
		std::unique_lock lock(m_GraphExecutionMutex);
		if (m_Released || m_GraphExecutionFailure != GraphError::None) return nullptr;
		GS_NON_GRAPH_SCOPE();
		// readback is a pure copy; only caller-owned External resources are resolvable here.
		// Internal (graph-local) resources die with the graph executor, and backbuffer readback is
		// explicitly out of scope (non-portable / post-present). Both error out clearly.
		if (image.GetType() != ImageHandle::ImageType::External)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) only supports External resources (got type {}); "
				"graph-internal/backbuffer readback deferred", (int)image.GetType());
			return nullptr;
		}
		VulkanTexture* texture = image.GetTexturePtr<VulkanTexture>();
		if (texture == nullptr)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) null VulkanTexture");
			return nullptr;
		}
		auto const& desc = texture->GetDescriptor();
		uint32_t width = desc.width, height = desc.height;
		// Carrier byte size = the single public source (Common.h). Non-zero means "size computable",
		// NOT "readback accepts it" — acceptability is the support set below.
		uint64_t byteSize = GetImageByteSize(width, height, desc.format);
		if (byteSize == 0)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) format {} unsupported (no compact layout / compressed / unknown)",
				(int)desc.format);
			return nullptr;
		}
		// Depth+stencil multi-aspect (D24S8 / D32S8) has a computable packed size but needs per-aspect /
		// per-plane selection + row alignment, and depth/stencil value interpretation is format semantics
		// (this change does NOT claim readback support). Single-depth D16/D32 (single aspect) IS accepted.
		if (IsDepthStencilFormat(desc.format) && !IsDepthOnlyFormat(desc.format))
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) depth-stencil multi-aspect format {} "
				"unsupported (needs aspect/plane selection + row alignment; single-depth accepted)", (int)desc.format);
			return nullptr;
		}
		if (dst.size() < byteSize)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) dst too small: {} < {} bytes", dst.size(), byteSize);
			return nullptr;
		}
		// Subresource narrowing: the copy below hardcodes {mip0, layer0, 1}; anything else would be
		// silently truncated. Only single-mip / single-layer / non-MSAA / 2D is supported.
		// desc.samples is EMultiSampleCount (enum class, e1=0) — compare against e1, never ==1 />1.
		if (desc.mipLevels > 1 || desc.layers > 1
			|| desc.samples != EMultiSampleCount::e1 || desc.textureType != ETextureType::e2D)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) only supports single-mip/single-layer/non-MSAA/2D "
				"(got mip={} layer={} samples={} type={})",
				desc.mipLevels, desc.layers, (int)desc.samples, (int)desc.textureType);
			return nullptr;
		}

		vk::Image srcImage = texture->GetImage();
		// A SceneView texture has both RT and sampled usage. The most recent graph
		// determines its layout; the creation flags only describe allowed operations.
		auto const state = texture->GetResourceState();
		if (state.queueType != EGPUQueueType::eDirect)
		{
			CA_LOG_ERR("Vulkan image readback requires graphics queue ownership");
			return nullptr;
		}
		bool const tracked = state.imageLayout != vk::ImageLayout::eUndefined;
		auto const srcLayout = tracked ? state.imageLayout : texture->GetCurrentLayout();

		// Image readback transitions layout (srcLayout -> TRANSFER_SRC -> restLayout), so depend on
		// all prior readers and writers (conflict=true).
		auto const deps = texture->GraphAccess().Dependencies(true);
		bool const useTimeline = HasGraphTimeline();
		if (!useTimeline && !deps.Empty())
		{
			if (!PrepareImmediateAccess(lock)) return nullptr;
		}

		// Host staging buffer = TRANSFER_DST (copy target) + HOST_ACCESS_RANDOM (we read bytes back out).
		vk::BufferCreateInfo stagingCI{};
		stagingCI.size = byteSize;
		stagingCI.usage = vk::BufferUsageFlagBits::eTransferDst;
		stagingCI.sharingMode = vk::SharingMode::eExclusive;
		VmaAllocationCreateInfo stagingAllocCI{};
		stagingAllocCI.usage = VMA_MEMORY_USAGE_AUTO;
		stagingAllocCI.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
		VmaAllocationInfo stagingInfo{};
		vk::Buffer stagingBuffer;
		VmaAllocation stagingAlloc = m_MemoryManager.AllocateBuffer(stagingCI, stagingAllocCI, stagingBuffer,
			&stagingInfo, nullptr, gpu_memory::Purpose::Readback);
		if (!stagingBuffer || stagingAlloc == VK_NULL_HANDLE)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) failed to allocate staging buffer");
			return nullptr;
		}

		auto device = m_Device;
		vk::Fence fence{};
		if (!useTimeline)
		{
			try { fence = device.createFence(vk::FenceCreateInfo{}); }
			catch (vk::SystemError const& e)
			{
				CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) createFence failed: {}", e.what());
				m_MemoryManager.FreeBuffer(stagingBuffer, stagingAlloc);
				return nullptr;
			}
		}

		// Record on the GRAPHICS queue (supports all stages, unlike a dedicated transfer family).
		vk::CommandBuffer cmd = m_CommandListManager.AllocateCommandBuffer(m_CommandListManager.GetGraphicsPool());
		m_CommandListManager.BeginCommandBuffer(cmd);

		// Layout barrier: srcLayout -> TRANSFER_SRC_OPTIMAL (the copy reads from it). Producer is the
		// color attachment writer; consumer is the transfer read. We record on graphics queue so
		// COLOR_ATTACHMENT_OUTPUT / all shader stages are valid (dedicated transfer family would not be).
		auto const srcStage = tracked ? state.stageFlags : vk::PipelineStageFlags(vk::PipelineStageFlagBits::eAllCommands);
		auto const srcAccess = tracked ? state.accessFlags : srcLayout == vk::ImageLayout::eUndefined ?
			vk::AccessFlags{} : vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite;
		vk::ImageMemoryBarrier toSrc{};
		toSrc.oldLayout = srcLayout;
		toSrc.newLayout = vk::ImageLayout::eTransferSrcOptimal;
		toSrc.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toSrc.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toSrc.image = srcImage;
		toSrc.subresourceRange.aspectMask = texture->GetImageAspect();
		toSrc.subresourceRange.baseMipLevel = 0;
		toSrc.subresourceRange.levelCount = desc.mipLevels;
		toSrc.subresourceRange.baseArrayLayer = 0;
		toSrc.subresourceRange.layerCount = desc.layers;
		toSrc.srcAccessMask = srcAccess;
		toSrc.dstAccessMask = vk::AccessFlagBits::eTransferRead;
		cmd.pipelineBarrier(srcStage, vk::PipelineStageFlagBits::eTransfer, vk::DependencyFlags{}, {}, {}, toSrc);

		vk::BufferImageCopy region{};
		region.bufferOffset = 0;
		region.bufferRowLength = 0;       // tightly packed
		region.bufferImageHeight = 0;
		region.imageSubresource.aspectMask = texture->GetImageAspect();
		region.imageSubresource.mipLevel = 0;
		region.imageSubresource.baseArrayLayer = 0;
		region.imageSubresource.layerCount = 1;
		region.imageOffset = vk::Offset3D{ 0, 0, 0 };
		region.imageExtent = vk::Extent3D(width, height, 1);
		cmd.copyImageToBuffer(srcImage, vk::ImageLayout::eTransferSrcOptimal, stagingBuffer, region);
		vk::BufferMemoryBarrier host(vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eHostRead,
			VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, stagingBuffer, 0, VK_WHOLE_SIZE);
		cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost,
			{}, {}, host, {});

		// Restore the original layout so the engine's layout registry stays consistent with the GPU
		// state (VUID-vkCmdPipelineBarrier-oldLayout-01197/-01189 — a later barrier must not assume an
		// outdated old layout). A freshly-created (UNDEFINED) RT has no prior valid layout, so rest it
		// in a real state (SHADER_READ_ONLY). Access/stage map to the target layout.
		vk::ImageLayout restLayout = (srcLayout == vk::ImageLayout::eUndefined)
			? vk::ImageLayout::eShaderReadOnlyOptimal : srcLayout;
		auto const restAccess = srcLayout == vk::ImageLayout::eUndefined ?
			vk::AccessFlags(vk::AccessFlagBits::eShaderRead) : srcAccess;
		auto const restStage = srcLayout == vk::ImageLayout::eUndefined ?
			vk::PipelineStageFlags(vk::PipelineStageFlagBits::eAllCommands) : srcStage;
		vk::ImageMemoryBarrier back{};
		back.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
		back.newLayout = restLayout;
		back.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		back.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		back.image = srcImage;
		back.subresourceRange = toSrc.subresourceRange;
		back.srcAccessMask = vk::AccessFlagBits::eTransferRead;
		back.dstAccessMask = restAccess;
		cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, restStage, vk::DependencyFlags{}, {}, {}, back);

		m_CommandListManager.EndCommandBuffer(cmd);

		GPUCompletionSet completionPoints{};
		try
		{
			if (useTimeline)
			{
				vk::SubmitInfo submitInfo{};
				submitInfo.setCommandBuffers(cmd);
				auto const graphicsQueue = m_Device.getQueue(m_QueueContext.GetGraphicsQueueFamily(), 0);
				GPUFencePoint const point = SubmitGraphBatch(graphicsQueue, EGPUQueueType::eDirect,
					submitInfo, vk::Fence{}, deps, false);
				completionPoints.owner = reinterpret_cast<uintptr_t>(this);
				completionPoints.generation = m_GraphGeneration;
				completionPoints.Add(point);
			}
			else
			{
				m_QueueContext.SubmitCommands(m_QueueContext.GetGraphicsQueueFamily(), 0, cmd, fence);
			}
		}
		catch (std::exception const& e)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(image) submit failed: {}", e.what());
			m_CommandListManager.FreeCommandBuffer(m_CommandListManager.GetGraphicsPool(), cmd);
			m_MemoryManager.FreeBuffer(stagingBuffer, stagingAlloc);
			if (fence) device.destroyFence(fence);
			return nullptr;
		}
		texture->SetCurrentLayout(restLayout);
		if (!tracked)
			texture->SetResourceState({restAccess, restStage, restLayout, EGPUQueueType::eDirect, true});
		if (useTimeline)
		{
			texture->GraphAccess().Publish(true, completionPoints);
		}
		auto readbackState = std::make_shared<VulkanAsyncReadbackState>(this, dst);
		readbackState->device = device;
		readbackState->useTimeline = useTimeline;
		readbackState->completionPoints = completionPoints;
		readbackState->fence = fence;
		readbackState->cmdBuffer = cmd;
		readbackState->stagingBuffer = stagingBuffer;
		readbackState->stagingAlloc = stagingAlloc;
		readbackState->stageInfo = stagingInfo;
		readbackState->sourceImage = image.GetExternalManagedTexture();
		readbackState->byteSize = byteSize;
		RegisterAsyncReadbackLocked(readbackState);
		return std::make_unique<VulkanReadbackToken>(std::move(readbackState));
	}

	std::unique_ptr<IReadbackToken> RenderBackend_Vulkan::Readback(BufferHandle const& buffer, std::span<uint8_t> dst)
	{
		if (!MatchesResourceOwner(buffer, this)) return nullptr;
		std::unique_lock lock(m_GraphExecutionMutex);
		if (m_Released || m_GraphExecutionFailure != GraphError::None) return nullptr;
		GS_NON_GRAPH_SCOPE();
		if (buffer.GetType() != BufferHandle::BufferType::External)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(buffer) only supports External resources (got type {}); "
				"graph-internal readback deferred", (int)buffer.GetType());
			return nullptr;
		}
		VulkanBuffer* vbuf = buffer.GetBufferPtr<VulkanBuffer>();
		if (vbuf == nullptr)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(buffer) null VulkanBuffer");
			return nullptr;
		}
		uint64_t byteSize = vbuf->GetDescriptor().SizeInByte();
		if (dst.size() < byteSize)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(buffer) dst too small: {} < {} bytes", dst.size(), byteSize);
			return nullptr;
		}

		auto const writerDeps = vbuf->GraphAccess().Dependencies(false);

		// Host-visible buffer: direct map -> invalidate -> memcpy -> unmap (wait on pending GPU writers outside lock).
		void* pMapped = vbuf->Map();
		if (pMapped)
		{
			if (!writerDeps.Empty())
			{
				if (HasGraphTimeline())
				{
					auto bufHold = buffer.GetExternalManagedBuffer();
					lock.unlock();
					auto const waitStatus = WaitGraphPoints(writerDeps, 10'000'000'000ull);
					lock.lock();
					if (m_Released || m_GraphExecutionFailure != GraphError::None || waitStatus != GPUWaitStatus::Complete)
					{
						vbuf->Unmap();
						return nullptr;
					}
				}
				else if (!PrepareImmediateAccess(lock))
				{
					vbuf->Unmap();
					return nullptr;
				}
			}
			if (auto allocator = m_MemoryManager.GetAllocator(); allocator && vbuf->GetAllocation())
				vmaInvalidateAllocation(allocator, vbuf->GetAllocation(), 0, byteSize);
			memcpy(dst.data(), pMapped, static_cast<size_t>(byteSize));
			vbuf->Unmap();
			auto readbackState = std::make_shared<VulkanAsyncReadbackState>(this, dst);
			readbackState->byteSize = byteSize;
			readbackState->filled = true;
			readbackState->backend = nullptr;
			return std::make_unique<VulkanReadbackToken>(std::move(readbackState));
		}

		if (vbuf->GetResourceState().queueType != EGPUQueueType::eDirect)
		{
			CA_LOG_ERR("Vulkan device-local buffer readback requires graphics queue ownership");
			return nullptr;
		}

		bool const useTimeline = HasGraphTimeline();
		if (!useTimeline && !writerDeps.Empty())
		{
			if (!PrepareImmediateAccess(lock)) return nullptr;
		}

		// Device-local buffer: host staging (TRANSFER_DST) + vkCmdCopyBuffer + timeline/fence.
		vk::Buffer srcBuffer = vbuf->GetBuffer();
		vk::BufferCreateInfo stagingCI{};
		stagingCI.size = byteSize;
		stagingCI.usage = vk::BufferUsageFlagBits::eTransferDst;
		stagingCI.sharingMode = vk::SharingMode::eExclusive;
		VmaAllocationCreateInfo stagingAllocCI{};
		stagingAllocCI.usage = VMA_MEMORY_USAGE_AUTO;
		stagingAllocCI.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
		VmaAllocationInfo stagingInfo{};
		vk::Buffer stagingBuffer;
		VmaAllocation stagingAlloc = m_MemoryManager.AllocateBuffer(stagingCI, stagingAllocCI, stagingBuffer,
			&stagingInfo, nullptr, gpu_memory::Purpose::Readback);
		if (!stagingBuffer || stagingAlloc == VK_NULL_HANDLE)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(buffer) failed to allocate staging buffer");
			return nullptr;
		}

		auto device = m_Device;
		vk::Fence fence{};
		if (!useTimeline)
		{
			try { fence = device.createFence(vk::FenceCreateInfo{}); }
			catch (vk::SystemError const& e)
			{
				CA_LOG_ERR("RenderBackend_Vulkan: Readback(buffer) createFence failed: {}", e.what());
				m_MemoryManager.FreeBuffer(stagingBuffer, stagingAlloc);
				return nullptr;
			}
		}

		vk::CommandBuffer cmd = m_CommandListManager.AllocateCommandBuffer(m_CommandListManager.GetGraphicsPool());
		m_CommandListManager.BeginCommandBuffer(cmd);

		// Make prior writes visible to the copy. Source = the writer stages (vertex/fragment/compute
		// shader storage writes); consumer = transfer read. Recorded on graphics queue (valid there).
		vk::BufferMemoryBarrier barrier{};
		barrier.srcAccessMask = vbuf->GetResourceState().accessFlags;
		barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.buffer = srcBuffer;
		barrier.offset = 0;
		barrier.size = byteSize;
		cmd.pipelineBarrier(
			vk::PipelineStageFlagBits::eAllCommands,
			vk::PipelineStageFlagBits::eTransfer, vk::DependencyFlags{}, {}, barrier, {});

		vk::BufferCopy copy{};
		copy.srcOffset = 0;
		copy.dstOffset = 0;
		copy.size = byteSize;
		cmd.copyBuffer(srcBuffer, stagingBuffer, copy);

		vk::BufferMemoryBarrier host(vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eHostRead,
			VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, stagingBuffer, 0, VK_WHOLE_SIZE);
		cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost,
			{}, {}, host, {});

		m_CommandListManager.EndCommandBuffer(cmd);

		GPUCompletionSet completionPoints{};
		try
		{
			if (useTimeline)
			{
				vk::SubmitInfo submitInfo{};
				submitInfo.setCommandBuffers(cmd);
				auto const graphicsQueue = m_Device.getQueue(m_QueueContext.GetGraphicsQueueFamily(), 0);
				GPUFencePoint const point = SubmitGraphBatch(graphicsQueue, EGPUQueueType::eDirect,
					submitInfo, vk::Fence{}, writerDeps, false);
				completionPoints.owner = reinterpret_cast<uintptr_t>(this);
				completionPoints.generation = m_GraphGeneration;
				completionPoints.Add(point);
			}
			else
			{
				m_QueueContext.SubmitCommands(m_QueueContext.GetGraphicsQueueFamily(), 0, cmd, fence);
			}
		}
		catch (std::exception const& e)
		{
			CA_LOG_ERR("RenderBackend_Vulkan: Readback(buffer) submit failed: {}", e.what());
			m_CommandListManager.FreeCommandBuffer(m_CommandListManager.GetGraphicsPool(), cmd);
			m_MemoryManager.FreeBuffer(stagingBuffer, stagingAlloc);
			if (fence) device.destroyFence(fence);
			return nullptr;
		}
		if (useTimeline)
		{
			// Buffer readback is read-only (no layout transition), so publish conflict=false.
			vbuf->GraphAccess().Publish(false, completionPoints);
		}
		auto readbackState = std::make_shared<VulkanAsyncReadbackState>(this, dst);
		readbackState->device = device;
		readbackState->useTimeline = useTimeline;
		readbackState->completionPoints = completionPoints;
		readbackState->fence = fence;
		readbackState->cmdBuffer = cmd;
		readbackState->stagingBuffer = stagingBuffer;
		readbackState->stagingAlloc = stagingAlloc;
		readbackState->stageInfo = stagingInfo;
		readbackState->sourceBuffer = buffer.GetExternalManagedBuffer();
		readbackState->byteSize = byteSize;
		RegisterAsyncReadbackLocked(readbackState);
		return std::make_unique<VulkanReadbackToken>(std::move(readbackState));
	}

}

CA_MODULE_INSTANCE(graphics_backend::CRenderBackend, graphics_backend::RenderBackend_Vulkan, RenderBackend_Vulkan);
