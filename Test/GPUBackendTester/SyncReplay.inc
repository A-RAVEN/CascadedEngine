	void TestSyncReplay(TestContext& ctx)
	{
		auto const require = DeferredGraphTest::Require;
		constexpr uint32_t maxSlots = 64;
		constexpr uint32_t maxWords = 16;
		constexpr uint32_t maxSteps = 96;
		constexpr size_t maxInput = 256 * 1024;
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;

		enum class Op { New, Free, Read, Put, Add };
		struct Step
		{
			uint32_t id = 0;
			Op op{};
			uint32_t slot = 0;
			uint32_t generation = 0;
			uint32_t graph = 0;
			uint32_t source = 0;
			uint32_t sourceGeneration = 0;
			uint32_t queue = 0;
			uint32_t increment = 0;
			uint32_t offset = 0;
			uint32_t count = 0;
			std::array<uint32_t, maxWords> values{};
		};

		std::filesystem::path const path = EnvTextA("CASCADED_GS_INPUT");
		require(path.is_absolute(), "GS4 input path must be absolute");
		std::ifstream file(path, std::ios::binary);
		require(bool(file), "could not open GS4 input");
		std::string contents(maxInput + 1, '\0');
		file.read(contents.data(), static_cast<std::streamsize>(contents.size()));
		require(file.eof() && !file.bad() && file.gcount() <= static_cast<std::streamsize>(maxInput), "invalid or oversized GS4 input");
		contents.resize(static_cast<size_t>(file.gcount()));
		std::istringstream input(contents);
		auto number = [&](std::istringstream& row) {
			std::string token;
			require(bool(row >> token) && !token.empty(), "missing GS4 unsigned integer");
			uint32_t value = 0;
			for (char digit : token)
			{
				require(digit >= '0' && digit <= '9', "invalid GS4 unsigned integer");
				auto const unit = static_cast<uint32_t>(digit - '0');
				require(value <= (UINT32_MAX - unit) / 10, "GS4 unsigned integer overflow");
				value = value * 10 + unit;
			}
			return value;
		};
		auto endRow = [&](std::istringstream& row) {
			std::string extra;
			require(!(row >> extra), "extra GS4 fields");
		};
		std::string line, magic;
		require(bool(std::getline(input, line)), "missing GS4 header");
		std::istringstream header(line);
		require(bool(header >> magic) && magic == "GS4" && number(header) == 1, "unsupported GS4 header");
		auto const words = number(header);
		auto const stepCount = number(header);
		require(words >= 4 && words <= maxWords && stepCount && stepCount <= maxSteps, "GS4 dimensions out of range");
		endRow(header);

		struct SlotState
		{
			uint32_t generation = 0;
			uint32_t defined = 0;
			uint32_t lastQueue = 0;
			bool live = false;
		};
		std::array<SlotState, maxSlots + 1> state{};
		std::array<bool, maxSlots + 1> inGraph{};
		std::set<uint32_t> ids;
		std::vector<Step> steps;
		uint32_t creations = 0;
		uint32_t currentGraph = 0;
		uint32_t graphQueue = 0;
		Op graphOp{};
		bool graphClosed = false;
		bool readTail = false;
		auto const fullRange = (1u << words) - 1;
		auto const live = [&](uint32_t slot, uint32_t generation) {
			return slot && slot <= maxSlots && state[slot].live && state[slot].generation == generation;
		};
		for (uint32_t i = 0; i < stepCount; ++i)
		{
			require(bool(std::getline(input, line)), "truncated GS4 operation table");
			std::istringstream row(line);
			Step step;
			step.id = number(row);
			std::string operation;
			require(bool(row >> operation), "missing GS4 operation");
			step.slot = number(row);
			step.generation = number(row);
			require(step.id && ids.insert(step.id).second && step.slot && step.slot <= maxSlots && step.generation,
				"invalid GS4 operation identity");
			auto& target = state[step.slot];
			require(!readTail || operation == "read", "GS4 reads must be last");

			if (operation == "new")
			{
				step.op = Op::New;
				require(!target.live && step.generation == target.generation + 1 && ++creations <= maxSlots,
					"invalid GS4 creation or generation");
				target = SlotState{step.generation, 0, 0, true};
			}
			else
			{
				require(live(step.slot, step.generation), "GS4 operation names a dead object");
				if (operation == "free")
				{
					step.op = Op::Free;
					target.live = false;
				}
				else if (operation == "read")
				{
					step.op = Op::Read;
					require(target.defined == fullRange && target.lastQueue == 1,
						"GS4 read requires a fully defined object last accessed on Direct");
					readTail = true;
				}
				else if (operation == "put")
				{
					step.op = Op::Put;
					step.graph = number(row);
					step.queue = 1;
					step.offset = number(row);
					step.count = number(row);
					require(step.offset < words && step.count && step.count <= words - step.offset,
						"GS4 upload range is invalid");
					for (uint32_t word = 0; word < step.count; ++word)
						step.values[word] = number(row);
					target.defined |= ((1u << step.count) - 1) << step.offset;
					target.lastQueue = step.queue;
				}
				else
				{
					require(operation == "add", "unknown GS4 operation");
					step.op = Op::Add;
					step.graph = number(row);
					step.source = number(row);
					step.sourceGeneration = number(row);
					step.queue = number(row);
					step.increment = number(row);
					require(live(step.source, step.sourceGeneration) && step.source != step.slot &&
						(step.queue == 1 || step.queue == 2), "invalid GS4 add operands or queue");
					auto& source = state[step.source];
					require(source.defined == fullRange, "GS4 add source is undefined");
					target.defined = fullRange;
					target.lastQueue = source.lastQueue = step.queue;
				}
			}
			if (step.op == Op::Put || step.op == Op::Add)
			{
				require(step.graph && step.graph >= currentGraph && (!graphClosed || step.graph > currentGraph),
					"GS4 graph IDs must increase between uninterrupted groups");
				if (step.graph != currentGraph)
				{
					currentGraph = step.graph;
					graphQueue = step.queue;
					graphOp = step.op;
					graphClosed = false;
					inGraph.fill(false);
				}
				require(graphOp == step.op && graphQueue == step.queue && !inGraph[step.slot] &&
					(!step.source || !inGraph[step.source]), "GS4 graph mixes commands, queues or objects");
				inGraph[step.slot] = true;
				if (step.source) inGraph[step.source] = true;
			}
			else
			{
				graphClosed = true;
			}
			endRow(row);
			steps.push_back(step);
		}
		require(readTail, "missing GS4 readback");
		std::string extra;
		require(!(input >> extra), "extra GS4 input");

		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		std::array<BufferHandle, maxSlots + 1> buffers{};
		std::vector<std::pair<uint32_t, GPUCompletionSet>> submitted;
		auto const address = [](BufferHandle const& handle) {
			return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle.GetExternalManagedBuffer().get()));
		};
		auto mapStep = [](Step const& step, char const* name) {
			std::cout << "[gs-map] id=" << step.id << " op=" << name << " r=" << step.slot
				<< " gen=" << step.generation << " g=" << step.graph << " pass=";
		};

		for (size_t i = 0; i < steps.size();)
		{
			auto const& step = steps[i];
			auto& buffer = buffers[step.slot];
			if (step.op == Op::New || step.op == Op::Free)
			{
				if (step.op == Op::New)
				{
					auto resource = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(words, sizeof(uint32_t)),
						EBufferUsage::eDataSrc | EBufferUsage::eDataDst |
						EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
					require(bool(resource), "GS4 buffer allocation failed");
					buffer = BufferHandle(resource);
				}
				mapStep(step, step.op == Op::New ? "new" : "free");
				std::cout << "none resource=" << address(buffer) << std::endl;
				if (step.op == Op::Free) buffer = BufferHandle{};
				++i;
				continue;
			}
			if (step.op == Op::Read) break;

			auto const g = step.graph;
			auto graph = castl::make_shared<GPUGraph>();
			uint32_t pass = 0;
			do
			{
				auto const& command = steps[i];
				auto const& target = buffers[command.slot];
				if (command.op == Op::Put)
				{
					graph->ScheduleData(target, command.values.data(), command.count * sizeof(uint32_t),
						command.offset * sizeof(uint32_t));
					mapStep(command, "put");
					std::cout << "0 resource=" << address(target) << std::endl;
				}
				else
				{
					auto const& source = buffers[command.source];
					auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
					require(bool(params), "missing GraphSyncParams");
					params->SetBuffer(CANAME("inputValues"), source);
					params->SetBuffer(CANAME("outputValues"), target);
					params->SetValue(CANAME("increment"), command.increment);
					ShaderStructDic blocks;
					blocks[CANAME("syncParams")] = params;
					auto batch = ComputeBatch::New(command.queue == 2);
					batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", words, 1, 1, blocks);
					graph->Comp(batch);
					mapStep(command, "add");
					std::cout << pass++ << " resource=" << address(target)
						<< " src=" << command.source << " sg=" << command.sourceGeneration
						<< " source=" << address(source) << std::endl;
				}
				++i;
			} while (i < steps.size() && steps[i].graph == g);

			auto const result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			std::cout << "[gs-submit] g=" << g << " status=" << int(result.status)
				<< " error=" << int(result.error) << " submissions=" << result.submissions
				<< " deferred=" << result.deferred << " direct=" << result.points.Value(direct)
				<< " compute=" << result.points.Value(compute) << std::endl;
			require(result.status == GraphStatus::Success && result.submissions && !result.presentAttempts &&
				result.deferred && !result.points.Empty(), "GS4 graph did not submit deferred");
			submitted.emplace_back(g, result.points);
		}

		for (auto const& [g, points] : submitted)
		{
			auto const status = WaitGraphPoints(backend, points, 10'000'000'000ull);
			std::cout << "[gs-wait] g=" << g << " status=" << int(status) << std::endl;
			require(status == GPUWaitStatus::Complete, "GS4 graph completion failed");
		}
		for (auto const& step : steps)
		{
			if (step.op != Op::Read) continue;
			auto const& buffer = buffers[step.slot];
			mapStep(step, "read");
			std::cout << "none resource=" << address(buffer) << std::endl;
			std::array<uint32_t, maxWords> actual{};
			auto token = backend.Readback(buffer,
				std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), words * sizeof(uint32_t)));
			require(bool(token), "GS4 readback rejected");
			token->Wait();
			require(token->IsReady(), "GS4 readback did not complete");
			std::cout << "[gs-read] id=" << step.id << " r=" << step.slot << " gen=" << step.generation << " words=";
			for (uint32_t word = 0; word < words; ++word)
			{
				if (word) std::cout << ',';
				std::cout << actual[word];
			}
			std::cout << std::endl;
		}
	}
