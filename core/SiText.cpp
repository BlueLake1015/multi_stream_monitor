#include "SiText.h"

#include "SiTables.inc"

namespace msm {

void appendUtf8(std::string &out, uint32_t c)
{
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xC0 | c >> 6);
        out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += char(0xE0 | c >> 12);
        out += char(0x80 | (c >> 6 & 0x3F));
        out += char(0x80 | (c & 0x3F));
    } else {
        out += char(0xF0 | c >> 18);
        out += char(0x80 | (c >> 12 & 0x3F));
        out += char(0x80 | (c >> 6 & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}

static void appendSingleByte(std::string &out, const uint8_t *data, size_t size, const uint16_t *table, bool accents)
{
    uint32_t accent = 0;
    for (size_t i = 0; i < size; ++i) {
        const uint8_t b = data[i];
        if (b == 0x8A || b == '\n') {
            out += ' ';
        } else if (b >= 0x20 && b < 0x7F) {
            out += char(b);
        } else if (b >= 0xA0 && table[b - 0xA0]) {
            if (accents && b >= 0xC1 && b <= 0xCF) { // stands before its letter, in Unicode after it
                accent = table[b - 0xA0];
                continue;
            }
            appendUtf8(out, table[b - 0xA0]);
        } else {
            continue;
        }
        if (accent) {
            appendUtf8(out, accent);
            accent = 0;
        }
    }
}

std::string decodeDvbText(const uint8_t *data, size_t size)
{
    std::string out;
    if (!size)
        return out;
    const uint8_t first = data[0];
    if (first >= 0x20) {
        appendSingleByte(out, data, size, kIso6937, true);
    } else if (first >= 0x01 && first <= 0x0B && first != 0x08) { // ISO 8859-5 to -15
        appendSingleByte(out, data + 1, size - 1, kIso8859[first + 4 - 1], false);
    } else if (first == 0x10 && size >= 3) {
        const int part = data[1] << 8 | data[2];
        appendSingleByte(out, data + 3, size - 3, kIso8859[part >= 1 && part <= 16 ? part - 1 : 0], false);
    } else if (first == 0x11 || first == 0x14) { // UCS-2; 0x14 is Big5 in its 10646 form
        for (size_t i = 1; i + 1 < size; i += 2) {
            const uint32_t c = uint32_t(data[i]) << 8 | data[i + 1];
            if (c == 0xE08A || c == '\n')
                out += ' ';
            else if (c >= 0x20 && !(c >= 0xE080 && c <= 0xE09F) && !(c >= 0xD800 && c <= 0xDFFF))
                appendUtf8(out, c);
        }
    } else if (first == 0x15) {
        for (size_t i = 1; i < size; ++i) {
            if (data[i] == 0xEE && i + 2 < size && data[i + 1] == 0x82) { // U+E08A and other controls
                if (data[i + 2] == 0x8A)
                    out += ' ';
                i += 2;
            } else if (data[i] == '\n') {
                out += ' ';
            } else if (data[i] >= 0x20) {
                out += char(data[i]);
            }
        }
    } else { // KS X 1001, GB 2312, reserved: only what is ASCII
        for (size_t i = 1; i < size; ++i)
            if (data[i] >= 0x20 && data[i] < 0x7F)
                out += char(data[i]);
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

} // namespace msm
