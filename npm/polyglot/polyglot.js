#!/usr/bin/env node
// Starts the native polyglot CLI of this platform. It is in an optional dependency, of which npm installs only the one that
// fits (PRD P22): no download script, so it works offline and with --ignore-scripts.
"use strict";
const { spawn } = require("node:child_process");
const { dirname, join } = require("node:path");

const name = `@mintplayer/polyglot-cli-${process.platform}-${process.arch}`;
let folder;
try {
    folder = dirname(require.resolve(`${name}/package.json`));
} catch {
    console.error(
        `polyglot: the package ${name} is not installed. Either there is no polyglot build for this platform, or npm ` +
        "skipped the optional dependencies (--omit=optional, or a node_modules copied from another platform); install again without that.");
    process.exit(69);
}

const child = spawn(join(folder, process.platform === "win32" ? "polyglot.exe" : "polyglot"), process.argv.slice(2), { stdio: "inherit" });
// `--watch` and `lsp` keep running: whoever stops this process means the CLI. (Ctrl+C reaches both by itself.)
for (const signal of ["SIGINT", "SIGTERM", "SIGHUP"]) process.on(signal, () => child.kill(signal));
child.on("error", (e) => {
    console.error(`polyglot: cannot start the CLI of ${name}: ${e.message}`);
    process.exit(69);
});
child.on("exit", (code, signal) => {
    if (signal) {
        process.removeAllListeners(signal);
        process.kill(process.pid, signal);
    } else process.exit(code);
});
