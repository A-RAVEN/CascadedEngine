#pragma once
#include <CAWindow/WindowSystem.h>

namespace cawindow
{
	// C++ host-side read-only window enumeration contract (kept separate from CA_BIND IWindowSystem).
	class IWindowEnumeration
	{
	public:
		virtual ~IWindowEnumeration() = default;
		virtual castl::weak_ptr<IWindow> GetWindow(int index) const = 0;
	};
}
