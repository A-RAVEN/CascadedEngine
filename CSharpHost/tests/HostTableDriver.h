#pragma once

#include <ScriptHost/IScriptHost.h>
#include <BindingRegistry.Bindings.h>
#include <vector>

namespace cs_script::testing
{
    // Test client owns the storage for the duration of module linking and teardown.
    // Connect runs in CSharpHost. Only the owner knows the boot table address.
    class HostTableDriver
    {
        IScriptHost* source = nullptr;
        void const* context = nullptr;
        uint32_t (*read)(void const*, uint32_t, uint32_t, void*, void**) = nullptr;

    public:
        void Connect(IScriptHost& owner, EngineApi const& boot)
        {
            source = &owner;
            context = &boot;
            read = [](void const* state, uint32_t id, uint32_t capacity, void* out, void** instance) {
                auto const& api = *static_cast<EngineApi const*>(state);
                return api.get_interface_api(id, nullptr, kBindingInterfaceTableVersion, capacity, out, instance);
            };
        }

        void Disconnect() { *this = {}; }

        bool Detached() const { return !source && !context && !read; }

        bool Connected(IScriptHost* owner) const
        {
            return read && source == owner && owner->IsAvailable();
        }

        uint32_t Measure(IScriptHost* owner, uint32_t id) const
        {
            return Connected(owner) ? read(context, id, 0, nullptr, nullptr) : 0;
        }

        template<class Table>
        Table* Fetch(IScriptHost* owner, uint32_t id, std::vector<unsigned char>& storage,
                     void** instance = nullptr) const
        {
            auto size = Measure(owner, id);
            if (size != sizeof(Table)) return nullptr;
            storage.assign(size, 0);
            if (read(context, id, size, storage.data(), instance) != size) return nullptr;
            auto table = reinterpret_cast<Table*>(storage.data());
            if (table->size != size || table->abi_version != kBindingInterfaceTableVersion) return nullptr;
            return table;
        }
    };
}
