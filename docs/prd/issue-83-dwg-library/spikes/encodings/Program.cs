using System.Text;

Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
var outDir = args[0];
Directory.CreateDirectory(outDir);
int[] pages = { 874, 932, 936, 949, 950, 1250, 1251, 1252, 1253, 1254, 1255, 1256, 1257, 1258 };
int[] dbcs = { 932, 936, 949, 950 };

static string Hex(byte[] b) => Convert.ToHexString(b);
static string Cps(string s) => string.Join(" ", s.EnumerateRunes().Select(r => r.Value.ToString("X4")));

foreach (var p in pages)
{
    var dec = Encoding.GetEncoding(p); // default fallbacks (best-fit)
    var decRepl = Encoding.GetEncoding(p, EncoderFallback.ReplacementFallback, DecoderFallback.ReplacementFallback);
    using (var w = new StreamWriter(Path.Combine(outDir, $"dec{p}.tsv")))
    {
        for (int b = 0; b < 256; b++)
            w.WriteLine($"{b:X2}\t{Cps(dec.GetString(new[] { (byte)b }))}");
        if (dbcs.Contains(p))
            for (int l = 0x81; l <= 0xFE; l++)
                for (int t = 0; t < 256; t++)
                    w.WriteLine($"{l:X2}{t:X2}\t{Cps(dec.GetString(new[] { (byte)l, (byte)t }))}");
    }
    // encode every BMP scalar (skip surrogates) with default (best-fit) and with '?' replacement
    int bestFitOnly = 0, qm = 0;
    using (var w = new StreamWriter(Path.Combine(outDir, $"enc{p}.tsv")))
    {
        for (int c = 0; c < 0x10000; c++)
        {
            if (c >= 0xD800 && c <= 0xDFFF) continue;
            var s = ((char)c).ToString();
            var a = dec.GetBytes(s);
            var r = decRepl.GetBytes(s);
            string tag = Hex(a) == Hex(r) ? "=" : "BF";
            if (tag == "BF") bestFitOnly++;
            w.WriteLine($"{c:X4}\t{Hex(a)}\t{Hex(r)}");
        }
        // astral + lone surrogates
        foreach (var s in new[] { "😀", "\uD800", "\uDC00", "a\uD800b" })
            w.WriteLine($"S:{Cps(s)}\t{Hex(dec.GetBytes(s))}\t{Hex(decRepl.GetBytes(s))}");
    }
    Console.WriteLine($"cp{p}: {dec.EncodingName} bestFitFallback={dec.EncoderFallback.GetType().Name} decFallback={dec.DecoderFallback.GetType().Name} chars-whose-default-differs-from-'?'-replacement={bestFitOnly}");
}
// UTF-8 / UTF-16LE behaviours
var u8 = new UTF8Encoding(false);
Console.WriteLine("UTF8 decode lone C3: " + Cps(u8.GetString(new byte[] { 0xC3 })));
Console.WriteLine("UTF8 decode C3 28: " + Cps(u8.GetString(new byte[] { 0xC3, 0x28 })));
Console.WriteLine("UTF8 decode E2 82 (trunc): " + Cps(u8.GetString(new byte[] { 0xE2, 0x82 })));
Console.WriteLine("UTF8 decode E2 82 41: " + Cps(u8.GetString(new byte[] { 0xE2, 0x82, 0x41 })));
Console.WriteLine("UTF8 decode ED A0 80 (surrogate): " + Cps(u8.GetString(new byte[] { 0xED, 0xA0, 0x80 })));
Console.WriteLine("UTF8 decode C0 80 (overlong): " + Cps(u8.GetString(new byte[] { 0xC0, 0x80 })));
Console.WriteLine("UTF8 decode F4 90 80 80 (>10FFFF): " + Cps(u8.GetString(new byte[] { 0xF4, 0x90, 0x80, 0x80 })));
Console.WriteLine("UTF8 decode BOM EF BB BF 41 via GetString: " + Cps(u8.GetString(new byte[] { 0xEF, 0xBB, 0xBF, 0x41 })));
Console.WriteLine("UTF8 encode lone D800: " + Hex(u8.GetBytes("\uD800")));
Console.WriteLine("UTF8 encode a D800 b: " + Hex(u8.GetBytes("a\uD800b")));
var u16 = new UnicodeEncoding(false, false);
Console.WriteLine("UTF16LE decode odd 41 00 42: " + Cps(u16.GetString(new byte[] { 0x41, 0, 0x42 })));
Console.WriteLine("UTF16LE decode lone high 00 D8 41 00: " + Cps(u16.GetString(new byte[] { 0, 0xD8, 0x41, 0 })));
Console.WriteLine("UTF16LE decode lone low 00 DC: " + Cps(u16.GetString(new byte[] { 0, 0xDC })));
Console.WriteLine("UTF16LE encode lone D800: " + Hex(u16.GetBytes("\uD800")));
Console.WriteLine("UTF16LE decode FF FE 41 00: " + Cps(u16.GetString(new byte[] { 0xFF, 0xFE, 0x41, 0 })));
