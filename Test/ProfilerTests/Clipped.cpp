#include <Profiler/Profiler.h>

int ClippedProfilerArgumentEvaluations()
{
    int evaluated = 0;
    const auto label = [&]() { ++evaluated; return "compiled out"; };
    const auto value = [&]() { ++evaluated; return 1.0; };
    CA_PROFILE_SCOPE(label()); CA_PROFILE_SCOPE(label());
    CA_PROFILE_FUNCTION();
    CA_PROFILE_MARK(label());
    CA_PROFILE_COUNTER(label(), value());
    CA_PROFILE_THREAD(label());
    CA_PROFILE_FRAME(label());

    // These arguments are deliberately undeclared. A clipped macro must discard them.
    CA_PROFILE_SCOPE(UnavailableScope);
    CA_PROFILE_MARK(UnavailableMark);
    CA_PROFILE_COUNTER(UnavailableCounter, UnavailableValue);
    CA_PROFILE_THREAD(UnavailableThread);
    CA_PROFILE_FRAME(UnavailableFrame);
    return evaluated;
}
