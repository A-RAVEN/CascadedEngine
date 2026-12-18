#pragma once
#include <CAWindow/WindowInput.h>

namespace cawindow
{
	// Native OSR adapter. Coordinates are pixels in the source HWND's client space.
	class IEmbeddedViewInput
	{
	public:
		virtual int32_t ViewId() const = 0;
		virtual void SetViewVisible(bool visible) = 0;
		virtual void SetInputFocus(void* hwnd) = 0;
		virtual void SetInputBounds(float x, float y, float width, float height) = 0;
		virtual void SendWindowInput(cawindow::WindowEvent const& event) = 0;
	protected:
		~IEmbeddedViewInput() = default;
	};
}
