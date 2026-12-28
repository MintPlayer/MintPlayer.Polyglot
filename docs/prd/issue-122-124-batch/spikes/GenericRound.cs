// Spike: a generic C# helper for Math.round / Math.clamp that needs no .NET 7 INumber<T> and no `where` clause.
using System;
using System.Collections.Generic;
using System.Diagnostics;

static class __PgRt
{
    // The typeof(T) tests are constants for a value type, so the JIT drops the other branches and the boxing.
    internal static T Round<T>(T x)
    {
        if (typeof(T) == typeof(double)) return (T)(object)Math.Round((double)(object)x!);
        if (typeof(T) == typeof(float)) return (T)(object)(float)Math.Round((double)(float)(object)x!);
        return x; // an integer rounds to itself
    }
    internal static T Clamp<T>(T x, T lo, T hi) => Lt(x, lo) ? lo : (Lt(hi, x) ? hi : x);
    internal static bool Lt<T>(T a, T b)
    {
        if (typeof(T) == typeof(double)) return (double)(object)a! < (double)(object)b!;
        if (typeof(T) == typeof(float)) return (float)(object)a! < (float)(object)b!;
        return Comparer<T>.Default.Compare(a, b) < 0;
    }
}

static class P
{
    // What a user's `fn g<T: INumber>(x: T): T => Math.round(x)` would emit: no constraint on T.
    static T g<T>(T x) => __PgRt.Round<T>(x);
    static T c<T>(T x, T lo, T hi) => __PgRt.Clamp<T>(x, lo, hi);

    static void Main()
    {
        Console.WriteLine($"{__PgRt.Round<int>(5)} {__PgRt.Round<long>(9007199254740993L)} {g(9007199254740993L)} {g(ulong.MaxValue)}");
        Console.WriteLine($"{g(2.5)} {g(3.5f)} {1 / g(-0.0)} {g(double.NaN)} {g(0.49999999999999994)}");
        Console.WriteLine($"{c(5L, 0L, 3L)} {c(double.NaN, 0, 1)} {c(-1.5f, 0f, 2f)} {c((byte)9, (byte)1, (byte)4)}");
        double s = 0;
        const int N = 50_000_000;
        for (int r = 0; r < 3; r++)
        {
            long a0 = GC.GetAllocatedBytesForCurrentThread();
            var w = Stopwatch.StartNew();
            for (int i = 0; i < N; i++) s += Math.Round(i * 0.3);
            double t1 = w.Elapsed.TotalMilliseconds;
            w.Restart();
            for (int i = 0; i < N; i++) s += __PgRt.Round<double>(i * 0.3);
            double t2 = w.Elapsed.TotalMilliseconds;
            long bytes = GC.GetAllocatedBytesForCurrentThread() - a0;
            Console.WriteLine($"native {t1 * 1e6 / N:f2} ns, generic {t2 * 1e6 / N:f2} ns, allocated {bytes} B ({s:e2})");
        }
    }
}
