// S8: dump .NET's decode and encode for the 41 pages of PRD §3.2 (D20).
// dec<cp>.tsv: byte (or lead+trail) -> UTF-16 code units (hex, space separated)
// enc<cp>.tsv: BMP scalar -> default (best-fit) bytes, replacement ('?') bytes
using System.Text;

Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
var outDir = args[0];
Directory.CreateDirectory(outDir);
int[] pages = {
    874, 932, 936, 949, 950, 1250, 1251, 1252, 1253, 1254, 1255, 1256, 1257, 1258,
    437, 720, 737, 775, 850, 852, 855, 857, 860, 861, 863, 864, 865, 866, 869,
    28591, 28592, 28593, 28594, 28595, 28596, 28597, 28598, 28599, 28603, 28605, 1361 };
Console.WriteLine("pages: " + pages.Length);

static string Hex(byte[] b) => Convert.ToHexString(b);
static string Units(string s) => string.Join(" ", s.Select(c => ((int)c).ToString("X4")));

foreach (var p in pages)
{
    var enc = Encoding.GetEncoding(p); // default fallbacks (best-fit encode)
    var repl = Encoding.GetEncoding(p, EncoderFallback.ReplacementFallback, DecoderFallback.ReplacementFallback);
    bool isDbcs = enc.GetMaxByteCount(1) > 2 && !enc.IsSingleByte;
    int pairs = 0;
    using (var w = new StreamWriter(Path.Combine(outDir, $"dec{p}.tsv")))
    {
        for (int b = 0; b < 256; b++)
            w.WriteLine($"{b:X2}\t{Units(enc.GetString(new[] { (byte)b }))}");
        if (!enc.IsSingleByte)
            for (int l = 0x81; l <= 0xFE; l++)
                for (int t = 0; t < 256; t++)
                {
                    w.WriteLine($"{l:X2}{t:X2}\t{Units(enc.GetString(new[] { (byte)l, (byte)t }))}");
                    pairs++;
                }
    }
    int bf = 0;
    using (var w = new StreamWriter(Path.Combine(outDir, $"enc{p}.tsv")))
    {
        for (int c = 0; c < 0x10000; c++)
        {
            if (c >= 0xD800 && c <= 0xDFFF) continue;
            var s = ((char)c).ToString();
            var a = Hex(enc.GetBytes(s));
            var r = Hex(repl.GetBytes(s));
            if (a != r) bf++;
            w.WriteLine($"{c:X4}\t{a}\t{r}");
        }
    }
    Console.WriteLine($"cp{p}\tsingleByte={enc.IsSingleByte}\tpairsDumped={pairs}\tbestFitOnly={bf}\t{enc.EncodingName}");
}
