#pragma once
#ifdef CA_SHADER_LIFETIME_PROBES
#include "../../../Tools/GpuSyncTrace.h"
#include <fstream>
#include <filesystem>
#include <vector>
#include <stdexcept>

// One isolated backend per audit process. Keep raw receipts in memory until
// shutdown so that the timed pass never writes a trace from the hot path.
namespace buffer_audit
{
	using U = unsigned long long;
	inline U Now() noexcept
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}
	struct Constraint { U count, stride, usage, group; };
	struct Receipt
	{
		char const* tag;
		U time, request, page, slice, offset, size, reserved, allocated, heap, base, res, obj, group, ns;
		char const* reason;
	};
	struct Native
	{
		U graph, cmd, queue, submit, type, obj, res, offset, size, write;
	};
	struct Session
	{
		std::vector<Constraint> plan;
		std::vector<Receipt> rows;
		std::vector<Native> commands;
		U recording = 0;
		std::mutex lock;
		bool lost = false, constrained = false;
		U run = 0, setup = 0, overhead = 0;
		Session()
		{
			auto key = std::getenv("CASCADED_BUFFER_RECEIPTS");
			if (!key) return;
			run = std::strtoull(key, nullptr, 10);
			auto start = Now();
			rows.reserve(65536);
			commands.reserve(131072);
			if (auto path = _wgetenv(L"CASCADED_BUFFER_GROUPS"))
			{
				std::ifstream stream{std::filesystem::path(path)};
				U n = 0;
				if (!(stream >> n) || !n || n > 16384) throw std::runtime_error("Invalid group count");
				plan.resize(n);
				for (auto& row : plan)
					if (!(stream >> row.count >> row.stride >> row.usage >> row.group))
						throw std::runtime_error("Invalid group descriptor");
				std::string tail;
				if (stream >> tail) throw std::runtime_error("Unexpected group data");
				constrained = true;
			}
			setup = Now() - start;
		}
		U Match(U request, U count, U stride, U usage)
		{
			if (!constrained) return 0;
			auto const& row = plan.at(request-1);
			if (count != row.count || stride != row.stride || usage != row.usage)
				throw std::runtime_error("Group plan descriptor mismatch");
			return row.group;
		}
		void Add(Receipt row) noexcept
		{
			std::lock_guard guard(lock);
			if (rows.size() >= 65536) lost = true;
			else rows.push_back(row);
			overhead += Now() - row.time;
		}
		void Record(Native row) noexcept
		{
			auto start = Now();
			std::lock_guard guard(lock);
			if (commands.size() >= 131072) lost = true;
			else commands.push_back(row);
			recording += Now()-start;
		}
		~Session()
		{
			if (!run) return;
			std::ofstream c("commands.txt");
			c << run << ' ' << gs_trace::poolGeneration << ' ' << commands.size() << ' '
			  << lost << ' ' << recording << '\n';
			for (auto const& x : commands)
				c << x.graph << ' ' << x.cmd << ' ' << x.queue << ' ' << x.submit << ' ' << x.type << ' '
				  << x.obj << ' ' << x.res << ' ' << x.offset << ' ' << x.size << ' ' << x.write << '\n';
			c << "end " << run << '\n';
			std::ofstream f("storage.txt");
			f << run << ' ' << gs_trace::instance << ' ' << gs_trace::poolGeneration << ' '
			  << rows.size() << ' ' << lost << ' ' << plan.size() << ' ' << setup << ' ' << overhead << '\n';
			for (auto& r : rows)
				f << r.tag << ' ' << r.time << ' ' << r.request << ' ' << r.page << ' ' << r.slice << ' '
				  << r.offset << ' ' << r.size << ' ' << r.reserved << ' ' << r.allocated << ' ' << r.heap << ' '
				  << r.base << ' ' << r.res << ' ' << r.obj << ' ' << r.group << ' ' << r.ns << ' '
				  << (r.reason ? r.reason : "-") << '\n';
			f << "end " << run << '\n';
		}
	};
	inline Session& Get()
	{
		static Session session;
		return session;
	}
}
#endif
