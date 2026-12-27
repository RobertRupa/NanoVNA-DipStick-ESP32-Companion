(() => {
  "use strict";

  const CATALOG_PATH = "topics/catalog.json";
  const LAYOUT_PATH = "theme/layout.html";
  const SECTION_PATH = /^topics\/[a-z0-9-]+\/sections\/[a-z0-9-]+\.html$/;
  const SECTION_ID = /^[a-z0-9-]{1,80}$/;
  const APP_BASE = new URL("./", document.baseURI);
  const fragmentCache = new Map();
  let catalog;
  let sectionById;
  let articleContainer;
  let navigation;
  let searchInput;
  let searchResults;
  let routeGeneration = 0;
  let searchGeneration = 0;
  let searchIndexPromise;

  async function fetchText(path, accept) {
    if (typeof path !== "string" || path.startsWith("/") ||
        path.split("/").some((part) => !part || part === "." || part === ".."))
      throw new Error("Electrical KB can load local files only.");
    const url = new URL(path, APP_BASE);
    if (url.origin !== APP_BASE.origin || !url.pathname.startsWith(APP_BASE.pathname))
      throw new Error("Electrical KB can load local files only.");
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

  function validateCatalog(data) {
    if (!data || !Array.isArray(data.topics) || data.topics.length === 0)
      throw new Error("The topic catalog is empty or invalid.");

    const ids = new Set();
    const sections = [];
    for (const topic of data.topics) {
      if (!topic || typeof topic.title !== "string" || !Array.isArray(topic.sections))
        throw new Error("The topic catalog contains an invalid topic.");
      for (const section of topic.sections) {
        if (!section || !SECTION_ID.test(section.id || "") ||
            typeof section.title !== "string" || !SECTION_PATH.test(section.path || "") ||
            ids.has(section.id))
          throw new Error("The topic catalog contains an invalid or duplicate article.");
        ids.add(section.id);
        sections.push({ ...section, topicTitle: topic.title });
      }
    }
    if (sections.length === 0) throw new Error("The topic catalog has no articles.");
    sectionById = new Map(sections.map((section) => [section.id, section]));
    return data;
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
        link.textContent = section.title;
        if (section.id === activeId) link.setAttribute("aria-current", "page");
        item.append(link);
        sectionList.append(item);
      }
      topicItem.append(sectionList);
      navigation.append(topicItem);
    }
  }

  async function loadSection(section) {
    if (!SECTION_PATH.test(section.path))
      throw new Error("Invalid article path.");
    if (!fragmentCache.has(section.id)) {
      const request = fetchText(section.path, "text/html").catch((error) => {
        fragmentCache.delete(section.id);
        throw error;
      });
      fragmentCache.set(section.id, request);
    }
    return fragmentCache.get(section.id);
  }

  async function openSection(id) {
    const section = sectionById.get(id) || sectionById.values().next().value;
    if (!section) return;
    const generation = ++routeGeneration;
    renderNavigation(section.id);
    articleContainer.textContent = "Loading article…";
    articleContainer.className = "loading-message";
    try {
      const html = await loadSection(section);
      if (generation !== routeGeneration) return;
      articleContainer.className = "article-content";
      articleContainer.innerHTML = html;
      if (window.ElectricalTools) window.ElectricalTools.mount(articleContainer);
      articleContainer.focus({ preventScroll: true });
    } catch (error) {
      if (generation !== routeGeneration) return;
      showError(articleContainer, `This article could not be loaded: ${error.message}`);
    }
  }

  async function buildSearchIndex() {
    if (searchIndexPromise) return searchIndexPromise;
    const sections = [];
    for (const topic of catalog.topics) {
      for (const section of topic.sections) {
        sections.push({ ...section, topicTitle: topic.title });
      }
    }
    searchIndexPromise = Promise.all(sections.map(async (section) => {
      try {
        const html = await loadSection(section);
        const parsed = new DOMParser().parseFromString(html, "text/html");
        return { ...section, text: parsed.body.textContent.toLocaleLowerCase() };
      } catch (_) {
        return { ...section, text: "" };
      }
    }));
    return searchIndexPromise;
  }

  function getHashId() {
    try {
      return decodeURIComponent(window.location.hash.slice(1));
    } catch (_) {
      return "";
    }
  }

  function renderSearchResults(matches, query) {
    searchResults.replaceChildren();
    if (matches.length === 0) {
      const message = document.createElement("p");
      message.className = "muted";
      message.textContent = `No local articles found for “${query}”.`;
      searchResults.append(message);
      return;
    }
    const list = document.createElement("ul");
    for (const section of matches.slice(0, 12)) {
      const item = document.createElement("li");
      const link = document.createElement("a");
      link.href = `#${encodeURIComponent(section.id)}`;
      link.textContent = `${section.title} — ${section.topicTitle}`;
      item.append(link);
      list.append(item);
    }
    searchResults.append(list);
  }

  async function searchArticles() {
    const query = searchInput.value.trim().toLocaleLowerCase();
    const generation = ++searchGeneration;
    searchResults.replaceChildren();
    if (!query) return;

    const terms = query.split(/\s+/).filter(Boolean);
    const index = await buildSearchIndex();
    if (generation !== searchGeneration) return;
    const matches = index.map((section) => {
      const title = `${section.title} ${section.topicTitle}`.toLocaleLowerCase();
      const haystack = `${title} ${section.text}`;
      const score = terms.reduce((sum, term) => sum +
        (title.includes(term) ? 3 : section.text.includes(term) ? 1 : 0), 0);
      return { ...section, score, complete: terms.every((term) => haystack.includes(term)) };
    }).filter((section) => section.complete)
      .sort((left, right) => right.score - left.score || left.title.localeCompare(right.title));
    renderSearchResults(matches, query);
  }

  async function start() {
    const shell = document.getElementById("electrical-kb-shell");
    try {
      const layout = await fetchText(LAYOUT_PATH, "text/html");
      shell.innerHTML = layout;
      articleContainer = document.getElementById("kbArticle");
      navigation = document.getElementById("kbNavigation");
      searchInput = document.getElementById("kbSearch");
      searchResults = document.getElementById("kbSearchResults");

      const rawCatalog = await fetchText(CATALOG_PATH, "application/json");
      catalog = validateCatalog(JSON.parse(rawCatalog));
      window.addEventListener("hashchange", () => openSection(getHashId()));
      searchInput.addEventListener("input", searchArticles);
      await openSection(getHashId());
    } catch (error) {
      showError(shell, `Electrical KB could not be opened: ${error.message}`);
    }
  }

  start();
})();