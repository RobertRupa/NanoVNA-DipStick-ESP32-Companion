(() => {
  "use strict";

  const WIKI_ROOT = new URL("../../", document.currentScript.src).href;
  const DEFAULT_SECTION = "dipstick-companion";
  const THEME_VARIABLES = {
    bg: "--page",
    panel: "--panel",
    rule: "--panel-soft",
    text: "--text",
    muted: "--muted",
    accent: "--accent",
    "accent-text": "--accent-strong",
    border: "--border",
    warn: "--warning",
  };
  const shell = document.getElementById("wiki-shell");
  const fragmentCache = new Map();
  let catalog;
  let sectionById;
  let articleContainer;
  let navigation;
  let searchInput;
  let searchResults;
  let searchGeneration = 0;
  let routeGeneration = 0;

  function applySavedTheme() {
    let theme;
    try {
      theme = JSON.parse(localStorage.getItem("dipstick-theme-palette") || "null");
      if (!theme || theme.name !== localStorage.getItem("dipstick-theme") ||
          !/^[A-Z0-9 _-]{1,32}$/.test(theme.name) ||
          !["dark", "light"].includes(theme.scheme) ||
          !theme.colors || typeof theme.colors !== "object") return;
    } catch (_) {
      return;
    }

    const root = document.documentElement;
    for (const [source, target] of Object.entries(THEME_VARIABLES)) {
      const rgb = theme.colors[source];
      if (Array.isArray(rgb) && rgb.length === 3 &&
          rgb.every((component) => Number.isInteger(component) && component >= 0 && component <= 255))
        root.style.setProperty(target, `rgb(${rgb.join(", ")})`);
    }
    const warning = theme.colors.warn;
    if (Array.isArray(warning) && warning.length === 3 &&
        warning.every((component) => Number.isInteger(component) && component >= 0 && component <= 255))
      root.style.setProperty("--danger", `rgb(${warning.join(", ")})`);
    const linkColor = theme.colors["accent-text"] || theme.colors.accent;
    if (Array.isArray(linkColor) && linkColor.length === 3 &&
        linkColor.every((component) => Number.isInteger(component) && component >= 0 && component <= 255))
      root.style.setProperty("--link", `rgb(${linkColor.join(", ")})`);
    root.style.colorScheme = theme.scheme;
  }

  applySavedTheme();
  window.addEventListener("storage", (event) => {
    if (event.key === "dipstick-theme" || event.key === "dipstick-theme-palette")
      applySavedTheme();
  });

  function showError(container, message) {
    const error = document.createElement("p");
    error.className = "error-message";
    error.setAttribute("role", "alert");
    error.textContent = message;
    container.replaceChildren(error);
  }

  async function fetchText(path) {
    const response = await fetch(path, { headers: { Accept: "text/html, application/json" } });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return response.text();
  }

  function safeSectionPath(path) {
    return typeof path === "string" &&
      /^topics\/[a-z0-9-]+\/sections\/[a-z0-9-]+\.html$/.test(path);
  }

  function getSectionHtml(section) {
    if (!safeSectionPath(section.path))
      return Promise.reject(new Error("Invalid article path."));

    if (!fragmentCache.has(section.id)) {
      const request = fetchText(`${WIKI_ROOT}${section.path}`).catch((error) => {
        fragmentCache.delete(section.id);
        throw error;
      });
      fragmentCache.set(section.id, request);
    }
    return fragmentCache.get(section.id);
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

  function findFragmentTarget(html, id) {
    const template = document.createElement("template");
    template.innerHTML = html;
    return Array.from(template.content.querySelectorAll("[id]")).some((element) => element.id === id);
  }

  async function findSectionForHash(hash) {
    if (sectionById.has(hash)) return sectionById.get(hash);

    const sections = catalog.topics.flatMap((topic) => topic.sections);
    const fragments = await Promise.all(sections.map(async (section) => ({
      section,
      html: await getSectionHtml(section),
    })));
    const match = fragments.find((fragment) => findFragmentTarget(fragment.html, hash));
    return match ? match.section : null;
  }

  function updateNavigation(activeId) {
    for (const link of navigation.querySelectorAll("a")) {
      if (decodeURIComponent(link.hash.slice(1)) === activeId)
        link.setAttribute("aria-current", "page");
      else
        link.removeAttribute("aria-current");
    }
  }

  async function showSection(section, targetId, generation) {
    articleContainer.replaceChildren();
    const loading = document.createElement("p");
    loading.className = "loading-message";
    loading.setAttribute("role", "status");
    loading.textContent = "Loading article…";
    articleContainer.append(loading);

    try {
      const html = await getSectionHtml(section);
      if (generation !== routeGeneration) return;
      const template = document.createElement("template");
      template.innerHTML = html;
      const fragment = template.content;
      if (fragment.children.length !== 1 || fragment.children[0].tagName !== "SECTION")
        throw new Error("Invalid article fragment format.");

      articleContainer.replaceChildren(fragment);
      document.title = `${section.title} — RF Wiki`;
      updateNavigation(section.id);
      if (targetId) {
        requestAnimationFrame(() => {
          const target = Array.from(articleContainer.querySelectorAll("[id]")).find((element) => element.id === targetId);
          if (target) target.scrollIntoView({ block: "start" });
          else articleContainer.scrollIntoView({ block: "start" });
        });
      } else {
        articleContainer.scrollIntoView({ block: "start" });
      }
    } catch (error) {
      if (generation !== routeGeneration) return;
      console.error("Wiki article could not be loaded:", error);
      document.title = "Wiki error — NanoVNA DipStick Companion";
      showError(articleContainer, "The article could not be loaded. Check the device connection and try again.");
    }
  }

  async function routeFromHash() {
    const generation = ++routeGeneration;
    try {
      const hash = decodeURIComponent(window.location.hash.slice(1));
      const targetId = hash || DEFAULT_SECTION;
      const section = await findSectionForHash(targetId);
      if (generation !== routeGeneration) return;
      if (!section) {
        showError(articleContainer, "The requested article or link was not found.");
        return;
      }
      await showSection(section, hash && hash !== section.id ? hash : "", generation);
    } catch (error) {
      if (generation !== routeGeneration) return;
      console.error("Wiki route could not be resolved:", error);
      showError(articleContainer, "The wiki articles could not be read. Please try again shortly.");
    }
  }

  function normalize(text) {
    return text.normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLocaleLowerCase("en");
  }

  async function updateSearch() {
    const generation = ++searchGeneration;
    const query = normalize(searchInput.value.trim());
    searchResults.replaceChildren();
    if (!query) {
      searchResults.textContent = "Enter a term to search the articles.";
      return;
    }

    const progress = document.createElement("p");
    progress.setAttribute("role", "status");
    progress.textContent = "Searching local articles…";
    searchResults.append(progress);
    try {
      const sections = catalog.topics.flatMap((topic) => topic.sections);
      const documents = await Promise.all(sections.map(async (section) => {
        const template = document.createElement("template");
        template.innerHTML = await getSectionHtml(section);
        return { section, text: normalize(template.content.textContent || "") };
      }));
      if (generation !== searchGeneration) return;

      const matches = documents.filter((document) => document.text.includes(query));
      if (matches.length === 0) {
        searchResults.textContent = "No matching sections found.";
        return;
      }

      const summary = document.createElement("p");
      summary.textContent = matches.length === 1 ? "1 section found." : `${matches.length} sections found.`;
      const list = document.createElement("ul");
      for (const match of matches) {
        const item = document.createElement("li");
        const link = document.createElement("a");
        link.href = `#${encodeURIComponent(match.section.id)}`;
        link.textContent = match.section.title;
        item.append(link);
        list.append(item);
      }
      searchResults.replaceChildren(summary, list);
    } catch (error) {
      console.error("Wiki search failed:", error);
      if (generation === searchGeneration)
        searchResults.textContent = "The articles could not be searched. Some resources may be unavailable.";
    }
  }

  async function start() {
    if (!shell) return;
    try {
      const [layout, catalogText] = await Promise.all([
        fetchText(`${WIKI_ROOT}theme/layout.html`),
        fetchText(`${WIKI_ROOT}topics/catalog.json`),
      ]);
      catalog = JSON.parse(catalogText);
      if (!Array.isArray(catalog.topics) || catalog.topics.length === 0)
        throw new Error("Invalid wiki catalog.");

      sectionById = new Map();
      for (const topic of catalog.topics) {
        if (!Array.isArray(topic.sections)) throw new Error("Invalid section catalog.");
        for (const section of topic.sections) {
          if (!/^[a-z0-9-]+$/.test(section.id) || sectionById.has(section.id) || !safeSectionPath(section.path))
            throw new Error("The catalog contains a duplicate section or an unsafe path.");
          sectionById.set(section.id, section);
        }
      }

      const template = document.createElement("template");
      template.innerHTML = layout;
      shell.replaceChildren(template.content);
      articleContainer = document.getElementById("wikiArticle");
      navigation = document.getElementById("wikiNavigation");
      searchInput = document.getElementById("wikiSearch");
      searchResults = document.getElementById("wikiSearchResults");
      if (!articleContainer || !navigation || !searchInput || !searchResults)
        throw new Error("The wiki layout is missing required elements.");

      renderNavigation("");
      searchInput.addEventListener("input", updateSearch);
      window.addEventListener("hashchange", routeFromHash);
      if (!window.location.hash)
        window.history.replaceState(null, "", `${window.location.pathname}#${DEFAULT_SECTION}`);
      await routeFromHash();
      updateSearch();
    } catch (error) {
      console.error("Wiki could not be initialized:", error);
      showError(shell, "The wiki could not be started. Check that all resources are available, then reload the page.");
    }
  }

  start();
})();