#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#include <utility>

namespace cawindow
{
	class IWindow;
	// Values shared with the desktop input adapter in GameSession.cs.
	enum class InputSource { Platform, Keyboard, Mouse };
	enum class InputKind { Key, Character, Move, Button, Wheel, Enter, Focus, Compose, Commit, Cancel };
	struct WindowEvent
	{
		InputKind kind{};
		uint64_t windowId{}, sequence{}, textEpoch{};
		int key{}, scan{}, action{}, mods{}, physicalKey{};
		float x{}, y{}, dx{}, dy{};
		std::u16string text;
		int caret{};
		int selectionBegin{-1}, selectionEnd{-1};
		InputSource source{InputSource::Platform};
	};

	class WindowEvents
	{
	public:
		void Push(uint64_t id, WindowEvent event)
		{
			switch (event.kind)
			{
			case InputKind::Key: case InputKind::Character: event.source = InputSource::Keyboard; break;
			case InputKind::Move: case InputKind::Button: case InputKind::Wheel: case InputKind::Enter:
				event.source = InputSource::Mouse; break;
			default: break;
			}
			event.windowId = id;
			event.sequence = ++sequence_;
			pending_.push_back(std::move(event));
		}
		std::vector<WindowEvent> Take() { return std::exchange(pending_, {}); }
	private:
		uint64_t sequence_{};
		std::vector<WindowEvent> pending_;
	};

	// Only the owner of a viewport consumes this stream; legacy callbacks remain independent.
	class WindowInputSink
	{
	public:
		virtual void OnWindowInput(IWindow* source, WindowEvent const& event) = 0;
		virtual bool OwnsComposition(IWindow* source) const = 0;
		virtual bool WantsTextInput(IWindow* source) const { return OwnsComposition(source); }
	protected:
		~WindowInputSink() = default;
	};
	class WindowInputEndpoint
	{
	public:
		virtual void QueueInput(WindowEvent event) = 0;
		// Isolates this window from OS platform input/focus callbacks and polls routed synthetic state instead.
		virtual void SetSyntheticInputIsolated(bool enabled) = 0;
		virtual bool IsSyntheticInputIsolated() const = 0;
		WindowInputSink* inputSink{};
		uint64_t textEpoch{};
	protected:
		~WindowInputEndpoint() = default;
	};

	// The low bit is held state. Independent readers compare their own cursors.
	class ButtonTransitions
	{
	public:
		void Set(bool down)
		{
			// The platform event pump is the single writer.
			if (((Count() & 1u) != 0) != down) count_.fetch_add(1, std::memory_order_relaxed);
		}
		uint32_t Count() const { return count_.load(std::memory_order_relaxed); }
	private:
		std::atomic<uint32_t> count_{};
	};

	// Pointer capture survives leaving a content rectangle. Keyboard ownership persists on hover.
	class PanelInputRoute
	{
	public:
		bool focused() const { return focused_; }
		bool captured() const { return buttons_ != 0; }
		bool Button(int button, bool down, bool hit)
		{
			if (button < 0 || button > 7) return false;
			unsigned mask = 1u << button;
			if (down)
			{
				bool ours = captured() || hit;
				focused_ = ours;
				if (ours) buttons_ |= mask;
				return ours;
			}
			bool ours = (buttons_ & mask) != 0;
			buttons_ &= ~mask;
			return ours;
		}
		bool Cancel()
		{
			bool active = focused_ || captured();
			focused_ = false;
			buttons_ = 0;
			return active;
		}
	private:
		bool focused_{};
		unsigned buttons_{};
	};
}
