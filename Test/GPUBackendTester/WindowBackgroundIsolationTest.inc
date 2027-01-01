namespace window_background_isolation_test
{
	static void Require(bool cond, std::string const& msg)
	{
		if (!cond)
		{
			throw std::runtime_error("TestWindowBackgroundIsolation: " + msg);
		}
	}

	static void RunWindowBackgroundIsolation(TestContext& ctx)
	{
		Require(ctx.pWindowSystem != nullptr, "WindowSystem is null");
		auto* windowEnum = dynamic_cast<cawindow::IWindowEnumeration*>(ctx.pWindowSystem);
		Require(windowEnum != nullptr, "WindowSystem does not implement IWindowEnumeration");

		HWND const fgBefore = ::GetForegroundWindow();
		windowEnum->SetNoActivateMode(true);
		castl::shared_ptr<cawindow::IWindow> win;
		try
		{
			win = ctx.pWindowSystem->NewWindow(480, 320, "BgIsolationTest", true).lock();
			Require(bool(win), "failed to create non-activating window");

			HWND hwnd = nullptr;
			if (auto* hp = static_cast<HWND*>(win->GetNativeWindowHandle())) hwnd = *hp;
			Require(hwnd != nullptr, "native HWND is null");
			if (fgBefore != nullptr)
			{
				HWND const fgAfter = ::GetForegroundWindow();
				Require(fgAfter != hwnd, "SetNoActivateMode(true) window stole OS foreground focus");
			}

			auto* endpoint = dynamic_cast<cawindow::WindowInputEndpoint*>(win.get());
			Require(endpoint != nullptr, "window does not implement WindowInputEndpoint");
			endpoint->SetSyntheticInputIsolated(true);
			Require(endpoint->IsSyntheticInputIsolated(), "IsSyntheticInputIsolated() must be true");

			// Inject synthetic Focus(true) + Move(120, 80) + Key('W' down) + Button(left down).
			{
				cawindow::WindowEvent focusEv{ cawindow::InputKind::Focus };
				focusEv.action = 1;
				endpoint->QueueInput(std::move(focusEv));

				cawindow::WindowEvent moveEv{ cawindow::InputKind::Move };
				moveEv.x = 120.0f;
				moveEv.y = 80.0f;
				endpoint->QueueInput(std::move(moveEv));

				cawindow::WindowEvent keyEv{ cawindow::InputKind::Key };
				keyEv.key = 'W';
				keyEv.physicalKey = 'W';
				keyEv.action = 1;
				endpoint->QueueInput(std::move(keyEv));

				cawindow::WindowEvent btnEv{ cawindow::InputKind::Button };
				btnEv.key = 0;
				btnEv.action = 1;
				btnEv.x = 120.0f;
				btnEv.y = 80.0f;
				endpoint->QueueInput(std::move(btnEv));
			}
			ctx.pWindowSystem->UpdateSystem();

			Require(win->GetWindowFocus(), "synthetic Focus(true) did not set GetWindowFocus()");
			Require(win->IsKeyDown('W'), "synthetic Key('W' down) did not set IsKeyDown('W')");
			Require(win->IsMouseDown(0), "synthetic Button(0 down) did not set IsMouseDown(0)");
			uint32_t const keyTransAfterDown = win->GetKeyTransitionCount(1, 'W');
			uint32_t const btnTransAfterDown = win->GetKeyTransitionCount(2, 0);
			Require(keyTransAfterDown >= 1u && (keyTransAfterDown & 1u) == 1u,
				"synthetic Key('W' down) ButtonTransitions odd check failed: " + std::to_string(keyTransAfterDown));
			Require(btnTransAfterDown >= 1u && (btnTransAfterDown & 1u) == 1u,
				"synthetic Button(0 down) ButtonTransitions odd check failed: " + std::to_string(btnTransAfterDown));
			float const mx = win->GetMouseX();
			float const my = win->GetMouseY();
			Require(std::abs(mx - 120.0f) < 1.0f && std::abs(my - 80.0f) < 1.0f,
				"synthetic Move(120,80) mismatch: got (" + std::to_string(mx) + "," + std::to_string(my) + ")");

			// OS interference while isolated: Win32 mouse/key/focus messages sent directly to HWND
			// MUST be rejected and leave synthetic focus, cursor, keys, and transition counters intact.
			LPARAM const keyADownLParam = static_cast<LPARAM>((::MapVirtualKeyW('A', MAPVK_VK_TO_VSC) << 16) | 1u);
			LPARAM const keyAUpLParam = static_cast<LPARAM>((::MapVirtualKeyW('A', MAPVK_VK_TO_VSC) << 16) | 0xC0000001u);
			::SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(15, 25));
			::SendMessageW(hwnd, WM_KEYDOWN, 'A', keyADownLParam);
			::SendMessageW(hwnd, WM_KILLFOCUS, 0, 0);
			ctx.pWindowSystem->UpdateSystem();

			Require(win->GetWindowFocus(), "OS WM_KILLFOCUS broke synthetic Focus(true) while isolated");
			Require(win->IsKeyDown('W'), "OS interference cleared synthetic Key('W') while isolated");
			Require(!win->IsKeyDown('A'), "OS WM_KEYDOWN('A') leaked through while isolated");
			Require(win->GetKeyTransitionCount(1, 'A') == 0u,
				"OS WM_KEYDOWN('A') incremented GetKeyTransitionCount while isolated");
			Require(std::abs(win->GetMouseX() - 120.0f) < 1.0f && std::abs(win->GetMouseY() - 80.0f) < 1.0f,
				"OS WM_MOUSEMOVE perturbed isolated synthetic cursor: (" +
				std::to_string(win->GetMouseX()) + "," + std::to_string(win->GetMouseY()) + ")");

			// Verify synthetic release clears state cleanly and advances ButtonTransitions to even.
			{
				cawindow::WindowEvent keyUp{ cawindow::InputKind::Key };
				keyUp.key = 'W';
				keyUp.physicalKey = 'W';
				keyUp.action = 0;
				endpoint->QueueInput(std::move(keyUp));

				cawindow::WindowEvent btnUp{ cawindow::InputKind::Button };
				btnUp.key = 0;
				btnUp.action = 0;
				btnUp.x = 120.0f;
				btnUp.y = 80.0f;
				endpoint->QueueInput(std::move(btnUp));

				cawindow::WindowEvent blurEv{ cawindow::InputKind::Focus };
				blurEv.action = 0;
				endpoint->QueueInput(std::move(blurEv));
			}
			ctx.pWindowSystem->UpdateSystem();

			Require(!win->IsKeyDown('W'), "synthetic Key('W' up) did not clear IsKeyDown('W')");
			Require(!win->IsMouseDown(0), "synthetic Button(0 up) did not clear IsMouseDown(0)");
			Require(!win->GetWindowFocus(), "synthetic Focus(false) did not clear GetWindowFocus()");
			Require(win->GetKeyTransitionCount(1, 'W') == keyTransAfterDown + 1u,
				"synthetic Key('W' up) GetKeyTransitionCount did not increment by 1");
			Require(win->GetKeyTransitionCount(2, 0) == btnTransAfterDown + 1u,
				"synthetic Button(0 up) GetKeyTransitionCount did not increment by 1");
			if (fgBefore != nullptr)
			{
				Require(::GetForegroundWindow() != hwnd, "window stole OS foreground focus during synthetic input");
			}

			// Disabling synthetic isolation MUST restore OS message routing cleanly (without stealing OS foreground).
			endpoint->SetSyntheticInputIsolated(false);
			Require(!endpoint->IsSyntheticInputIsolated(), "IsSyntheticInputIsolated() must be false after disable");
			::SendMessageW(hwnd, WM_SETFOCUS, 0, 0);
			::SendMessageW(hwnd, WM_KEYDOWN, 'A', keyADownLParam);
			::SendMessageW(hwnd, WM_KEYUP, 'A', keyAUpLParam);
			::SendMessageW(hwnd, WM_KILLFOCUS, 0, 0);
			ctx.pWindowSystem->UpdateSystem();
			Require(win->GetKeyTransitionCount(1, 'A') >= 2u,
				"OS WM_KEYDOWN/WM_KEYUP did not resume after SetSyntheticInputIsolated(false): transitions=" +
				std::to_string(win->GetKeyTransitionCount(1, 'A')));

			win->CloseWindow();
			win.reset();
			ctx.pWindowSystem->UpdateSystem();
			windowEnum->SetNoActivateMode(false);
		}
		catch (...)
		{
			if (win)
			{
				win->CloseWindow();
				win.reset();
			}
			ctx.pWindowSystem->UpdateSystem();
			windowEnum->SetNoActivateMode(false);
			throw;
		}
		std::cout << "[TestWindowBackgroundIsolation:" << ctx.backendName << "] PASS" << std::endl;
	}
}

void TestWindowBackgroundIsolation(TestContext& ctx)
{
	window_background_isolation_test::RunWindowBackgroundIsolation(ctx);
}
