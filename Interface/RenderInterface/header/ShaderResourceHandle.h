#pragma once
#include "GPUTexture.h"
#include "GPUBuffer.h"
#include "WindowHandle.h"
#include <HashKeys.h>
#include <CodeGenHashFwd.h>
#include <CodeGenMeta.h>
#include <CASTL/CAMutex.h>

namespace graphics_backend
{
	struct ThreadID
	{
	public:
		static uint32_t Get();
	};

	struct ThreadLocalID
	{
	public:
		static uint32_t Get();
	};


	// 句柄的键：它本身是**值语义**（`NameHash` + 两个 uint32），没有指针成员，所以它走生成表 ——
	// `ResourceHandleKey = HashObj<ResourceHandleKeyData, FullCompare>` 要当哈希键用，换驱动之后
	// 必须自己有生成特化（新驱动对没标注、也没自定义特化的类类型是硬拒绝）。
	CA_REFLECT(serializable)
	struct ResourceHandleKeyData
	{
		cacore::NameHash name;
		uint32_t uniqueID;
		uint32_t threadID;
		auto operator<=>(const ResourceHandleKeyData&) const = default;
		static ResourceHandleKeyData Default() { return { {}, std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max() }; }
		static ResourceHandleKeyData Shared(cacore::NameHash const& name){ return { name,  std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max() }; }
		static ResourceHandleKeyData Unique(cacore::NameHash const& name){ return { name, ThreadLocalID::Get(), ThreadID::Get() }; }
		static ResourceHandleKeyData Create(cacore::NameHash const& name, bool unique){
			return unique ? Unique(name) : Shared(name);
		}
		//static ResourceHandleKeyData Create(cacore::NameHash const& name, uint32_t uniqueID) { return { name, uniqueID }; }
	};

	using ResourceHandleKey = cacore::HashObj<ResourceHandleKeyData, cacore::EHashObjCompareMode::FullCompare>;

	// 句柄值类（csharp-native-direct-binding 2.2 / design D1）：只作为参数/字段过界（kind + 句柄/名称
	// 三段线形），自身成员方法不进绑定表面。标注必须写在定义处（生成器从包含闭包里扫 CA_BIND_VALUE）。
	CA_BIND_VALUE(ImageHandle)
	class ImageHandle
	{
	public:
		enum class ImageType
		{
			Internal = 0,
			External = 1,
			Backbuffer = 2,
			Invalid = 3,
		};
		CA_BIND_CHANNEL(Invalid, ImageType::Invalid, 3)
		ImageHandle()
			: m_Key(ResourceHandleKeyData::Default())
			, m_ExternalManagedTexture(nullptr)
			, m_Backbuffer(nullptr)
			, m_Type(ImageType::Invalid)
		{
		}
		ImageHandle(ImageHandle const& other)
			: m_Key(other.m_Key)
			, m_ExternalManagedTexture(other.m_ExternalManagedTexture)
			, m_Backbuffer(other.m_Backbuffer)
			, m_Type(other.m_Type)
		{
		}
		CA_BIND_CHANNEL(Name, ImageType::Internal, 0)
		ImageHandle(cacore::NameHash const& name, bool unique = false)
			: m_Key(ResourceHandleKeyData::Create(name, unique))
			, m_ExternalManagedTexture(nullptr)
			, m_Backbuffer(nullptr)
			, m_Type(ImageType::Internal)
		{
		}
		CA_BIND_CHANNEL(Object, ImageType::Backbuffer, 2)
		ImageHandle(castl::shared_ptr<WindowHandle> const& surface)
			: m_Key(ResourceHandleKeyData::Default())
			, m_ExternalManagedTexture(nullptr)
			, m_Backbuffer(surface)
			, m_Type(ImageType::Backbuffer)
		{
		}
		CA_BIND_CHANNEL(Object, ImageType::External, 1)
		ImageHandle(castl::shared_ptr<GPUTexture> const& source)
			: m_Key(ResourceHandleKeyData::Default())
			, m_ExternalManagedTexture(source)
			, m_Backbuffer(nullptr)
			, m_Type(ImageType::External)
		{
		}
		ImageHandle(ResourceHandleKeyData const& key)
			: m_Key(key)
			, m_ExternalManagedTexture(nullptr)
			, m_Backbuffer(nullptr)
			, m_Type(ImageType::Internal)
		{
		}
		bool IsIntternal() const { return m_Type == ImageType::Internal; }
		bool IsValid() const { return m_Type != ImageType::Invalid; }
		ImageType GetType() const { return m_Type; }
		castl::string_view const& GetName() const { return m_Key.Get().name.Get(); }
		ResourceHandleKey const& GetKey() const { return m_Key; }
		castl::shared_ptr<GPUTexture> GetExternalManagedTexture() const { return m_ExternalManagedTexture; }
		castl::shared_ptr<WindowHandle> GetWindowHandle() const { return m_Backbuffer; }
		template<typename TWindow>
		TWindow* GetWindowPtr() const
		{
			return static_cast<TWindow*>(GetWindowHandle().get());
		}
		template<typename TTexture>
		TTexture* GetTexturePtr() const
		{
			return static_cast<TTexture*>(GetExternalManagedTexture().get());
		}
		auto operator<=>(const ImageHandle&) const = default;
	private:
		ResourceHandleKey m_Key;
		castl::shared_ptr<GPUTexture> m_ExternalManagedTexture;
		castl::shared_ptr<WindowHandle> m_Backbuffer;
		ImageType m_Type;

	};

	CA_BIND_VALUE(BufferHandle)
	class BufferHandle
	{
	public:
		enum class BufferType
		{
			Internal = 0,
			External = 1,
			Invalid = 2,
		};
		CA_BIND_CHANNEL(Invalid, BufferType::Invalid, 2)
		BufferHandle()
			: m_Key(ResourceHandleKeyData::Default())
			, m_ExternalManagedBuffer(nullptr)
			, m_Type(BufferType::Invalid)
		{
		}
		BufferHandle(BufferHandle const& other)
			: m_Key(other.m_Key)
			, m_ExternalManagedBuffer(other.m_ExternalManagedBuffer)
			, m_Type(other.m_Type)
		{
		}
		CA_BIND_CHANNEL(Name, BufferType::Internal, 0)
		BufferHandle(cacore::NameHash const& name, bool unique = false)
			: m_Key(ResourceHandleKeyData::Create(name, unique))
			, m_ExternalManagedBuffer(nullptr)
			, m_Type(BufferType::Internal)
		{
		}
		CA_BIND_CHANNEL(Object, BufferType::External, 1)
		BufferHandle(castl::shared_ptr<GPUBuffer> const& buffer)
			: m_Key(ResourceHandleKeyData::Default())
			, m_ExternalManagedBuffer(buffer)
			, m_Type(BufferType::External)
		{
		}
		BufferHandle(ResourceHandleKeyData const& key)
			: m_Key(key)
			, m_ExternalManagedBuffer(nullptr)
			, m_Type(BufferType::Internal)
		{
		}
		bool IsIntternal() const { return m_Type == BufferType::Internal; }
		bool IsValid() const { return m_Type != BufferType::Invalid; }
		BufferType GetType() const { return m_Type; }
		castl::string_view const& GetName() const { return m_Key.Get().name.Get(); }
		ResourceHandleKey const& GetKey() const { return m_Key; }
		castl::shared_ptr<GPUBuffer> GetExternalManagedBuffer() const { return m_ExternalManagedBuffer; }
		template<typename TBuffer>
		TBuffer* GetBufferPtr() const
		{
			return static_cast<TBuffer*>(GetExternalManagedBuffer().get());
		}
		auto operator<=>(const BufferHandle&) const = default;
	private:
		ResourceHandleKey m_Key;
		castl::shared_ptr<GPUBuffer> m_ExternalManagedBuffer;
		BufferType m_Type;

	};

	// Named resources are local to their graph. Check external handles before
	// casting to backend-specific types, including on non-shader paths.
	inline bool MatchesResourceOwner(BufferHandle const& handle, void const* owner)
	{
		if (handle.GetType() == BufferHandle::BufferType::Internal) return true;
		auto buffer = handle.GetExternalManagedBuffer();
		return buffer && ResourceOwnership(*buffer).IsOwnedBy(owner);
	}

	inline bool MatchesResourceOwner(ImageHandle const& handle, void const* owner)
	{
		if (handle.GetType() == ImageHandle::ImageType::Internal) return true;
		if (handle.GetType() == ImageHandle::ImageType::Backbuffer)
		{
			auto window = handle.GetWindowHandle();
			return window && ResourceOwnership(*window).IsOwnedBy(owner);
		}
		auto image = handle.GetExternalManagedTexture();
		return image && ResourceOwnership(*image).IsOwnedBy(owner);
	}
}

// 句柄键的生成物（一份 `ResourceHandleKeyData.codegen.h`：反射 / 序列化 / 哈希三节）：消费方
// （本模块的 `Rendering` 与各后端）在实例化 `HashObj<ResourceHandleKeyData>` 与
// `std::unordered_map<…, cacore::hash<…>>` 时就要看到它。
#include "ResourceHandleKeyData.codegen.h"

// 这两个句柄是**哈希键**（`std::unordered_map<BufferHandle, …>` 之类），而它们**不能进生成表**：
// 两个类各有一个 `castl::shared_ptr` 成员，那是工具明令拒绝的形状（托管指针成员，退出码 15），
// 所以它们没有 `CA_REFLECT`、也不该有 —— 要落盘就得先按 7.2 改结构（那是另一条任务）。
//
// 但"能不能当哈希键"与"能不能落盘"是两件事：这里按设计给的第二条路手写一份哈希特化
// （"给它加标记生成特化，**或者**给它写一个 custom_hash_trait 特化"）。算的口径与老驱动那份
// 描述符一致：键 + 两个指针成员的**地址** + 类型；不再经过老反射，所以文件末尾那两行老宏
// 可以删掉 —— 那两行正是 CodeGen 解析这个头时的 12 条错误级诊断的来源。
namespace cacore::codegen
{
	template<>
	struct custom_hash_trait<graphics_backend::ImageHandle>
	{
		static void hash(graphics_backend::ImageHandle const& obj, auto& hasher)
		{
			hasher.hash(obj.GetKey());
			hasher.hash(obj.GetExternalManagedTexture().get());
			hasher.hash(obj.GetWindowHandle().get());
			hasher.hash(obj.GetType());
		}
	};

	template<>
	struct custom_hash_trait<graphics_backend::BufferHandle>
	{
		static void hash(graphics_backend::BufferHandle const& obj, auto& hasher)
		{
			hasher.hash(obj.GetKey());
			hasher.hash(obj.GetExternalManagedBuffer().get());
			hasher.hash(obj.GetType());
		}
	};
}
