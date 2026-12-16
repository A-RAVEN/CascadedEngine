// Included next to the isolated managed asset test. Only its private directory is touched.
static void CheckResourceWriteback(ca_io::IOManager& io, std::filesystem::path const& root)
{
    using ca_io::WriteMode;
    using Bytes = std::vector<uint8_t>;
    auto const file = root / "writeback.bin";
    auto const path = file.generic_string();
    auto require = [](bool pass, char const* message) {
        if (!pass) throw std::runtime_error(std::string("resource writeback: ") + message);
    };
    auto sentinel = [&] {
        auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(2);
        std::filesystem::last_write_time(file, old);
        return std::filesystem::last_write_time(file);
    };
    auto verify = [&](Bytes const& expected) {
        std::ifstream input(file, std::ios::binary);
        Bytes actual(expected.size());
        if (!actual.empty()) input.read(reinterpret_cast<char*>(actual.data()), actual.size());
        require(input.good() && actual == expected && input.peek() == std::char_traits<char>::eof(),
            "unexpected bytes or length");
    };
    auto save = [&](WriteMode mode, Bytes const& data) {
        auto batch = io.WriteBatch(path, mode);
        size_t const prefix = data.size() / 3;
        if (prefix) batch->Write(prefix, data.data());
        batch->Write(data.size() - prefix, data.empty() ? nullptr : data.data() + prefix);
        batch->FlushPending();
        batch->FlushPending();
        require(batch->SubmitCount() == 1, "flush did not consume exactly one submission");
        return batch;
    };

    constexpr auto conditional = WriteMode::ReplaceIfChanged;
    Bytes expected(65537, 0x31);
    expected.back() = 0;
    save(conditional, expected);
    verify(expected);
    auto stamp = sentinel();
    auto identical = save(conditional, expected);
    require(std::filesystem::last_write_time(file) == stamp, "identical split replacement touched the file");
    identical->Seek(3);
    expected[3] = 0x7f;
    identical->Write(1, &expected[3]);
    identical->SubmitAndWait();
    require(identical->SubmitCount() == 2, "later update submission count");
    verify(expected);
    stamp = sentinel();
    expected.back() = 0xfa;
    save(conditional, expected);
    require(std::filesystem::last_write_time(file) != stamp, "missed a changed final byte");
    verify(expected);
    expected.resize(17);
    save(conditional, expected);
    verify(expected);
    auto untouched = io.WriteBatch(path, conditional);
    untouched->FlushPending();
    require(untouched->SubmitCount() == 0, "untouched flush committed");
    verify(expected);

    // A matching range does not prove the whole replacement matches.
    auto sparse = io.WriteBatch(path, conditional);
    sparse->Seek(3);
    sparse->Write(1, &expected[3]);
    sparse->SubmitAndWait();
    verify({0, 0, 0, 0x7f});
    auto overlap = io.WriteBatch(path, conditional);
    overlap->Write(4, "abcd");
    overlap->Seek(1);
    overlap->Write(2, "xy");
    overlap->SubmitAndWait();
    verify({'a', 'x', 'y', 'd'});
    io.WriteBatch(path, conditional)->SubmitAndWait();
    verify({});
    stamp = sentinel();
    save(conditional, {});
    require(std::filesystem::last_write_time(file) == stamp, "replaced empty with empty");
    std::filesystem::remove(file);
    save(conditional, {});
    verify({});

    save(conditional, expected);
    // Deny write access, even though the file is still readable and equal.
    HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    require(held != INVALID_HANDLE_VALUE, "could not establish read-only sharing");
    bool rejected = false;
    try { save(conditional, expected); }
    catch (ca_io::io_error const& ex) { rejected = std::string(ex.what()).find(path) != std::string::npos; }
    catch (...) { CloseHandle(held); throw; }
    CloseHandle(held);
    require(rejected, "inaccessible target accepted or missing error path");
    verify(expected);
    save(conditional, expected);

    for (size_t size : { 4096u, 1048576u })
    {
        Bytes data(size, 0x5a);
        save(conditional, data);
        constexpr size_t iterations = 8;
        size_t rewrites = 0, unchanged = 0;
        for (size_t i = 0; i < iterations; ++i)
        {
            stamp = sentinel();
            save(WriteMode::ReplaceContents, data);
            rewrites += std::filesystem::last_write_time(file) != stamp;
            stamp = sentinel();
            save(conditional, data);
            unchanged += std::filesystem::last_write_time(file) == stamp;
        }
        require(rewrites == iterations && unchanged == iterations, "replacement timestamp controls");
        verify(data);
        std::cout << "[resource-save] size=" << size << " rounds=" << iterations << " rewrites=" << rewrites
            << " skipped=" << unchanged << " compared_bytes=" << unchanged * size << std::endl;
    }
}
