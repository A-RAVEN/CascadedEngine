#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <fcntl.h>
#include <io.h>
#include <stdexcept>
#include <string>

// The supervisor owns the files and their shared byte budget. A sync record
// makes reads of the current log see all preceding output before the test resumes.
namespace regression_log
{
	inline const char* Token()
	{
		static const char* const token = std::getenv("CASCADED_REGRESSION_TOKEN");
		return token;
	}

	inline void Control(FILE* stream, const char* command)
	{
		// Validation messages already end in a newline. Keep clean validation logs empty.
		const char* separator = stream == stdout ? "\n" : "";
		if (std::fprintf(stream, "%s\x1e%s %s\n", separator, Token(), command) < 0 || std::fflush(stream) != 0)
			throw std::runtime_error("Cannot write regression log control");
	}

	inline void FlushApplication()
	{
		if (Token())
		{
			Control(stdout, "sync");
			if (std::fgetc(stdin) != 'Y')
				throw std::runtime_error("Missing regression log flush acknowledgement");
		}
		else
			std::fflush(stdout);
	}

	inline FILE* ValidationStream()
	{
		static FILE* const stream = [] {
			const char* text = std::getenv("CASCADED_VALIDATION_HANDLE");
			if (!text)
				throw std::runtime_error("Missing regression validation pipe");
			int fd = _open_osfhandle(static_cast<intptr_t>(std::stoull(text)), _O_WRONLY | _O_BINARY);
			if (fd < 0)
				throw std::runtime_error("Invalid regression validation pipe");
			FILE* pipe = _fdopen(fd, "wb");
			if (!pipe)
			{
				_close(fd);
				throw std::runtime_error("Cannot open regression validation stream");
			}
			return pipe;
		}();
		return stream;
	}
}
