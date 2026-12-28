	auto& style = ImGui::GetStyle();
	float const line = ImGui::GetFontSize() + style.ItemSpacing.y;
	float const control = line + 2 * style.FramePadding.y;
	float const section = line + 2 * style.SeparatorTextPadding.y;
	auto clickPoint = [&](float sx, float sy) {
		frameHost.syntheticMouse = true;
		frameHost.mouseX = sx;
		frameHost.mouseY = sy;
		auto origin = ImGui::GetMainViewport()->Pos;
		cawindow::WindowEvent pointer{cawindow::InputKind::Move};
		pointer.x = frameHost.mouseX - origin.x;
		pointer.y = frameHost.mouseY - origin.y;
		frameHost.mouseDown = false; sendInput(pointer); runFrames(2);
		pointer.kind = cawindow::InputKind::Button;
		pointer.action = 1; frameHost.mouseDown = true; sendInput(pointer); runFrames(1);
		pointer.action = 0; frameHost.mouseDown = false; sendInput(pointer); runFrames(1);
		frameHost.syntheticMouse = false;
	};
	auto clickRow = [&](char const* title, float x, float y) {
		auto window = panelOrigin(title);
		clickPoint(window.x + x, window.y + y);
	};
	auto clickRectKey = [&](char const* keyName) {
		float rx = 0, ry = 0, rw = 0, rh = 0;
		auto text = readText(keyName);
		if (std::sscanf(text.c_str(), "%f,%f,%f,%f", &rx, &ry, &rw, &rh) != 4 || rw <= 0 || rh <= 0)
			fail("E_EDITOR_CONTROL_RECT", std::string(keyName) + "=" + text);
		auto origin = ImGui::GetMainViewport()->Pos;
		clickPoint(origin.x + rx + rw * 0.5f, origin.y + ry + rh * 0.5f);
	};
	auto selectFirstEntity = [&]() { clickRow("Hierarchy", 14, section + ImGui::GetFontSize() / 2); };
	auto clickSave = [&]() {
		clickRectKey("menu_file_rect");
		runFrames(1);
		clickRectKey("menu_save_rect");
	};
	auto clickClose = [&]() {
		clickRectKey("menu_file_rect");
		runFrames(1);
		clickRectKey("menu_close_rect");
	};
	auto clickConfirmation = [&](int index) {
		if (readInt("scene_pending_confirm") == 1) {
			static char const* const kConfirmKeys[3] = { "confirm_save_rect", "confirm_discard_rect", "confirm_cancel_rect" };
			clickRectKey(kConfirmKeys[std::clamp(index, 0, 2)]);
			return;
		}
		clickRow("Inspector", 14, line * 2 + (index + .5f) * control);
	};
	auto replaceInput = [&](char const* value, bool pressEnter = true) {
		auto key = [&](int code, int action, int mods) {
			cawindow::WindowEvent event{cawindow::InputKind::Key};
			event.key = event.physicalKey = code; event.action = action; event.mods = mods;
			sendInput(event);
		};
		key(CA_KEY_LEFT_CONTROL, 1, 2); key('A', 1, 2); runFrames(1);
		key('A', 0, 2); key(CA_KEY_LEFT_CONTROL, 0, 0); runFrames(1);
		for (char c : std::string(value)) {
			cawindow::WindowEvent event{cawindow::InputKind::Character}; event.key = c; sendInput(event);
		}
		runFrames(1);
		if (!pressEnter) return;
		key(CA_KEY_ENTER, 1, 0); runFrames(1);
		key(CA_KEY_ENTER, 0, 0); runFrames(2);
	};
	auto setCoordinate = [&](int axis, char const* value, bool pressEnter = true) {
		clickRow("Inspector", 44, line + section + (axis + .5f) * control);
		replaceInput(value, pressEnter);
	};
