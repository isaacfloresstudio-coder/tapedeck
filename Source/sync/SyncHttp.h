#pragma once

#include <juce_core/juce_core.h>
#include <map>

/**
 * The tiny HTTP/1.1 subset the suite sync speaks (docs/SYNC.md, Implementation notes): one request
 * per connection, Content-Length only (no chunked), "Connection: close". Shared by SyncHost and
 * SyncClient. juce::StreamingSocket is used in non-blocking mode throughout (JUCE flips the mode on
 * every read), so writes wait for writability instead of blocking.
 */
namespace Sync::Http
{
    constexpr int HEAD_MAX = 16384;
    constexpr int CHUNK = 256 * 1024;

    inline juce::String statusText(int s)
    {
        switch (s)
        {
            case 200: return "OK";
            case 400: return "Bad Request";
            case 401: return "Unauthorized";
            case 403: return "Forbidden";
            case 404: return "Not Found";
            case 409: return "Conflict";
            case 411: return "Length Required";
            case 413: return "Payload Too Large";
            case 431: return "Request Header Fields Too Large";
            case 500: return "Internal Server Error";
            default:  return "Error";
        }
    }

    /** Writes everything; false on error or when the peer stops reading for timeoutMs. */
    inline bool writeAll(juce::StreamingSocket& s, const void* data, size_t n, int timeoutMs)
    {
        auto* p = static_cast<const char*>(data);
        size_t done = 0;
        int stalls = 0;
        while (done < n)
        {
            const int w = s.write(p + done, (int) std::min<size_t>(n - done, (size_t) CHUNK));
            if (w > 0) { done += (size_t) w; stalls = 0; continue; }
            if (s.waitUntilReady(false, timeoutMs) != 1) return false;
            if (++stalls > 200) return false;
        }
        return true;
    }

    inline bool writeAll(juce::StreamingSocket& s, const juce::String& text, int timeoutMs)
    {
        return writeAll(s, text.toRawUTF8(), text.getNumBytesAsUTF8(), timeoutMs);
    }

    /** Reads what is available (waits up to timeoutMs). >0 bytes, 0 = peer closed, -1 = timeout/error. */
    inline int readSome(juce::StreamingSocket& s, void* buf, int max, int timeoutMs)
    {
        const int r = s.waitUntilReady(true, timeoutMs);
        if (r != 1) return -1;
        const int n = s.read(buf, max, false);
        return n < 0 ? -1 : n;
    }

    /** After a response: wait (up to ms) for the peer to close before closing ourselves, so the
        last bytes aren't lost to a reset (what Godot's host does in its "drain" state). */
    inline void drain(juce::StreamingSocket& s, int ms)
    {
        char buf[4096];
        const auto t0 = juce::Time::getMillisecondCounter();
        while ((int) (juce::Time::getMillisecondCounter() - t0) < ms)
        {
            const int n = readSome(s, buf, (int) sizeof(buf), 100);
            if (n == 0) break;
        }
    }

    /** RFC 3986 percent-encoding of everything but unreserved chars (Godot String.uri_encode). */
    inline juce::String uriEncode(const juce::String& s)
    {
        static const char* hexd = "0123456789ABCDEF";
        juce::String out;
        const char* p = s.toRawUTF8();
        for (; *p != 0; ++p)
        {
            const auto c = (unsigned char) *p;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
                out += juce::String::charToString((juce::juce_wchar) c);
            else
            {
                out += "%";
                out += juce::String::charToString((juce::juce_wchar) hexd[c >> 4]);
                out += juce::String::charToString((juce::juce_wchar) hexd[c & 15]);
            }
        }
        return out;
    }

    /** Percent-decoding (UTF-8); "+" is a space, as Godot's uri_decode. */
    inline juce::String uriDecode(const juce::String& s)
    {
        juce::MemoryOutputStream out;
        const char* p = s.toRawUTF8();
        for (; *p != 0; ++p)
        {
            if (*p == '%' && p[1] != 0 && p[2] != 0)
            {
                const int hi = juce::CharacterFunctions::getHexDigitValue((juce::juce_wchar) (unsigned char) p[1]);
                const int lo = juce::CharacterFunctions::getHexDigitValue((juce::juce_wchar) (unsigned char) p[2]);
                if (hi >= 0 && lo >= 0) { out.writeByte((char) (hi * 16 + lo)); p += 2; continue; }
            }
            out.writeByte(*p == '+' ? ' ' : *p);
        }
        return juce::String::fromUTF8(static_cast<const char*>(out.getData()), (int) out.getDataSize());
    }

    struct Head
    {
        juce::String first;                      // request line or status line
        std::map<juce::String, juce::String> h;  // lower-case names
        juce::String get(const juce::String& k, const juce::String& def = {}) const { auto it = h.find(k); return it == h.end() ? def : it->second; }
        bool has(const juce::String& k) const { return h.count(k) > 0; }
    };

    inline Head parseHead(const juce::String& text)
    {
        Head out;
        auto lines = juce::StringArray::fromTokens(text, "\n", "");
        for (auto& l : lines) l = l.trimCharactersAtEnd("\r");
        if (lines.isEmpty()) return out;
        out.first = lines[0];
        for (int i = 1; i < lines.size(); ++i)
        {
            const int c = lines[i].indexOfChar(':');
            if (c > 0) out.h[lines[i].substring(0, c).trim().toLowerCase()] = lines[i].substring(c + 1).trim();
        }
        return out;
    }

    /** Reads up to the blank line. Returns false on timeout / too large / closed; `rest` = body bytes already read. */
    inline bool readHead(juce::StreamingSocket& s, juce::String& head, juce::MemoryBlock& rest, int timeoutMs, bool& tooLarge)
    {
        tooLarge = false;
        juce::MemoryBlock buf;
        char tmp[4096];
        for (;;)
        {
            const int n = readSome(s, tmp, (int) sizeof(tmp), timeoutMs);
            if (n <= 0) return false;
            const size_t before = buf.getSize();
            buf.append(tmp, (size_t) n);
            auto* b = static_cast<const char*>(buf.getData());
            const size_t from = before >= 3 ? before - 3 : 0;
            for (size_t i = from; i + 3 < buf.getSize(); ++i)
                if (b[i] == '\r' && b[i + 1] == '\n' && b[i + 2] == '\r' && b[i + 3] == '\n')
                {
                    head = juce::String::fromUTF8(b, (int) i);
                    rest = juce::MemoryBlock(b + i + 4, buf.getSize() - i - 4);
                    return true;
                }
            if (buf.getSize() > (size_t) HEAD_MAX) { tooLarge = true; return false; }
        }
    }
}
