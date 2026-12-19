// Included inside shader_version_tests. Exercise the same public recording and
// submission interfaces on each of the two live devices.
namespace snapshots
{
	using Graph = castl::shared_ptr<GPUGraph>;
	using WeakBlock = castl::weak_ptr<ShaderStruct>;

	void Complete(Device& d, Graph const& graph)
	{
		auto points = d.Submit(graph);
		Require(WaitGraphPoints(d.backend, points, timeoutNs) == GPUWaitStatus::Complete,
			d.target + " snapshot graph incomplete");
	}

	void Upload(Device& d, Graph const& graph)
	{
		auto result = ExecuteGraphDeferred(d.backend, d.scheduler, graph);
		Require(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
			(result.IsComplete() || (result.deferred &&
				WaitGraphPoints(d.backend, result.points, timeoutNs) == GPUWaitStatus::Complete)),
			d.target + " snapshot upload failed");
	}

	void ResetTargets(Device& d, std::initializer_list<Outputs const*> targets)
	{
		// A skipped replay cannot inherit the previous successful pixels.
		auto reset = castl::make_shared<GPUGraph>();
		for (auto* target : targets)
		{
			reset->ScheduleData(target->image, Bytes(Outputs::size * Outputs::size * 4, 11));
			reset->ScheduleData(target->buffer, Pixel{17,18,19,20});
		}
		Upload(d, reset);
	}

	void Reject(Device& d, Graph const& graph, std::string const& why)
	{
		auto result = ExecuteGraphDeferred(d.backend, d.scheduler, graph);
		Require(result.status == GraphStatus::Rejected && result.error == GraphError::Validation &&
			!result.submissions && !result.submittedMask && !result.signaledMask &&
			!result.completedMask && result.points.Empty(), d.target + " expected pre-submit rejection: " + why);
		CA_LOG("[TestShaderVersions] {} rejected before submission: {}", d.target, why);
	}

	RenderPass Pass(Outputs const& out)
	{
		return RenderPass::New(out.image, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1, 0, 1, 0)));
	}

	Pixel ReadDraw(Device& d, Outputs const& out)
	{
		constexpr auto size = Outputs::size;
		Bytes pixels(GetImageByteSize(size, size, ETextureFormat::E_R8G8B8A8_UNORM));
		auto token = d.backend.Readback(out.image, pixels);
		Require(bool(token), d.target + " missing snapshot image readback");
		token->Wait();
		Pixel draw{};
		std::copy_n(pixels.data() + (size / 2 * size + size / 2) * 4, 4, draw.data());
		return draw;
	}

	struct Solid
	{
		Outputs out;
		Graph graph;
		Solid(Device& d, bool owned, Block unused = {}) : out(d.backend),
			graph(owned ? d.backend.CreateRecordingGraph() : castl::make_shared<GPUGraph>())
		{
			auto pass = Pass(out);
			if (unused) pass.SetParam("unused", unused);
			graph->Rast(pass.SetShaderInfo({"Versioned::Solid"})
				.Batch(DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3))));
		}
		void Check(Device& d, bool b, std::string const& label) const
		{
			ResetTargets(d, {&out});
			Complete(d, graph);
			auto draw = ReadDraw(d, out);
			auto detail = d.target + " solid " + label + "=" + nested_draw::Color(draw);
			CA_LOG("[TestShaderVersions] {}", detail);
			Require(draw == (b ? Pixel{0,255,255,255} : Pixel{255,255,0,255}), detail);
		}
	};

	Block NewBlock(Device& d, std::string const& type)
	{
		auto block = d.backend.CreateShaderStruct("Versioned::" + type);
		Require(block && block->Parameters(), "missing " + type);
		return block;
	}

	enum class Mode { Setter, Dictionary, Direct };
	struct Pair
	{
		Outputs out[2];
		Graph graph;
		WeakBlock drawChild, computeChild;
		BufferHandle green[3]{BufferHandle(CANAME("GreenA")), BufferHandle(CANAME("GreenB")),
			BufferHandle(CANAME("GreenC"))};

		Pair(Device& d, Mode mode) : out{Outputs(d.backend), Outputs(d.backend)},
			graph(d.backend.CreateRecordingGraph())
		{
			ImageHandle textures[3];
			auto upload = castl::make_shared<GPUGraph>();
			constexpr uint8_t channel[]{37, 103, 211};
			for (size_t i = 0; i < 3; ++i)
			{
				textures[i] = ImageHandle(d.backend.CreateGPUTexture(
					GPUTextureDescriptor::Create(1, 1, ETextureFormat::E_R8G8B8A8_UNORM),
					ETextureAccessType::eTransferDst | ETextureAccessType::eSampled));
				Require(bool(textures[i].GetExternalManagedTexture()), "missing snapshot texture");
				upload->ScheduleData(textures[i], Pixel{0,channel[i],0,255});
				graph->AllocAndUploadBuffer(green[i], std::array<uint32_t, 1>{channel[i]});
			}
			Upload(d, upload);
			upload.reset();

			auto paint = NewBlock(d, "SnapshotPaint"), input = NewBlock(d, "SnapshotInput");
			auto tint = NewBlock(d, "DrawTint"), data = NewBlock(d, "ComputeTint");
			auto output = NewBlock(d, "SnapshotOutput");
			drawChild = tint;
			computeChild = data;
			paint->SetStruct("tint", tint);
			input->SetStruct("tint", data);
			auto select = [&](size_t i) {
				tint->SetValue("red", i == 0 ? 1.f : 0.f).SetValue("blue", i == 1 ? 1.f : 0.f)
					.SetImage("tex", textures[i], GPUTextureView::CreateDefaultForSampling(ETextureFormat::E_R8G8B8A8_UNORM));
				data->SetValue("color", i == 0 ? 255u : i == 1 ? 0xff0000u : 0u).SetBuffer("green", green[i]);
				output->SetBuffer("result", out[i == 1 ? 1 : 0].buffer);
			};
			ShaderInfo raster{"Versioned::SnapshotDraw"}, compute{"Versioned::SnapshotCompute"};
			auto first = Pass(out[0]), second = Pass(out[1]);
			auto draw = DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3));
			auto batch = ComputeBatch::New();
			auto dispatch = ComputeDispatch::New().Dispatch(1, 1, 1);
			if (mode == Mode::Setter)
			{
				select(2);
				first.SetParam("paint", paint);
				batch.SetParam("source", input);
				select(0);
				first.SetParam("paint", paint).SetShaderInfo(raster).Batch(draw);
				second.SetParam("paint", paint).SetShaderInfo({"Versioned::Solid"});
				batch.SetParam("source", input).SetParam("destination", output)
					.Dispatch(ComputeDispatch::Create(compute, 1, 1, 1));
				draw.SetParam("paint", paint);
				dispatch.SetParam("source", input).SetParam("destination", output);
				select(1);
				draw.SetParam("paint", paint).SetShaderInfo(raster);
				dispatch.SetParam("source", input).SetParam("destination", output).SetShader(compute);
				select(2); // Before either child is appended. Only SetParam saw B.
				second.Batch(draw);
				batch.Dispatch(dispatch);
				draw.SetParam("paint", paint);
				dispatch.SetParam("source", input);
			}
			else
			{
				// Reuse the very same child and dictionary across both appends.
				draw.shaderStructs["paint"] = paint;
				dispatch.SetShader(compute);
				dispatch.shaderStructs["source"] = input;
				dispatch.shaderStructs["destination"] = output;
				for (int i = 0; i < 2; ++i)
				{
					select(i);
					(i ? second : first).SetShaderInfo(raster).DrawCall(draw);
					if (mode == Mode::Direct) batch.Dispatch(dispatch);
					else batch.Dispatch(compute, "main", 1, 1, 1, dispatch.shaderStructs);
				}
				select(2);
				draw.shaderStructs.clear();
				dispatch.shaderStructs.clear();
			}
			Require(batch.dispatchs.size() == 2 && batch.dispatchs[1].shaderStructs.at("source") == input,
				"lost public dispatch source identity");
			graph->AddPass(first).Rast(second).Comp(batch);
			Require(graph->GetComputePasses().front().dispatchs[1].FrozenParameters().at("source") ==
				batch.dispatchs[1].FrozenParameters().at("source"), "dispatch recaptured while appending batch");
			Require(graph->GetRenderPasses().back().GetDrawCallBatches().front().FrozenParameters().at("paint") ==
				second.GetDrawCallBatches().front().FrozenParameters().at("paint"), "draw recaptured while appending pass");
		}

		void Check(Device& d, bool b, std::string const& label) const
		{
			ResetTargets(d, {&out[0], &out[1]});
			Complete(d, graph);
			uint8_t alpha = b ? 51 : 255;
			Pixel expected[]{Pixel{255,37,0,alpha}, Pixel{0,103,255,alpha}};
			for (int i = 0; i < 2; ++i)
			{
				Pixel compute{};
				auto token = d.backend.Readback(out[i].buffer, compute);
				Require(bool(token), "missing snapshot buffer readback");
				token->Wait();
				auto draw = ReadDraw(d, out[i]);
				auto detail = d.target + " " + label + (i ? " blue B" : " red A") +
					" raster=" + nested_draw::Color(draw) + " compute=" + nested_draw::Color(compute) +
					" expected=" + nested_draw::Color(expected[i]);
				CA_LOG("[TestShaderVersions] {}", detail);
				Require(draw == expected[i] && compute == expected[i], detail);
			}
			// Mutate the publicly observable sources again between executions.
			auto tint = drawChild.lock(), data = computeChild.lock();
			Require(tint && data, "record lost public source blocks");
			tint->SetValue("red", 0.5f);
			data->SetValue("color", 127u);
		}

		void CheckDependencies(Device& d) const
		{
			auto const& batch = graph->GetComputePasses().front();
			for (int missing : {0, 1})
			{
				auto candidate = d.backend.CreateRecordingGraph();
				for (int i = 0; i < 3; ++i)
					if (i != missing) candidate->AllocBuffer(green[i], GPUBufferDescriptor::Create(1, 4));
				candidate->Comp(batch);
				auto const& source = batch.dispatchs[missing].FrozenParameters().at("source");
				shader_object_tests::Reject([&] { source->Parameters()->ValidateResources(*candidate); },
					{"green", missing ? "GreenB" : "GreenA", "missing"});
				Reject(d, candidate, missing ? "missing GreenB" : "missing GreenA");
			}
		}
	};

	void CheckEdits(Device& d)
	{
		auto paint = NewBlock(d, "Paint"), other = NewBlock(d, "Paint");
		paint->SetValue("value", 1.f);
		other->SetValue("value", 3.f);
		auto draw = DrawCallBatch::New();
		draw.SetParam("scene", paint);
		auto original = draw.FrozenParameters().at("scene");
		Require(original && original != paint && original->IsFrozen(), "draw retained mutable paint");
		paint->SetValue("value", 2.f);
		RenderPass pass{};
		draw.shaderStructs["scene"] = paint;
		pass.Batch(draw);
		draw.SetParam("scene", paint);
		pass.Batch(draw);
		draw.shaderStructs["scene"] = other;
		pass.Batch(draw);
		draw.shaderStructs.erase("scene");
		pass.Batch(draw);
		other->SetValue("value", 4.f);
		auto const& draws = pass.GetDrawCallBatches();
		Require(draws[0].FrozenParameters().at("scene") == original && original->ReadFloat("value") == 1.f &&
			draws[1].FrozenParameters().at("scene")->ReadFloat("value") == 2.f &&
			draws[2].FrozenParameters().at("scene")->ReadFloat("value") == 3.f &&
			draws[3].FrozenParameters().empty(), "same source, rebind, direct replace or erase failed");
		auto output = NewBlock(d, "Output");
		Outputs a(d.backend), b(d.backend);
		auto batch = ComputeBatch::New();
		batch.shaderStructs["outputBlock"] = output;
		batch.Dispatch(ComputeDispatch::Create({"Versioned::Compute"}, 1, 1, 1));
		auto graph = d.backend.CreateRecordingGraph();
		for (auto* target : {&a, &b}) graph->ScheduleData(target->buffer, Pixel{2,3,4,5});
		output->SetBuffer("values", a.buffer);
		graph->Comp(batch);
		output->SetBuffer("values", b.buffer);
		graph->AddPass(batch);
		output->SetBuffer("values", BufferHandle(CANAME("UnusedAfterAppend")));
		Complete(d, graph);
		for (auto* target : {&a, &b})
		{
			Pixel value{};
			auto token = d.backend.Readback(target->buffer, value);
			Require(bool(token), "missing direct batch readback");
			token->Wait();
			Require(value == Pixel{0,0,255,255}, "direct compute batch reused wrong buffer");
		}
		CA_LOG("[TestShaderVersions] {} source rewrite, rebind, replace, erase and batch reuse verified", d.target);
	}

	void Mixed(Device& d, Block const& oldOutput)
	{
		Outputs out(d.backend);
		auto input = NewBlock(d, "SnapshotInput"), output = NewBlock(d, "SnapshotOutput");
		auto tint = input->Parameters()->Root().Field("tint");
		BufferHandle green(CANAME("MixedGreen"));
		tint.Field("color").Set(255u);
		tint.Field("green").SetBuffer(green);
		oldOutput->SetBuffer("result", out.buffer);
		output->SetBuffer("result", out.buffer);
		for (bool shadow : {false, true})
		{
			auto graph = d.backend.CreateRecordingGraph();
			graph->AllocAndUploadBuffer(green, std::array<uint32_t, 1>{37});
			graph->ScheduleData(out.buffer, Pixel{17,18,19,20});
			auto batch = ComputeBatch::New();
			batch.SetParam("destination", oldOutput);
			auto dispatch = ComputeDispatch::Create({"Versioned::SnapshotCompute"}, 1, 1, 1);
			dispatch.SetParam("source", input);
			if (shadow) dispatch.SetParam("destination", output);
			graph->Comp(batch.Dispatch(dispatch));
			if (!shadow)
			{
				Reject(d, graph, "mixed A destination and B source");
				continue;
			}
			Complete(d, graph);
			Pixel value{};
			auto token = d.backend.Readback(out.buffer, value);
			Require(bool(token), "missing mixed generation readback");
			token->Wait();
			Require(value == Pixel{255,37,0,51}, "shadowed stale parent affected dispatch");
			CA_LOG("[TestShaderVersions] {} shadowed stale parent compute={}", d.target, nested_draw::Color(value));
		}
	}

	struct BeforeSwitch
	{
		Solid owned, early, late, unused;
		Pair setters;
		Outputs legacyOut;
		Graph legacy;
		Block oldOutput;

		explicit BeforeSwitch(Device& d)
			: owned(d, true), early(d, false), late(d, false), unused(d, false, NewBlock(d, "Paint")), setters(d, Mode::Setter),
			  legacyOut(d.backend), legacy(Record(legacyOut, Blocks(d.backend, mainLibrary), mainLibrary)),
			  oldOutput(NewBlock(d, "SnapshotOutput"))
		{
			early.Check(d, false, "unowned first submission A");
			CheckEdits(d);
			for (auto mode : {Mode::Direct, Mode::Dictionary})
			{
				Pair pair(d, mode);
				std::string label = mode == Mode::Direct ? "direct" : "dictionary";
				pair.Check(d, false, label);
				pair.CheckDependencies(d);
				pair.Check(d, false, label + " replay");
			}
		}

		void AfterSwitch(Device& d) const
		{
			Solid current(d, true);
			Pair next(d, Mode::Setter);
			owned.Check(d, false, "owned recorded A");
			current.Check(d, true, "owned recorded B");
			owned.Check(d, false, "owned replay A");
			setters.Check(d, false, "SetParam recorded A");
			next.Check(d, true, "SetParam recorded B");
			setters.Check(d, false, "SetParam replay A");
			early.Check(d, false, "unowned replay A");
			late.Check(d, true, "unowned first submission B");
			unused.Check(d, true, "unowned unused block B");
			Complete(d, legacy);
			legacyOut.Read(d.backend, false, d.target + " unowned recorded with current A blocks");
			Mixed(d, oldOutput);
		}
	};

	struct Leases
	{
		WeakBlock draw, compute;
		explicit Leases(Graph const& graph)
		{
			auto const& pass = graph->GetRenderPasses().front();
			auto const& dispatch = graph->GetComputePasses().front().dispatchs.front();
			auto const& paint = pass.FrozenParameters().at("scene");
			auto const& output = dispatch.FrozenParameters().at("outputBlock");
			Require(paint && output && paint->IsFrozen() && output->IsFrozen() &&
				paint != pass.GetShaderStructs().at("scene") && output != dispatch.shaderStructs.at("outputBlock"),
				"lifetime probe must observe frozen copies");
			draw = paint;
			compute = output;
		}
		bool Held() const { return !draw.expired() && !compute.expired(); }
		bool Released() const { return draw.expired() && compute.expired(); }
	};
}
