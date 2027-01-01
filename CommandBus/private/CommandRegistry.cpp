#include <CommandBus/ICommandRegistry.h>
#include "JsonLite.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <unordered_map>

namespace cacmd
{
	namespace
	{
		char const* ParamTypeName(EParamType t)
		{
			switch (t)
			{
			case EParamType::Bool: return "bool";
			case EParamType::Int64: return "int64";
			case EParamType::Double: return "double";
			case EParamType::String: return "string";
			case EParamType::Json: return "json";
			}
			return "string";
		}

		bool TryParseParamType(std::string const& s, EParamType& out)
		{
			if (s == "bool" || s == "boolean") { out = EParamType::Bool; return true; }
			if (s == "int" || s == "int64" || s == "integer") { out = EParamType::Int64; return true; }
			if (s == "double" || s == "float" || s == "number") { out = EParamType::Double; return true; }
			if (s == "string") { out = EParamType::String; return true; }
			if (s == "json" || s == "object" || s == "array" || s == "any") { out = EParamType::Json; return true; }
			return false;
		}

		char const* CVarTypeName(ECVarType t)
		{
			switch (t)
			{
			case ECVarType::Bool: return "bool";
			case ECVarType::Int64: return "int64";
			case ECVarType::Double: return "double";
			case ECVarType::String: return "string";
			}
			return "string";
		}

		bool TryParseCVarType(std::string const& s, ECVarType& out)
		{
			if (s == "bool" || s == "boolean") { out = ECVarType::Bool; return true; }
			if (s == "int" || s == "int64" || s == "integer") { out = ECVarType::Int64; return true; }
			if (s == "double" || s == "float" || s == "number") { out = ECVarType::Double; return true; }
			if (s == "string") { out = ECVarType::String; return true; }
			return false;
		}

		char const* ThreadName(ECommandThread t)
		{
			return t == ECommandThread::AnyThread ? "AnyThread" : "MainThread";
		}

		json::Value FlagsToJsonArray(uint32_t flags)
		{
			json::Value arr = json::Value::Array();
			if (HasFlag(flags, ECommandFlags::ReadOnly)) arr.arrVal.push_back(json::Value::String("ReadOnly"));
			if (HasFlag(flags, ECommandFlags::Mutating)) arr.arrVal.push_back(json::Value::String("Mutating"));
			if (HasFlag(flags, ECommandFlags::EditorOnly)) arr.arrVal.push_back(json::Value::String("EditorOnly"));
			if (HasFlag(flags, ECommandFlags::DevOnly)) arr.arrVal.push_back(json::Value::String("DevOnly"));
			if (HasFlag(flags, ECommandFlags::Hidden)) arr.arrVal.push_back(json::Value::String("Hidden"));
			return arr;
		}

		bool ValidateParamValue(EParamType type, json::Value const& val)
		{
			switch (type)
			{
			case EParamType::Bool: return val.IsBool();
			case EParamType::Int64: return val.IsInt();
			case EParamType::Double: return val.IsNumber();
			case EParamType::String: return val.IsString();
			case EParamType::Json: return true;
			}
			return false;
		}

		bool ValidateCVarValue(ECVarType type, json::Value const& val, json::Value& normalized)
		{
			switch (type)
			{
			case ECVarType::Bool:
				if (!val.IsBool()) return false;
				normalized = val;
				return true;
			case ECVarType::Int64:
				if (!val.IsInt()) return false;
				normalized = val;
				return true;
			case ECVarType::Double:
				if (!val.IsNumber()) return false;
				normalized = json::Value::Double(val.AsDouble());
				return true;
			case ECVarType::String:
				if (!val.IsString()) return false;
				normalized = val;
				return true;
			}
			return false;
		}

		json::Value DefaultCVarValue(ECVarType type)
		{
			switch (type)
			{
			case ECVarType::Bool: return json::Value::Bool(false);
			case ECVarType::Int64: return json::Value::Int(0);
			case ECVarType::Double: return json::Value::Double(0.0);
			case ECVarType::String: return json::Value::String("");
			}
			return json::Value::String("");
		}

		thread_local bool t_inMainThreadDispatch = false;

		struct MainThreadDispatchScope
		{
			bool prev = false;
			explicit MainThreadDispatchScope(bool active) : prev(t_inMainThreadDispatch)
			{
				if (active) t_inMainThreadDispatch = true;
			}
			~MainThreadDispatchScope()
			{
				t_inMainThreadDispatch = prev;
			}
		};

		bool IsCommandAllowedByMask(uint32_t cmdFlags, uint32_t allowedMask)
		{
			if (HasFlag(cmdFlags, ECommandFlags::Mutating) && !HasFlag(allowedMask, ECommandFlags::Mutating))
				return false;
			if (HasFlag(cmdFlags, ECommandFlags::EditorOnly) && !HasFlag(allowedMask, ECommandFlags::EditorOnly))
				return false;
			if (HasFlag(cmdFlags, ECommandFlags::DevOnly) && !HasFlag(allowedMask, ECommandFlags::DevOnly))
				return false;
			return true;
		}

		struct CommandEntry
		{
			uint64_t handle = 0;
			CommandSpec spec;
			CommandHandler handler;
			bool isManaged = false;
			bool isBuiltin = false;
		};

		struct CVarEntry
		{
			uint64_t handle = 0;
			CVarSpec spec;
			json::Value value;
			CVarChangedCallback onChanged;
		};

		struct PendingNativeCall
		{
			std::string name;
			std::string argsJson;
			std::atomic<bool> timedOut{ false };
			std::mutex mtx;
			std::condition_variable cv;
			bool done = false;
			bool fireAndForget = false;
			CommandResult result;
		};

		struct PendingManagedCall
		{
			uint64_t callId = 0;
			std::string name;
			std::string argsJson;
			std::string payloadJson;         // immutable once enqueued for safe CodeGen two-pass read
			std::string timedOutPayloadJson; // immutable timed-out sentinel for safe read-only Peek
			std::atomic<bool> timedOut{ false };
			bool fireAndForget = false;
			std::mutex mtx;
			std::condition_variable cv;
			bool done = false;
			CommandResult result;
		};

		struct StoredResultSlot
		{
			uint64_t id = 0;
			std::string json;
		};

		class CommandRegistryImpl final : public ICommandRegistry
		{
		public:
			CommandRegistryImpl()
			{
				RegisterBuiltins();
			}

			uint64_t RegisterCommand(CommandSpec const& spec, CommandHandler handler) override
			{
				if (spec.name.empty() || !handler) return 0;
				std::lock_guard<std::mutex> lock(m_mutex);
				if (m_commands.find(spec.name) != m_commands.end()) return 0;
				uint64_t const handle = ++m_nextHandle;
				CommandEntry entry;
				entry.handle = handle;
				entry.spec = spec;
				entry.handler = std::move(handler);
				entry.isManaged = false;
				entry.isBuiltin = false;
				m_commands.emplace(spec.name, std::move(entry));
				m_handleToCommand.emplace(handle, spec.name);
				return handle;
			}

			uint64_t RegisterCVar(CVarSpec const& spec, CVarChangedCallback onChanged) override
			{
				if (spec.name.empty()) return 0;
				json::Value initialVal = DefaultCVarValue(spec.type);
				if (!spec.defaultValueJson.empty())
				{
					json::Value parsed;
					std::string err;
					if (!json::Parse(spec.defaultValueJson, parsed, err)) return 0;
					json::Value norm;
					if (!ValidateCVarValue(spec.type, parsed, norm)) return 0;
					initialVal = std::move(norm);
				}
				std::lock_guard<std::mutex> lock(m_mutex);
				if (m_cvars.find(spec.name) != m_cvars.end()) return 0;
				uint64_t const handle = ++m_nextHandle;
				CVarEntry entry;
				entry.handle = handle;
				entry.spec = spec;
				entry.value = std::move(initialVal);
				entry.onChanged = std::move(onChanged);
				m_cvars.emplace(spec.name, std::move(entry));
				m_handleToCVar.emplace(handle, spec.name);
				return handle;
			}

			bool UnregisterHandle(uint64_t handle) override
			{
				if (handle == 0) return false;
				std::lock_guard<std::mutex> lock(m_mutex);
				auto cmdIt = m_handleToCommand.find(handle);
				if (cmdIt != m_handleToCommand.end())
				{
					m_commands.erase(cmdIt->second);
					m_handleToCommand.erase(cmdIt);
					return true;
				}
				auto cvarIt = m_handleToCVar.find(handle);
				if (cvarIt != m_handleToCVar.end())
				{
					m_cvars.erase(cvarIt->second);
					m_handleToCVar.erase(cvarIt);
					return true;
				}
				return false;
			}

			uint32_t UnregisterOwner(std::string const& ownerTag) override
			{
				if (ownerTag.empty()) return 0;
				uint32_t removed = 0;
				std::lock_guard<std::mutex> lock(m_mutex);
				for (auto it = m_commands.begin(); it != m_commands.end(); )
				{
					if (!it->second.isBuiltin && it->second.spec.ownerTag == ownerTag)
					{
						m_handleToCommand.erase(it->second.handle);
						it = m_commands.erase(it);
						++removed;
					}
					else
					{
						++it;
					}
				}
				for (auto it = m_cvars.begin(); it != m_cvars.end(); )
				{
					if (it->second.spec.ownerTag == ownerTag)
					{
						m_handleToCVar.erase(it->second.handle);
						it = m_cvars.erase(it);
						++removed;
					}
					else
					{
						++it;
					}
				}
				return removed;
			}

			bool HasCommand(std::string const& name) const override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				return m_commands.find(name) != m_commands.end();
			}

			bool HasCVar(std::string const& name) const override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				return m_cvars.find(name) != m_cvars.end();
			}

			CommandResult Execute(
				std::string const& name,
				std::string const& argsJson,
				uint32_t timeoutMs,
				bool callerIsMainThread) override
			{
				MainThreadDispatchScope mainScope(callerIsMainThread);
				bool const onMainThread = callerIsMainThread || t_inMainThreadDispatch;
				CommandSpec specCopy;
				CommandHandler handlerCopy;
				bool isManaged = false;
				uint32_t allowedMask = 0xFFFFFFFFu;
				{
					std::lock_guard<std::mutex> lock(m_mutex);
					allowedMask = m_allowedFlagsMask;
					auto it = m_commands.find(name);
					if (it == m_commands.end())
					{
						return CommandResult::Error("E_CMD_NOT_FOUND", "Command not found: " + name);
					}
					if (!IsCommandAllowedByMask(it->second.spec.flags, allowedMask))
					{
						return CommandResult::Error("E_CMD_FORBIDDEN", "Command is forbidden by current host policy: " + name);
					}
					specCopy = it->second.spec;
					handlerCopy = it->second.handler;
					isManaged = it->second.isManaged;
				}

				std::string normalizedArgs = argsJson.empty() ? "{}" : argsJson;
				std::string validationErr;
				if (!ValidateArgs(specCopy, normalizedArgs, validationErr))
				{
					return CommandResult::Error("E_CMD_INVALID_ARGS", validationErr);
				}

				uint32_t const effectiveTimeout = timeoutMs == 0 ? 5000u : timeoutMs;

				if (isManaged)
				{
					if (onMainThread)
					{
						return CommandResult::Error(
							"E_CMD_MANAGED_REENTRANT",
							"Managed command must be invoked via managed local dispatch on main thread or from IPC thread: " + name);
					}
					auto pending = std::make_shared<PendingManagedCall>();
					pending->name = name;
					pending->argsJson = normalizedArgs;
					{
						std::lock_guard<std::mutex> lock(m_managedMutex);
						pending->callId = ++m_nextManagedCallId;
						json::Value payload = json::Value::Object();
						payload.objVal["callId"] = json::Value::Int(static_cast<int64_t>(pending->callId));
						payload.objVal["name"] = json::Value::String(pending->name);
						payload.objVal["argsJson"] = json::Value::String(pending->argsJson);
						pending->payloadJson = json::Serialize(payload);
						json::Value toPayload = json::Value::Object();
						toPayload.objVal["callId"] = json::Value::Int(static_cast<int64_t>(pending->callId));
						toPayload.objVal["timedOut"] = json::Value::Bool(true);
						pending->timedOutPayloadJson = json::Serialize(toPayload);
						m_pendingManagedCalls.push_back(pending);
					}

					std::unique_lock<std::mutex> waitLock(pending->mtx);
					bool const finished = pending->cv.wait_for(
						waitLock,
						std::chrono::milliseconds(effectiveTimeout),
						[&]() { return pending->done; });
					if (!finished)
					{
						// Mark timed out without popping from background thread so PeekPendingManagedCallJson
						// remains strictly immutable across CodeGen two-pass reads on the main thread.
						pending->timedOut.store(true, std::memory_order_release);
						return CommandResult::Error("E_CMD_TIMEOUT", "Timed out waiting for managed command: " + name);
					}
					return pending->result;
				}

				if (specCopy.thread == ECommandThread::AnyThread || onMainThread)
				{
					return InvokeHandlerSafe(handlerCopy, normalizedArgs);
				}

				// Enqueue for host main-thread pump.
				auto pending = std::make_shared<PendingNativeCall>();
				pending->name = name;
				pending->argsJson = normalizedArgs;
				{
					std::lock_guard<std::mutex> lock(m_nativeQueueMutex);
					m_pendingNativeCalls.push_back(pending);
				}

				std::unique_lock<std::mutex> waitLock(pending->mtx);
				bool const finished = pending->cv.wait_for(
					waitLock,
					std::chrono::milliseconds(effectiveTimeout),
					[&]() { return pending->done; });
				if (!finished)
				{
					pending->timedOut.store(true, std::memory_order_release);
					return CommandResult::Error("E_CMD_TIMEOUT", "Timed out waiting for main-thread command: " + name);
				}
				return pending->result;
			}

			bool EnqueueMainThread(std::string const& name, std::string const& argsJson) override
			{
				bool isManaged = false;
				CommandSpec specCopy;
				{
					std::lock_guard<std::mutex> lock(m_mutex);
					auto it = m_commands.find(name);
					if (it == m_commands.end()) return false;
					if (!IsCommandAllowedByMask(it->second.spec.flags, m_allowedFlagsMask)) return false;
					isManaged = it->second.isManaged;
					specCopy = it->second.spec;
				}
				std::string normalizedArgs = argsJson.empty() ? "{}" : argsJson;
				std::string validationErr;
				if (!ValidateArgs(specCopy, normalizedArgs, validationErr)) return false;

				if (isManaged)
				{
					auto pending = std::make_shared<PendingManagedCall>();
					pending->name = name;
					pending->argsJson = normalizedArgs;
					pending->fireAndForget = true;
					std::lock_guard<std::mutex> lock(m_managedMutex);
					pending->callId = ++m_nextManagedCallId;
					json::Value payload = json::Value::Object();
					payload.objVal["callId"] = json::Value::Int(static_cast<int64_t>(pending->callId));
					payload.objVal["name"] = json::Value::String(pending->name);
					payload.objVal["argsJson"] = json::Value::String(pending->argsJson);
					pending->payloadJson = json::Serialize(payload);
					m_pendingManagedCalls.push_back(pending);
					return true;
				}

				auto pending = std::make_shared<PendingNativeCall>();
				pending->name = name;
				pending->argsJson = normalizedArgs;
				pending->fireAndForget = true;
				std::lock_guard<std::mutex> lock(m_nativeQueueMutex);
				m_pendingNativeCalls.push_back(pending);
				return true;
			}

			std::string ListCommandsJson(std::string const& prefix) const override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				json::Value arr = json::Value::Array();
				for (auto const& kv : m_commands)
				{
					auto const& entry = kv.second;
					if (!IsCommandAllowedByMask(entry.spec.flags, m_allowedFlagsMask)) continue;
					if (HasFlag(entry.spec.flags, ECommandFlags::Hidden) && prefix.empty()) continue;
					if (!prefix.empty() && entry.spec.name.rfind(prefix, 0) != 0) continue;

					json::Value item = json::Value::Object();
					item.objVal["name"] = json::Value::String(entry.spec.name);
					item.objVal["description"] = json::Value::String(entry.spec.description);
					item.objVal["thread"] = json::Value::String(ThreadName(entry.spec.thread));
					item.objVal["flags"] = FlagsToJsonArray(entry.spec.flags);
					item.objVal["owner"] = json::Value::String(entry.spec.ownerTag);
					item.objVal["source"] = json::Value::String(entry.isManaged ? "managed" : (entry.isBuiltin ? "builtin" : "native"));
					arr.arrVal.push_back(std::move(item));
				}
				json::Value root = json::Value::Object();
				root.objVal["commands"] = std::move(arr);
				return json::Serialize(root);
			}

			std::string DescribeCommandJson(std::string const& name) const override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				auto it = m_commands.find(name);
				if (it == m_commands.end() || !IsCommandAllowedByMask(it->second.spec.flags, m_allowedFlagsMask))
				{
					return {};
				}
				auto const& entry = it->second;
				json::Value root = json::Value::Object();
				root.objVal["name"] = json::Value::String(entry.spec.name);
				root.objVal["description"] = json::Value::String(entry.spec.description);
				root.objVal["thread"] = json::Value::String(ThreadName(entry.spec.thread));
				root.objVal["flags"] = FlagsToJsonArray(entry.spec.flags);
				root.objVal["owner"] = json::Value::String(entry.spec.ownerTag);
				root.objVal["source"] = json::Value::String(entry.isManaged ? "managed" : (entry.isBuiltin ? "builtin" : "native"));

				json::Value paramsArr = json::Value::Array();
				json::Value propsObj = json::Value::Object();
				json::Value reqArr = json::Value::Array();
				for (auto const& p : entry.spec.params)
				{
					json::Value pObj = json::Value::Object();
					pObj.objVal["name"] = json::Value::String(p.name);
					pObj.objVal["type"] = json::Value::String(ParamTypeName(p.type));
					pObj.objVal["required"] = json::Value::Bool(p.required);
					pObj.objVal["description"] = json::Value::String(p.description);
					if (!p.defaultJson.empty())
					{
						json::Value defVal;
						std::string derr;
						if (json::Parse(p.defaultJson, defVal, derr))
						{
							pObj.objVal["default"] = std::move(defVal);
						}
					}
					paramsArr.arrVal.push_back(pObj);

					json::Value propSchema = json::Value::Object();
					propSchema.objVal["type"] = json::Value::String(ParamTypeName(p.type));
					propSchema.objVal["description"] = json::Value::String(p.description);
					propsObj.objVal[p.name] = std::move(propSchema);
					if (p.required)
					{
						reqArr.arrVal.push_back(json::Value::String(p.name));
					}
				}
				root.objVal["params"] = std::move(paramsArr);
				json::Value schemaObj = json::Value::Object();
				schemaObj.objVal["type"] = json::Value::String("object");
				schemaObj.objVal["properties"] = std::move(propsObj);
				schemaObj.objVal["required"] = std::move(reqArr);
				root.objVal["schema"] = std::move(schemaObj);
				return json::Serialize(root);
			}

			uint32_t PumpMainThread(uint32_t maxCommands) override
			{
				MainThreadDispatchScope mainScope(true);
				uint32_t processed = 0;
				while (processed < maxCommands)
				{
					std::shared_ptr<PendingNativeCall> pending;
					{
						std::lock_guard<std::mutex> lock(m_nativeQueueMutex);
						if (m_pendingNativeCalls.empty()) break;
						pending = std::move(m_pendingNativeCalls.front());
						m_pendingNativeCalls.pop_front();
					}

					if (pending->timedOut.load(std::memory_order_acquire))
					{
						++processed;
						continue;
					}

					CommandHandler handlerCopy;
					bool found = false;
					bool allowed = true;
					{
						std::lock_guard<std::mutex> lock(m_mutex);
						auto it = m_commands.find(pending->name);
						if (it != m_commands.end() && !it->second.isManaged)
						{
							found = true;
							allowed = IsCommandAllowedByMask(it->second.spec.flags, m_allowedFlagsMask);
							handlerCopy = it->second.handler;
						}
					}

					CommandResult res;
					if (!found)
					{
						res = CommandResult::Error("E_CMD_NOT_FOUND", "Command unregistered before execution: " + pending->name);
					}
					else if (!allowed)
					{
						res = CommandResult::Error("E_CMD_FORBIDDEN", "Command forbidden: " + pending->name);
					}
					else
					{
						res = InvokeHandlerSafe(handlerCopy, pending->argsJson);
					}

					if (!pending->fireAndForget)
					{
						std::lock_guard<std::mutex> waitLock(pending->mtx);
						pending->result = std::move(res);
						pending->done = true;
						pending->cv.notify_all();
					}
					++processed;
				}
				return processed;
			}

			void SetAllowedFlagsMask(uint32_t mask) override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				m_allowedFlagsMask = mask;
			}

			uint32_t GetAllowedFlagsMask() const override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				return m_allowedFlagsMask;
			}

			void SetInstanceMetadata(InstanceInfo const& info) override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				m_instanceInfo = info;
			}

			InstanceInfo GetInstanceMetadata() const override
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				return m_instanceInfo;
			}

			uint64_t RegisterManagedCommand(
				std::string const& name,
				std::string const& schemaJson,
				uint32_t flags,
				std::string const& ownerTag) override
			{
				if (name.empty()) return 0;
				CommandSpec spec;
				spec.name = name;
				spec.flags = flags;
				spec.thread = ECommandThread::MainThread;
				spec.ownerTag = ownerTag;
				spec.rawSchemaJson = schemaJson;

				if (!schemaJson.empty())
				{
					json::Value parsed;
					std::string err;
					if (json::Parse(schemaJson, parsed, err) && parsed.IsObject())
					{
						if (auto* d = parsed.Find("description"); d && d->IsString())
							spec.description = d->strVal;
						if (auto* params = parsed.Find("params"); params && params->IsArray())
						{
							for (auto const& item : params->arrVal)
							{
								if (!item.IsObject()) continue;
								auto* pName = item.Find("name");
								if (!pName || !pName->IsString() || pName->strVal.empty()) continue;
								CommandParamSpec ps;
								ps.name = pName->strVal;
								if (auto* pType = item.Find("type"); pType && pType->IsString())
									(void)TryParseParamType(pType->strVal, ps.type);
								if (auto* pReq = item.Find("required"); pReq && pReq->IsBool())
									ps.required = pReq->boolVal;
								if (auto* pDesc = item.Find("description"); pDesc && pDesc->IsString())
									ps.description = pDesc->strVal;
								if (auto* pDef = item.Find("default"))
									ps.defaultJson = json::Serialize(*pDef);
								spec.params.push_back(std::move(ps));
							}
						}
					}
				}

				std::lock_guard<std::mutex> lock(m_mutex);
				if (m_commands.find(name) != m_commands.end()) return 0;
				uint64_t const handle = ++m_nextHandle;
				CommandEntry entry;
				entry.handle = handle;
				entry.spec = std::move(spec);
				entry.isManaged = true;
				entry.isBuiltin = false;
				m_commands.emplace(name, std::move(entry));
				m_handleToCommand.emplace(handle, name);
				return handle;
			}

			uint64_t RegisterManagedCVar(
				std::string const& name,
				std::string const& schemaJson,
				uint32_t flags,
				std::string const& ownerTag) override
			{
				if (name.empty()) return 0;
				CVarSpec spec;
				spec.name = name;
				spec.flags = flags;
				spec.ownerTag = ownerTag;
				if (!schemaJson.empty())
				{
					json::Value parsed;
					std::string err;
					if (!json::Parse(schemaJson, parsed, err) || !parsed.IsObject())
						return 0;
					if (auto* d = parsed.Find("description"); d && d->IsString())
						spec.description = d->strVal;
					if (auto* t = parsed.Find("type"); t && t->IsString())
					{
						if (!TryParseCVarType(t->strVal, spec.type)) return 0;
					}
					if (auto* def = parsed.Find("default"))
					{
						spec.defaultValueJson = json::Serialize(*def);
					}
				}
				return RegisterCVar(spec, {});
			}

			std::string PeekPendingManagedCallJson() const override
			{
				std::lock_guard<std::mutex> lock(m_managedMutex);
				if (m_pendingManagedCalls.empty()) return {};
				auto const& front = m_pendingManagedCalls.front();
				if (front->timedOut.load(std::memory_order_acquire) && !front->timedOutPayloadJson.empty())
					return front->timedOutPayloadJson;
				return front->payloadJson;
			}

			bool CompleteManagedCall(
				uint64_t callId,
				bool ok,
				std::string const& errorCode,
				std::string const& resultJson) override
			{
				std::shared_ptr<PendingManagedCall> target;
				{
					std::lock_guard<std::mutex> lock(m_managedMutex);
					for (auto it = m_pendingManagedCalls.begin(); it != m_pendingManagedCalls.end(); ++it)
					{
						if ((*it)->callId == callId)
						{
							target = std::move(*it);
							m_pendingManagedCalls.erase(it);
							break;
						}
					}
				}
				if (!target) return false;
				if (!target->fireAndForget && !target->timedOut.load(std::memory_order_acquire))
				{
					std::lock_guard<std::mutex> waitLock(target->mtx);
					target->result.ok = ok;
					target->result.errorCode = ok ? std::string() : (errorCode.empty() ? "E_CMD_FAILED" : errorCode);
					target->result.errorMessage = ok ? std::string() : resultJson;
					target->result.resultJson = ok ? (resultJson.empty() ? "{}" : resultJson) : "null";
					target->done = true;
					target->cv.notify_all();
				}
				return true;
			}

			uint64_t ExecuteStored(
				std::string const& name,
				std::string const& argsJson,
				bool callerIsMainThread) override
			{
				CommandResult res = Execute(name, argsJson, 5000u, callerIsMainThread);
				json::Value obj = json::Value::Object();
				obj.objVal["ok"] = json::Value::Bool(res.ok);
				obj.objVal["errorCode"] = json::Value::String(res.errorCode);
				obj.objVal["errorMessage"] = json::Value::String(res.errorMessage);
				json::Value parsedResult;
				std::string perr;
				if (!res.resultJson.empty() && json::Parse(res.resultJson, parsedResult, perr))
				{
					obj.objVal["result"] = std::move(parsedResult);
				}
				else
				{
					obj.objVal["result"] = json::Value::Null();
				}

				std::lock_guard<std::mutex> lock(m_resultsMutex);
				uint64_t const id = ++m_nextResultId;
				size_t const slot = static_cast<size_t>((id - 1u) % kResultRingSize);
				m_resultRing[slot].id = id;
				m_resultRing[slot].json = json::Serialize(obj);
				return id;
			}

			std::string GetStoredResultJson(uint64_t resultId) const override
			{
				if (resultId == 0) return {};
				std::lock_guard<std::mutex> lock(m_resultsMutex);
				size_t const slot = static_cast<size_t>((resultId - 1u) % kResultRingSize);
				if (m_resultRing[slot].id == resultId)
				{
					return m_resultRing[slot].json;
				}
				return {};
			}

		private:
			static constexpr size_t kResultRingSize = 64u;

			mutable std::mutex m_mutex;
			uint64_t m_nextHandle = 0;
			uint32_t m_allowedFlagsMask = 0xFFFFFFFFu;
			InstanceInfo m_instanceInfo;
			std::map<std::string, CommandEntry> m_commands;
			std::unordered_map<uint64_t, std::string> m_handleToCommand;
			std::map<std::string, CVarEntry> m_cvars;
			std::unordered_map<uint64_t, std::string> m_handleToCVar;

			std::mutex m_nativeQueueMutex;
			std::deque<std::shared_ptr<PendingNativeCall>> m_pendingNativeCalls;

			mutable std::mutex m_managedMutex;
			uint64_t m_nextManagedCallId = 0;
			std::deque<std::shared_ptr<PendingManagedCall>> m_pendingManagedCalls;

			mutable std::mutex m_resultsMutex;
			uint64_t m_nextResultId = 0;
			StoredResultSlot m_resultRing[kResultRingSize]{};

			static CommandResult InvokeHandlerSafe(CommandHandler const& handler, std::string const& argsJson)
			{
				try
				{
					return handler(argsJson);
				}
				catch (std::exception const& ex)
				{
					return CommandResult::Error("E_CMD_EXCEPTION", ex.what());
				}
				catch (...)
				{
					return CommandResult::Error("E_CMD_EXCEPTION", "Unknown C++ exception");
				}
			}

			static bool ValidateArgs(CommandSpec const& spec, std::string const& argsJson, std::string& outErr)
			{
				json::Value root;
				std::string perr;
				if (!json::Parse(argsJson, root, perr) || !root.IsObject())
				{
					outErr = "Command arguments must be a JSON object" + (perr.empty() ? std::string() : (": " + perr));
					return false;
				}
				for (auto const& p : spec.params)
				{
					auto const* found = root.Find(p.name);
					if (!found)
					{
						if (p.required)
						{
							outErr = "Missing required parameter: " + p.name;
							return false;
						}
						continue;
					}
					if (!ValidateParamValue(p.type, *found))
					{
						outErr = "Parameter '" + p.name + "' has invalid type (expected " + ParamTypeName(p.type) + ")";
						return false;
					}
				}
				return true;
			}

			void RegisterBuiltinInternal(CommandSpec spec, CommandHandler handler)
			{
				uint64_t const handle = ++m_nextHandle;
				CommandEntry entry;
				entry.handle = handle;
				entry.spec = std::move(spec);
				entry.handler = std::move(handler);
				entry.isManaged = false;
				entry.isBuiltin = true;
				std::string const name = entry.spec.name;
				m_commands.emplace(name, std::move(entry));
				m_handleToCommand.emplace(handle, name);
			}

			void RegisterBuiltins()
			{
				// meta.info
				{
					CommandSpec spec;
					spec.name = "meta.info";
					spec.description = "Return metadata about this running CascadedEngine instance.";
					spec.thread = ECommandThread::AnyThread;
					spec.flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
					spec.ownerTag = "builtin";
					RegisterBuiltinInternal(std::move(spec), [this](std::string const&) -> CommandResult {
						InstanceInfo info = GetInstanceMetadata();
						json::Value obj = json::Value::Object();
						obj.objVal["pid"] = json::Value::Int(static_cast<int64_t>(info.pid));
						obj.objVal["role"] = json::Value::String(info.role);
						obj.objVal["backend"] = json::Value::String(info.backend);
						obj.objVal["projectRoot"] = json::Value::String(info.projectRoot);
						obj.objVal["pipeName"] = json::Value::String(info.pipeName);
						obj.objVal["startedAtUtc"] = json::Value::String(info.startedAtUtc);
						obj.objVal["capabilities"] = FlagsToJsonArray(GetAllowedFlagsMask());
						return CommandResult::Ok(json::Serialize(obj));
					});
				}
				// meta.list
				{
					CommandSpec spec;
					spec.name = "meta.list";
					spec.description = "List all registered engine commands visible to this session.";
					spec.thread = ECommandThread::AnyThread;
					spec.flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
					spec.ownerTag = "builtin";
					spec.params.push_back({ "prefix", EParamType::String, false, "\"\"", "Optional command name prefix filter." });
					RegisterBuiltinInternal(std::move(spec), [this](std::string const& argsJson) -> CommandResult {
						std::string prefix;
						json::Value args;
						std::string err;
						if (json::Parse(argsJson, args, err) && args.IsObject())
						{
							if (auto* p = args.Find("prefix"); p && p->IsString()) prefix = p->strVal;
						}
						return CommandResult::Ok(ListCommandsJson(prefix));
					});
				}
				// meta.describe
				{
					CommandSpec spec;
					spec.name = "meta.describe";
					spec.description = "Describe a registered command including parameter schema, flags, and thread affinity.";
					spec.thread = ECommandThread::AnyThread;
					spec.flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
					spec.ownerTag = "builtin";
					spec.params.push_back({ "name", EParamType::String, true, "", "Exact command name to describe." });
					RegisterBuiltinInternal(std::move(spec), [this](std::string const& argsJson) -> CommandResult {
						json::Value args;
						std::string err;
						if (!json::Parse(argsJson, args, err) || !args.IsObject())
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid args JSON");
						auto* nameVal = args.Find("name");
						if (!nameVal || !nameVal->IsString() || nameVal->strVal.empty())
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Missing required parameter: name");
						std::string desc = DescribeCommandJson(nameVal->strVal);
						if (desc.empty())
							return CommandResult::Error("E_CMD_NOT_FOUND", "Command not found: " + nameVal->strVal);
						return CommandResult::Ok(std::move(desc));
					});
				}
				// meta.batch
				{
					CommandSpec spec;
					spec.name = "meta.batch";
					spec.description = "Execute a sequence of commands in order and return each result.";
					spec.thread = ECommandThread::AnyThread;
					spec.flags = static_cast<uint32_t>(ECommandFlags::Mutating);
					spec.ownerTag = "builtin";
					spec.params.push_back({ "calls", EParamType::Json, true, "[]", "Array of {name, args} objects." });
					spec.params.push_back({ "timeoutMs", EParamType::Int64, false, "5000", "Per-call timeout in milliseconds." });
					RegisterBuiltinInternal(std::move(spec), [this](std::string const& argsJson) -> CommandResult {
						json::Value args;
						std::string err;
						if (!json::Parse(argsJson, args, err) || !args.IsObject())
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid args JSON");
						auto* callsVal = args.Find("calls");
						if (!callsVal || !callsVal->IsArray())
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Parameter 'calls' must be a JSON array");
						uint32_t perTimeout = 5000u;
						if (auto* t = args.Find("timeoutMs"); t && t->IsInt() && t->intVal > 0)
							perTimeout = static_cast<uint32_t>(std::min<int64_t>(t->intVal, 60000));

						json::Value results = json::Value::Array();
						for (auto const& c : callsVal->arrVal)
						{
							if (!c.IsObject())
								return CommandResult::Error("E_CMD_INVALID_ARGS", "Each batch call must be an object");
							auto* cn = c.Find("name");
							if (!cn || !cn->IsString() || cn->strVal.empty() || cn->strVal == "meta.batch")
								return CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid command name in meta.batch");
							std::string subArgs = "{}";
							if (auto* ca = c.Find("args"))
							{
								if (!ca->IsNull() && !ca->IsObject())
									return CommandResult::Error("E_CMD_INVALID_ARGS", "Batch call 'args' must be a JSON object");
								if (ca->IsObject())
									subArgs = json::Serialize(*ca);
							}
							CommandResult sub = Execute(cn->strVal, subArgs, perTimeout, t_inMainThreadDispatch);
							json::Value item = json::Value::Object();
							item.objVal["name"] = json::Value::String(cn->strVal);
							item.objVal["ok"] = json::Value::Bool(sub.ok);
							item.objVal["errorCode"] = json::Value::String(sub.errorCode);
							item.objVal["errorMessage"] = json::Value::String(sub.errorMessage);
							json::Value parsedSub;
							std::string serr;
							if (json::Parse(sub.resultJson, parsedSub, serr))
								item.objVal["result"] = std::move(parsedSub);
							else
								item.objVal["result"] = json::Value::Null();
							results.arrVal.push_back(std::move(item));
						}
						json::Value out = json::Value::Object();
						out.objVal["results"] = std::move(results);
						return CommandResult::Ok(json::Serialize(out));
					});
				}
				// cvar.list
				{
					CommandSpec spec;
					spec.name = "cvar.list";
					spec.description = "List all registered CVars and their current values.";
					spec.thread = ECommandThread::AnyThread;
					spec.flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
					spec.ownerTag = "builtin";
					spec.params.push_back({ "prefix", EParamType::String, false, "\"\"", "Optional CVar prefix filter." });
					RegisterBuiltinInternal(std::move(spec), [this](std::string const& argsJson) -> CommandResult {
						std::string prefix;
						json::Value args;
						std::string err;
						if (json::Parse(argsJson, args, err) && args.IsObject())
						{
							if (auto* p = args.Find("prefix"); p && p->IsString()) prefix = p->strVal;
						}
						std::lock_guard<std::mutex> lock(m_mutex);
						json::Value arr = json::Value::Array();
						for (auto const& kv : m_cvars)
						{
							auto const& c = kv.second;
							if (!IsCommandAllowedByMask(c.spec.flags, m_allowedFlagsMask)) continue;
							if (!prefix.empty() && c.spec.name.rfind(prefix, 0) != 0) continue;
							json::Value item = json::Value::Object();
							item.objVal["name"] = json::Value::String(c.spec.name);
							item.objVal["type"] = json::Value::String(CVarTypeName(c.spec.type));
							item.objVal["description"] = json::Value::String(c.spec.description);
							item.objVal["flags"] = FlagsToJsonArray(c.spec.flags);
							item.objVal["owner"] = json::Value::String(c.spec.ownerTag);
							item.objVal["value"] = c.value;
							arr.arrVal.push_back(std::move(item));
						}
						json::Value out = json::Value::Object();
						out.objVal["cvars"] = std::move(arr);
						return CommandResult::Ok(json::Serialize(out));
					});
				}
				// cvar.get
				{
					CommandSpec spec;
					spec.name = "cvar.get";
					spec.description = "Get the current value of a registered CVar.";
					spec.thread = ECommandThread::AnyThread;
					spec.flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
					spec.ownerTag = "builtin";
					spec.params.push_back({ "name", EParamType::String, true, "", "Exact CVar name." });
					RegisterBuiltinInternal(std::move(spec), [this](std::string const& argsJson) -> CommandResult {
						json::Value args;
						std::string err;
						if (!json::Parse(argsJson, args, err) || !args.IsObject())
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid args JSON");
						auto* nameVal = args.Find("name");
						if (!nameVal || !nameVal->IsString() || nameVal->strVal.empty())
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Missing required parameter: name");
						std::lock_guard<std::mutex> lock(m_mutex);
						auto it = m_cvars.find(nameVal->strVal);
						if (it == m_cvars.end())
							return CommandResult::Error("E_CMD_NOT_FOUND", "CVar not found: " + nameVal->strVal);
						if (!IsCommandAllowedByMask(it->second.spec.flags, m_allowedFlagsMask))
							return CommandResult::Error("E_CMD_FORBIDDEN", "CVar forbidden: " + nameVal->strVal);
						json::Value out = json::Value::Object();
						out.objVal["name"] = json::Value::String(it->second.spec.name);
						out.objVal["type"] = json::Value::String(CVarTypeName(it->second.spec.type));
						out.objVal["value"] = it->second.value;
						return CommandResult::Ok(json::Serialize(out));
					});
				}
				// cvar.set
				{
					CommandSpec spec;
					spec.name = "cvar.set";
					spec.description = "Set a registered CVar value.";
					spec.thread = ECommandThread::MainThread;
					spec.flags = static_cast<uint32_t>(ECommandFlags::Mutating);
					spec.ownerTag = "builtin";
					spec.params.push_back({ "name", EParamType::String, true, "", "Exact CVar name." });
					spec.params.push_back({ "value", EParamType::Json, true, "", "New value matching the CVar type." });
					RegisterBuiltinInternal(std::move(spec), [this](std::string const& argsJson) -> CommandResult {
						json::Value args;
						std::string err;
						if (!json::Parse(argsJson, args, err) || !args.IsObject())
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid args JSON");
						auto* nameVal = args.Find("name");
						auto* valPtr = args.Find("value");
						if (!nameVal || !nameVal->IsString() || nameVal->strVal.empty() || !valPtr)
							return CommandResult::Error("E_CMD_INVALID_ARGS", "Missing required parameters: name, value");

						CVarChangedCallback cbCopy;
						std::string serializedVal;
						std::string typeName;
						{
							std::lock_guard<std::mutex> lock(m_mutex);
							auto it = m_cvars.find(nameVal->strVal);
							if (it == m_cvars.end())
								return CommandResult::Error("E_CMD_NOT_FOUND", "CVar not found: " + nameVal->strVal);
							if (!IsCommandAllowedByMask(it->second.spec.flags, m_allowedFlagsMask))
								return CommandResult::Error("E_CMD_FORBIDDEN", "CVar forbidden: " + nameVal->strVal);
							if (HasFlag(it->second.spec.flags, ECommandFlags::ReadOnly) && !HasFlag(it->second.spec.flags, ECommandFlags::Mutating))
								return CommandResult::Error("E_CMD_FORBIDDEN", "CVar is read-only: " + nameVal->strVal);
							json::Value norm;
							if (!ValidateCVarValue(it->second.spec.type, *valPtr, norm))
							{
								return CommandResult::Error(
									"E_CMD_INVALID_ARGS",
									"CVar '" + it->second.spec.name + "' expects type " + CVarTypeName(it->second.spec.type));
							}
							it->second.value = norm;
							serializedVal = json::Serialize(norm);
							typeName = CVarTypeName(it->second.spec.type);
							cbCopy = it->second.onChanged;
						}
						if (cbCopy)
						{
							try { cbCopy(serializedVal); }
							catch (...) {}
						}
						json::Value out = json::Value::Object();
						out.objVal["name"] = json::Value::String(nameVal->strVal);
						out.objVal["type"] = json::Value::String(typeName);
						json::Value parsedVal;
						std::string perr;
						if (json::Parse(serializedVal, parsedVal, perr))
							out.objVal["value"] = std::move(parsedVal);
						return CommandResult::Ok(json::Serialize(out));
					});
				}
			}
		};
	}

	std::shared_ptr<ICommandRegistry> CreateCommandRegistry()
	{
		return std::make_shared<CommandRegistryImpl>();
	}

	bool ParseExecCommandLine(
		std::string const& text,
		std::string& outCommandName,
		std::string& outArgsJson,
		std::string& outError)
	{
		outCommandName.clear();
		outArgsJson = "{}";
		outError.clear();

		size_t pos = 0;
		auto skipWs = [&]() {
			while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n'))
				++pos;
		};
		skipWs();
		if (pos >= text.size())
		{
			outError = "Empty --exec command";
			return false;
		}
		size_t nameStart = pos;
		while (pos < text.size() && text[pos] != ' ' && text[pos] != '\t')
			++pos;
		outCommandName = text.substr(nameStart, pos - nameStart);
		skipWs();
		if (pos >= text.size())
		{
			outArgsJson = "{}";
			return true;
		}
		if (text[pos] == '{')
		{
			std::string raw = text.substr(pos);
			json::Value parsed;
			std::string perr;
			if (!json::Parse(raw, parsed, perr) || !parsed.IsObject())
			{
				outError = "Invalid JSON object in --exec: " + perr;
				return false;
			}
			outArgsJson = json::Serialize(parsed);
			return true;
		}

		json::Value argsObj = json::Value::Object();
		while (pos < text.size())
		{
			skipWs();
			if (pos >= text.size()) break;
			size_t eq = text.find('=', pos);
			if (eq == std::string::npos || eq == pos)
			{
				outError = "Expected key=value in --exec arguments near: " + text.substr(pos);
				return false;
			}
			std::string key = text.substr(pos, eq - pos);
			pos = eq + 1;
			std::string valStr;
			bool quoted = false;
			if (pos < text.size() && text[pos] == '"')
			{
				quoted = true;
				++pos;
				while (pos < text.size() && text[pos] != '"')
				{
					if (text[pos] == '\\' && pos + 1 < text.size() &&
						(text[pos + 1] == '"' || text[pos + 1] == '\\'))
					{
						++pos;
					}
					valStr.push_back(text[pos++]);
				}
				if (pos >= text.size() || text[pos] != '"')
				{
					outError = "Unterminated quoted value in --exec for key: " + key;
					return false;
				}
				++pos;
			}
			else
			{
				size_t valStart = pos;
				while (pos < text.size() && text[pos] != ' ' && text[pos] != '\t')
					++pos;
				valStr = text.substr(valStart, pos - valStart);
			}

			if (quoted)
			{
				argsObj.objVal[key] = json::Value::String(valStr);
			}
			else if (valStr == "true")
			{
				argsObj.objVal[key] = json::Value::Bool(true);
			}
			else if (valStr == "false")
			{
				argsObj.objVal[key] = json::Value::Bool(false);
			}
			else
			{
				json::Value numVal;
				std::string nerr;
				if (json::Parse(valStr, numVal, nerr) && numVal.IsNumber())
				{
					argsObj.objVal[key] = std::move(numVal);
				}
				else
				{
					argsObj.objVal[key] = json::Value::String(valStr);
				}
			}
		}
		outArgsJson = json::Serialize(argsObj);
		return true;
	}
}
