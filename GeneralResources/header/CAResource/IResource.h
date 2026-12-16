#pragma once
#include <CASTL/CAString.h>
#include <CASTL/CAVector.h>
#include <CodeGenMeta.h>
#include <CodeGenSerialization.h>
#include <IOManager/IOManager.h>
#include <cstddef>
#include <cstdint>
#include <typeinfo>

namespace resource_management
{
	// An immutable import that published its payload and manifest together.
	struct IPublishedResource { virtual ~IPublishedResource() = default; };

	// 资源接口也是**反向接口**（csharp-reverse-interface-binding）：C# 继承生成的 `ResourceBase`
	// 实现 `byte[] Serialize()`，经反向代理被 C++ 资源系统与 TResource 同构地写进批。
	// Deserialize 本批显式排除（`CA_BIND_SKIP`，理由见方法上方）：IOBatch 问不到剩余长度，
	// 读回路径仍走 TResource；代理的 Deserialize 抛"不支持反向读"。
	CA_BIND_REVERSE()
	class IResource
	{
	public:
		virtual ~IResource() {}
		virtual void Serialize(ca_io::WBatch* inWriter) = 0;
		// 反向读本批不支持（反向实现无法从 IOBatch 得到"还剩多少字节"）：排除要写理由，另立批。
		virtual void Deserialize(ca_io::IOBatch* inReader) = 0;
		CA_BIND_SKIP(Deserialize, "本批不支持反向读，另立批");
	};

	// 资源的读写走 CodeGen 生成的代码：
	//   * 写：生成代码写进一块缓冲，然后一次性写进批 —— 批这一侧没有"总长度"，所以长度在自己这边量；
	//     落盘字节与老实现逐字节相同（生成代码的字节契约就是照老协议定的）。
	//   * 读：直接从批里流式读（`IOBatch` 问不到剩余长度，所以生成代码在这里用流式读对象）。
	// 这条路以前是 `cacore::batch_serializer` / `batch_deserializer`，它们已经退场。
	template<typename TRes>
	class TResource : public IResource
	{
	public:
		virtual void Serialize(ca_io::WBatch* inWriter) override
		{
			castl::vector<unsigned char> stage;
			cacore::codegen::CodeGenSerializer<TRes>::serialize(*static_cast<TRes const*>(this), stage);
			inWriter->Write(static_cast<uint64_t>(stage.size()), stage.empty() ? nullptr : stage.data());
			inWriter->SubmitAndWait();
		}

		virtual void Deserialize(ca_io::IOBatch* inReader) override
		{
			// A length or a local element must be available before the generated
			// decoder proceeds. Never defer its fill until after deserialize returns.
			auto decode = [this](ca_io::ISequentialBatch::Reader& source) {
				std::size_t position = 0;
				return cacore::codegen::CodeGenSerializer<TRes>::deserialize(
					*static_cast<TRes*>(this), source, position);
			};
			struct SubmittedReader final : ca_io::ISequentialBatch::Reader
			{
				ca_io::IOBatch& batch;
				explicit SubmittedReader(ca_io::IOBatch& input) : batch(input) {}
				bool Read(uint64_t size, void* dest) override
				{
					if (!batch.Read(size, dest)) return false;
					batch.SubmitAndWait();
					return true;
				}
			} fallback(*inReader);
			auto* stream = dynamic_cast<ca_io::ISequentialBatch*>(inReader);
			bool const deserialized = stream ? stream->ReadSequential(decode) : decode(fallback);
			if (!deserialized)
			{
				// design D5：反序列化失败必须显式抛出，不再把未定义数据静默灌进资源对象。
				// 消息点名来源路径（经 `IOBatch::SourcePath()` 从批上取，design D1），并补上资源类型 ——
				// 同一个来源路径可能对应多种资源，只有路径不够定位。
				castl::string message("资源反序列化失败：\"");
				message += inReader->SourcePath();
				message += "\"（资源类型 ";
				message += typeid(TRes).name();
				message += "）";
				throw ca_io::io_error(message);
			}
		}
	};

	class IResourceReadOnly
	{
	public:
		virtual ~IResourceReadOnly() {}
		virtual void Deserialize(ca_io::IOBatch* inReader) = 0;
	};
}
