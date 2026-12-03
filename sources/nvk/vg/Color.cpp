#include <nvk/vg/Color.h>

namespace nv::vg {

auto Color::to_rgba8() const -> std::array<U8, 4> {
    auto cvt = [](F32 v) -> U8 {
        return (U8)std::lround(std::clamp(v, 0.0F, 1.0F) * 255.0F);
    };
    return {cvt(r), cvt(g), cvt(b), cvt(a)};
}

static auto hex_digit(char ch) -> I32 {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return 10 + (ch - 'a');
    }
    if (ch >= 'A' && ch <= 'F') {
        return 10 + (ch - 'A');
    }
    return -1;
}

static auto parse_numbers(const String& str, Vector<F32>& values) -> bool {
    values.clear();
    const char* ptr = str.c_str();
    const char* end = ptr + str.size();
    while (ptr < end) {
        // skip separators:
        while (ptr < end &&
               (*ptr == ',' || *ptr == ' ' || *ptr == '\t' || *ptr == ';')) {
            ++ptr;
        }
        if (ptr >= end) {
            break;
        }
        char* next = nullptr;
        F32 v = std::strtof(ptr, &next);
        if (next == ptr) {
            return false;
        }
        values.push_back(v);
        ptr = next;
        // Accept a percent sign suffix (ignored, value used as is)
        if (ptr < end && *ptr == '%') {
            values.back() = values.back() * 2.55F;
            ++ptr;
        }
    }
    return true;
}

auto Color::parse(const String& input, Color& out) -> bool {
    String str = trimmed(input);
    if (str.empty()) {
        return false;
    }

    String lower = to_lower(str);

    // Named colors:
    static const std::unordered_map<std::string, U32> named{
        {"black", 0x000000},  {"white", 0xFFFFFF},   {"red", 0xFF0000},
        {"green", 0x00FF00},  {"lime", 0x00FF00},    {"blue", 0x0000FF},
        {"yellow", 0xFFFF00}, {"cyan", 0x00FFFF},    {"magenta", 0xFF00FF},
        {"gray", 0x808080},   {"grey", 0x808080},    {"orange", 0xFFA500},
        {"silver", 0xC0C0C0}, {"maroon", 0x800000}, {"navy", 0x000080},
    };

    if (lower == "transparent" || lower == "none") {
        out = Color::transparent();
        return true;
    }

    auto it = named.find(std::string(lower.c_str()));
    if (it != named.end()) {
        out = Color::hex(it->second);
        return true;
    }

    // Hex notation:
    if (str[0] == '#') {
        String hexs = str.substr(1);
        Vector<I32> digits;
        for (char ch : hexs) {
            I32 d = hex_digit(ch);
            if (d < 0) {
                return false;
            }
            digits.push_back(d);
        }
        if (digits.size() == 3 || digits.size() == 4) {
            out.r = F32(digits[0] * 17) / 255.0F;
            out.g = F32(digits[1] * 17) / 255.0F;
            out.b = F32(digits[2] * 17) / 255.0F;
            out.a = digits.size() == 4 ? F32(digits[3] * 17) / 255.0F : 1.0F;
            return true;
        }
        if (digits.size() == 6 || digits.size() == 8) {
            out.r = F32(digits[0] * 16 + digits[1]) / 255.0F;
            out.g = F32(digits[2] * 16 + digits[3]) / 255.0F;
            out.b = F32(digits[4] * 16 + digits[5]) / 255.0F;
            out.a = digits.size() == 8
                        ? F32(digits[6] * 16 + digits[7]) / 255.0F
                        : 1.0F;
            return true;
        }
        return false;
    }

    // functional notation: rgb(...)/rgba(...)
    String args = str;
    if (lower.rfind("rgba(", 0) == 0 || lower.rfind("rgb(", 0) == 0) {
        auto p0 = str.find('(');
        auto p1 = str.rfind(')');
        if (p0 == String::npos || p1 == String::npos || p1 < p0) {
            return false;
        }
        args = str.substr(p0 + 1, p1 - p0 - 1);
    }

    Vector<F32> values;
    if (!parse_numbers(args, values)) {
        return false;
    }

    if (values.size() != 3 && values.size() != 4) {
        return false;
    }

    out.r = std::clamp(values[0] / 255.0F, 0.0F, 1.0F);
    out.g = std::clamp(values[1] / 255.0F, 0.0F, 1.0F);
    out.b = std::clamp(values[2] / 255.0F, 0.0F, 1.0F);
    out.a = values.size() == 4 ? std::clamp(values[3], 0.0F, 1.0F) : 1.0F;
    return true;
}

auto Color::from_string(const String& str) -> Color {
    Color col;
    NVCHK(parse(str, col), "Invalid color string: '{}'", str);
    return col;
}

// UTF-8 helpers (declared in vg_common.h):
auto utf8_decode(const String& str) -> Vector<U32> {
    Vector<U32> res;
    res.reserve(str.size());
    const auto* s = (const U8*)str.data();
    size_t n = str.size();
    size_t i = 0;
    constexpr U32 REPLACEMENT = 0xFFFD;
    while (i < n) {
        U8 c = s[i];
        if (c < 0x80) {
            res.push_back(c);
            i += 1;
            continue;
        }

        U32 cp = 0;
        size_t len = 0;
        U32 minVal = 0;
        if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            len = 2;
            minVal = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            len = 3;
            minVal = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            len = 4;
            minVal = 0x10000;
        } else {
            res.push_back(REPLACEMENT);
            i += 1;
            continue;
        }

        if (i + len > n) {
            res.push_back(REPLACEMENT);
            break;
        }

        bool valid = true;
        for (size_t k = 1; k < len; ++k) {
            U8 cc = s[i + k];
            if ((cc & 0xC0) != 0x80) {
                valid = false;
                break;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }

        if (!valid || cp < minVal || cp > 0x10FFFF ||
            (cp >= 0xD800 && cp <= 0xDFFF)) {
            res.push_back(REPLACEMENT);
            i += 1;
            continue;
        }

        res.push_back(cp);
        i += len;
    }
    return res;
}

auto utf8_encode(U32 cp) -> String {
    String res;
    if (cp < 0x80) {
        res.push_back((char)cp);
    } else if (cp < 0x800) {
        res.push_back((char)(0xC0 | (cp >> 6)));
        res.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        res.push_back((char)(0xE0 | (cp >> 12)));
        res.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        res.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        res.push_back((char)(0xF0 | (cp >> 18)));
        res.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        res.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        res.push_back((char)(0x80 | (cp & 0x3F)));
    }
    return res;
}

} // namespace nv::vg
