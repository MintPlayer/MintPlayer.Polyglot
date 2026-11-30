// The fold behind scripts/arm-trace-to-lcov.ps1 (loaded with Add-Type -Path). Every `--emit-arm-trace`
// invocation records the whole denominator (an S per arm it parsed), so CI's coverage sweep folds ~4.5M
// records; a per-record PowerShell loop took ~35 s of the coverage job's five minutes, this takes about a second.
//
// The rules are the ones the PowerShell loop had: plugin names compare case-insensitively (a hashtable's keys
// did), the hit flag is `H` in any case (`-eq`), a line seen as S by one invocation and H by another is covered,
// blank lines are skipped, and a record without exactly three tab-separated fields stops the fold.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

public static class PolyglotArmTraceFold
{
    public sealed class Result
    {
        public Dictionary<string, Dictionary<int, bool>> Plugins =
            new Dictionary<string, Dictionary<int, bool>>(StringComparer.OrdinalIgnoreCase);
        public long Records;
        public string Malformed;
    }

    public static Result Fold(string path)
    {
        Result r = new Result();
        string lastName = null;
        Dictionary<int, bool> table = null;
        using (StreamReader sr = new StreamReader(path, Encoding.UTF8, true, 1 << 20))
        {
            string line;
            while ((line = sr.ReadLine()) != null)
            {
                if (string.IsNullOrWhiteSpace(line)) continue;
                int t1 = line.IndexOf('\t');
                int t2 = t1 < 0 ? -1 : line.IndexOf('\t', t1 + 1);
                if (t2 < 0 || line.IndexOf('\t', t2 + 1) >= 0)
                {
                    r.Malformed = line;
                    return r;
                }
                // Consecutive records almost always name the same plugin: skip the lookup when they do.
                if (lastName == null || t1 != lastName.Length || string.CompareOrdinal(line, 0, lastName, 0, t1) != 0)
                {
                    lastName = line.Substring(0, t1);
                    if (!r.Plugins.TryGetValue(lastName, out table))
                    {
                        table = new Dictionary<int, bool>();
                        r.Plugins[lastName] = table;
                    }
                }
                int lineNo = int.Parse(line.Substring(t1 + 1, t2 - t1 - 1), NumberStyles.Integer, CultureInfo.InvariantCulture);
                bool hit = string.Equals(line.Substring(t2 + 1), "H", StringComparison.OrdinalIgnoreCase);
                bool prev;
                if (table.TryGetValue(lineNo, out prev))
                {
                    if (hit && !prev) table[lineNo] = true;
                }
                else
                {
                    table[lineNo] = hit;
                }
                r.Records++;
            }
        }
        return r;
    }
}
