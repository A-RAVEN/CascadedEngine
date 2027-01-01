#pragma once

#include <CommandBus/ICommandRegistry.h>
#include <ScriptHost/ICommandBus.h>
#include <memory>
#include <string>

namespace cacmd
{
	// Thin host adapter bridging cs_script::ICommandBus (CodeGen CA_BIND facade) to cacmd::ICommandRegistry.
	// Every string-returning method is strictly read-only to remain safe under CodeGen's two-pass string ABI.
	class ScriptCommandBusAdapter final : public cs_script::ICommandBus
	{
	public:
		explicit ScriptCommandBusAdapter(std::shared_ptr<ICommandRegistry> registry)
			: m_registry(std::move(registry))
		{
		}

		bool IsAvailable() const override
		{
			return m_registry != nullptr;
		}

		uint64_t RegisterCommand(
			castl::string const& name,
			castl::string const& schemaJson,
			uint32_t flags,
			castl::string const& ownerTag) override
		{
			if (!m_registry) return 0;
			return m_registry->RegisterManagedCommand(
				std::string(name.c_str(), name.size()),
				std::string(schemaJson.c_str(), schemaJson.size()),
				flags,
				std::string(ownerTag.c_str(), ownerTag.size()));
		}

		uint64_t RegisterCVar(
			castl::string const& name,
			castl::string const& schemaJson,
			uint32_t flags,
			castl::string const& ownerTag) override
		{
			if (!m_registry) return 0;
			return m_registry->RegisterManagedCVar(
				std::string(name.c_str(), name.size()),
				std::string(schemaJson.c_str(), schemaJson.size()),
				flags,
				std::string(ownerTag.c_str(), ownerTag.size()));
		}

		bool UnregisterHandle(uint64_t handle) override
		{
			return m_registry ? m_registry->UnregisterHandle(handle) : false;
		}

		uint32_t UnregisterOwner(castl::string const& ownerTag) override
		{
			if (!m_registry) return 0;
			return m_registry->UnregisterOwner(std::string(ownerTag.c_str(), ownerTag.size()));
		}

		castl::string PeekPendingCallJson() const override
		{
			if (!m_registry) return {};
			std::string s = m_registry->PeekPendingManagedCallJson();
			return castl::string(s.data(), s.size());
		}

		bool CompleteCall(
			uint64_t callId,
			bool ok,
			castl::string const& errorCode,
			castl::string const& resultJson) override
		{
			if (!m_registry) return false;
			return m_registry->CompleteManagedCall(
				callId,
				ok,
				std::string(errorCode.c_str(), errorCode.size()),
				std::string(resultJson.c_str(), resultJson.size()));
		}

		uint64_t ExecuteCommand(castl::string const& name, castl::string const& argsJson) override
		{
			if (!m_registry) return 0;
			return m_registry->ExecuteStored(
				std::string(name.c_str(), name.size()),
				std::string(argsJson.c_str(), argsJson.size()),
				/*callerIsMainThread=*/true);
		}

		castl::string GetExecuteResultJson(uint64_t resultId) const override
		{
			if (!m_registry) return {};
			std::string s = m_registry->GetStoredResultJson(resultId);
			return castl::string(s.data(), s.size());
		}

		castl::string ListCommandsJson(castl::string const& prefix) const override
		{
			if (!m_registry) return {};
			std::string s = m_registry->ListCommandsJson(std::string(prefix.c_str(), prefix.size()));
			return castl::string(s.data(), s.size());
		}

	private:
		std::shared_ptr<ICommandRegistry> m_registry;
	};
}
