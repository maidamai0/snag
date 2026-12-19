// Launch a Plannotator annotate session for a local HTML file without the
// `plannotator` CLI. Reuses the pi extension's own server code so the review
// UI is the same one the /plannotator-review command opens.
//
// Usage: node plannotator_run.mjs <file.html> <out.json>
// Starts the local server, opens the browser, waits for approve/submit/close,
// writes the decision JSON to <out.json>, and exits.

import { readFileSync, writeFileSync } from "node:fs";
import { spawn } from "node:child_process";
import { homedir } from "node:os";
import { join } from "node:path";

const PKG = join(
  homedir(),
  ".pi/agent/npm/node_modules/@plannotator/pi-extension",
);

const [, , target, outPath] = process.argv;
if (!target || !outPath) {
  console.error("usage: plannotator_run.mjs <file.html> <out.json>");
  process.exit(2);
}

// Node refuses to strip types for files under node_modules, so load the TS
// sources through jiti (the same loader pi uses for extensions).
const { createJiti } = await import(
  join(
    homedir(),
    ".pi/agent/install/releases/1.10.0/node_modules/jiti/lib/jiti.mjs",
  )
);
const jiti = createJiti(import.meta.url);
const { startAnnotateServer } = await jiti.import(
  join(PKG, "server/serverAnnotate.ts"),
);
const { getPlanBrowserHtml } = await jiti.import(
  join(PKG, "plannotator-browser-runtime.ts"),
);

const htmlContent = getPlanBrowserHtml();
if (!htmlContent) {
  console.error("plannotator UI bundle is missing");
  process.exit(1);
}

const source = readFileSync(target, "utf-8");
const isHtml = /\.html?$/i.test(target);

const server = await startAnnotateServer({
  markdown: source,
  filePath: target,
  origin: "cli",
  mode: "annotate",
  rawHtml: isHtml ? source : undefined,
  renderHtml: isHtml,
  htmlContent,
  gate: true,
  approvalNotesSupported: true,
  agentCwd: process.cwd(),
});

console.log(server.url);
if (process.env.PLANNOTATOR_NO_BROWSER !== "1") {
  spawn("open", [server.url], { stdio: "ignore", detached: true }).unref();
}

const decision = await server.waitForDecision();
writeFileSync(outPath, JSON.stringify(decision, null, 2));
server.stop();

const approved = decision.approved === true;
console.log(
  approved ? "APPROVED" : decision.exit ? "CLOSED" : "ANNOTATED",
);
process.exit(0);
