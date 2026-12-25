#include <CACore/CAModuleManager.h>
#include <CACore/CAModuleImplementation.h>
#include <stdexcept>

namespace cacore
{
	CAModule::CAModule(cacore::PathHash const& modulePath)
	{
		hModuleLib = LoadLibrary(modulePath.c_str());
		if (hModuleLib != nullptr)
		{
			pTryInitFunc = reinterpret_cast<FPT_ModuleFunc>(GetProcAddress(hModuleLib, "TryInit"));
			pTryLinkFunc = reinterpret_cast<FPT_ModuleFunc>(GetProcAddress(hModuleLib, "TryLink"));
			pTryShutDownFunc = reinterpret_cast<FPT_ModuleFunc>(GetProcAddress(hModuleLib, "TryRelease"));
		}
		else
		{
			int errCode = GetLastError();
			CA_LOG_ERR("Load Module Error: {}", errCode);
		}
	}
	void CAModule::TryInit(IModuleManager* pManager)
	{
		if (pTryInitFunc != nullptr)
		{
			pTryInitFunc(pManager);
		}
	}
	void CAModule::TryLink(IModuleManager* pManager)
	{
		if (pTryLinkFunc != nullptr)
		{
			pTryLinkFunc(pManager);
		}
	}

	void CAModule::Shutdown(IModuleManager* pManager)
	{
		if (pTryShutDownFunc != nullptr)
		{
			pTryShutDownFunc(pManager);
		}
		pTryInitFunc = nullptr;
		pTryLinkFunc = nullptr;
		pTryShutDownFunc = nullptr;
		if (hModuleLib != nullptr)
		{
			FreeLibrary(hModuleLib);
			hModuleLib = nullptr;
		}
	}


	CAModuleManager::CAModuleManager()
	{
		//TryInit(this);
	}

	CAModuleManager::~CAModuleManager()
	{
		m_RegistrationOpen = false;
		// Keep earlier dependencies and the factory DLLs alive while releasing
		// users. Registration alone never creates a release obligation.
		for (auto it = m_Factories.rbegin(); it != m_Factories.rend(); ++it)
		{
			if (it->instance) it->factory->ReleaseModuleInstance(it->instance);
		}
		m_Factories.clear();
		m_Instances.clear();
		m_Modules.clear([this](auto const&, auto& module)
		{
			if (module) module->Shutdown(this);
		});
		CA_ASSERT_BREAK(m_Instances.empty(), "instance container is not empty");
	}

	void CAModuleManager::AddModule(cacore::PathHash const& modulePath)
	{
		if (!m_RegistrationOpen) throw std::logic_error("Module registration has closed");
		try
		{
			// Commit storage before loading code. Even if TryInit throws after
			// registering a factory, the DLL stays owned until teardown.
			m_Modules.get_or_create(modulePath, [](auto const&) { return std::optional<CAModule>{}; },
				[&](auto& entry) { entry->second.emplace(modulePath).TryInit(this); });
		}
		catch (...)
		{
			m_RegistrationOpen = false;
			throw;
		}
	}

	void CAModuleManager::LinkModules()
	{
		if (!m_RegistrationOpen) throw std::logic_error("Module manager cannot link again");
		m_RegistrationOpen = false;
		for (auto& slot : m_Factories)
		{
			// The reserved slot takes ownership before any name lookup or
			// registration callback can throw. The lookup table is non-owning.
			slot.instance = slot.factory->NewModuleInstance();
			if (!slot.instance) throw std::runtime_error("Module factory returned a null instance");
			AddInstance(slot.factory->GetInterfaceTypeName(), slot.factory->GetInstanceName(), slot.instance);
		}
		for (auto const& slot : m_Factories)
			slot.factory->LinkModuleInstance(this, slot.instance);

		m_Modules.for_each([this](auto const&, auto& module)
		{
			module->TryLink(this);
		});
	}

	void* CAModuleManager::GetInstance(cacore::NameHash const& typeName)
	{
		auto pList = m_Instances.try_get(typeName);
		if (pList != nullptr && !pList->empty())
		{
			return pList->begin()->second;
		}
		return nullptr;
	}
	void* CAModuleManager::GetInstance(cacore::NameHash const& typeName, cacore::NameHash const& instanceName)
	{
		auto pList = m_Instances.try_get(typeName);
		if (pList != nullptr)
		{
			auto ppInst = pList->try_get(instanceName);
			if (ppInst != nullptr)
			{
				return *ppInst;
			}
		}
		return nullptr;
	}
	void CAModuleManager::AddInstance(cacore::NameHash const& typeName, cacore::NameHash const& instanceName, void* instancePtr)
	{
		CA_LOG("Add Instance: {} - {}:[{}]", typeName, instanceName, instancePtr);
		auto typeList = m_Instances.get_or_create(typeName, [](auto const&)->castl::shared_dic<cacore::NameHash, void*> { return {}; });
		typeList->second.get_or_create(instanceName, [&](auto const&)-> void* {return instancePtr; });
	}
	void CAModuleManager::RemoveInstance(cacore::NameHash const& typeName, cacore::NameHash const& instanceName)
	{
		auto pList = m_Instances.try_get(typeName);
		if (pList != nullptr)
		{
			pList->try_erase(instanceName);
		}
	}

	void CAModuleManager::AddFactory(cacore::IModuleFactory* pFactory)
	{
		if (!m_RegistrationOpen) throw std::logic_error("Module registration has closed");
		CA_LOG("Add Factory: {} - {}", pFactory->GetInterfaceTypeName(), pFactory->GetInstanceName());
		m_Factories.push_back({pFactory});
	}

}