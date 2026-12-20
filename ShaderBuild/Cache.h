#pragma once
#include "ShaderBuild.h"

namespace shader_build::cache
{
    // An empty digest records a search candidate that must still be absent.
    std::string Changed(Trace const& trace);

    // A miss leaves output untouched. Hits restore dependencies but no compile calls.
    bool Read(Path const& directory, std::string const& key, Module& output, std::string& reason);
    void Store(Path const& directory, std::string const& key, Module const& module);
}
