#include <CACore/CAModuleManager.h>
#include <IOManager/IOManager.h>
#include "TestResource.h"
#include "NewRes.codegen.h"
#include "SequenceRes.codegen.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <optional>
#include <random>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using namespace ca_io;
    using Bytes = std::vector<unsigned char>;
    using Clock = std::chrono::steady_clock;

    void require(bool result, char const* message)
    {
        if (!result) throw std::runtime_error(message);
    }

    struct Workspace
    {
        fs::path root = fs::current_path() / ("sync-io-" + std::to_string(Clock::now().time_since_epoch().count()));
        Workspace() { require(fs::create_directory(root), "private workspace"); }
        ~Workspace() { std::error_code ec; fs::remove_all(root, ec); }
    };

    void seed(std::string const& path, Bytes const& data)
    {
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<char const*>(data.data()), data.size());
        file.close();
        require(file.good(), "seed failed");
    }

    Bytes readBack(std::string const& path)
    {
        std::ifstream file(path, std::ios::binary);
        require(file.good(), "cannot read output");
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    template<class Batch>
    void expectFailure(Batch& batch, std::string const& path)
    {
        auto const caller = std::this_thread::get_id();
        try { batch.SubmitAndWait(); }
        catch (io_error const& e)
        {
            require(std::this_thread::get_id() == caller && std::string_view(e.what()).find(path) != std::string_view::npos,
                "failure path or caller");
            require(batch.SubmitCount() == 1, "failed attempt not counted");
            return;
        }
        throw std::runtime_error("missing io_error");
    }

    void generatedResource(IOManager& io, fs::path const& root)
    {
        using Record = codegen_resource::SequenceRes;
        auto path = (root / "sequence.bin").generic_string();
        Record full, empty;
        for (uint32_t i = 0; i < 16384; ++i) full.values.push_back(3 * i + 1);
        full.tail = 42;
        empty.tail = 99;
        unsigned char const prefix = 0xC7;
        auto write = io.WriteBatch(path, WriteMode::ReplaceContents);
        require(write->Write(prefix), "prefix");
        full.Serialize(write.get());
        empty.Serialize(write.get());
        auto bytes = readBack(path);
        require(bytes.size() == 1 + 2 * 12 + 4 * full.values.size(), "serialized length");
        Record memory;
        size_t cursor = 1;
        require(cacore::codegen::CodeGenSerializer<Record>::deserialize(memory, bytes, cursor)
            && memory.values == full.values && memory.tail == full.tail && cursor == bytes.size() - 12,
            "reference decode");
        auto batch = io.Batch(path);
        unsigned char marker = 0;
        require(batch->Read(marker) && marker == 0 && batch->SubmitCount() == 0, "ordinary read became eager");
        Record loaded;
        loaded.Deserialize(batch.get());
        require(marker == prefix && loaded.values == full.values && loaded.tail == full.tail
            && batch->SubmitCount() == 2, "pending prefix and one decode");
        loaded.Deserialize(batch.get());
        require(loaded.values.empty() && loaded.tail == empty.tail && batch->SubmitCount() == 3,
            "empty record after first");

        auto expectError = [&](IOBatch& input) {
            try { loaded.Deserialize(&input); }
            catch (io_error const& e)
            {
                require(std::string_view(e.what()).find(path) != std::string_view::npos, "missing failure path");
                return;
            }
            throw std::runtime_error("accepted missing or incomplete record");
        };
        auto saved = root / "old.bin";
        fs::rename(path, saved);
        batch->Seek(cursor);
        expectError(*batch);
        auto replacement = bytes;
        replacement[cursor + 8] = 77; // low byte of the final uint32 field
        seed(path, replacement);
        batch->Seek(cursor);
        loaded.Deserialize(batch.get());
        require(loaded.values.empty() && loaded.tail == 77, "reused an old file handle");
        replacement.pop_back();
        seed(path, replacement);
        batch->Seek(cursor);
        expectError(*batch); // short read after Batch() probed the original size
        auto truncated = io.Batch(path);
        truncated->Seek(cursor);
        expectError(*truncated); // bounded read rejected before the final field
        fs::rename(path, root / "partial.bin");
        fs::rename(saved, path);
        batch->Seek(1);
        loaded.Deserialize(batch.get());
        require(loaded.values == full.values && loaded.tail == full.tail, "retry after restoring file");
        seed(path, Bytes(bytes.begin() + cursor, bytes.end()));
        auto small = io.Batch(path);
        loaded.Deserialize(small.get());
        require(loaded.values.empty() && loaded.tail == empty.tail, "initial short record");
        seed(path, Bytes(bytes.begin() + 1, bytes.begin() + cursor));
        small->Seek(0);
        loaded.Deserialize(small.get());
        require(loaded.values == full.values && loaded.tail == full.tail, "larger replacement was not visible");
        small->Seek(12);
        require(!small->Read(marker), "ordinary bounds changed after sequential replacement");
        seed(path, Bytes(8, 0xff));
        expectError(*io.Batch(path));
        std::puts("PASS generated resource: 16384 elements, empty, cursor, larger replacement, invalid count, truncation, retry");
    }

#include "OrderedWrites.inc"

    void verify(IOManager& io, fs::path const& root)
    {
        generatedResource(io, root);
        orderedWrites(io, root);
        auto input = (root / "data").generic_string();
        Bytes const payload{11, 12, 13, 14};
        seed(input, payload);
        auto read = io.Batch(input);
        read->SubmitAndWait();
        Bytes result(4, 0);
        require(read->SubmitCount() == 0 && !read->Read(5, result.data()) && read->Read(4, result.data()),
            "empty submit or rejected read advanced cursor");
        seed(input, {22});
        expectFailure(*read, input);
        require(result == Bytes(4, 0), "short read changed the destination");
        seed(input, payload);
        read->SubmitAndWait();
        read->SubmitAndWait();
        require(result == payload && read->SubmitCount() == 2, "read retry");

        auto output = (root / "missing" / "output").generic_string();
        auto write = io.WriteBatch(output, WriteMode::ReplaceIfChanged);
        require(write->Write(payload.size(), payload.data()), "enqueue");
        expectFailure(*write, output);
        fs::create_directory(root / "missing");
        seed(output, Bytes(64, 0));
        write->FlushPending();
        write->FlushPending();
        require(write->SubmitCount() == 2 && readBack(output) == payload, "first replacement retry");
        unsigned char patch = 255;
        write->Seek(1);
        require(write->Write(patch), "update");
        write->SubmitAndWait();
        require(write->SubmitCount() == 3 && readBack(output) == Bytes{11, 255, 13, 14}, "update destroyed suffix");
        auto empty = io.WriteBatch(output, WriteMode::ReplaceContents);
        empty->SubmitAndWait();
        require(empty->SubmitCount() == 1 && readBack(output).empty(), "empty replacement");

        for (int round = 0; round < 8; ++round)
        {
            std::promise<void> start;
            auto go = start.get_future().share();
            std::vector<std::future<void>> work;
            for (unsigned char id = 1; id <= 4; ++id)
                work.emplace_back(std::async(std::launch::async, [&, id] {
                    Bytes const data(256 * 1024, id);
                    auto batch = io.WriteBatch(output, WriteMode::ReplaceContents);
                    require(batch->Write(data.size(), data.data()), "concurrent enqueue");
                    go.wait();
                    batch->SubmitAndWait();
                    require(batch->SubmitCount() == 1, "concurrent submit");
                }));
            start.set_value();
            for (auto& task : work) task.get();
            auto saved = readBack(output);
            require(saved.size() == 256 * 1024 && saved[0] >= 1 && saved[0] <= 4
                && saved == Bytes(saved.size(), saved[0]), "torn same-path writes");
        }
        std::puts("PASS retry, update, empty, concurrent");
    }

    void outerTasks(IOManager& io, thread_management::CThreadManager& pool, fs::path const& root)
    {
        auto scheduler = pool.NewScheduler();
        std::atomic<int> completed = 0;
        for (int i = 0; i < 32; ++i)
            scheduler->NewTask()->Functor([&, i] {
                try
                {
                    auto name = (root / std::to_string(i)).generic_string();
                    auto write = io.WriteBatch(name, WriteMode::ReplaceContents);
                    if (!write->Write(i)) return;
                    write->SubmitAndWait();
                    auto read = io.Batch(name);
                    int value = -1;
                    if (!read->Read(value)) return;
                    read->SubmitAndWait();
                    if (value == i) ++completed;
                }
                catch (...) { /* Check completion on the submitter. */ }
            });
        scheduler->WaitAll();
        require(completed == 32, "explicit outer tasks");
        std::puts("PASS 32 outer tasks");
    }

    void measure(IOManager& io, fs::path const& root, std::string_view mode, size_t size)
    {
        auto path = (root / "measure").generic_string();
        Bytes data(size);
        for (size_t i = 0; i < size; ++i) data[i] = static_cast<unsigned char>(i * 31 + i / 256);
        seed(path, data);
        Bytes result(size);
        std::vector<long long> samples;
        int count = size == 4096 ? 256 : 64;
        for (int step = -12; step < count; ++step)
        {
            long long ns;
            if (mode == "read" || mode == "four")
            {
                auto batch = io.Batch(path);
                int n = mode == "four" ? 4 : 1;
                size_t chunk = size / n;
                std::fill(result.begin(), result.end(), 0);
                auto begin = Clock::now();
                for (int i = 0; i < n; ++i)
                {
                    require(batch->Read(chunk, result.data() + i * chunk), "read refused");
                    batch->SubmitAndWait();
                }
                ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin).count();
                require(batch->SubmitCount() == static_cast<unsigned>(n) && result == data, "readback");
            }
            else
            {
                bool same = mode == "equal";
                if (!same) data[0] ^= 0x55;
                auto batch = io.WriteBatch(path, same ? WriteMode::ReplaceIfChanged : WriteMode::ReplaceContents);
                auto begin = Clock::now();
                require(batch->Write(size, data.data()), "write refused");
                batch->SubmitAndWait();
                ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin).count();
                std::ifstream check(path, std::ios::binary);
                check.read(reinterpret_cast<char*>(result.data()), size);
                require(batch->SubmitCount() == 1 && check.good() && check.peek() == std::char_traits<char>::eof()
                    && result == data, "writeback");
            }
            if (step >= 0) samples.push_back(ns);
        }
        std::sort(samples.begin(), samples.end());
        std::printf("TIME %s %zu %d %lld %lld\n", mode.data(), size, count,
            samples[(count - 1) / 2], samples[(count * 95 + 99) / 100 - 1]);
    }
}

int main(int argc, char** argv)
try
{
    if (argc != 2) return 2;
    std::string_view mode(argv[1]);
    if (mode != "standalone" && mode != "verify" && mode != "bench") return 2;
    Workspace workspace;
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    if (mode != "standalone") { CA_ADD_MODULE(registry, ThreadManager); }
    CA_ADD_MODULE(registry, IOManager_FS);
    registry->LinkModules();
    auto* io = registry->GetInstance<ca_io::IOManager>();
    require(io != nullptr, "file module");
    if (mode != "bench")
    {
        auto modulePath = [](HMODULE module) {
            std::wstring path(MAX_PATH, L'\0');
            for (;;)
            {
                DWORD length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
                require(length != 0, "module path");
                if (length < path.size()) return fs::path(path.substr(0, length));
                path.resize(path.size() * 2);
            }
        };
        auto handle = GetModuleHandleW(L"IOManager_FS.dll");
        require(handle != nullptr, "file module not loaded");
        auto library = modulePath(handle);
        require(fs::equivalent(library, modulePath(nullptr).parent_path() / library.filename()),
            "unexpected file module directory");
        std::printf("IO module %s\n", library.generic_string().c_str());
        verify(*io, workspace.root);
    }
    if (mode == "standalone") return 0;
    auto* manager = registry->GetInstance<thread_management::CThreadManager>();
    require(manager != nullptr, "thread manager");
    std::printf("WORKERS %u\n", manager->BackgroundWorkerCount());
    if (mode == "verify") outerTasks(*io, *manager, workspace.root);
    else
        for (size_t size : {4096, 1048576})
            for (auto op : {"read", "four", "equal", "replace"}) measure(*io, workspace.root, op, size);
    return 0;
}
catch (std::exception const& ex)
{
    std::fprintf(stderr, "FAIL %s\n", ex.what());
    return 1;
}
