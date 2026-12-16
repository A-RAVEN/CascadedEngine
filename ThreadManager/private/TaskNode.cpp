#include "pch.h"
#include "TaskNode.h"
#include <CACore/header/DebugUtils.h>
#include "ThreadManager_Impl.h"

namespace thread_management
{
	namespace
	{
		struct ActiveScope
		{
			TaskScheduler_Impl* scheduler;
			ActiveScope* previous;
		};
		thread_local ActiveScope* active = nullptr;
	}

	void TaskNode::SetOwner(TaskBaseObject* owner)
	{
		m_Owner = owner;
		m_Scope = dynamic_cast<TaskScheduler_Impl*>(owner);
		m_CurrentFrame = owner->GetCurrentFrame();
	}

	bool TaskNode::WaitingOnSelf(const TaskScheduler_Impl* scope)
	{
		for (auto* call = active; call; call = call->previous)
			if (call->scheduler && call->scheduler->Includes(scope)) return true;
		return false;
	}

	bool TaskNode::Skipped() const noexcept
	{
		return !m_MustRun && (m_Blocked.load() || (m_Scope && m_Scope->CancellationRequested()));
	}

	TaskNode::TaskNode(ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator)
		: m_OwningManager(owningManager)
		, m_Allocator(allocator)
	{
		Release_Internal();
	}
	void TaskNode::SatisfyPrerequisite()
	{
		uint32_t remainCounter = --m_PendingDependsOnTaskCount;
		if (remainCounter == 0)
		{
			try { m_OwningManager->EnqueueTaskNode(this); }
			catch (...)
			{
				// A failed insertion never transfers ownership to a queue.
				if (m_Scope) m_Scope->RecordFailure(std::current_exception());
				m_Blocked = true;
				Run();
			}
		}
	}
	void TaskNode::Name_Internal(const cacore::NameHash& name)
	{
		m_Name = name;
	}
	void TaskNode::WaitEvent_Internal(const cacore::NameHash& name)
	{
		m_EventName = name;
	}
	void TaskNode::SignalEvent_Internal(const cacore::NameHash& name)
	{
		m_SignalEventName = name;
	}
	void TaskNode::DependsOn_Internal(TaskNode* dependsOnNode)
	{
		CA_ASSERT(dependsOnNode->m_Owner == m_Owner, "Dependency Is Valid For Nodes Under Same Owner");
		dependsOnNode->m_Successors.push_back(this);
		++m_PendingDependsOnTaskCount;
	}
	bool TaskNode::RunOnMainThread() const
	{
		return m_ThreadKey == CThreadManager::MainThreadName();
	}
	void TaskNode::ReleaseSelf()
	{
		m_Allocator->Release(dynamic_cast<TaskBase*>(this));
	}
	void TaskNode::Release_Internal()
	{
		m_Owner = nullptr;
		m_Scope = nullptr;
		m_MustRun = false;
		m_Blocked = false;
		m_Running.store(TaskNodeState::eInvalid, castl::memory_order_release);
		m_PendingDependsOnTaskCount.store(0, castl::memory_order_release);
		m_Name = CANAME("None");
		m_EventName.Reset();
		m_SignalEventName.Reset();
		m_ThreadKey = CThreadManager::CommonTaskName();
		m_CurrentFrame = 0;
		m_Successors.clear();
	}
	void TaskNode::Run()
	{
		ActiveScope call{m_Scope, active};
		active = &call;
		try
		{
			if (!Skipped()) Execute_Internal();
		}
		catch (...)
		{
			m_Blocked = true;
			if (m_Scope) m_Scope->RecordFailure(std::current_exception());
			else CA_LOG_ERR("ThreadManager setup task failed");
		}
		const bool success = !m_Blocked.load() && !Skipped();
		for (auto* successor : m_Successors)
		{
			if (!success) successor->m_Blocked = true;
			successor->SatisfyPrerequisite();
		}
		if (success && m_SignalEventName.Valid())
			m_OwningManager->SignalEvent(m_SignalEventName, m_CurrentFrame);
		// The final notification can destroy the owner. Retire captures first.
		auto* owner = m_Owner.load();
		ReleaseSelf();
		active = call.previous;
		owner->NotifyChildNodeFinish(nullptr);
	}
}

