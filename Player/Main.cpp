#include <Windows.h>

#include <CACore/CAModuleManager.h>
#include <CommandBus/ICommandRegistry.h>
#include <CommandBus/ScriptCommandBusAdapter.h>
#include <Profiler/BuiltinHost.h>
#include <Profiler/Profiler.h>
#include <CAResource/ResourceManagingSystem.h>
#include <CAWindow/IWindowEnumeration.h>
#include <CAWindow/WindowSystem.h>
#include <CRenderBackend.h>
#include <GPUGraph.h>
#include <ShaderLibraryMount.h>
#include <ScriptHost/IScriptHost.h>
#include <ThreadManager.h>
#include <BindingRegistry.Bindings.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace
{
namespace fs = std::filesystem;

struct PlayerOptions
{
	std::string manifestPath;
	std::string projectPath;
	std::string sceneOverride;
	std::string assemblyOverride;
	std::string backendOverride;
	std::string titleOverride;
	std::string screenshotPath;
	std::string profileOutPath;
	int profileBudgetMb = 16;
	int widthOverride = 0;
	int heightOverride = 0;
	int headlessFrames = 0;
	int fullscreenOverride = -1; // -1 = unset, 0 = --windowed, 1 = --fullscreen
	bool enableCommandBus = false;
	bool help = false;
};

struct PlayerManifest
{
	std::string profile = "release";
	std::string projectName;
	std::string windowTitle;
	std::string defaultScene;
	std::string defaultBackend;
	std::string gameAssembly;
	std::string assetRoot;
	int windowWidth = 1280;
	int windowHeight = 720;
	bool fullscreen = false;
};

void PrintUsage(std::ostream& out)
{
	out << "Usage: CascadedPlayer [options]\n"
		<< "Zero-arg launch automatically reads PlayerManifest.json beside CascadedPlayer.exe.\n"
		<< "Options:\n"
		<< "  --manifest <file>       Explicit PlayerManifest.json path\n"
		<< "  --project <dir>         Dev-mode project root directory containing CAAssets/\n"
		<< "  --scene <relPath>       Override initial scene path relative to assetRoot (CAAssets/)\n"
		<< "  --assembly <dllPath>    Override GameScripts.dll path\n"
		<< "  --backend <name>        Graphics backend: vulkan or d3d12\n"
		<< "  --width <px>            Window width in [320, 7680]\n"
		<< "  --height <px>           Window height in [240, 4320]\n"
		<< "  --title <text>          Override window title (defaults to manifest windowTitle/projectName)\n"
		<< "  --fullscreen            Start in borderless fullscreen (ignored in --headless mode)\n"
		<< "  --windowed              Force a decorated window (overrides manifest fullscreen)\n"
		<< "  --headless <frames>     Run N frames with hidden window and exit cleanly\n"
		<< "  --screenshot <pngPath>  Capture final headless frame backbuffer to PNG\n"
		<< "  --profile-out <capf>    Capture built-in profiler trace (requires Profiler_Builtin.dll)\n"
		<< "  --profile-budget-mb <N> Profiler memory budget in MiB (default 16, range [1, 512])\n"
		<< "  --enable-command-bus    Explicitly enable local Named Pipe CommandBus (default on for development profile, off for release)\n"
		<< "  --help                  Print this help message and exit\n";
}

bool ParseIntArg(char const* text, int& outValue)
{
	if (!text || !*text) return false;
	char* end = nullptr;
	long v = std::strtol(text, &end, 10);
	if (!end || *end != '\0') return false;
	outValue = static_cast<int>(v);
	return true;
}

bool ParseArgs(int argc, char** argv, PlayerOptions& opt, std::string& error)
{
	for (int i = 1; i < argc; ++i)
	{
		std::string arg = argv[i];
		auto needValue = [&](char const* flag) -> char const* {
			if (i + 1 >= argc)
			{
				error = std::string("Missing value for ") + flag;
				return nullptr;
			}
			return argv[++i];
		};
		if (arg == "--help" || arg == "-h")
		{
			opt.help = true;
			return true;
		}
		else if (arg == "--manifest")
		{
			auto* v = needValue("--manifest");
			if (!v) return false;
			opt.manifestPath = v;
		}
		else if (arg == "--project")
		{
			auto* v = needValue("--project");
			if (!v) return false;
			opt.projectPath = v;
		}
		else if (arg == "--scene")
		{
			auto* v = needValue("--scene");
			if (!v) return false;
			opt.sceneOverride = v;
		}
		else if (arg == "--assembly")
		{
			auto* v = needValue("--assembly");
			if (!v) return false;
			opt.assemblyOverride = v;
		}
		else if (arg == "--backend")
		{
			auto* v = needValue("--backend");
			if (!v) return false;
			opt.backendOverride = v;
		}
		else if (arg == "--title")
		{
			auto* v = needValue("--title");
			if (!v) return false;
			opt.titleOverride = v;
		}
		else if (arg == "--fullscreen")
		{
			opt.fullscreenOverride = 1;
		}
		else if (arg == "--windowed")
		{
			opt.fullscreenOverride = 0;
		}
		else if (arg == "--width")
		{
			auto* v = needValue("--width");
			if (!v || !ParseIntArg(v, opt.widthOverride) || opt.widthOverride < 320 || opt.widthOverride > 7680)
			{
				error = "Invalid --width value (expected integer in [320, 7680])";
				return false;
			}
		}
		else if (arg == "--height")
		{
			auto* v = needValue("--height");
			if (!v || !ParseIntArg(v, opt.heightOverride) || opt.heightOverride < 240 || opt.heightOverride > 4320)
			{
				error = "Invalid --height value (expected integer in [240, 4320])";
				return false;
			}
		}
		else if (arg == "--headless")
		{
			auto* v = needValue("--headless");
			if (!v || !ParseIntArg(v, opt.headlessFrames) || opt.headlessFrames < 1)
			{
				error = "Invalid --headless value (expected positive integer)";
				return false;
			}
		}
		else if (arg == "--screenshot")
		{
			auto* v = needValue("--screenshot");
			if (!v) return false;
			opt.screenshotPath = v;
		}
		else if (arg == "--enable-command-bus")
		{
			opt.enableCommandBus = true;
		}
		else if (arg == "--profile-out")
		{
			auto* v = needValue("--profile-out");
			if (!v || !*v)
			{
				error = "Invalid --profile-out value (expected non-empty .capf path)";
				return false;
			}
			opt.profileOutPath = v;
		}
		else if (arg == "--profile-budget-mb")
		{
			auto* v = needValue("--profile-budget-mb");
			if (!v || !ParseIntArg(v, opt.profileBudgetMb) || opt.profileBudgetMb < 1 || opt.profileBudgetMb > 512)
			{
				error = "Invalid --profile-budget-mb value (expected integer in [1, 512])";
				return false;
			}
		}
		else
		{
			error = "Unknown argument: " + arg;
			return false;
		}
	}
	if (!opt.backendOverride.empty() && opt.backendOverride != "vulkan" && opt.backendOverride != "d3d12")
	{
		error = "Unsupported --backend '" + opt.backendOverride + "' (expected 'vulkan' or 'd3d12')";
		return false;
	}
	return true;
}

fs::path ResolveExecutableDir()
{
	wchar_t buf[32768]{};
	DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
	if (len == 0 || len >= std::size(buf)) return fs::current_path();
	return fs::path(buf, buf + len).parent_path();
}

fs::path ResolveNormalizedPath(fs::path const& raw, std::error_code& ec)
{
	fs::path absPath = fs::absolute(raw, ec);
	if (ec) return {};
	fs::path norm = fs::weakly_canonical(absPath, ec);
	if (ec)
	{
		ec.clear();
		return absPath.lexically_normal();
	}
	return norm;
}

bool IsPathStrictlyInside(fs::path const& baseDir, fs::path const& candidate)
{
	std::error_code ec;
	fs::path baseNorm = ResolveNormalizedPath(baseDir, ec);
	if (ec) return false;
	fs::path candNorm = ResolveNormalizedPath(candidate, ec);
	if (ec) return false;
	fs::path rel = fs::relative(candNorm, baseNorm, ec);
	if (ec || rel.empty()) return candNorm == baseNorm;
	for (auto const& part : rel)
	{
		if (part == "..") return false;
	}
	return !rel.is_absolute();
}

struct StrictJsonParser
{
	std::string const& s;
	size_t pos = 0;

	void SkipWs()
	{
		while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n'))
			++pos;
	}

	bool Consume(char ch)
	{
		SkipWs();
		if (pos < s.size() && s[pos] == ch)
		{
			++pos;
			return true;
		}
		return false;
	}

	bool ParseHex4(uint32_t& out)
	{
		if (pos + 4 > s.size()) return false;
		out = 0;
		for (int i = 0; i < 4; ++i)
		{
			char c = s[pos++];
			out <<= 4;
			if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
			else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(10 + (c - 'a'));
			else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(10 + (c - 'A'));
			else return false;
		}
		return true;
	}

	static void AppendUtf8(std::string& dst, uint32_t cp)
	{
		if (cp <= 0x7Fu)
		{
			dst.push_back(static_cast<char>(cp));
		}
		else if (cp <= 0x7FFu)
		{
			dst.push_back(static_cast<char>(0xC0u | (cp >> 6)));
			dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else if (cp <= 0xFFFFu)
		{
			dst.push_back(static_cast<char>(0xE0u | (cp >> 12)));
			dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else if (cp <= 0x10FFFFu)
		{
			dst.push_back(static_cast<char>(0xF0u | (cp >> 18)));
			dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
			dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
	}

	bool ParseString(std::string& out, std::string& err)
	{
		SkipWs();
		if (pos >= s.size() || s[pos] != '"')
		{
			err = "Expected JSON string";
			return false;
		}
		++pos;
		out.clear();
		while (pos < s.size())
		{
			unsigned char uc = static_cast<unsigned char>(s[pos++]);
			if (uc == '"') return true;
			if (uc < 0x20u)
			{
				err = "Unescaped control character in JSON string";
				return false;
			}
			if (uc == '\\')
			{
				if (pos >= s.size()) { err = "Unterminated escape in JSON string"; return false; }
				char esc = s[pos++];
				switch (esc)
				{
				case '"': out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/': out.push_back('/'); break;
				case 'b': out.push_back('\b'); break;
				case 'f': out.push_back('\f'); break;
				case 'n': out.push_back('\n'); break;
				case 'r': out.push_back('\r'); break;
				case 't': out.push_back('\t'); break;
				case 'u':
				{
					uint32_t cp = 0;
					if (!ParseHex4(cp)) { err = "Invalid \\uXXXX escape in JSON string"; return false; }
					AppendUtf8(out, cp);
					break;
				}
				default:
					err = std::string("Invalid escape sequence \\") + esc + " in JSON string";
					return false;
				}
			}
			else
			{
				out.push_back(static_cast<char>(uc));
			}
		}
		err = "Unterminated JSON string";
		return false;
	}

	bool ParseInt(int& outVal, std::string& err)
	{
		SkipWs();
		size_t start = pos;
		if (pos < s.size() && s[pos] == '-') ++pos;
		size_t digitsStart = pos;
		if (pos >= s.size() || s[pos] < '0' || s[pos] > '9')
		{
			err = "Expected JSON integer";
			return false;
		}
		if (s[pos] == '0')
		{
			++pos;
		}
		else
		{
			while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
		}
		if (pos < s.size() && (s[pos] == '.' || s[pos] == 'e' || s[pos] == 'E'))
		{
			err = "Expected integer (not floating-point number)";
			return false;
		}
		if (pos == digitsStart || !ParseIntArg(s.substr(start, pos - start).c_str(), outVal))
		{
			err = "Integer out of range in JSON manifest";
			return false;
		}
		return true;
	}

	bool SkipNumber(std::string& err)
	{
		SkipWs();
		if (pos < s.size() && s[pos] == '-') ++pos;
		if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') { err = "Invalid JSON number"; return false; }
		if (s[pos] == '0') ++pos;
		else while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
		if (pos < s.size() && s[pos] == '.')
		{
			++pos;
			if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') { err = "Invalid JSON fraction"; return false; }
			while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
		}
		if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E'))
		{
			++pos;
			if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
			if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') { err = "Invalid JSON exponent"; return false; }
			while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
		}
		return true;
	}

	bool SkipValue(std::string& err, int depth = 0)
	{
		if (depth > 32) { err = "JSON nesting depth exceeded"; return false; }
		SkipWs();
		if (pos >= s.size()) { err = "Unexpected end of JSON"; return false; }
		char c = s[pos];
		if (c == '"') { std::string ignored; return ParseString(ignored, err); }
		if (c == '{')
		{
			++pos;
			if (Consume('}')) return true;
			while (true)
			{
				std::string k;
				if (!ParseString(k, err)) return false;
				if (!Consume(':')) { err = "Expected ':' in nested JSON object"; return false; }
				if (!SkipValue(err, depth + 1)) return false;
				if (Consume('}')) return true;
				if (!Consume(',')) { err = "Expected ',' or '}' in nested JSON object"; return false; }
			}
		}
		if (c == '[')
		{
			++pos;
			if (Consume(']')) return true;
			while (true)
			{
				if (!SkipValue(err, depth + 1)) return false;
				if (Consume(']')) return true;
				if (!Consume(',')) { err = "Expected ',' or ']' in JSON array"; return false; }
			}
		}
		if (s.compare(pos, 4, "true") == 0) { pos += 4; return true; }
		if (s.compare(pos, 5, "false") == 0) { pos += 5; return true; }
		if (s.compare(pos, 4, "null") == 0) { pos += 4; return true; }
		if (c == '-' || (c >= '0' && c <= '9')) return SkipNumber(err);
		err = std::string("Unexpected JSON token '") + c + "'";
		return false;
	}
};

bool LoadManifestFile(fs::path const& path, PlayerManifest& out, std::string& error)
{
	std::ifstream in(path, std::ios::binary);
	if (!in)
	{
		error = "Cannot open manifest file: " + path.string();
		return false;
	}
	std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	StrictJsonParser p{ text, 0 };
	if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
		static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
		p.pos = 3;

	if (!p.Consume('{'))
	{
		error = "Malformed JSON manifest (expected root object): " + path.string();
		return false;
	}

	if (!p.Consume('}'))
	{
		while (true)
		{
			std::string key;
			if (!p.ParseString(key, error))
			{
				error = "Malformed JSON manifest (" + error + "): " + path.string();
				return false;
			}
			if (!p.Consume(':'))
			{
				error = "Malformed JSON manifest (expected ':' after key '" + key + "'): " + path.string();
				return false;
			}
			p.SkipWs();
			if (key == "projectName" || key == "windowTitle" || key == "defaultScene" || key == "defaultBackend" ||
				key == "gameAssembly" || key == "assetRoot" || key == "profile")
			{
				if (p.pos < text.size() && text.compare(p.pos, 4, "null") == 0)
				{
					p.pos += 4;
					if (key == "windowTitle") out.windowTitle.clear();
					else if (key == "profile") out.profile = "release";
				}
				else
				{
					std::string val;
					if (!p.ParseString(val, error))
					{
						error = "Manifest field '" + key + "' must be a string (" + error + "): " + path.string();
						return false;
					}
					if (key == "projectName") out.projectName = std::move(val);
					else if (key == "windowTitle") out.windowTitle = std::move(val);
					else if (key == "defaultScene") out.defaultScene = std::move(val);
					else if (key == "defaultBackend") out.defaultBackend = std::move(val);
					else if (key == "gameAssembly") out.gameAssembly = std::move(val);
					else if (key == "assetRoot") out.assetRoot = std::move(val);
					else if (key == "profile")
					{
						if (val != "release" && val != "development")
						{
							error = "Manifest field 'profile' must be 'release' or 'development': " + val;
							return false;
						}
						out.profile = std::move(val);
					}
				}
			}
			else if (key == "fullscreen")
			{
				if (text.compare(p.pos, 4, "true") == 0)
				{
					p.pos += 4;
					out.fullscreen = true;
				}
				else if (text.compare(p.pos, 5, "false") == 0)
				{
					p.pos += 5;
					out.fullscreen = false;
				}
				else
				{
					error = "Manifest field 'fullscreen' must be a JSON boolean (true or false): " + path.string();
					return false;
				}
			}
			else if (key == "windowWidth" || key == "windowHeight")
			{
				int val = 0;
				if (!p.ParseInt(val, error))
				{
					error = "Manifest field '" + key + "' must be an integer (" + error + "): " + path.string();
					return false;
				}
				if (key == "windowWidth")
				{
					if (val < 320 || val > 7680)
					{
						error = "Manifest windowWidth out of range [320, 7680]: " + std::to_string(val);
						return false;
					}
					out.windowWidth = val;
				}
				else
				{
					if (val < 240 || val > 4320)
					{
						error = "Manifest windowHeight out of range [240, 4320]: " + std::to_string(val);
						return false;
					}
					out.windowHeight = val;
				}
			}
			else
			{
				if (!p.SkipValue(error))
				{
					error = "Malformed JSON manifest at key '" + key + "' (" + error + "): " + path.string();
					return false;
				}
			}

			if (p.Consume('}')) break;
			if (!p.Consume(','))
			{
				error = "Malformed JSON manifest (expected ',' or '}'): " + path.string();
				return false;
			}
		}
	}

	p.SkipWs();
	if (p.pos != text.size())
	{
		error = "Malformed JSON manifest (unexpected trailing characters): " + path.string();
		return false;
	}
	return true;
}

// Self-contained minimal RGBA8 PNG writer (uncompressed zlib stored blocks; zero external dependencies).
uint32_t Crc32Update(uint32_t crc, uint8_t const* data, size_t len)
{
	static uint32_t table[256];
	static bool init = false;
	if (!init)
	{
		for (uint32_t i = 0; i < 256; ++i)
		{
			uint32_t c = i;
			for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
			table[i] = c;
		}
		init = true;
	}
	for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
	return crc;
}

void AppendBe32(std::vector<uint8_t>& out, uint32_t v)
{
	out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
	out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
	out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void AppendPngChunk(std::vector<uint8_t>& png, char const type[4], std::vector<uint8_t> const& data)
{
	AppendBe32(png, static_cast<uint32_t>(data.size()));
	size_t typePos = png.size();
	for (int i = 0; i < 4; ++i) png.push_back(static_cast<uint8_t>(type[i]));
	png.insert(png.end(), data.begin(), data.end());
	uint32_t crc = Crc32Update(0xFFFFFFFFu, png.data() + typePos, 4 + data.size()) ^ 0xFFFFFFFFu;
	AppendBe32(png, crc);
}

bool WriteRgba8Png(fs::path const& path, uint32_t width, uint32_t height, uint8_t const* rgba)
{
	if (width == 0 || height == 0 || !rgba) return false;
	std::vector<uint8_t> raw;
	size_t rowBytes = static_cast<size_t>(width) * 4;
	raw.reserve(static_cast<size_t>(height) * (rowBytes + 1));
	for (uint32_t y = 0; y < height; ++y)
	{
		raw.push_back(0); // filter type 0 (None)
		uint8_t const* row = rgba + static_cast<size_t>(y) * rowBytes;
		raw.insert(raw.end(), row, row + rowBytes);
	}

	// Build zlib stream with uncompressed stored blocks (max 65535 bytes each).
	std::vector<uint8_t> zstream;
	zstream.reserve(raw.size() + (raw.size() / 65535 + 1) * 5 + 6);
	zstream.push_back(0x78);
	zstream.push_back(0x01);
	uint32_t s1 = 1, s2 = 0;
	for (uint8_t b : raw)
	{
		s1 = (s1 + b) % 65521u;
		s2 = (s2 + s1) % 65521u;
	}
	size_t offset = 0;
	while (offset < raw.size())
	{
		size_t chunk = std::min<size_t>(65535, raw.size() - offset);
		bool last = (offset + chunk) >= raw.size();
		zstream.push_back(last ? 0x01 : 0x00);
		uint16_t len16 = static_cast<uint16_t>(chunk);
		uint16_t nlen16 = static_cast<uint16_t>(~len16);
		zstream.push_back(static_cast<uint8_t>(len16 & 0xFF));
		zstream.push_back(static_cast<uint8_t>((len16 >> 8) & 0xFF));
		zstream.push_back(static_cast<uint8_t>(nlen16 & 0xFF));
		zstream.push_back(static_cast<uint8_t>((nlen16 >> 8) & 0xFF));
		zstream.insert(zstream.end(), raw.begin() + offset, raw.begin() + offset + chunk);
		offset += chunk;
	}
	AppendBe32(zstream, (s2 << 16) | s1);

	std::vector<uint8_t> png = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
	std::vector<uint8_t> ihdr;
	AppendBe32(ihdr, width);
	AppendBe32(ihdr, height);
	ihdr.push_back(8); // bit depth
	ihdr.push_back(6); // RGBA
	ihdr.push_back(0);
	ihdr.push_back(0);
	ihdr.push_back(0);
	AppendPngChunk(png, "IHDR", ihdr);
	AppendPngChunk(png, "IDAT", zstream);
	AppendPngChunk(png, "IEND", {});

	std::error_code ec;
	if (!path.parent_path().empty()) fs::create_directories(path.parent_path(), ec);
	std::ofstream ofs(path, std::ios::binary);
	if (!ofs) return false;
	ofs.write(reinterpret_cast<char const*>(png.data()), static_cast<std::streamsize>(png.size()));
	return ofs.good();
}

std::string EnvTextA(char const* name)
{
	char buf[4096]{};
	DWORD n = GetEnvironmentVariableA(name, buf, static_cast<DWORD>(sizeof(buf)));
	if (n == 0 || n >= sizeof(buf)) return {};
	return std::string(buf, n);
}

} // namespace

int main(int argc, char** argv)
{
	PlayerOptions opt;
	std::string parseError;
	if (!ParseArgs(argc, argv, opt, parseError))
	{
		std::cerr << "Error: " << parseError << "\n\n";
		PrintUsage(std::cerr);
		return 2;
	}
	if (opt.help)
	{
		PrintUsage(std::cout);
		return 0;
	}

	fs::path const exeDir = ResolveExecutableDir();
	PlayerManifest manifest;
	fs::path baseDir;
	bool fromManifest = false;
	std::error_code pathEc;

	if (!opt.manifestPath.empty())
	{
		fs::path mf = ResolveNormalizedPath(fs::path(opt.manifestPath), pathEc);
		if (pathEc || !fs::is_regular_file(mf, pathEc))
		{
			std::cerr << "Error: Manifest file not found: " << opt.manifestPath << "\n";
			return 1;
		}
		std::string mfErr;
		if (!LoadManifestFile(mf, manifest, mfErr))
		{
			std::cerr << "Error: " << mfErr << "\n";
			return 1;
		}
		baseDir = mf.parent_path();
		fromManifest = true;
	}
	else if (!opt.projectPath.empty())
	{
		baseDir = ResolveNormalizedPath(fs::path(opt.projectPath), pathEc);
		if (pathEc || !fs::is_directory(baseDir, pathEc))
		{
			std::cerr << "Error: Project directory not found: " << opt.projectPath << "\n";
			return 1;
		}
		fs::path edMf = baseDir / "EditorProject.json";
		if (fs::is_regular_file(edMf, pathEc))
		{
			std::string mfErr;
			(void)LoadManifestFile(edMf, manifest, mfErr);
		}
		if (manifest.projectName.empty()) manifest.projectName = baseDir.filename().string();
		if (manifest.assetRoot.empty()) manifest.assetRoot = "CAAssets";
	}
	else
	{
		fs::path defaultMf = exeDir / "PlayerManifest.json";
		if (!fs::is_regular_file(defaultMf, pathEc))
		{
			std::cerr << "Error: No PlayerManifest.json found beside CascadedPlayer.exe and no --project specified.\n\n";
			PrintUsage(std::cerr);
			return 2;
		}
		std::string mfErr;
		if (!LoadManifestFile(defaultMf, manifest, mfErr))
		{
			std::cerr << "Error: " << mfErr << "\n";
			return 1;
		}
		baseDir = exeDir;
		fromManifest = true;
	}

	std::string const backend = !opt.backendOverride.empty()
		? opt.backendOverride
		: (!manifest.defaultBackend.empty() ? manifest.defaultBackend : "vulkan");
	if (backend != "vulkan" && backend != "d3d12")
	{
		std::cerr << "Error: Unsupported backend '" << backend << "' (expected 'vulkan' or 'd3d12').\n";
		return 1;
	}

	int const width = opt.widthOverride > 0 ? opt.widthOverride : manifest.windowWidth;
	int const height = opt.heightOverride > 0 ? opt.heightOverride : manifest.windowHeight;
	std::string const sceneRel = !opt.sceneOverride.empty() ? opt.sceneOverride : manifest.defaultScene;

	fs::path assetRoot = ResolveNormalizedPath(baseDir / (manifest.assetRoot.empty() ? "CAAssets" : manifest.assetRoot), pathEc);
	if (pathEc || !fs::is_directory(assetRoot, pathEc))
	{
		std::cerr << "Error: Runtime asset root (CAAssets) not found: " << assetRoot.string() << "\n";
		return 1;
	}
	if (fromManifest && !IsPathStrictlyInside(baseDir, assetRoot))
	{
		std::cerr << "Error: Manifest assetRoot escapes package directory: " << manifest.assetRoot << "\n";
		return 1;
	}

	if (!sceneRel.empty())
	{
		fs::path sceneFull = ResolveNormalizedPath(assetRoot / sceneRel, pathEc);
		if (pathEc || !IsPathStrictlyInside(assetRoot, sceneFull) || !fs::is_regular_file(sceneFull, pathEc))
		{
			std::cerr << "Error: Initial scene not found or escapes assetRoot: " << sceneRel << "\n";
			return 1;
		}
	}

	fs::path gameAssembly;
	if (!opt.assemblyOverride.empty())
	{
		gameAssembly = ResolveNormalizedPath(fs::path(opt.assemblyOverride), pathEc);
	}
	else if (!manifest.gameAssembly.empty())
	{
		gameAssembly = ResolveNormalizedPath(baseDir / manifest.gameAssembly, pathEc);
		if (fromManifest && !IsPathStrictlyInside(baseDir, gameAssembly))
		{
			std::cerr << "Error: Manifest gameAssembly escapes package directory: " << manifest.gameAssembly << "\n";
			return 1;
		}
	}
	else
	{
		fs::path cand = exeDir / "Game" / "GameScripts.dll";
		if (fs::is_regular_file(cand, pathEc))
			gameAssembly = cand;
		else
		{
			fs::path fixture = exeDir.parent_path() / "render-fixtures" / baseDir.filename() / "GameScripts.dll";
			if (fs::is_regular_file(fixture, pathEc)) gameAssembly = fixture;
		}
	}
	if (gameAssembly.empty() || !fs::is_regular_file(gameAssembly, pathEc))
	{
		std::cerr << "Error: GameScripts assembly not found: " << (gameAssembly.empty() ? "(none)" : gameAssembly.string()) << "\n";
		return 1;
	}

	// Configure clean standalone player environment before CSharpHost boots.
	SetEnvironmentVariableA("CASCADED_STANDALONE_PLAYER", "1");
	SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
	SetEnvironmentVariableA("CASCADED_EDITOR_UI", nullptr);
	SetEnvironmentVariableA("CASCADED_EDITOR_HEADLESS", opt.headlessFrames > 0 ? "1" : nullptr);
	SetEnvironmentVariableW(L"CASCADED_PLAYER_ASSET_ROOT", assetRoot.c_str());
	SetEnvironmentVariableW(L"CASCADED_GAME_ASSEMBLY", gameAssembly.c_str());
	if (!sceneRel.empty())
		SetEnvironmentVariableA("CASCADED_PLAYER_SCENE", sceneRel.c_str());
	else
		SetEnvironmentVariableA("CASCADED_PLAYER_SCENE", nullptr);

	if (opt.headlessFrames == 0 && EnvTextA("CASCADED_VSYNC").empty() && EnvTextA("CASCADED_DISABLE_VSYNC") != "1")
	{
		SetEnvironmentVariableA("CASCADED_VSYNC", "1");
	}

	std::string const projectName = !manifest.projectName.empty() ? manifest.projectName : baseDir.filename().string();
	bool const fullscreenRequested = opt.fullscreenOverride >= 0
		? (opt.fullscreenOverride == 1)
		: manifest.fullscreen;
	// Headless runs (quiet CI gates) MUST never enter fullscreen: force windowed env bridge value.
	bool const fullscreenActive = opt.headlessFrames <= 0 && fullscreenRequested;
	std::string const defaultWindowTitle = projectName + " [" + backend + "]";
	std::string const windowTitle = !opt.titleOverride.empty()
		? opt.titleOverride
		: (!manifest.windowTitle.empty() ? manifest.windowTitle : defaultWindowTitle);
	SetEnvironmentVariableA("CASCADED_PLAYER_WINDOW_WIDTH", std::to_string(width).c_str());
	SetEnvironmentVariableA("CASCADED_PLAYER_WINDOW_HEIGHT", std::to_string(height).c_str());
	SetEnvironmentVariableA("CASCADED_PLAYER_WINDOW_TITLE", windowTitle.c_str());
	SetEnvironmentVariableA("CASCADED_PLAYER_TITLE", windowTitle.c_str());
	SetEnvironmentVariableA("CASCADED_PLAYER_FULLSCREEN", fullscreenActive ? "1" : "0");

	std::cout << "[CascadedPlayer] project=" << projectName
			  << " backend=" << backend
			  << " assetRoot=" << assetRoot.string()
			  << " scene=" << (sceneRel.empty() ? "(none)" : sceneRel)
			  << " fullscreen=" << (fullscreenActive ? 1 : 0)
			  << " headless=" << opt.headlessFrames << std::endl;

	int exitCode = 0;
	{
		cacore::CAModuleManager moduleManager;
		cacore::IModuleManager* pModuleManager = &moduleManager;
		// Fail-closed before initializing modules when --profile-out is requested without Profiler_Builtin.dll.
		fs::path const profilerDllPath = caprof::BuiltinProfilerHost::DefaultDllPath(exeDir);
		if (!opt.profileOutPath.empty() && !caprof::BuiltinProfilerHost::IsDllAvailable(profilerDllPath))
		{
			std::cerr << "Error: --profile-out requires Profiler_Builtin.dll beside CascadedPlayer.exe ("
					  << profilerDllPath.string() << "). Export with profile=\"development\" and includeModules=[\"Profiler_Builtin\"].\n";
			return 1;
		}
		CA_ADD_MODULE(pModuleManager, ProfilerRuntime);
		CA_ADD_MODULE(pModuleManager, ThreadManager);
		if (backend == "d3d12")
		{
			CA_ADD_MODULE(pModuleManager, D3D12RenderBackend);
		}
		else
		{
			CA_ADD_MODULE(pModuleManager, VulkanRenderBackend);
		}

		CA_ADD_MODULE(pModuleManager, WindowSystem);
		CA_ADD_MODULE(pModuleManager, IOManager_FS);
		CA_ADD_MODULE(pModuleManager, CAGeneralReourceSystem);
		CA_ADD_MODULE(pModuleManager, CSharpHost);

		pModuleManager->LinkModules();

		auto* pProfilerRuntime = pModuleManager->GetInstance<caprof::IRuntime>();
		caprof::Bind(pProfilerRuntime);
		caprof::BuiltinProfilerHost builtinProfiler;
		if (!opt.profileOutPath.empty())
		{
			CAProfilerBuiltinBudget budget{};
			budget.structSize = sizeof(budget);
			budget.maxBytes = static_cast<uint64_t>(opt.profileBudgetMb) * 1024ull * 1024ull;
			std::string profErr;
			if (!builtinProfiler.Start(pProfilerRuntime, profilerDllPath, &budget, profErr))
			{
				std::cerr << "Error: Failed to start built-in profiler: " << profErr << "\n";
				caprof::Bind(nullptr);
				return 1;
			}
			std::cout << "[CascadedPlayer] profiler=builtin out=" << opt.profileOutPath
					  << " budgetMb=" << opt.profileBudgetMb << std::endl;
		}

		auto* pThreadManager = pModuleManager->GetInstance<thread_management::CThreadManager>();
		auto* pBackend = pModuleManager->GetInstance<graphics_backend::CRenderBackend>();
		auto* pWindowSystem = pModuleManager->GetInstance<cawindow::IWindowSystem>();
		auto* pResources = pModuleManager->GetInstance<resource_management::ResourceManagingSystem>();
		auto* pScriptHost = pModuleManager->GetInstance<cs_script::IScriptHost>();

		if (!pThreadManager || !pBackend || !pWindowSystem || !pResources || !pScriptHost || !pScriptHost->IsAvailable())
		{
			std::cerr << "Error: Core runtime modules failed to initialize."
					  << (pScriptHost && !pScriptHost->IsAvailable() ? std::string(" ScriptHost: ") + pScriptHost->LastError() : "")
					  << "\n";
			return 1;
		}

		pResources->SetResourceRootPath(assetRoot.generic_string());

		auto* mounts = dynamic_cast<graphics_backend::IShaderLibraryMounts*>(pBackend);
		if (!mounts)
		{
			std::cerr << "Error: Render backend does not implement IShaderLibraryMounts.\n";
			return 1;
		}

		std::string const libFilename = (backend == "vulkan") ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib";
		fs::path const presentShaderLib = exeDir / "PresentationShaders" / libFilename;
		auto presentMount = mounts->MountShaderLibrary("Presentation", presentShaderLib, graphics_backend::ShaderManifestPath(presentShaderLib));
		if (!presentMount)
		{
			std::cerr << "Error: Failed to mount PresentationShaders (" << presentShaderLib.string() << "): " << presentMount.error << "\n";
			return 1;
		}

		fs::path const projectShaderLib = assetRoot / libFilename;
		if (fs::is_regular_file(projectShaderLib, pathEc))
		{
			auto projectMount = mounts->MountShaderLibrary("Project", projectShaderLib, graphics_backend::ShaderManifestPath(projectShaderLib));
			if (!projectMount)
			{
				std::cerr << "Error: Failed to mount project shader library (" << projectShaderLib.string() << "): " << projectMount.error << "\n";
				return 1;
			}
		}

		auto* pWindowEnum = dynamic_cast<cawindow::IWindowEnumeration*>(pWindowSystem);
		if (!pWindowEnum)
		{
			std::cerr << "Error: Window system does not implement IWindowEnumeration.\n";
			return 1;
		}
		bool const showWindow = (opt.headlessFrames == 0);
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcawindow__IWindowSystem, "WindowSystem_GLFW", pWindowSystem);

		// CLI-01: Release standalone packages keep Named Pipe & DevOnly/EditorOnly commands strictly disabled.
		bool const enableCommandPipe = (manifest.profile == "development") || opt.enableCommandBus;
		auto commandRegistry = cacmd::CreateCommandRegistry();
		uint32_t const allowedFlags = enableCommandPipe
			? (cacmd::ECommandFlags::ReadOnly | cacmd::ECommandFlags::Mutating | cacmd::ECommandFlags::DevOnly)
			: (cacmd::ECommandFlags::ReadOnly | cacmd::ECommandFlags::Mutating);
		commandRegistry->SetAllowedFlagsMask(allowedFlags);
		cacmd::ScriptCommandBusAdapter commandBusAdapter(commandRegistry);
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcs_script__ICommandBus, nullptr, &commandBusAdapter);

		auto commandPipeServer = cacmd::CreateCommandPipeServer();
		if (enableCommandPipe && commandPipeServer)
		{
			cacmd::InstanceInfo pipeInfo;
			pipeInfo.role = "player";
			pipeInfo.backend = backend;
			pipeInfo.projectRoot = baseDir.string();
			pipeInfo.allowedFlagsMask = allowedFlags;
			std::string pipeErr;
			if (!commandPipeServer->Start(commandRegistry, pipeInfo, {}, pipeErr))
			{
				std::cerr << "[CascadedPlayer] Warning: CommandBus pipe failed to start: " << pipeErr << "\n";
			}
		}

		auto isWindowMinimized = [&](castl::shared_ptr<cawindow::IWindow> const& win) -> bool {
			if (!showWindow || !win) return false;
			if (win->GetWindowMinimized()) return true;
			if (auto* hwndPtr = static_cast<HWND*>(win->GetNativeWindowHandle()))
			{
				HWND hwnd = *hwndPtr;
				if (hwnd)
				{
					if (::IsIconic(hwnd)) return true;
					RECT rc{};
					if (!::GetClientRect(hwnd, &rc) || (rc.right - rc.left) <= 0 || (rc.bottom - rc.top) <= 0)
						return true;
				}
			}
			int cw = 0, ch = 0;
			win->GetWindowSize(cw, ch);
			return cw <= 0 || ch <= 0;
		};

		int renderedFrames = 0;
		bool screenshotCaptured = false;
		auto lastTime = std::chrono::steady_clock::now();
		using SteadyClock = std::chrono::steady_clock;

		while (true)
		{
			pWindowSystem->UpdateSystem();
			auto window = pWindowEnum->GetWindow(0).lock();
			if (renderedFrames > 0 && (!window || window->WindowShouldClose())) break;
			pThreadManager->PumpMainThread(64);
			commandRegistry->PumpMainThread(32);

			if (window && isWindowMinimized(window))
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(16));
				lastTime = SteadyClock::now();
				continue;
			}

			double dt = 1.0 / 60.0;
			if (showWindow)
			{
				auto now = SteadyClock::now();
				dt = std::clamp(std::chrono::duration<double>(now - lastTime).count(), 1e-4, 0.1);
				lastTime = now;
			}

			bool const captureThisFrame =
				opt.headlessFrames > 0 && !opt.screenshotPath.empty() && !screenshotCaptured
				&& window && (renderedFrames + 1 >= opt.headlessFrames);
			std::vector<uint8_t> capturedPixels;
			uint32_t capW = 0, capH = 0;
			ETextureFormat capFmt = ETextureFormat::E_R8G8B8A8_UNORM;
			std::unique_ptr<graphics_backend::IReadbackToken> readbackToken;
			if (captureThisFrame)
			{
				auto surface = pBackend->GetWindowHandle(window);
				if (surface)
				{
					auto desc = surface->GetBackbufferDescriptor();
					capW = desc.width;
					capH = desc.height;
					capFmt = desc.format;
					if (capW > 0 && capH > 0)
					{
						capturedPixels.resize(static_cast<size_t>(capW) * static_cast<size_t>(capH) * 4);
						readbackToken = pBackend->Readback(
							graphics_backend::ImageHandle(surface),
							std::span<uint8_t>(capturedPixels.data(), capturedPixels.size()));
					}
				}
				if (!readbackToken)
				{
					std::cerr << "Error: Failed to schedule backbuffer readback for screenshot.\n";
					exitCode = 1;
					break;
				}
			}

			int32_t const expectedTick = renderedFrames + 1;
			int32_t tickRc = pScriptHost->Tick(dt);
			if (tickRc != expectedTick)
			{
				std::cerr << "Error: Managed host Tick failed (expected " << expectedTick
						  << ", got " << tickRc << "): " << pScriptHost->LastError() << "\n";
				exitCode = 1;
				break;
			}

			if (readbackToken)
			{
				readbackToken->Wait();
				if (readbackToken->IsReady() && capW > 0 && capH > 0)
				{
					if (capFmt == ETextureFormat::E_B8G8R8A8_UNORM)
					{
						for (size_t i = 0; i + 3 < capturedPixels.size(); i += 4)
							std::swap(capturedPixels[i], capturedPixels[i + 2]);
					}
					if (!WriteRgba8Png(fs::path(opt.screenshotPath), capW, capH, capturedPixels.data()))
					{
						std::cerr << "Error: Failed writing screenshot PNG: " << opt.screenshotPath << "\n";
						exitCode = 1;
						break;
					}
					screenshotCaptured = true;
					std::cout << "[CascadedPlayer] screenshot=" << opt.screenshotPath
							  << " (" << capW << "x" << capH << ")" << std::endl;
				}
				else
				{
					std::cerr << "Error: Backbuffer readback did not complete.\n";
					exitCode = 1;
					break;
				}
			}

			++renderedFrames;
			if (opt.headlessFrames > 0 && renderedFrames >= opt.headlessFrames
				&& (opt.screenshotPath.empty() || screenshotCaptured))
				break;
		}

		if (commandPipeServer) commandPipeServer->Stop();
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcs_script__ICommandBus, nullptr, nullptr);
		pBackend->WaitIdle();
		pScriptHost->Shutdown();
		if (builtinProfiler.IsActive())
		{
			CAProfilerBuiltinStats profStats{};
			std::string profErr;
			if (!builtinProfiler.StopAndUnload(opt.profileOutPath, 5000u, &profStats, profErr))
			{
				std::cerr << "Error: Failed to seal/write profiler trace: " << profErr << "\n";
				exitCode = 1;
			}
			else
			{
				uint64_t const totalDrops =
					profStats.dropThreadBudget + profStats.dropBufferFull + profStats.dropStackOverflow +
					profStats.dropMarkerBudget + profStats.dropAsyncBudget + profStats.dropIncompleteParent;
				std::cout << "[CascadedPlayer] profiler written=" << opt.profileOutPath
						  << " zones=" << profStats.zoneCount
						  << " marks=" << profStats.markCount
						  << " drops=" << totalDrops
						  << " drained=" << profStats.drainedCleanly << std::endl;
			}
		}
		caprof::Bind(nullptr);
		std::cout << "[CascadedPlayer] clean exit (frames=" << renderedFrames << ")" << std::endl;
	}

	return exitCode;
}
