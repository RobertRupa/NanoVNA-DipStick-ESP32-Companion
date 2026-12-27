(() => {
  "use strict";

  const WIKI_ROOT = "/wiki/";
  const DEFAULT_SECTION = "dipstick-companion";
  const shell = document.getElementById("wiki-shell");
  const fragmentCache = new Map();
  let catalog;
  let sectionById;
  let article;
  let navigation;
  let searchInput;
  let searchResults;

  function showError(container, message) {
    const error = document.createElement("p");
    error.className = "error-message";
    error.setAttribute("role", "alert");
    error.textContent = message;
    container.replaceChildren(error);
  }

  async function fetchText(path) {
    const response = await fetch(path, {headers: {Accept: "text/html, application/json"}});
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return response.text();
  }

  function validPath(path) {
    return typeof path === "string" &&
      /^topics\/[a-z0-9-]+\/sections\/[a-z0-9-]+\.html$/.test(path);
  }

  function sectionHtml(section) {
    if (!validPath(section.path)) return Promise.reject(new Error("Invalid article path."));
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
      const group = document.createElement("li");
      const title = document.createElement("strong");
      title.textContent = topic.title;
      group.append(title);
      const list = document.createElement("ul");
      for (const section of topic.sections) {
        const item = document.createElement("li");
        const link = document.createElement("a");
        link.href = `#${encodeURIComponent(section.id)}`;
        link.textContent = section.title;
        if (section.id === activeId) link.setAttribute("aria-current", "page");
        item.append(link);
        list.append(item);
      }
      group.append(list);
      navigation.append(group);
    }
  }

  async function renderSection(id) {
    const section = sectionById.get(id) || sectionById.get(DEFAULT_SECTION);
    if (!section) return showError(article, "No wiki sections are available.");
    article.setAttribute("aria-busy", "true");
    try {
      article.innerHTML = await sectionHtml(section);
      renderNavigation(section.id);
      document.title = `${section.title} — RF Wiki`;
    } catch (error) {
      showError(article, `Could not load this offline article: ${error.message}`);
    } finally {
      article.removeAttribute("aria-busy");
    }
  }

  async function searchArticles(query) {
    const normalized = query.trim().toLocaleLowerCase();
    searchResults.replaceChildren();
    if (!normalized) return;
    const matches = [];
    for (const section of sectionById.values()) {
      const text = await sectionHtml(section);
      const plain = new DOMParser().parseFromString(text, "text/html").body.textContent;
      if (`${section.title} ${plain}`.toLocaleLowerCase().includes(normalized)) {
        matches.push(section);
        if (matches.length === 8) break;
      }
    }
    const list = document.createElement("ul");
    for (const section of matches) {
      const item = document.createElement("li");
      const link = document.createElement("a");
      link.href = `#${encodeURIComponent(section.id)}`;
      link.textContent = section.title;
      item.append(link);
      list.append(item);
    }
    searchResults.append(matches.length ? list : document.createTextNode("No matching article."));
  }

  async function start() {
    try {
      const layout = await fetchText(`${WIKI_ROOT}theme/layout.html`);
      shell.innerHTML = layout;
      article = document.getElementById("wikiArticle");
      navigation = document.getElementById("wikiNavigation");
      searchInput = document.getElementById("wikiSearch");
      searchResults = document.getElementById("wikiSearchResults");
      catalog = JSON.parse(await fetchText(`${WIKI_ROOT}topics/catalog.json`));
      if (!catalog || !Array.isArray(catalog.topics)) throw new Error("Invalid wiki catalog.");
      sectionById = new Map();
      for (const topic of catalog.topics) {
        for (const section of topic.sections || []) {
          if (!/^[a-z0-9-]+$/.test(section.id) || !validPath(section.path) || sectionById.has(section.id))
            throw new Error("Invalid section in wiki catalog.");
          sectionById.set(section.id, section);
        }
      }
      window.addEventListener("hashchange", () => {
        const id = decodeURIComponent(location.hash.slice(1));
        if (sectionById.has(id)) renderSection(id);
      });
      document.addEventListener("click", (event) => {
        const link = event.target.closest("a[href^='#']");
        if (!link) return;
        const id = decodeURIComponent(link.getAttribute("href").slice(1));
        if (sectionById.has(id)) {
          event.preventDefault();
          location.hash = encodeURIComponent(id);
        }
      });
      searchInput.addEventListener("input", () => {
        searchArticles(searchInput.value).catch((error) => showError(searchResults, error.message));
      });
      await renderSection(decodeURIComponent(location.hash.slice(1)) || DEFAULT_SECTION);
    } catch (error) {
      showError(shell, `Could not load the offline wiki: ${error.message}`);
    }
  }

  start();
})();