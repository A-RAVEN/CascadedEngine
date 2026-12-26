#include "vulkan_copy.h"

#include "d3d12_copy.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace cef_spike {

namespace {

VkFormat ToVkFormat(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
        default: return VK_FORMAT_UNDEFINED;
    }
}

VkImageSubresourceRange ColorSubresource() {
    VkImageSubresourceRange range = {};
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.baseMipLevel = 0;
    range.levelCount = 1;
    range.baseArrayLayer = 0;
    range.layerCount = 1;
    return range;
}

bool HasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    for (const VkExtensionProperties& extension : extensions) {
        if (std::strcmp(extension.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

VulkanCopier::~VulkanCopier() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        DestroyDestination();
        DestroyReadback();
        if (commandPool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, commandPool_, nullptr);
            commandPool_ = VK_NULL_HANDLE;
        }
        if (fence_ != VK_NULL_HANDLE) {
            vkDestroyFence(device_, fence_, nullptr);
            fence_ = VK_NULL_HANDLE;
        }
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

const char* VulkanCopier::ResultName(VkResult result) {
    switch (result) {
        case VK_SUCCESS: return "VK_SUCCESS";
        case VK_NOT_READY: return "VK_NOT_READY";
        case VK_TIMEOUT: return "VK_TIMEOUT";
        case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
        case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
        default: return "VK_ERROR_<其它>";
    }
}

bool VulkanCopier::FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required, uint32_t& index) const {
    for (uint32_t i = 0; i < memoryProperties_.memoryTypeCount; ++i) {
        const bool allowed = (typeBits & (1u << i)) != 0u;
        const bool matches = (memoryProperties_.memoryTypes[i].propertyFlags & required) == required;
        if (allowed && matches) {
            index = i;
            return true;
        }
    }
    return false;
}

bool VulkanCopier::Initialize(const AdapterInfo& engineAdapter, std::string& error) {
    VkApplicationInfo applicationInfo = {};
    applicationInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    applicationInfo.pApplicationName = "CefOsrSpike";
    applicationInfo.applicationVersion = 1;
    applicationInfo.pEngineName = "CascadedEngine";
    applicationInfo.engineVersion = 1;
    applicationInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo instanceInfo = {};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &applicationInfo;
    VkResult result = vkCreateInstance(&instanceInfo, nullptr, &instance_);
    if (result != VK_SUCCESS || instance_ == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：vkCreateInstance 失败：") + ResultName(result);
        return false;
    }

    uint32_t physicalCount = 0;
    result = vkEnumeratePhysicalDevices(instance_, &physicalCount, nullptr);
    if (result != VK_SUCCESS || physicalCount == 0) {
        error = std::string("Vulkan 探针：vkEnumeratePhysicalDevices 失败或没有物理设备：") + ResultName(result);
        return false;
    }
    std::vector<VkPhysicalDevice> physicalDevices(physicalCount);
    vkEnumeratePhysicalDevices(instance_, &physicalCount, physicalDevices.data());

    Log("[Vulkan] 物理设备数量=%u；引擎适配器 vendor=0x%04X device=0x%04X", physicalCount, engineAdapter.vendorId,
        engineAdapter.deviceId);

    bool found = false;
    for (VkPhysicalDevice physical : physicalDevices) {
        VkPhysicalDeviceIDProperties idProperties = {};
        idProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
        VkPhysicalDeviceProperties2 properties2 = {};
        properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties2.pNext = &idProperties;
        vkGetPhysicalDeviceProperties2(physical, &properties2);
        const VkPhysicalDeviceProperties& properties = properties2.properties;
        Log("[Vulkan] 物理设备：%s vendor=0x%04X device=0x%04X API=%u.%u.%u LUID已提供=%d", properties.deviceName,
            properties.vendorID, properties.deviceID, VK_VERSION_MAJOR(properties.apiVersion),
            VK_VERSION_MINOR(properties.apiVersion), VK_VERSION_PATCH(properties.apiVersion),
            idProperties.deviceLUIDValid ? 1 : 0);

        // Several GPUs can have the same PCI IDs. Keep searching if identity
        // cannot be established, including when a later device has a valid LUID.
        if (!idProperties.deviceLUIDValid ||
            std::memcmp(idProperties.deviceLUID, &engineAdapter.luid, VK_LUID_SIZE) != 0 ||
            properties.vendorID != engineAdapter.vendorId || properties.deviceID != engineAdapter.deviceId) {
            continue;
        }

        uint32_t extensionCount = 0;
        if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, nullptr) != VK_SUCCESS ||
            extensionCount == 0) {
            Log("[Vulkan] 设备是匹配的，但枚举不到设备扩展；跳过");
            continue;
        }
        std::vector<VkExtensionProperties> extensions(extensionCount);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, extensions.data());
        if (!HasExtension(extensions, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)) {
            Log("[Vulkan] 设备是匹配的，但没有 %s 扩展；跳过", VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
            continue;
        }

        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
        uint32_t selectedFamily = UINT32_MAX;
        // 优先专用传输队列（design D4：建专用传输队列），没有则退到带 TRANSFER 的队列。
        for (uint32_t i = 0; i < familyCount; ++i) {
            if ((families[i].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0 &&
                (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
                selectedFamily = i;
                break;
            }
        }
        if (selectedFamily == UINT32_MAX) {
            for (uint32_t i = 0; i < familyCount; ++i) {
                if ((families[i].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0) {
                    selectedFamily = i;
                    break;
                }
            }
        }
        if (selectedFamily == UINT32_MAX) {
            Log("[Vulkan] 设备没有 TRANSFER 队列族；跳过");
            continue;
        }

        Log("DEVICE vulkan vendor=%u device=%u luid=%s", properties.vendorID, properties.deviceID,
            engineAdapter.LuidText().c_str());
        physicalDevice_ = physical;
        queueFamily_ = selectedFamily;
        deviceName_ = properties.deviceName;
        found = true;
        break;
    }

    if (!found) {
        error = "Vulkan 探针：找不到与引擎适配器同 LUID、vendor/device 且支持 VK_KHR_external_memory_win32 的物理设备"
                "（引擎 vendor=0x" +
                HResultString(static_cast<HRESULT>(engineAdapter.vendorId)).substr(2) + " device=0x" +
                HResultString(static_cast<HRESULT>(engineAdapter.deviceId)).substr(2) + "）";
        return false;
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = {};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = queueFamily_;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    const char* deviceExtensions[] = {VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME};
    VkDeviceCreateInfo deviceInfo = {};
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = 1;
    deviceInfo.ppEnabledExtensionNames = deviceExtensions;
    result = vkCreateDevice(physicalDevice_, &deviceInfo, nullptr, &device_);
    if (result != VK_SUCCESS || device_ == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：vkCreateDevice 失败：") + ResultName(result);
        return false;
    }
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memoryProperties_);

    getMemoryWin32HandleProperties_ = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
        vkGetDeviceProcAddr(device_, "vkGetMemoryWin32HandlePropertiesKHR"));
    if (getMemoryWin32HandleProperties_ == nullptr) {
        error = "Vulkan 探针：取不到 vkGetMemoryWin32HandlePropertiesKHR（扩展未启用）";
        return false;
    }

    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamily_;
    result = vkCreateCommandPool(device_, &poolInfo, nullptr, &commandPool_);
    if (result != VK_SUCCESS || commandPool_ == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：vkCreateCommandPool 失败：") + ResultName(result);
        return false;
    }
    VkCommandBufferAllocateInfo allocateInfo = {};
    allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocateInfo.commandPool = commandPool_;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = 1;
    result = vkAllocateCommandBuffers(device_, &allocateInfo, &commandBuffer_);
    if (result != VK_SUCCESS || commandBuffer_ == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：vkAllocateCommandBuffers 失败：") + ResultName(result);
        return false;
    }
    VkFenceCreateInfo fenceInfo = {};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    result = vkCreateFence(device_, &fenceInfo, nullptr, &fence_);
    if (result != VK_SUCCESS || fence_ == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：vkCreateFence 失败：") + ResultName(result);
        return false;
    }

    Log("[Vulkan] 设备创建成功：%s；队列族=%u（%s）；扩展=%s", deviceName_.c_str(), queueFamily_,
        (queueFamily_ < UINT32_MAX ? "已选" : "未选"), VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
    return true;
}

void VulkanCopier::DestroyDestination() {
    if (device_ != VK_NULL_HANDLE) {
        if (destination_.image != VK_NULL_HANDLE) {
            vkDestroyImage(device_, destination_.image, nullptr);
            destination_.image = VK_NULL_HANDLE;
        }
        if (destination_.memory != VK_NULL_HANDLE) {
            vkFreeMemory(device_, destination_.memory, nullptr);
            destination_.memory = VK_NULL_HANDLE;
        }
    }
    destination_.width = 0;
    destination_.height = 0;
    destination_.format = VK_FORMAT_UNDEFINED;
    destination_.layout = VK_IMAGE_LAYOUT_UNDEFINED;
}

bool VulkanCopier::CreateDestination(uint32_t width, uint32_t height, VkFormat format, std::string& error) {
    if (destination_.image != VK_NULL_HANDLE && destination_.width == width && destination_.height == height &&
        destination_.format == format) {
        return true;
    }
    DestroyDestination();

    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = {width, height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult result = vkCreateImage(device_, &imageInfo, nullptr, &destination_.image);
    if (result != VK_SUCCESS || destination_.image == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：创建自有目标镜像失败：") + ResultName(result);
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetImageMemoryRequirements(device_, destination_.image, &requirements);
    uint32_t memoryType = UINT32_MAX;
    if (!FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memoryType)) {
        if (!FindMemoryType(requirements.memoryTypeBits, 0, memoryType)) {
            error = "Vulkan 探针：目标镜像找不到可用的内存类型";
            return false;
        }
    }
    VkMemoryAllocateInfo allocateInfo = {};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    result = vkAllocateMemory(device_, &allocateInfo, nullptr, &destination_.memory);
    if (result != VK_SUCCESS || destination_.memory == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：目标镜像分配内存失败：") + ResultName(result);
        return false;
    }
    result = vkBindImageMemory(device_, destination_.image, destination_.memory, 0);
    if (result != VK_SUCCESS) {
        error = std::string("Vulkan 探针：目标镜像绑内存失败：") + ResultName(result);
        return false;
    }
    destination_.width = width;
    destination_.height = height;
    destination_.format = format;
    destination_.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

void VulkanCopier::DestroyReadback() {
    if (device_ != VK_NULL_HANDLE) {
        if (readbackBuffer_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, readbackBuffer_, nullptr);
            readbackBuffer_ = VK_NULL_HANDLE;
        }
        if (readbackMemory_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, readbackMemory_, nullptr);
            readbackMemory_ = VK_NULL_HANDLE;
        }
    }
    readbackSize_ = 0;
}

bool VulkanCopier::EnsureReadback(size_t bytes, std::string& error) {
    if (readbackBuffer_ != VK_NULL_HANDLE && readbackSize_ >= bytes) {
        return true;
    }
    DestroyReadback();
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = bytes;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult result = vkCreateBuffer(device_, &bufferInfo, nullptr, &readbackBuffer_);
    if (result != VK_SUCCESS || readbackBuffer_ == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：创建读回缓冲失败：") + ResultName(result);
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetBufferMemoryRequirements(device_, readbackBuffer_, &requirements);
    uint32_t memoryType = UINT32_MAX;
    if (!FindMemoryType(requirements.memoryTypeBits,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, memoryType)) {
        error = "Vulkan 探针：读回缓冲找不到 HOST_VISIBLE|HOST_COHERENT 内存类型";
        return false;
    }
    VkMemoryAllocateInfo allocateInfo = {};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    result = vkAllocateMemory(device_, &allocateInfo, nullptr, &readbackMemory_);
    if (result != VK_SUCCESS || readbackMemory_ == VK_NULL_HANDLE) {
        error = std::string("Vulkan 探针：读回缓冲分配内存失败：") + ResultName(result);
        return false;
    }
    result = vkBindBufferMemory(device_, readbackBuffer_, readbackMemory_, 0);
    if (result != VK_SUCCESS) {
        error = std::string("Vulkan 探针：读回缓冲绑内存失败：") + ResultName(result);
        return false;
    }
    readbackSize_ = bytes;
    return true;
}

bool VulkanCopier::SubmitAndWait(std::string& error) {
    VkResult result = vkEndCommandBuffer(commandBuffer_);
    if (result != VK_SUCCESS) {
        error = std::string("Vulkan 探针：vkEndCommandBuffer 失败：") + ResultName(result);
        return false;
    }
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer_;
    result = vkQueueSubmit(queue_, 1, &submitInfo, fence_);
    if (result != VK_SUCCESS) {
        error = std::string("Vulkan 探针：vkQueueSubmit 失败：") + ResultName(result);
        return false;
    }
    result = vkWaitForFences(device_, 1, &fence_, VK_TRUE, 10ull * 1000ull * 1000ull * 1000ull);
    if (result != VK_SUCCESS) {
        error = std::string("Vulkan 探针：vkWaitForFences 失败：") + ResultName(result);
        return false;
    }
    result = vkResetFences(device_, 1, &fence_);
    if (result != VK_SUCCESS) {
        error = std::string("Vulkan 探针：vkResetFences 失败：") + ResultName(result);
        return false;
    }
    return true;
}

bool VulkanCopier::CopyFrame(HANDLE sharedHandle, const TextureDescInfo& cefInfo, uint32_t frameIndex, bool pooled,
                             FramePixels& pixels, double& pathMilliseconds, std::string& error) {
    pixels = {};
    pathMilliseconds = 0.0;
    if (device_ == VK_NULL_HANDLE) {
        error = "Vulkan 探针：设备未初始化";
        return false;
    }
    if (sharedHandle == nullptr) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：共享句柄为空";
        return false;
    }

    std::string validationError;
    if (!D3D12Copier::ValidateD3D11Desc(cefInfo, validationError)) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：导入前校验拒绝：" + validationError;
        return false;
    }
    const VkFormat format = ToVkFormat(static_cast<DXGI_FORMAT>(cefInfo.dxgiFormat));
    if (format == VK_FORMAT_UNDEFINED) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：CEF 格式没有对应的 VkFormat";
        return false;
    }

    const double start = NowMilliseconds();

    // 先验可导入性与 max_extent（design D4）。
    VkPhysicalDeviceExternalImageFormatInfo externalFormatInfo = {};
    externalFormatInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO;
    externalFormatInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    VkPhysicalDeviceImageFormatInfo2 formatInfo = {};
    formatInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
    formatInfo.format = format;
    formatInfo.type = VK_IMAGE_TYPE_2D;
    formatInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    formatInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    formatInfo.flags = 0;
    formatInfo.pNext = &externalFormatInfo;
    VkExternalImageFormatProperties externalProperties = {};
    externalProperties.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;
    VkImageFormatProperties2 imageFormatProperties = {};
    imageFormatProperties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
    imageFormatProperties.pNext = &externalProperties;
    VkResult result = vkGetPhysicalDeviceImageFormatProperties2(physicalDevice_, &formatInfo, &imageFormatProperties);
    if (result != VK_SUCCESS) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：vkGetPhysicalDeviceImageFormatProperties2 失败：" +
                ResultName(result);
        return false;
    }
    const VkExternalMemoryFeatureFlags features =
        externalProperties.externalMemoryProperties.externalMemoryFeatures;
    if ((features & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：格式不可导入（externalMemoryFeatures=0x" +
                HResultString(static_cast<HRESULT>(features)).substr(2) + "，缺 IMPORTABLE）";
        return false;
    }
    if (imageFormatProperties.imageFormatProperties.maxExtent.width < cefInfo.width ||
        imageFormatProperties.imageFormatProperties.maxExtent.height < cefInfo.height ||
        imageFormatProperties.imageFormatProperties.maxExtent.depth < 1) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：尺寸超过 max_extent（" +
                std::to_string(imageFormatProperties.imageFormatProperties.maxExtent.width) + "×" +
                std::to_string(imageFormatProperties.imageFormatProperties.maxExtent.height) + "）";
        return false;
    }

    VkExternalMemoryImageCreateInfo externalImageInfo = {};
    externalImageInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    externalImageInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    VkImageCreateInfo sourceImageInfo = {};
    sourceImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    sourceImageInfo.pNext = &externalImageInfo;
    sourceImageInfo.imageType = VK_IMAGE_TYPE_2D;
    sourceImageInfo.format = format;
    sourceImageInfo.extent = {cefInfo.width, cefInfo.height, 1};
    sourceImageInfo.mipLevels = 1;
    sourceImageInfo.arrayLayers = 1;
    sourceImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    sourceImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    sourceImageInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    sourceImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sourceImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage sourceImage = VK_NULL_HANDLE;
    result = vkCreateImage(device_, &sourceImageInfo, nullptr, &sourceImage);
    if (result != VK_SUCCESS || sourceImage == VK_NULL_HANDLE) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：创建源镜像失败：" + ResultName(result);
        return false;
    }
    VkMemoryRequirements sourceRequirements = {};
    vkGetImageMemoryRequirements(device_, sourceImage, &sourceRequirements);

    VkMemoryWin32HandlePropertiesKHR handleProperties = {};
    handleProperties.sType = VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR;
    result = getMemoryWin32HandleProperties_(device_, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, sharedHandle,
                                             &handleProperties);
    if (result != VK_SUCCESS) {
        vkDestroyImage(device_, sourceImage, nullptr);
        error = "Vulkan 第 " + std::to_string(frameIndex) +
                " 帧：vkGetMemoryWin32HandlePropertiesKHR 失败：" + ResultName(result);
        return false;
    }
    const uint32_t intersection = sourceRequirements.memoryTypeBits & handleProperties.memoryTypeBits;
    if (intersection == 0) {
        vkDestroyImage(device_, sourceImage, nullptr);
        char buffer[256] = {};
        std::snprintf(buffer, sizeof(buffer),
                      "Vulkan 第 %u 帧：内存类型位交集为空（镜像 memoryTypeBits=0x%08X，句柄 memoryTypeBits=0x%08X）",
                      frameIndex, sourceRequirements.memoryTypeBits, handleProperties.memoryTypeBits);
        error = buffer;
        return false;
    }
    uint32_t memoryTypeIndex = 0;
    while (((intersection >> memoryTypeIndex) & 1u) == 0) {
        ++memoryTypeIndex;
    }

    VkMemoryDedicatedAllocateInfo dedicatedInfo = {};
    dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicatedInfo.image = sourceImage;
    VkImportMemoryWin32HandleInfoKHR importInfo = {};
    importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR;
    importInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    importInfo.handle = sharedHandle;
    importInfo.pNext = &dedicatedInfo;
    VkMemoryAllocateInfo sourceAllocateInfo = {};
    sourceAllocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    sourceAllocateInfo.allocationSize = sourceRequirements.size;
    sourceAllocateInfo.memoryTypeIndex = memoryTypeIndex;
    sourceAllocateInfo.pNext = &importInfo;
    VkDeviceMemory sourceMemory = VK_NULL_HANDLE;
    result = vkAllocateMemory(device_, &sourceAllocateInfo, nullptr, &sourceMemory);
    if (result != VK_SUCCESS || sourceMemory == VK_NULL_HANDLE) {
        vkDestroyImage(device_, sourceImage, nullptr);
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：导入分配失败：" + ResultName(result);
        return false;
    }
    result = vkBindImageMemory(device_, sourceImage, sourceMemory, 0);
    if (result != VK_SUCCESS) {
        vkDestroyImage(device_, sourceImage, nullptr);
        vkFreeMemory(device_, sourceMemory, nullptr);
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：源镜像绑内存失败：" + ResultName(result);
        return false;
    }

    if (frameIndex == 0 || !pooled) {
        if (!pooled) {
            DestroyDestination();
        }
        if (!CreateDestination(cefInfo.width, cefInfo.height, format, error)) {
            error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：" + error;
            vkDestroyImage(device_, sourceImage, nullptr);
            vkFreeMemory(device_, sourceMemory, nullptr);
            return false;
        }
    }
    if (frameIndex == 0) {
        Log("[Vulkan] 首帧：format=%d；镜像 memoryTypeBits=0x%08X 句柄 memoryTypeBits=0x%08X 交集=0x%08X 选中类型=%u",
            static_cast<int>(format), sourceRequirements.memoryTypeBits, handleProperties.memoryTypeBits, intersection,
            memoryTypeIndex);
    }

    if (!EnsureReadback(static_cast<size_t>(cefInfo.width) * cefInfo.height * 4ull, error)) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：" + error;
        vkDestroyImage(device_, sourceImage, nullptr);
        vkFreeMemory(device_, sourceMemory, nullptr);
        return false;
    }

    result = vkResetCommandPool(device_, commandPool_, 0);
    if (result != VK_SUCCESS) {
        vkDestroyImage(device_, sourceImage, nullptr);
        vkFreeMemory(device_, sourceMemory, nullptr);
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：vkResetCommandPool 失败：" + ResultName(result);
        return false;
    }
    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    result = vkBeginCommandBuffer(commandBuffer_, &beginInfo);
    if (result != VK_SUCCESS) {
        vkDestroyImage(device_, sourceImage, nullptr);
        vkFreeMemory(device_, sourceMemory, nullptr);
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：vkBeginCommandBuffer 失败：" + ResultName(result);
        return false;
    }

    VkImageMemoryBarrier acquire = {};
    acquire.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    acquire.srcAccessMask = 0;
    acquire.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    acquire.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    acquire.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    acquire.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    acquire.dstQueueFamilyIndex = queueFamily_;
    acquire.image = sourceImage;
    acquire.subresourceRange = ColorSubresource();
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &acquire);

    if (destination_.layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        VkImageMemoryBarrier toDestination = {};
        toDestination.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toDestination.srcAccessMask = 0;
        toDestination.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toDestination.oldLayout = destination_.layout;
        toDestination.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toDestination.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toDestination.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toDestination.image = destination_.image;
        toDestination.subresourceRange = ColorSubresource();
        vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &toDestination);
    }

    VkImageCopy copyRegion = {};
    copyRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copyRegion.srcSubresource.mipLevel = 0;
    copyRegion.srcSubresource.baseArrayLayer = 0;
    copyRegion.srcSubresource.layerCount = 1;
    copyRegion.dstSubresource = copyRegion.srcSubresource;
    copyRegion.extent = {cefInfo.width, cefInfo.height, 1};
    vkCmdCopyImage(commandBuffer_, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination_.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion);

    VkImageMemoryBarrier release = {};
    release.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    release.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    release.dstAccessMask = 0;
    release.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    release.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    release.srcQueueFamilyIndex = queueFamily_;
    release.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    release.image = sourceImage;
    release.subresourceRange = ColorSubresource();
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &release);

    VkImageMemoryBarrier toReadback = {};
    toReadback.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toReadback.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toReadback.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toReadback.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toReadback.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toReadback.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toReadback.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toReadback.image = destination_.image;
    toReadback.subresourceRange = ColorSubresource();
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &toReadback);

    if (!SubmitAndWait(error)) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：" + error;
        vkDestroyImage(device_, sourceImage, nullptr);
        vkFreeMemory(device_, sourceMemory, nullptr);
        return false;
    }
    destination_.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    pathMilliseconds = NowMilliseconds() - start;

    vkDestroyImage(device_, sourceImage, nullptr);
    vkFreeMemory(device_, sourceMemory, nullptr);

    // 读回（不计入 pathMilliseconds）：目标镜像 → host visible buffer。
    result = vkResetCommandPool(device_, commandPool_, 0);
    if (result != VK_SUCCESS) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：读回前 vkResetCommandPool 失败：" + ResultName(result);
        return false;
    }
    result = vkBeginCommandBuffer(commandBuffer_, &beginInfo);
    if (result != VK_SUCCESS) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：读回前 vkBeginCommandBuffer 失败：" +
                ResultName(result);
        return false;
    }
    VkBufferImageCopy bufferCopy = {};
    bufferCopy.bufferOffset = 0;
    bufferCopy.bufferRowLength = 0;
    bufferCopy.bufferImageHeight = 0;
    bufferCopy.imageSubresource = copyRegion.srcSubresource;
    bufferCopy.imageOffset = {0, 0, 0};
    bufferCopy.imageExtent = {cefInfo.width, cefInfo.height, 1};
    vkCmdCopyImageToBuffer(commandBuffer_, destination_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readbackBuffer_, 1,
                           &bufferCopy);
    VkImageMemoryBarrier toNextFrame = {};
    toNextFrame.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toNextFrame.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toNextFrame.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toNextFrame.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toNextFrame.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toNextFrame.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toNextFrame.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toNextFrame.image = destination_.image;
    toNextFrame.subresourceRange = ColorSubresource();
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &toNextFrame);
    if (!SubmitAndWait(error)) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧（读回）：" + error;
        return false;
    }
    destination_.layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

    void* mapped = nullptr;
    result = vkMapMemory(device_, readbackMemory_, 0, readbackSize_, 0, &mapped);
    if (result != VK_SUCCESS || mapped == nullptr) {
        error = "Vulkan 第 " + std::to_string(frameIndex) + " 帧：vkMapMemory 失败：" + ResultName(result);
        return false;
    }
    pixels.width = cefInfo.width;
    pixels.height = cefInfo.height;
    pixels.bgra = format == VK_FORMAT_B8G8R8A8_UNORM;
    const size_t rowBytes = static_cast<size_t>(cefInfo.width) * 4ull;
    pixels.data.resize(rowBytes * cefInfo.height);
    std::memcpy(pixels.data.data(), mapped, pixels.data.size());
    vkUnmapMemory(device_, readbackMemory_);

    if (!pooled) {
        DestroyDestination();
    }
    return true;
}

}  // namespace cef_spike
