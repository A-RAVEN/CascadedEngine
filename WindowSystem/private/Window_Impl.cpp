#include "Window_Impl.h"
#include "WindowSystem_Impl.h"
#include <commctrl.h>
#include <imm.h>

namespace cawindow
{
	// The HWND subclass handles only the OSR text client. GLFW retains normal ImGui character handling.
	static std::u16string CompositionText(HIMC context, DWORD index)
	{
		LONG bytes = ImmGetCompositionStringW(context, index, nullptr, 0);
		if (bytes <= 0) return {};
		std::u16string value(bytes / sizeof(char16_t), u'\0');
		ImmGetCompositionStringW(context, index, value.data(), bytes);
		return value;
	}

	static LRESULT CALLBACK InputProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l,
		UINT_PTR id, DWORD_PTR data)
	{
		auto* window = reinterpret_cast<WindowImpl*>(data);
		if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, InputProcedure, id);
		if (message == WM_SETFOCUS)
		{
			window->SyncImeState();
		}
		if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN)
		{
			// GLFW clears its key state at focus loss. Windows still distinguishes an
			// auto-repeat after refocus from a fresh physical press in bit 30.
			bool previous = std::exchange(window->dispatchingKeyRepeat, (l & (LPARAM(1) << 30)) != 0);
			auto result = DefSubclassProc(hwnd, message, w, l);
			window->dispatchingKeyRepeat = previous;
			return result;
		}
		if (!window->externalComposition()) return DefSubclassProc(hwnd, message, w, l);
		if (message == WM_IME_SETCONTEXT)
			return DefSubclassProc(hwnd, message, w, l & ~ISC_SHOWUICOMPOSITIONWINDOW);
		if (message == WM_IME_STARTCOMPOSITION) return 0;
		if (message == WM_IME_ENDCOMPOSITION)
		{
			window->QueueInput({InputKind::Cancel});
			return 0;
		}
		if (message == WM_IME_COMPOSITION)
		{
			HIMC context = ImmGetContext(hwnd);
			if (!context) return DefSubclassProc(hwnd, message, w, l);
			if (l & GCS_RESULTSTR)
			{
				WindowEvent commit{InputKind::Commit};
				commit.text = CompositionText(context, GCS_RESULTSTR);
				window->QueueInput(std::move(commit));
			}
			if (l & (GCS_COMPSTR | GCS_CURSORPOS | GCS_COMPATTR))
			{
				WindowEvent edit{InputKind::Compose};
				edit.text = CompositionText(context, GCS_COMPSTR);
				edit.caret = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
				std::vector<BYTE> attributes(edit.text.size());
				LONG count = ImmGetCompositionStringW(context, GCS_COMPATTR, attributes.data(), static_cast<DWORD>(attributes.size()));
				for (LONG i = 0; i < count && i < static_cast<LONG>(attributes.size()); ++i)
				{
					if (attributes[i] == ATTR_TARGET_CONVERTED || attributes[i] == ATTR_TARGET_NOTCONVERTED)
					{
						if (edit.selectionBegin < 0) edit.selectionBegin = i;
						edit.selectionEnd = i + 1;
					}
					else if (edit.selectionBegin >= 0) break;
				}
				window->QueueInput(std::move(edit));
			}
			ImmReleaseContext(hwnd, context);
			return 0; // DefWindowProc would translate the result into duplicate WM_IME_CHAR/WM_CHAR.
		}
		if (message == WM_IME_CHAR) return 0;
		return DefSubclassProc(hwnd, message, w, l);
	}

	void WindowImpl::QueueInput(WindowEvent event)
	{
		if (!m_WindowSystem) return;
		event.textEpoch = textEpoch;
		m_WindowSystem->inputEvents.Push(inputId, std::move(event));
	}

	void WindowImpl::SetSyntheticInputIsolated(bool enabled)
	{
		m_SyntheticInputIsolated = enabled;
		m_SyntheticKeys.fill(false);
		m_SyntheticMouseButtons.fill(false);
		for (auto& key : keys_) key.Set(false);
		for (auto& btn : mouseButtons_) btn.Set(false);
		if (enabled)
		{
			inputFocused_ = true;
			WindowEvent focusEv{ InputKind::Focus };
			focusEv.action = 1;
			QueueInput(std::move(focusEv));
		}
		else
		{
			inputFocused_ = GetWindowFocus();
		}
	}

	void WindowImpl::SyncImeState()
	{
#if defined(_WIN32) || defined(_WIN64)
		if (!m_Win32Window) return;
		bool const wantIme = inputSink && (inputSink->OwnsComposition(this) || inputSink->WantsTextInput(this));
		if (wantIme == m_ImeEnabled) return;
		m_ImeEnabled = wantIme;
		::ImmAssociateContextEx(m_Win32Window, nullptr, wantIme ? IACE_DEFAULT : 0);
#endif
	}

	void WindowImpl::DispatchInput(WindowEvent const& event)
	{
		if ((event.kind == InputKind::Compose || event.kind == InputKind::Cancel || event.kind == InputKind::Commit) &&
			event.textEpoch != textEpoch) return;
		if (event.kind == InputKind::Focus)
		{
			inputFocused_ = event.action != 0;
			if (!inputFocused_)
			{
				for (auto& key : keys_) key.Set(false);
				for (auto& btn : mouseButtons_) btn.Set(false);
				m_SyntheticKeys.fill(false);
				m_SyntheticMouseButtons.fill(false);
			}
		}
		if (event.kind == InputKind::Move || event.kind == InputKind::Button || event.kind == InputKind::Wheel)
		{
			m_SyntheticMouseX = event.x;
			m_SyntheticMouseY = event.y;
		}
		if (inputSink)
		{
			inputSink->OnWindowInput(this, event);
			SyncImeState();
		}
		if (inputFocused_ && event.source == InputSource::Keyboard && event.kind == InputKind::Key && event.physicalKey >= 0 &&
			event.physicalKey <= GLFW_KEY_LAST && event.action != GLFW_REPEAT)
		{
			bool const pressed = (event.action == GLFW_PRESS);
			keys_[event.physicalKey].Set(pressed);
			m_SyntheticKeys[event.physicalKey] = pressed;
		}
		if (event.source == InputSource::Mouse && event.kind == InputKind::Button && event.key >= 0 &&
			event.key <= GLFW_MOUSE_BUTTON_LAST)
		{
			if (event.action == GLFW_RELEASE)
			{
				mouseButtons_[event.key].Set(false);
				m_SyntheticMouseButtons[event.key] = false;
			}
			else if (event.action == GLFW_PRESS && (inputFocused_ || GetWindowFocus()))
			{
				mouseButtons_[event.key].Set(true);
				m_SyntheticMouseButtons[event.key] = true;
			}
		}
	}

	void WindowImpl::Initialize(WindowSystem* windowSystem, castl::string const& windowName, int initialWidth, int initialHeight, bool visible, bool focused, bool decorate, bool floating)
	{
		m_WindowSystem = windowSystem;
		m_WindowName = windowName;
		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		glfwWindowHint(GLFW_VISIBLE, visible);
		glfwWindowHint(GLFW_FOCUSED, focused);
		glfwWindowHint(GLFW_FOCUS_ON_SHOW, false);
		glfwWindowHint(GLFW_DECORATED, decorate);
		glfwWindowHint(GLFW_FLOATING, floating);
		m_Window = glfwCreateWindow(initialWidth, initialHeight, m_WindowName.c_str(), nullptr, nullptr);
		glfwSetWindowUserPointer(m_Window, this);

#if defined(_WIN32) || defined(_WIN64)
		m_Win32Window = glfwGetWin32Window(m_Window);
		if (visible && !focused && m_Win32Window)
		{
			::SetWindowPos(m_Win32Window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		}
		inputFocused_ = GetWindowFocus();
		SetWindowSubclass(m_Win32Window, InputProcedure, 1, reinterpret_cast<DWORD_PTR>(this));
		SyncImeState();
#endif
	}

	void WindowImpl::Release()
	{
		// L1-idempotence / Design D2: a second Release() must not glfwDestroyWindow(nullptr).
		if (!m_Window)
			return;

		// Design D2: the d3d12 teardown UAF (Rax=0xDDD, freed std::function) is NOT caused by this
		// destroy call — vendored GLFW 3.4 already removes every callback via
		// memset(&window->callbacks, 0, ...) before _glfwDestroyWindowWin32 (src/window.c). The event
		// is delivered by a concurrent non-destroy window op (SetWindowPos/SetWindowSize -> WM_ACTIVATE
		// -> focus) on a window that outlives the WindowSystem, deref'ing the freed s_WindowSystem.
		// The load-bearing fixes are: ~WindowSystem() nulls s_WindowSystem, and every GLFW callback
		// guards `WindowSystem* ws = s_WindowSystem; if (ws && ws->m_Xxx)`. No event is dispatched to
		// a freed std::function member because ws is null there. Idempotence still guards the destroy.
		RemoveWindowSubclass(m_Win32Window, InputProcedure, 1);
		glfwDestroyWindow(m_Window);
		m_Window = nullptr;
	}

	void WindowImpl::CloseWindow()
	{
		SetWindowName("Closing...");
		glfwSetWindowShouldClose(m_Window, GLFW_TRUE);
	}
	bool WindowImpl::WindowShouldClose() const
	{
		return glfwWindowShouldClose(m_Window) == GLFW_TRUE;
	}
	void WindowImpl::ShowWindow()
	{
		glfwShowWindow(m_Window);
	}
	void WindowImpl::SetWindowPos(int inX, int inY)
	{
		glfwSetWindowPos(m_Window, inX, inY);
	}
	void WindowImpl::GetWindowPos(int& outX, int& outY) const
	{
		glfwGetWindowPos(m_Window, &outX, &outY);
	}
	void WindowImpl::SetWindowSize(int width, int height)
	{
		glfwSetWindowSize(m_Window, width, height);
	}
	void WindowImpl::GetWindowSize(int& outX, int& outY) const
	{
		glfwGetWindowSize(m_Window, &outX, &outY);
	}
	void WindowImpl::Focus()
	{
		if (m_WindowSystem && m_WindowSystem->IsNoActivateMode())
		{
			if (m_SyntheticInputIsolated)
			{
				WindowEvent focusEv{ InputKind::Focus };
				focusEv.action = 1;
				QueueInput(std::move(focusEv));
			}
			return;
		}
		glfwFocusWindow(m_Window);
	}
	bool WindowImpl::GetWindowFocus() const
	{
		if (m_SyntheticInputIsolated)
			return inputFocused_;
		int focused = glfwGetWindowAttrib(m_Window, GLFW_FOCUSED);
		return focused != 0;
	}
	bool WindowImpl::GetWindowMinimized() const
	{
#if defined(_WIN32) || defined(_WIN64)
		if (m_Win32Window && ::IsIconic(m_Win32Window))
			return true;
#endif
		return m_Window && glfwGetWindowAttrib(m_Window, GLFW_ICONIFIED) != 0;
	}
	void WindowImpl::SetWindowName(castl::string const& name)
	{
		m_WindowName = name;
		glfwSetWindowTitle(m_Window, m_WindowName.c_str());
	}
	castl::string_view WindowImpl::GetWindowName() const
	{
		return m_WindowName;
	}
	void WindowImpl::SetWindowAlpha(float alpha)
	{
		glfwSetWindowOpacity(m_Window, alpha);
	}
	float WindowImpl::GetDpiScale() const
	{
		if (!m_Window) return 1.0f;
		float xScale = 1.0f, yScale = 1.0f;
		glfwGetWindowContentScale(m_Window, &xScale, &yScale);
		if (xScale > 0.0f) return xScale;
		if (yScale > 0.0f) return yScale;
		return 1.0f;
	}
	IWindowSystem* WindowImpl::GetWindowSystem()
	{
		return m_WindowSystem;
	}

	bool WindowImpl::GetKeyState(int keycode, int state) const
	{
		if (m_SyntheticInputIsolated)
		{
			if (keycode < 0 || keycode > GLFW_KEY_LAST) return state == GLFW_RELEASE;
			bool down = m_SyntheticKeys[keycode];
			return state == GLFW_PRESS ? down : (state == GLFW_RELEASE ? !down : false);
		}
		return glfwGetKey(m_Window, keycode) == state;
	}

	float WindowImpl::GetMouseX() const
	{
		if (m_SyntheticInputIsolated) return m_SyntheticMouseX;
		double x, y;
		glfwGetCursorPos(m_Window, &x, &y);
		return static_cast<float>(x);
	}

	float WindowImpl::GetMouseY() const
	{
		if (m_SyntheticInputIsolated) return m_SyntheticMouseY;
		double x, y;
		glfwGetCursorPos(m_Window, &x, &y);
		return static_cast<float>(y);
	}

	bool WindowImpl::IsKeyDown(int keycode) const
	{
		if (m_SyntheticInputIsolated)
			return keycode >= 0 && keycode <= GLFW_KEY_LAST && m_SyntheticKeys[keycode];
		auto state = glfwGetKey(m_Window, keycode);
		return state == GLFW_PRESS || state == GLFW_REPEAT;
	}

	bool WindowImpl::IsKeyTriggered(int keycode) const
	{
		if (m_SyntheticInputIsolated)
			return keycode >= 0 && keycode <= GLFW_KEY_LAST && m_SyntheticKeys[keycode];
		auto state = glfwGetKey(m_Window, keycode);
		return state == GLFW_PRESS;
	}

	bool WindowImpl::IsMouseDown(int mousecode) const
	{
		if (m_SyntheticInputIsolated)
			return mousecode >= 0 && mousecode <= GLFW_MOUSE_BUTTON_LAST && m_SyntheticMouseButtons[mousecode];
		auto state = glfwGetMouseButton(m_Window, mousecode);
		return state == GLFW_PRESS;
	}

	bool WindowImpl::IsMouseUp(int mousecode) const
	{
		if (m_SyntheticInputIsolated)
			return mousecode < 0 || mousecode > GLFW_MOUSE_BUTTON_LAST || !m_SyntheticMouseButtons[mousecode];
		auto state = glfwGetMouseButton(m_Window, mousecode);
		return state == GLFW_RELEASE;
	}

	void* WindowImpl::GetNativeWindowHandle()
	{
#if defined(_WIN32) || defined(_WIN64)
		return &m_Win32Window;
#endif
		return nullptr;
	}
}
