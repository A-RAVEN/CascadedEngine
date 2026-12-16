#pragma once
#include <windows.h>
#include <fstream>
#include <string>
#include <string_view>

namespace gpu_test
{
    // g_errorDetail can end partway through a UTF-8 sequence. Preserve valid
    // bytes and let Windows substitute U+FFFD for malformed sequences.
    inline std::string quoteReportText(std::string_view text)
    {
        std::string repaired;
        int const size = static_cast<int>(text.size());
        if (size && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0))
        {
            std::wstring wide(text.size(), L'\0');
            int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), size, wide.data(), size);
            int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), count, nullptr, 0, nullptr, nullptr);
            repaired.resize(bytes);
            if (!WideCharToMultiByte(CP_UTF8, 0, wide.data(), count, repaired.data(), bytes, nullptr, nullptr))
                return "\"\\ufffd\"";
            text = repaired;
        }

        constexpr char hex[] = "0123456789abcdef";
        std::string out = "\"";
        for (unsigned char c : text)
        {
            if (c < 0x20)
            {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            }
            else
            {
                if (c == '\\' || c == '"') out += '\\';
                out += static_cast<char>(c);
            }
        }
        out += '"';
        return out;
    }

    inline void appendJsonResult(std::ofstream& file, bool& first, const char* name, const char* status,
        long long durationMs, int exitCode, const char* error)
    {
        if (!file.is_open()) return;
        file << (first ? "[\n" : ",\n");
        first = false;
        file << "  {\"name\":" << quoteReportText(name)
             << ",\"status\":" << quoteReportText(status)
             << ",\"duration_ms\":" << durationMs
             << ",\"exit_code\":" << exitCode;
        if (error) file << ",\"error\":" << quoteReportText(error);
        file << "}";
        file.flush();
    }

    inline void closeJsonArray(std::ofstream& file, bool first)
    {
        if (!file.is_open()) return;
        if (first) file << "[\n";
        file << "\n]\n";
        file.close();
    }
}
