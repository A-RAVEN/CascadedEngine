#include <GPUMemoryLedger.h>
#include <cstdio>
#include <latch>
#include <thread>

namespace
{
	using namespace graphics_backend::gpu_memory;
	auto empty = [](Snapshot&) {};
	Record Buffer(uint64_t bytes)
	{
		return {Purpose::Buffer, bytes, bytes, 16, "fixture", "local"};
	}
}

bool RunGPUMemoryLedgerTest()
{
#define CHECK_MEMORY(expr) do { if (!(expr)) { std::printf("GPU memory ledger FAILED line %d: %s\n", __LINE__, #expr); return false; } } while (false)
	uint64_t total = UINT64_MAX - 1;
	CHECK_MEMORY(Add(total, 1) && !Add(total, 1) && total == UINT64_MAX);
	CHECK_MEMORY(!Product(UINT64_MAX, 2) && Product(0, UINT64_MAX) == 0 && Product(20, 4) == 80);
	CHECK_MEMORY(!Utilization(0, 0) && !Utilization(3, 2) && Utilization(0, 10) == 0.0);
	Ledger ledger;
	ledger.Open("fixture", false, "local");
	{
		auto ignored = ledger.Track(Buffer(80));
		unsigned calls = 0;
		auto off = ledger.Capture(Mode::Detailed, "off", [&](Snapshot&) { ++calls; });
		CHECK_MEMORY(off.status == Status::Disabled && !calls && !off.detailedScans && off.events.empty());
	}
	ledger.Open("fixture", true, "local");
	const uint64_t exact = (uint64_t{1} << 53) + 1;
	auto one = ledger.Track(Buffer(exact));
	auto alias = Record{Purpose::Graph, 128, 160, 64, "fixture", "local", 1, 42};
	auto a = ledger.Track(alias);
	auto b = ledger.Track(alias);
	auto borrowed = ledger.Track({Purpose::External, {}, {}, {}, "external", "external", 1, 0,
		false, false, "borrowed"});
	auto snapshot = ledger.Capture(Mode::Summary, "hold", empty);
	CHECK_MEMORY(snapshot.status == Status::Ready && snapshot.groups.size() == 3 && !snapshot.detailedScans);
	CHECK_MEMORY(snapshot.groups[0].bucket == ">65536" && snapshot.groups[0].allocated == exact);
	const auto& group = snapshot.groups[1];
	CHECK_MEMORY(group.objects == 2 && group.requested == 256 && group.allocations == 1 &&
		group.allocated == 160 && group.unattributed == 2);
	CHECK_MEMORY(!snapshot.groups[2].allocations && snapshot.groups[2].unknownRequests == 1);
	a.Reset();
	b.Reset();
	one.Reset();
	borrowed.Reset();
	auto check = ledger.Capture(Mode::Detailed, "release", [](Snapshot& s) {
		s.domains.push_back({"allocator", "empty", "fixture", 0, 0, 0, 0, 0, 0});
		s.domains.push_back({"allocator", "full", "fixture", 1, 64, 1, 64, 0, 0});
		s.domains.push_back({"allocator", "partial", "fixture", 1, 320, 2, 112, 2, 128});
		s.budgets.push_back({"empty", "unavailable", {}, {}, "unavailable"});
	});
	CHECK_MEMORY(check.status == Status::Ready && check.groups.empty() && check.events.size() == 3 &&
		check.events[1].released == 2 && check.domains[2].freeBytes == 208 && check.detailedScans == 1);
	CHECK_MEMORY(ledger.Capture(Mode::Detailed, "bad-domain", [](Snapshot& s) {
		s.domains.push_back({"main", "a", "fixture", 1, 32, 1, 31, 1, 2});
	}).status == Status::Incomplete);
	auto domainStatus = [&](uint64_t blocks, uint64_t capacity, uint64_t allocations,
		uint64_t allocated, Measurement ranges, Measurement largest) {
		return ledger.Capture(Mode::Detailed, "domain-counts", [&](Snapshot& s) {
			s.domains.push_back({"main", "a", "fixture", blocks, capacity, allocations, allocated, ranges, largest});
			if (!ranges) s.domains.back().rangeReason = "unavailable";
		}).status;
	};
	CHECK_MEMORY(domainStatus(1, 8, 0, 0, 2, 7) == Status::Ready);
	CHECK_MEMORY(domainStatus(1, 8, 0, 0, 2, 3) == Status::Ready);
	CHECK_MEMORY(domainStatus(1, 8, 0, 0, {}, {}) == Status::Ready);
	CHECK_MEMORY(domainStatus(0, 8, 1, 8, 0, 0) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(1, 0, 0, 0, 0, 0) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(9, 8, 1, 8, 0, 0) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(1, 8, 0, 8, 0, 0) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(1, 8, 1, 0, 0, 0) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(1, 8, 9, 8, 0, 0) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(1, 8, 0, 0, 3, 7) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(1, UINT64_MAX, 0, 0, UINT64_MAX, 2) == Status::Incomplete);
	CHECK_MEMORY(domainStatus(1, UINT64_MAX, 0, 0, UINT64_MAX, 1) == Status::Ready);
	CHECK_MEMORY(ledger.Capture(Mode::Detailed, "failure", [](Snapshot&) { throw 1; }).status == Status::Failed);
	{
		auto overflow1 = ledger.Track(Buffer(UINT64_MAX));
		auto overflow2 = ledger.Track(Buffer(1));
		CHECK_MEMORY(ledger.Capture(Mode::Summary, "overflow", empty).status == Status::Incomplete);
	}
	ledger.Open("fixture", true, "local");
	{
		auto before = ledger.Capture(Mode::Summary, "new-instance", empty);
		CHECK_MEMORY(before.generation != snapshot.generation && before.groups.empty() && group.allocated == 160);
		auto writing = ledger.Mutate();
		CHECK_MEMORY(ledger.Capture(Mode::Detailed, "busy", empty).status == Status::Changed);
	}
	Receipt held;
	for (int step = 0; step < 3; ++step)
	{
		std::latch sampling(1), done(1);
		std::jthread writer([&] {
			sampling.wait();
			if (step == 0) held = ledger.Track(Buffer(80));
			if (step == 1) held.Reset();
			if (step == 2)
			{
				Context slot;
				slot.slot = ledger.NextSlot();
				slot.previous.sequence = ledger.NextCycle();
				ledger.SetContext(slot);
			}
			done.count_down();
		});
		auto concurrent = ledger.Capture(Mode::Detailed, "overlap", [&](Snapshot&) {
			sampling.count_down();
			done.wait();
		});
		CHECK_MEMORY(concurrent.status == Status::Changed);
	}
	// Close must bar new readers immediately, but cannot return while a reader
	// is still inside the allocator callback. Release the latch even on failure.
	std::latch entered(1), resume(1);
	std::atomic<unsigned> returned{};
	Status during{};
	std::jthread reader([&] {
		during = ledger.Capture(Mode::Detailed, "closing", [&](Snapshot&) {
			entered.count_down();
			resume.wait();
		}).status;
	});
	entered.wait();
	auto close = [&] { ledger.Close(); ++returned; };
	std::jthread first(close), second(close);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (ledger.Enabled() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
	const auto status = ledger.Capture(Mode::Summary, "barred", empty).status;
	const auto early = returned.load();
	resume.count_down();
	first.join();
	second.join();
	reader.join();
	CHECK_MEMORY(!early && status == Status::Closing && during == Status::Closing && returned == 2);
	CHECK_MEMORY(ledger.Capture(Mode::Detailed, "closed", empty).status == Status::Closing);
	CHECK_MEMORY(snapshot.groups[1].allocated == 160);
	std::puts("GPU memory ledger PASS: ownership, 64-bit, domains, generations, overlap and close");
	return true;
#undef CHECK_MEMORY
}
