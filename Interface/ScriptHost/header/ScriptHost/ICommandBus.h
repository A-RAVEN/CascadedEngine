#pragma once

#include <CASTL/CAString.h>
#include <CodeGenMeta.h>
#include <stdint.h>

namespace cs_script
{
	// Narrow cross-boundary facade for the engine-wide self-registering Command & CVar Bus (CLI-01).
	// Generated bindings live in Scripting.Managed.dll so both Editor and GameScripts can register
	// commands/CVars and query/execute engine commands safely on the main thread.
	//
	// IMPORTANT (CodeGen two-pass string return): Every method returning castl::string is strictly
	// read-only and returns stable data across consecutive length+copy calls. Side-effectful
	// operations return scalars (uint64_t handle/resultId or bool).
	CA_BIND()
	class ICommandBus
	{
	public:
		virtual ~ICommandBus() = default;
		virtual bool IsAvailable() const = 0;
		virtual uint64_t RegisterCommand(castl::string const& name, castl::string const& schemaJson, uint32_t flags, castl::string const& ownerTag) = 0;
		virtual uint64_t RegisterCVar(castl::string const& name, castl::string const& schemaJson, uint32_t flags, castl::string const& ownerTag) = 0;
		virtual bool UnregisterHandle(uint64_t handle) = 0;
		virtual uint32_t UnregisterOwner(castl::string const& ownerTag) = 0;
		virtual castl::string PeekPendingCallJson() const = 0;
		virtual bool CompleteCall(uint64_t callId, bool ok, castl::string const& errorCode, castl::string const& resultJson) = 0;
		virtual uint64_t ExecuteCommand(castl::string const& name, castl::string const& argsJson) = 0;
		virtual castl::string GetExecuteResultJson(uint64_t resultId) const = 0;
		virtual castl::string ListCommandsJson(castl::string const& prefix) const = 0;
	};
}
