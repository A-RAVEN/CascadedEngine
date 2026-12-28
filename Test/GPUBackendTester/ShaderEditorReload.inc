// Included only in TestEditorAgentControl, after connecting its normal editor client.
// Tools/check_shader_reload.py owns the throwaway Mesh3D copy and bootstrap assembly.
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
const bool restart = shaderCase == "restart";
const auto saves = project.parent_path() / "saves";
if (reloadAcceptance || !fs::is_regular_file(saves / "query") || !fs::equivalent(project, fs::current_path()) ||
	!fs::is_regular_file(content / "Level.scene"))
	fail("E_LIVE_FIXTURE", "use Tools/check_shader_reload.py");
SetEnvironmentVariableA("CASCADED_EDITOR_AGENT", "1");
SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
pumpUntil([&] { return EnvTextA("CASCADED_AGENT_READY") == "1"; }, 40000, "editor frame host");
const auto console = sendCommand(930, agentCommandJson(930, "ui-action", R"({"target":"Console"})"));
if (console.find("\"ok\":true") == console.npos) fail("E_LIVE_CONSOLE", console);
pumpUntil([&] { return !readInt("cef_tab_visible"); }, 10000, "Console");
pumpUntil([&] {
	auto status = readText("shader_status");
	return status.find("失败") != status.npos || (!restart && status.find("已生效") != status.npos);
}, 90000, "startup project build");
if (restart ? readInt("shader_active") != 0 : readInt("shader_active") <= 0 || readInt("shader_dotnet") <= 0)
	fail("E_LIVE_START", readText("shader_status"));
const auto open = sendCommand(931, agentCommandJson(931, "scene-asset-action", R"({"action":"open","path":"Level.scene"})"));
if (open.find("\"ok\":true") == open.npos) fail("E_LIVE_OPEN", open);

std::string stage = restart ? "restart" : "initial";
std::ofstream trace("test_output/shader-frames.tsv");
trace << "pid\troot\tstage\tframe\trenders\tactive\tstarted\tdotnet\tgeneration\tdigest\tinstance\tassembly"
	"\tpreview(version mvid token key camera x)\tgame\tdirty\tselection\tplay\tstatus\n";
auto check = [&](bool ok, std::string const& detail) {
	if (!ok) fail("E_LIVE", stage + ": " + detail);
};
struct Published {
	long long active{}, instance{};
	uint64_t generation{};
	std::string digest, assembly, token, key;
	bool operator==(Published const&) const = default;
};
Published current;
long long started = 0, builds = 0, rendered = 0;
std::string camera, pose, status;
bool dirty = false, gameExpected = false;
auto& mounts = dynamic_cast<IShaderLibraryMounts&>(*ctx.pGPUBackend);
auto frame = [&](ImageHandle target = ImageHandle()) {
	// Never accept a stale observation left by a previous callback.
	SetEnvironmentVariableA("CASCADED_LIVE_Preview", nullptr);
	SetEnvironmentVariableA("CASCADED_LIVE_Game", nullptr);
	frameHost.RunFrame(target);
	auto version = mounts.AcquireShaderLibrary("Project");
	check(version && version->id && version->digest.size() == 64, "missing project library");
	auto tail = ReadReadingsTail(readingsPath, 262144);
	auto field = [&](std::string key) {
		key = "\n" + key + "=";
		auto pos = tail.rfind(key);
		check(pos != tail.npos, "missing " + key);
		pos += key.size();
		return tail.substr(pos, tail.find_first_of("\r\n", pos) - pos);
	};
	auto number = [&](char const* key) { return std::stoll(field(key)); };
	auto preview = EnvTextA("CASCADED_LIVE_Preview");
	auto game = EnvTextA("CASCADED_LIVE_Game");
	current = {number("shader_active"), number("shader_instance"), version->id,
		version->digest, field("shader_assembly")};
	started = number("shader_started");
	builds = number("shader_dotnet");
	status = field("shader_status");
	auto renders = number("shell_scene_renders");
	trace << GetCurrentProcessId() << '\t' << project.generic_string() << '\t' << stage << '\t'
		<< frameHost.frames << '\t' << renders << '\t' << current.active << '\t' << started << '\t' << builds
		<< '\t' << current.generation << '\t' << current.digest << '\t' << current.instance << '\t'
		<< current.assembly << '\t' << preview << '\t' << game << '\t' << field("scene_dirty")
		<< '\t' << field("scene_selection") << '\t' << field("scene_play") << '\t' << status << std::endl;
	check(number("shell_onframe") == frameHost.frames, "stale shell block " + field("shell_onframe") +
		" for frame " + std::to_string(frameHost.frames));
	check(trace.good() && renders > rendered && field("shell_scene_error") == "-" &&
		field("scene_document") == "Level.scene" && current.instance > 0,
		field("shell_scene_error") + " " + status);
	rendered = renders;
	auto binding = [&](std::string const& draw, bool isPreview) {
		std::istringstream record(draw);
		uint64_t generation = 0;
		std::string assembly, token, key, view, x;
		record >> generation >> assembly >> token >> key >> view >> x;
		check(record && current.generation == generation && current.assembly == assembly && token.size() == 32 &&
			key.size() == 16 && !view.empty(), "inconsistent draw " + draw);
		if (isPreview) {
			current.token = token;
			current.key = key;
			pose = view;
		} else check(current.token == token && current.key == key, "game instance " + draw);
		if (dirty) check(x == "0.04", "unsaved position changed " + x);
	};
	binding(preview, true);
	if (gameExpected || !game.empty()) binding(game, false);
	if (gameExpected) check(number("scene_play") == 1, "play ended");
	if (dirty) check(number("scene_dirty") == 1 && field("scene_selection") == "shader-mesh" && pose == camera,
		"dirty state, selection or camera changed");
	std::this_thread::sleep_for(std::chrono::milliseconds(5));
};
frame();
auto unchanged = [&] {
	auto previous = current;
	frame();
	check(current == previous, "unexpected publication " + status);
};
auto advance = [&](int count) { while (count-- > 0) unchanged(); };
auto stable = [&] {
	auto candidate = started, count = builds;
	auto until = Clock::now() + std::chrono::milliseconds(750);
	do {
		unchanged();
		check(started == candidate && builds == count, "build restarted " + status);
	} while (Clock::now() < until);
};
// Each observation is a fresh composited frame plus the source texture(s).
auto capture = [&](int rgb) {
	auto previous = current;
	auto target = CreateCaptureRT(ctx, frameHost.width, frameHost.height);
	frame(target);
	check(current == previous, "changed during capture");
	auto pixel = [&](char const* label, ImageHandle image, int w, int h, int x, int y) {
		bool ok = false;
		auto pixels = ReadbackRGBA(ctx, image, w, h, &ok);
		check(ok, label);
		auto path = "test_output/" + stage + "-" + label + ".png";
		check(stbi_write_png(path.c_str(), w, h, 4, pixels.data(), w * 4) != 0, path);
		auto color = PixelAtRGBA(pixels, w, h, x, y);
		CA_LOG("Shader reload {} {} {} active={} generation={} digest={} assembly={} instance={} token={} dotnet={}",
			stage, label, DescribeRGBA(color), current.active, current.generation, current.digest,
			current.assembly, current.instance, current.token, builds);
		for (int i=0; i<3; ++i)
			check((rgb & (4 >> i)) ? color[i] >= 250 : color[i] <= 5, path + " " + DescribeRGBA(color));
	};
	cacore::Rect<float> rect{};
	check(ctx.pIMGUIContext->GetSceneViewContentRect(0, &rect), "SceneView rectangle");
	pixel("ui", target, frameHost.width, frameHost.height, int(rect.x + rect.width/2), int(rect.y + rect.height/2));
	auto center = [&](char const* label, ImageHandle image) {
		check(image.IsValid(), label);
		auto desc = image.GetExternalManagedTexture()->GetDescriptor();
		pixel(label, image, desc.width, desc.height, desc.width/2, desc.height/2);
	};
	bool found = false;
	for (auto const& view : ctx.pIMGUIContext->GetTextureViewContexts()) {
		if (view.m_SceneViewIndex != 0 || !view.m_ExternalTexture) continue;
		center("preview", ImageHandle(view.m_ExternalTexture));
		found = true;
	}
	check(found, "missing SceneView texture");
	if (gameExpected) {
		HostProbeReadings game;
		game.values["graphSelf"] = readText("scene_play_graph");
		center("game", ResolveProbeObjects(game).captureImage);
	}
};
auto finish = [&] {
	std::ofstream summary("test_output/shader-final.txt");
	summary << current.assembly << ' ' << current.digest << ' ' << current.instance << ' '
		<< current.token << ' ' << current.generation << std::endl;
	check(summary.good(), "write shader-final.txt");
	client.Close();
	SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
	for (int n=0; n<10; ++n) { (void)host->Tick(.016); runFrames(1); }
};
constexpr int red=4, green=2, blue=1, yellow=red|green, magenta=red|blue, cyan=green|blue, white=7;
stable();
capture(restart ? yellow : white);
if (restart) {
	check(status.find("失败") != status.npos && current.active == 0, status);
	finish();
	return;
}

// Edit, then zoom the actual document. Keep both changes through all later activations.
auto* input = dynamic_cast<cawindow::WindowInputEndpoint*>(frameHost.window.get());
check(input != nullptr, "editor input");
auto send = [&](cawindow::WindowEvent event) { input->QueueInput(std::move(event)); };
auto const& style = ImGui::GetStyle();
float line = ImGui::GetFontSize() + style.ItemSpacing.y;
float control = line + 2 * style.FramePadding.y;
float section = line + 2 * style.SeparatorTextPadding.y;
auto pointer = [&](cawindow::InputKind kind, int action = 0) {
	cawindow::WindowEvent event{kind};
	event.x = frameHost.mouseX - ImGui::GetMainViewport()->Pos.x;
	event.y = frameHost.mouseY - ImGui::GetMainViewport()->Pos.y;
	event.action = action;
	if (kind == cawindow::InputKind::Wheel) event.dy = -2;
	send(event);
};
auto click = [&](char const* title, float x, float y) {
	auto window = ImGui::FindWindowByName(title);
	check(window != nullptr, title);
	frameHost.syntheticMouse = true;
	frameHost.mouseX = window->DC.CursorStartPos.x + x;
	frameHost.mouseY = window->DC.CursorStartPos.y + y;
	pointer(cawindow::InputKind::Move); advance(2);
	frameHost.mouseDown = true; pointer(cawindow::InputKind::Button, 1); unchanged();
	frameHost.mouseDown = false; pointer(cawindow::InputKind::Button, 0); unchanged();
	frameHost.syntheticMouse = false;
};
click("Hierarchy", 14, section + ImGui::GetFontSize()/2);
click("Inspector", 44, line + section + control/2);
auto key = [&](int code, int action, int mods = 0) {
	cawindow::WindowEvent event{cawindow::InputKind::Key};
	event.key = event.physicalKey = code; event.action = action; event.mods = mods;
	send(event);
};
key(CA_KEY_LEFT_CONTROL, 1, 2); key('A', 1, 2); unchanged();
key('A', 0, 2); key(CA_KEY_LEFT_CONTROL, 0); unchanged();
for (char c : std::string("0.04")) {
	cawindow::WindowEvent event{cawindow::InputKind::Character};
	event.key = c;
	send(event);
}
unchanged();
key(CA_KEY_ENTER, 1); unchanged();
key(CA_KEY_ENTER, 0); advance(2);
cacore::Rect<float> rect{};
check(ctx.pIMGUIContext->GetSceneViewContentRect(0, &rect), "navigate scene");
frameHost.syntheticMouse = true;
frameHost.mouseX = ImGui::GetMainViewport()->Pos.x + rect.x + rect.width/2;
frameHost.mouseY = ImGui::GetMainViewport()->Pos.y + rect.y + rect.height/2;
pointer(cawindow::InputKind::Move); advance(2);
auto fit = pose;
pointer(cawindow::InputKind::Wheel); advance(3);
frameHost.syntheticMouse = false;
camera = pose;
check(camera != fit, "zoom had no effect");
dirty = true;
unchanged();

const auto shader = content / "Shaders/SceneColor.slang", header = content / "Shaders/CameraData.hslang";
const auto gameDir = content / "Game", renderer = gameDir / "SceneRenderer.cs", entry = gameDir / "MeshProject.cs";
const auto manifest = project / "ShaderParametersV2.json", native = content / "Native/SceneColor.g.h";
const auto v1 = gameDir / "SceneColor.g.cs", v2 = gameDir / "SceneColorV2.g.cs";
auto read = [&](fs::path const& path) {
	std::ifstream file(path, std::ios::binary);
	check(file.good(), path.string());
	return std::string(std::istreambuf_iterator<char>(file), {});
};
auto write = [&](fs::path const& path, std::string const& bytes) {
	auto temp = path;
	temp += ".saving";
	std::ofstream file(temp, std::ios::binary);
	file << bytes;
	file.close();
	check(file.good(), temp.string());
	fs::rename(temp, path);
};
auto save = [&](fs::path const& path, char const* variant) { write(path, read(saves / variant)); };
auto outputs = [&] {
	return std::array<std::string,3>{read(v1), read(v2), fs::exists(native) ? read(native) : ""};
};
auto generated = outputs();
check(generated[2].empty(), "native output already exists");
auto old = current;
auto cutoff = started, priorBuilds = builds;
auto begin = [&](char const* name) {
	stage = name;
	old = current;
	cutoff = started;
	priorBuilds = builds;
};
auto wait = [&](auto predicate) {
	auto deadline = Clock::now() + std::chrono::seconds(90);
	do {
		frame();
		if (predicate()) return;
		check(current == old, "unexpected intermediate version " + status);
		check(Clock::now() < deadline, "timeout " + status);
	} while (true);
};
auto expectStatus = [&](char const* marker) {
	wait([&] { return started > cutoff && status.find(marker) != status.npos; });
	check(current == old, "published despite " + status);
	stable();
	CA_LOG("Shader reload {} {}", stage, status);
};
auto reject = [&](char const* reason, char const* path, int rgb, bool dotnet = false) {
	expectStatus(reason);
	check(status.find(path) != status.npos && (dotnet ? builds > priorBuilds : builds == priorBuilds), status);
	capture(rgb);
};
auto publish = [&](int rgb, bool script = false, bool colorChange = true) {
	wait([&] {
		if (started > cutoff && status.find("失败") != status.npos) check(false, status);
		return current.active > cutoff && started == current.active && status.find("已生效") != status.npos;
	});
	check(!colorChange || (current.digest != old.digest && current.generation > old.generation), "library unchanged");
	if (script) {
		check(builds > priorBuilds && current.instance > old.instance && current.token != old.token &&
			current.key != "0000000000000000", "expected new script and validated layout");
	} else {
		check(builds == priorBuilds && current.instance == old.instance && current.assembly == old.assembly &&
			current.token == old.token && current.key == old.key, "unnecessary script build or reload");
	}
	stable();
	capture(rgb);
};

begin("fragment");
save(shader, "red");
publish(red);
check(outputs() == generated, "color changed generated bytes");
begin("header");
save(header, "green");
publish(green);
begin("missing-header");
fs::remove(header);
reject("Shader 构建失败", "CameraData.hslang", green);
check(!fs::exists(header) && outputs() == generated, "changed files on include failure");
begin("restored-header");
save(header, "yellow");
publish(yellow);

begin("native-only");
save(manifest, "native");
publish(yellow, false, false);
generated[2] = read(native);
check(outputs() == generated && generated[2].find("SceneObject") != std::string::npos, "native output");
fs::copy_file(native, "test_output/initial.g.h");
begin("missing-manifest");
fs::remove(manifest);
reject("Shader 构建失败", "ShaderParametersV2.json", yellow);
check(!fs::exists(manifest) && outputs() == generated, "changed files on manifest failure");
begin("restored-manifest");
save(manifest, "native");
publish(yellow, false, false);
check(outputs() == generated, "manifest recovery changed generated bytes");

begin("new-field");
save(shader, "rgb");
save(renderer, "cyan");
save(entry, "query");
publish(cyan, true);
auto updated = outputs();
for (int i=0; i<3; ++i)
	check(updated[i] != generated[i] && updated[i].find(i == 2 ? "liveColor" : "LiveColor") != std::string::npos,
		"missing generated field " + std::to_string(i));
generated = updated;
begin("script-only");
save(renderer, "magenta");
publish(magenta, true, false);
check(current.digest == old.digest && outputs() == generated, "script-only edit changed shader");

begin("slang-error");
save(shader, "bad-shader");
reject("Shader 构建失败", "SceneColor.slang", magenta);
check(status.find("LiveUnknown") != status.npos && read(shader) == read(saves / "bad-shader") &&
	outputs() == generated, status);
begin("slang-restored");
save(shader, "rbg");
publish(yellow);

begin("hand-edit");
auto edited = generated;
edited[1] += "\n// user content\n";
write(v2, edited[1]);
save(shader, "grb");
reject("Shader 构建失败", "SceneColorV2.g.cs", yellow);
check(outputs() == edited && read(shader) == read(saves / "grb"), "overwrote hand edit");
begin("generated-restored");
write(v2, generated[1]);
publish(cyan);

begin("script-error");
save(shader, "rgb");
auto invalid = read(saves / "scarlet") + "\n#error BrokenLiveScript\n";
write(renderer, invalid);
reject("C# 编译失败", "SceneRenderer.cs", cyan, true);
check(status.find("BrokenLiveScript") != status.npos && read(renderer) == invalid &&
	read(shader) == read(saves / "rgb") && outputs() == generated, status);
begin("script-restored");
save(renderer, "scarlet");
publish(red, true);

begin("ready-error");
save(shader, "gbr");
save(renderer, "blue");
auto broken = read(saves / "query");
broken.insert(broken.find("Identity ="), "throw new System.InvalidOperationException(\"LiveInitError\");\n");
write(entry, broken);
reject("加载失败", "OnEngineReady", red, true);
check(status.find("LiveInitError") != status.npos && read(entry) == broken &&
	read(shader) == read(saves / "gbr") && read(renderer) == read(saves / "blue") && outputs() == generated, status);
begin("ready-restored");
save(entry, "query");
publish(green, true);

begin("burst-start");
save(shader, "brg");
save(renderer, "white");
wait([&] { return started > cutoff; });
check(current == old && status.find("失败") == status.npos, status);
stage = "burst-latest";
cutoff = started;
save(shader, "bgr");
save(renderer, "lime");
save(shader, "rgb");
save(renderer, "scarlet");
publish(red, true);

auto clickRect = [&](char const* keyName) {
	float rx = 0, ry = 0, rw = 0, rh = 0;
	auto text = readText(keyName);
	check(std::sscanf(text.c_str(), "%f,%f,%f,%f", &rx, &ry, &rw, &rh) == 4 && rw > 0 && rh > 0, std::string(keyName) + "=" + text);
	auto origin = ImGui::GetMainViewport()->Pos;
	frameHost.syntheticMouse = true;
	frameHost.mouseX = origin.x + rx + rw * 0.5f;
	frameHost.mouseY = origin.y + ry + rh * 0.5f;
	pointer(cawindow::InputKind::Move); advance(2);
	frameHost.mouseDown = true; pointer(cawindow::InputKind::Button, 1); unchanged();
	frameHost.mouseDown = false; pointer(cawindow::InputKind::Button, 0); unchanged();
	frameHost.syntheticMouse = false;
};
auto play = [&] {
	clickRect("toolbar_play_rect");
	advance(3);
	gameExpected = true;
	unchanged();
};
auto stop = [&] {
	clickRect("toolbar_play_rect");
	gameExpected = false;
};
begin("play-old");
play();
capture(red);
begin("play-pending");
save(shader, "gbr");
save(renderer, "cyan");
expectStatus("停止试玩后生效");
check(builds > priorBuilds, "play edit did not compile");
capture(red);
stage = "stopped";
stop();
publish(yellow, true);
check(!readInt("scene_play"), "failed to stop play");
begin("play-new");
play();
capture(yellow);
stop();
advance(3);
check(!readInt("scene_play") && outputs() == generated, "unexpected final scene or generated files");
finish();
