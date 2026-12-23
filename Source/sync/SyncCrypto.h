#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <cstdint>
#include <vector>

#if JUCE_WINDOWS
 #pragma comment(lib, "bcrypt.lib")
extern "C" __declspec(dllimport) long __stdcall BCryptGenRandom(void* hAlgorithm, unsigned char* pbBuffer,
                                                              unsigned long cbBuffer, unsigned long dwFlags);
#endif

/**
 * Crypto primitives for the suite sync (docs/SYNC.md), wire-compatible with TrainLog's Godot
 * engine (mbedtls underneath):
 *   - SHA-256 (incremental, so files and request bodies are hashed as they stream) and HMAC-SHA256;
 *   - a CSPRNG (BCryptGenRandom / /dev/urandom), never juce::Random, for secrets, nonces and keys;
 *   - RSA-2048 with PKCS#1 v1.5 type-2 padding (what Godot's Crypto.encrypt/decrypt use: mbedtls
 *     pk_encrypt on an RSA context with its default MBEDTLS_RSA_PKCS_V15 padding), with public keys
 *     exchanged as SubjectPublicKeyInfo PEM ("-----BEGIN PUBLIC KEY-----", as CryptoKey.save_to_string(true)).
 * juce_cryptography isn't a module of this app (and its SHA256 can't be fed incrementally, its RSAKey
 * is a private format), so these are self-contained; juce::BigInteger (juce_core) is only used for
 * the one-off key arithmetic, the hot modular exponentiation is a 32-bit-limb Montgomery ladder here.
 */
namespace Sync::Crypto
{
    // ------------------------------------------------------------------ SHA-256
    class Sha256
    {
    public:
        Sha256() { reset(); }

        void reset()
        {
            static constexpr uint32_t init[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                                  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
            for (int i = 0; i < 8; ++i) h[i] = init[i];
            total = 0;
            used = 0;
        }

        void update(const void* data, size_t n)
        {
            auto* p = static_cast<const uint8_t*>(data);
            total += n;
            if (used > 0)
            {
                const size_t take = std::min(n, (size_t) 64 - used);
                std::memcpy(block + used, p, take);
                used += take; p += take; n -= take;
                if (used == 64) { compress(block); used = 0; }
            }
            while (n >= 64) { compress(p); p += 64; n -= 64; }
            if (n > 0) { std::memcpy(block, p, n); used = n; }
        }

        void update(const juce::MemoryBlock& m) { update(m.getData(), m.getSize()); }
        void update(const juce::String& s) { update(s.toRawUTF8(), s.getNumBytesAsUTF8()); }

        std::array<uint8_t, 32> finish()
        {
            const uint64_t bits = total * 8;
            const uint8_t pad = 0x80;
            update(&pad, 1);
            const uint8_t zero = 0;
            while (used != 56) update(&zero, 1);
            uint8_t len[8];
            for (int i = 0; i < 8; ++i) len[i] = (uint8_t) (bits >> (56 - 8 * i));
            update(len, 8);
            std::array<uint8_t, 32> out{};
            for (int i = 0; i < 8; ++i)
                for (int j = 0; j < 4; ++j)
                    out[(size_t) (i * 4 + j)] = (uint8_t) (h[i] >> (24 - 8 * j));
            reset();
            return out;
        }

    private:
        uint32_t h[8];
        uint64_t total = 0;
        uint8_t block[64];
        size_t used = 0;

        static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

        void compress(const uint8_t* p)
        {
            static constexpr uint32_t k[64] = {
                0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
                0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
                0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
                0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
                0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
                0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
                0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
                0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
            uint32_t w[64];
            for (int i = 0; i < 16; ++i)
                w[i] = (uint32_t) p[i * 4] << 24 | (uint32_t) p[i * 4 + 1] << 16 | (uint32_t) p[i * 4 + 2] << 8 | p[i * 4 + 3];
            for (int i = 16; i < 64; ++i)
            {
                const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
                const uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 64; ++i)
            {
                const uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
                const uint32_t ch = (e & f) ^ (~e & g);
                const uint32_t t1 = hh + S1 + ch + k[i] + w[i];
                const uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
                const uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
                const uint32_t t2 = S0 + mj;
                hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        }
    };

    inline juce::String hex(const void* data, size_t n)
    {
        static const char* digits = "0123456789abcdef";
        auto* p = static_cast<const uint8_t*>(data);
        juce::String s;
        s.preallocateBytes(n * 2 + 1);
        for (size_t i = 0; i < n; ++i)
        {
            s += juce::String::charToString((juce::juce_wchar) digits[p[i] >> 4]);
            s += juce::String::charToString((juce::juce_wchar) digits[p[i] & 15]);
        }
        return s;
    }

    template <size_t N>
    inline juce::String hex(const std::array<uint8_t, N>& a) { return hex(a.data(), N); }

    inline juce::MemoryBlock unhex(const juce::String& s)
    {
        juce::MemoryBlock m;
        if (s.length() % 2 != 0) return m;
        for (int i = 0; i < s.length(); i += 2)
        {
            const int hi = juce::CharacterFunctions::getHexDigitValue(s[i]);
            const int lo = juce::CharacterFunctions::getHexDigitValue(s[i + 1]);
            if (hi < 0 || lo < 0) return {};
            const uint8_t b = (uint8_t) (hi * 16 + lo);
            m.append(&b, 1);
        }
        return m;
    }

    inline juce::String sha256Hex(const void* data, size_t n) { Sha256 c; c.update(data, n); return hex(c.finish()); }
    inline juce::String sha256Hex(const juce::MemoryBlock& m) { return sha256Hex(m.getData(), m.getSize()); }
    /** sha256 of the UTF-8 bytes (GDScript String.sha256_text). */
    inline juce::String sha256Text(const juce::String& s) { return sha256Hex(s.toRawUTF8(), s.getNumBytesAsUTF8()); }

    /** Streams a file through SHA-256 (1 MB chunks). "" when it can't be read. */
    inline juce::String sha256File(const juce::File& f)
    {
        juce::FileInputStream in(f);
        if (!in.openedOk()) return {};
        Sha256 c;
        juce::HeapBlock<char> buf(1 << 20);
        for (;;)
        {
            const int n = in.read(buf.get(), 1 << 20);
            if (n <= 0) break;
            c.update(buf.get(), (size_t) n);
        }
        return hex(c.finish());
    }

    /** HMAC-SHA256 (RFC 2104), hex. */
    inline juce::String hmacHex(const void* key, size_t keyLen, const void* msg, size_t msgLen)
    {
        uint8_t k[64] = {};
        if (keyLen > 64)
        {
            Sha256 c; c.update(key, keyLen);
            const auto d = c.finish();
            std::memcpy(k, d.data(), 32);
        }
        else if (keyLen > 0)
            std::memcpy(k, key, keyLen);
        uint8_t ipad[64], opad[64];
        for (int i = 0; i < 64; ++i) { ipad[i] = (uint8_t) (k[i] ^ 0x36); opad[i] = (uint8_t) (k[i] ^ 0x5c); }
        Sha256 inner; inner.update(ipad, 64); inner.update(msg, msgLen);
        const auto ih = inner.finish();
        Sha256 outer; outer.update(opad, 64); outer.update(ih.data(), 32);
        return hex(outer.finish());
    }

    inline juce::String hmacHex(const juce::MemoryBlock& key, const juce::String& msg)
    {
        return hmacHex(key.getData(), key.getSize(), msg.toRawUTF8(), msg.getNumBytesAsUTF8());
    }

    // ------------------------------------------------------------------ randomness
    inline bool secureRandom(void* out, size_t n)
    {
       #if JUCE_WINDOWS
        constexpr unsigned long BCRYPT_USE_SYSTEM_PREFERRED_RNG_ = 0x00000002;
        return BCryptGenRandom(nullptr, static_cast<unsigned char*>(out), (unsigned long) n, BCRYPT_USE_SYSTEM_PREFERRED_RNG_) == 0;
       #else
        if (auto* f = std::fopen("/dev/urandom", "rb"))
        {
            const size_t got = std::fread(out, 1, n, f);
            std::fclose(f);
            return got == n;
        }
        return false;
       #endif
    }

    inline juce::MemoryBlock randomBytes(size_t n)
    {
        juce::MemoryBlock m(n, true);
        if (!secureRandom(m.getData(), n))
        {
            // Should never happen; fall back to a seeded-from-everything juce::Random rather than zeros.
            juce::Random r;
            r.setSeedRandomly();
            for (size_t i = 0; i < n; ++i) static_cast<uint8_t*>(m.getData())[i] = (uint8_t) r.nextInt(256);
        }
        return m;
    }

    inline juce::String randomHex(size_t n) { const auto m = randomBytes(n); return hex(m.getData(), m.getSize()); }

    // ------------------------------------------------------------------ big numbers (unsigned, 32-bit limbs, little-endian)
    using Limbs = std::vector<uint32_t>;

    inline Limbs limbsFromBytesBE(const uint8_t* p, size_t n, size_t limbs = 0)
    {
        if (limbs == 0) limbs = (n + 3) / 4;
        Limbs out(limbs, 0);
        for (size_t i = 0; i < n; ++i)
        {
            const size_t bytePos = n - 1 - i;    // position from the least significant end
            if (bytePos / 4 < limbs)
                out[bytePos / 4] |= (uint32_t) p[i] << (8 * (bytePos % 4));
        }
        return out;
    }

    inline std::vector<uint8_t> limbsToBytesBE(const Limbs& a, size_t n)
    {
        std::vector<uint8_t> out(n, 0);
        for (size_t i = 0; i < n; ++i)
        {
            const size_t bytePos = n - 1 - i;
            if (bytePos / 4 < a.size())
                out[i] = (uint8_t) (a[bytePos / 4] >> (8 * (bytePos % 4)));
        }
        return out;
    }

    inline void trim(Limbs& a) { while (a.size() > 1 && a.back() == 0) a.pop_back(); }

    inline int cmp(const Limbs& a, const Limbs& b)
    {
        const size_t n = std::max(a.size(), b.size());
        for (size_t i = n; i-- > 0;)
        {
            const uint32_t x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
            if (x != y) return x < y ? -1 : 1;
        }
        return 0;
    }

    /** a -= b (a >= b, a.size() >= b.size()). */
    inline void subInPlace(Limbs& a, const Limbs& b)
    {
        int64_t borrow = 0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            int64_t d = (int64_t) a[i] - (i < b.size() ? b[i] : 0) - borrow;
            borrow = d < 0 ? 1 : 0;
            a[i] = (uint32_t) (d + (borrow ? ((int64_t) 1 << 32) : 0));
        }
    }

    inline juce::BigInteger toJuce(const Limbs& a)
    {
        juce::MemoryBlock m(a.size() * 4, true);
        auto* p = static_cast<uint8_t*>(m.getData());
        for (size_t i = 0; i < a.size(); ++i)
            for (int j = 0; j < 4; ++j) p[i * 4 + (size_t) j] = (uint8_t) (a[i] >> (8 * j));
        juce::BigInteger b;
        b.loadFromMemoryBlock(m);
        return b;
    }

    inline Limbs fromJuce(const juce::BigInteger& b, size_t limbs)
    {
        const auto m = b.toMemoryBlock();   // little-endian bytes
        Limbs out(limbs, 0);
        auto* p = static_cast<const uint8_t*>(m.getData());
        for (size_t i = 0; i < m.getSize() && i / 4 < limbs; ++i)
            out[i / 4] |= (uint32_t) p[i] << (8 * (i % 4));
        return out;
    }

    /** Montgomery arithmetic modulo an odd n. */
    struct Mont
    {
        Limbs n;
        size_t k = 0;
        uint32_t n0inv = 0;   // -n^-1 mod 2^32
        Limbs r2;             // R^2 mod n, R = 2^(32k)

        explicit Mont(const Limbs& modulus) : n(modulus)
        {
            trim(n);
            k = n.size();
            uint32_t inv = 1;                    // Newton: inv = n0^-1 mod 2^32
            for (int i = 0; i < 5; ++i) inv *= 2 - n[0] * inv;
            n0inv = (uint32_t) (0u - inv);
            // r2 = 2^(64k) mod n by doubling 1
            Limbs x(k + 1, 0);
            x[0] = 1;
            Limbs nn = n; nn.push_back(0);
            for (size_t i = 0; i < 64 * k; ++i)
            {
                uint32_t carry = 0;
                for (size_t j = 0; j <= k; ++j) { const uint32_t v = x[j]; x[j] = (v << 1) | carry; carry = v >> 31; }
                if (cmp(x, nn) >= 0) subInPlace(x, nn);
            }
            x.resize(k);
            r2 = x;
        }

        /** a*b*R^-1 mod n (CIOS); a, b < n, k limbs. */
        Limbs mul(const Limbs& a, const Limbs& b) const
        {
            std::vector<uint64_t> t(k + 2, 0);
            for (size_t i = 0; i < k; ++i)
            {
                uint64_t c = 0;
                const uint64_t ai = a[i];
                for (size_t j = 0; j < k; ++j)
                {
                    const uint64_t s = t[j] + ai * b[j] + c;
                    t[j] = (uint32_t) s;
                    c = s >> 32;
                }
                uint64_t s = t[k] + c;
                t[k] = (uint32_t) s;
                t[k + 1] = s >> 32;
                const uint64_t m = (uint32_t) ((uint32_t) t[0] * n0inv);
                s = t[0] + m * n[0];
                c = s >> 32;
                for (size_t j = 1; j < k; ++j)
                {
                    s = t[j] + m * n[j] + c;
                    t[j - 1] = (uint32_t) s;
                    c = s >> 32;
                }
                s = t[k] + c;
                t[k - 1] = (uint32_t) s;
                t[k] = t[k + 1] + (s >> 32);
            }
            Limbs r(k + 1);
            for (size_t i = 0; i <= k; ++i) r[i] = (uint32_t) t[i];
            Limbs nn = n; nn.push_back(0);
            if (cmp(r, nn) >= 0) subInPlace(r, nn);
            r.resize(k);
            return r;
        }

        /** base^exp mod n (base < n). */
        Limbs pow(const Limbs& base, const Limbs& exp) const
        {
            Limbs b = base; b.resize(k, 0);
            const Limbs bm = mul(b, r2);
            Limbs one(k, 0); one[0] = 1;
            Limbs x = mul(one, r2);   // 1 in Montgomery form
            size_t top = exp.size() * 32;
            while (top > 0 && ((exp[(top - 1) / 32] >> ((top - 1) % 32)) & 1) == 0) --top;
            for (size_t i = top; i-- > 0;)
            {
                x = mul(x, x);
                if ((exp[i / 32] >> (i % 32)) & 1) x = mul(x, bm);
            }
            return mul(x, one);
        }
    };

    inline uint32_t modSmall(const Limbs& a, uint32_t m)
    {
        uint64_t r = 0;
        for (size_t i = a.size(); i-- > 0;) r = ((r << 32) | a[i]) % m;
        return (uint32_t) r;
    }

    inline bool isProbablePrime(const Limbs& n, int rounds)
    {
        static const std::vector<uint32_t> small = [] {
            std::vector<uint32_t> v;
            for (uint32_t c = 3; c < 2000; c += 2)
            {
                bool p = true;
                for (uint32_t d = 3; d * d <= c; d += 2) if (c % d == 0) { p = false; break; }
                if (p) v.push_back(c);
            }
            return v;
        }();
        if ((n[0] & 1) == 0) return false;
        for (auto p : small) if (modSmall(n, p) == 0) return false;
        Limbs nm1 = n; Limbs one(n.size(), 0); one[0] = 1; subInPlace(nm1, one);
        Limbs d = nm1;
        int s = 0;
        while ((d[0] & 1) == 0)
        {
            for (size_t i = 0; i < d.size(); ++i) d[i] = (d[i] >> 1) | (i + 1 < d.size() ? d[i + 1] << 31 : 0);
            ++s;
        }
        Mont mont(n);
        for (int r = 0; r < rounds; ++r)
        {
            Limbs a(n.size());
            secureRandom(a.data(), a.size() * 4);
            a.back() %= std::max<uint32_t>(1, n.back());   // a < n
            if (cmp(a, Limbs{ 2 }) < 0) a[0] = 2;
            Limbs x = mont.pow(a, d);
            if (cmp(x, one) == 0 || cmp(x, nm1) == 0) continue;
            bool witness = true;
            for (int i = 1; i < s && witness; ++i)
            {
                // x = x^2 mod n
                x = mont.pow(x, Limbs{ 2 });
                if (cmp(x, nm1) == 0) witness = false;
            }
            if (witness) return false;
        }
        return true;
    }

    inline Limbs randomPrime(int bits)
    {
        const size_t limbs = (size_t) bits / 32;
        for (;;)
        {
            Limbs p(limbs);
            secureRandom(p.data(), limbs * 4);
            p.back() |= 0xC0000000u;   // top two bits: p*q has exactly 2*bits bits
            p[0] |= 1;
            if (modSmall(p, 65537) == 1) continue;   // gcd(e, p-1) must be 1
            if (isProbablePrime(p, 24)) return p;
        }
    }

    // ------------------------------------------------------------------ ASN.1 DER (just enough for RSA keys)
    namespace Der
    {
        inline void putLen(std::vector<uint8_t>& out, size_t n)
        {
            if (n < 128) { out.push_back((uint8_t) n); return; }
            std::vector<uint8_t> b;
            while (n > 0) { b.insert(b.begin(), (uint8_t) (n & 0xff)); n >>= 8; }
            out.push_back((uint8_t) (0x80 | b.size()));
            out.insert(out.end(), b.begin(), b.end());
        }
        inline std::vector<uint8_t> tlv(uint8_t tag, const std::vector<uint8_t>& content)
        {
            std::vector<uint8_t> out{ tag };
            putLen(out, content.size());
            out.insert(out.end(), content.begin(), content.end());
            return out;
        }
        inline std::vector<uint8_t> integer(const Limbs& a)
        {
            auto b = limbsToBytesBE(a, a.size() * 4);
            size_t z = 0;
            while (z + 1 < b.size() && b[z] == 0) ++z;
            b.erase(b.begin(), b.begin() + (std::ptrdiff_t) z);
            if (b[0] & 0x80) b.insert(b.begin(), 0);
            return tlv(0x02, b);
        }
        inline std::vector<uint8_t> cat(std::initializer_list<std::vector<uint8_t>> parts)
        {
            std::vector<uint8_t> out;
            for (auto& p : parts) out.insert(out.end(), p.begin(), p.end());
            return out;
        }

        struct Reader
        {
            const uint8_t* p; size_t n; size_t pos = 0;
            bool ok = true;
            /** Reads one TLV; returns the tag, sets [start, len) of its content. */
            int next(size_t& start, size_t& len)
            {
                if (pos + 2 > n) { ok = false; return -1; }
                const int tag = p[pos++];
                size_t l = p[pos++];
                if (l & 0x80)
                {
                    const size_t cnt = l & 0x7f;
                    if (cnt == 0 || cnt > 4 || pos + cnt > n) { ok = false; return -1; }
                    l = 0;
                    for (size_t i = 0; i < cnt; ++i) l = (l << 8) | p[pos++];
                }
                if (pos + l > n) { ok = false; return -1; }
                start = pos; len = l;
                return tag;
            }
        };
    }

    struct RsaPublicKey
    {
        Limbs n, e;
        size_t bytes() const { Limbs t = n; trim(t); size_t b = t.size() * 4; while (b > 0 && ((t[(b - 1) / 4] >> (8 * ((b - 1) % 4))) & 0xff) == 0) --b; return b; }
        bool isValid() const { return !n.empty() && bytes() >= 128 && (n[0] & 1) == 1 && !e.empty(); }
    };

    struct RsaPrivateKey
    {
        RsaPublicKey pub;
        Limbs d;
        bool isValid() const { return pub.isValid() && !d.empty(); }
    };

    inline juce::String pemWrap(const std::vector<uint8_t>& der, const juce::String& label)
    {
        const auto b64 = juce::Base64::toBase64(der.data(), der.size());
        juce::String s = "-----BEGIN " + label + "-----\n";
        for (int i = 0; i < b64.length(); i += 64) s += b64.substring(i, i + 64) + "\n";
        return s + "-----END " + label + "-----\n";
    }

    /** SubjectPublicKeyInfo PEM, as mbedtls_pk_write_pubkey_pem (Godot CryptoKey.save_to_string(true)). */
    inline juce::String publicKeyToPem(const RsaPublicKey& k)
    {
        using namespace Der;
        const std::vector<uint8_t> rsaOid{ 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00 };
        const auto algo = tlv(0x30, rsaOid);
        auto rsaKey = tlv(0x30, cat({ integer(k.n), integer(k.e) }));
        rsaKey.insert(rsaKey.begin(), 0x00);   // BIT STRING: no unused bits
        return pemWrap(tlv(0x30, cat({ algo, tlv(0x03, rsaKey) })), "PUBLIC KEY");
    }

    /** Parses "BEGIN PUBLIC KEY" (SPKI) or "BEGIN RSA PUBLIC KEY" (PKCS#1) PEM. */
    inline bool publicKeyFromPem(const juce::String& pem, RsaPublicKey& out)
    {
        const bool pkcs1 = pem.contains("BEGIN RSA PUBLIC KEY");
        juce::String body;
        for (auto line : juce::StringArray::fromLines(pem))
        {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("-----")) continue;
            body += line;
        }
        juce::MemoryOutputStream raw;
        if (body.isEmpty() || !juce::Base64::convertFromBase64(raw, body)) return false;
        Der::Reader r{ static_cast<const uint8_t*>(raw.getData()), raw.getDataSize() };
        size_t s = 0, l = 0;
        if (r.next(s, l) != 0x30) return false;   // outer SEQUENCE
        if (!pkcs1)
        {
            r.pos = s;
            size_t as = 0, al = 0;
            if (r.next(as, al) != 0x30) return false;   // AlgorithmIdentifier
            static const uint8_t oid[] = { 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01 };
            if (al < sizeof(oid) || std::memcmp(r.p + as, oid, sizeof(oid)) != 0) return false;
            r.pos = as + al;
            size_t bs = 0, bl = 0;
            if (r.next(bs, bl) != 0x03 || bl < 2 || r.p[bs] != 0) return false;   // BIT STRING
            r.pos = bs + 1;
            if (r.next(s, l) != 0x30) return false;   // RSAPublicKey SEQUENCE
        }
        r.pos = s;
        size_t ns = 0, nl = 0, es = 0, el = 0;
        if (r.next(ns, nl) != 0x02) return false;
        r.pos = ns + nl;
        if (r.next(es, el) != 0x02) return false;
        out.n = limbsFromBytesBE(r.p + ns, nl);
        out.e = limbsFromBytesBE(r.p + es, el);
        trim(out.n); trim(out.e);
        return r.ok && out.isValid();
    }

    /** A new RSA key (e = 65537). 2048 bits takes well under a second in Release. */
    inline RsaPrivateKey generateRsa(int bits = 2048)
    {
        for (;;)
        {
            const Limbs p = randomPrime(bits / 2);
            Limbs q = randomPrime(bits / 2);
            if (cmp(p, q) == 0) continue;
            const auto P = toJuce(p), Q = toJuce(q);
            const auto N = P * Q;
            const auto phi = (P - 1) * (Q - 1);
            juce::BigInteger D(65537);
            D.inverseModulo(phi);
            // check e*d = 1 mod phi
            auto chk = D * juce::BigInteger(65537);
            juce::BigInteger rem;
            chk.divideBy(phi, rem);
            if (rem != juce::BigInteger(1)) continue;
            RsaPrivateKey k;
            k.pub.n = fromJuce(N, (size_t) bits / 32);
            k.pub.e = Limbs{ 65537 };
            k.d = fromJuce(D, (size_t) bits / 32);
            return k;
        }
    }

    /** RSAES-PKCS1-v1_5 encryption (RFC 8017 7.2.1). Empty when the message is too long. */
    inline juce::MemoryBlock rsaEncrypt(const RsaPublicKey& key, const void* msg, size_t mlen)
    {
        const size_t k = key.bytes();
        if (!key.isValid() || mlen + 11 > k) return {};
        std::vector<uint8_t> em(k, 0);
        em[1] = 0x02;
        const size_t ps = k - 3 - mlen;
        for (size_t i = 0; i < ps; ++i)
        {
            uint8_t b = 0;
            while (b == 0) secureRandom(&b, 1);
            em[2 + i] = b;
        }
        em[2 + ps] = 0x00;
        std::memcpy(em.data() + 3 + ps, msg, mlen);
        Limbs n = key.n; trim(n);
        Mont mont(n);
        const Limbs m = limbsFromBytesBE(em.data(), k, n.size());
        const auto c = limbsToBytesBE(mont.pow(m, key.e), k);
        return juce::MemoryBlock(c.data(), c.size());
    }

    /** RSAES-PKCS1-v1_5 decryption. Empty on any padding error. */
    inline juce::MemoryBlock rsaDecrypt(const RsaPrivateKey& key, const juce::MemoryBlock& ct)
    {
        const size_t k = key.pub.bytes();
        if (!key.isValid() || ct.getSize() != k) return {};
        Limbs n = key.pub.n; trim(n);
        const Limbs c = limbsFromBytesBE(static_cast<const uint8_t*>(ct.getData()), k, n.size());
        if (cmp(c, n) >= 0) return {};
        Mont mont(n);
        const auto em = limbsToBytesBE(mont.pow(c, key.d), k);
        if (em[0] != 0 || em[1] != 2) return {};
        size_t i = 2;
        while (i < k && em[i] != 0) ++i;
        if (i >= k || i < 10) return {};
        return juce::MemoryBlock(em.data() + i + 1, k - i - 1);
    }
}
