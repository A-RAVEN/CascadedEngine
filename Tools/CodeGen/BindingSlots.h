#pragma once
#include <sstream>

namespace bindemit
{
    // One record per physical pointer. Multiple consecutive records may be
    // owned by a single canonical signature (length + copy).
    struct LockedSlot
    {
        std::string symbol, field, key;
        bool retired;
    };

    class MethodLock
    {
        struct Layout
        {
            bool reverse = false;
            std::vector<LockedSlot> slots;
            std::map<std::string, std::string> symbols;
            std::set<std::string> fields;
        };
        std::map<std::string, Layout> tables;
        bool enabled = false;

        static bool reject(std::string const& message)
        {
            std::fprintf(stderr, "CodeGen: method lock mismatch: %s (build.bat --update-methods)\n",
                         message.c_str());
            return false;
        }

    public:
        bool load(std::string const& path)
        {
            if (path.empty()) return true; // isolated discovery without a registry
            enabled = true;
            std::ifstream input(path);
            if (!input) return reject(path);
            std::string line;
            while (std::getline(input, line))
            {
                if (line.empty() || line.front() == '#') continue;
                std::istringstream row(line);
                std::string owner, direction, state, symbol, field, key;
                unsigned offset;
                if (!(row >> owner >> direction >> offset >> state >> symbol >> field) ||
                    row.get() != '\t' || !std::getline(row, key) ||
                    (direction != "forward" && direction != "reverse") ||
                    (state != "live" && state != "retired")) return reject(line);
                auto& layout = tables[owner];
                const bool reverse = direction == "reverse";
                if (offset != 8 * (layout.slots.size() + !reverse) ||
                    (!layout.slots.empty() && reverse != layout.reverse) ||
                    !layout.fields.insert(field).second) return reject(line);
                layout.reverse = reverse;
                const bool retired = state == "retired";
                if (layout.symbols.count(key) && (layout.slots.back().key != key ||
                    layout.slots.back().symbol != symbol || layout.slots.back().retired != retired))
                    return reject(line);
                layout.slots.push_back({symbol, field, key, retired});
                layout.symbols[key] = retired ? "" : symbol;
            }
            return input.eof() && (!tables.empty() || reject(path));
        }

        // Keep extern declarations, callbacks and wrappers in physical order.
        // This must precede CallIndex, which uses finalized method addresses.
        void arrange(InterfaceShape& shape) const
        {
            auto layout = tables.find(shape.qualifiedName);
            if (layout == tables.end()) return;
            std::map<std::string, size_t> ranks;
            const auto& slots = layout->second.slots;
            for (size_t i = 0; i < slots.size(); ++i)
                ranks.emplace(slots[i].key, i);
            auto rank = [&](const MethodSignature& method) {
                auto found = ranks.find(methodKey(shape, method));
                return found == ranks.end() ? slots.size() : found->second;
            };
            std::stable_sort(shape.methods.begin(), shape.methods.end(),
                             [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
        }

        bool assign(InterfaceShape& shape, CallIndex const& calls, bool reverse) const
        {
            if (!enabled) return true;
            auto it = tables.find(shape.qualifiedName);
            if (it == tables.end() || it->second.reverse != reverse) return reject(shape.qualifiedName);
            const auto& layout = it->second;
            std::set<std::string> seen;
            for (auto& method : shape.methods)
            {
                auto kind = calls.at(&method).kind;
                if (kind != BindingKind::Direct && kind != BindingKind::Reverse) continue;
                auto key = methodKey(shape, method);
                auto found = layout.symbols.find(key);
                if (found == layout.symbols.end() || found->second.empty() || !seen.insert(key).second)
                    return reject(key);
                method.abiName = found->second;
            }
            for (auto const& [key, symbol] : layout.symbols)
                if (!symbol.empty() && key.front() != '@' && !seen.count(key)) return reject(key);
            return true;
        }

        template<typename Slot, typename Reserved>
        bool order(const InterfaceShape& shape, CallIndex const& calls, std::vector<Slot>& slots,
                   Reserved reserved) const
        {
            if (!enabled) return true;
            std::map<std::string, size_t> indices;
            std::map<std::string, std::string> owners;
            for (const auto& method : shape.methods)
                for (const auto& slot : calls.at(&method).slots)
                    owners[slot.name] = methodKey(shape, method);
            for (size_t i = 0; i < slots.size(); ++i)
                if (!indices.emplace(slots[i].name, i).second) return reject(slots[i].name);
            std::vector<Slot> ordered;
            for (const auto& row : tables.at(shape.qualifiedName).slots)
            {
                if (row.retired)
                {
                    ordered.push_back(reserved("Reserved_" + std::to_string(ordered.size())));
                    continue;
                }
                auto it = indices.find(row.field);
                auto key = owners.count(row.field) ? owners.at(row.field) : "@" + row.field;
                if (it == indices.end() || row.key != key) return reject(row.key + " " + row.field);
                ordered.push_back(std::move(slots[it->second]));
                indices.erase(it);
            }
            if (!indices.empty()) return reject(shape.qualifiedName + "::" + indices.begin()->first);
            slots = std::move(ordered);
            return true;
        }
    };
}
