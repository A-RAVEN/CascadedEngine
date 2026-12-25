#include <IOManager/IOManager.h>
#include <CASTL/CASet.h>
#include <CASTL/CAVector.h>
#include <CASTL/CAList.h>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
//#include <LibraryExportCommon.h>
#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>
#include <filesystem>
#include <CACore/CASharedDic.h>

namespace ca_io
{
	class IOManagerImpl;

	// `io_error` 的消息统一形状：「<动作>：<"路径">（<原因>）」。路径与原因都点名，
	// 上层（资源层、后端、测试）不用再去猜是哪个文件、为什么失败（design D1/D5）。
	static castl::string MakeIoErrorMessage(char const* action, castl::string_view path, castl::string_view reason)
	{
		castl::string message(action);
		message += "：\"";
		message.append(path.data(), path.size());
		message += "\"";
		if (!reason.empty())
		{
			message += "（";
			message.append(reason.data(), reason.size());
			message += "）";
		}
		return message;
	}

	// 探测源文件的尺寸（design D4）。路径不存在、路径是目录、没权限……一律转成 `io_error` 并点名路径：
	// 裸调 `std::filesystem::file_size` 抛的是未类型化的 `std::filesystem::filesystem_error`，
	// 调用方在另一侧认不出它，只能当"未知异常"。
	static uint64_t ProbeSourceFileSize(castl::string_view filePath)
	{
		std::filesystem::path const path(filePath);
		std::error_code probeError;
		if (std::filesystem::is_directory(path, probeError))
		{
			throw io_error(MakeIoErrorMessage("批创建期探测源文件失败", filePath, "路径是目录，不是可读的文件"));
		}
		const uint64_t size = static_cast<uint64_t>(std::filesystem::file_size(path, probeError));
		if (probeError)
		{
			throw io_error(MakeIoErrorMessage("批创建期探测源文件失败", filePath, probeError.message()));
		}
		return size;
	}
	
	struct IORead
	{
		uint64_t offset;
		uint64_t size;
		void* destination;
	};

	struct IORange
	{
		uint64_t offset;
		uint64_t size;

		IORange(IORead const& read):
			offset(read.offset),
			size(read.size)
		{
		}

		uint64_t GetEnd() const
		{
			return offset + size;
		}
		bool CanCombine(IORange const& other) const
		{
			if (offset > other.GetEnd() || GetEnd() < other.offset)
				return false;
			return true;
		}
		void Expand(IORange const& other)
		{
			uint64_t maxPos = castl::max(offset + size, other.offset + other.size);
			offset = castl::min(offset, other.offset);
			size = maxPos - offset;
		}
	};

	class IOChunkState
	{
	public:
		IOChunkState(IORead const& readRange) : m_ChunkRange(readRange), m_Reads({ readRange })
		{
		}
		bool TryCombineNext(IOChunkState const& nextChunk)
		{
			if (nextChunk.m_ChunkRange.offset <= (m_ChunkRange.offset + m_ChunkRange.size))
			{
				m_ChunkRange.Expand(nextChunk.m_ChunkRange);
				size_t start = m_Reads.size();
				m_Reads.resize(start + nextChunk.m_Reads.size());
				for (size_t id = 0; id < nextChunk.m_Reads.size(); ++id)
				{
					m_Reads[start + id] = nextChunk.m_Reads[id];
				}
				return true;
			}
			return false;
		}
		bool TryAddRead(IORead const& readRange)
		{
			if (m_ChunkRange.CanCombine(readRange))
			{
				m_ChunkRange.Expand(readRange);
				m_Reads.push_back(readRange);
				return true;
			}
			return false;
		}
		IORange m_ChunkRange;
		castl::vector<IORead> m_Reads;
	};

	class BatchCache
	{
	public:
		BatchCache(castl::string_view filePath): m_FilePath(filePath)
		{
			m_NextChunk = m_Chunks.end();
		}
		uint64_t GetCurrentPos() const
		{
			return m_CurrrentPos;
		}
		void AppendRange(size_t rwSize, void* rwDest)
		{
			if (rwSize == 0u)
				return;

			IORead newRange{ m_CurrrentPos, rwSize, rwDest };
			if (m_NextChunk == m_Chunks.end() || !m_NextChunk->TryAddRead(newRange))
			{
				m_NextChunk = m_Chunks.insert(m_NextChunk, IOChunkState(newRange));
			}

			if (m_NextChunk != m_Chunks.begin())
			{
				auto prevChunk = m_NextChunk;
				--prevChunk;
				if (prevChunk->TryCombineNext(*m_NextChunk))
				{
					m_Chunks.erase(m_NextChunk);
					m_NextChunk = prevChunk;
				}
			}
			{
				auto newNextChunk = m_NextChunk;
				++newNextChunk;
				if (newNextChunk != m_Chunks.end() && m_NextChunk->TryCombineNext(*newNextChunk))
				{
					m_Chunks.erase(newNextChunk);
				}
			}
			m_CurrrentPos += rwSize;
		}
		void Seek(uint64_t offset)
		{
			m_CurrrentPos = offset;
			if (m_Chunks.empty())
			{
				m_NextChunk = m_Chunks.end();
				return;
			}
			for (m_NextChunk = m_Chunks.begin(); m_NextChunk != m_Chunks.end(); ++m_NextChunk)
			{
				if (m_NextChunk->m_ChunkRange.GetEnd() >= offset)
				{
					break;
				}
			}
		}
		bool IsEmpty() const
		{
			return m_Chunks.empty();
		}
		uint64_t MaxChunkSize() const
		{
			uint64_t size = 0;
			for (auto const& chunk : m_Chunks)
				size = castl::max(size, chunk.m_ChunkRange.size);
			return size;
		}
		void Clear()
		{
			m_Chunks.clear();
			m_NextChunk = m_Chunks.end();
		}
		castl::list<IOChunkState>::iterator m_NextChunk;
		castl::list<IOChunkState> m_Chunks;
		uint64_t m_CurrrentPos = 0;
		cacore::PathHash m_FilePath;
	};

	class IOBatchImpl : public ISequentialBatch
	{
	public:

		IOBatchImpl(castl::string_view filePath, uint64_t fileSize);
		virtual bool Read(uint64_t readSize, void* destination) override;
		bool ReadSequential(std::function<bool(Reader&)> const& decode) override;
		virtual void Seek(uint64_t offset) override;
		virtual void SubmitAndWait() override;
		virtual uint32_t SubmitCount() const override;
		virtual castl::string const& SourcePath() const override { return m_SourcePath; }

		BatchCache m_Batchs;
		uint32_t m_SubmitCount = 0;
		uint64_t m_FileSize = 0;
		castl::string m_SourcePath;
	};

	// Unlike reads, requests for the same byte cannot be reordered by file offset.
	// Keep the original requests for both conditional replacement and retry.
	struct PendingWrite
	{
		uint64_t offset;
		uint64_t size;
		void const* source;
	};

	class WriteBatchImpl : public WBatch
	{
	public:
		WriteBatchImpl(IOManagerImpl* owningManager, castl::string_view filePath, WriteMode mode)
			: m_OwningManager(owningManager), m_SourcePath(filePath), m_FilePath(filePath), m_Mode(mode) {}

		bool Write(uint64_t size, void const* source) override
		{
			if (size)
			{
				constexpr auto limit = static_cast<uint64_t>((std::numeric_limits<std::streamoff>::max)());
				if (!source || m_Position > limit || size > limit - m_Position)
					return false;
				m_Writes.push_back({m_Position, size, source});
				m_Position += size;
			}
			m_HasWrites = true;
			return true;
		}
		void Seek(uint64_t offset) override { m_Position = offset; }
		void SubmitAndWait() override;
		void FlushPending() override { if (m_HasWrites) SubmitAndWait(); }
		uint32_t SubmitCount() const override { return m_SubmitCount; }
		castl::string const& SourcePath() const override { return m_SourcePath; }

	private:
		void WriteToFile(bool replace);
		castl::vector<PendingWrite> m_Writes;
		uint64_t m_Position = 0;
		uint32_t m_SubmitCount = 0;
		IOManagerImpl* m_OwningManager;
		castl::string m_SourcePath;
		cacore::PathHash m_FilePath;
		WriteMode m_Mode;
		bool m_HasWrites = false;
	};

	class IOManagerImpl : public IOManager
	{
	public:

		// Keep the interface for existing callers. Synchronous batches run on
		// their caller, which may already be an engine task.
		void Initialize(thread_management::CThreadManager*) override {}

		virtual castl::shared_ptr<IOBatch> Batch(castl::string_view filePath) override
		{
			// design D4：尺寸在批创建时探测一次，探测结果交给批（`Read` 的越界判断用它）；
			// 探测失败在这里就点名路径抛 `io_error`，不拖到 Submit。
			const uint64_t fileSize = ProbeSourceFileSize(filePath);
			return castl::shared_ptr<IOBatch>(new IOBatchImpl(filePath, fileSize));
		}

		virtual castl::shared_ptr<WBatch> WriteBatch(castl::string_view filePath, WriteMode mode) override
		{
			return castl::shared_ptr<WBatch>(new WriteBatchImpl(this, filePath, mode));
		}

		castl::shared_ptr<castl::mutex> GetWriteMutex(cacore::PathHash const& path)
		{
			return m_WriteLocks.get_or_create(path, [](auto const&) {
				return castl::make_shared<castl::mutex>();
			})->second;
		}

		castl::shared_dic<cacore::PathHash, castl::shared_ptr<castl::mutex>> m_WriteLocks;
	};

	IOBatchImpl::IOBatchImpl(castl::string_view filePath, uint64_t fileSize)
		: m_Batchs(filePath), m_FileSize(fileSize), m_SourcePath(filePath)
	{
	}

	bool IOBatchImpl::Read(uint64_t readSize, void* destination)
	{
		// design D3：越界返回 false 且**不推进**批内读位置 —— 目标内存保持原样，
		// 上层的读对象据此把自己的失败位置起来。旧实现是静默 `return`，调用方看不见。
		auto const pos = m_Batchs.GetCurrentPos();
		if (pos > m_FileSize || readSize > m_FileSize - pos)
			return false;
		m_Batchs.AppendRange(readSize, destination);
		return true;
	}
	void IOBatchImpl::Seek(uint64_t offset)
	{
		m_Batchs.Seek(offset);
	}

	uint32_t IOBatchImpl::SubmitCount() const
	{
		return m_SubmitCount;
	}

	void IOBatchImpl::SubmitAndWait()
	{
		if (m_Batchs.IsEmpty())
			return;
		++m_SubmitCount;
		// Reopen at submission time. A file may have disappeared or changed
		// since Batch() probed its size. Keep the queue intact on failure.
		std::ifstream file_src(m_SourcePath, std::ios::binary);
		if (!file_src.is_open())
			throw io_error(MakeIoErrorMessage("批读提交失败", m_SourcePath, "打不开源文件"));

		castl::vector<uint8_t> stageBuffer(m_Batchs.MaxChunkSize());
		for (auto const& chunk : m_Batchs.m_Chunks)
		{
			auto const& range = chunk.m_ChunkRange;
			file_src.seekg(range.offset, std::ios::beg);
			file_src.read(reinterpret_cast<char*>(stageBuffer.data()), range.size);
			const uint64_t bytesRead = static_cast<uint64_t>(file_src.gcount());
			if (bytesRead != range.size)
			{
				auto reason = "源文件读不足（偏移 " + std::to_string(range.offset)
					+ "、请求 " + std::to_string(range.size) + " 字节、实际读到 "
					+ std::to_string(bytesRead) + " 字节；创建批之后源文件被截短？）";
				throw io_error(MakeIoErrorMessage("批读提交失败", m_SourcePath, reason));
			}
			for (auto const& read : chunk.m_Reads)
				memcpy(read.destination, stageBuffer.data() + (read.offset - range.offset), read.size);
		}
		m_Batchs.Clear();
	}

	bool IOBatchImpl::ReadSequential(std::function<bool(Reader&)> const& decode)
	{
		SubmitAndWait(); // Finish ordinary queued reads before borrowing the cursor.
		++m_SubmitCount;
		struct FileReader final : Reader
		{
			IOBatchImpl& batch;
			std::ifstream file;
			uint64_t length = 0;
			explicit FileReader(IOBatchImpl& owner)
				: batch(owner), file(owner.m_SourcePath, std::ios::binary | std::ios::ate)
			{
				if (!file)
					throw io_error(MakeIoErrorMessage("顺序读失败", batch.m_SourcePath, "打不开源文件"));
				// A replacement may differ in size. Keep the original probe for queued reads only.
				std::streamoff const end = file.tellg();
				if (end < 0)
					throw io_error(MakeIoErrorMessage("顺序读失败", batch.m_SourcePath, "无法获取长度"));
				length = static_cast<uint64_t>(end);
				file.seekg(batch.m_Batchs.GetCurrentPos(), std::ios::beg);
				if (!file)
					throw io_error(MakeIoErrorMessage("顺序读失败", batch.m_SourcePath, "无法定位"));
			}
			bool Read(uint64_t size, void* dest) override
			{
				auto const pos = batch.m_Batchs.GetCurrentPos();
				if (pos > length || size > length - pos) return false;
				if (!size) return true;
				file.read(static_cast<char*>(dest), static_cast<std::streamsize>(size));
				if (!file || static_cast<uint64_t>(file.gcount()) != size)
					throw io_error(MakeIoErrorMessage("顺序读失败", batch.m_SourcePath, "源文件读不足"));
				batch.m_Batchs.Seek(pos + size);
				return true;
			}
		} reader(*this);
		return decode(reader);
	}

	// Caller holds the path lock. A failed probe is not proof of equality: let
	// the normal replacement path handle missing files and report write errors.
	static bool MatchesCompleteFile(castl::string const& path, castl::vector<PendingWrite> const& writes)
	{
		uint64_t expected = 0;
		for (auto const& part : writes)
		{
			if (part.offset != expected) return false;
			expected += part.size;
		}

		// Request write access as well: a read-only target must not turn an
		// otherwise failing save into a successful no-op. Never truncate to probe.
		std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary | std::ios::ate);
		if (!file)
			return false;
		std::streamoff const length = file.tellg();
		if (length < 0 || static_cast<uint64_t>(length) != expected)
			return false;
		if (writes.empty())
			return true;
		file.seekg(0, std::ios::beg);
		std::array<char, 16 * 1024> buffer;
		for (auto const& part : writes)
		{
			auto const* bytes = static_cast<char const*>(part.source);
			for (uint64_t offset = 0; offset < part.size;)
			{
				auto const size = castl::min<uint64_t>(buffer.size(), part.size - offset);
				if (!file.read(buffer.data(), static_cast<std::streamsize>(size)) ||
					std::memcmp(buffer.data(), bytes + offset, size) != 0)
					return false;
				offset += size;
			}
		}
		return true;
	}

	void WriteBatchImpl::WriteToFile(bool replace)
	{
		std::ofstream file_src;
		if (replace)
			file_src.open(m_SourcePath, std::ios::binary | std::ios::trunc);
		else
		{
			// app creates a missing file without truncating existing bytes.
			std::ofstream create(m_SourcePath, std::ios::binary | std::ios::app);
			create.close();
			file_src.open(m_SourcePath, std::ios::binary | std::ios::in | std::ios::out);
		}
		if (!file_src.is_open())
			throw io_error(MakeIoErrorMessage("批写提交失败", m_SourcePath, "打不开写目标"));

		castl::vector<char> staging;
		for (size_t begin = 0; begin < m_Writes.size();)
		{
			// Pack only consecutive requests that continue at the previous end.
			// An overlapping request must execute after all earlier ranges.
			auto const& first = m_Writes[begin];
			uint64_t end = first.offset + first.size;
			size_t next = begin + 1;
			while (next < m_Writes.size() && m_Writes[next].offset == end)
				end += m_Writes[next++].size;
			auto const size = end - first.offset;
			auto source = static_cast<char const*>(first.source);
			if (next > begin + 1)
			{
				staging.resize(size);
				for (size_t i = begin; i < next; ++i)
				{
					auto const& part = m_Writes[i];
					std::memcpy(staging.data() + (part.offset - first.offset), part.source, part.size);
				}
				source = staging.data();
			}
			file_src.seekp(static_cast<std::streamoff>(first.offset), std::ios::beg);
			file_src.write(source, static_cast<std::streamsize>(size));
			if (!file_src.good())
			{
				auto reason = "写失败（偏移 " + std::to_string(first.offset)
					+ "、请求 " + std::to_string(size) + " 字节之后流状态变坏）";
				throw io_error(MakeIoErrorMessage("批写提交失败", m_SourcePath, reason));
			}
			begin = next;
		}
		file_src.flush();
		if (!file_src.good())
			throw io_error(MakeIoErrorMessage("批写提交失败", m_SourcePath, "flush 之后流状态变坏"));
	}

	void WriteBatchImpl::SubmitAndWait()
	{
		const bool replace = m_Mode != WriteMode::Update;
		if (m_Writes.empty() && !replace)
			return;
		++m_SubmitCount;
		auto mutex = m_OwningManager->GetWriteMutex(m_FilePath);
		castl::lock_guard lock(*mutex);
		if (m_Mode != WriteMode::ReplaceIfChanged || !MatchesCompleteFile(m_SourcePath, m_Writes))
			WriteToFile(replace);

		// Consume pending ranges and replacement mode only after a successful flush.
		m_Writes.clear();
		m_Mode = WriteMode::Update;
		m_HasWrites = false;
	}

	//CA_LIBRARY_INSTANCE_LOADING_FUNCTIONS(IOManager, IOManagerImpl)
}
CA_MODULE_INSTANCE(ca_io::IOManager, ca_io::IOManagerImpl, IOManager_FS);

