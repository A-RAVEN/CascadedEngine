// Included only by the test build, in the executor's namespace.
namespace split_probe
{
	enum class Kind { Barrier, Copy, Vertex };
	struct Event
	{
		ID3D12GraphicsCommandList7* list;
		int batch;
		Kind kind;
		ID3D12Resource* resource;
		D3D12_BUFFER_BARRIER barrier;
	};
	struct Capture
	{
		ID3D12Resource* target = nullptr;
		int batch = 0;
		unsigned submissions = 0;
		bool unexpectedQueueWork = false;
		std::vector<Event> recorded, ordered;
	};
	static thread_local Capture trace;

	static void Record(ID3D12GraphicsCommandList7* list, Kind kind, ID3D12Resource* resource,
		D3D12_BUFFER_BARRIER barrier = {})
	{
		if (trace.target) trace.recorded.push_back({list, trace.batch, kind, resource, barrier});
	}

	template<class Range>
	static void Submit(Range const& range, EGPUQueueType queue)
	{
		if (!trace.target) return;
		trace.unexpectedQueueWork |= queue != EGPUQueueType::eDirect || range.waitingFenceID ||
			range.signalFenceID || range.externalWaitPoint;
		if (!range.commands.empty()) ++trace.submissions;
		for (auto* list : range.commands)
			for (auto const& e : trace.recorded)
				if (e.list == list) trace.ordered.push_back(e);
	}

	static bool Valid(std::vector<Event> const& events, bool gap)
	{
		unsigned step = 0;
		bool middle = false;
		for (auto const& e : events)
		{
			if (e.resource != trace.target)
			{
				if (gap && e.kind == Kind::Vertex && e.batch == 2 && step == 2) middle = true;
				continue;
			}
			auto const& b = e.barrier;
			if (step == 0 && e.kind == Kind::Barrier && e.batch == 1 &&
				b.AccessAfter == D3D12_BARRIER_ACCESS_COPY_DEST && b.SyncAfter == D3D12_BARRIER_SYNC_COPY)
				continue;
			if (step == 0)
			{
				if (e.kind != Kind::Copy || e.batch != 1) return false;
			}
			else if (step <= (gap ? 2u : 1u))
			{
				bool const begin = gap && step == 1;
				bool const end = gap && step == 2;
				if (e.kind != Kind::Barrier || e.batch != (begin ? 1 : gap ? 3 : 2) ||
					b.pResource != trace.target || b.Offset || b.Size != ULLONG_MAX ||
					b.AccessBefore != D3D12_BARRIER_ACCESS_COPY_DEST ||
					b.AccessAfter != D3D12_BARRIER_ACCESS_VERTEX_BUFFER ||
					b.SyncBefore != (end ? D3D12_BARRIER_SYNC_SPLIT : D3D12_BARRIER_SYNC_COPY) ||
					b.SyncAfter != (begin ? D3D12_BARRIER_SYNC_SPLIT : D3D12_BARRIER_SYNC_VERTEX_SHADING))
					return false;
			}
			else if (e.kind != Kind::Vertex || e.batch != (gap ? 3 : 2)) return false;
			++step;
		}
		return step == (gap ? 4u : 3u) && (!gap || middle);
	}

	extern "C" __declspec(dllexport) void BeginBufferSplitProbe(BufferHandle const* target)
	{
		trace = {};
		trace.target = target->GetBufferPtr<D3DBufferObject>()->GetGPUResource().GetResource();
	}

	extern "C" __declspec(dllexport) bool EndBufferSplitProbe(bool gap)
	{
		auto const& events = trace.ordered;
		bool ok = trace.target && !trace.unexpectedQueueWork && trace.submissions == 1 &&
			trace.recorded.size() == events.size() && Valid(events, gap);
		ID3D12Resource* other = nullptr;
		for (auto const& e : events)
			if (e.kind == Kind::Vertex && e.batch == 2 && e.resource != trace.target)
				other = e.resource;
		for (size_t i = 0; i < events.size(); ++i)
		{
			auto const& e = events[i];
			auto const& b = e.barrier;
			printf("[split] order=%zu batch=%d target=%d kind=%d access=%u/%u sync=%u/%u offset=%llu size=%llu\n",
				i, e.batch, e.resource == trace.target, int(e.kind), unsigned(b.AccessBefore), unsigned(b.AccessAfter),
				unsigned(b.SyncBefore), unsigned(b.SyncAfter), b.Offset, b.Size);
			if (e.resource != trace.target || b.SyncBefore != D3D12_BARRIER_SYNC_SPLIT) continue;
			auto bad = events;
			bad[i].barrier.SyncBefore = D3D12_BARRIER_SYNC_COPY;
			bool missing = !Valid(bad, gap);
			bad = events;
			bad[i].resource = bad[i].barrier.pResource = other;
			bool resource = other && other != trace.target && !Valid(bad, gap);
			bad = events;
			bad[i].barrier.AccessBefore = D3D12_BARRIER_ACCESS_COMMON;
			bool mask = !Valid(bad, gap);
			bad = events;
			bad.insert(bad.begin() + i, Event{e.list, 2, Kind::Copy, trace.target, {}});
			bool intervening = !Valid(bad, gap);
			printf("[split] rejected missing=%d resource=%d mask=%d intervening=%d\n",
				missing, resource, mask, intervening);
			ok &= missing && resource && mask && intervening;
		}
		printf("[split] gap=%d submissions=%u unexpectedQueueWork=%d valid=%d\n",
			gap, trace.submissions, trace.unexpectedQueueWork, ok);
		trace = {};
		return ok;
	}
}
