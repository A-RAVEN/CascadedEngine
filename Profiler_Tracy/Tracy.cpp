#include <Profiler/Backend.h>
#include <Profiler/Tracy.h>
#include <client/TracyProfiler.hpp>
#include <tracy/TracyC.h>
#include <array>
#include <cstdlib>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <shared_mutex>
#include <string>
#include <tuple>
#include <unordered_map>

#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>

namespace caprof
{
    namespace
    {
        struct SourceLocation
        {
            std::string name;
            std::string category;
            std::string function;
            std::string file;
            ___tracy_source_location_data data;

            explicit SourceLocation(const Marker& marker)
                : name(marker.name), category(marker.category ? marker.category : ""),
                  function(marker.function ? marker.function : ""), file(marker.file ? marker.file : ""),
                  data{name.c_str(), function.c_str(), file.c_str(), marker.line, 0}
            {}

            SourceLocation(const SourceLocation&) = delete;
            SourceLocation& operator=(const SourceLocation&) = delete;

            bool operator<(const SourceLocation& other) const noexcept
            {
                return std::tie(name, category, function, file, data.line)
                    < std::tie(other.name, other.category, other.function, other.file, other.data.line);
            }
        };

        struct TracySession
        {
            // Queue records and later collector queries can refer to these addresses.
            // Nodes never move or expire when a runtime generation or module ends.
            std::set<SourceLocation> locations;

            TracySession() { ___tracy_startup_profiler(); }
            ~TracySession() { ___tracy_shutdown_profiler(); }
        };

        struct TracyClient
        {
            std::shared_mutex mutex;
            std::optional<TracySession> session;
            bool stopped = false;
        };

        TracyClient& Client()
        {
            static TracyClient client;
            return client;
        }

        struct Zone
        {
            const IBackend* owner;
            TracyCZoneCtx context;
            uint64_t connection;
        };

        // Match the runtime's maximum synchronous depth without allocating on worker threads.
        thread_local struct ZoneStack
        {
            std::array<Zone, 256> zones;
            size_t depth = 0;
        } zoneStack{};
    }

    bool StartTracy() noexcept
    {
        auto& client = Client();
        std::unique_lock lock(client.mutex);
        if (client.stopped) return false;
        if (!client.session) client.session.emplace();
        return true;
    }

    bool TracyConnected() noexcept
    {
        auto& client = Client();
        std::shared_lock lock(client.mutex);
        return client.session && TracyCIsConnected;
    }

    void StopTracy() noexcept
    {
        auto& client = Client();
        std::unique_lock lock(client.mutex);
        if (!client.session) return;
        client.stopped = true;
        // The session destructor joins the Tracy threads before destroying their metadata.
        client.session.reset();
    }

    class TracyBackend final : public IBackend
    {
        // Client().mutex guards the lookup and the lifetime of the pointed-to locations.
        std::unordered_map<MarkerId, const SourceLocation*> markers;
        uint32_t generation = 0;

        const SourceLocation* Find(MarkerId id) const noexcept
        {
            const auto marker = markers.find(id);
            return marker != markers.end() ? marker->second : nullptr;
        }

        template<class Write>
        void Emit(MarkerId id, Write write) const noexcept
        {
            auto& client = Client();
            std::shared_lock lock(client.mutex);
            if (!client.session || !TracyCIsConnected) return;
            if (const auto* marker = Find(id)) write(marker->data.name);
        }

    public:
        std::string_view Name() const noexcept override { return "Tracy"; }
        uint32_t Capabilities() const noexcept override { return Zones | Marks | Counters | Threads | Frames; }

        bool Register(MarkerId id, const Marker& marker) noexcept override
        {
            if (!id || !marker.name || !*marker.name) return false;
            try
            {
                auto& client = Client();
                std::unique_lock lock(client.mutex);
                if (!client.session) return false;

                const auto markerGeneration = uint32_t(id >> 32);
                if (generation != markerGeneration)
                {
                    markers.clear();
                    generation = markerGeneration;
                }
                const auto source = client.session->locations.emplace(marker).first;
                return markers.emplace(id, &*source).first->second == &*source;
            }
            catch (const std::bad_alloc&)
            {
                return false;
            }
        }

        bool Begin(MarkerId id) noexcept override
        {
            if (zoneStack.depth == zoneStack.zones.size()) return false;
            auto& client = Client();
            std::shared_lock lock(client.mutex);
            if (!client.session) return false;

            auto& profiler = tracy::GetProfiler();
            if (!profiler.IsConnected()) return false;
            const auto* marker = Find(id);
            if (!marker) return false;

            const auto connection = profiler.ConnectionId();
            const auto context = ___tracy_emit_zone_begin(&marker->data, 1);
            if (!context.active) return false;
            zoneStack.zones[zoneStack.depth++] = {this, context, connection};
            return true;
        }

        void End() noexcept override
        {
            if (!zoneStack.depth || zoneStack.zones[zoneStack.depth - 1].owner != this) return;
            const Zone zone = zoneStack.zones[--zoneStack.depth];
            auto& client = Client();
            std::shared_lock lock(client.mutex);
            if (!client.session) return;

            // The C context has no connection ID. Follow Tracy's ScopedZone session check
            // and skip contexts whose collector session has already ended.
            auto& profiler = tracy::GetProfiler();
            if (profiler.IsConnected() && profiler.ConnectionId() == zone.connection)
            {
                TracyCZoneEnd(zone.context);
            }
        }

        void Mark(MarkerId id) noexcept override
        {
            Emit(id, [](const char* name) { TracyCMessageL(name); });
        }

        void Counter(MarkerId id, double value) noexcept override
        {
            Emit(id, [value](const char* name) { TracyCPlot(name, value); });
        }

        void ThreadName(const char* name) noexcept override
        {
            if (!name || !*name) return;
            auto& client = Client();
            std::shared_lock lock(client.mutex);
            if (!client.session) return;

            // Keep names recorded before the collector connects. Tracy copies the string.
#ifdef _WIN32
            // Its Windows implementation also converts into a 256-character OS name buffer.
            std::array<char, 256> bounded{};
            const auto label = std::string_view(name).substr(0, bounded.size() - 1);
            label.copy(bounded.data(), label.size());
            if (std::mbstowcs(nullptr, bounded.data(), 0) == size_t(-1))
                for (char& byte : bounded)
                    if (static_cast<unsigned char>(byte) > 127) byte = '?';
            TracyCSetThreadName(bounded.data());
#else
            TracyCSetThreadName(name);
#endif
        }

        void FrameMark(MarkerId id) noexcept override
        {
            Emit(id, [](const char* name) { TracyCFrameMarkNamed(name); });
        }
    };
}

CA_MODULE_INSTANCE(caprof::IBackend, caprof::TracyBackend, Tracy);
