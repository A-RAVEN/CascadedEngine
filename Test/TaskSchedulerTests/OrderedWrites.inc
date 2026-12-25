// Included in SyncIO.cpp. Every source buffer outlives its submission and retry.
struct Edit
{
    std::optional<size_t> seek;
    Bytes bytes;
};

void compareFile(std::string const& path, Bytes const& expected)
{
    auto actual = readBack(path);
    if (actual == expected) return;
    size_t i = 0;
    while (i < actual.size() && i < expected.size() && actual[i] == expected[i]) ++i;
    std::fprintf(stderr, "ordered write %s offset=%zu expected=%d actual=%d lengths=%zu/%zu\n",
        path.c_str(), i, i < expected.size() ? int(expected[i]) : -1,
        i < actual.size() ? int(actual[i]) : -1, expected.size(), actual.size());
    throw std::runtime_error("ordered write content or length");
}

void replayWrites(IOManager& io, fs::path const& dir, WriteMode mode, std::vector<Edit> const& edits, bool retry)
{
    auto path = (dir / "data").generic_string();
    Bytes old(137, 0xac);
    if (!retry)
    {
        require(fs::create_directory(dir), "fresh write directory");
        seed(path, old);
    }
    auto batch = io.WriteBatch(path, mode);
    batch->FlushPending();
    require(batch->SubmitCount() == 0, "untouched flush");
    if (!retry) compareFile(path, old);
    Bytes expected = mode == WriteMode::Update ? old : Bytes{};
    size_t cursor = 0;
    auto enqueue = [&](Edit const& edit) {
        if (edit.seek)
        {
            batch->Seek(*edit.seek);
            cursor = *edit.seek;
        }
        require(batch->Write(edit.bytes.size(), edit.bytes.data()), "valid write refused");
        // Independent byte interpreter, no segment merging or sorting.
        for (auto byte : edit.bytes)
        {
            if (cursor >= expected.size()) expected.resize(cursor + 1);
            expected[cursor++] = byte;
        }
    };
    for (auto const& edit : edits)
    {
        enqueue(edit);
        require(batch->SubmitCount() == 0, "eager write");
    }
    if (retry)
    {
        expectFailure(*batch, path);
        require(fs::create_directory(dir), "restore parent");
        seed(path, old);
    }
    compareFile(path, old);
    batch->FlushPending();
    auto const attempts = retry ? 2u : 1u;
    require(batch->SubmitCount() == attempts, "first successful attempt");
    compareFile(path, expected);
    batch->FlushPending();
    batch->SubmitAndWait();
    require(batch->SubmitCount() == attempts, "consumed batch replayed");
    compareFile(path, expected);

    Edit continued{std::nullopt, {0xed, 0, 0x71}};
    Edit patch{1, {0x81}};
    enqueue(continued);
    enqueue(patch);
    require(batch->SubmitCount() == attempts, "eager follow-up");
    batch->SubmitAndWait();
    require(batch->SubmitCount() == attempts + 1, "update count");
    compareFile(path, expected);
}

void checkEquality(IOManager& io, fs::path const& path, Bytes const& original,
    std::vector<Edit> const& edits, bool skip)
{
    seed(path.string(), original);
    fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(3));
    auto old = fs::last_write_time(path);
    auto batch = io.WriteBatch(path.string(), WriteMode::ReplaceIfChanged);
    for (auto const& edit : edits)
    {
        if (edit.seek) batch->Seek(*edit.seek);
        require(batch->Write(edit.bytes.size(), edit.bytes.data()), "comparison enqueue");
    }
    batch->SubmitAndWait();
    require(batch->SubmitCount() == 1 && (fs::last_write_time(path) == old) == skip,
        "incorrect identical-write elision");
    compareFile(path.string(), original);
}

void orderedWrites(IOManager& io, fs::path const& root)
{
    std::vector<std::vector<Edit>> cases{
        {{0, {'A'}}, {2, {'B'}}, {1, {'X','Y'}}},
        {{3, {1}}, {6, {2}}, {9, {3}}, {12, {4}}, {3, {31,32,33,34,35,36,37,38,39,40}}},
        {{13, {5,6,7}}, {0, {1,2,3}}, {1, {8}}, {1, {9}}, {3, {4}}, {std::nullopt, {0,5,6}}},
        {{4, {6,7}}, {8, {9}}, {2, {2,3,4,5,6,7,8,9,10}}, {5, {42}}, {std::nullopt, {}}, {std::nullopt, {11}}},
        {{27, {5,6}}, {28, {2,3}}, {22, {1}}, {26, {7,8}}, {3, {11,12}}}
    };
    std::mt19937 rng(0x91e3);
    for (unsigned round = 0; round < 16; ++round)
    {
        auto& edits = cases.emplace_back();
        for (unsigned j = 0; j < 11 + 3 * round; ++j)
        {
            Edit edit{std::nullopt, Bytes(1 + rng() % 37)};
            if (rng() % 4) edit.seek = rng() % 151;
            for (auto& byte : edit.bytes) byte = static_cast<unsigned char>(rng());
            edits.push_back(std::move(edit));
        }
    }
    size_t id = 0;
    for (auto mode : {WriteMode::Update, WriteMode::ReplaceContents, WriteMode::ReplaceIfChanged})
    {
        for (auto const& edits : cases)
            for (bool retry : {false, true})
                replayWrites(io, root / ("writes-" + std::to_string(id++)), mode, edits, retry);

        auto path = (root / "empty-write").generic_string();
        bool replace = mode != WriteMode::Update;
        for (bool explicitSubmit : {false, true})
        {
            seed(path, {1,2,3});
            auto batch = io.WriteBatch(path, mode);
            if (explicitSubmit) batch->SubmitAndWait();
            else
            {
                require(batch->Write(0, nullptr), "zero rejected");
                batch->FlushPending();
            }
            require(batch->SubmitCount() == unsigned(replace), "empty write count");
            compareFile(path, replace ? Bytes{} : Bytes{1,2,3});
        }

        seed(path, {1,2,3,4});
        auto batch = io.WriteBatch(path, mode);
        Bytes const data{0x51,0x52};
        require(batch->Write(1, data.data()) && !batch->Write(1, nullptr) &&
            batch->Write(1, data.data()+1), "null changed acceptance");
        batch->Seek(UINT64_MAX);
        require(!batch->Write(1, data.data()) && !batch->Write(1, data.data()) &&
            !batch->SubmitCount(), "unrepresentable write advanced or consumed the queue");
        batch->FlushPending();
        require(batch->SubmitCount() == 1, "rejected range changed count");
        compareFile(path, replace ? data : Bytes{0x51,0x52,3,4});
    }
    auto same = root / "same";
    checkEquality(io, same, {1,2,3}, {{0, {1,2}}, {std::nullopt, {3}}}, true);
    checkEquality(io, same, {1,2,3}, {{0, {1,7,3}}, {1, {2}}}, false);
    checkEquality(io, same, {0,0,3}, {{2, {3}}}, false);

    for (unsigned round = 0; round < 8; ++round)
    {
        std::promise<void> start;
        auto gate = start.get_future().share();
        std::vector<std::future<void>> tasks;
        auto path = (root / "mixed-writers").generic_string();
        constexpr size_t block = 65536;
        for (unsigned char tag = 1; tag <= 4; ++tag)
            tasks.emplace_back(std::async(std::launch::async, [&, tag] {
                Bytes main(block * 2, tag), overwritten(block, 99);
                auto batch = io.WriteBatch(path, WriteMode::ReplaceContents);
                require(batch->Write(block, main.data()), "prefix");
                batch->Seek(2 * block);
                require(batch->Write(block, overwritten.data()), "suffix");
                batch->Seek(block);
                require(batch->Write(main.size(), main.data()), "multi-writer bridge");
                gate.wait();
                batch->SubmitAndWait();
                require(batch->SubmitCount() == 1, "multi-writer count");
            }));
        start.set_value();
        for (auto& task : tasks) task.get();
        auto actual = readBack(path);
        require(actual.size() == block * 3 && actual[0] >= 1 && actual[0] <= 4 &&
            actual == Bytes(block * 3, actual[0]), "torn or reordered overlapping batches");
    }
    std::printf("PASS ordered writes: %zu sequences including retries, modes=3 equality=3 concurrent=8\n", id);
}
