#pragma once
// Vulkan 导入 CEF 的 D3D11 共享 NT 句柄（design D4，参数组合照抄 godot-cef 已验证实现）。
//
// 关键点（全部来自调研纪要，不在这里自造参数）：
//   - 格式 B8G8R8A8_UNORM / R8G8B8A8_UNORM（随 info.format，不转 SRGB）
//   - TYPE_2D + OPTIMAL + 仅 TRANSFER_SRC + EXCLUSIVE + 单 mip 单层
//   - VkExternalMemoryImageCreateInfo{D3D11_TEXTURE}
//   - vkGetMemoryWin32HandlePropertiesKHR 取 memory_type_bits，与镜像需求取交集（为 0 显式报两侧掩码）
//   - dedicated 分配 + VkImportMemoryWin32HandleInfoKHR{D3D11_TEXTURE}
//   - 源布局 GENERAL（旧布局不能写 UNDEFINED，会丢内容）+ VK_QUEUE_FAMILY_EXTERNAL 取得/释放
//   - 每帧重开导入，不按句柄缓存；不关闭 CEF 的 HANDLE（导入不取得所有权）
//
// 「池化导入」对照按主循环裁定（2026-12-01）：Vulkan 不允许把新 HANDLE 重导入已存在的
// VkDeviceMemory，所以池化 = 复用自有目标镜像+内存，源镜像仍每帧重建并重新导入。

#include "gpu.h"
#include "probe_common.h"

#include <vulkan/vulkan.h>

#include <string>

namespace cef_spike {

class VulkanCopier {
public:
    ~VulkanCopier();
    bool Initialize(const AdapterInfo& engineAdapter, std::string& error);
    bool CopyFrame(HANDLE sharedHandle, const TextureDescInfo& cefInfo, uint32_t frameIndex, bool pooled,
                   FramePixels& pixels, double& pathMilliseconds, std::string& error);
    bool Available() const { return device_ != nullptr; }

private:
    struct Destination {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        uint32_t width = 0;
        uint32_t height = 0;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    };

    bool CreateDestination(uint32_t width, uint32_t height, VkFormat format, std::string& error);
    void DestroyDestination();
    bool EnsureReadback(size_t bytes, std::string& error);
    void DestroyReadback();
    bool SubmitAndWait(std::string& error);
    bool FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required, uint32_t& index) const;
    static const char* ResultName(VkResult result);

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = UINT32_MAX;
    VkPhysicalDeviceMemoryProperties memoryProperties_ = {};
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    PFN_vkGetMemoryWin32HandlePropertiesKHR getMemoryWin32HandleProperties_ = nullptr;
    std::string deviceName_;

    Destination destination_;
    VkBuffer readbackBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory readbackMemory_ = VK_NULL_HANDLE;
    size_t readbackSize_ = 0;
};

}  // namespace cef_spike
