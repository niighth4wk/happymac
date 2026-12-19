// hfs_script.cpp - guessing a volume's name script
// references: Inside Macintosh VI 14-140; Technote 1150

#include "happymac/hfs/hfs_script.hpp"

#include <map>
#include <vector>

#include "happymac/hfs/hfs_icons.hpp"
#include "happymac/text/mac_text.hpp"

namespace happymac::hfs {

namespace {

// two-byte scripts: japanese, trad. chinese, korean, simp. chinese
constexpr uint32_t kTwoByteEncodings[] = {1, 2, 3, 25};

// full-width letters; half-width katakana not counted
bool fullWidth(char32_t c) {
    return (c >= 0x3000 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF);
}
bool kana(char32_t c) { return c >= 0x3040 && c <= 0x30FF; }
bool hangul(char32_t c) { return c >= 0xAC00 && c <= 0xD7AF; }

constexpr char kSystemType[] = "zsys";
constexpr char kSystemCreator[] = "MACS";

std::optional<NameScriptGuess> fromSystemFile(const Volume& v, const Entry& system) {
    const auto script = itlcSystemScript(v.readFork(system.id, Fork::Resource));
    if (!script) return std::nullopt;
    const auto encoding = mactext::forScript(*script);
    if (!encoding || !mactext::known(*encoding)) return std::nullopt;
    NameScriptGuess g;
    g.encoding = *encoding;
    g.reason = "the System file's 'itlc' resource names script " + std::to_string(*script);
    return g;
}

}  // namespace

std::optional<uint8_t> itlcSystemScript(const std::vector<uint8_t>& resourceFork) {
    const ResourceFork fork(resourceFork);
    const auto itlc = fork.find("itlc", 0);
    if (!itlc || itlc->size() < 2) return std::nullopt;
    // itlcSystem, the record's first field
    const int16_t script = int16_t((*itlc)[0] << 8 | (*itlc)[1]);
    if (script < 0 || script > 0x7F) return std::nullopt;  // not a script code
    return uint8_t(script);
}

std::optional<NameScriptGuess> guessNameEncoding(const Volume& v) {
    // 1. the system file: blessed folder, else anywhere
    std::vector<Entry> all;
    for (uint32_t id : v.descendants(kRootFolderId))
        if (auto e = v.entry(id)) all.push_back(std::move(*e));
    if (const uint32_t blessed = v.blessedFolder()) {
        if (auto system = v.find(blessed, "System"); system && !system->folder)
            if (auto g = fromSystemFile(v, *system)) return g;
    }
    for (const Entry& e : all)
        if (!e.folder && e.type() == kSystemType && e.creator() == kSystemCreator)
            if (auto g = fromSystemFile(v, e)) return g;

    // 2. hfs plus: the records' hints
    if (v.format() == Format::HfsPlus) {
        std::map<uint32_t, size_t> counts;
        size_t hinted = 0;
        for (const Entry& e : all) {
            if (!e.textEncoding) continue;
            ++hinted;
            if (*e.textEncoding != mactext::kRoman && mactext::known(*e.textEncoding))
                ++counts[*e.textEncoding];
        }
        uint32_t best = 0;
        size_t bestCount = 0;
        for (const auto& [enc, n] : counts)
            if (n > bestCount) { best = enc; bestCount = n; }
        if (bestCount >= 3 && bestCount * 10 >= hinted) {
            NameScriptGuess g;
            g.encoding = best;
            g.reason = std::to_string(bestCount) + " of " + std::to_string(hinted) +
                       " HFS Plus records name this encoding";
            return g;
        }
    }

    // 3. the names: which two-byte script reads them
    size_t highNames = 0;
    std::map<uint32_t, long> score, native;
    for (const Entry& e : all) {
        bool high = false;
        for (unsigned char c : e.name) high |= c >= 0x80;
        if (!high) continue;
        ++highNames;
        for (uint32_t enc : kTwoByteEncodings) {
            if (!mactext::known(enc)) continue;
            const std::u32string text = mactext::toUnicode(enc, e.name);
            bool undefined = false, wide = false;
            long own = 0;
            for (char32_t c : text) {
                undefined |= c == 0xFFFD;
                wide |= fullWidth(c);
                own += (enc == mactext::kJapanese && kana(c)) || (enc == 3 && hangul(c));
            }
            if (!undefined && wide) { ++score[enc]; native[enc] += own; }
        }
    }
    uint32_t best = 0;
    long bestScore = 0, bestNative = -1;
    for (uint32_t enc : kTwoByteEncodings) {
        const long s = score[enc];
        if (s > bestScore || (s == bestScore && s > 0 && native[enc] > bestNative)) {
            best = enc; bestScore = s; bestNative = native[enc];
        }
    }
    if (bestScore >= 3 && size_t(bestScore) * 2 >= highNames) {
        NameScriptGuess g;
        g.encoding = best;
        g.reason = std::to_string(bestScore) + " of " + std::to_string(highNames) +
                   " names with non-ASCII bytes read as this script";
        return g;
    }
    return std::nullopt;
}

}  // namespace happymac::hfs
