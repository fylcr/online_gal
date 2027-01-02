#pragma once

// Wave-2 script coverage remediation helpers. Each helper mirrors the
// observable behaviour of one original WASM private function (id in the
// comment) as a self-contained C++17 routine. Only helpers called by the
// player count as integrated; the rest remain source models.

#include <artemis/runtime.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

struct lua_State;

namespace artemis {
namespace script_detail {
namespace compat {

// System-variable strings use byte offsets unless mode=1 is requested.
std::string urlEncode(std::string_view input);
std::string urlDecode(std::string_view input);
bool cp932Pair(unsigned char lead, unsigned char trail);
std::size_t characterCount(std::string_view input, ScriptCharset charset = ScriptCharset::utf8);
std::string characterSlice(std::string_view input, std::size_t start, std::size_t length,
                           ScriptCharset charset = ScriptCharset::utf8);

// --- shared text cursor helpers -------------------------------------------
// 404: skip whitespace and '%' line comments without reading past `end`.
const char* skipSpaceAndPercentComment(const char* p, const char* end);

// Parse a signed/unsigned decimal integer at `p` (no prefix handling).
bool parseUnsignedDecimal(const char*& p, const char* end, std::uint64_t& out);
bool parseNumberLiteral(const char*& p, const char* end, double& out);

// --- 494 set_length_and_clamp_end -----------------------------------------
// Stores requested length in +0x70, (field2c - field04) in +0x78 and clamps
// +0x68 to field04 + requested when 0 < requested < field08 - field04.
std::int64_t setLengthAndClampEnd(std::int64_t requested, std::int64_t field04,
                                  std::int64_t field08, std::int64_t field2c,
                                  std::int64_t& out70, std::int64_t& out78,
                                  std::int64_t& out68);

// --- 1948 next table entry while skipping terminators (0x00 filler) ---
// Advances past zero-filled 16-bit entries starting from an already-seen count,
// bounded at the 0xff sentinel. On success writes the table entry and the new
// index and returns true; returns false when the scan runs into the sentinel.
bool nextTableEntry(const std::uint16_t* table, std::uint32_t count,
                    std::uint16_t& outEntry, std::uint32_t& outIndex);

// --- 738 push_lstring_get_interned_ptr_and_pop ----------------------------
// Returns the interned string pointer (lua_topointer) after popping it, and
// 0 when the stack cannot hold the value.
const void* pushLStringInternedPointerAndPop(lua_State* L, const char* data, std::size_t len);

// --- 809 lua_registry_table_iterator_init ---------------------------------
struct RegistryTableIterator {
    lua_State* L = nullptr;
    int tableRef = -1;  // <= LUA_NOREF means exhausted
    int keyRef = -1;
    bool valid() const { return L != nullptr && tableRef > -1; }
    void reset();  // releases both references
};
void registryTableIteratorInit(lua_State* L, int registryKey, RegistryTableIterator& it);
bool registryTableIteratorNext(RegistryTableIterator& it, int& keyRefOut, int& valueRefOut);

// --- 1123 scan_balanced_parentheses ---------------------------------------
enum class ScanStatus { Ok = 0, Error = 3 };
ScanStatus scanBalancedParentheses(const std::string& text, std::size_t& cursor,
                                   std::size_t end, std::size_t* closedAt = nullptr);

// --- 1124 scan_script_token_or_group --------------------------------------
struct TokenStep {
    enum class Kind { None, Paren, Brace, Angle, Bracket, Plain, Slash };
    Kind kind = Kind::None;
    std::size_t begin = 0;
    std::size_t end = 0;
    bool valid = false;
};
bool scanScriptTokenStep(const std::string& text, std::size_t& cursor, std::size_t end,
                         TokenStep& out);

// --- 611 scan_next_tag_script_span ----------------------------------------
struct TagScriptSpan {
    std::size_t begin = 0;
    std::size_t end = 0;
    char open = 0;  // '{', '[', '(' or 0 for a plain/slash token
    bool valid = false;
};
bool scanNextTagScriptSpan(const std::string& text, std::size_t& cursor, std::size_t end,
                           TagScriptSpan& out);

// --- 1601 scan_hex_digits_expect_gt ---------------------------------------
ScanStatus scanHexDigitsExpectGt(const std::string& text, std::size_t& cursor,
                                 std::size_t end);

// --- 1604 scan_script_block_to_matching_brace -----------------------------
ScanStatus scanScriptBlockToMatchingBrace(const std::string& text, std::size_t& cursor,
                                          std::size_t end);

// Numeric IET expressions use zero/nonzero truth, not Lua's truthiness.
// Non-numeric or incomplete input is left to the Lua expression path.
bool evaluateNumericExpression(const std::string& text, double& result);

// --- 1506 parse_uni_hex_or_lookup_trie ------------------------------------
std::uint32_t parseUniHexOrLookupTrie(
    std::string_view token,
    const std::function<std::uint32_t(std::string_view)>& trieLookup);

// --- 1524 unordered_string_key_cached_int_getter --------------------------
class CachedStringIntTable {
public:
    static std::int32_t parseCachedInt(const std::string& raw);
    std::int32_t get(const std::string& key);
    void put(const std::string& key, const std::string& raw);
    void clear() { nodes_.clear(); }

private:
    struct Node {
        std::string raw;
        bool parsed = false;
        std::int32_t cached = 0;
    };
    std::unordered_map<std::string, Node> nodes_;
};

// --- 1585 parse_typed_script_value_array ----------------------------------
enum class ScriptValueType : int { Boolean = 0, Integer = 1, Fixed = 2, String = 3, NumberList = 4 };
struct TypedValueSlot {
    ScriptValueType type = ScriptValueType::Integer;
    std::size_t width = 1;  // element stride in the destination array
};
// Returns 0 on full parse, 3 on illegal value / early scan failure.
int parseTypedScriptValueArray(const std::string& text, std::size_t& cursor, std::size_t end,
                               const std::vector<TypedValueSlot>& slots,
                               std::vector<std::string>& outValues);

// --- 1588 parse_delimited_number_list -------------------------------------
// Parses '[' ... ']' or '{' ... '}' number lists (or a single number).
// Returns element count; -1 when a single number did not advance the cursor;
// 0 when input is at NUL. Values are written up to `capacity` when out != null.
int parseDelimitedNumberList(const std::string& text, std::size_t& cursor, std::size_t end,
                             std::vector<double>* out, std::size_t capacity);

// --- 3731 parse_number_list_after_whitespace ------------------------------
int parseNumberListAfterWhitespace(const std::string& text, std::size_t& cursor,
                                   std::size_t end, std::vector<double>* out,
                                   std::size_t capacity);

// --- 3740 parse_fixed_point_number_list_to_i16 ----------------------------
int parseFixedPointNumberListToI16(const std::string& text, std::size_t& cursor,
                                   std::size_t end, std::size_t capacity,
                                   std::vector<std::int16_t>* out);

// --- 3786 parse_decimal_with_optional_hash_radix --------------------------
std::int32_t parseDecimalWithOptionalHashRadix(const std::string& text, std::size_t& cursor);

// --- 3839 scan_token_stream ------------------------------------------------
struct TokenStreamState {
    const char* cursor = nullptr;
    int column = 0;      // +0x10
    int line = 0;        // +0x14
    int encoding = 0;    // +0x18, 0/1/2 multi-byte width modes
    bool consumed = false;
};
struct TokenTableEntry {
    const char* text;
    std::size_t length;
};
bool scanTokenStream(TokenStreamState& state, const char* end, const std::vector<TokenTableEntry>& table12,
                     const std::vector<TokenTableEntry>& table24, bool resetColumnOnSpace,
                     bool bumpLineOnNewline);

// --- 3840 parse_value_with_key_cache --------------------------------------
class KeyCacheTree {
public:
    // Returns the cached node value for `key`, inserting a default node if
    // missing; increments the tree hit count.
    std::vector<std::uint8_t>& node(const std::string& key);
    std::size_t count() const { return hits_; }
    void clear() { nodes_.clear(); hits_ = 0; }

private:
    std::map<std::string, std::vector<std::uint8_t>> nodes_;
    std::size_t hits_ = 0;
};
bool parseValueWithKeyCache(const std::string& text, std::size_t& cursor, std::size_t end,
                            KeyCacheTree& tree, std::string* outValue, bool* sawEquals);

// --- 3842 asyncified_text_stream_reader -----------------------------------
void readTextStreamLines(const std::string& text,
                         const std::function<void(const std::string&)>& onLine,
                         int* outLineCount = nullptr);

// --- 3856 parse_ipv4_and_format_nat64_ipv6_string --------------------------
std::string formatNat64FromDottedQuad(const std::string& input);

// --- 3903 split_string_into_string_vector ----------------------------------
std::vector<std::string> splitStringIntoVector(const std::string& input,
                                               const std::string& match,
                                               char delimiter, int mode);

// --- 3907 parse_and_append_packed_records ----------------------------------
struct PackedRecord {
    std::int32_t id = 0;
    std::int32_t a = 0;
    std::int32_t b = 0;
    std::int32_t c = 0;
    std::string text;
};
// Returns 0 on success and 8 when the input is shorter than the 5-byte header
// or a record runs past `size`.
int parseAndAppendPackedRecords(const std::uint8_t* data, std::size_t size,
                                std::vector<PackedRecord>& out);

// --- 3950 string_assign_encoding_aware_prefix ------------------------------
std::string assignEncodingAwarePrefix(const std::string& src, int encodingMode);

// --- 4062 stride-12 table scan ---------------------------------------------
struct Stride12Entry {
    const char* name;
    std::uint8_t kindByte;
    std::int64_t value;
};
// Returns 0 on hit (outFlag 1 when kindByte != 0 else 2; outValue = entry value)
// and 6 when no entry matches.
int findStride12Entry(const std::vector<Stride12Entry>& table, const std::string& key,
                      std::uint8_t* outFlag, std::int64_t* outValue);

// --- 4144 script_block_and_charset_lookup ----------------------------------
struct CharsetLookup {
    std::map<std::string, std::uint16_t> registry;
    std::function<bool(std::uint16_t, std::uint16_t)> jsCharsetProbe;
};
std::uint16_t lookupCharsetRange(CharsetLookup& lookup, const std::string& name);

// --- 4184 variant assign helper ---------------------------------------------
struct VariantSlot {
    const char* typeName = nullptr;
    const void* payload = nullptr;
    std::int32_t tail = 0;
};
// mode 4 -> placeholder, mode <=1 -> 12-byte copy, mode 3 -> pointer store
// only when destination type matches "target", mode 2 -> no-op.
void assignVariantCopy(VariantSlot& dst, const VariantSlot& src, int mode);

// --- 4189 toggle/copy variant operation -------------------------------------
struct VariantToggleResult {
    bool wroteFlag = false;
    std::uint8_t flag60 = 0;
    bool clearedSlot = false;
};
// mode 0 toggles (+0x3c = byte(+0x44) ^ 1) when the source object resolves;
// mode 1 clears the +0xa8 slot; other modes are no-ops.
VariantToggleResult applyVariantOperation(int mode, bool sourceResolved, std::uint8_t byte44,
                                          std::uint8_t currentFlag60, bool slotSet);

// --- 2868 get_lua_runtime_error_message --------------------------------------
const char* luaRuntimeErrorMessage();

// --- 3588 parse_afm_font_metrics ---------------------------------------------
struct AfmCharMetric {
    int code = 0;
    double width = 0.0;
    std::string name;
};
struct AfmKerningPair {
    int left = 0;
    int right = 0;
    double x = 0.0;
    double y = 0.0;
};
struct AfmFontMetrics {
    std::string family;
    std::string fullName;
    double ascender = 0.0;
    double descender = 0.0;
    double capHeight = 0.0;
    double xHeight = 0.0;
    std::vector<AfmCharMetric> chars;
    std::vector<AfmKerningPair> kern;
};
bool parseAfmFontMetrics(const std::string& text, AfmFontMetrics& out);

// --- 4603 pcall wrapper -------------------------------------------------------
// Falls back to plain lua_pcall when no error closure flag is set; otherwise
// inserts a C guard closure at position (top - base) - nargs and removes it.
int luaPcallWithGuard(lua_State* L, int nargs, int nresults, bool insertGuard);

// --- 4856 lua registry handler invoke with string and code --------------------
int invokeRegistryHandlerWithStringAndCode(lua_State* L, int registryKey, const std::string& arg,
                                           int code, bool hasCode);

// --- 738/2934 helper: source '@' prefix strip ---------------------------------
std::string normalizeLuaChunkSource(const std::string& source);

}  // namespace compat
}  // namespace script_detail
}  // namespace artemis
