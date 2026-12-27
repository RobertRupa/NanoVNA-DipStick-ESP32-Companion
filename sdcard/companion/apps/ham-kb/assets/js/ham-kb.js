(() => {
  "use strict";

  const APP_BASE = new URL("./", document.baseURI);
  const REGION_INDEX_PATH = "regions/index.json";
  const REGION_ID = /^[a-z0-9-]{1,24}$/;
  const ARTICLE_ID = /^[a-z0-9-]{1,80}$/;
  const ARTICLE_PATH = /^regions\/[a-z0-9-]{1,24}\/topics\/[a-z0-9-]+\/sections\/[a-z0-9-]+\.html$/;
  const MORSE_CODE = Object.freeze({
    A: ".-", B: "-...", C: "-.-.", D: "-..", E: ".", F: "..-.", G: "--.", H: "....",
    I: "..", J: ".---", K: "-.-", L: ".-..", M: "--", N: "-.", O: "---", P: ".--.",
    Q: "--.-", R: ".-.", S: "...", T: "-", U: "..-", V: "...-", W: ".--", X: "-..-",
    Y: "-.--", Z: "--..", 0: "-----", 1: ".----", 2: "..---", 3: "...--", 4: "....-",
    5: ".....", 6: "-....", 7: "--...", 8: "---..", 9: "----.", ".": ".-.-.-", ",": "--..--",
    "?": "..--..", "'": ".----.", "!": "-.-.--", "/": "-..-.", "(": "-.--.", ")": "-.--.-",
    "&": ".-...", ":": "---...", ";": "-.-.-.", "=": "-...-", "+": ".-.-.", "-": "-....-",
    _: "..--.-", '"': ".-..-.", $: "...-..-", "@": ".--.-.",
  });
  const fragmentCache = new Map();
  let morseAudioContext;
  let morsePlaybackGeneration = 0;
  let regionIndex;
  let currentRegion;
  let catalog;
  let sectionById;
  let articleContainer;
  let navigation;
  let searchInput;
  let searchResults;
  let regionSelect;
  let regionStatus;
  let searchGeneration = 0;
  let routeGeneration = 0;
  let regionGeneration = 0;

  async function fetchText(path, accept) {
    if (typeof path !== "string" || path.startsWith("/") ||
        path.split("/").some((part) => !part || part === "." || part === ".."))
      throw new Error("HAM KB can load local files only.");
    const url = new URL(path, APP_BASE);
    if (url.origin !== APP_BASE.origin || !url.pathname.startsWith(APP_BASE.pathname))
      throw new Error("HAM KB can load local files only.");
    const response = await fetch(url.href, { headers: { Accept: accept } });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return response.text();
  }

  function showError(container, message) {
    const error = document.createElement("p");
    error.className = "error-message";
    error.setAttribute("role", "alert");
    error.textContent = message;
    container.replaceChildren(error);
  }

  function validateRegionIndex(data) {
    if (!data || !Array.isArray(data.regions) || data.regions.length === 0 ||
        typeof data.defaultRegion !== "string")
      throw new Error("The local region index is empty or invalid.");
    const ids = new Set();
    for (const region of data.regions) {
      if (!region || !REGION_ID.test(region.id || "") || ids.has(region.id) ||
          typeof region.title !== "string" || !region.title.trim() ||
          region.catalog !== `regions/${region.id}/topics/catalog.json`)
        throw new Error("The local region index contains an invalid region.");
      ids.add(region.id);
    }
    if (!ids.has(data.defaultRegion))
      throw new Error("The default region is not available in the local region index.");
    return data;
  }

  function validateCatalog(data, regionId) {
    if (!data || !Array.isArray(data.topics) || data.topics.length === 0)
      throw new Error("The regional topic catalog is empty or invalid.");
    const ids = new Set();
    const sections = [];
    for (const topic of data.topics) {
      if (!topic || !REGION_ID.test(topic.id || "") || typeof topic.title !== "string" ||
          !topic.title.trim() || !Array.isArray(topic.sections) || topic.sections.length === 0)
        throw new Error("The regional topic catalog contains an invalid topic.");
      for (const section of topic.sections) {
        if (!section || !ARTICLE_ID.test(section.id || "") || ids.has(section.id) ||
            typeof section.title !== "string" || !section.title.trim() ||
            !ARTICLE_PATH.test(section.path || "") || !section.path.startsWith(`regions/${regionId}/`))
          throw new Error("The regional catalog contains an invalid or duplicate article.");
        ids.add(section.id);
        sections.push({ ...section, topicTitle: topic.title });
      }
    }
    if (sections.length === 0) throw new Error("The regional catalog has no articles.");
    return {
      catalog: data,
      sectionById: new Map(sections.map((section) => [section.id, section])),
    };
  }

  function renderNavigation(activeId) {
    navigation.replaceChildren();
    for (const topic of catalog.topics) {
      const topicItem = document.createElement("li");
      const topicTitle = document.createElement("strong");
      topicTitle.textContent = topic.title;
      topicItem.append(topicTitle);
      const sectionList = document.createElement("ul");
      for (const section of topic.sections) {
        const item = document.createElement("li");
        const link = document.createElement("a");
        link.href = `#${encodeURIComponent(section.id)}`;
        link.dataset.articleId = section.id;
        link.textContent = section.title;
        if (section.id === activeId) link.setAttribute("aria-current", "page");
        item.append(link);
        sectionList.append(item);
      }
      topicItem.append(sectionList);
      navigation.append(topicItem);
    }
  }

  function getArticleHtml(section) {
    if (!ARTICLE_PATH.test(section.path) || !section.path.startsWith(`regions/${currentRegion.id}/`))
      return Promise.reject(new Error("Invalid article path."));
    if (!fragmentCache.has(section.path)) {
      const request = fetchText(section.path, "text/html").catch((error) => {
        fragmentCache.delete(section.path);
        throw error;
      });
      fragmentCache.set(section.path, request);
    }
    return fragmentCache.get(section.path);
  }

  async function openArticle(section) {
    stopMorseAudio();
    const generation = ++routeGeneration;
    renderNavigation(section.id);
    articleContainer.className = "loading-message";
    articleContainer.textContent = "Loading article…";
    try {
      const html = await getArticleHtml(section);
      if (generation !== routeGeneration) return;
      const template = document.createElement("template");
      template.innerHTML = html;
      if (template.content.children.length !== 1 || template.content.children[0].tagName !== "SECTION")
        throw new Error("Invalid article fragment format.");
      articleContainer.className = "article-content";
      articleContainer.replaceChildren(template.content);
      document.title = `${section.title} — HAM KB`;
    } catch (error) {
      if (generation !== routeGeneration) return;
      console.error("HAM KB article could not be loaded:", error);
      showError(articleContainer, "The article could not be loaded. Check the SD app files and try again.");
    }
  }

  function renderSearchResults(matches) {
    searchResults.replaceChildren();
    if (matches.length === 0) {
      searchResults.textContent = "No matching articles in this region.";
      return;
    }
    const list = document.createElement("ul");
    for (const section of matches) {
      const item = document.createElement("li");
      const link = document.createElement("a");
      link.href = `#${encodeURIComponent(section.id)}`;
      link.dataset.articleId = section.id;
      link.textContent = `${section.title} — ${section.topicTitle}`;
      item.append(link);
      list.append(item);
    }
    searchResults.append(list);
  }

  async function searchArticles(query, generation) {
    const articles = catalog.topics.flatMap((topic) =>
      topic.sections.map((section) => ({ ...section, topicTitle: topic.title })));
    const documents = await Promise.all(articles.map(async (section) => {
      const html = await getArticleHtml(section);
      const parsed = new DOMParser().parseFromString(html, "text/html");
      return { section, text: `${section.title} ${section.topicTitle} ${parsed.body.textContent}`.toLocaleLowerCase("en") };
    }));
    if (generation !== searchGeneration) return;
    renderSearchResults(documents.filter((item) => item.text.includes(query)).slice(0, 30).map((item) => item.section));
  }

  function calculatorValue(calculator, name) {
    const input = calculator.querySelector(`[name="${name}"]`);
    if (!input || !input.value.trim()) throw new Error("Enter a value for every field.");
    const value = Number(input.value);
    if (!Number.isFinite(value) ||
        (input.min !== "" && value < Number(input.min)) ||
        (input.max !== "" && value > Number(input.max)))
      throw new Error("Enter values within the ranges shown here.");
    return value;
  }

  function formatLength(metres) {
    return `${metres.toFixed(2)} m (${(metres * 3.28084).toFixed(2)} ft)`;
  }

  function calculateAntennaForm(event) {
    const button = event.target.closest("[data-antenna-calculate]");
    const calculator = button && button.closest("[data-antenna-calculator]");
    if (!calculator) return;
    const output = calculator.querySelector(".calculator-result");
    if (!output) return;
    output.classList.remove("error-message");
    try {
      let result;
      switch (calculator.dataset.antennaCalculator) {
        case "dimensions": {
          const frequency = calculatorValue(calculator, "frequency");
          const wavelength = 299.792458 / frequency;
          const dipole = 143 / frequency;
          result = `Free-space wavelength: ${formatLength(wavelength)}. Half-wave dipole starting estimate: ${formatLength(dipole)} total, about ${formatLength(dipole / 2)} per arm. Quarter-wave wire starting estimate: ${formatLength(71.5 / frequency)}.`;
          break;
        }
        case "feed-section": {
          const frequency = calculatorValue(calculator, "frequency");
          const velocityFactor = calculatorValue(calculator, "velocityFactor");
          const fraction = calculatorValue(calculator, "fraction");
          result = `Cable section: ${formatLength((299.792458 / frequency) * velocityFactor * fraction)}.`;
          break;
        }
        case "feed-loss": {
          const length = calculatorValue(calculator, "length");
          const lossPer100m = calculatorValue(calculator, "lossPer100m");
          const inputPower = calculatorValue(calculator, "inputPower");
          const lossDb = lossPer100m * length / 100;
          const outputPower = inputPower * (10 ** (-lossDb / 10));
          result = `Estimated matched-line loss: ${lossDb.toFixed(2)} dB; estimated power at cable end: ${outputPower.toFixed(2)} W.`;
          break;
        }
        case "resistive-swr": {
          const loadResistance = calculatorValue(calculator, "loadResistance");
          const lineImpedance = calculatorValue(calculator, "lineImpedance");
          const swr = Math.max(loadResistance / lineImpedance, lineImpedance / loadResistance);
          result = `Resistive-load SWR: ${swr.toFixed(2)}:1.`;
          break;
        }
        default:
          throw new Error("This calculator is not available.");
      }
      output.textContent = result;
    } catch (error) {
      output.textContent = error.message;
      output.classList.add("error-message");
    }
  }

  function encodeMorseText(text) {
    if (!text.trim()) throw new Error("Enter text to encode.");
    if (text.length > 120) throw new Error("Text is limited to 120 characters.");
    const words = text.trim().toUpperCase().split(/\s+/).map((word) =>
      Array.from(word, (character) => {
        if (!Object.prototype.hasOwnProperty.call(MORSE_CODE, character))
          throw new Error(`Character “${character}” is not supported. Use A–Z, 0–9, spaces, or listed punctuation.`);
        return MORSE_CODE[character];
      }));
    return { words, display: words.map((word) => word.join(" ")).join(" / ") };
  }

  function morseTimingEvents(words, ditSeconds) {
    const events = [];
    words.forEach((word, wordIndex) => {
      word.forEach((pattern, characterIndex) => {
        Array.from(pattern).forEach((mark, markIndex, marks) => {
          events.push({ tone: true, duration: ditSeconds * (mark === "-" ? 3 : 1) });
          if (markIndex < marks.length - 1) events.push({ tone: false, duration: ditSeconds });
        });
        if (characterIndex < word.length - 1) events.push({ tone: false, duration: ditSeconds * 3 });
      });
      if (wordIndex < words.length - 1) events.push({ tone: false, duration: ditSeconds * 7 });
    });
    return events;
  }

  function stopMorseAudio() {
    morsePlaybackGeneration++;
    const context = morseAudioContext;
    morseAudioContext = null;
    if (context && context.state !== "closed") context.close().catch(() => {});
  }

  async function playMorseAudio(panel, words, wordsPerMinute, toneFrequency) {
    stopMorseAudio();
    const generation = morsePlaybackGeneration;
    const AudioContextType = window.AudioContext || window.webkitAudioContext;
    if (!AudioContextType) throw new Error("Audio playback is not supported by this browser.");
    const context = new AudioContextType();
    morseAudioContext = context;
    const status = panel.querySelector(".morse-status");
    try {
      status.textContent = "Starting local audio…";
      await context.resume();
      if (generation !== morsePlaybackGeneration) {
        if (context.state !== "closed") await context.close();
        return;
      }
      if (context.state !== "running") throw new Error("Browser audio is blocked; use Play from an interaction-enabled page.");
      const oscillator = context.createOscillator();
      const gain = context.createGain();
      oscillator.type = "sine";
      oscillator.frequency.setValueAtTime(toneFrequency, context.currentTime);
      gain.gain.setValueAtTime(0, context.currentTime);
      oscillator.connect(gain);
      gain.connect(context.destination);
      let cursor = context.currentTime + 0.03;
      const events = morseTimingEvents(words, 1.2 / wordsPerMinute);
      for (const timing of events) {
        if (timing.tone) {
          gain.gain.setValueAtTime(0.12, cursor);
          gain.gain.setValueAtTime(0, cursor + timing.duration);
        }
        cursor += timing.duration;
      }
      oscillator.onended = () => {
        if (generation !== morsePlaybackGeneration) return;
        if (morseAudioContext === context) morseAudioContext = null;
        context.close().catch(() => {});
        status.textContent = "Playback complete.";
      };
      oscillator.start(context.currentTime);
      oscillator.stop(cursor + 0.02);
      status.textContent = `Playing locally at ${wordsPerMinute} WPM. No radio signal is transmitted.`;
    } catch (error) {
      if (generation !== morsePlaybackGeneration) return;
      if (morseAudioContext === context) morseAudioContext = null;
      if (context.state !== "closed") context.close().catch(() => {});
      throw new Error(error.message || "Local audio could not start.");
    }
  }

  async function handleMorseAction(event) {
    const button = event.target.closest("[data-morse-action]");
    const panel = button && button.closest(".morse-tool");
    if (!panel) return;
    const status = panel.querySelector(".morse-status");
    if (button.dataset.morseAction === "stop") {
      stopMorseAudio();
      status.textContent = "Playback stopped.";
      return;
    }
    try {
      const encoded = encodeMorseText(panel.querySelector("#morse-input").value);
      panel.querySelector(".morse-code").textContent = encoded.display;
      if (button.dataset.morseAction === "encode") {
        status.textContent = "Encoded locally. Press Play tones to hear the timing.";
        return;
      }
      if (button.dataset.morseAction !== "play") return;
      const wordsPerMinute = calculatorValue(panel, "wpm");
      const toneFrequency = calculatorValue(panel, "toneFrequency");
      await playMorseAudio(panel, encoded.words, wordsPerMinute, toneFrequency);
    } catch (error) {
      status.textContent = error.message;
    }
  }

  async function loadRegion(region, statusMessage, requestedArticle, generation) {
    const requestGeneration = generation === undefined ? ++regionGeneration : generation;
    let activeRegion = region;
    let activeCatalog;
    try {
      activeCatalog = validateCatalog(JSON.parse(await fetchText(region.catalog, "application/json")), region.id);
    } catch (error) {
      if (requestGeneration !== regionGeneration) return false;
      const fallback = regionIndex.regions.find((item) => item.id === regionIndex.defaultRegion);
      if (region.id === fallback.id) throw error;
      activeRegion = fallback;
      activeCatalog = validateCatalog(JSON.parse(await fetchText(fallback.catalog, "application/json")), fallback.id);
      statusMessage = `The ${region.title} pack could not be loaded. Showing ${fallback.title} instead.`;
    }
    if (requestGeneration !== regionGeneration) return false;
    currentRegion = activeRegion;
    catalog = activeCatalog.catalog;
    sectionById = activeCatalog.sectionById;
    regionSelect.value = activeRegion.id;
    regionStatus.textContent = statusMessage || "";
    searchInput.value = "";
    searchResults.replaceChildren();
    searchGeneration++;
    renderNavigation("");
    const requested = requestedArticle && sectionById.get(requestedArticle);
    const first = requested || catalog.topics[0].sections[0];
    await openArticle(first);
    return true;
  }

  function requestedRegion() {
    const regionId = new URL(window.location.href).searchParams.get("region");
    if (!regionId) return { region: regionIndex.regions.find((item) => item.id === regionIndex.defaultRegion), message: "" };
    const match = regionIndex.regions.find((item) => item.id === regionId);
    if (match) return { region: match, message: "" };
    const fallback = regionIndex.regions.find((item) => item.id === regionIndex.defaultRegion);
    return { region: fallback, message: `Region “${regionId}” is not included in this app. Showing ${fallback.title}.` };
  }

  async function initialize() {
    const shell = document.getElementById("ham-kb-shell");
    try {
      const [layout, indexText] = await Promise.all([
        fetchText("theme/layout.html", "text/html"),
        fetchText(REGION_INDEX_PATH, "application/json"),
      ]);
      shell.innerHTML = layout;
      articleContainer = document.getElementById("hamKbArticle");
      articleContainer.addEventListener("click", calculateAntennaForm);
      articleContainer.addEventListener("click", handleMorseAction);
      navigation = document.getElementById("hamKbNavigation");
      searchInput = document.getElementById("hamKbSearch");
      searchResults = document.getElementById("hamKbSearchResults");
      regionSelect = document.getElementById("regionSelect");
      regionStatus = document.getElementById("regionStatus");
      regionIndex = validateRegionIndex(JSON.parse(indexText));
      for (const region of regionIndex.regions) {
        const option = document.createElement("option");
        option.value = region.id;
        option.textContent = region.title;
        regionSelect.append(option);
      }
      const selected = requestedRegion();
      await loadRegion(selected.region, selected.message, decodeURIComponent(window.location.hash.slice(1)));
      regionSelect.addEventListener("change", async () => {
        const next = regionIndex.regions.find((item) => item.id === regionSelect.value);
        if (!next) return;
        const generation = ++regionGeneration;
        regionStatus.textContent = `Loading ${next.title}…`;
        try {
          await loadRegion(next, "", "", generation);
        } catch (error) {
          console.error("HAM KB region could not be loaded:", error);
          if (generation === regionGeneration) {
            regionSelect.value = currentRegion.id;
            regionStatus.textContent = `The ${next.title} pack is unavailable. Showing ${currentRegion.title}.`;
          }
        }
      });
      document.addEventListener("click", (event) => {
        const link = event.target.closest("a[data-article-id]");
        if (!link) return;
        event.preventDefault();
        const section = sectionById.get(link.dataset.articleId);
        if (section) openArticle(section);
      });
      searchInput.addEventListener("input", () => {
        const generation = ++searchGeneration;
        const query = searchInput.value.trim().toLocaleLowerCase("en");
        if (!query) {
          searchResults.replaceChildren();
          return;
        }
        searchArticles(query, generation).catch((error) => {
          if (generation === searchGeneration) showError(searchResults, "Search could not read local articles.");
          console.error("HAM KB local search failed:", error);
        });
      });
    } catch (error) {
      console.error("HAM KB could not be initialized:", error);
      showError(shell, "HAM KB could not load its local index. Check that the SD app package is complete.");
    }
  }

  initialize();
})();