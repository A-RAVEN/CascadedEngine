#pragma once
#include <CAWindow/WindowSystem.h>
#include "GLFWInclude.h"
#include <array>
#include <CAWindow/WindowInput.h>

namespace cawindow
{
	class WindowSystem;
	class WindowImpl : public IWindow, public WindowInputEndpoint
	{
	public:
		uint64_t inputId{};
		bool dispatchingKeyRepeat{};
		int modifiers{};
		void QueueInput(WindowEvent event) override;
		void SetSyntheticInputIsolated(bool enabled) override;
		bool IsSyntheticInputIsolated() const override { return m_SyntheticInputIsolated; }
		void DispatchInput(WindowEvent const& event);
		void SyncImeState();
		bool externalComposition() { return inputSink && inputSink->OwnsComposition(this); }
	private:
		std::array<ButtonTransitions, GLFW_KEY_LAST + 1> keys_{};
		std::array<ButtonTransitions, GLFW_MOUSE_BUTTON_LAST + 1> mouseButtons_{};
		bool inputFocused_{};
		bool m_SyntheticInputIsolated{};
		float m_SyntheticMouseX{};
		float m_SyntheticMouseY{};
		std::array<bool, GLFW_KEY_LAST + 1> m_SyntheticKeys{};
		std::array<bool, GLFW_MOUSE_BUTTON_LAST + 1> m_SyntheticMouseButtons{};
		uint32_t GetKeyTransitionCount(int source, int key) const override
		{
			if (source == static_cast<int>(InputSource::Keyboard) && key >= 0 && key <= GLFW_KEY_LAST)
				return keys_[key].Count();
			if (source == static_cast<int>(InputSource::Mouse) && key >= 0 && key <= GLFW_MOUSE_BUTTON_LAST)
				return mouseButtons_[key].Count();
			return 0;
		}
		void Initialize(WindowSystem* windowSystem
			, castl::string const& windowName
			, int initialWidth
			, int initialHeight
			, bool visible
			, bool focused
			, bool decorate
			, bool floating);
		void Release();

		// 通过 IWindow 继承
		void CloseWindow() override;
		bool WindowShouldClose() const override;
		void ShowWindow() override;
		void SetWindowPos(int inX, int inY) override;
		void GetWindowPos(int& outX, int& outY) const override;
		void SetWindowSize(int width, int height) override;
		void GetWindowSize(int& outX, int& outY) const override;
		void Focus() override;
		bool GetWindowFocus() const override;
		bool GetWindowMinimized() const override;
		void SetWindowName(castl::string const& name) override;
		castl::string_view GetWindowName() const override;
		void SetWindowAlpha(float alpha) override;
		float GetDpiScale() const override;
		IWindowSystem* GetWindowSystem() override;
		bool GetKeyState(int keycode, int state) const override;
		float GetMouseX() const override;
		float GetMouseY() const override;
		bool IsKeyDown(int keycode) const override;
		bool IsKeyTriggered(int keycode) const override;
		bool IsMouseDown(int mousecode) const override;
		bool IsMouseUp(int mousecode) const override;
	private:
		friend class glfwContext;
		friend class WindowSystem;
		WindowSystem* m_WindowSystem;
		castl::string m_WindowName;
		GLFWwindow* m_Window = nullptr;

		// 通过 IWindow 继承
		void* GetNativeWindowHandle() override;
#if defined(_WIN32) || defined(_WIN64)
		HWND m_Win32Window;
		bool m_ImeEnabled{true};
#endif
	};
}
