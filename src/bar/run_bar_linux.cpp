#include "bar/run_bar.h"
#include <cstdio>

namespace next {

/// The bar shows what nexthost says, and there is none on Linux yet.
int RunBar(const BarOptions&) {
    std::fputs("There is no bar of the assistant on Linux yet\n", stderr);
    return bar_end::kNotWanted;
}

} // namespace next
