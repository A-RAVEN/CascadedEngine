// Isolated moving orthographic camera. All workers see only immutable scene data.
namespace prepared_test
{
    struct FrameReference
    {
        std::vector<uint32_t> ids;
        Packets compact;
        Pixels rgba;
    };

    // Compare independent per-axis bounds with the producer's per-vertex clip codes.
    FrameReference VisibilityReference(const std::vector<Instance>& scene, int frame)
    {
        FrameReference result;
        float eye[] = {(frame - 12) * .03125f, (frame * 3 % 17 - 8) * .03125f, 0};
        for (uint32_t i = 0; i < scene.size(); ++i)
        {
            const auto& item = scene[i];
            if (item.material > 2 || item.material == static_cast<uint32_t>(frame % 12 / 4)) continue;
            bool clipped = false;
            for (int axis = 0; axis < 3; ++axis)
            {
                const float* v = item.positions + axis;
                float low = eye[axis] - (axis == 2 ? 0.f : 1.f);
                clipped |= (std::max)({v[0], v[3], v[6]}) < low ||
                    (std::min)({v[0], v[3], v[6]}) > eye[axis] + 1.f;
            }
            if (clipped) continue;
            Packet p{};
            p.ordinal = static_cast<uint32_t>(result.compact.size());
            p.key = static_cast<uint32_t>((.875f - item.positions[2]) / .125f);
            Require(p.key < 7, "invalid sample depth");
            for (int k = 0; k < 9; ++k)
            {
                p.positions[k] = item.positions[k] - eye[k % 3];
                p.colors[k] = item.colors[k % 3];
            }
            result.ids.push_back(i);
            result.compact.push_back(p);
        }
        return result;
    }

    Pixels DrawReference(Owner& owner, const Packets& packets, bool breakTies)
    {
        Streams data(packets);
        if (breakTies)
        {
            // Keep depth order; only reverse ties.
            for (auto first = data.order.begin(); first != data.order.end();)
            {
                auto end = std::find_if(first, data.order.end(), [&](auto index) {
                    return packets[index].key != packets[*first].key;
                });
                std::reverse(first, end);
                first = end;
            }
        }
        auto graph = owner.Record(data);
        if (!breakTies) owner.Validate(*graph, packets);
        auto now = Clock::now();
        owner.Submit(graph, now, now, now, {});
        return owner.Read();
    }

    void ValidateVisibility(const Packets& slots, const FrameReference& reference)
    {
        constexpr Packet hidden{0, UINT32_MAX, {}, {}};
        size_t next = 0;
        for (size_t i = 0; i < slots.size(); ++i)
        {
            if (next == reference.ids.size() || reference.ids[next] != i)
                Require(slots[i] == hidden, "rejected instance left stale draw data");
            else
            {
                auto expected = reference.compact[next];
                expected.ordinal = reference.ids[next++];
                Require(slots[i] == expected, "wrong visible instance or projection");
            }
        }
        Require(next == reference.ids.size(), "lost visible instance");
    }

    void TestVisibility(TestContext& ctx, std::string_view variant, bool managed)
    {
        constexpr int frames = 24;
        auto& pool = *ctx.pThreadManager;
        auto workers = pool.BackgroundWorkerCount();
        Managed bridge(pool);
        Owner owner(ctx);
        for (uint32_t count : {4097u, 32769u})
        {
            std::vector<Instance> scene(count);
            bridge.LoadVisibility(scene.data(), count);
            auto prepare = [&](Packets& slots, int frame, int mode, Stats& stats) {
                if (managed)
                    return bridge.PrepareVisibility(variant == "managed-switch", frame, count, mode, slots.data(), stats);
                return PrepareNative(pool, variant, count, mode, slots.data(), stats, scene.data(), frame);
            };

            std::array<FrameReference, frames> expected;
            Pixels checksum;
            uint32_t fewest = count, most = 0, draws = 0;
            for (int frame = 0; frame < frames; ++frame)
            {
                auto& ref = expected[frame];
                ref = VisibilityReference(scene, frame);
                auto visible = static_cast<uint32_t>(ref.ids.size());
                Require(visible > 1 && visible < count, "visibility workload is degenerate");
                fewest = (std::min)(fewest, visible);
                most = (std::max)(most, visible);
                draws += visible;
                ref.rgba = DrawReference(owner, ref.compact, false);
                if (!frame)
                    Require(DrawReference(owner, ref.compact, true) != ref.rgba, "unstable depth ties went undetected");
                else
                    Require(ref.ids != expected[frame - 1].ids && ref.rgba != expected[frame - 1].rgba,
                            "camera failed to change the visible set or output");
                auto bytes = reinterpret_cast<const uint8_t*>(ref.ids.data());
                checksum.insert(checksum.end(), bytes, bytes + visible * sizeof(uint32_t));
                checksum.insert(checksum.end(), ref.rgba.begin(), ref.rgba.end());
            }
            for (int mode : {2, 3})
            {
                auto before = owner.submitted;
                Packets sentinel(count);
                sentinel.front().ordinal = 999;
                auto untouched = sentinel;
                Stats stats;
                Require(!prepare(sentinel, 0, mode, stats) && sentinel == untouched &&
                        owner.submitted == before, "interruption published visible packets");
            }

            std::array<Owner::Times, frames> timings;
            uint64_t peak = 0;
            for (int i = -4; i < frames; ++i)
            {
                const int frame = i < 0 ? frames + i : i;
                Stats stats;
                auto begin = Clock::now();
                Packets slots(count);
                bool complete = prepare(slots, frame, i == -4 ? 1 : 0, stats);
                auto prepared = Clock::now();
                Require(complete, "visibility preparation interrupted");
                Packets compact;
                for (const auto& p : slots)
                {
                    if (p.key == UINT32_MAX) continue;
                    compact.push_back(p);
                    compact.back().ordinal = static_cast<uint32_t>(compact.size() - 1);
                }
                Streams data(compact);
                auto merged = Clock::now();
                auto graph = owner.Record(data);
                auto measured = owner.Submit(graph, begin, prepared, merged, stats);
                const auto& ref = expected[frame];
                Require(stats.participants && stats.participants <= workers + 1, "unexpected visibility worker count");
                ValidateVisibility(slots, ref);
                Require(compact == ref.compact, "unstable visible packet merge");
                owner.Validate(*graph, ref.compact);
                Require(owner.Read() == ref.rgba, "moving draw readback differs from reference");
                if (i >= 0)
                {
                    timings[i] = measured;
                    peak = (std::max)(peak, stats.participants);
                }
            }

            std::ostringstream out;
            WriteMetrics(out, ctx, variant, workers, peak, count, Fnv1aBytes(checksum), timings);
            out << "},\"checks\":{\"verified\":1,\"stable\":" << frames << ",\"draws\":" << draws
                << ",\"min_visible\":" << fewest << ",\"max_visible\":" << most
                << ",\"reversed_ties\":1,\"interrupted\":2,\"stale_submissions\":0}}";
            std::cerr << '\n' << out.str() << std::endl;
        }
        bridge.Close();
        ctx.pGPUBackend->WaitIdle();
        Require(owner.zero.use_count() == 1 && owner.one.use_count() == 1, "visibility graph leaked owners");
    }
}
