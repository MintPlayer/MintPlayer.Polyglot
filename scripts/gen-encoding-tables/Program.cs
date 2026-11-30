// P42 slice 3 (D6, D7, D20, D23): std.encoding's code-page tables and the encoding goldens, from .NET's own
// behaviour. Run through scripts/gen-encoding-tables.ps1:
//
//   dotnet run --project scripts/gen-encoding-tables -c Release -- <repoRoot> [--verify]
//
// Writes (with --verify: regenerates in memory and fails on any difference):
//   src/MintPlayer.Polyglot.Core/src/std_encoding_tables.cpp  the 42 page modules + std.encoding.codepages
//   tests/conformance/programs/encoding_*.expected             the goldens, computed by NATIVE .NET
//
// Before it writes anything, it runs a C# model of the .pg algorithm (STD_ENCODING in compiler.cpp) over the
// packed tables and compares it with .NET on every page: every single byte and pair, the byte streams, every
// BMP scalar both ways, and canEncode. A packing or algorithm mistake fails here, not in CI.
//
// Table format, per page: one base64 string of
//   varint flags        bit 0: the default (best-fit) encoder writes ONE '?' for a surrogate pair, bit 1: the
//                       replacement encoder does (a clear bit: two, one per char)
//   varint L, L bytes   the lead bytes, ascending
//   decode units        256 single-byte units, then 256 per lead row, as runs of consecutive values:
//                       varint zigzag(first - prev - 1), varint (length - 1); prev = the run's last value
//   varint E, E x       exact-encode exceptions against the first-wins inverse of the decode table:
//                       varint (cp - prevCp - 1), byte len (0 = not exactly encodable), len bytes
//   varint B, B x       best-fit extras (the default encoder's bytes where the replacement encoder writes '?')
// The inverse visits the single bytes in order (lead bytes skipped), then the pairs in lead/trail order; the
// first byte sequence decoding to a unit wins.
using System.Text;

Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
if (args.Length < 1)
{
    Console.Error.WriteLine("usage: gen-encoding-tables <repoRoot> [--verify]");
    return 2;
}
string root = Path.GetFullPath(args[0]);
bool verify = args.Contains("--verify");
string netVersion = $"{Environment.Version.Major}.{Environment.Version.Minor}";

var tables = new Dictionary<int, PageTable>();
foreach (int cp in Pages.All) tables[cp] = PageTable.Build(cp);

var failures = new List<string>();
foreach (int cp in Pages.All) SelfCheck.Page(tables[cp], failures);
SelfCheck.Unicode(failures);
if (failures.Count > 0)
{
    foreach (var f in failures.Take(60)) Console.Error.WriteLine("[SELF-CHECK] " + f);
    Console.Error.WriteLine($"{failures.Count} self-check failure(s): the .pg model disagrees with .NET {netVersion}");
    return 1;
}

var outputs = new SortedDictionary<string, string>(StringComparer.Ordinal)
{
    ["src/MintPlayer.Polyglot.Core/src/std_encoding_tables.cpp"] = Cpp.Emit(tables, netVersion),
};
foreach (var (name, lines) in Goldens.All(tables))
    outputs[$"tests/conformance/programs/{name}.expected"] = string.Join("\n", lines) + "\n";

int diffs = 0;
foreach (var (rel, text) in outputs)
{
    string path = Path.Combine(root, rel.Replace('/', Path.DirectorySeparatorChar));
    if (verify)
    {
        string cur = File.Exists(path) ? File.ReadAllText(path).Replace("\r\n", "\n") : null;
        if (cur != text)
        {
            Console.Error.WriteLine($"[DIFF] {rel} differs from a fresh .NET {netVersion} dump");
            diffs++;
        }
    }
    else
    {
        File.WriteAllText(path, text, new UTF8Encoding(false));
        Console.WriteLine($"wrote {rel}");
    }
}
foreach (int cp in Pages.All)
{
    var t = tables[cp];
    Console.WriteLine($"cp{cp}\tleads={t.Leads.Count}\texceptions={t.Exceptions.Count}\tbestFit={t.BestFit.Count}" +
                      $"\tflags={t.Flags}\tb64={t.Base64.Length}\treplacementDecodeDiffers={t.ReplacementDecodeDiffers}");
}
if (verify)
{
    Console.WriteLine(diffs == 0 ? $"verify: the committed tables and goldens match .NET {netVersion}" : $"verify: {diffs} file(s) differ");
    return diffs == 0 ? 0 : 1;
}
return 0;

// The 42 pages of D20, and the groups the conformance programs sweep.
static class Pages
{
    public static readonly int[] Windows = { 874, 1250, 1251, 1252, 1253, 1254, 1255, 1256, 1257, 1258 };
    public static readonly int[] Dos = { 437, 720, 737, 775, 850, 852, 855, 857, 860, 861, 863, 864, 865, 866, 869 };
    public static readonly int[] Iso = { 28591, 28592, 28593, 28594, 28595, 28596, 28597, 28598, 28599, 28603, 28605 };
    public static readonly int[] Mac = { 10000 }; // Mac Roman: ACadSharp's DWG header index 23
    public static readonly int[] Dbcs = { 932, 936, 949, 950, 1361 };
    public static readonly int[] All = Windows.Concat(Dos).Concat(Iso).Concat(Mac).Concat(Dbcs).OrderBy(p => p).ToArray();
}

sealed class PageTable
{
    public int CodePage;
    public Encoding Default;      // best-fit encoder (the .NET default for a code page)
    public Encoding Replacement;  // '?' encoder
    public int Flags;
    public readonly List<int> Leads = new();
    public int[] Decode;          // 256 + 256 * Leads.Count units
    public readonly List<(int Cp, byte[] Bytes)> Exceptions = new();
    public readonly List<(int Cp, byte[] Bytes)> BestFit = new();
    public string Base64;
    public int ReplacementDecodeDiffers; // information only: decode is always the default decoder's

    static int One(string s, string what)
    {
        if (s.Length != 1) throw new InvalidOperationException($"{what} decodes to {s.Length} units; the table format holds one");
        if (char.IsSurrogate(s[0])) throw new InvalidOperationException($"{what} decodes to a surrogate");
        return s[0];
    }

    static int Value(byte[] b, string what)
    {
        if (b.Length == 1) return b[0];
        if (b.Length == 2 && b[0] >= 0x80) return (b[0] << 8) | b[1];
        throw new InvalidOperationException($"{what} encodes to {Convert.ToHexString(b)}; the table format holds one byte or a pair");
    }

    public static PageTable Build(int cp)
    {
        var t = new PageTable
        {
            CodePage = cp,
            Default = Encoding.GetEncoding(cp),
            Replacement = Encoding.GetEncoding(cp, EncoderFallback.ReplacementFallback, DecoderFallback.ReplacementFallback),
        };
        var single = new int[256];
        for (int b = 0; b < 256; b++)
        {
            byte[] one = { (byte)b };
            single[b] = One(t.Default.GetString(one), $"cp{cp} byte {b:X2}");
            if (t.Replacement.GetString(one) != t.Default.GetString(one)) t.ReplacementDecodeDiffers++;
        }
        var rows = new List<int[]>();
        if (!t.Default.IsSingleByte)
            for (int lead = 0x80; lead <= 0xFF; lead++)
            {
                bool isLead = false;
                for (int tr = 0; tr < 256 && !isLead; tr++)
                {
                    string s = t.Default.GetString(new[] { (byte)lead, (byte)tr });
                    isLead = !(s.Length == 2 && s[0] == single[lead] && s[1] == single[tr]);
                }
                if (!isLead) continue;
                var row = new int[256];
                for (int tr = 0; tr < 256; tr++)
                {
                    byte[] pair = { (byte)lead, (byte)tr };
                    row[tr] = One(t.Default.GetString(pair), $"cp{cp} pair {lead:X2}{tr:X2}");
                    if (t.Replacement.GetString(pair) != t.Default.GetString(pair)) t.ReplacementDecodeDiffers++;
                }
                t.Leads.Add(lead);
                rows.Add(row);
            }
        t.Decode = single.Concat(rows.SelectMany(r => r)).ToArray();

        int[] inverse = Inverse(t.Decode, t.Leads);
        for (int c = 0; c < 0x10000; c++)
        {
            if (c >= 0xD800 && c <= 0xDFFF) continue;
            string s = ((char)c).ToString();
            byte[] r = t.Replacement.GetBytes(s);
            byte[] a = t.Default.GetBytes(s);
            bool exactlyEncodable = !(r.Length == 1 && r[0] == 0x3F && c != 0x3F);
            int exact = exactlyEncodable ? Value(r, $"cp{cp} U+{c:X4}") : -1;
            if (exact != inverse[c]) t.Exceptions.Add((c, exactlyEncodable ? r : Array.Empty<byte>()));
            if (!a.AsSpan().SequenceEqual(r))
            {
                if (exactlyEncodable) throw new InvalidOperationException($"cp{cp} U+{c:X4}: best-fit differs from an exact encode");
                Value(a, $"cp{cp} U+{c:X4} (best-fit)");
                t.BestFit.Add((c, a));
            }
        }

        // Surrogates: a lone one is '?' under both encoders. A pair is "??" or "?" depending on the fallback, so it
        // is recorded, not assumed: flag bit 0 = the default encoder writes one '?' for a pair, bit 1 = the
        // replacement encoder does (clear: two, one per char).
        string astral = "\U0001F600";
        foreach (var (e, bit, what) in new[] { (t.Default, 1, "default"), (t.Replacement, 2, "replacement") })
        {
            string pair = Convert.ToHexString(e.GetBytes(astral));
            if (pair == "3F") t.Flags |= bit;
            else if (pair != "3F3F") throw new InvalidOperationException($"cp{cp}: the {what} encoder writes {pair} for a pair");
        }
        foreach (string lone in new[] { "\uD800", "\uDBFF", "\uDC00", "\uDFFF" })
            foreach (var e in new[] { t.Default, t.Replacement })
                if (Convert.ToHexString(e.GetBytes(lone)) != "3F")
                    throw new InvalidOperationException($"cp{cp}: a lone surrogate does not encode to '?'");

        t.Base64 = Convert.ToBase64String(t.Pack());
        return t;
    }

    public static int[] Inverse(int[] decode, List<int> leads)
    {
        var inv = new int[0x10000];
        Array.Fill(inv, -1);
        var isLead = new bool[256];
        foreach (int l in leads) isLead[l] = true;
        for (int b = 0; b < 256; b++)
            if (!isLead[b] && inv[decode[b]] < 0) inv[decode[b]] = b;
        for (int r = 0; r < leads.Count; r++)
            for (int tr = 0; tr < 256; tr++)
            {
                int u = decode[256 + 256 * r + tr];
                if (inv[u] < 0) inv[u] = (leads[r] << 8) | tr;
            }
        return inv;
    }

    byte[] Pack()
    {
        var o = new List<byte>();
        void Varint(int v)
        {
            if (v < 0) throw new InvalidOperationException("negative varint");
            uint x = (uint)v;
            while (x >= 0x80) { o.Add((byte)(x | 0x80)); x >>= 7; }
            o.Add((byte)x);
        }
        Varint(Flags);
        Varint(Leads.Count);
        foreach (int l in Leads) o.Add((byte)l);
        int prev = -1;
        for (int i = 0; i < Decode.Length;)
        {
            int j = i + 1;
            while (j < Decode.Length && Decode[j] == Decode[j - 1] + 1) j++;
            int d = Decode[i] - prev - 1;
            Varint(d >= 0 ? d << 1 : ((-d) << 1) - 1);
            Varint(j - i - 1);
            prev = Decode[j - 1];
            i = j;
        }
        foreach (var list in new[] { Exceptions, BestFit })
        {
            Varint(list.Count);
            int pc = -1;
            foreach (var (c, b) in list)
            {
                Varint(c - pc - 1);
                pc = c;
                o.Add((byte)b.Length);
                o.AddRange(b);
            }
        }
        return o.ToArray();
    }
}

// The C# model of STD_ENCODING's algorithm: the same steps as the .pg, over the same packed string.
sealed class SimTable
{
    public int Flags;
    public int[] RowOf = new int[256];
    public List<int> Leads = new();
    public List<int> Dec = new();
    public int[] Enc;

    public static SimTable Unpack(string blob)
    {
        // base64, the way the .pg reads it: 6 bits per alphabet char, '=' and anything else skipped
        var raw = new List<int>();
        int acc = 0, bits = 0;
        foreach (char ch in blob)
        {
            int c = ch, v = -1;
            if (c >= 65 && c <= 90) v = c - 65;
            else if (c >= 97 && c <= 122) v = c - 71;
            else if (c >= 48 && c <= 57) v = c + 4;
            else if (c == 43) v = 62;
            else if (c == 47) v = 63;
            if (v < 0) continue;
            acc = ((acc << 6) | v) & 0xFFFFFF;
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                raw.Add((acc >> bits) & 255);
            }
        }
        int pos = 0;
        int Varint()
        {
            int v = 0, shift = 0;
            bool more = true;
            while (more)
            {
                int x = raw[pos++];
                v |= (x & 127) << shift;
                more = x >= 128;
                shift += 7;
            }
            return v;
        }
        int Entry()
        {
            int len = raw[pos++];
            if (len == 0) return -1;
            int v = raw[pos++];
            if (len == 2) v = (v << 8) | raw[pos++];
            return v;
        }
        var t = new SimTable { Flags = Varint() };
        Array.Fill(t.RowOf, -1);
        int leads = Varint();
        for (int r = 0; r < leads; r++)
        {
            int l = raw[pos++];
            t.RowOf[l] = r;
            t.Leads.Add(l);
        }
        int total = 256 + 256 * leads, prev = -1;
        while (t.Dec.Count < total)
        {
            int z = Varint();
            int run = Varint() + 1;
            int v = prev + 1 + ((z >> 1) ^ (0 - (z & 1)));
            for (int j = 0; j < run; j++) t.Dec.Add(v + j);
            prev = v + run - 1;
        }
        t.Enc = PageTable.Inverse(t.Dec.ToArray(), t.Leads);
        int cp = -1;
        int e = Varint();
        for (int k = 0; k < e; k++)
        {
            cp = cp + 1 + Varint();
            t.Enc[cp] = Entry();
        }
        cp = -1;
        int f = Varint();
        for (int k = 0; k < f; k++)
        {
            cp = cp + 1 + Varint();
            t.Enc[cp] = Entry() | 0x10000;
        }
        return t;
    }

    public string Decode(byte[] b, int offset, int count)
    {
        var sb = new StringBuilder();
        int i = offset, end = offset + count;
        while (i < end)
        {
            int x = b[i];
            int row = RowOf[x];
            if (row >= 0 && i + 1 < end)
            {
                sb.Append((char)Dec[256 + 256 * row + b[i + 1]]);
                i += 2;
            }
            else
            {
                sb.Append((char)Dec[x]);
                i += 1;
            }
        }
        return sb.ToString();
    }

    public byte[] Encode(string s, bool bestFit)
    {
        var o = new List<byte>();
        int n = s.Length, i = 0;
        while (i < n)
        {
            int u = s[i];
            i++;
            if (u >= 0xD800 && u <= 0xDFFF)
            {
                if (u <= 0xDBFF && i < n && s[i] >= 0xDC00 && s[i] <= 0xDFFF)
                {
                    i++;
                    o.Add(63);
                    if ((Flags & (bestFit ? 1 : 2)) == 0) o.Add(63);
                }
                else o.Add(63);
            }
            else
            {
                int v = Enc[u];
                if (v < 0 || (v >= 0x10000 && !bestFit)) o.Add(63);
                else
                {
                    v &= 0xFFFF;
                    if (v > 255) o.Add((byte)(v >> 8));
                    o.Add((byte)(v & 255));
                }
            }
        }
        return o.ToArray();
    }

    public bool CanEncode(int c)
    {
        if (c < 0 || c > 0xFFFF || (c >= 0xD800 && c <= 0xDFFF)) return false;
        int v = Enc[c];
        return v >= 0 && v < 0x10000;
    }
}

// The C# model of the UTF-8 / UTF-16LE / ASCII paths of STD_ENCODING.
static class SimUnicode
{
    public static string DecodeUtf8(byte[] b)
    {
        var sb = new StringBuilder();
        int n = b.Length, i = 0;
        while (i < n)
        {
            int b0 = b[i];
            if (b0 < 0x80)
            {
                sb.Append((char)b0);
                i++;
                continue;
            }
            int need, lo = 0x80, hi = 0xBF, cp;
            if (b0 >= 0xC2 && b0 <= 0xDF) { need = 1; cp = b0 & 0x1F; }
            else if (b0 >= 0xE0 && b0 <= 0xEF)
            {
                need = 2; cp = b0 & 0x0F;
                if (b0 == 0xE0) lo = 0xA0;
                if (b0 == 0xED) hi = 0x9F;
            }
            else if (b0 >= 0xF0 && b0 <= 0xF4)
            {
                need = 3; cp = b0 & 0x07;
                if (b0 == 0xF0) lo = 0x90;
                if (b0 == 0xF4) hi = 0x8F;
            }
            else
            {
                sb.Append('\uFFFD');
                i++;
                continue;
            }
            int j = i + 1, k = 0;
            bool ok = true;
            while (k < need && ok)
            {
                if (j >= n || b[j] < lo || b[j] > hi) ok = false;
                else
                {
                    cp = (cp << 6) | (b[j] & 0x3F);
                    lo = 0x80;
                    hi = 0xBF;
                    j++;
                    k++;
                }
            }
            sb.Append(ok ? char.ConvertFromUtf32(cp) : "\uFFFD");
            i = j;
        }
        return sb.ToString();
    }

    public static byte[] EncodeUtf8(string s)
    {
        var o = new List<byte>();
        int n = s.Length, i = 0;
        while (i < n)
        {
            int c = s[i];
            i++;
            if (c >= 0xD800 && c <= 0xDFFF)
            {
                if (c <= 0xDBFF && i < n && s[i] >= 0xDC00 && s[i] <= 0xDFFF)
                {
                    c = 0x10000 + ((c - 0xD800) << 10) + (s[i] - 0xDC00);
                    i++;
                }
                else c = 0xFFFD;
            }
            if (c < 0x80) o.Add((byte)c);
            else if (c < 0x800) { o.Add((byte)(0xC0 | (c >> 6))); o.Add((byte)(0x80 | (c & 63))); }
            else if (c < 0x10000)
            {
                o.Add((byte)(0xE0 | (c >> 12)));
                o.Add((byte)(0x80 | ((c >> 6) & 63)));
                o.Add((byte)(0x80 | (c & 63)));
            }
            else
            {
                o.Add((byte)(0xF0 | (c >> 18)));
                o.Add((byte)(0x80 | ((c >> 12) & 63)));
                o.Add((byte)(0x80 | ((c >> 6) & 63)));
                o.Add((byte)(0x80 | (c & 63)));
            }
        }
        return o.ToArray();
    }

    public static string DecodeUtf16(byte[] b)
    {
        var sb = new StringBuilder();
        int n = b.Length, i = 0;
        while (i + 1 < n)
        {
            int u = b[i] | (b[i + 1] << 8);
            i += 2;
            if (u >= 0xD800 && u <= 0xDBFF)
            {
                int v = i + 1 < n ? b[i] | (b[i + 1] << 8) : -1;
                if (v >= 0xDC00 && v <= 0xDFFF)
                {
                    sb.Append((char)u).Append((char)v);
                    i += 2;
                }
                else sb.Append('\uFFFD');
            }
            else if (u >= 0xDC00 && u <= 0xDFFF) sb.Append('\uFFFD');
            else sb.Append((char)u);
        }
        if (i < n) sb.Append('\uFFFD');
        return sb.ToString();
    }

    public static byte[] EncodeUtf16(string s)
    {
        var o = new List<byte>();
        int n = s.Length, i = 0;
        while (i < n)
        {
            int u = s[i];
            i++;
            if (u >= 0xD800 && u <= 0xDFFF)
            {
                if (u <= 0xDBFF && i < n && s[i] >= 0xDC00 && s[i] <= 0xDFFF)
                {
                    o.Add((byte)(u & 255)); o.Add((byte)(u >> 8));
                    u = s[i];
                    i++;
                }
                else u = 0xFFFD;
            }
            o.Add((byte)(u & 255));
            o.Add((byte)(u >> 8));
        }
        return o.ToArray();
    }

    public static string DecodeAscii(byte[] b) => new string(b.Select(x => x < 0x80 ? (char)x : '?').ToArray());

    public static byte[] EncodeAscii(string s)
    {
        var o = new List<byte>();
        int n = s.Length, i = 0;
        while (i < n)
        {
            int u = s[i];
            i++;
            o.Add(u < 0x80 ? (byte)u : (byte)63); // a surrogate pair is two units, so two '?'
        }
        return o.ToArray();
    }
}

static class SelfCheck
{
    static string Hex(byte[] b) => Convert.ToHexString(b);

    static readonly string[] Tricky =
    {
        "A\U0001F600B", "A\uD800B", "\uDC00", "A\uD83D", "\uD83D\uD83D\uDE00", "\uDE00\uD83D", "", "?", "\u00A5\u0100\u2026",
    };

    public static void Page(PageTable t, List<string> fail)
    {
        int cp = t.CodePage;
        var sim = SimTable.Unpack(t.Base64);
        void Same(string what, string a, string b)
        {
            if (a != b) fail.Add($"cp{cp} {what}: model {Units(a)} vs .NET {Units(b)}");
        }
        for (int b = 0; b < 256; b++)
        {
            byte[] one = { (byte)b };
            Same($"byte {b:X2}", sim.Decode(one, 0, 1), t.Default.GetString(one));
        }
        foreach (int lead in t.Leads)
            for (int tr = 0; tr < 256; tr++)
            {
                byte[] pair = { (byte)lead, (byte)tr };
                Same($"pair {lead:X2}{tr:X2}", sim.Decode(pair, 0, 2), t.Default.GetString(pair));
            }
        byte[] all = Goldens.All256();
        Same("all 256 bytes", sim.Decode(all, 0, 256), t.Default.GetString(all));
        byte[] pairs = Goldens.PairBuffer();
        Same("the pair stream", sim.Decode(pairs, 0, pairs.Length), t.Default.GetString(pairs));
        var rnd = new Random(cp);
        for (int k = 0; k < 16; k++)
        {
            var buf = new byte[4096];
            rnd.NextBytes(buf);
            Same($"random stream {k}", sim.Decode(buf, 0, buf.Length), t.Default.GetString(buf));
            int off = rnd.Next(0, 100), cnt = rnd.Next(0, 3000);
            Same($"random range {k}", sim.Decode(buf, off, cnt), t.Default.GetString(buf, off, cnt));
        }
        string bmp = Goldens.Bmp();
        if (Hex(sim.Encode(bmp, true)) != Hex(t.Default.GetBytes(bmp))) fail.Add($"cp{cp}: best-fit encode of the BMP differs");
        if (Hex(sim.Encode(bmp, false)) != Hex(t.Replacement.GetBytes(bmp))) fail.Add($"cp{cp}: strict encode of the BMP differs");
        foreach (string s in Tricky)
        {
            if (Hex(sim.Encode(s, true)) != Hex(t.Default.GetBytes(s)))
                fail.Add($"cp{cp}: best-fit encode of {Units(s)}: model {Hex(sim.Encode(s, true))} vs .NET {Hex(t.Default.GetBytes(s))}");
            if (Hex(sim.Encode(s, false)) != Hex(t.Replacement.GetBytes(s)))
                fail.Add($"cp{cp}: strict encode of {Units(s)}: model {Hex(sim.Encode(s, false))} vs .NET {Hex(t.Replacement.GetBytes(s))}");
        }
        for (int c = -1; c <= 0x10000; c++)
            if (sim.CanEncode(c) != Goldens.CanEncode(t, c)) fail.Add($"cp{cp}: canEncode({c:X}) differs");
    }

    public static void Unicode(List<string> fail)
    {
        var utf8 = new UTF8Encoding(false);
        var utf16 = new UnicodeEncoding(false, false);
        var ascii = Encoding.ASCII;
        var rnd = new Random(65001);
        var bufs = new List<byte[]>();
        for (int k = 0; k < 64; k++)
        {
            var b = new byte[rnd.Next(0, 600)];
            rnd.NextBytes(b);
            bufs.Add(b);
        }
        // byte soup biased toward UTF-8 lead/continuation edges
        byte[] edges = { 0x00, 0x41, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xC1, 0xC2, 0xDF, 0xE0, 0xE1, 0xEC,
                         0xED, 0xEE, 0xEF, 0xF0, 0xF1, 0xF3, 0xF4, 0xF5, 0xFF };
        for (int k = 0; k < 4000; k++)
        {
            var b = new byte[rnd.Next(1, 7)];
            for (int i = 0; i < b.Length; i++) b[i] = edges[rnd.Next(edges.Length)];
            bufs.Add(b);
        }
        foreach (var vec in Goldens.Utf8Vectors.Concat(Goldens.Utf16Vectors)) bufs.Add(vec);
        foreach (var b in bufs)
        {
            if (SimUnicode.DecodeUtf8(b) != utf8.GetString(b)) fail.Add($"utf8 decode of {Hex(b)}: model {Units(SimUnicode.DecodeUtf8(b))} vs .NET {Units(utf8.GetString(b))}");
            if (SimUnicode.DecodeUtf16(b) != utf16.GetString(b)) fail.Add($"utf16le decode of {Hex(b)}: model {Units(SimUnicode.DecodeUtf16(b))} vs .NET {Units(utf16.GetString(b))}");
            if (SimUnicode.DecodeAscii(b) != ascii.GetString(b)) fail.Add($"ascii decode of {Hex(b)} differs");
        }
        var strings = Tricky.ToList();
        string units = "\uD800\uDBFF\uDC00\uDFFFA\u00E9\u20AC";
        for (int k = 0; k < 2000; k++)
        {
            var sb = new StringBuilder();
            int len = rnd.Next(0, 6);
            for (int i = 0; i < len; i++) sb.Append(units[rnd.Next(units.Length)]);
            strings.Add(sb.ToString());
        }
        strings.Add(Goldens.Bmp());
        foreach (string s in strings)
        {
            if (Hex(SimUnicode.EncodeUtf8(s)) != Hex(utf8.GetBytes(s))) fail.Add($"utf8 encode of {Units(s)} differs");
            if (Hex(SimUnicode.EncodeUtf16(s)) != Hex(utf16.GetBytes(s))) fail.Add($"utf16le encode of {Units(s)} differs");
            if (Hex(SimUnicode.EncodeAscii(s)) != Hex(ascii.GetBytes(s))) fail.Add($"ascii encode of {Units(s)}: model {Hex(SimUnicode.EncodeAscii(s))} vs .NET {Hex(ascii.GetBytes(s))}");
        }
    }

    public static string Units(string s) => string.Join(" ", s.Select(c => ((int)c).ToString("X4")));
}

// The goldens: each program's printed lines, computed with NATIVE .NET (System.Text.Encoding). The programs in
// tests/conformance/programs/encoding_*.pg print exactly these lines through the .pg algorithm.
static class Goldens
{
    public static byte[] All256() => Enumerable.Range(0, 256).Select(b => (byte)b).ToArray();

    // every lead 0x81..0xFE with every trail, as one stream (a page's real lead rows are a subset)
    public static byte[] PairBuffer()
    {
        var o = new List<byte>();
        for (int l = 0x81; l <= 0xFE; l++)
            for (int t = 0; t < 256; t++) { o.Add((byte)l); o.Add((byte)t); }
        return o.ToArray();
    }

    // every BMP scalar value in order (the surrogate range skipped)
    public static string Bmp()
    {
        var sb = new StringBuilder();
        for (int c = 0; c < 0x10000; c++)
            if (c < 0xD800 || c > 0xDFFF) sb.Append((char)c);
        return sb.ToString();
    }

    public static uint Fnv(byte[] b)
    {
        uint h = 2166136261;
        foreach (byte x in b) h = (h ^ x) * 16777619;
        return h;
    }

    static readonly UTF8Encoding Utf8 = new(false);
    static readonly UnicodeEncoding Utf16 = new(false, false);

    static uint FnvText(string s) => Fnv(Utf16.GetBytes(s));
    static string HexBytes(byte[] b) => string.Join(" ", b.Select(x => x.ToString("X2")));
    static string HexText(string s) => SelfCheck.Units(s);
    static string Tf(bool b) => b ? "true" : "false";

    // canEncode, from .NET's replacement-fallback encoder: an exact encoding is anything but a substituted '?'
    public static bool CanEncode(PageTable t, int c)
    {
        if (c < 0 || c > 0xFFFF || (c >= 0xD800 && c <= 0xDFFF)) return false;
        byte[] r = t.Replacement.GetBytes(((char)c).ToString());
        return !(r.Length == 1 && r[0] == 0x3F && c != 0x3F);
    }

    static bool CanEncodeUnicode(int c) => c >= 0 && c <= 0x10FFFF && !(c >= 0xD800 && c <= 0xDFFF);

    static string Sweep(PageTable t, bool dbcs)
    {
        string bmp = Bmp();
        var can = new byte[0x10000];
        for (int c = 0; c < 0x10000; c++) can[c] = CanEncode(t, c) ? (byte)1 : (byte)0;
        string pairs = dbcs ? $" pairs={FnvText(t.Default.GetString(PairBuffer()))}" : "";
        return $"cp{t.CodePage} dec={FnvText(t.Default.GetString(All256()))}{pairs} bf={Fnv(t.Default.GetBytes(bmp))}" +
               $" strict={Fnv(t.Replacement.GetBytes(bmp))} can={Fnv(can)}";
    }

    const string Smile = "\U0001F600";
    const string Hi = "\uD83D";
    const string Lo = "\uDE00";

    static byte[] B(params int[] xs) => xs.Select(x => (byte)x).ToArray();

    public static readonly byte[][] Utf8Vectors =
    {
        B(0x41, 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80), B(0xC0, 0xAF, 0x41), B(0xE2, 0x82, 0x41),
        B(0x41, 0xF0, 0x9F, 0x98), B(0xED, 0xA0, 0x80), B(0xF4, 0x90, 0x80, 0x80), B(0x80, 0x41, 0xBF), B(0xF5, 0x80),
        B(0xEF, 0xBB, 0xBF, 0x41),
    };
    static readonly string[] Utf8Names = { "text", "overlong", "truncated", "truncated end", "surrogate", "toobig", "stray", "f5", "bom" };

    public static readonly byte[][] Utf16Vectors =
    {
        B(0x3D, 0xD8, 0x00, 0xDE), B(0x3D, 0xD8, 0x41, 0x00), B(0x00, 0xDE, 0x41, 0x00), B(0x41, 0x00, 0x3D, 0xD8),
        B(0x41, 0x00, 0x42), B(0xFF, 0xFE, 0x41, 0x00),
    };
    static readonly string[] Utf16Names = { "astral", "lone high", "lone low", "high end", "odd", "bom" };

    static int SkipBom(int kind, byte[] b)
    {
        if (kind == 0 && b.Length >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) return 3;
        if (kind == 1 && b.Length >= 2 && b[0] == 0xFF && b[1] == 0xFE) return 2;
        return 0;
    }

    public static IEnumerable<(string, List<string>)> All(Dictionary<int, PageTable> t)
    {
        // T2.1
        var u8 = new List<string>
        {
            "cp=65001",
            "enc ascii=" + HexBytes(Utf8.GetBytes("ABC")),
            "enc bmp=" + HexBytes(Utf8.GetBytes("\u00E9\u20AC")),
            "enc astral=" + HexBytes(Utf8.GetBytes(Smile)),
            "enc lone=" + HexBytes(Utf8.GetBytes("A" + Hi + "B")),
            "enc lowfirst=" + HexBytes(Utf8.GetBytes(Lo + Hi)),
        };
        for (int i = 0; i < Utf8Vectors.Length; i++) u8.Add($"dec {Utf8Names[i]}=" + HexText(Utf8.GetString(Utf8Vectors[i])));
        u8.Add("dec empty=");
        u8.Add($"skip bom={SkipBom(0, B(0xEF, 0xBB, 0xBF, 0x41))}");
        u8.Add($"skip none={SkipBom(0, B(0x41))}");
        u8.Add($"skip short={SkipBom(0, B(0xEF, 0xBB))}");
        u8.Add("strict lone=" + HexBytes(Utf8.GetBytes("A" + Hi)));
        yield return ("encoding_utf8", u8);

        // T2.2
        var u16 = new List<string>
        {
            "cp=1200",
            "enc text=" + HexBytes(Utf16.GetBytes("A\u00E9\u20AC")),
            "enc astral=" + HexBytes(Utf16.GetBytes(Smile)),
            "enc lone high=" + HexBytes(Utf16.GetBytes("A" + Hi)),
            "enc lone low=" + HexBytes(Utf16.GetBytes(Lo + "B")),
        };
        for (int i = 0; i < Utf16Vectors.Length; i++) u16.Add($"dec {Utf16Names[i]}=" + HexText(Utf16.GetString(Utf16Vectors[i])));
        u16.Add($"skip bom={SkipBom(1, B(0xFF, 0xFE, 0x41, 0x00))}");
        u16.Add($"skip none={SkipBom(1, B(0x41, 0x00))}");
        u16.Add($"skip utf8 bom={SkipBom(1, B(0xEF, 0xBB, 0xBF))}");
        yield return ("encoding_utf16le", u16);

        // T2.3
        var ascii = Encoding.ASCII;
        yield return ("encoding_ascii", new List<string>
        {
            "cp=20127",
            "dec=" + HexText(ascii.GetString(B(0x41, 0x7F, 0x80, 0xFF))),
            "enc=" + HexBytes(ascii.GetBytes("A\u00E9\u20AC" + Smile + Hi + "Z")),
            "strict=" + HexBytes(ascii.GetBytes("\u00E9")),
            "skip=" + SkipBom(2, B(0xEF, 0xBB, 0xBF)),
        });

        // T2.4
        yield return ("encoding_sbcs_windows", Pages.Windows.Select(p => Sweep(t[p], false)).ToList());
        yield return ("encoding_sbcs_dos", Pages.Dos.Select(p => Sweep(t[p], false)).ToList());
        yield return ("encoding_sbcs_iso", Pages.Iso.Select(p => Sweep(t[p], false)).ToList());
        yield return ("encoding_sbcs_mac", Pages.Mac.Select(p => Sweep(t[p], false)).ToList());

        // T2.5
        var c1252 = t[1252];
        var hi80 = Enumerable.Range(0x80, 0x20).Select(x => (byte)x).ToArray();
        yield return ("encoding_sbcs_vectors", new List<string>
        {
            "1252 bf A-macron=" + HexBytes(c1252.Default.GetBytes("\u0100")),
            "1252 strict A-macron=" + HexBytes(c1252.Replacement.GetBytes("\u0100")),
            "1252 euro=" + HexBytes(c1252.Default.GetBytes("\u20AC")),
            "1252 dec 80-9F=" + HexText(c1252.Default.GetString(hi80)),
            "874 dec=" + HexText(t[874].Default.GetString(B(0xDB, 0xDC, 0xDD, 0xDE, 0xFC, 0xFD, 0xFE, 0xFF))),
            "1255 dec=" + HexText(t[1255].Default.GetString(B(0xCA, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF, 0xFB, 0xFC, 0xFF))),
            "1256 dec=" + HexText(t[1256].Default.GetString(B(0x81, 0x8D, 0x8F, 0x90, 0x9D))),
            "437 box enc=" + HexBytes(t[437].Default.GetBytes("\u2554\u2550\u2557")),
            "437 box dec=" + HexText(t[437].Default.GetString(B(0xC9, 0xCD, 0xBB))),
            "28605 euro dec=" + HexText(t[28605].Default.GetString(B(0xA4))),
            "28605 euro enc=" + HexBytes(t[28605].Default.GetBytes("\u20AC")),
            "28591 dec=" + HexText(t[28591].Default.GetString(B(0x80, 0xA4, 0xFF))),
        });

        // T2.6
        foreach (var (cp, lead, eudc, sample, extra) in Dbcs)
        {
            var p = t[cp];
            var lines = new List<string>
            {
                Sweep(p, true),
                "invalid pair=" + HexText(p.Default.GetString(B(lead, 0x20))),
                "lone lead=" + HexText(p.Default.GetString(B(0x41, lead))),
                "eudc=" + HexText(p.Default.GetString(eudc)),
                "sample enc=" + HexBytes(p.Default.GetBytes(sample)),
                "sample dec=" + HexText(p.Default.GetString(p.Default.GetBytes(sample))),
            };
            lines.AddRange(extra(p));
            yield return ($"encoding_cp{cp}", lines);
        }

        // T2.7
        var k932 = t[932];
        yield return ("encoding_bestfit_vs_strict", new List<string>
        {
            "1252 astral bf=" + HexBytes(c1252.Default.GetBytes("A" + Smile + "B")),
            "1252 astral strict=" + HexBytes(c1252.Replacement.GetBytes("A" + Smile + "B")),
            "1252 lone bf=" + HexBytes(c1252.Default.GetBytes("A" + Hi + "B")),
            "1252 lone strict=" + HexBytes(c1252.Replacement.GetBytes("A" + Hi + "B")),
            "1252 lone low bf=" + HexBytes(c1252.Default.GetBytes(Lo + "B")),
            "1252 mixed bf=" + HexBytes(c1252.Default.GetBytes("\u0100\u00E9\u2026\u0151")),
            "1252 mixed strict=" + HexBytes(c1252.Replacement.GetBytes("\u0100\u00E9\u2026\u0151")),
            "932 astral bf=" + HexBytes(k932.Default.GetBytes("A" + Smile + "B")),
            "932 astral strict=" + HexBytes(k932.Replacement.GetBytes("A" + Smile + "B")),
            "932 yen bf=" + HexBytes(k932.Default.GetBytes("\u00A5")),
            "932 yen strict=" + HexBytes(k932.Replacement.GetBytes("\u00A5")),
            "utf8 strict lone=" + HexBytes(Utf8.GetBytes("A" + Hi)),
            "strict codePage=1252",
        });

        // T2.8 (.NET + the hand-written guard text)
        byte[] abcd = B(0x41, 0x42, 0x43, 0x44);
        byte[] j = B(0x41, 0x82, 0xA0, 0x42);
        var range = new List<string>
        {
            "mid=" + HexText(Utf8.GetString(abcd, 1, 2)),
            "empty=" + HexText(Utf8.GetString(abcd, 4, 0)),
            "all=" + HexText(Utf8.GetString(abcd, 0, 4)),
            "utf8 split=" + HexText(Utf8.GetString(B(0x41, 0xE2, 0x82, 0xAC), 0, 3)),
            "932 split=" + HexText(k932.Default.GetString(j, 0, 2)),
            "932 pair=" + HexText(k932.Default.GetString(j, 1, 2)),
            "932 tail=" + HexText(k932.Default.GetString(j, 2, 2)),
        };
        foreach (var (off, cnt) in new[] { (-1, 1), (0, 5), (3, 2), (0, -1), (5, 0) })
            range.Add($"decodeRange: {cnt} byte(s) from offset {off} is out of range for length 4");
        yield return ("encoding_decode_range", range);

        // T2.9 (hand: the dispatcher's own contract, plus each page's round trip through .NET)
        var look = new List<string>();
        const string probe = "Polyglot AZaz";
        foreach (int cp in Pages.All)
        {
            var e = t[cp].Default;
            look.Add($"{cp} {cp} {(e.GetString(e.GetBytes(probe)) == probe ? "ok" : "bad")}");
        }
        foreach (int cp in new[] { 28600, 0, 65001, -1, 1200 }) look.Add($"{cp} null");
        yield return ("encoding_codepage_lookup", look);

        // T2.13
        yield return ("encoding_can_encode", new List<string>
        {
            "1252 A=" + Tf(CanEncode(c1252, 0x41)),
            "1252 A-macron=" + Tf(CanEncode(c1252, 0x100)),
            "1252 euro=" + Tf(CanEncode(c1252, 0x20AC)),
            "1252 question=" + Tf(CanEncode(c1252, 0x3F)),
            "1252 astral=" + Tf(CanEncode(c1252, 0x1F600)),
            "1252 surrogate=" + Tf(CanEncode(c1252, 0xD800)),
            "1252 negative=" + Tf(CanEncode(c1252, -1)),
            "1252 beyond=" + Tf(CanEncode(c1252, 0x110000)),
            "1252 strict A-macron=" + Tf(CanEncode(c1252, 0x100)),
            "932 hiragana=" + Tf(CanEncode(k932, 0x3042)),
            "932 yen=" + Tf(CanEncode(k932, 0xA5)),
            "932 astral=" + Tf(CanEncode(k932, 0x1F600)),
            "utf8 astral=" + Tf(CanEncodeUnicode(0x1F600)),
            "utf8 surrogate=" + Tf(CanEncodeUnicode(0xDFFF)),
            "utf8 beyond=" + Tf(CanEncodeUnicode(0x110000)),
            "utf16le astral=" + Tf(CanEncodeUnicode(0x10FFFF)),
            "utf16le surrogate=" + Tf(CanEncodeUnicode(0xD800)),
            "ascii A=" + Tf(0x41 < 128),
            "ascii e-acute=" + Tf(0xE9 < 128),
            "ascii astral=" + Tf(false),
        });
    }

    // T2.6: per DBCS page, an invalid lead (with an ASCII trail), an EUDC pair, a sample, and page-specific lines
    static readonly (int Cp, int Lead, byte[] Eudc, string Sample, Func<PageTable, IEnumerable<string>> Extra)[] Dbcs =
    {
        (932, 0x81, B(0xF0, 0x40), "\u65E5\u672C\u8A9E\uFF71\u00A5", p => new[]
        {
            "kana=" + HexText(p.Default.GetString(B(0xB1, 0xDF))),
            "yen bf=" + HexBytes(p.Default.GetBytes("\u00A5")),
            "yen strict=" + HexBytes(p.Replacement.GetBytes("\u00A5")),
        }),
        (936, 0x81, B(0xAA, 0xA1), "\u4E2D\u6587\u20AC", p => Array.Empty<string>()),
        (949, 0x81, B(0xC9, 0xA1), "\uD55C\uAD6D\uC5B4", p => Array.Empty<string>()),
        (950, 0x81, B(0xFA, 0x40), "\u4E2D\u6587", p => Array.Empty<string>()),
        (1361, 0x88, B(0xD8, 0x31), "\uAC00\uD7A3", p => new[]
        {
            "hangul=" + HexText(p.Default.GetString(B(0x88, 0x61))),
        }),
    };
}

// std_encoding_tables.cpp: each generated module is one C++ string (adjacent literal pieces of at most 16,000
// chars: MSVC's C2026 limit is 16,380 per literal, and S8 found no C1091 on the concatenation).
static class Cpp
{
    const int Piece = 16000;

    static IEnumerable<string> Pieces(string line)
    {
        for (int i = 0; i < line.Length; i += Piece) yield return line.Substring(i, Math.Min(Piece, line.Length - i));
    }

    static string Literal(string s)
    {
        if (s.Any(c => c < 0x20 || c > 0x7E)) throw new InvalidOperationException($"non-ASCII in a generated module line: {s}");
        return "\"" + s.Replace("\\", "\\\\").Replace("\"", "\\\"") + "\"";
    }

    static void Module(StringBuilder o, string ident, IEnumerable<string> pgLines)
    {
        o.Append("const char* const ").Append(ident).Append(" =\n");
        foreach (string line in pgLines)
        {
            var ps = Pieces(line).ToList();
            if (ps.Count == 0) ps.Add("");
            for (int i = 0; i < ps.Count; i++)
                o.Append("    ").Append(Literal(ps[i])).Append(i == ps.Count - 1 ? " \"\\n\"\n" : "\n");
        }
        o.Append(";\n\n");
    }

    public static string Emit(Dictionary<int, PageTable> tables, string net)
    {
        var o = new StringBuilder();
        o.Append($"// GENERATED from .NET {net} by scripts/gen-encoding-tables.ps1 — do not edit; regenerate instead.\n");
        o.Append("// P42 slice 3 (D6, D7, D20): the std.encoding page modules (std.encoding.cpNNN, one per code page, each\n");
        o.Append("// importing std.encoding only) and the std.encoding.codepages dispatcher. Each page module's source is\n");
        o.Append("// one string; the format of its base64 table is documented in scripts/gen-encoding-tables/Program.cs.\n");
        o.Append("#include \"mintplayer/polyglot/std_generated.hpp\"\n\n");
        o.Append("namespace mintplayer::polyglot {\n\nnamespace {\n\n");
        foreach (int cp in Pages.All)
        {
            var t = tables[cp];
            Module(o, $"kCp{cp}", new[]
            {
                $"// std.encoding.cp{cp}: {t.Default.EncodingName}, the tables .NET {net} uses (generated).",
                "import { Encoding } from \"std.encoding\"",
                "",
                $"let _pg_cp{cp}: Encoding = Encoding._pg_fromTable({cp}, \"{t.Base64}\")",
                "",
                $"fn cp{cp}(): Encoding => _pg_cp{cp}",
            });
        }
        var disp = new List<string>
        {
            "// std.encoding.codepages: the 42-page dispatcher (generated). It imports every page; a browser build that",
            "// loads pages on demand imports one std.encoding.cpNNN module instead.",
            "import { Encoding } from \"std.encoding\"",
        };
        foreach (int cp in Pages.All) disp.Add($"import {{ cp{cp} }} from \"std.encoding.cp{cp}\"");
        disp.Add("");
        disp.Add("fn codePage(cp: i32): Encoding? {");
        foreach (int cp in Pages.All)
        {
            disp.Add($"  if cp == {cp} {{");
            disp.Add($"    return cp{cp}()");
            disp.Add("  }");
        }
        disp.Add("  return null");
        disp.Add("}");
        Module(o, "kCodepages", disp);
        o.Append("} // namespace\n\n");
        o.Append($"const char* const kEncodingTablesNetVersion = \"{net}\";\n\n");
        o.Append("const GeneratedStdModule kGeneratedStdModules[] = {\n");
        foreach (int cp in Pages.All) o.Append($"    {{\"std.encoding.cp{cp}\", kCp{cp}}},\n");
        o.Append("    {\"std.encoding.codepages\", kCodepages},\n");
        o.Append("    {nullptr, nullptr},\n};\n\n");
        o.Append("} // namespace mintplayer::polyglot\n");
        return o.ToString();
    }
}
