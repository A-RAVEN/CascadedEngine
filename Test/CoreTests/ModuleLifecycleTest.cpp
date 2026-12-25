#include <CACore/CAModuleManager.h>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
	using namespace cacore;

	enum class Fault { None, Unlinked, Create, Null, Name, BeforeAdd, AfterAdd, Link };
	struct Injected { Fault where; };
	struct Mismatch { char const* message; };

	void Check(bool condition, char const* what)
	{
		if (!condition) throw Mismatch{what};
	}

	struct Token { size_t id; };
	struct Fixture
	{
		Fault fault;
		size_t selected;
		std::vector<std::string> events;
		std::vector<std::optional<Token>> live;
		std::vector<std::string> names;
		CAModuleManager* owner = nullptr;
		int borrowed = 0;
		bool valid = true;

		void Log(char const* event, size_t id) { events.emplace_back(event + std::to_string(id)); }
		void At(Fault where, size_t id)
		{
			if (fault == where && id == selected)
			{
				Log("!", id);
				throw Injected{where};
			}
		}
		bool Matches(size_t id, void* object) const
		{
			return live[id] && &*live[id] == object && live[id]->id == id;
		}
	};

	struct Factory final : IModuleFactory
	{
		Fixture& f;
		size_t id;
		Factory(Fixture& fixture, size_t index) : f(fixture), id(index) {}
		char const* GetInterfaceTypeName() const override { return "TestService"; }
		char const* GetInstanceName() const override
		{
			if (f.live[id]) f.At(Fault::Name, id);
			return f.names[id].c_str();
		}
		void* NewModuleInstance() override
		{
			f.Log("new", id);
			f.At(Fault::Create, id);
			if (f.fault == Fault::Null && id == f.selected) return nullptr;
			Check(!f.live[id], "overwrote a live instance");
			return &f.live[id].emplace(id);
		}
		void LinkModuleInstance(IModuleManager* manager, void* instance) override
		{
			f.Log("link", id);
			Check(f.Matches(id, instance) && manager->GetInstance(GetInterfaceTypeName(),
				f.names[id].c_str()) == instance, "wrong link instance");
			f.At(Fault::Link, id);
		}
		void* ReleaseModuleInstance(void* instance) override
		{
			f.Log("release", id);
			if (!f.Matches(id, instance)) f.valid = false;
			for (size_t i = 0; i < id; ++i)
				if (!f.Matches(i, f.owner->GetInstance(GetInterfaceTypeName(), f.names[i].c_str())))
					f.valid = false;
			f.live[id].reset();
			return nullptr;
		}
	};

	struct Manager final : CAModuleManager
	{
		Fixture& f;
		explicit Manager(Fixture& fixture) : f(fixture) { f.owner = this; }
		void AddInstance(NameHash const& type, NameHash const& name, void* instance) override
		{
			if (instance == &f.borrowed) return CAModuleManager::AddInstance(type, name, instance);
			Check(instance != nullptr, "null registration");
			auto id = static_cast<Token*>(instance)->id;
			Check(id < f.live.size() && f.Matches(id, instance), "wrong object before registration");
			f.Log("enter", id);
			f.At(Fault::BeforeAdd, id);
			CAModuleManager::AddInstance(type, name, instance);
			Check(GetInstance(type, name) == instance, "registry did not contain new object");
			f.Log("added", id);
			f.At(Fault::AfterAdd, id);
		}
	};

	void Exercise(size_t count, Fault fault, size_t selected = 0)
	{
		Fixture f{fault, selected};
		f.live.resize(count);
		std::vector<std::unique_ptr<Factory>> factories;
		for (size_t i = 0; i < count; ++i)
		{
			f.names.push_back("service-" + std::to_string(count * 7 + i));
			factories.push_back(std::make_unique<Factory>(f, i));
		}
		Fault observed = Fault::None;
		{
			Manager manager(f);
			manager.AddInstance("Foreign", "Borrowed", &f.borrowed);
			for (auto& factory : factories) manager.AddFactory(factory.get());
			if (fault != Fault::Unlinked)
			{
				try { manager.LinkModules(); }
				catch (Injected const& error) { observed = error.where; }
				catch (std::runtime_error const&)
				{
					if (fault != Fault::Null) throw;
					observed = Fault::Null;
				}
				if (fault == Fault::None && count)
				{
					manager.RemoveInstance("TestService", f.names.back().c_str());
					Check(!manager.GetInstance("TestService", f.names.back().c_str()), "not removed");
				}
				bool refused = false;
				try { manager.LinkModules(); }
				catch (std::logic_error const&) { refused = true; }
				Check(refused, "repeat link was accepted");
				if (count)
				{
					refused = false;
					try { manager.AddFactory(factories.front().get()); }
					catch (std::logic_error const&) { refused = true; }
					Check(refused, "factory registration after linking");
				}
			}
			Check(manager.GetInstance("Foreign", "Borrowed") == &f.borrowed, "borrowed registration lost");
		}

		std::vector<std::string> expected;
		auto expect = [&](char const* tag, size_t i) { expected.emplace_back(tag + std::to_string(i)); };
		bool const unlinked = fault == Fault::Unlinked;
		bool const complete = fault == Fault::None || fault == Fault::Link;
		size_t const attempted = unlinked ? 0 : complete ? count : selected + 1;
		size_t const created = (fault == Fault::Create || fault == Fault::Null) ? selected : attempted;
		for (size_t i = 0; i < attempted; ++i)
		{
			expect("new", i);
			if (i < created && !(fault == Fault::Name && i == selected))
			{
				expect("enter", i);
				if (!(fault == Fault::BeforeAdd && i == selected)) expect("added", i);
			}
		}
		if (complete)
			for (size_t i = 0; i < (fault == Fault::Link ? selected + 1 : count); ++i) expect("link", i);
		if (!unlinked && fault != Fault::None && fault != Fault::Null) expect("!", selected);
		for (size_t i = created; i > 0; --i) expect("release", i - 1);

		std::printf("[modules] count=%zu fault=%d selected=%zu observed=%d", count, int(fault), selected, int(observed));
		for (auto const& event : f.events) std::printf(" %s", event.c_str());
		std::printf(" identitiesAndDependencies=%d\n", int(f.valid));
		Check(observed == (unlinked ? Fault::None : fault), "missing or incorrect failure");
		Check(f.events == expected, "event sequence mismatch");
		Check(f.valid, "factory, instance or dependency mismatch");
		for (auto const& token : f.live) Check(!token, "instance not released");
	}
}

bool RunModuleLifecycleTest()
try
{
	Exercise(4, Fault::AfterAdd, 1);
	Exercise(0, Fault::Unlinked);
	Exercise(0, Fault::None);
	for (size_t count : {1u, 5u})
	{
		Exercise(count, Fault::Unlinked);
		Exercise(count, Fault::None);
		for (size_t i = 0; i < count; ++i)
			for (auto fault : {Fault::Create, Fault::Null, Fault::Name, Fault::BeforeAdd, Fault::AfterAdd, Fault::Link})
				Exercise(count, fault, i);
	}
	std::puts("Module lifecycle test PASSED");
	return true;
}
catch (Mismatch const& failure)
{
	std::fprintf(stderr, "Module lifecycle test FAILED: %s\n", failure.message);
	return false;
}
catch (std::exception const& error)
{
	std::fprintf(stderr, "Module lifecycle test FAILED: %s\n", error.what());
	return false;
}
