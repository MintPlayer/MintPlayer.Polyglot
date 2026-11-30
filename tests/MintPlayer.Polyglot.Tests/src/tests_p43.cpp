// P43 (issues #85, #86, #89–#99) — the issue batch. PRD: docs/prd/issue-85-99-batch/.
// The spike section prints what it observes (CI's unit leg log is where the spikes are read); the slice sections
// below it are ordinary pins.

#include "test_support.hpp"

namespace {

// The first line where two texts differ, as "<a line> | <b line>" ("" when they are equal).
std::string firstDifference(const std::string& a, const std::string& b) {
    std::istringstream sa(a), sb(b);
    std::string la, lb;
    while (true) {
        const bool ga = static_cast<bool>(std::getline(sa, la));
        const bool gb = static_cast<bool>(std::getline(sb, lb));
        if (!ga && !gb) return "";
        if (!ga) la = "<end>";
        if (!gb) lb = "<end>";
        if (la != lb || !ga || !gb) return la + " | " + lb;
    }
}

void spikeS3LinkNamesAcrossRoots() {
    // S3 (ANALYSIS F, blocker 2): a shared module's names are decided per closure. Root B declares a generic
    // `show<T>` that also applies to its call of lib's `show(string)`, so C# mangles both into signature link
    // names in B's compile, and PHP mangles the name declared in two modules of B's closure. Root A sees only
    // lib's `show`. The CLI writes lib once, from the first root, so the other root's call sites must agree with
    // that text. This prints whether they do.
    const char* lib = "fn show(x: string): i32 => 1\nfn useShow(): i32 => show(\"lib\")\n";
    const char* rootA = "import { show } from \"./lib\"\nfn mainA() {\n  print(show(\"a\"))\n}\n";
    const char* rootB =
        "import { show, useShow } from \"./lib\"\nfn show<T>(x: T): i32 => 2\n"
        "fn mainB() {\n  print(show(\"b\") + useShow())\n}\n";
    MapModuleResolver res({{"./lib", lib}});
    for (const char* t : {"csharp", "php", "typescript", "python"}) {
        EmitResult a = compile(rootA, findTarget(t), &res, LibConfig{{"io"}}, "a.pg");
        EmitResult b = compile(rootB, findTarget(t), &res, LibConfig{{"io"}}, "b.pg");
        if (!a.ok || !b.ok) {
            std::cout << "SPIKE S3 " << t << ": compile failed (A ok=" << a.ok << ", B ok=" << b.ok << "): "
                      << (a.ok ? firstErr(b) : firstErr(a)) << "\n";
            continue;
        }
        const std::string viaA = moduleCode(a, "lib"), viaB = moduleCode(b, "lib");
        const std::string diff = firstDifference(viaA, viaB);
        std::cout << "SPIKE S3 " << t << ": lib via A " << (diff.empty() ? "==" : "!=") << " lib via B"
                  << (diff.empty() ? "" : "; first difference: " + diff) << "\n";
    }
}

} // namespace

void run_p43() {
    // ---- Spikes (PLAN slice 0): printed, never asserted -------------------------------------------------------
    spikeS3LinkNamesAcrossRoots();
}
