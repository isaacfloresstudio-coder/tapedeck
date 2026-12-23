#pragma once

#include <juce_core/juce_core.h>
#include <map>
#include <set>
#include <vector>
#include "SyncManifest.h"

/**
 * The three-way table (docs/SYNC.md section 3) and the first-sync modes (section 2), as pure
 * functions: manifests in, action list + the base both sides would agree on out.
 * Port of TrainLog's scripts/sync/sync_plan.gd; checked against tests/sync/vectors.json.
 *
 * Actions (sorted by path): {op, path, local, remote, base} with the sha256 at plan time ("" = absent):
 *   download       take the remote file
 *   upload         give the local file
 *   delete_local   the remote deleted it
 *   delete_remote  this side deleted it
 *   conflict       both changed it differently (merge or conflict copy, section 4)
 *   record         both already have the same file: just record it in the base
 * plan().base = the new base if every action succeeds (conflict paths are left out).
 */
namespace Sync
{
    inline const juce::String MODE_NORMAL = "";
    inline const juce::String MODE_TAKE_REMOTE = "take_remote";   // USE THE PC'S LIBRARY ON THIS PHONE
    inline const juce::String MODE_GIVE_LOCAL = "give_local";     // USE THIS PHONE'S LIBRARY ON THE PC
    inline const juce::String MODE_COMBINE = "combine";           // COMBINE BOTH (three-way with an empty base)

    inline bool isFirstMode(const juce::String& m) { return m == MODE_TAKE_REMOTE || m == MODE_GIVE_LOCAL || m == MODE_COMBINE; }

    struct Action
    {
        juce::String op, path, local, remote, base;
    };

    struct Plan
    {
        std::vector<Action> actions;
        ShaMap base;
    };

    /** The action for one path (sha "" = absent). */
    inline juce::String decide(const juce::String& b, const juce::String& l, const juce::String& r)
    {
        if (l == b && r == b) return {};
        if (l == b) return r.isEmpty() ? "delete_local" : "download";
        if (r == b) return l.isEmpty() ? "delete_remote" : "upload";
        if (l == r) return l.isEmpty() ? juce::String() : juce::String("record");
        if (l.isEmpty()) return "download";   // an edit beats a delete
        if (r.isEmpty()) return "upload";     // an edit beats a delete
        return "conflict";
    }

    /** First-sync action for one path in the take_remote / give_local modes. */
    inline juce::String decideFirst(const juce::String& mode, const juce::String& l, const juce::String& r)
    {
        if (l == r) return l.isEmpty() ? juce::String() : juce::String("record");
        if (mode == MODE_TAKE_REMOTE) return r.isEmpty() ? "delete_local" : "download";
        return l.isEmpty() ? "delete_remote" : "upload";
    }

    inline Plan plan(const ShaMap& base, const ShaMap& local, const ShaMap& remote, const juce::String& mode = MODE_NORMAL)
    {
        const ShaMap empty;
        const ShaMap& B = isFirstMode(mode) ? empty : base;
        std::set<juce::String> paths;   // juce::String operator< compares code points, like GDScript sort()
        for (auto& [p, s] : local) paths.insert(p);
        for (auto& [p, s] : remote) paths.insert(p);
        for (auto& [p, s] : B) paths.insert(p);
        auto get = [](const ShaMap& m, const juce::String& p) { auto it = m.find(p); return it == m.end() ? juce::String() : it->second; };
        Plan out;
        for (auto& p : paths)
        {
            const auto l = get(local, p), r = get(remote, p), b = get(B, p);
            const auto op = (mode == MODE_TAKE_REMOTE || mode == MODE_GIVE_LOCAL) ? decideFirst(mode, l, r) : decide(b, l, r);
            if (op == "download") out.base[p] = r;
            else if (op == "upload" || op == "record") out.base[p] = l;
            else if (op.isEmpty() && l.isNotEmpty() && l == r) out.base[p] = l;
            if (op.isNotEmpty())
                out.actions.push_back({ op, p, l, r, b });
        }
        return out;
    }

    /** Totals for a report: {download: n, upload: n, ...} */
    inline std::map<juce::String, int> count(const std::vector<Action>& actions)
    {
        std::map<juce::String, int> c;
        for (auto& a : actions) ++c[a.op];
        return c;
    }
}
