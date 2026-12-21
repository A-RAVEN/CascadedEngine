// Built as one isolated TU by check_binding_slots.py. Never linked into the host.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <memory>

static uint64_t comparisons;
#ifdef CA_SLOT_BASELINE
namespace cascaded_bindings
{
	struct Counts
	{
		uint64_t visits{}, appends{}, pops{}, growths{}, returns{}, retirements{};
	};
	static Counts& SlotProbe() { static Counts counts; return counts; }
}
#endif
#include "ca_bind_fixture__IBindRow09.Bindings.cpp"
#include "ca_bind_fixture__IBindRow01.Bindings.cpp"
#include "ca_bind_fixture__IBindReverseShape.Bindings.cpp"

namespace
{
	using namespace cascaded_bindings;
	using Clock = std::chrono::steady_clock;
	constexpr uint64_t mask = (1ull << 48) - 1;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::exit(2); } } while (0)

	struct Producer final : ca_bind_fixture::IBindRow09
	{
		castl::shared_ptr<ca_bind_fixture::BindScalarThing> thing = castl::make_shared<ca_bind_fixture::BindScalarThing>();
		castl::shared_ptr<ca_bind_fixture::BindScalarThing> AcquireThing() override { return thing; }
	};

	auto acquire = ca_bind_fixture__IBindRow09__AcquireThing;
	auto release = ca_bind_fixture__IBindRow09__ReleaseHandle;
	auto resolve = ca_bind_fixture__IBindRow09__ResolveHandle;
	auto code = ca_bind_fixture__IBindRow09__LastErrorCode;
	auto text = ca_bind_fixture__IBindRow09__LastErrorText;
	auto& errors = ca_bind_fixture__IBindRow09_errorSlots;
	auto& table = HandleTable();
	auto& probe = SlotProbe();

	void Drop(void* user) { ++*static_cast<int*>(user); }
	uint64_t Reverse(int& drops)
	{
		return ca_bind_fixture__IBindReverseShape__CreateImpl(&drops, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, Drop);
	}

	double Micros(Clock::time_point start)
	{
		return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
	}

	void Audit(size_t live, size_t retired = 0)
	{
		size_t occupied = 0, free = 0, dead = 0;
		for (const auto& entry : table)
		{
			switch (entry.kind)
			{
			case 0: ++free; break;
			case 1: case 2: case 4: ++occupied; break;
			case 3: ++dead; break;
			default: CHECK(false);
			}
		}
		CHECK(occupied == live && dead == retired && live + free + retired == table.size());
#ifndef CA_SLOT_BASELINE
		std::vector<bool> linked(table.size());
		for (uint64_t i = FreeHead(); i; i = table[i - 1].nextFree)
		{
			CHECK(i <= table.size() && !linked[i - 1] && table[i - 1].kind == 0 && free);
			linked[i - 1] = true;
			--free;
		}
		CHECK(free == 0);
#endif
	}

	void Slots(size_t n)
	{
		Producer source;
		std::vector<uint64_t> handles(n), original(n);
		std::vector<bool> reverse(n), seen(n);
		int drops = 0;
		CHECK(table.empty());
		auto start = Clock::now();
		for (auto& h : handles) h = acquire(&source);
		double dense = Micros(start);
		const auto first = probe;
		CHECK(first.appends == n && first.pops == 0 && first.growths);
#ifdef CA_SLOT_BASELINE
		CHECK(first.visits == n * (n - 1) / 2);
#else
		CHECK(first.visits == 0);
#endif
		Audit(n);
		original = handles;
		for (size_t i = 0; i < n; ++i) CHECK((handles[i] & mask) == i + 1 && resolve(&source, handles[i]) == source.thing.get());
		start = Clock::now();
		for (size_t i = 0; i < n; i += 2) release(&source, handles[i]);
		double holes = Micros(start);
		Audit(n / 2);
		start = Clock::now();
		for (size_t i = 0; i < n; i += 2)
		{
			reverse[i] = i % 4 == 0;
			handles[i] = reverse[i] ? Reverse(drops) : acquire(&source);
		}
		double reuse = Micros(start);
		const auto mixed = probe;
		CHECK(mixed.appends == n && mixed.pops == n / 2 && mixed.returns == n / 2);
		Audit(n);
		for (size_t i = 0; i < n; ++i)
		{
			auto index = handles[i] & mask;
			CHECK(index && index <= n && !seen[index - 1]);
			seen[index - 1] = true;
			if (!(i % 2))
			{
				CHECK(resolve(&source, original[i]) == nullptr && code(&source) == 1001);
				CHECK(ca_bind_fixture__IBindReverseShape__ResolveImpl(original[i]) == nullptr);
			}
			if (reverse[i]) CHECK(ca_bind_fixture__IBindReverseShape__ResolveImpl(handles[i]));
			else CHECK(resolve(&source, handles[i]) == source.thing.get());
		}
		constexpr size_t rounds = 1000;
		start = Clock::now();
		for (size_t j = 0; j < rounds; ++j)
		{
			auto h = acquire(&source);
			CHECK((h & mask) == n + 1);
			release(&source, h);
		}
		double tail = Micros(start);
		CHECK(probe.appends == n + 1 && probe.pops == n / 2 + rounds - 1);
#ifndef CA_SLOT_BASELINE
		CHECK(probe.visits == probe.pops);
#else
		CHECK(probe.visits - mixed.visits == rounds * n + rounds - 1);
#endif
		start = Clock::now();
		for (size_t i = 0; i < n; ++i)
		{
			if (reverse[i]) CHECK(ca_bind_fixture__IBindReverseShape__ReleaseImpl(handles[i]) == 0);
			else release(&source, handles[i]);
		}
		double drain = Micros(start);
		Audit(0);
		CHECK(drops == n / 4 && probe.returns == n + n / 2 + rounds && !probe.retirements);
		std::printf("slots n=%zu denseVisits=%llu mixedVisits=%llu tailVisits=%llu appends=%llu pops=%llu growths=%llu returns=%llu live=0 free=%zu retired=0 denseUs=%.2f holesUs=%.2f mixedUs=%.2f tail1000Us=%.2f drainUs=%.2f\n",
			n, first.visits, mixed.visits - first.visits, probe.visits - mixed.visits, probe.appends, probe.pops, probe.growths, probe.returns, table.size(), dense, holes, reuse, tail, drain);
#ifndef CA_SLOT_BASELINE
		probe.limit = table.size();
		for (auto& h : handles) CHECK((h = acquire(&source)));
		auto last = acquire(&source);
		CHECK(last && !acquire(&source) && !Reverse(drops) && drops == n / 4 + 1);
		release(&source, last);
		probe.failRegistration = true;
		CHECK(!Reverse(drops) && drops == n / 4 + 2);
		Audit(n);
		probe.failRegistration = true;
		uint64_t borrow = 7;
		CHECK(!ca_bind_fixture__IBindReverseShape__CreateProxy(&drops, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, Drop, &borrow));
		CHECK(!borrow && drops == n / 4 + 3);
		Audit(n);
		probe.failRegistration = false;
		const auto next = Reverse(drops);
		CHECK(next && (next & mask) == (last & mask));
		CHECK(ca_bind_fixture__IBindReverseShape__ReleaseImpl(next) == 0 && drops == n / 4 + 4);
		for (auto h : handles) release(&source, h);
		Audit(0);
		const auto candidate = acquire(&source);
		CHECK(candidate);
		uint64_t current = candidate;
		for (uint64_t generation = candidate >> 48; generation <= 65535; ++generation)
		{
			CHECK((current & mask) == (candidate & mask) && (current >> 48) == generation);
			release(&source, current);
			CHECK(!code(&source));
			if (generation != 65535) current = acquire(&source);
		}
		CHECK(probe.retirements == 1 && !resolve(&source, candidate) && !resolve(&source, current));
		const auto replacement = acquire(&source);
		CHECK(replacement && (replacement & mask) != (candidate & mask));
		release(&source, replacement);
		Audit(0, 1);
		std::printf("limit, strong/borrow rollback and reuse PASS finalLive=0 finalFree=%zu retired=1\n", table.size() - 1);
#endif
	}

	void Errors(size_t n)
	{
		std::vector<Producer> sources(n);
		CHECK(errors.empty() && comparisons == 0);
		auto start = Clock::now();
		for (auto& source : sources) CHECK(code(&source) == 0);
		const double grow = Micros(start);
		const auto first = comparisons;
		start = Clock::now();
		for (auto& source : sources) CHECK(code(&source) == 0);
		const double reads = Micros(start);
		const auto second = comparisons;
		CHECK(table.empty());
		for (auto& source : sources)
		{
			auto h = acquire(&source);
			CHECK(h);
			release(&source, h);
			CHECK(code(&source) == 0);
		}
#ifdef CA_SPARSE_ERRORS
		CHECK(errors.empty() && comparisons == 0);
#else
		CHECK(errors.size() == n && first == n * (n - 1) / 2 && second == n * n);
#endif
		std::printf("errors n=%zu entries=%zu first=%llu reread=%llu total=%llu firstUs=%.2f rereadUs=%.2f\n", n, errors.size(), first, second - first, comparisons, grow, reads);
		auto a = &sources.front(), b = &sources.back();
		a->thing.reset();
		CHECK(!acquire(a) && code(a) == 1002);
		release(b, 0);
		CHECK(code(b) == 1001 && code(a) == 1002 && code(a) == 1002);
		char shortText[5]{}, message[256]{}, other[256]{};
		CHECK(text(a, message, sizeof message) > 4 && text(a, shortText, sizeof shortText) == 4);
		CHECK(!std::memcmp(message, shortText, 4) && !shortText[4] && code(a) == 1002);
		CHECK(text(b, other, sizeof other) > 0);
		CHECK(ca_bind_fixture__IBindRow01__LastErrorCode(a) == 0);
		release(nullptr, 0);
		CHECK(code(nullptr) == 1001 && code(a) == 1002);
		a->thing = sources[1].thing;
		const auto h = acquire(a);
		CHECK(h && !code(a) && !text(a, message, sizeof message) && !message[0]);
		CHECK(code(b) == 1001 && text(b, message, sizeof message) && !std::strcmp(message, other));
		CHECK(resolve(nullptr, h) && !code(nullptr) && code(b) == 1001);
		CHECK(resolve(b, h) && !code(b));
		release(a, h);
#ifdef CA_SPARSE_ERRORS
		CHECK(errors.empty());
#endif
		Audit(0);
		std::puts("isolated errors PASS");
	}
}

int main(int argc, char** argv)
{
	CHECK(argc == 3);
	const auto n = std::strtoul(argv[2], nullptr, 10);
	CHECK(n == 100 || n == 1000 || n == 10000);
	if (!std::strcmp(argv[1], "slots")) Slots(n);
	else if (!std::strcmp(argv[1], "errors")) Errors(n);
	else CHECK(false);
	return 0;
}
