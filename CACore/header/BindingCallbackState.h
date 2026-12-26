#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

namespace cacore::codegen
{
    // One instance per generated interface. Tokens guard even previously copied native
    // closures: once replaced, a closure must not touch the released managed delegate.
    class BindingCallbackState
    {
        struct Entry
        {
            void const* self;
            uint32_t method;
            std::thread::id owner;
            unsigned depth = 0;
            bool changing = false;
            uint64_t previous = 0;
        };
        struct Pending
        {
            std::thread::id owner;
            int32_t code;
            std::string message;
        };
        std::mutex mutex;
        std::unordered_map<uint64_t, Entry> entries;
        std::unordered_map<void const*, Pending> pending;
        uint64_t next = 0;

    public:
        enum class Result { Ok, Busy, WrongThread, Stale };

        // Keep the previous token until the native setter succeeds. Both tokens
        // are fenced during installation, including copies held by other threads.
        Result Prepare(void const* self, uint32_t method, uint64_t& token)
        {
            std::lock_guard guard(mutex);
            const auto thread = std::this_thread::get_id();
            uint64_t previous = 0;
            for (auto const& [id, entry] : entries)
            {
                if (entry.self != self) continue;
                if (entry.owner != thread) return Result::WrongThread;
                if (entry.method != method) continue;
                if (entry.depth || entry.changing) return Result::Busy;
                previous = id;
            }
            token = ++next;
            entries.emplace(token, Entry{self, method, thread, 0, true, previous});
            if (previous) entries.at(previous).changing = true;
            return Result::Ok;
        }

        enum class Outcome { Install, Clear, Rollback };
        void Finish(uint64_t token, Outcome outcome)
        {
            std::lock_guard guard(mutex);
            auto& entry = entries.at(token);
            if (auto previous = entry.previous)
            {
                if (outcome == Outcome::Rollback) entries.at(previous).changing = false;
                else entries.erase(previous);
            }
            if (outcome == Outcome::Install)
            {
                entry.changing = false;
                entry.previous = 0;
            }
            else entries.erase(token);
        }

        Result Remove(void const* self, uint64_t token, uint32_t& method)
        {
            std::lock_guard guard(mutex);
            auto it = entries.find(token);
            if (it == entries.end() || it->second.self != self) return Result::Stale;
            if (it->second.owner != std::this_thread::get_id()) return Result::WrongThread;
            if (it->second.depth || it->second.changing) return Result::Busy;
            method = it->second.method;
            entries.erase(it);
            return Result::Ok;
        }

        bool Begin(uint64_t token)
        {
            std::lock_guard guard(mutex);
            auto it = entries.find(token);
            if (it == entries.end() || it->second.changing) return false;
            ++it->second.depth;
            return true;
        }

        void End(uint64_t token)
        {
            std::lock_guard guard(mutex);
            --entries.at(token).depth;
        }

        // LastErrorText is a NUL-terminated UTF-8 ABI. Quote its two control
        // bytes before publication, for native and managed diagnostics alike.
        static std::string EncodeError(std::string_view message)
        {
            std::string encoded;
            encoded.reserve(message.size());
            for (char c : message)
            {
                if (!c) encoded += "\0330";
                else if (c == '\033') encoded += "\0331";
                else encoded += c;
            }
            return encoded;
        }

        // A worker may report an error, but only the installing thread can take it.
        void Report(void const* self, int32_t code, char const* text, size_t length)
        {
            std::lock_guard guard(mutex);
            for (auto const& [id, entry] : entries)
            {
                if (entry.self != self) continue;
                auto [it, first] = pending.try_emplace(self, Pending{entry.owner, code, {}});
                if (!first) it->second.message += '\n';
                if (text) it->second.message.append(text, length);
                return;
            }
        }

        template<class Publish>
        bool Take(void const* self, Publish publish)
        {
            std::lock_guard guard(mutex);
            auto it = pending.find(self);
            if (it == pending.end() || it->second.owner != std::this_thread::get_id()) return false;
            publish(self, it->second.code, it->second.message);
            pending.erase(it);
            return true;
        }
    };
}
