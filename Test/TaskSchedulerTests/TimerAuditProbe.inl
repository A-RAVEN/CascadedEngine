// Included only in TimerAudit's private build of the legacy timer.
namespace catimer
{
    struct TimerAuditProbe
    {
        static audit::Snapshot read(TimerSystem* service)
        {
            auto& tls = ThreadLocalStorage::Get(); // Owner thread only.
            auto& events = tls.m_FrameData.m_EventRecords;
            audit::Snapshot s{tls.m_ThreadID, tls.m_CurrentFrameCount, events.size(), events.capacity()};
            if (service && s.thread >= 0)
            {
                auto& histories = static_cast<TimerSystem_Impl*>(service)->m_FrameHistories;
                // The legacy writer uses shared_lock, so readers must take exclusive ownership.
                castl::unique_lock lock(histories.m_Mutex);
                auto& row = histories.m_ThreadFrameHistories.at(s.thread);
                s.submissions = row.submissions;
                s.published = row.submittedEvents;
                for (auto& frame : row.m_FrameData)
                    s.history += frame.second.m_EventRecords.size();
            }
            return s;
        }

        static size_t count(TimerSystem* service)
        {
            if (!service) return 0;
            auto& pool = static_cast<TimerSystem_Impl*>(service)->m_EventHandlePool;
            castl::shared_lock lock(pool.m_Mutex);
            return pool.m_EventHandles.size();
        }
    };
}

audit::Snapshot audit::local(catimer::TimerSystem* service) { return catimer::TimerAuditProbe::read(service); }
size_t audit::names(catimer::TimerSystem* service) { return catimer::TimerAuditProbe::count(service); }
catimer::TimerSystem* audit::editor()
{
    return static_cast<catimer::TimerSystem_Impl*>(&catimer::GetTimerSystemEditor());
}
