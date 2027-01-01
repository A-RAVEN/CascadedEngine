#pragma once
#include <CAWindow/WindowSystem.h>

namespace cawindow
{
	// C++ host-side window management contract (kept separate from CA_BIND IWindowSystem).
	class IWindowEnumeration
	{
	public:
		virtual ~IWindowEnumeration() = default;
		virtual castl::weak_ptr<IWindow> GetWindow(int index) const = 0;
		// When enabled, all newly created windows open without stealing OS foreground focus.
		virtual void SetNoActivateMode(bool enabled) = 0;
		virtual bool IsNoActivateMode() const = 0;
	};
}
