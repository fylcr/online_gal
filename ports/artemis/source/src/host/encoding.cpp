#include "platform.hpp"
#include <emscripten/emscripten.h>
#include <charconv>
#include <cstdint>

namespace artemis {
namespace {
// Numeric charset ids are shared with the browser-side SJIS helper below.
enum Charset : int { kUtf8 = 0, kSjis = 1, kUtf16Le = 2, kUtf16Be = 3 };

int encoding(const std::string& name) {
    if (name == "utf8" || name == "utf-8") return kUtf8;
    if (name == "sjis" || name == "shift_jis" || name == "cp932") return kSjis;
    if (name == "utf16le" || name == "utf-16le" || name == "utf-16") return kUtf16Le;
    if (name == "utf16be" || name == "utf-16be") return kUtf16Be;
    return -1;
}

// Strict codecs for explicitly selected formats without signature detection.
bool decodeUtf8(const std::string& in, std::u32string& out, std::string& error) {
    out.clear();
    out.reserve(in.size());
    const auto* bytes = reinterpret_cast<const unsigned char*>(in.data());
    std::size_t i = 0;
    while (i < in.size()) {
        const unsigned char first = bytes[i];
        std::uint32_t cp = 0;
        std::size_t len = 0;
        if (first < 0x80) { cp = first; len = 1; }
        else if ((first & 0xE0) == 0xC0) { cp = first & 0x1Fu; len = 2; }
        else if ((first & 0xF0) == 0xE0) { cp = first & 0x0Fu; len = 3; }
        else if ((first & 0xF8) == 0xF0) { cp = first & 0x07u; len = 4; }
        else { error = "invalid UTF-8 sequence"; return false; }
        if (i + len > in.size()) { error = "invalid UTF-8 sequence"; return false; }
        for (std::size_t k = 1; k < len; ++k) {
            const unsigned char cont = bytes[i + k];
            if ((cont & 0xC0) != 0x80) { error = "invalid UTF-8 sequence"; return false; }
            cp = (cp << 6) | (cont & 0x3Fu);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) ||
            (len == 4 && cp < 0x10000) || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
            error = "invalid UTF-8 sequence";
            return false;
        }
        out.push_back(static_cast<char32_t>(cp));
        i += len;
    }
    return true;
}

bool decodeUtf16(const std::string& in, bool bigEndian, std::u32string& out, std::string& error) {
    out.clear();
    if ((in.size() & 1u) != 0) { error = "invalid UTF-16 sequence"; return false; }
    out.reserve(in.size() / 2u);
    const auto* bytes = reinterpret_cast<const unsigned char*>(in.data());
    const auto unitAt = [&](std::size_t offset) -> std::uint32_t {
        const std::uint32_t a = bytes[offset];
        const std::uint32_t b = bytes[offset + 1];
        return bigEndian ? ((a << 8) | b) : ((b << 8) | a);
    };
    for (std::size_t i = 0; i < in.size(); i += 2) {
        const std::uint32_t unit = unitAt(i);
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            if (i + 4 > in.size()) { error = "invalid UTF-16 sequence"; return false; }
            const std::uint32_t low = unitAt(i + 2);
            if (low < 0xDC00 || low > 0xDFFF) { error = "invalid UTF-16 sequence"; return false; }
            out.push_back(static_cast<char32_t>(0x10000u + ((unit - 0xD800u) << 10) + (low - 0xDC00u)));
            i += 2;
        } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
            error = "invalid UTF-16 sequence";
            return false;
        } else {
            out.push_back(static_cast<char32_t>(unit));
        }
    }
    return true;
}

void appendUtf16Unit(std::string& out, std::uint32_t unit, bool bigEndian) {
    if (bigEndian) {
        out.push_back(static_cast<char>((unit >> 8) & 0xFFu));
        out.push_back(static_cast<char>(unit & 0xFFu));
    } else {
        out.push_back(static_cast<char>(unit & 0xFFu));
        out.push_back(static_cast<char>((unit >> 8) & 0xFFu));
    }
}

void encodeUtf16(const std::u32string& cps, bool bigEndian, std::string& out) {
    out.clear();
    out.reserve(cps.size() * 2u);
    for (char32_t cp : cps) {
        const std::uint32_t value = static_cast<std::uint32_t>(cp);
        if (value <= 0xFFFFu) {
            appendUtf16Unit(out, value, bigEndian);
        } else {
            const std::uint32_t x = value - 0x10000u;
            appendUtf16Unit(out, 0xD800u + (x >> 10), bigEndian);
            appendUtf16Unit(out, 0xDC00u + (x & 0x3FFu), bigEndian);
        }
    }
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

// The script's signature detector checks four-byte marks before two-byte
// ones. Detection selects an encoding; it does not consume the mark.
int detectedUtf16(const std::string& input) {
    if (input.size() < 2) return -1;
    const auto* p = reinterpret_cast<const unsigned char*>(input.data());
    if (p[0] == 0xfe && p[1] == 0xff) return kUtf16Be;
    if (p[0] == 0xff && p[1] == 0xfe && !(input.size() >= 4 && !p[2] && !p[3]))
        return kUtf16Le;
    return -1;
}

// The legacy wide-string path widens each 16-bit unit independently, even
// for a surrogate pair. Its UTF-8 writer appends a NUL-terminated chunk
// after reaching 1000 encoded bytes. A NUL hides only that chunk's suffix.
std::string convertMarkedUnits(const std::string& input, bool bigEndian) {
    const auto* p = reinterpret_cast<const unsigned char*>(input.data());
    std::string output, chunk;
    chunk.reserve(1002);
    for (std::size_t i = 0; i < input.size(); i += 2) {
        std::uint32_t unit = '?'; // the final flush replaces a trailing byte
        if (i + 1 < input.size())
            unit = bigEndian ? (p[i] << 8) | p[i + 1] : (p[i + 1] << 8) | p[i];
        appendUtf8(chunk, unit);
        if (chunk.size() >= 1000) {
            output.append(chunk.c_str());
            chunk.clear();
        }
    }
    output.append(chunk.c_str());
    return output;
}

// The loader only supplies run_script_string. Pass pointers and lengths as
// decimal numbers and never interpolate game strings into executable code.
// TextEncoder only supports UTF-8. Invert the browser's Shift_JIS decoder
// lazily, preferring the first standard mapping over vendor duplicates.
constexpr const char* convert = R"JS(((src,n,dst,capacity,from,to)=>{
  try {
    const bytes=HEAPU8.subarray(src,src+n);
    const s=new TextDecoder(from?'shift_jis':'utf-8',{fatal:true,ignoreBOM:true}).decode(bytes);
    if(!to){
      const buf=new TextEncoder().encode(s);
      if(buf.length>capacity)return 'encoding overflow';
      HEAPU8.set(buf,dst);return String(buf.length);
    }
    let map=Module.artemisShiftJis;
    if(!map){
      const dec=new TextDecoder('shift_jis');
      map=new Map();
      const pair=new Uint8Array(2);
      for(let a=0;a<=255;a++){
        pair[0]=a;
        if((a>=129&&a<=159)||(a>=224&&a<=252)){
          for(let b=64;b<=252;b++){
            if(b===127)continue;
            pair[1]=b;
            const c=dec.decode(pair);
            if(c.length===1&&c!=='\uFFFD'&&!map.has(c))map.set(c,a*256+b);
          }
        }else{
          const c=dec.decode(pair.subarray(0,1));
          if(c!=='\uFFFD')map.set(c,a);
        }
      }
      map.set('\u00a5',92);map.set('\u203e',126);
      map.set('\u2212',map.get('\uff0d'));
      Module.artemisShiftJis=map;
    }
    let count=0;
    for(const c of s){
      const code=map.get(c);
      if(code===undefined)return 'unrepresentable Shift_JIS character';
      if(count+(code>255?2:1)>capacity)return 'encoding overflow';
      if(code>255)HEAPU8[dst+count++]=code>>8;
      HEAPU8[dst+count++]=code&255;
    }
    return String(count);
  }catch(e){return 'encoding conversion failed: '+e.message;}
})( )JS";
} // namespace

Reply convertEncoding(const Command& cmd) {
    const auto& sourceName = cmd.get("from");
    const auto& targetName = cmd.get("to");
    const int from = encoding(sourceName), to = encoding(targetName);
    const auto it = cmd.args.find("source");
    if (to < 0 || it == cmd.args.end()) return Reply::error("invalid convertEncoding arguments");
    const auto& input = it->second;
    if (input.size() > 16u * 1024 * 1024) return Reply::error("encoding input too large");

    if (targetName == "utf8" && sourceName != "utf8" && sourceName != "sjis" &&
        sourceName != "euc" && sourceName != "jis") {
        const int detected = detectedUtf16(input);
        if (detected >= 0) return Reply::ok(convertMarkedUnits(input, detected == kUtf16Be));
    }
    if (from < 0) return Reply::error("invalid convertEncoding arguments");

    // Shift_JIS still uses the browser's decoder tables; only UTF-8/UTF-16
    // pairs run on the native codecs above, and each pair is a real
    // conversion rather than a silent pass-through.
    if (from == kSjis || to == kSjis) {
        if (from > kSjis || to > kSjis) return Reply::error("unsupported convertEncoding encoding pair");
        std::string output(input.size() * 3, '\0');
        const auto address = [](const char* p) { return std::to_string(reinterpret_cast<std::uintptr_t>(p)); };
        const auto code = std::string(convert) + address(input.data()) + "," + std::to_string(input.size()) + "," +
            address(output.data()) + "," + std::to_string(output.size()) + "," + std::to_string(from) + "," + std::to_string(to) + ")";
        const char* result = emscripten_run_script_string(code.c_str());
        if (!result) return Reply::error("encoding host unavailable");
        std::size_t size = 0;
        const char* end = result + std::char_traits<char>::length(result);
        const auto status = std::from_chars(result, end, size);
        if (status.ec != std::errc{} || status.ptr != end || size > output.size()) return Reply::error(result);
        output.resize(size);
        return Reply::ok(std::move(output));
    }

    std::u32string codepoints;
    std::string error;
    if (from == kUtf8) {
        if (!decodeUtf8(input, codepoints, error)) return Reply::error(error);
    } else if (!decodeUtf16(input, from == kUtf16Be, codepoints, error)) {
        return Reply::error(error);
    }

    const std::size_t capacity = input.size() * 3u;
    std::string output;
    if (to == kUtf8) {
        output.reserve(codepoints.size() * 4u);
        for (char32_t cp : codepoints) appendUtf8(output, static_cast<std::uint32_t>(cp));
    } else {
        encodeUtf16(codepoints, to == kUtf16Be, output);
    }
    if (output.size() > capacity) return Reply::error("encoding overflow");
    return Reply::ok(std::move(output));
}
std::optional<std::uint16_t> shiftJisUnit(std::uint32_t cp) {
    if (cp < 128) return static_cast<std::uint16_t>(cp);
    if (cp >= 0xff61 && cp <= 0xff9f) return static_cast<std::uint16_t>(cp - 0xff61 + 0xa1);
    if (cp > 0xffff || (cp >= 0xd800 && cp <= 0xdfff)) return std::nullopt;
    std::string utf8;
    appendUtf8(utf8, cp);
    auto converted = convertEncoding({"convertEncoding", {{"from", "utf8"}, {"to", "sjis"}, {"source", utf8}}});
    if (converted.status != Status::ok) return std::nullopt;
    const auto& bytes = converted.value;
    if (bytes.size() == 1) return static_cast<unsigned char>(bytes[0]);
    if (bytes.size() != 2) return std::nullopt;
    return (static_cast<unsigned char>(bytes[0]) << 8) | static_cast<unsigned char>(bytes[1]);
}
} // namespace artemis
