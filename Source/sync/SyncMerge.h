#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <vector>
#include "SyncManifest.h"

/**
 * Three-way merges for the suite sync (docs/SYNC.md section 4), ported from TrainLog's
 * scripts/sync/sync_merge.gd (diff3, merge_keys, merge_id_list; checked against
 * tests/sync/vectors.json), plus TapeDeck's adapter: the app-specific hooks the GDScript
 * engine calls on its adapter (APP, excludes, is_mergeable/merge, conflict copies,
 * is_starter_library, conflict_notice).
 *
 * TapeDeck's rules:
 *   - <Book>/book.json is merged: songs = union by song id (a song in base but missing on one
 *     side was deleted there; two ids for one song folder keep the ordering side's), order from
 *     the side whose book.json changed (local if both), other fields three-way, both-changed ->
 *     the side with the later "modified"; the book "id" -> the PC's (remote on the phone).
 *   - song.dawproj and audio (*.wav) are never merged: a file changed on both sides keeps the
 *     local one and saves the peer's next to it as "<name> (conflict <Peer> <yyyy-mm-dd>).<ext>".
 */
namespace Sync
{
    namespace Merge
    {
        // ------------------------------------------------------------ JSON helpers
        inline juce::String canon(const juce::var& v);

        inline juce::String canonNumber(const juce::var& v)
        {
            if (v.isInt() || v.isInt64() || v.isBool()) return v.isBool() ? ((bool) v ? "true" : "false") : juce::String((juce::int64) v);
            const double d = (double) v;
            if (std::isfinite(d) && d == std::floor(d) && std::abs(d) < 9.0e15) return juce::String((juce::int64) d);
            return juce::String(d, 17);
        }

        /** Stable text form of any JSON value (sorted keys; 1 and 1.0 equal) for equality tests. */
        inline juce::String canon(const juce::var& v)
        {
            if (v.isVoid() || v.isUndefined()) return "null";
            if (v.isBool() || v.isInt() || v.isInt64() || v.isDouble()) return canonNumber(v);
            if (v.isString()) return juce::JSON::toString(v, true);
            if (auto* a = v.getArray())
            {
                juce::StringArray parts;
                for (auto& x : *a) parts.add(canon(x));
                return "[" + parts.joinIntoString(",") + "]";
            }
            if (auto* o = v.getDynamicObject())
            {
                juce::StringArray keys;
                for (auto& p : o->getProperties()) keys.add(p.name.toString());
                keys.sort(false);
                juce::StringArray parts;
                for (auto& k : keys) parts.add(juce::JSON::toString(juce::var(k), true) + ":" + canon(o->getProperty(k)));
                return "{" + parts.joinIntoString(",") + "}";
            }
            return juce::JSON::toString(v, true);
        }

        inline bool same(const juce::var& x, const juce::var& y) { return canon(x) == canon(y); }

        using Prefer = std::function<juce::String(const juce::String& key)>;
        inline Prefer preferAlways(const juce::String& side) { return [side](const juce::String&) { return side; }; }

        /** Three-way for one value (void = absent). Returns the value; sets bothChanged. */
        inline juce::var mergeValue(const juce::var& base, const juce::var& local, const juce::var& remote, const juce::String& prefer, bool* bothChanged = nullptr)
        {
            if (bothChanged) *bothChanged = false;
            if (same(local, remote)) return local;
            if (same(local, base)) return remote;
            if (same(remote, base)) return local;
            if (bothChanged) *bothChanged = true;
            return prefer == "local" ? local : remote;
        }

        inline juce::var getKey(const juce::var& o, const juce::String& k)
        {
            if (auto* d = o.getDynamicObject())
                if (d->hasProperty(k)) return d->getProperty(k);
            return {};
        }

        inline juce::StringArray keysOf(const juce::var& o)
        {
            juce::StringArray k;
            if (auto* d = o.getDynamicObject())
                for (auto& p : d->getProperties()) k.add(p.name.toString());
            return k;
        }

        /** Per-key three-way merge of two JSON objects. Keys in `skip` are left out. */
        inline juce::var mergeKeys(const juce::var& base, const juce::var& local, const juce::var& remote,
                                   const juce::StringArray& skip = {}, Prefer prefer = preferAlways("local"))
        {
            auto keys = keysOf(local);
            for (auto& k : keysOf(remote)) keys.addIfNotAlreadyThere(k);
            for (auto& k : keysOf(base)) keys.addIfNotAlreadyThere(k);
            auto* out = new juce::DynamicObject();
            for (auto& k : keys)
            {
                if (skip.contains(k)) continue;
                const auto v = mergeValue(getKey(base, k), getKey(local, k), getKey(remote, k), prefer(k));
                if (!v.isVoid()) out->setProperty(k, v);
            }
            return juce::var(out);
        }

        inline std::map<juce::String, juce::var> byId(const juce::var& list, const juce::String& idKey)
        {
            std::map<juce::String, juce::var> m;
            if (auto* a = list.getArray())
                for (auto& rec : *a)
                    if (rec.isObject() && rec.hasProperty(idKey))
                        m[rec[juce::Identifier(idKey)].toString()] = rec;
            return m;
        }

        /** Three-way union of arrays of records keyed by idKey (see sync_merge.gd merge_id_list). */
        inline juce::var mergeIdList(const juce::var& base, const juce::var& local, const juce::var& remote,
                                     const juce::String& idKey = "id", const juce::String& orderFrom = "local",
                                     Prefer prefer = preferAlways("local"), const juce::String& dedupeKey = {})
        {
            const auto bm = byId(base, idKey), lm = byId(local, idKey), rm = byId(remote, idKey);
            const auto& first = orderFrom == "local" ? local : remote;
            const auto& second = orderFrom == "local" ? remote : local;
            juce::StringArray order;
            if (auto* a = first.getArray())
                for (auto& rec : *a)
                {
                    const auto id = rec.isObject() ? rec.getProperty(juce::Identifier(idKey), "").toString() : juce::String();
                    if (id.isNotEmpty()) order.addIfNotAlreadyThere(id);
                }
            juce::String prev;
            if (auto* a = second.getArray())
                for (auto& rec : *a)
                {
                    const auto id = rec.isObject() ? rec.getProperty(juce::Identifier(idKey), "").toString() : juce::String();
                    if (id.isEmpty()) continue;
                    if (!order.contains(id))
                        order.insert(prev.isNotEmpty() ? order.indexOf(prev) + 1 : 0, id);
                    prev = id;
                }
            const auto firstIds = byId(first, idKey);
            juce::Array<juce::var> out;
            for (auto& id : order)
            {
                const bool inB = bm.count(id) > 0, inL = lm.count(id) > 0, inR = rm.count(id) > 0;
                if (inB && (!inL || !inR)) continue;   // deleted on one side
                juce::var rec;
                if (inL && inR) rec = mergeKeys(inB ? bm.at(id) : juce::var(), lm.at(id), rm.at(id), {}, prefer);
                else rec = inL ? lm.at(id) : rm.at(id);
                out.add(rec);
            }
            if (dedupeKey.isEmpty()) return out;
            std::map<juce::String, juce::String> winner;
            for (auto& rec : out)
            {
                if (!rec.isObject() || !rec.hasProperty(dedupeKey)) continue;
                const auto dv = rec[juce::Identifier(dedupeKey)].toString();
                const auto id = rec.getProperty(juce::Identifier(idKey), "").toString();
                if (winner.count(dv) == 0 || (firstIds.count(id) > 0 && firstIds.count(winner[dv]) == 0))
                    winner[dv] = id;
            }
            juce::Array<juce::var> kept;
            for (auto& rec : out)
                if (!(rec.isObject() && rec.hasProperty(dedupeKey))
                    || winner[rec[juce::Identifier(dedupeKey)].toString()] == rec.getProperty(juce::Identifier(idKey), "").toString())
                    kept.add(rec);
            return kept;
        }

        // ------------------------------------------------------------ diff3 (line merge)
        inline std::vector<juce::String> splitLines(const juce::String& s)
        {
            std::vector<juce::String> out;
            int start = 0;
            for (;;)
            {
                const int nl = s.indexOfChar(start, '\n');
                if (nl < 0) { out.push_back(s.substring(start)); break; }
                out.push_back(s.substring(start, nl));
                start = nl + 1;
            }
            return out;
        }

        constexpr long long MAX_LCS_CELLS = 4000000;

        /** For every line of o, the index of the matching line in x (LCS) or -1; ok=false when too big. */
        inline std::vector<int> matches(const std::vector<juce::String>& o, const std::vector<juce::String>& x, bool& ok)
        {
            ok = true;
            const int n = (int) o.size(), m = (int) x.size();
            std::vector<int> res((size_t) n, -1);
            int p = 0;
            while (p < n && p < m && o[(size_t) p] == x[(size_t) p]) { res[(size_t) p] = p; ++p; }
            int s = 0;
            while (s < n - p && s < m - p && o[(size_t) (n - 1 - s)] == x[(size_t) (m - 1 - s)]) { res[(size_t) (n - 1 - s)] = m - 1 - s; ++s; }
            const int on = n - p - s, xm = m - p - s;
            if (on == 0 || xm == 0) return res;
            if ((long long) on * xm > MAX_LCS_CELLS) { ok = false; return {}; }
            const int w = xm + 1;
            std::vector<int> t((size_t) (on + 1) * (size_t) w, 0);
            for (int ii = on - 1; ii >= 0; --ii)
                for (int jj = xm - 1; jj >= 0; --jj)
                    t[(size_t) (ii * w + jj)] = o[(size_t) (p + ii)] == x[(size_t) (p + jj)]
                        ? t[(size_t) ((ii + 1) * w + jj + 1)] + 1
                        : std::max(t[(size_t) ((ii + 1) * w + jj)], t[(size_t) (ii * w + jj + 1)]);
            int ii = 0, jj = 0;
            while (ii < on && jj < xm)
            {
                if (o[(size_t) (p + ii)] == x[(size_t) (p + jj)]) { res[(size_t) (p + ii)] = p + jj; ++ii; ++jj; }
                else if (t[(size_t) ((ii + 1) * w + jj)] >= t[(size_t) (ii * w + jj + 1)]) ++ii;
                else ++jj;
            }
            return res;
        }

        struct Diff3Result { bool clean = true; juce::String text; int conflicts = 0; };

        inline Diff3Result diff3(const juce::String& base, const juce::String& local, const juce::String& remote)
        {
            if (local == remote) return { true, local, 0 };
            if (local == base) return { true, remote, 0 };
            if (remote == base) return { true, local, 0 };
            const auto o = splitLines(base), a = splitLines(local), b = splitLines(remote);
            bool okA = true, okB = true;
            const auto ma = matches(o, a, okA), mb = matches(o, b, okB);
            if (!okA || !okB) return { false, local, 1 };
            using Lines = std::vector<juce::String>;
            auto slice = [](const Lines& v, int from, int to) { return Lines(v.begin() + from, v.begin() + to); };
            auto isPrefix = [](const Lines& s, const Lines& l) { return s.size() <= l.size() && std::equal(s.begin(), s.end(), l.begin()); };
            Lines out;
            int conflicts = 0, i = 0, j = 0, k = 0;
            const int on = (int) o.size(), an = (int) a.size(), bn = (int) b.size();
            while (i < on || j < an || k < bn)
            {
                if (i < on && ma[(size_t) i] == j && mb[(size_t) i] == k)
                {
                    out.push_back(o[(size_t) i]);
                    ++i; ++j; ++k;
                    continue;
                }
                int i2 = i;
                while (i2 < on && (ma[(size_t) i2] < 0 || mb[(size_t) i2] < 0)) ++i2;
                const int j2 = i2 == on ? an : ma[(size_t) i2];
                const int k2 = i2 == on ? bn : mb[(size_t) i2];
                const auto co = slice(o, i, i2), ca = slice(a, j, j2), cb = slice(b, k, k2);
                if (ca == co) out.insert(out.end(), cb.begin(), cb.end());
                else if (cb == co) out.insert(out.end(), ca.begin(), ca.end());
                else if (ca == cb) out.insert(out.end(), ca.begin(), ca.end());
                else if (co.empty() && isPrefix(ca, cb)) out.insert(out.end(), cb.begin(), cb.end());
                else if (co.empty() && isPrefix(cb, ca)) out.insert(out.end(), ca.begin(), ca.end());
                else { ++conflicts; out.insert(out.end(), ca.begin(), ca.end()); }
                i = i2; j = j2; k = k2;
            }
            if (conflicts > 0) return { false, local, conflicts };
            juce::String text;
            for (size_t n = 0; n < out.size(); ++n) text += (n > 0 ? "\n" : "") + out[n];
            return { true, text, 0 };
        }

        inline juce::var parseJson(const juce::MemoryBlock& m)
        {
            if (m.isEmpty()) return {};
            return juce::JSON::parse(m.toString());
        }
    }

    // ---------------------------------------------------------------- TapeDeck's adapter hooks
    namespace TapeDeck
    {
        inline const juce::String APP = "tapedeck";
        inline const juce::String APP_TITLE = "TapeDeck";

        /** TapeDeck's extra excludes: the bleed-removal reference recordings are per take, per device. */
        inline juce::StringArray excludes() { return { ".bleedref*" }; }

        inline bool isMergeable(const juce::String& rel) { return rel.fromLastOccurrenceOf("/", false, false) == "book.json" || rel == "book.json"; }

        struct MergeResult { bool ok = false; juce::MemoryBlock bytes; };

        inline MergeResult mergeBook(const juce::MemoryBlock& base, const juce::MemoryBlock& local, const juce::MemoryBlock& remote)
        {
            using namespace Merge;
            const auto l = parseJson(local), r = parseJson(remote);
            if (!l.isObject() || !r.isObject()) return {};
            auto b = parseJson(base);
            if (!b.isObject()) b = juce::var(new juce::DynamicObject());
            const juce::String orderFrom = !same(l, b) ? "local" : "remote";
            const juce::String newer = r.getProperty("modified", "").toString() > l.getProperty("modified", "").toString() ? "remote" : "local";
            Prefer prefer = [newer](const juce::String& key) { return key == "id" ? juce::String("remote") : newer; };
            auto merged = mergeKeys(b, l, r, { "songs", "modified" }, prefer);
            merged.getDynamicObject()->setProperty("songs", mergeIdList(getKey(b, "songs"), getKey(l, "songs"), getKey(r, "songs"),
                                                                       "id", orderFrom, preferAlways("local"), "folder"));
            auto m = l.getProperty("modified", "").toString();
            if (r.getProperty("modified", "").toString() > m) m = r.getProperty("modified", "").toString();
            if (m.isNotEmpty()) merged.getDynamicObject()->setProperty("modified", m);
            // keep the local file's key order (format, id, title, kind, ...)
            auto* ordered = new juce::DynamicObject();
            for (auto& k : keysOf(l))
                if (merged.getDynamicObject()->hasProperty(k)) ordered->setProperty(k, merged[juce::Identifier(k)]);
            for (auto& k : keysOf(merged))
                if (!ordered->hasProperty(k)) ordered->setProperty(k, merged[juce::Identifier(k)]);
            const auto text = juce::JSON::toString(juce::var(ordered));
            MergeResult out;
            out.ok = true;
            out.bytes.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
            return out;
        }

        /** Three-way merge of a file changed on both sides; ok=false -> conflict copy. */
        inline MergeResult merge(const juce::String& rel, const juce::MemoryBlock& base, const juce::MemoryBlock& local, const juce::MemoryBlock& remote)
        {
            if (isMergeable(rel)) return mergeBook(base, local, remote);
            return {};
        }

        /** The peer's version saved next to ours: bytes as they came (a .dawproj keeps its
            relative audio paths, which still resolve because the copy sits in the same folder). */
        inline const juce::MemoryBlock& conflictCopyBytes(const juce::String&, const juce::MemoryBlock& bytes) { return bytes; }

        /** TapeDeck's book.json lists songs (folders), not files, so a conflict copy isn't
            registered anywhere: it sits next to the original, and the notice says so. */
        inline juce::StringArray registerConflictCopy(const juce::File&, const juce::String&, const juce::String&) { return {}; }

        /** Empty library, or books with no recordings and no saved songs: the phone then defaults
            to USE THE PC'S LIBRARY ON THIS PHONE. */
        inline bool isStarterLibrary(const juce::File& root)
        {
            juce::StringArray files;
            ManifestDetail::walk(root, {}, ManifestDetail::allExcludes(excludes()), files);
            for (auto& f : files)
                if (f.endsWithIgnoreCase(".dawproj") || f.endsWithIgnoreCase(".wav") || f.endsWithIgnoreCase(".flac"))
                    return false;
            return true;
        }

        inline juce::String conflictNotice(int n)
        {
            if (n <= 0) return {};
            return (n == 1 ? juce::String("1 file") : juce::String(n) + " files")
                 + " changed on both. Both versions are kept: compare and delete the one you don't want.";
        }
    }
}
