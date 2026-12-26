// Private, test-build-only observations. IDs are local to a single graph.
namespace alias_probe
{
	static thread_local std::string mode;
	static thread_local std::vector<graph_alias::Use> bindings;
	static thread_local std::vector<ID3D12GraphicsCommandList7*> lists;
	static thread_local unsigned batch, range;
	static bool Mode(char const* name) { return mode == name; }

	extern "C" __declspec(dllexport) void BeginAliasProbe(char const* name)
	{
		mode = name;
		bindings.clear();
		lists.clear();
		range = batch = 0;
	}

	static unsigned List(ID3D12GraphicsCommandList7* cmd)
	{
		auto it = std::find(lists.begin(), lists.end(), cmd);
		if (it == lists.end()) { lists.push_back(cmd); return unsigned(lists.size()); }
		return unsigned(it - lists.begin()) + 1;
	}

	static void Plan(std::vector<graph_alias::Use> const& uses, std::vector<graph_alias::Edge> const& edges,
		bool reuse, bool safe)
	{
		if (mode.empty()) return;
		bindings = uses;
		printf("[alias] plan reuse=%d safe=%d edges=%zu\n", reuse, safe, edges.size());
		std::map<ID3D12Heap*,unsigned> heaps;
		for (size_t i = 0; i < uses.size(); ++i)
		{
			auto const& u = uses[i];
			auto const& p = u.placement;
			auto heap = heaps.emplace(p.heap, unsigned(heaps.size()+1)).first->second;
			printf("[alias] binding id=%zu kind=%d heap=%u cycle=%llu base=%llu bytes=%llu begin=%llu end=%llu first=%u queue=%c direct=%u compute=%u\n",
				i+1, int(u.kind), heap, p.cycle, p.base, p.bytes, p.begin, p.end,
				u.first, u.acquire == EGPUQueueType::eDirect ? 'D' : 'K', u.direct, u.compute);
		}
		for (auto const& e : edges)
			printf("[alias] edge old=%zu new=%zu begin=%llu end=%llu\n",
				e.before+1, e.after+1, e.begin, e.end);
	}

	static void Record(ID3D12GraphicsCommandList7* cmd, char const* op, ID3D12Resource* resource = nullptr,
		D3D12ConstantSource const* source = nullptr, uint64_t offset = 0, uint64_t size = 0)
	{
		if (mode.empty()) return;
		unsigned id = 0;
		for (size_t i = 0; i < bindings.size(); ++i)
			if (resource == bindings[i].resource) id = unsigned(i+1);
		printf("[alias] op list=%u batch=%u action=%s id=%u snap=%llu offset=%llu size=%llu\n",
			List(cmd), batch, op, id, gs_trace::id(source), offset, size);
	}

	static void Queue(EGPUQueueType type, char const* op, uint64_t value, unsigned list = 0)
	{
		if (!mode.empty())
			printf("[alias] queue range=%u queue=%c action=%s value=%llu list=%u\n",
				range, type == EGPUQueueType::eDirect ? 'D' : 'K', op, value, list);
	}
}
