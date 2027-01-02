#ifdef ARTEMIS_ORIGINAL_LOADER
#include <cstdint>
#include <limits>
#include <emscripten/em_macros.h>

// The SDK emits dynCalls for signatures used by its own table. The legacy
// loader also exports these six signatures. Compile their indirect calls
// before Asyncify so a suspended call can restore the target and arguments.
namespace {
using Word = std::uint32_t;
using Wide = std::uint64_t;
constexpr auto wordBits = std::numeric_limits<Word>::digits;

// compiler-rt's register is shared with the loader's setTempRet0 export.
extern "C" void __set_temp_ret(Word);

Word returnWide(Wide result) {
    __set_temp_ret(static_cast<Word>(result >> wordBits));
    return static_cast<Word>(result);
}
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE Word artemis_dynCall_jiiii(
    Wide (*target)(Word, Word, Word, Word), Word a, Word b, Word c, Word d) {
    return returnWide(target(a, b, c, d));
}

EMSCRIPTEN_KEEPALIVE Word artemis_dynCall_iiiij(
    Word (*target)(Word, Word, Word, Wide), Word a, Word b, Word c, Word low, Word high) {
    return target(a, b, c, (Wide{high} << wordBits) | low);
}

EMSCRIPTEN_KEEPALIVE Word artemis_dynCall_jiii(
    Wide (*target)(Word, Word, Word), Word a, Word b, Word c) {
    return returnWide(target(a, b, c));
}

EMSCRIPTEN_KEEPALIVE void artemis_dynCall_vffffffiiii(
    void (*target)(float, float, float, float, float, float, Word, Word, Word, Word),
    float a, float b, float c, float d, float e, float f, Word g, Word h, Word i, Word j) {
    target(a, b, c, d, e, f, g, h, i, j);
}

EMSCRIPTEN_KEEPALIVE float artemis_dynCall_fiiiii(
    float (*target)(Word, Word, Word, Word, Word), Word a, Word b, Word c, Word d, Word e) {
    return target(a, b, c, d, e);
}

EMSCRIPTEN_KEEPALIVE Word artemis_dynCall_iiiffii(
    Word (*target)(Word, Word, float, float, Word, Word), Word a, Word b, float c, float d, Word e, Word f) {
    return target(a, b, c, d, e, f);
}
} // extern "C"
#endif
