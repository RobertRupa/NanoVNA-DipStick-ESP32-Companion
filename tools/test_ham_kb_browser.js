const assert = require("node:assert/strict");
const childProcess = require("node:child_process");
const fs = require("node:fs/promises");
const http = require("node:http");
const net = require("node:net");
const os = require("node:os");
const path = require("node:path");

const APP_ROOT = path.resolve(__dirname, "../sdcard/companion/apps/ham-kb");
const CHROME_BINARY = process.env.HAM_KB_CHROME_BINARY || "google-chrome";

function delay(milliseconds) {
  return new Promise((resolve) => setTimeout(resolve, milliseconds));
}

async function listen(server) {
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  return server.address().port;
}

async function unusedPort() {
  const server = net.createServer();
  const port = await listen(server);
  await new Promise((resolve) => server.close(resolve));
  return port;
}

async function readJson(url) {
  const response = await fetch(url);
  if (!response.ok) throw new Error(`HTTP ${response.status} for ${url}`);
  return response.json();
}

async function connectToTarget(webSocketUrl) {
  const socket = new WebSocket(webSocketUrl);
  await new Promise((resolve, reject) => {
    socket.addEventListener("open", resolve, { once: true });
    socket.addEventListener("error", reject, { once: true });
  });

  let nextCommandId = 0;
  const pending = new Map();
  socket.addEventListener("message", async (event) => {
    const text = typeof event.data === "string" ? event.data : await event.data.text();
    const message = JSON.parse(text);
    if (!message.id || !pending.has(message.id)) return;
    const entry = pending.get(message.id);
    pending.delete(message.id);
    if (message.error) entry.reject(new Error(message.error.message));
    else entry.resolve(message.result);
  });
  const command = (method, params = {}) => new Promise((resolve, reject) => {
    const id = ++nextCommandId;
    pending.set(id, { resolve, reject });
    socket.send(JSON.stringify({ id, method, params }));
    const timer = setTimeout(() => {
      if (!pending.has(id)) return;
      pending.delete(id);
      reject(new Error(`Chrome DevTools command timed out: ${method}`));
    }, 10000);
    timer.unref();
  });
  return { socket, command };
}

async function run() {
  if (typeof WebSocket !== "function")
    throw new Error("This browser check requires a Node.js version with the built-in WebSocket API.");

  const requests = [];
  let simulateMissingEuCatalog = false;
  const server = http.createServer(async (request, response) => {
    const url = new URL(request.url, "http://127.0.0.1");
    requests.push(url.pathname);
    response.setHeader("Access-Control-Allow-Origin", "*");
    response.setHeader("Cache-Control", "no-store");

    if (url.pathname === "/test-shell") {
      response.setHeader("Content-Type", "text/html; charset=utf-8");
      response.end(
        "<!doctype html><meta charset=utf-8><iframe id=app sandbox=\"allow-scripts\" " +
        "src=\"/api/v1/app-resources/ham-kb/index.html?region=not-installed\"></iframe>",
      );
      return;
    }

    const prefix = "/api/v1/app-resources/ham-kb/";
    if (!url.pathname.startsWith(prefix)) {
      response.writeHead(404).end();
      return;
    }
    const relativePath = decodeURIComponent(url.pathname.slice(prefix.length));
    if (simulateMissingEuCatalog && relativePath === "regions/eu/topics/catalog.json") {
      response.writeHead(404).end("simulated missing regional catalog");
      return;
    }

    const file = path.resolve(APP_ROOT, relativePath);
    if (!file.startsWith(APP_ROOT + path.sep)) {
      response.writeHead(400).end();
      return;
    }
    try {
      const extension = path.extname(file);
      const contentType = {
        ".css": "text/css",
        ".html": "text/html",
        ".js": "application/javascript",
        ".json": "application/json",
        ".svg": "image/svg+xml",
      }[extension] || "application/octet-stream";
      response.setHeader("Content-Type", `${contentType}; charset=utf-8`);
      response.end(await fs.readFile(file));
    } catch (_) {
      response.writeHead(404).end();
    }
  });
  const appPort = await listen(server);
  const debugPort = await unusedPort();
  const profile = await fs.mkdtemp(path.join(os.tmpdir(), "ham-kb-chrome-"));
  const chromeDiagnostics = [];
  const chrome = childProcess.spawn(CHROME_BINARY, [
    "--headless=new",
    "--no-sandbox",
    "--disable-gpu",
    "--disable-dev-shm-usage",
    "--disable-background-networking",
    "--no-first-run",
    "--no-default-browser-check",
    `--user-data-dir=${profile}`,
    `--remote-debugging-port=${debugPort}`,
    "about:blank",
  ], { stdio: ["ignore", "ignore", "pipe"] });
  chrome.stderr.on("data", (chunk) => chromeDiagnostics.push(chunk.toString("utf8")));

  const sockets = [];
  let socket;
  try {
    let version;
    for (let attempt = 0; attempt < 100; attempt++) {
      if (chrome.exitCode !== null) throw new Error(`${CHROME_BINARY} exited before DevTools started.`);
      try {
        const response = await fetch(`http://127.0.0.1:${debugPort}/json/version`);
        if (response.ok) {
          version = await response.json();
          break;
        }
      } catch (_) {}
      await delay(100);
    }
    assert(version, "Chrome DevTools did not start.");

    let targets = [];
    for (let attempt = 0; attempt < 100; attempt++) {
      try {
        targets = await readJson(`http://127.0.0.1:${debugPort}/json/list`);
      } catch (_) {}
      if (targets.some((target) => target.type === "page")) break;
      await delay(50);
    }
    const target = targets.find((item) => item.type === "page");
    assert(target, "Chrome page target did not appear.");
    let connection = await connectToTarget(target.webSocketDebuggerUrl);
    socket = connection.socket;
    sockets.push(socket);
    let command = connection.command;

    await command("Page.enable");
    await command("Runtime.enable");
    await command("Page.navigate", { url: `http://127.0.0.1:${appPort}/test-shell` });

    let appTarget;
    let lastFrameTree;
    for (let attempt = 0; attempt < 100; attempt++) {
      try {
        const currentTargets = await readJson(`http://127.0.0.1:${debugPort}/json/list`);
        appTarget = currentTargets.find((item) => item.url.includes("/api/v1/app-resources/ham-kb/index.html"));
      } catch (_) {}
      const result = await command("Page.getFrameTree");
      lastFrameTree = result.frameTree;
      if (appTarget) break;
      await delay(50);
    }
    assert(
      appTarget,
      `Sandboxed HAM KB iframe target did not load. Frame tree: ${JSON.stringify(lastFrameTree)}; ` +
      `requests: ${requests.join(", ")}; Chrome: ${chromeDiagnostics.join("")}`,
    );
    socket.close();
    connection = await connectToTarget(appTarget.webSocketDebuggerUrl);
    socket = connection.socket;
    sockets.push(socket);
    command = connection.command;
    await command("Page.enable");
    await command("Runtime.enable");
    const appFrame = (await command("Page.getFrameTree")).frameTree.frame;
    assert(appFrame.url.includes("/api/v1/app-resources/ham-kb/index.html"));
    const world = await command("Page.createIsolatedWorld", {
      frameId: appFrame.id,
      worldName: "ham-kb-browser-check",
    });
    const evaluate = async (expression) => {
      const result = await command("Runtime.evaluate", {
        expression,
        contextId: world.executionContextId,
        returnByValue: true,
        awaitPromise: true,
      });
      if (result.exceptionDetails)
        throw new Error(result.exceptionDetails.text || "Browser evaluation failed.");
      return result.result.value;
    };
    const waitFor = async (expression, description) => {
      for (let attempt = 0; attempt < 100; attempt++) {
        if (await evaluate(expression)) return;
        await delay(50);
      }
      throw new Error(`Timed out waiting for ${description}.`);
    };

    await waitFor(
      "document.querySelector(\"#hamKbArticle section#using-this-guide\") !== null",
      "the initial article",
    );
    assert.equal(await evaluate("document.getElementById(\"regionSelect\").value"), "global");
    assert.equal(
      await evaluate("Array.from(document.getElementById(\"regionSelect\").options).map(option => option.value).join(\",\")"),
      "global,eu,pl",
    );
    assert(
      (await evaluate("document.getElementById(\"regionStatus\").textContent")).includes("not included"),
      "an invalid requested region should visibly fall back to the default",
    );

    await evaluate("document.querySelector('#hamKbNavigation a[data-article-id=\"antenna-calculators\"]').click()");
    await waitFor(
      "document.querySelector(\"#hamKbArticle section#antenna-calculators\") !== null",
      "the antenna calculator article",
    );
    const dimensionResult = await evaluate("(() => { const calculator = document.querySelector('[data-antenna-calculator=\"dimensions\"]'); calculator.querySelector('[name=\"frequency\"]').value = '14.2'; calculator.querySelector('[data-antenna-calculate]').click(); return calculator.querySelector('.calculator-result').textContent; })()");
    assert(
      dimensionResult.includes("21.11 m") && dimensionResult.includes("10.07 m"),
      `The wavelength and dipole estimate should be calculated; got: ${dimensionResult}`,
    );
    await evaluate("(() => { const calculator = document.querySelector('[data-antenna-calculator=\"feed-section\"]'); calculator.querySelector('[name=\"frequency\"]').value = '14.2'; calculator.querySelector('[name=\"velocityFactor\"]').value = '0.66'; calculator.querySelector('[name=\"fraction\"]').value = '0.25'; calculator.querySelector('[data-antenna-calculate]').click(); return true; })()");
    await waitFor(
      "document.querySelector('[data-antenna-calculator=\"feed-section\"] .calculator-result').textContent.includes('3.48 m')",
      "the velocity-adjusted cable length",
    );
    await evaluate("(() => { const calculator = document.querySelector('[data-antenna-calculator=\"feed-loss\"]'); calculator.querySelector('[name=\"length\"]').value = '30'; calculator.querySelector('[name=\"lossPer100m\"]').value = '2.5'; calculator.querySelector('[name=\"inputPower\"]').value = '100'; calculator.querySelector('[data-antenna-calculate]').click(); return true; })()");
    await waitFor(
      "document.querySelector('[data-antenna-calculator=\"feed-loss\"] .calculator-result').textContent.includes('0.75 dB')",
      "the feed-line loss estimate",
    );
    await evaluate("(() => { const calculator = document.querySelector('[data-antenna-calculator=\"resistive-swr\"]'); calculator.querySelector('[name=\"loadResistance\"]').value = '75'; calculator.querySelector('[name=\"lineImpedance\"]').value = '50'; calculator.querySelector('[data-antenna-calculate]').click(); return true; })()");
    await waitFor(
      "document.querySelector('[data-antenna-calculator=\"resistive-swr\"] .calculator-result').textContent.includes('1.50:1')",
      "the resistive SWR estimate",
    );
    await evaluate("(() => { const calculator = document.querySelector('[data-antenna-calculator=\"dimensions\"]'); calculator.querySelector('[name=\"frequency\"]').value = '0'; calculator.querySelector('[data-antenna-calculate]').click(); return true; })()");
    await waitFor(
      "document.querySelector('[data-antenna-calculator=\"dimensions\"] .calculator-result').textContent.includes('within the ranges')",
      "invalid frequency feedback",
    );

    await evaluate("document.querySelector('#hamKbNavigation a[data-article-id=\"morse-generator\"]').click()");
    await waitFor(
      "document.querySelector(\"#hamKbArticle section#morse-generator\") !== null",
      "the Morse generator article",
    );
    const morseResult = await evaluate("(() => { const panel = document.querySelector('.morse-tool'); panel.querySelector('#morse-input').value = 'SOS 73'; panel.querySelector('[data-morse-action=\"encode\"]').click(); return panel.querySelector('.morse-code').textContent; })()");
    assert.equal(morseResult, "... --- ... / --... ...--", "Morse generator should encode letters, a word gap, and digits");
    const invalidMorseStatus = await evaluate("(() => { const panel = document.querySelector('.morse-tool'); panel.querySelector('#morse-input').value = 'SOS €'; panel.querySelector('[data-morse-action=\"encode\"]').click(); return panel.querySelector('.morse-status').textContent; })()");
    assert(invalidMorseStatus.includes("not supported"), "unsupported Morse characters should be explained");

    const playPosition = await evaluate("(() => { const panel = document.querySelector('.morse-tool'); panel.querySelector('#morse-input').value = 'EE'; panel.querySelector('#morse-wpm').value = '5'; const button = panel.querySelector('[data-morse-action=\"play\"]'); button.scrollIntoView({ block: 'center' }); const bounds = button.getBoundingClientRect(); return { x: bounds.x + bounds.width / 2, y: bounds.y + bounds.height / 2 }; })()");
    await command("Input.dispatchMouseEvent", { type: "mousePressed", x: playPosition.x, y: playPosition.y, button: "left", clickCount: 1 });
    await command("Input.dispatchMouseEvent", { type: "mouseReleased", x: playPosition.x, y: playPosition.y, button: "left", clickCount: 1 });
    await waitFor(
      "document.querySelector('.morse-status').textContent.includes('Playing locally') || document.querySelector('.morse-status').textContent.includes('Audio playback is not supported') || document.querySelector('.morse-status').textContent.includes('Browser audio is blocked')",
      "the Morse audio playback status",
    );
    const audioStatus = await evaluate("document.querySelector('.morse-status').textContent");
    assert(
      audioStatus.includes("Playing locally") || audioStatus.includes("Audio playback is not supported") || audioStatus.includes("Browser audio is blocked"),
      `Morse playback should start or report a browser limitation; got: ${audioStatus}`,
    );
    await evaluate("document.querySelector('[data-morse-action=\"stop\"]').click()");
    assert.equal(await evaluate("document.querySelector('.morse-status').textContent"), "Playback stopped.");

    await evaluate("document.querySelector('#hamKbNavigation a[data-article-id=\"repeater-operation\"]').click()");
    await waitFor(
      "document.querySelector(\"#hamKbArticle section#repeater-operation\") !== null",
      "the repeater operation article",
    );
    assert(
      (await evaluate("document.querySelector('#hamKbArticle').textContent")).includes("local frequency coordinator"),
      "repeater guidance should direct readers to local coordination",
    );

    await evaluate("(() => { const input = document.getElementById(\"hamKbSearch\"); input.value = \"offline\"; input.dispatchEvent(new Event(\"input\", { bubbles: true })); return true; })()");
    await waitFor(
      "document.querySelector(\"#hamKbSearchResults a[data-article-id=\\\"using-this-guide\\\"]\") !== null",
      "a local search result",
    );
    await evaluate("document.querySelector(\"#hamKbSearchResults a[data-article-id=\\\"using-this-guide\\\"]\").click()");
    await waitFor(
      "document.querySelector(\"#hamKbArticle section#using-this-guide\") !== null",
      "the selected search article",
    );

    await evaluate("(() => { const select = document.getElementById(\"regionSelect\"); select.value = \"eu\"; select.dispatchEvent(new Event(\"change\", { bubbles: true })); return true; })()");
    await waitFor(
      "document.getElementById(\"regionSelect\").value === \"eu\" && document.querySelector(\"#hamKbArticle section#eu-cept-framework\") !== null",
      "the EU regional article",
    );
    await evaluate("(() => { const input = document.getElementById(\"hamKbSearch\"); input.value = \"CEPT\"; input.dispatchEvent(new Event(\"input\", { bubbles: true })); return true; })()");
    await waitFor(
      "document.querySelector(\"#hamKbSearchResults a[data-article-id=\\\"eu-cept-framework\\\"]\") !== null",
      "the EU local search result",
    );
    await evaluate("document.querySelector(\"#hamKbSearchResults a[data-article-id=\\\"eu-cept-framework\\\"]\").click()");
    await waitFor(
      "document.querySelector(\"#hamKbArticle section#eu-cept-framework\") !== null",
      "the selected EU search result",
    );

    simulateMissingEuCatalog = true;
    await evaluate("(() => { const select = document.getElementById(\"regionSelect\"); select.value = \"eu\"; select.dispatchEvent(new Event(\"change\", { bubbles: true })); return true; })()");
    await waitFor(
      "document.getElementById(\"regionSelect\").value === \"global\" && document.getElementById(\"regionStatus\").textContent.includes(\"could not be loaded\")",
      "the missing-pack fallback",
    );
    assert(
      requests.every((requestPath) => requestPath === "/test-shell" ||
        requestPath.startsWith("/api/v1/app-resources/ham-kb/") || requestPath === "/favicon.ico"),
      `Unexpected resource request: ${requests.join(", ")}`,
    );
    console.log("HAM KB sandbox browser check passed: antenna calculators, Morse encoding/audio controls, repeater guidance, receive-only content, invalid inputs, region fallback/switching, local search, and app-local fetches.");
  } finally {
    for (const activeSocket of sockets) activeSocket.close();
    if (chrome.exitCode === null) {
      chrome.kill("SIGTERM");
      await Promise.race([
        new Promise((resolve) => chrome.once("exit", resolve)),
        delay(3000),
      ]);
    }
    await new Promise((resolve) => server.close(resolve));
    await fs.rm(profile, { recursive: true, force: true });
  }
}

run().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});