#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cacmd
{
	enum class ECommandFlags : uint32_t
	{
		None = 0u,
		ReadOnly = 1u << 0,
		Mutating = 1u << 1,
		EditorOnly = 1u << 2,
		DevOnly = 1u << 3,
		Hidden = 1u << 4,
	};

	inline constexpr uint32_t operator|(ECommandFlags a, ECommandFlags b)
	{
		return static_cast<uint32_t>(a) | static_cast<uint32_t>(b);
	}

	inline constexpr uint32_t operator|(uint32_t a, ECommandFlags b)
	{
		return a | static_cast<uint32_t>(b);
	}

	inline constexpr bool HasFlag(uint32_t mask, ECommandFlags flag)
	{
		return (mask & static_cast<uint32_t>(flag)) != 0u;
	}

	enum class ECommandThread : uint8_t
	{
		MainThread = 0,
		AnyThread = 1,
	};

	enum class EParamType : uint8_t
	{
		Bool = 0,
		Int64 = 1,
		Double = 2,
		String = 3,
		Json = 4,
	};

	struct CommandParamSpec
	{
		std::string name;
		EParamType type = EParamType::String;
		bool required = false;
		std::string defaultJson;
		std::string description;
	};

	struct CommandSpec
	{
		std::string name;
		std::string description;
		std::vector<CommandParamSpec> params;
		ECommandThread thread = ECommandThread::MainThread;
		uint32_t flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
		std::string ownerTag;
		// Optional pre-built JSON schema object (used by managed commands or custom specs).
		std::string rawSchemaJson;
	};

	enum class ECVarType : uint8_t
	{
		Bool = 0,
		Int64 = 1,
		Double = 2,
		String = 3,
	};

	struct CVarSpec
	{
		std::string name;
		std::string description;
		ECVarType type = ECVarType::String;
		std::string defaultValueJson;
		uint32_t flags = static_cast<uint32_t>(ECommandFlags::Mutating);
		std::string ownerTag;
	};

	struct CommandResult
	{
		bool ok = false;
		std::string errorCode;
		std::string errorMessage;
		std::string resultJson = "null";

		static CommandResult Ok(std::string json = "{}")
		{
			CommandResult r;
			r.ok = true;
			r.resultJson = json.empty() ? "{}" : std::move(json);
			return r;
		}

		static CommandResult Error(std::string code, std::string message)
		{
			CommandResult r;
			r.ok = false;
			r.errorCode = std::move(code);
			r.errorMessage = std::move(message);
			r.resultJson = "null";
			return r;
		}
	};

	using CommandHandler = std::function<CommandResult(std::string const& argsJson)>;
	using CVarChangedCallback = std::function<void(std::string const& newValueJson)>;

	struct InstanceInfo
	{
		uint32_t pid = 0;
		std::string role;        // "editor" | "player"
		std::string backend;     // "vulkan" | "d3d12"
		std::string projectRoot;
		std::string pipeName;
		std::string startedAtUtc;
		uint32_t allowedFlagsMask = 0xFFFFFFFFu;
	};

	class ICommandRegistry
	{
	public:
		virtual ~ICommandRegistry() = default;

		virtual uint64_t RegisterCommand(CommandSpec const& spec, CommandHandler handler) = 0;
		virtual uint64_t RegisterCVar(CVarSpec const& spec, CVarChangedCallback onChanged = {}) = 0;
		virtual bool UnregisterHandle(uint64_t handle) = 0;
		virtual uint32_t UnregisterOwner(std::string const& ownerTag) = 0;

		virtual bool HasCommand(std::string const& name) const = 0;
		virtual bool HasCVar(std::string const& name) const = 0;

		virtual CommandResult Execute(
			std::string const& name,
			std::string const& argsJson,
			uint32_t timeoutMs = 5000u,
			bool callerIsMainThread = false) = 0;

		// Non-blocking dispatch (e.g. for --exec startup commands on main thread).
		// C++ commands execute during PumpMainThread; managed commands enqueue into the managed pump.
		virtual bool EnqueueMainThread(std::string const& name, std::string const& argsJson) = 0;

		virtual std::string ListCommandsJson(std::string const& prefix = {}) const = 0;
		virtual std::string DescribeCommandJson(std::string const& name) const = 0;
		virtual uint32_t PumpMainThread(uint32_t maxCommands = 32u) = 0;

		virtual void SetAllowedFlagsMask(uint32_t mask) = 0;
		virtual uint32_t GetAllowedFlagsMask() const = 0;
		virtual void SetInstanceMetadata(InstanceInfo const& info) = 0;
		virtual InstanceInfo GetInstanceMetadata() const = 0;

		// Managed bridge support (used by cs_script::ICommandBus host implementation).
		virtual uint64_t RegisterManagedCommand(
			std::string const& name,
			std::string const& schemaJson,
			uint32_t flags,
			std::string const& ownerTag) = 0;
		virtual uint64_t RegisterManagedCVar(
			std::string const& name,
			std::string const& schemaJson,
			uint32_t flags,
			std::string const& ownerTag) = 0;
		virtual std::string PeekPendingManagedCallJson() const = 0;
		virtual bool CompleteManagedCall(
			uint64_t callId,
			bool ok,
			std::string const& errorCode,
			std::string const& resultJson) = 0;
		virtual uint64_t ExecuteStored(
			std::string const& name,
			std::string const& argsJson,
			bool callerIsMainThread) = 0;
		virtual std::string GetStoredResultJson(uint64_t resultId) const = 0;
	};

	class CommandRegistration
	{
	public:
		CommandRegistration() = default;
		CommandRegistration(std::weak_ptr<ICommandRegistry> registry, uint64_t handle)
			: m_registry(std::move(registry)), m_handle(handle)
		{
		}

		CommandRegistration(CommandRegistration const&) = delete;
		CommandRegistration& operator=(CommandRegistration const&) = delete;

		CommandRegistration(CommandRegistration&& other) noexcept
			: m_registry(std::move(other.m_registry)), m_handle(other.m_handle)
		{
			other.m_handle = 0;
		}

		CommandRegistration& operator=(CommandRegistration&& other) noexcept
		{
			if (this != &other)
			{
				Reset();
				m_registry = std::move(other.m_registry);
				m_handle = other.m_handle;
				other.m_handle = 0;
			}
			return *this;
		}

		~CommandRegistration() { Reset(); }

		void Reset()
		{
			if (m_handle != 0)
			{
				if (auto reg = m_registry.lock())
				{
					reg->UnregisterHandle(m_handle);
				}
				m_handle = 0;
			}
		}

		uint64_t Handle() const { return m_handle; }
		explicit operator bool() const { return m_handle != 0; }

	private:
		std::weak_ptr<ICommandRegistry> m_registry;
		uint64_t m_handle = 0;
	};

	using CVarRegistration = CommandRegistration;

	class ICommandPipeServer
	{
	public:
		virtual ~ICommandPipeServer() = default;
		virtual bool Start(
			std::shared_ptr<ICommandRegistry> registry,
			InstanceInfo info,
			std::string const& instanceDirOverride,
			std::string& outError) = 0;
		virtual void Stop() = 0;
		virtual bool IsRunning() const = 0;
		virtual std::string PipeName() const = 0;
		virtual std::string InstanceFilePath() const = 0;
	};

	std::shared_ptr<ICommandRegistry> CreateCommandRegistry();
	std::unique_ptr<ICommandPipeServer> CreateCommandPipeServer();

	// Helper to send a single framed JSON-RPC 2.0 request to a local Named Pipe with a hard timeout.
	std::string ExecutePipeJsonRpc(
		std::string const& pipeName,
		std::string const& requestJson,
		uint32_t timeoutMs,
		std::string& outError);

	// Convenience helper for parsing a simple --exec string like `ui.panel.open name=console` or `scene.info`.
	bool ParseExecCommandLine(
		std::string const& text,
		std::string& outCommandName,
		std::string& outArgsJson,
		std::string& outError);
}
