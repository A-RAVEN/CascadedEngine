// This must be the first include. No graphics backend or precompiled header is needed.
#include <CASTL/CAArrayRef.h>

#include <array>
#include <type_traits>

namespace
{
    using View = castl::array_ref<int>;
    static_assert(std::is_trivially_copyable_v<View> && std::is_standard_layout_v<View>);
    static_assert(sizeof(View) == sizeof(std::size_t) + sizeof(const int*));
    static_assert(std::is_same_v<decltype(std::declval<const View&>().front()), const int&>);
    static_assert(std::is_same_v<decltype(std::declval<const View&>().back()), const int&>);
}

bool RunArrayRefTest()
{
    const View empty;
    if (!empty.empty() || empty.size() || empty.data() || empty.begin() != empty.end()) return false;

    int value = 2;
    const View single(value);
    value = 3;
    if (single.size() != 1 || &single.back() != &value || single.front() != 3) return false;

    int raw[]{7, 11, 19};
    const View all(raw);
    const View tail(2, raw + 1);
    if (all.data() != raw || all.size() != 3 || tail.begin() != raw + 1 || tail.end() != all.end() ||
        tail.front() != 11 || tail.back() != 19) return false;

    std::array<int*, 2> pointers{raw, raw + 2};
    const castl::array_ref<int*> refs(pointers);
    if (refs.front() != raw || refs.back() != raw + 2) return false;
    pointers[1] = &value;
    if (refs.back() != &value) return false;

    auto immediate = [](castl::array_ref<const int> values) {
        return values.size() == 2 && values.front() == 11 && values.back() == 19;
    };
    return immediate({11, 19});
}

#ifdef CA_ARRAY_REF_STANDALONE
int main() { return RunArrayRefTest() ? 0 : 1; }
#endif
