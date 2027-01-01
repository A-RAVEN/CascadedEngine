#include <CommandBus/ICommandRegistry.h>
#include "JsonLite.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <sddl.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
#include <vector>

namespace cacmd
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr uint32_t kMaxMessageBytes = 1024u * 1024u; // 1 MiB hard cap

		std::string FormatUtcNowIso()
		{
			auto now = std::chrono::system_clock::now();
			std::time_t tt = std::chrono::system_clock::to_time_t(now);
			std::tm utc{};
#ifdef _WIN32
			gmtime_s(&utc, &tt);
#else
			gmtime_r(&tt, &utc);
#endif
			char buf[32];
			std::snprintf(
				buf, sizeof(buf),
				"%04d-%02d-%02dT%02d:%02d:%02dZ",
				utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
				utc.tm_hour, utc.tm_min, utc.tm_sec);
			return buf;
		}

		std::string GenerateNonceHex()
		{
			std::random_device rd;
			uint64_t a = (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
			char buf[20];
			std::snprintf(buf, sizeof(buf), "%08x", static_cast<unsigned>(a & 0xFFFFFFFFu));
			return buf;
		}

#ifdef _WIN32
		std::wstring Utf8ToWide(std::string const& s)
		{
			if (s.empty()) return {};
			int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
			if (len <= 0) return {};
			std::wstring out(static_cast<size_t>(len), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
			return out;
		}

		std::string WideToUtf8(std::wstring const& ws)
		{
			if (ws.empty()) return {};
			int len = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
			if (len <= 0) return {};
			std::string out(static_cast<size_t>(len), '\0');
			WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), len, nullptr, nullptr);
			return out;
		}

		bool BuildCurrentUserSecurityDescriptor(PSECURITY_DESCRIPTOR& outSd, std::string& outError)
		{
			outSd = nullptr;
			HANDLE token = nullptr;
			if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
			{
				outError = "OpenProcessToken failed";
				return false;
			}
			DWORD needed = 0;
			GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
			std::vector<uint8_t> buf(needed);
			if (!GetTokenInformation(token, TokenUser, buf.data(), needed, &needed))
			{
				CloseHandle(token);
				outError = "GetTokenInformation(TokenUser) failed";
				return false;
			}
			CloseHandle(token);

			auto* user = reinterpret_cast<TOKEN_USER*>(buf.data());
			LPWSTR sidStr = nullptr;
			if (!ConvertSidToStringSidW(user->User.Sid, &sidStr))
			{
				outError = "ConvertSidToStringSidW failed";
				return false;
			}
			// DACL granting GENERIC_ALL exclusively to the current user SID.
			std::wstring sddl = L"D:(A;;GA;;;" + std::wstring(sidStr) + L")";
			LocalFree(sidStr);

			if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &outSd, nullptr))
			{
				outError = "ConvertStringSecurityDescriptorToSecurityDescriptorW failed";
				return false;
			}
			return true;
		}

		bool ReadExactOverlapped(HANDLE pipe, void* dst, size_t len, HANDLE stopEvent, uint32_t timeoutMs)
		{
			uint8_t* ptr = static_cast<uint8_t*>(dst);
			size_t remaining = len;
			auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

			HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			if (!ioEvent) return false;

			while (remaining > 0)
			{
				ResetEvent(ioEvent);
				OVERLAPPED ov{};
				ov.hEvent = ioEvent;
				DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 65536u));
				DWORD bytesRead = 0;
				BOOL ok = ReadFile(pipe, ptr, chunk, &bytesRead, &ov);
				if (!ok)
				{
					DWORD err = GetLastError();
					if (err != ERROR_IO_PENDING)
					{
						CloseHandle(ioEvent);
						return false;
					}
					auto now = std::chrono::steady_clock::now();
					if (now >= deadline)
					{
						CancelIoEx(pipe, &ov);
						GetOverlappedResult(pipe, &ov, &bytesRead, TRUE);
						CloseHandle(ioEvent);
						return false;
					}
					DWORD waitMs = static_cast<DWORD>(
						std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
					HANDLE handles[2] = { ioEvent, stopEvent };
					DWORD count = stopEvent ? 2u : 1u;
					DWORD wr = WaitForMultipleObjects(count, handles, FALSE, waitMs);
					if (wr != WAIT_OBJECT_0)
					{
						CancelIoEx(pipe, &ov);
						GetOverlappedResult(pipe, &ov, &bytesRead, TRUE);
						CloseHandle(ioEvent);
						return false;
					}
					if (!GetOverlappedResult(pipe, &ov, &bytesRead, FALSE) || bytesRead == 0)
					{
						CloseHandle(ioEvent);
						return false;
					}
				}
				else if (bytesRead == 0)
				{
					CloseHandle(ioEvent);
					return false;
				}
				ptr += bytesRead;
				remaining -= bytesRead;
			}
			CloseHandle(ioEvent);
			return true;
		}

		bool WriteExactOverlapped(HANDLE pipe, void const* src, size_t len, HANDLE stopEvent, uint32_t timeoutMs)
		{
			uint8_t const* ptr = static_cast<uint8_t const*>(src);
			size_t remaining = len;
			auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

			HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			if (!ioEvent) return false;

			while (remaining > 0)
			{
				ResetEvent(ioEvent);
				OVERLAPPED ov{};
				ov.hEvent = ioEvent;
				DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 65536u));
				DWORD bytesWritten = 0;
				BOOL ok = WriteFile(pipe, ptr, chunk, &bytesWritten, &ov);
				if (!ok)
				{
					DWORD err = GetLastError();
					if (err != ERROR_IO_PENDING)
					{
						CloseHandle(ioEvent);
						return false;
					}
					auto now = std::chrono::steady_clock::now();
					if (now >= deadline)
					{
						CancelIoEx(pipe, &ov);
						GetOverlappedResult(pipe, &ov, &bytesWritten, TRUE);
						CloseHandle(ioEvent);
						return false;
					}
					DWORD waitMs = static_cast<DWORD>(
						std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
					HANDLE handles[2] = { ioEvent, stopEvent };
					DWORD count = stopEvent ? 2u : 1u;
					DWORD wr = WaitForMultipleObjects(count, handles, FALSE, waitMs);
					if (wr != WAIT_OBJECT_0)
					{
						CancelIoEx(pipe, &ov);
						GetOverlappedResult(pipe, &ov, &bytesWritten, TRUE);
						CloseHandle(ioEvent);
						return false;
					}
					if (!GetOverlappedResult(pipe, &ov, &bytesWritten, FALSE) || bytesWritten == 0)
					{
						CloseHandle(ioEvent);
						return false;
					}
				}
				else if (bytesWritten == 0)
				{
					CloseHandle(ioEvent);
					return false;
				}
				ptr += bytesWritten;
				remaining -= bytesWritten;
			}
			FlushFileBuffers(pipe);
			CloseHandle(ioEvent);
			return true;
		}

		fs::path ResolveInstanceDir(std::string const& overrideDir)
		{
			if (!overrideDir.empty())
			{
				return fs::path(Utf8ToWide(overrideDir));
			}
			wchar_t envBuf[32768]{};
			DWORD envLen = GetEnvironmentVariableW(L"CASCADED_INSTANCE_DIR", envBuf, 32768);
			if (envLen > 0 && envLen < 32768)
			{
				return fs::path(std::wstring(envBuf, envLen));
			}
			DWORD localLen = GetEnvironmentVariableW(L"LOCALAPPDATA", envBuf, 32768);
			if (localLen > 0 && localLen < 32768)
			{
				return fs::path(std::wstring(envBuf, localLen)) / L"CascadedEngine" / L"instances";
			}
			std::error_code ec;
			return fs::temp_directory_path(ec) / L"CascadedEngine" / L"instances";
		}

		std::string BuildJsonRpcError(json::Value const& idVal, int rpcCode, std::string const& errCode, std::string const& message)
		{
			json::Value resp = json::Value::Object();
			resp.objVal["jsonrpc"] = json::Value::String("2.0");
			resp.objVal["id"] = idVal;
			json::Value errObj = json::Value::Object();
			errObj.objVal["code"] = json::Value::Int(rpcCode);
			errObj.objVal["message"] = json::Value::String(message);
			json::Value dataObj = json::Value::Object();
			dataObj.objVal["errorCode"] = json::Value::String(errCode);
			errObj.objVal["data"] = std::move(dataObj);
			resp.objVal["error"] = std::move(errObj);
			return json::Serialize(resp);
		}

		std::string HandleJsonRpcMessage(ICommandRegistry& registry, std::string const& requestText)
		{
			json::Value req;
			std::string perr;
			if (!json::Parse(requestText, req, perr) || !req.IsObject())
			{
				return BuildJsonRpcError(json::Value::Null(), -32700, "E_JSON_PARSE", "Parse error: " + perr);
			}

			json::Value idVal = json::Value::Null();
			if (auto const* idPtr = req.Find("id")) idVal = *idPtr;

			auto const* methodPtr = req.Find("method");
			if (!methodPtr || !methodPtr->IsString() || methodPtr->strVal.empty())
			{
				return BuildJsonRpcError(idVal, -32600, "E_INVALID_REQUEST", "Missing string 'method'");
			}

			std::string argsJson = "{}";
			if (auto const* paramsPtr = req.Find("params"))
			{
				if (paramsPtr->IsObject())
				{
					argsJson = json::Serialize(*paramsPtr);
				}
				else if (!paramsPtr->IsNull())
				{
					return BuildJsonRpcError(idVal, -32602, "E_CMD_INVALID_ARGS", "JSON-RPC 'params' must be an object");
				}
			}

			uint32_t timeoutMs = 5000u;
			if (auto const* tPtr = req.Find("timeoutMs"); tPtr && tPtr->IsInt() && tPtr->intVal > 0)
			{
				timeoutMs = static_cast<uint32_t>(std::min<int64_t>(tPtr->intVal, 120000));
			}

			CommandResult res = registry.Execute(methodPtr->strVal, argsJson, timeoutMs, false);
			if (!res.ok)
			{
				int rpcCode = -32000;
				if (res.errorCode == "E_CMD_NOT_FOUND") rpcCode = -32601;
				else if (res.errorCode == "E_CMD_INVALID_ARGS") rpcCode = -32602;
				else if (res.errorCode == "E_CMD_TIMEOUT") rpcCode = -32005;
				else if (res.errorCode == "E_CMD_FORBIDDEN") rpcCode = -32003;
				return BuildJsonRpcError(idVal, rpcCode, res.errorCode, res.errorMessage);
			}

			json::Value resp = json::Value::Object();
			resp.objVal["jsonrpc"] = json::Value::String("2.0");
			resp.objVal["id"] = idVal;
			json::Value parsedResult;
			std::string rerr;
			if (!res.resultJson.empty() && json::Parse(res.resultJson, parsedResult, rerr))
			{
				resp.objVal["result"] = std::move(parsedResult);
			}
			else
			{
				resp.objVal["result"] = json::Value::Object();
			}
			return json::Serialize(resp);
		}

		class WindowsCommandPipeServer final : public ICommandPipeServer
		{
		public:
			~WindowsCommandPipeServer() override
			{
				Stop();
			}

			bool Start(
				std::shared_ptr<ICommandRegistry> registry,
				InstanceInfo info,
				std::string const& instanceDirOverride,
				std::string& outError) override
			{
				Stop();
				if (!registry)
				{
					outError = "Null command registry";
					return false;
				}
				if (!BuildCurrentUserSecurityDescriptor(m_sd, outError))
				{
					return false;
				}

				m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
				if (!m_stopEvent)
				{
					LocalFree(m_sd);
					m_sd = nullptr;
					outError = "CreateEventW failed";
					return false;
				}

				m_registry = std::move(registry);
				if (info.pid == 0) info.pid = static_cast<uint32_t>(GetCurrentProcessId());
				if (info.startedAtUtc.empty()) info.startedAtUtc = FormatUtcNowIso();
				if (info.pipeName.empty())
				{
					info.pipeName = "\\\\.\\pipe\\cascaded-engine-" + std::to_string(info.pid) + "-" + GenerateNonceHex();
				}
				m_pipeName = info.pipeName;
				m_registry->SetInstanceMetadata(info);

				// Verify we can create the first pipe instance synchronously before spawning listener thread.
				HANDLE initialPipe = CreatePipeInstance();
				if (initialPipe == INVALID_HANDLE_VALUE)
				{
					outError = "CreateNamedPipeW failed (err=" + std::to_string(GetLastError()) + ")";
					CloseHandle(m_stopEvent);
					m_stopEvent = nullptr;
					LocalFree(m_sd);
					m_sd = nullptr;
					m_registry.reset();
					return false;
				}

				if (!WriteInstanceFile(info, instanceDirOverride, outError))
				{
					CloseHandle(initialPipe);
					CloseHandle(m_stopEvent);
					m_stopEvent = nullptr;
					LocalFree(m_sd);
					m_sd = nullptr;
					m_registry.reset();
					return false;
				}

				m_running.store(true, std::memory_order_release);
				m_listenerThread = std::thread([this, initialPipe]() {
					AcceptLoop(initialPipe);
				});
				return true;
			}

			void Stop() override
			{
				if (!m_running.exchange(false, std::memory_order_acq_rel))
				{
					CleanupInstanceFile();
					return;
				}
				if (m_stopEvent)
				{
					SetEvent(m_stopEvent);
				}
				if (m_listenerThread.joinable())
				{
					m_listenerThread.join();
				}
				{
					std::vector<std::unique_ptr<WorkerEntry>> workers;
					{
						std::lock_guard<std::mutex> lock(m_workersMutex);
						workers.swap(m_workers);
					}
					for (auto& w : workers)
					{
						if (w && w->thread.joinable()) w->thread.join();
					}
				}
				CleanupInstanceFile();
				if (m_stopEvent)
				{
					CloseHandle(m_stopEvent);
					m_stopEvent = nullptr;
				}
				if (m_sd)
				{
					LocalFree(m_sd);
					m_sd = nullptr;
				}
				m_registry.reset();
			}

			bool IsRunning() const override
			{
				return m_running.load(std::memory_order_acquire);
			}

			std::string PipeName() const override { return m_pipeName; }
			std::string InstanceFilePath() const override { return m_instanceFilePath; }

		private:
			struct WorkerEntry
			{
				std::atomic<bool> done{ false };
				std::thread thread;
			};

			std::shared_ptr<ICommandRegistry> m_registry;
			PSECURITY_DESCRIPTOR m_sd = nullptr;
			HANDLE m_stopEvent = nullptr;
			std::atomic<bool> m_running{ false };
			std::string m_pipeName;
			std::string m_instanceFilePath;
			std::thread m_listenerThread;
			std::mutex m_workersMutex;
			std::vector<std::unique_ptr<WorkerEntry>> m_workers;

			HANDLE CreatePipeInstance() const
			{
				SECURITY_ATTRIBUTES sa{};
				sa.nLength = sizeof(SECURITY_ATTRIBUTES);
				sa.lpSecurityDescriptor = m_sd;
				sa.bInheritHandle = FALSE;
				std::wstring wname = Utf8ToWide(m_pipeName);
				return CreateNamedPipeW(
					wname.c_str(),
					PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
					PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
					PIPE_UNLIMITED_INSTANCES,
					65536u,
					65536u,
					0u,
					&sa);
			}

			bool WriteInstanceFile(InstanceInfo const& info, std::string const& overrideDir, std::string& outError)
			{
				std::error_code ec;
				fs::path dir = ResolveInstanceDir(overrideDir);
				fs::create_directories(dir, ec);
				if (ec)
				{
					outError = "Failed to create instance directory: " + ec.message();
					return false;
				}

				fs::path finalPath = dir / ("inst-" + std::to_string(info.pid) + ".json");
				fs::path tempPath = dir / ("inst-" + std::to_string(info.pid) + "." + GenerateNonceHex() + ".tmp");

				json::Value obj = json::Value::Object();
				obj.objVal["schemaVersion"] = json::Value::Int(1);
				obj.objVal["pid"] = json::Value::Int(static_cast<int64_t>(info.pid));
				obj.objVal["role"] = json::Value::String(info.role);
				obj.objVal["backend"] = json::Value::String(info.backend);
				obj.objVal["projectRoot"] = json::Value::String(info.projectRoot);
				obj.objVal["pipeName"] = json::Value::String(info.pipeName);
				obj.objVal["startedAtUtc"] = json::Value::String(info.startedAtUtc);
				json::Value caps = json::Value::Array();
				uint32_t mask = m_registry->GetAllowedFlagsMask();
				if (HasFlag(mask, ECommandFlags::ReadOnly)) caps.arrVal.push_back(json::Value::String("ReadOnly"));
				if (HasFlag(mask, ECommandFlags::Mutating)) caps.arrVal.push_back(json::Value::String("Mutating"));
				if (HasFlag(mask, ECommandFlags::EditorOnly)) caps.arrVal.push_back(json::Value::String("EditorOnly"));
				if (HasFlag(mask, ECommandFlags::DevOnly)) caps.arrVal.push_back(json::Value::String("DevOnly"));
				obj.objVal["capabilities"] = std::move(caps);

				std::string payload = json::Serialize(obj);
				{
					std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
					if (!ofs)
					{
						outError = "Failed to write instance metadata temp file";
						return false;
					}
					ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
					ofs.flush();
					if (!ofs)
					{
						outError = "Failed to flush instance metadata temp file";
						return false;
					}
				}
				if (!MoveFileExW(tempPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
				{
					fs::remove(tempPath, ec);
					outError = "Failed to atomically move instance metadata file";
					return false;
				}
				m_instanceFilePath = WideToUtf8(finalPath.wstring());
				return true;
			}

			void CleanupInstanceFile()
			{
				if (!m_instanceFilePath.empty())
				{
					std::error_code ec;
					fs::remove(fs::path(Utf8ToWide(m_instanceFilePath)), ec);
					m_instanceFilePath.clear();
				}
			}

			void PruneFinishedWorkersLocked()
			{
				for (auto it = m_workers.begin(); it != m_workers.end(); )
				{
					if ((*it)->done.load(std::memory_order_acquire))
					{
						if ((*it)->thread.joinable()) (*it)->thread.join();
						it = m_workers.erase(it);
					}
					else
					{
						++it;
					}
				}
			}

			void HandleClient(HANDLE pipe)
			{
				auto reg = m_registry;
				if (reg)
				{
					uint32_t reqLen = 0;
					if (ReadExactOverlapped(pipe, &reqLen, sizeof(reqLen), m_stopEvent, 5000u))
					{
						std::string resp;
						if (reqLen == 0 || reqLen > kMaxMessageBytes)
						{
							resp = BuildJsonRpcError(
								json::Value::Null(), -32600, "E_FRAME_TOO_LARGE",
								"Message length out of bounds (1..1048576 bytes)");
						}
						else
						{
							std::string reqBuf(reqLen, '\0');
							if (ReadExactOverlapped(pipe, reqBuf.data(), reqLen, m_stopEvent, 5000u))
							{
								resp = HandleJsonRpcMessage(*reg, reqBuf);
							}
						}
						if (!resp.empty())
						{
							if (resp.size() > kMaxMessageBytes)
							{
								resp = BuildJsonRpcError(
									json::Value::Null(), -32000, "E_RESPONSE_TOO_LARGE",
									"Response exceeds 1 MiB frame limit");
							}
							uint32_t respLen = static_cast<uint32_t>(resp.size());
							std::vector<uint8_t> frame(sizeof(respLen) + resp.size());
							std::memcpy(frame.data(), &respLen, sizeof(respLen));
							std::memcpy(frame.data() + sizeof(respLen), resp.data(), resp.size());
							(void)WriteExactOverlapped(pipe, frame.data(), frame.size(), m_stopEvent, 5000u);
						}
					}
				}
				DisconnectNamedPipe(pipe);
				CloseHandle(pipe);
			}

			void AcceptLoop(HANDLE pipe)
			{
				HANDLE connectEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
				if (!connectEvent)
				{
					CloseHandle(pipe);
					return;
				}

				while (m_running.load(std::memory_order_acquire))
				{
					if (pipe == INVALID_HANDLE_VALUE)
					{
						pipe = CreatePipeInstance();
						if (pipe == INVALID_HANDLE_VALUE)
						{
							if (WaitForSingleObject(m_stopEvent, 50) == WAIT_OBJECT_0) break;
							continue;
						}
					}

					ResetEvent(connectEvent);
					OVERLAPPED ov{};
					ov.hEvent = connectEvent;
					BOOL connected = ConnectNamedPipe(pipe, &ov);
					if (!connected)
					{
						DWORD err = GetLastError();
						if (err == ERROR_PIPE_CONNECTED)
						{
							connected = TRUE;
						}
						else if (err == ERROR_IO_PENDING)
						{
							HANDLE waits[2] = { connectEvent, m_stopEvent };
							DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
							if (wr == WAIT_OBJECT_0)
							{
								DWORD dummy = 0;
								connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE);
							}
							else
							{
								CancelIoEx(pipe, &ov);
								DWORD dummy = 0;
								GetOverlappedResult(pipe, &ov, &dummy, TRUE);
								CloseHandle(pipe);
								pipe = INVALID_HANDLE_VALUE;
								break;
							}
						}
						else
						{
							CloseHandle(pipe);
							pipe = INVALID_HANDLE_VALUE;
							continue;
						}
					}

					if (connected)
					{
						HANDLE clientPipe = pipe;
						pipe = INVALID_HANDLE_VALUE;
						std::lock_guard<std::mutex> lock(m_workersMutex);
						PruneFinishedWorkersLocked();
						auto entry = std::make_unique<WorkerEntry>();
						WorkerEntry* rawEntry = entry.get();
						entry->thread = std::thread([this, clientPipe, rawEntry]() {
							HandleClient(clientPipe);
							rawEntry->done.store(true, std::memory_order_release);
						});
						m_workers.push_back(std::move(entry));
					}
				}

				if (pipe != INVALID_HANDLE_VALUE)
				{
					CloseHandle(pipe);
				}
				CloseHandle(connectEvent);
			}
		};
#endif
	}

	std::unique_ptr<ICommandPipeServer> CreateCommandPipeServer()
	{
#ifdef _WIN32
		return std::make_unique<WindowsCommandPipeServer>();
#else
		return nullptr;
#endif
	}

	std::string ExecutePipeJsonRpc(
		std::string const& pipeName,
		std::string const& requestJson,
		uint32_t timeoutMs,
		std::string& outError)
	{
		outError.clear();
#ifndef _WIN32
		outError = "Named Pipe RPC is only implemented on Windows";
		return {};
#else
		if (requestJson.empty() || requestJson.size() > kMaxMessageBytes)
		{
			outError = "Request length out of bounds";
			return {};
		}
		uint32_t const effectiveTimeout = timeoutMs == 0 ? 5000u : timeoutMs;
		auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(effectiveTimeout);
		std::wstring wpipe = Utf8ToWide(pipeName);

		HANDLE hPipe = INVALID_HANDLE_VALUE;
		while (true)
		{
			hPipe = CreateFileW(
				wpipe.c_str(),
				GENERIC_READ | GENERIC_WRITE,
				0,
				nullptr,
				OPEN_EXISTING,
				FILE_FLAG_OVERLAPPED,
				nullptr);
			if (hPipe != INVALID_HANDLE_VALUE) break;
			DWORD err = GetLastError();
			auto now = std::chrono::steady_clock::now();
			if (err != ERROR_PIPE_BUSY || now >= deadline)
			{
				outError = "Failed to open pipe '" + pipeName + "' (err=" + std::to_string(err) + ")";
				return {};
			}
			DWORD remain = static_cast<DWORD>(
				std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
			WaitNamedPipeW(wpipe.c_str(), std::min<DWORD>(remain, 100u));
		}

		uint32_t reqLen = static_cast<uint32_t>(requestJson.size());
		std::vector<uint8_t> frame(sizeof(reqLen) + requestJson.size());
		std::memcpy(frame.data(), &reqLen, sizeof(reqLen));
		std::memcpy(frame.data() + sizeof(reqLen), requestJson.data(), requestJson.size());

		auto remainMs = [&]() -> uint32_t {
			auto now = std::chrono::steady_clock::now();
			if (now >= deadline) return 1u;
			return static_cast<uint32_t>(
				std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
		};

		if (!WriteExactOverlapped(hPipe, frame.data(), frame.size(), nullptr, remainMs()))
		{
			CloseHandle(hPipe);
			outError = "Timed out or failed writing pipe request";
			return {};
		}

		uint32_t respLen = 0;
		if (!ReadExactOverlapped(hPipe, &respLen, sizeof(respLen), nullptr, remainMs()))
		{
			CloseHandle(hPipe);
			outError = "Timed out or failed reading pipe response header";
			return {};
		}
		if (respLen == 0 || respLen > kMaxMessageBytes)
		{
			CloseHandle(hPipe);
			outError = "Invalid pipe response length";
			return {};
		}
		std::string resp(respLen, '\0');
		if (!ReadExactOverlapped(hPipe, resp.data(), respLen, nullptr, remainMs()))
		{
			CloseHandle(hPipe);
			outError = "Timed out or failed reading pipe response body";
			return {};
		}
		CloseHandle(hPipe);
		return resp;
#endif
	}
}
