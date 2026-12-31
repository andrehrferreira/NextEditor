// Starts dist/cli/hook-main.js of @hivehub/rulebook wherever this computer has it, so that .claude/settings.json holds
// no path of one computer. A computer without rulebook goes on without its hooks, and nothing is ever blocked from here.
// The name of this file ends in hook-main.js: `rulebook update` knows its own entries by that and would add them twice.
// It is CommonJS, which every Node takes in a .js file without a package.json.
const { execSync } = require("node:child_process");
const { existsSync } = require("node:fs");
const path = require("node:path");
const { pathToFileURL } = require("node:url");

const ENTRY = path.join("@hivehub", "rulebook", "dist", "cli", "hook-main.js");

/** Where the packages can be, from the project to the whole computer. npm takes half a second, so it is asked last. */
function* places() {
  const { CLAUDE_PROJECT_DIR, APPDATA, NVM_SYMLINK, HOME } = process.env;
  yield path.join(CLAUDE_PROJECT_DIR || process.cwd(), "node_modules");
  const beside = path.dirname(process.execPath);
  yield process.platform === "win32" ? path.join(beside, "node_modules") : path.join(beside, "..", "lib", "node_modules");
  if (NVM_SYMLINK) yield path.join(NVM_SYMLINK, "node_modules");
  if (APPDATA) yield path.join(APPDATA, "npm", "node_modules");
  if (HOME) yield path.join(HOME, ".npm-global", "lib", "node_modules");
  try {
    // By a shell, because npm is a .cmd on Windows and Node starts none of those without one.
    yield execSync("npm root -g", { encoding: "utf8", stdio: ["ignore", "pipe", "ignore"], timeout: 4000, windowsHide: true }).trim();
  } catch {
    // no npm here
  }
}

function findEntry() {
  const chosen = process.env.RULEBOOK_HOOK_MAIN;
  if (chosen && existsSync(chosen)) return chosen;
  for (const place of places()) if (place && existsSync(path.join(place, ENTRY))) return path.join(place, ENTRY);
  return null;
}

const entry = findEntry();
if (entry)
  import(pathToFileURL(entry).href).catch((problem) => {
    console.error(`The hook of rulebook did not run: ${problem}`);
    process.exitCode = 0;
  });
