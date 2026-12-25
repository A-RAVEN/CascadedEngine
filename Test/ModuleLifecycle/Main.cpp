#include <CACore/CAModuleManager.h>
#include <IOManager/IOManager.h>
#include <windows.h>
#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace
{
	bool Loaded() { return GetModuleHandleW(L"IOManager_FS.dll") != nullptr; }

	void Require(bool ok, char const* detail)
	{
		if (!ok) throw std::runtime_error(detail);
	}

	struct Interrupt {};
	struct Registry final : cacore::CAModuleManager
	{
		bool interrupt = false;
		unsigned registrations = 0;
		void AddFactory(cacore::IModuleFactory* factory) override
		{
			CAModuleManager::AddFactory(factory);
			++registrations;
			if (interrupt) throw Interrupt{};
		}
	};

	struct Witness final : cacore::IModuleFactory
	{
		unsigned created = 0;
		unsigned released = 0;
		bool alive = false;
		void* NewModuleInstance() override { ++created; return this; }
		char const* GetInterfaceTypeName() const override { return "ModuleWitness"; }
		char const* GetInstanceName() const override { return "Observer"; }
		void LinkModuleInstance(cacore::IModuleManager*, void* instance) override
		{
			Require(instance == this && Loaded(), "missing library at link");
		}
		void* ReleaseModuleInstance(void* instance) override
		{
			++released;
			alive = instance == this && Loaded();
			return nullptr;
		}
	};
}

int main(int argc, char** argv)
try
{
	if (argc != 2) return 2;
	std::string_view mode(argv[1]);
	if (mode != "linked" && mode != "registered" && mode != "interrupted") return 2;
	Require(!Loaded(), "library already held before test");
	Witness witness;
	{
		Registry manager;
		manager.AddFactory(&witness);
		manager.interrupt = mode == "interrupted";
		bool interrupted = false;
		try { manager.AddModule("IOManager_FS"); }
		catch (Interrupt const&) { interrupted = true; }
		Require(manager.registrations > 1 && interrupted == manager.interrupt && Loaded(),
			"did not observe live registered library");
		std::printf("mode=%s factories=%u interrupted=%d loaded=1\n", argv[1], manager.registrations, int(interrupted));
		if (interrupted)
		{
			bool refused = false;
			try { manager.LinkModules(); }
			catch (std::logic_error const&) { refused = true; }
			Require(refused, "linked a partially registered DLL");
		}
		else if (mode == "linked")
		{
			cacore::IModuleManager& modules = manager;
			modules.LinkModules();
			Require(modules.GetInstance<ca_io::IOManager>() != nullptr, "missing IOManager instance");
		}
	}
	bool linked = mode == "linked";
	std::printf("created=%u released=%u loadedAtRelease=%d loadedAfter=%d\n",
		witness.created, witness.released, int(witness.alive), int(Loaded()));
	Require(witness.created == unsigned(linked) && witness.released == unsigned(linked) &&
		witness.alive == linked && !Loaded(), "incorrect module lifetime");
	return 0;
}
catch (std::exception const& error)
{
	std::fprintf(stderr, "Module lifetime FAILED: %s\n", error.what());
	return 1;
}
