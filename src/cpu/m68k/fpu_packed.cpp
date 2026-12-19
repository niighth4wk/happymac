// fpu_packed.cpp - the mc68881's packed decimal real format, exactly
// references: MC68881/MC68882 User's Manual sec. 3.3, 4.3, table 3-4, FMOVE;
// M68000PRM 1.5.1, table 1-7; Motorola M68040 FPSP bindec.sa 3.4, decbin.sa 3.3

#include "fpu_exact.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace happymac {

namespace {

using Extended = Mc68881::Extended;

// fpsr exception bits (figure 2-5)
constexpr uint32_t kSnan = 1u << 14, kOperr = 1u << 13, kInex2 = 1u << 9,
                   kInex1 = 1u << 8;
constexpr uint64_t kQuietBit = 1ull << 62;
constexpr unsigned kRoundNearest = 0, kRoundZero = 1, kRoundMinus = 2;
constexpr int kBias = 16383;
// the largest k-factor; a larger one is OPERR and taken as 17 (4-68)
constexpr int kMaxDigits = 17;
// the exponent a denormalised source starts from (bindec A3)
constexpr int kDenormalLog = -4933;

// --- exact unsigned integers ---

// little-endian 32-bit limbs, no leading zero limb
class Big {
public:
    Big() = default;
    explicit Big(uint64_t v) {
        while (v != 0u) { w_.push_back(uint32_t(v)); v >>= 32; }
    }

    bool zero() const { return w_.empty(); }

    void mulAdd(uint32_t m, uint32_t a = 0) {
        uint64_t carry = a;
        for (uint32_t& limb : w_) {
            const uint64_t t = uint64_t(limb) * m + carry;
            limb = uint32_t(t);
            carry = t >> 32;
        }
        if (carry != 0u) w_.push_back(uint32_t(carry));
        trim();
    }

    // the remainder; the quotient stays
    uint32_t divSmall(uint32_t d) {
        uint64_t r = 0;
        for (size_t i = w_.size(); i-- > 0;) {
            const uint64_t t = (r << 32) | w_[i];
            w_[i] = uint32_t(t / d);
            r = t % d;
        }
        trim();
        return uint32_t(r);
    }

    void shiftLeft(unsigned n) {
        if (zero() || n == 0u) return;
        const unsigned limbs = n / 32u, bits = n % 32u;
        std::vector<uint32_t> out(w_.size() + limbs + 1u, 0u);
        for (size_t i = 0; i < w_.size(); ++i) {
            const uint64_t t = uint64_t(w_[i]) << bits;
            out[i + limbs] |= uint32_t(t);
            out[i + limbs + 1u] |= uint32_t(t >> 32);
        }
        w_ = std::move(out);
        trim();
    }

    int bits() const {
        if (zero()) return 0;
        return int(w_.size() - 1u) * 32 + 32 - __builtin_clz(w_.back());
    }

    bool bit(int i) const {
        if (i < 0) return false;
        const size_t limb = size_t(i) / 32u;
        return limb < w_.size() && ((w_[limb] >> (unsigned(i) % 32u)) & 1u) != 0u;
    }

    void setBit(int i) {
        const size_t limb = size_t(i) / 32u;
        if (w_.size() <= limb) w_.resize(limb + 1u, 0u);
        w_[limb] |= 1u << (unsigned(i) % 32u);
    }

    // any bit below i
    bool anyBelow(int i) const {
        for (int b = 0; b < i && b < bits(); ++b)
            if (bit(b)) return true;
        return false;
    }

    // bits msb down to msb-63
    uint64_t top64(int msb) const {
        uint64_t v = 0;
        for (int b = msb; b > msb - 64; --b) v = (v << 1) | (bit(b) ? 1u : 0u);
        return v;
    }

    static int compare(const Big& a, const Big& b) {
        if (a.w_.size() != b.w_.size()) return a.w_.size() < b.w_.size() ? -1 : 1;
        for (size_t i = a.w_.size(); i-- > 0;)
            if (a.w_[i] != b.w_[i]) return a.w_[i] < b.w_[i] ? -1 : 1;
        return 0;
    }

    // this - b, for this >= b
    void subtract(const Big& b) {
        int64_t borrow = 0;
        for (size_t i = 0; i < w_.size(); ++i) {
            int64_t t = int64_t(w_[i]) - borrow - (i < b.w_.size() ? int64_t(b.w_[i]) : 0);
            borrow = t < 0 ? 1 : 0;
            if (t < 0) t += int64_t(1) << 32;
            w_[i] = uint32_t(t);
        }
        trim();
    }

    // twice this, plus a bit
    void doublePlus(bool b) {
        uint32_t carry = b ? 1u : 0u;
        for (uint32_t& limb : w_) {
            const uint32_t next = limb >> 31;
            limb = (limb << 1) | carry;
            carry = next;
        }
        if (carry != 0u) w_.push_back(carry);
    }

    std::string decimal() const {
        if (zero()) return "0";
        Big t = *this;
        std::string out;
        while (!t.zero()) {
            uint32_t chunk = t.divSmall(1000000000u);
            for (int i = 0; i < 9; ++i) { out.push_back(char('0' + chunk % 10u)); chunk /= 10u; }
        }
        while (out.size() > 1u && out.back() == '0') out.pop_back();
        return std::string(out.rbegin(), out.rend());
    }

private:
    void trim() { while (!w_.empty() && w_.back() == 0u) w_.pop_back(); }
    std::vector<uint32_t> w_;
};

void multiplyByPower(Big& b, uint32_t base, uint32_t chunkBase, int chunkPower, int n) {
    for (; n >= chunkPower; n -= chunkPower) b.mulAdd(chunkBase);
    for (; n > 0; --n) b.mulAdd(base);
}

// whether rounding away from zero in this mode (fpcr bits 5-4)
bool roundsUp(unsigned rmode, bool negative, bool lastOdd, int firstDropped,
              bool restDropped) {
    const bool inexact = firstDropped != 0 || restDropped;
    switch (rmode) {
        case kRoundNearest:
            return firstDropped > 5 || (firstDropped == 5 && (restDropped || lastOdd));
        case kRoundZero: return false;
        case kRoundMinus: return negative && inexact;
        default: return !negative && inexact;
    }
}

// the integer of digits x 10^-drop, rounded; leading zeros stripped
std::string roundDecimal(const std::string& digits, int drop, unsigned rmode,
                         bool negative, bool& inexact) {
    if (drop <= 0) {
        inexact = false;
        return digits + std::string(size_t(-drop), '0');
    }
    const int n = int(digits.size());
    std::string kept = drop < n ? digits.substr(0, size_t(n - drop)) : "0";
    const int first = drop <= n ? digits[size_t(n - drop)] - '0' : 0;
    bool rest = false;
    for (int i = (drop <= n ? n - drop + 1 : 0); i < n; ++i)
        if (digits[size_t(i)] != '0') rest = true;
    inexact = first != 0 || rest;
    const bool odd = ((kept.back() - '0') & 1) != 0;
    if (roundsUp(rmode, negative, odd, first, rest)) {
        int i = int(kept.size()) - 1;
        while (i >= 0 && kept[size_t(i)] == '9') kept[size_t(i--)] = '0';
        if (i < 0) kept.insert(kept.begin(), '1');
        else ++kept[size_t(i)];
    }
    size_t lead = 0;
    while (lead + 1u < kept.size() && kept[lead] == '0') ++lead;
    return kept.substr(lead);
}

// 10^p as a digit string
std::string powerOfTen(int p) { return "1" + std::string(size_t(p), '0'); }

// a < b for digit strings without leading zeros
bool lessThan(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return a.size() < b.size();
    return a < b;
}

}  // namespace

// --- move out ---

void mc68881PackedOut(const Extended& source, unsigned kField, uint32_t fpcr,
                      uint32_t out[3], uint32_t& exc) {
    exc = 0;
    const bool sign = (source.signExponent & 0x8000u) != 0u;
    const unsigned biased = source.signExponent & 0x7FFFu;
    const unsigned rmode = (fpcr >> 4) & 3u;

    // zero, infinity and nan: the register's sign and exponent word and
    // its mantissa (fpsp res_func.sa p_move); a signalling nan is quieted
    // and sets SNAN, as for S, D and X (6.1.2)
    if (biased == 0x7FFFu || source.mantissa == 0u) {
        uint64_t mantissa = source.mantissa;
        const bool nan = biased == 0x7FFFu && (mantissa << 1) != 0u;
        if (nan && (mantissa & kQuietBit) == 0u) {
            exc |= kSnan;
            mantissa |= kQuietBit;
        }
        out[0] = uint32_t(source.signExponent) << 16;
        out[1] = uint32_t(mantissa >> 32);
        out[2] = uint32_t(mantissa);
        if (source.mantissa == 0u && biased != 0x7FFFu)
            out[0] = sign ? 0x80000000u : 0u;
        return;
    }

    // the k-factor, a seven-bit twos complement integer (4-68)
    const int k = (kField & 0x40u) ? int(kField & 0x7Fu) - 128 : int(kField & 0x7Fu);

    // the value is mantissa x 2^e; normalised, an exponent <= 0 is a
    // denormal (bindec A1)
    const int e = int(biased) - kBias - 63;
    const int normalised = int(biased) - __builtin_clzll(source.mantissa);
    const bool denormal = normalised <= 0;

    // its decimal digits: digits x 10^-places
    Big b(source.mantissa);
    int places = 0;
    if (e >= 0) {
        b.shiftLeft(unsigned(e));
    } else {
        multiplyByPower(b, 5u, 1220703125u, 13, -e);   // 5^13
        places = -e;
    }
    const std::string digits = b.decimal();

    // ILOG: the decimal exponent of the leading digit (bindec A3)
    int ilog = denormal ? kDenormalLog : int(digits.size()) - 1 - places;

    std::string yint;
    bool inexact = false;
    int len = 0;
    for (int pass = 0; pass < 2; ++pass) {
        // LEN: digits kept, from k (A6)
        len = k > 0 ? k : ilog + 1 - k;
        if (len <= 0) len = 1;
        if (len > kMaxDigits) {
            len = kMaxDigits;
            if (k > 0) exc |= kOperr;
        }
        // a value below the last place k keeps is shown at that place (A7)
        if (k <= 0 && ilog < k) ilog = k;
        // YINT: the value scaled to LEN integer digits, rounded (A9-A12)
        yint = roundDecimal(digits, places + ilog + 1 - len, rmode, sign, inexact);

        // checked once: too few digits or too many moves ILOG (A13)
        const std::string tenToLen = powerOfTen(len);
        if (pass == 0) {
            if (!denormal && lessThan(yint, powerOfTen(len - 1))) { --ilog; continue; }
            if (lessThan(tenToLen, yint)) { ++ilog; continue; }
            if (yint == tenToLen) { yint.pop_back(); ++ilog; }
            break;
        }
        // a second pass corrects only an exact power of ten
        if (yint == tenToLen) { yint.pop_back(); ++ilog; ++len; }
    }
    if (inexact) exc |= kInex2;

    // the mantissa: LEN digits from the integer digit down (A14)
    std::string mantissa = yint == "0" ? std::string(size_t(len), '0')
                                       : std::string(size_t(len) - yint.size(), '0') + yint;
    uint64_t fraction = 0;
    for (size_t i = 1; i <= 16u; ++i)
        fraction = (fraction << 4) | (i < mantissa.size() ? unsigned(mantissa[i] - '0') : 0u);

    // the exponent: four digits; a zero result shows 1, or for a
    // denormal 4933 unless k is negative (A15)
    int shown = ilog < 0 ? -ilog : ilog;
    if (yint == "0") shown = !denormal ? 1 : (k < 0 ? shown : -kDenormalLog);
    const unsigned e0 = unsigned(shown % 10), e1 = unsigned(shown / 10 % 10),
                   e2 = unsigned(shown / 100 % 10), e3 = unsigned(shown / 1000 % 10);
    // a fourth exponent digit is OPERR (4.3)
    if (e3 != 0u) exc |= kOperr;

    out[0] = (sign ? 0x80000000u : 0u) | (ilog < 0 ? 0x40000000u : 0u) |
             (e2 << 24) | (e1 << 20) | (e0 << 16) | (e3 << 12) |
             unsigned(mantissa[0] - '0');
    out[1] = uint32_t(fraction >> 32);
    out[2] = uint32_t(fraction);
}

// --- move in ---

Extended mc68881PackedIn(const uint32_t in[3], uint32_t fpcr, uint32_t& exc) {
    exc = 0;
    const bool sign = (in[0] & 0x80000000u) != 0u;
    const bool expSign = (in[0] & 0x40000000u) != 0u;
    const uint64_t fraction = (uint64_t(in[1]) << 32) | in[2];
    Extended x;

    // SE, both Y bits and exponent $FFF: infinity, or a nan whose
    // fraction is the mantissa bit for bit (table 3-4, note 1)
    if ((in[0] & 0x7FFF0000u) == 0x7FFF0000u) {
        x.signExponent = uint16_t((sign ? 0x8000u : 0u) | 0x7FFFu);
        x.mantissa = fraction;
        return x;
    }
    // a zero integer digit and fraction is zero, whatever the exponent
    if ((in[0] & 0xFu) == 0u && fraction == 0u) {
        x.signExponent = sign ? 0x8000u : 0u;
        return x;
    }

    // 17 integer digits and the exponent less 16; a non-decimal digit
    // weighs what it reads (table 3-4, note 2; decbin A1-A2)
    Big n(in[0] & 0xFu);
    for (int i = 15; i >= 0; --i) n.mulAdd(10u, uint32_t(fraction >> (4 * i)) & 0xFu);
    const int digitsExp = int(((in[0] >> 24) & 0xFu) * 100u + ((in[0] >> 20) & 0xFu) * 10u +
                              ((in[0] >> 16) & 0xFu));
    const int exponent = (expSign ? -digitsExp : digitsExp) - 16;

    // the value as an integer x 2^scale, with a sticky remainder
    Big m;
    int scale = 0;
    bool sticky = false;
    if (exponent >= 0) {
        m = n;
        multiplyByPower(m, 10u, 1000000000u, 9, exponent);
    } else {
        Big d(1);
        multiplyByPower(d, 10u, 1000000000u, 9, -exponent);
        // enough quotient bits for 64 and a round bit
        const int s = d.bits() - n.bits() + 66 > 0 ? d.bits() - n.bits() + 66 : 0;
        Big r;
        for (int i = n.bits() + s - 1; i >= 0; --i) {
            r.doublePlus(i >= s && n.bit(i - s));
            if (Big::compare(r, d) >= 0) {
                r.subtract(d);
                m.setBit(i);
            }
        }
        sticky = !r.zero();
        scale = -s;
    }

    // rounded to 64 bits in the fpcr's mode; precision follows in the
    // operation (decbin pwrten); never out of range (3.3)
    const int msb = m.bits() - 1;
    uint64_t mant = msb >= 63 ? m.top64(msb) : 0u;
    if (msb < 63) {
        for (int b = msb; b >= 0; --b) mant = (mant << 1) | (m.bit(b) ? 1u : 0u);
        mant <<= unsigned(63 - msb);
    }
    const bool round = msb >= 64 && m.bit(msb - 64);
    const bool rest = sticky || (msb >= 65 && m.anyBelow(msb - 64));
    int biased = msb + scale + kBias;
    const unsigned rmode = (fpcr >> 4) & 3u;
    bool up = false;
    switch (rmode) {
        case kRoundNearest: up = round && (rest || (mant & 1u)); break;
        case kRoundZero: break;
        case kRoundMinus: up = sign && (round || rest); break;
        default: up = !sign && (round || rest); break;
    }
    if (round || rest) exc |= kInex1;
    if (up && ++mant == 0u) {
        mant = 1ull << 63;
        ++biased;
    }
    x.signExponent = uint16_t((sign ? 0x8000u : 0u) | unsigned(biased));
    x.mantissa = mant;
    return x;
}

}  // namespace happymac
