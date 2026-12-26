#pragma once

// libclang captures these contracts from active declarations only.
// No ABI change for native consumers.
#if defined(__clang__)
#define CA_BIND_SELF __attribute__((annotate("ca.bind.self")))
#define CA_BIND_INDEX(Count, Error) __attribute__((annotate("ca.bind.index:" #Count "," #Error)))
#define CA_BIND_REQUIRE_COPY __attribute__((annotate("ca.bind.require_copy")))
#else
#define CA_BIND_SELF
#define CA_BIND_INDEX(Count, Error)
#define CA_BIND_REQUIRE_COPY
#endif
