const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const sourcePath = path.join(__dirname, '..', 'docs', 'wiki-fallback', 'assets', 'js', 'wiki.js');
const source = fs.readFileSync(sourcePath, 'utf8');
const sectionHtml = {
  'dipstick-companion': '<section id="dipstick-companion">Companion article</section>',
  zrodla: '<section id="zrodla"><a id="src-uke" href="https://example.test">Source</a></section>'
};
const catalog = {
  topics: [{
    id: 'topic',
    title: 'Topic',
    sections: [
      {id: 'dipstick-companion', title: 'Companion', path: 'topics/dipstick/sections/companion.html'},
      {id: 'zrodla', title: 'Sources', path: 'topics/fundamentals/sections/sources.html'}
    ]
  }]
};

function makeNode(tagName) {
  return {
    tagName,
    attributes: {},
    children: [],
    textContent: '',
    className: '',
    href: '',
    addEventListener(name, callback) { this.listeners = this.listeners || {}; this.listeners[name] = callback; },
    append(...children) { this.children.push(...children); },
    replaceChildren(...children) { this.children = children; },
    setAttribute(name, value) { this.attributes[name] = value; },
    removeAttribute(name) { delete this.attributes[name]; },
    getAttribute(name) { return this.attributes[name] || (name === 'href' ? this.href : null); }
  };
}

async function testSectionRoutesAndInArticleAnchors() {
  const ids = ['wiki-shell', 'wikiArticle', 'wikiNavigation', 'wikiSearch', 'wikiSearchResults'];
  const elements = Object.fromEntries(ids.map((id) => [id, makeNode(id)]));
  const windowListeners = {};
  const documentListeners = {};
  const requested = [];
  let hashValue = '';
  const location = {};
  Object.defineProperty(location, 'hash', {
    get() { return hashValue; },
    set(value) { hashValue = value && !value.startsWith('#') ? `#${value}` : value; }
  });
  const documentRef = {
    title: '',
    getElementById(id) { return elements[id]; },
    createElement(tagName) { return makeNode(tagName); },
    createTextNode(text) { return {textContent: text}; },
    addEventListener(name, callback) { documentListeners[name] = callback; }
  };
  const context = {
    document: documentRef,
    location,
    window: {addEventListener(name, callback) { windowListeners[name] = callback; }},
    fetch: async (url) => {
      requested.push(url);
      const pathName = url.replace('/wiki/', '');
      const body = pathName === 'theme/layout.html'
        ? '<main id="wikiArticle"></main><ul id="wikiNavigation"></ul><input id="wikiSearch"><div id="wikiSearchResults"></div>'
        : pathName === 'topics/catalog.json' ? JSON.stringify(catalog)
          : pathName.endsWith('/companion.html') ? sectionHtml['dipstick-companion']
            : pathName.endsWith('/sources.html') ? sectionHtml.zrodla : undefined;
      return {ok: true, status: 200, text: async () => body};
    }
  };
  vm.runInNewContext(source, context, {filename: sourcePath});
  const flush = async () => {
    await new Promise((resolve) => setImmediate(resolve));
    await new Promise((resolve) => setImmediate(resolve));
  };

  await flush();
  assert.equal(elements.wikiArticle.innerHTML, sectionHtml['dipstick-companion']);

  location.hash = '#zrodla';
  windowListeners.hashchange();
  await flush();
  assert.equal(elements.wikiArticle.innerHTML, sectionHtml.zrodla);

  const fetchCount = requested.length;
  location.hash = '#src-uke';
  windowListeners.hashchange();
  await flush();
  assert.equal(elements.wikiArticle.innerHTML, sectionHtml.zrodla);
  assert.equal(requested.length, fetchCount);

  let prevented = false;
  const routeLink = makeNode('a');
  routeLink.href = '#dipstick-companion';
  documentListeners.click({
    target: {closest: () => routeLink},
    preventDefault() { prevented = true; }
  });
  assert.equal(prevented, true);
  assert.equal(location.hash, '#dipstick-companion');
  windowListeners.hashchange();
  await flush();
  assert.equal(elements.wikiArticle.innerHTML, sectionHtml['dipstick-companion']);
}

testSectionRoutesAndInArticleAnchors().then(() => {
  console.log('Compact wiki routing tests passed.');
}).catch((error) => {
  console.error(error);
  process.exitCode = 1;
});