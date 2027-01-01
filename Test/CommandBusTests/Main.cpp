#include <CommandBus/ICommandRegistry.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstdlib>
#endif

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace
{
	int g_failures = 0;

	void Check(bool cond, char const* expr, int line)
	{
		if (!cond)
		{
			std::cerr << "[FAIL] line " << line << ": " << expr << std::endl;
			++g_failures;
		}
	}
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

int main()
{
#ifdef _WIN32
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif

	using namespace cacmd;
	namespace fs = std::filesystem;

	// 1. Basic registration, RAII auto-cleanup, schema validation, CVar get/set, single-exec stored result
	{
		auto reg = CreateCommandRegistry();
		std::atomic<int> execCount{ 0 };

		CommandSpec spec;
		spec.name = "test.add";
		spec.description = "Add two integers";
		spec.thread = ECommandThread::MainThread;
		spec.flags = ECommandFlags::ReadOnly | ECommandFlags::Mutating;
		spec.ownerTag = "modA";
		spec.params = {
			{ "a", EParamType::Int64, true, "", "first" },
			{ "b", EParamType::Int64, true, "", "second" },
		};

		{
			CommandRegistration guard(reg, reg->RegisterCommand(spec, [&](std::string const& args) -> CommandResult {
				int count = ++execCount;
				return CommandResult::Ok("{\"count\":" + std::to_string(count) + ",\"args\":" + args + "}");
			}));
			CHECK(static_cast<bool>(guard));
			CHECK(reg->HasCommand("test.add"));

			// Missing required arg rejected
			auto bad1 = reg->Execute("test.add", "{\"a\":1}", 1000, true);
			CHECK(!bad1.ok && bad1.errorCode == "E_CMD_INVALID_ARGS");

			// Wrong type rejected
			auto bad2 = reg->Execute("test.add", "{\"a\":\"nope\",\"b\":2}", 1000, true);
			CHECK(!bad2.ok && bad2.errorCode == "E_CMD_INVALID_ARGS");

			// ExecuteStored runs exactly ONCE and GetStoredResultJson is stable across repeated calls
			uint64_t rid = reg->ExecuteStored("test.add", "{\"a\":3,\"b\":4}", true);
			CHECK(rid != 0);
			std::string r1 = reg->GetStoredResultJson(rid);
			std::string r2 = reg->GetStoredResultJson(rid);
			CHECK(!r1.empty() && r1 == r2);
			CHECK(r1.find("\"ok\":true") != std::string::npos);
			CHECK(execCount.load() == 1);

			// Describe returns schema
			std::string desc = reg->DescribeCommandJson("test.add");
			CHECK(desc.find("\"name\":\"test.add\"") != std::string::npos);
			CHECK(desc.find("\"required\":[\"a\",\"b\"]") != std::string::npos);
		}

		// RAII destroyed -> command unregistered
		CHECK(!reg->HasCommand("test.add"));
		auto missing = reg->Execute("test.add", "{\"a\":1,\"b\":2}", 1000, true);
		CHECK(!missing.ok && missing.errorCode == "E_CMD_NOT_FOUND");
	}

	// 2. CVar registration, read/write, callback, and owner unregister
	{
		auto reg = CreateCommandRegistry();
		std::string observed;
		CVarSpec cv;
		cv.name = "r.testScale";
		cv.description = "Test scale factor";
		cv.type = ECVarType::Double;
		cv.defaultValueJson = "1.5";
		cv.flags = static_cast<uint32_t>(ECommandFlags::Mutating);
		cv.ownerTag = "ownerX";

		uint64_t h = reg->RegisterCVar(cv, [&](std::string const& v) { observed = v; });
		CHECK(h != 0);
		CHECK(reg->HasCVar("r.testScale"));

		auto g1 = reg->Execute("cvar.get", "{\"name\":\"r.testScale\"}", 1000, true);
		CHECK(g1.ok && g1.resultJson.find("1.5") != std::string::npos);

		auto badSet = reg->Execute("cvar.set", "{\"name\":\"r.testScale\",\"value\":\"wrong\"}", 1000, true);
		CHECK(!badSet.ok && badSet.errorCode == "E_CMD_INVALID_ARGS");

		auto s1 = reg->Execute("cvar.set", "{\"name\":\"r.testScale\",\"value\":2.25}", 1000, true);
		CHECK(s1.ok && observed.find("2.25") != std::string::npos);

		CHECK(reg->UnregisterOwner("ownerX") == 1u);
		CHECK(!reg->HasCVar("r.testScale"));
	}

	// 3. Permission mask (release hides & forbids DevOnly / EditorOnly)
	{
		auto reg = CreateCommandRegistry();
		CommandSpec devSpec;
		devSpec.name = "dev.secret";
		devSpec.description = "Dev only";
		devSpec.thread = ECommandThread::AnyThread;
		devSpec.flags = ECommandFlags::ReadOnly | ECommandFlags::DevOnly;
		devSpec.ownerTag = "dev";
		CHECK(reg->RegisterCommand(devSpec, [](std::string const&) { return CommandResult::Ok("{}"); }) != 0);

		reg->SetAllowedFlagsMask(ECommandFlags::ReadOnly | ECommandFlags::Mutating);
		std::string listJson = reg->ListCommandsJson("");
		CHECK(listJson.find("dev.secret") == std::string::npos);
		auto res = reg->Execute("dev.secret", "{}", 1000, true);
		CHECK(!res.ok && res.errorCode == "E_CMD_FORBIDDEN");
	}

	// 4. Managed pending call: Peek is read-only & stable across double read; Complete wakes waiter; timeout safe
	{
		auto reg = CreateCommandRegistry();
		uint64_t mh = reg->RegisterManagedCommand(
			"cs.echo",
			"{\"description\":\"Echo\",\"params\":[{\"name\":\"msg\",\"type\":\"string\",\"required\":true}]}",
			static_cast<uint32_t>(ECommandFlags::ReadOnly),
			"game:1");
		CHECK(mh != 0);

		CommandResult bgRes;
		std::thread caller([&]() {
			bgRes = reg->Execute("cs.echo", "{\"msg\":\"hi\"}", 2000, false);
		});

		std::string p1, p2;
		for (int i = 0; i < 200; ++i)
		{
			p1 = reg->PeekPendingManagedCallJson();
			if (!p1.empty()) break;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		p2 = reg->PeekPendingManagedCallJson();
		CHECK(!p1.empty() && p1 == p2);
		CHECK(p1.find("\"name\":\"cs.echo\"") != std::string::npos);

		// Extract callId (first pending call is 1)
		CHECK(reg->CompleteManagedCall(1, true, "", "{\"echo\":\"hi\"}"));
		caller.join();
		CHECK(bgRes.ok && bgRes.resultJson.find("\"echo\":\"hi\"") != std::string::npos);
		CHECK(reg->PeekPendingManagedCallJson().empty());

		// Timeout test without popping from background thread
		auto t0 = std::chrono::steady_clock::now();
		auto toRes = reg->Execute("cs.echo", "{\"msg\":\"slow\"}", 120, false);
		auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - t0).count();
		CHECK(!toRes.ok && toRes.errorCode == "E_CMD_TIMEOUT");
		CHECK(elapsedMs >= 80 && elapsedMs < 1500);
		// Stale timed-out call still peekable until main thread drains it via CompleteManagedCall
		std::string stale = reg->PeekPendingManagedCallJson();
		CHECK(!stale.empty());
		CHECK(reg->CompleteManagedCall(2, true, "", "{}"));
		CHECK(reg->PeekPendingManagedCallJson().empty());
	}

	// 5. Concurrent register/unregister + Windows Named Pipe JSON-RPC 2.0 end-to-end
	{
		auto reg = CreateCommandRegistry();
		std::vector<std::thread> threads;
		for (int t = 0; t < 4; ++t)
		{
			threads.emplace_back([&, t]() {
				std::string owner = "worker" + std::to_string(t);
				for (int i = 0; i < 20; ++i)
				{
					CommandSpec sp;
					sp.name = "mt." + std::to_string(t) + "." + std::to_string(i);
					sp.thread = ECommandThread::AnyThread;
					sp.flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
					sp.ownerTag = owner;
					(void)reg->RegisterCommand(sp, [](std::string const&) { return CommandResult::Ok("{}"); });
				}
				reg->UnregisterOwner(owner);
			});
		}
		for (auto& th : threads) th.join();

		std::atomic<int> mainCalls{ 0 };
		CommandSpec mainSpec;
		mainSpec.name = "pipe.mainPing";
		mainSpec.description = "Ping main thread";
		mainSpec.thread = ECommandThread::MainThread;
		mainSpec.flags = static_cast<uint32_t>(ECommandFlags::ReadOnly);
		mainSpec.ownerTag = "pipeTest";
		CHECK(reg->RegisterCommand(mainSpec, [&](std::string const&) {
			int n = ++mainCalls;
			return CommandResult::Ok("{\"pong\":" + std::to_string(n) + "}");
		}) != 0);

		fs::path instDir = fs::temp_directory_path() / ("cascaded_cmdbus_test_" + std::to_string(GetCurrentProcessId()));
		std::error_code ec;
		fs::remove_all(instDir, ec);

		auto server = CreateCommandPipeServer();
		InstanceInfo info;
		info.role = "editor";
		info.backend = "vulkan";
		info.projectRoot = "E:/DummyProject";
		std::string startErr;
		CHECK(server->Start(reg, info, instDir.string(), startErr));
		CHECK(server->IsRunning());
		CHECK(fs::is_regular_file(fs::path(server->InstanceFilePath())));

		// Pump main thread on a helper loop during pipe RPC
		std::atomic<bool> stopPump{ false };
		std::thread pumpThread([&]() {
			while (!stopPump.load(std::memory_order_acquire))
			{
				reg->PumpMainThread(16);
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
		});

		std::string rpcErr;
		std::string infoResp = ExecutePipeJsonRpc(
			server->PipeName(),
			"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"meta.info\",\"params\":{}}",
			3000, rpcErr);
		CHECK(rpcErr.empty() && infoResp.find("\"role\":\"editor\"") != std::string::npos);

		std::string pingResp = ExecutePipeJsonRpc(
			server->PipeName(),
			"{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"pipe.mainPing\",\"params\":{}}",
			3000, rpcErr);
		CHECK(rpcErr.empty() && pingResp.find("\"pong\":1") != std::string::npos);
		CHECK(mainCalls.load() == 1);

		// Stop pump and verify timeout over Named Pipe returns E_CMD_TIMEOUT
		stopPump.store(true, std::memory_order_release);
		pumpThread.join();

		std::string timeoutResp = ExecutePipeJsonRpc(
			server->PipeName(),
			"{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"pipe.mainPing\",\"params\":{},\"timeoutMs\":150}",
			3000, rpcErr);
		CHECK(rpcErr.empty() && timeoutResp.find("E_CMD_TIMEOUT") != std::string::npos);

		std::string instFile = server->InstanceFilePath();
		auto stopT0 = std::chrono::steady_clock::now();
		server->Stop();
		auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - stopT0).count();
		CHECK(!server->IsRunning());
		CHECK(stopMs < 1500);
		CHECK(!fs::exists(fs::path(instFile)));

		fs::remove_all(instDir, ec);
	}

	// 6. ParseExecCommandLine
	{
		std::string cmd, args, err;
		CHECK(ParseExecCommandLine("ui.panel.open name=console flag=true count=42", cmd, args, err));
		CHECK(cmd == "ui.panel.open");
		CHECK(args.find("\"name\":\"console\"") != std::string::npos);
		CHECK(args.find("\"flag\":true") != std::string::npos);
		CHECK(args.find("\"count\":42") != std::string::npos);

		CHECK(ParseExecCommandLine("scene.info", cmd, args, err));
		CHECK(cmd == "scene.info" && args == "{}");

		// Windows path backslashes inside double quotes must not be stripped
		CHECK(ParseExecCommandLine("profiler.start path=\"C:\\Users\\test\\trace.capf\"", cmd, args, err));
		CHECK(cmd == "profiler.start" && args.find("C:\\\\Users\\\\test\\\\trace.capf") != std::string::npos);
	}

	// 7. Review regression checks: ReadOnly mask blocks Mutating, meta.batch main-thread safety & non-object args,
	//    timed-out native/managed calls do not execute ghost side effects, unpaired UTF-16 surrogates rejected.
	{
		auto reg = CreateCommandRegistry();
		std::atomic<int> ghostNativeCalls{ 0 };
		CommandSpec mutSpec;
		mutSpec.name = "test.mutMain";
		mutSpec.description = "Mutating main-thread command";
		mutSpec.thread = ECommandThread::MainThread;
		mutSpec.flags = static_cast<uint32_t>(ECommandFlags::Mutating);
		mutSpec.ownerTag = "test";
		CHECK(reg->RegisterCommand(mutSpec, [&](std::string const&) {
			ghostNativeCalls.fetch_add(1);
			return CommandResult::Ok("{\"ok\":true}");
		}) != 0);

		uint64_t mh = reg->RegisterManagedCommand(
			"test.managedCmd",
			"{\"description\":\"Managed test\"}",
			static_cast<uint32_t>(ECommandFlags::ReadOnly),
			"game:9");
		CHECK(mh != 0);

		// 7a. ReadOnly mask MUST block Mutating commands
		reg->SetAllowedFlagsMask(static_cast<uint32_t>(ECommandFlags::ReadOnly));
		CHECK(reg->ListCommandsJson("").find("test.mutMain") == std::string::npos);
		auto forb = reg->Execute("test.mutMain", "{}", 1000, true);
		CHECK(!forb.ok && forb.errorCode == "E_CMD_FORBIDDEN");
		reg->SetAllowedFlagsMask(ECommandFlags::ReadOnly | ECommandFlags::Mutating | ECommandFlags::EditorOnly | ECommandFlags::DevOnly);

		// 7b. meta.batch on main thread calling managed command returns E_CMD_MANAGED_REENTRANT immediately (no deadlock!)
		auto t0 = std::chrono::steady_clock::now();
		auto batchRes = reg->Execute(
			"meta.batch",
			"{\"calls\":[{\"name\":\"test.managedCmd\"}],\"timeoutMs\":2000}",
			3000, true);
		auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - t0).count();
		CHECK(batchRes.ok && batchRes.resultJson.find("E_CMD_MANAGED_REENTRANT") != std::string::npos);
		CHECK(elapsedMs < 500);

		// 7c. meta.batch rejects non-object args (e.g., array [1,2,3])
		auto badBatch = reg->Execute(
			"meta.batch",
			"{\"calls\":[{\"name\":\"meta.info\",\"args\":[1,2,3]}]}",
			1000, true);
		CHECK(!badBatch.ok && badBatch.errorCode == "E_CMD_INVALID_ARGS");

		// 7d. Timed-out native MainThread call MUST NOT execute handler when pumped later
		CommandResult nativeToRes;
		std::thread bgNative([&]() {
			nativeToRes = reg->Execute("test.mutMain", "{}", 80, false);
		});
		bgNative.join();
		CHECK(!nativeToRes.ok && nativeToRes.errorCode == "E_CMD_TIMEOUT");
		reg->PumpMainThread(16);
		CHECK(ghostNativeCalls.load() == 0);

		// 7e. Timed-out managed call exposes timedOut sentinel in PeekPendingManagedCallJson (immutable across double read)
		CommandResult managedToRes;
		std::thread bgManaged([&]() {
			managedToRes = reg->Execute("test.managedCmd", "{}", 80, false);
		});
		bgManaged.join();
		CHECK(!managedToRes.ok && managedToRes.errorCode == "E_CMD_TIMEOUT");
		std::string peek1 = reg->PeekPendingManagedCallJson();
		std::string peek2 = reg->PeekPendingManagedCallJson();
		CHECK(peek1 == peek2 && peek1.find("\"timedOut\":true") != std::string::npos);

		// 7f. Unpaired UTF-16 surrogates rejected by JSON parser
		auto surrRes = reg->Execute("meta.describe", "{\"name\":\"\\uD800\"}", 1000, true);
		CHECK(!surrRes.ok && surrRes.errorCode == "E_CMD_INVALID_ARGS");
		auto lowSurrRes = reg->Execute("meta.describe", "{\"name\":\"\\uDC00\"}", 1000, true);
		CHECK(!lowSurrRes.ok && lowSurrRes.errorCode == "E_CMD_INVALID_ARGS");
	}

	if (g_failures == 0)
	{
		std::cout << "[PASS] CommandBusTests all checks passed." << std::endl;
		return 0;
	}
	std::cerr << "[FAIL] CommandBusTests failures=" << g_failures << std::endl;
	return 1;
}
