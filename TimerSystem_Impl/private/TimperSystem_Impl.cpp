
#include <CATimer/Timer.h>
#include <CASTL/CAStack.h>
#include <CASTL/CAAtomic.h>
#include <CASTL/CAMutex.h>
#include <CASTL/CADeque.h>
#include <CASTL/CAString.h>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CAChrono.h>
#include <HashKeys.h>
#include <TimerSystemEditor/TimerSystem_Impl.h>
#include <DebugUtils.h>
#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>
#ifdef CA_TIMER_AUDIT
#include "TimerAudit.h"
#endif
namespace catimer
{
	struct TimerFrameHistories;
	class TimerSystem_Impl;

	constexpr uint32_t kMaxFrameCount = 10;

	struct TimerFrameHistories
	{
		struct ThreadFrameHistories
		{
#ifdef CA_TIMER_AUDIT
			size_t submissions = 0;
			size_t submittedEvents = 0;
#endif
			void PushFrameData(uint32_t frameID, uint32_t preserveFrameCount, FrameData const& frameData)
			{
#ifdef CA_TIMER_AUDIT
				++submissions;
				submittedEvents += frameData.m_EventRecords.size();
#endif
				m_FrameData.push_back(castl::make_pair(frameID, frameData));
				uint32_t firstFrame = frameID - (castl::min)(preserveFrameCount, frameID);
				while ((!m_FrameData.empty()) && m_FrameData.front().first < firstFrame)
				{
					m_FrameData.pop_front();
				}
			}
			castl::string m_ThreadName;
			castl::deque<castl::pair<uint32_t, FrameData>> m_FrameData;
		};

		void SubmitFrame(uint32_t threadID, uint32_t frameID, FrameData const& frameData)
		{
			castl::shared_lock<castl::shared_mutex> lock(m_Mutex);
			m_ThreadFrameHistories[threadID].PushFrameData(frameID, kMaxFrameCount, frameData);
		}

		void SetThreadName(uint32_t threadID, castl::string_view name)
		{
			castl::shared_lock<castl::shared_mutex> lock(m_Mutex);
			m_ThreadFrameHistories[threadID].m_ThreadName = name;
		}

		void GetThreadHistories(castl::vector<ThreadHistories>& outThreadHistories, uint32_t beginFrame, uint32_t frameCount)
		{
			castl::shared_lock<castl::shared_mutex> lock(m_Mutex);
			outThreadHistories.resize(m_ThreadFrameHistories.size());
			for (size_t threadID = 0; threadID < m_ThreadFrameHistories.size(); ++threadID)
			{
				auto& threadHistory = m_ThreadFrameHistories[threadID];
				auto& outThreadHistory = outThreadHistories[threadID];
				outThreadHistory.m_ThreadName = threadHistory.m_ThreadName;

				uint32_t frameCounter = beginFrame;
				for (auto& frameData : threadHistory.m_FrameData)
				{
					while (frameData.first > frameCounter)
					{
						++frameCounter;
						outThreadHistory.m_FrameData.emplace_back();
					}
					if (frameData.first == frameCounter)
					{
						++frameCounter;
						outThreadHistory.m_FrameData.push_back(frameData.second);
					}
				}
				while (frameCounter < beginFrame + frameCount)
				{
						++frameCounter;
					outThreadHistory.m_FrameData.emplace_back();
				}
			}
		}

		uint32_t RegiterThread()
		{
			castl::unique_lock<castl::shared_mutex> lock(m_Mutex);
			m_ThreadFrameHistories.emplace_back();
			return m_ThreadFrameHistories.size() - 1;
		}

		castl::shared_mutex m_Mutex;
		castl::vector<ThreadFrameHistories> m_ThreadFrameHistories;
	};


	class EventStack
	{
	public:
		struct EventData
		{
			EventHandle handle;
			TimerType::time_point beginTime;
		};

		void PushEvent(EventHandle const& inEvent)
		{
			m_EventStack.push(castl::make_pair( inEvent, m_Timer.now()));
		}
		void PopEvent(EventHandle const& eventHandle, FrameData& frameData)
		{
			uint32_t stackID = m_EventStack.size() - 1;
			castl::pair<EventHandle, TimerType::time_point> eventRecord = m_EventStack.top();
			m_EventStack.pop();
			CA_ASSERT(eventHandle == eventRecord.first, (castl::string("Handle Not Equal: [") + castl::string(eventHandle.name) + "];" + castl::string(eventRecord.first.name)));
			frameData.AddEvent(eventRecord.first, stackID, eventRecord.second, m_Timer.now());
		}
		TimerType m_Timer;
		castl::stack<castl::pair<EventHandle, TimerType::time_point>> m_EventStack;
	};

	class ThreadLocalStorage
	{
#ifdef CA_TIMER_AUDIT
		friend struct TimerAuditProbe;
		// First member is destroyed after the stack and event vector.
		struct Exit { ~Exit() { ++audit::destroyed; } } onExit;
#endif
	public:
		static ThreadLocalStorage& Get()
		{
			static thread_local ThreadLocalStorage tls{};
			return tls;
		}

		void SetName(TimerFrameHistories& inHistories, castl::string_view name)
		{
			m_Name = name;
			CheckInitialize(inHistories);
			inHistories.SetThreadName(m_ThreadID, name);
		}

		void EndEvent(EventHandle const& eventHandle, TimerFrameHistories& inHistories, uint32_t frameCount)
		{
			CheckInitialize(inHistories);
			UpdateFrameData(inHistories, frameCount);
			m_EventStack.PopEvent(eventHandle, m_FrameData);
		}

		void BeginEvent(EventHandle const& eventHandle)
		{
			m_EventStack.PushEvent(eventHandle);
		}


	private:

		void CheckInitialize(TimerFrameHistories& inHistories)
		{
			if (m_ThreadID < 0)
			{
				m_ThreadID = inHistories.RegiterThread();
			}
		}
		void UpdateFrameData(TimerFrameHistories& inHistories, uint32_t frameCount)
		{
			if (m_CurrentFrameCount < frameCount)
			{
				m_CurrentFrameCount = frameCount;
				inHistories.SubmitFrame(m_ThreadID, m_CurrentFrameCount, m_FrameData);
				m_FrameData.Clear();
			}
		}

		int32_t m_ThreadID = -1;
		uint32_t m_CurrentFrameCount = 0;
		EventStack m_EventStack{};
		FrameData m_FrameData{};
		castl::string m_Name = "";
		friend class TimerSystem_Impl;
	};

	struct EventHandlePool
	{
		EventHandle const& GetOrCreateEventHandle(cacore::NameHash const& eventKey)
		{
			{
				castl::shared_lock<castl::shared_mutex> lock(m_Mutex);
				auto found = m_EventHandles.find(eventKey);
				if (found != m_EventHandles.end())
				{
					return found->second;
				}
			}
			{
				castl::unique_lock<castl::shared_mutex> lock(m_Mutex);
				auto found = m_EventHandles.find(eventKey);
				if (found != m_EventHandles.end())
				{
					return found->second;
				}
				EventHandle newHandle{};
				newHandle.handleID = m_EventHandles.size();
				found = m_EventHandles.insert(castl::make_pair(eventKey, newHandle)).first;
				found->second.name = found->first.Get();
				return found->second;
			}
		}
		castl::shared_mutex m_Mutex;
		castl::unordered_map<cacore::NameHash, EventHandle> m_EventHandles;
	};

	struct FrameCounter
	{
		castl::shared_mutex m_Mutex;
		uint32_t m_CurrentCount = 0;
		castl::deque<TimerType::time_point> m_FrameBeginTimes;
		uint32_t CopyFrameBeginTimes(castl::vector<TimerType::time_point>& outFrameBeginTimes)
		{
			castl::shared_lock<castl::shared_mutex> lock(m_Mutex);
			outFrameBeginTimes.resize(m_FrameBeginTimes.size());
			castl::copy(m_FrameBeginTimes.begin(), m_FrameBeginTimes.end(), outFrameBeginTimes.begin());
			return m_CurrentCount;
		}
		uint32_t GetCurrentFrameCount()
		{
			castl::shared_lock<castl::shared_mutex> lock(m_Mutex);
			return m_CurrentCount;
		}
		void NextFrame()
		{
			castl::unique_lock<castl::shared_mutex> lock(m_Mutex);
			m_FrameBeginTimes.push_back(TimerType::now());
			while (m_FrameBeginTimes.size() > kMaxFrameCount)
			{
				m_FrameBeginTimes.pop_front();
			}
			++m_CurrentCount;
		}
	};

	class TimerSystem_Impl : public TimerSystem, public TimerSystem_Editor
	{
#ifdef CA_TIMER_AUDIT
		friend struct TimerAuditProbe;
#endif
	public:
		// D5': null the global pointer when the instance gCPUTimer actually points at is
		// destroyed. Two instances exist (static g_TimerSystem_Impl below + the factory
		// heap instance created by LinkModules); the ==this guard nulls only the one being
		// destroyed so the other (still valid) instance is left untouched. Without this,
		// gCPUTimer dangles after the heap instance is released and any later CPUTimerScope
		// from a shutting-down worker thread virtual-calls into freed memory.
		~TimerSystem_Impl()
		{
			if (GetGlobalTimerSystem() == this)
			{
				SetGlobalTimerSystem(nullptr);
			}
		}

		// 通过 TimerSystem_Editor 继承
		virtual TimerData QueryHistories() override
		{
			TimerData result{};
			uint32_t endFrameCount = m_FrameCounter.CopyFrameBeginTimes(result.frameBeginTimes);
			result.startFrame = endFrameCount - result.frameBeginTimes.size();
			m_FrameHistories.GetThreadHistories(result.outThreadHistories, result.startFrame, result.frameBeginTimes.size() - 1);
			return result;
		}

		// 通过 TimerSystem 继承
		void SetThreadName(const char* pName) override
		{
			ThreadLocalStorage::Get().SetName(m_FrameHistories, pName);
		}

		void BeginEvent(const char* pName, const char* pFilePath, uint32_t lineNumber) override
		{
			auto& eventHandle = m_EventHandlePool.GetOrCreateEventHandle(pName);
			ThreadLocalStorage::Get().BeginEvent(eventHandle);
		}

		void EndEvent(const char* pName) override
		{
			auto& eventHandle = m_EventHandlePool.GetOrCreateEventHandle(castl::string{ pName });
			ThreadLocalStorage::Get().EndEvent(eventHandle, m_FrameHistories, m_FrameCounter.GetCurrentFrameCount());
		}
		
		void NewFrame() override
		{
			m_FrameCounter.NextFrame();
		}

		void CheckInitializeThread()
		{
			auto& tls = ThreadLocalStorage::Get();
			if (tls.m_ThreadID >= 0)
				return;
		}
	private:
		FrameCounter m_FrameCounter;

		TimerFrameHistories m_FrameHistories;

		EventHandlePool m_EventHandlePool;
	};

	TimerSystem_Impl g_TimerSystem_Impl;

	TimerSystem_Editor& GetTimerSystemEditor()
	{
		return g_TimerSystem_Impl;
	}
	void InitTimerSystem()
	{
		SetGlobalTimerSystem(&g_TimerSystem_Impl);
		TIMER_NEWFRAME();
	}
}

CA_MODULE_INSTANCE(catimer::TimerSystem, catimer::TimerSystem_Impl, CATimer);
#ifdef CA_TIMER_AUDIT
#include "TimerAuditProbe.inl"
#endif
