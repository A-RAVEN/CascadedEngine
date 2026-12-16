#pragma once

namespace caprof
{
    // Call only when the host selects the Tracy backend, before starting instrumented workers.
    bool StartTracy() noexcept;
    bool TracyConnected() noexcept;

    // Call after the runtime has stopped and drained, and all instrumented workers have joined.
    // This shuts down the process client for good. Runtime stop/start and collector reconnects
    // can occur repeatedly before this final call.
    void StopTracy() noexcept;
}
