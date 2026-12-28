#include "diagnostics.hpp"

#ifdef ARTEMIS_DIAGNOSTICS
// Compile the complete callback models together in diagnostic builds. This
// catches signature drift without registering them as player handlers.
#include "runtime_w2_a.hpp"
#include "runtime_w2_b.hpp"
#include "runtime_w2_c.hpp"
#include "runtime_w2_d.hpp"
#include "unknown_w2.hpp"
#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace artemis {
namespace {
// Hex framing also handles binary strings, separators and invalid UTF-8 from Lua.
template<std::size_t N>
bool encode(std::string_view field, char (&dest)[N]) noexcept {
    constexpr char digits[] = "0123456789abcdef";
    const auto n = std::min(field.size(), (N - 1) / 2);
    for (std::size_t i = 0; i < n; ++i) {
        const auto byte = static_cast<unsigned char>(field[i]);
        dest[2 * i] = digits[byte >> 4];
        dest[2 * i + 1] = digits[byte & 15];
    }
    dest[n * 2] = 0;
    return n != field.size();
}
} // namespace

void trace(std::string_view module, std::string_view operation, std::string_view detail,
           std::int64_t value) noexcept {
    using namespace diagnostics;
    char name[65], op[97], text[385];
    const bool shortName = encode(module, name);
    const bool shortOp = encode(operation, op);
    const bool shortText = encode(detail, text);
    std::fprintf(stderr, "@art|%" PRIu64 "|%" PRIu64 "|%" PRIu64 "|%" PRIu64
                         "|%" PRId64 "|%d|%s|%s|%s\n",
                 ++sequence, frameNumber, current, parent, value,
                 shortName || shortOp || shortText, name, op, text);
}
} // namespace artemis
#endif
