// Prepares the npm packages that do not exist yet for trusted publishing (P47, issue #129). A maintainer runs it ONCE, by hand,
// shortly before the first release that has them:
//
//     npm login                                   # an account that may publish under @mintplayer
//     node scripts/first-npm-publish.mjs          # shows what it would do
//     node scripts/first-npm-publish.mjs --publish
//
// npm accepts a trusted publisher only for a package that exists. So each missing package gets an empty 0.0.0-dev version, and
// then release.yml of this repository as its trusted publisher. The release publishes the real version, which becomes `latest`.
// Running it again skips what is done. npm asks for your second factor in the browser; choose
// "skip for 5 minutes" there, and it asks once. A new trusted publisher must be used within 2 days, so release soon after.
import { spawnSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const repository = "MintPlayer/MintPlayer.Polyglot", workflow = "release.yml", registry = "https://registry.npmjs.org/", version = "0.0.0-dev";
const packages = [
    ...["win32-x64", "linux-x64", "linux-arm64", "darwin-x64", "darwin-arm64"].map((p) => `@mintplayer/polyglot-cli-${p}`),
    "@mintplayer/polyglot-std", "@mintplayer/polyglot",
];
const publish = process.argv.includes("--publish");
if (process.argv.slice(2).some((a) => a !== "--publish")) { console.error("usage: node scripts/first-npm-publish.mjs [--publish]"); process.exit(64); }

// npm is npm.cmd on Windows, which needs a shell; every argument here is a constant of this file
const npm = (args, { cwd, quiet, exe = "npm" } = {}) => spawnSync([exe, ...args, `--registry=${registry}`].join(" "), { cwd, shell: true, encoding: "utf8", stdio: quiet ? "pipe" : "inherit" });
const fail = (m) => { console.error(`first-npm-publish: ${m}`); process.exit(1); };

// The registry refuses a trusted publisher without --allow-publish (E400), which npm knows from 11.15 on. npx fetches such an npm
// for this script only, so the installed one does not matter.
const trust = "npx --yes npm@^11.15.0 trust";

const exists = async (name) => {
    const r = await fetch(registry + name.replace("/", "%2f"));
    if (r.status !== 200 && r.status !== 404) fail(`${name}: the registry answered HTTP ${r.status}`);
    return r.status === 200;
};
const missing = [];
for (const name of packages) {
    const there = await exists(name);
    console.log(`${there ? "exists " : "missing"}  ${name}`);
    if (!there) missing.push(name);
}
if (!publish) {
    console.log(`\nWith --publish: ${missing.length ? `publishes an empty ${version} of the ${missing.length} missing packages, and ` : ""}makes ${workflow} of ${repository} the trusted publisher of all ${packages.length}.`);
    process.exit(0);
}
if (npm(["whoami"], { quiet: true }).status !== 0) fail("you are not logged in to npm; run: npm login");

for (const name of missing) {
    const dir = mkdtempSync(join(tmpdir(), "polyglot-first-publish-"));
    try {
        writeFileSync(join(dir, "package.json"), JSON.stringify({
            name, version, license: "MIT", description: "Reserved for the Polyglot compiler; the first release follows",
            repository: { type: "git", url: `https://github.com/${repository}.git` }, publishConfig: { access: "public" },
        }, null, 2));
        writeFileSync(join(dir, "README.md"), `This version is empty. See https://github.com/${repository}.\n`);
        console.log(`\npublishing ${name}@${version}`);
        if (npm(["publish", "--access=public", "--tag=dev"], { cwd: dir }).status !== 0) fail(`${name} was not published; run this script again after solving it`);
    } finally { rmSync(dir, { recursive: true, force: true }); }
}
const untrusted = [];
for (const name of packages) {
    const listed = npm(["list", name, "--json"], { quiet: true, exe: trust });
    if (listed.status === 0 && listed.stdout.includes(workflow) && listed.stdout.includes(repository)) { console.log(`trusted  ${name}`); continue; }
    console.log(`\ntrusting ${workflow} for ${name}`);
    if (npm(["github", name, `--file=${workflow}`, `--repo=${repository}`, "--allow-publish", "--yes"], { exe: trust }).status !== 0) untrusted.push(name);
    await new Promise((done) => setTimeout(done, 2000)); // npm's own advice, against its rate limit
}
if (untrusted.length) fail(`no trusted publisher for ${untrusted.join(", ")}; run this script again, or add it on npmjs.com (package > Settings > Trusted publisher)`);
console.log("\nAll packages are ready for the release.");
