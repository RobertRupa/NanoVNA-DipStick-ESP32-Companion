'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const source = fs.readFileSync(
  path.join(__dirname, '..', 'main', 'webgui', 'components', 'typography.js'), 'utf8');
const shell = fs.readFileSync(
  path.join(__dirname, '..', 'main', 'webgui', 'components', 'shell.html'), 'utf8');
const componentStyles = fs.readFileSync(
  path.join(__dirname, '..', 'main', 'webgui', 'styles', 'components.css'), 'utf8');
const themeRoot = path.join(__dirname, '..', 'sdcard', 'companion', 'theme', 'dipstick');

class FakeElement {
  constructor(tagName, text = '') {
    this.tagName = tagName.toUpperCase();
    this._text = text;
    this.children = [];
    this.dataset = {};
    this.style = {};
    this.attributes = {};
    this.className = '';
  }

  get textContent() {
    return this.children.length ? this.children.map(child => child.textContent).join('') : this._text;
  }

  set textContent(value) {
    this.children = [];
    this._text = String(value);
  }

  matches(selector) {
    return selector.split(',').some(value => {
      const matcher = value.trim();
      return matcher.startsWith('.')
        ? this.className.split(/\s+/).includes(matcher.slice(1))
        : matcher === this.tagName.toLowerCase();
    });
  }

  closest() {
    return null;
  }

  querySelector(selector) {
    return this.children.find(child => child.className === selector.slice(1)) || null;
  }

  setAttribute(name, value) {
    this.attributes[name] = value;
  }

  append(child) {
    this.children.push(child);
  }

  replaceChildren(...children) {
    this.children = children;
    this._text = '';
  }
}

async function renderAtScale(scale, lineHeight, text = 'A', options = {}) {
  const heading = new FakeElement(options.tagName || 'h1', text);
  heading.className = options.className || '';
  const rootStyle = {
    maskImage: '',
    properties: {},
    setProperty(name, value) {
      this.properties[name] = value;
    },
  };
  const document = {
    documentElement: {style: rootStyle},
    createElement: tagName => new FakeElement(tagName),
  };
  const metrics = {
    bitmapScale: scale,
    lineHeight,
    glyphs: [{
      character: 'A',
      advance: 30 * scale,
      width: 35 * scale,
      height: 31 * scale,
      xOffset: -3 * scale,
      yOffset: 9 * scale,
      atlas: {x: 120 * scale, y: 2 * scale, width: 35 * scale, height: 31 * scale},
    }, {
      character: ' ',
      advance: 6 * scale,
      width: 0,
      height: 0,
      xOffset: 0,
      yOffset: 0,
    }, {
      character: '?',
      advance: 12 * scale,
      width: 10 * scale,
      height: 20 * scale,
      xOffset: 2 * scale,
      yOffset: 3 * scale,
      atlas: {x: 40 * scale, y: 4 * scale, width: 10 * scale, height: 20 * scale},
    }],
  };
  const loadedFonts = [];
  const typography = new Function(
    'document', 'getComputedStyle', 'sdActiveFontSet', 'sdActiveThemeTokens',
    'sdActiveTheme', 'loadBitmapFont',
    `${source}; return {applyBitmapTypography, applyWebguiFontSize, WEBGUI_FONT_SIZE_OPTIONS};`,
  )(
    document,
    () => ({color: 'rgb(255, 255, 255)'}),
    {fonts: []},
    {typography: {roles: {heading: 'test-font', label: 'test-large-font', compact: 'test-font'}}},
    {id: 'dt'},
    async fontName => {
      loadedFonts.push(fontName);
      return {metrics, image: {naturalWidth: 300 * scale, naturalHeight: 100 * scale}, objectUrl: 'blob:test'};
    },
  );

  await typography.applyBitmapTypography({querySelectorAll: () => [heading]});
  const rendered = heading.children[0];
  const glyph = rendered?.children[0] || null;
  return {heading, rendered, glyph, glyphs: rendered?.children || [], rootStyle, typography, loadedFonts};
}

(async () => {
  const highDensity = await renderAtScale(1.5, 36);
  assert.equal(highDensity.rendered.style.height, '36px',
    'logical line height must not be divided by the bitmap density');
  assert.equal(highDensity.glyph.style.height, '36px',
    'glyph box must retain the logical line height');
  assert.equal(highDensity.glyph.style.width, '30px',
    'glyph layout must preserve the advance independently of its bitmap bounds');
  assert.equal(highDensity.glyph.style.overflow, 'visible',
    'glyph bitmaps must be allowed to overhang their advance box');
  const highDensityImage = highDensity.glyph.children[0];
  assert.equal(highDensityImage.style.left, '-3px',
    'negative horizontal bearings must remain visible');
  assert.equal(highDensityImage.style.top, '9px',
    'glyph bitmap placement must use its vertical offset');
  assert.equal(highDensityImage.style.width, '35px',
    'glyph bitmap width must use its full atlas bounds');
  assert.equal(highDensityImage.style.maskPosition, '-120px -2px',
    'glyph mask must crop the atlas cell independently of its bearing');
  assert.equal(highDensityImage.style.maskSize, '300px 100px',
    'the high-density atlas should be scaled to CSS pixels');

  const textWithSpacesAndSymbols = await renderAtScale(1, 17, ' \nA  ?é \t');
  assert.equal(textWithSpacesAndSymbols.glyphs.length, 4,
    'spaces and other characters between words must be rendered');
  assert.equal(textWithSpacesAndSymbols.heading.children[1].textContent, 'A ?é',
    'accessible text must preserve the characters and internal spacing');
  assert.equal(textWithSpacesAndSymbols.glyphs[1].style.width, '6px');
  assert.equal(textWithSpacesAndSymbols.glyphs[1].style.backgroundColor, 'transparent',
    'a space glyph must preserve advance without drawing a colored block');
  assert.equal(textWithSpacesAndSymbols.glyphs[1].children.length, 0,
    'space glyphs do not use the bitmap atlas');
  assert.equal(textWithSpacesAndSymbols.glyphs[2].children[0].style.maskPosition, '-40px -4px',
    'punctuation must use its bitmap atlas bounds');
  assert.equal(textWithSpacesAndSymbols.glyphs[3].children[0].style.maskPosition,
    textWithSpacesAndSymbols.glyphs[2].children[0].style.maskPosition,
    'unsupported characters must use the visible fallback glyph');

  const label = await renderAtScale(1, 25, 'Band, region and mode', {tagName: 'summary'});
  assert.deepEqual(label.loadedFonts, ['test-large-font'],
    'summary labels must use their configured larger SD bitmap font');

  const sidebarToggle = await renderAtScale(1, 17, 'Show apps', {
    tagName: 'button', className: 'sd-app-sidebar-toggle',
  });
  assert.equal(sidebarToggle.heading.children.length, 0,
    'the vertical sidebar toggle must retain native text layout');
  assert.deepEqual(sidebarToggle.loadedFonts, [],
    'the vertical sidebar toggle must not load a bitmap font');

  const fontSizes = textWithSpacesAndSymbols.typography.WEBGUI_FONT_SIZE_OPTIONS;
  assert.deepEqual(fontSizes, [16, 18, 20, 22, 24, 28, 32],
    'the available font sizes must include multiple larger options');
  assert.match(shell, /id="fontSizeSelect" aria-label="WebGUI font size"/,
    'the font size selector must be present in the page shell');
  for (const fontSize of fontSizes)
    assert.match(shell, new RegExp(`<option value="${fontSize}"`),
      `the UI must offer the ${fontSize}px option`);
  assert.match(shell, /<option value="18" selected>18 px \(default\)<\/option>/,
    '18px must be selected by default');
  assert.match(shell, /id="sdAppSidebarToggle" class="action-button sd-app-sidebar-toggle"/,
    'the sidebar toggle must keep its action-button border styling');
  assert.match(componentStyles, /\.bitmap-font-glyph\s*\{[^}]*overflow:\s*visible/,
    'bitmap glyphs must be able to overhang their advance box');
  assert.match(componentStyles, /\.bitmap-font-glyph-image\s*\{[^}]*position:\s*absolute/,
    'bitmap glyph bounds must be drawn independently of their advance box');
  assert.equal(textWithSpacesAndSymbols.typography.applyWebguiFontSize(24), 24);
  assert.equal(textWithSpacesAndSymbols.rootStyle.fontSize, '24px');
  assert.equal(textWithSpacesAndSymbols.rootStyle.properties['--bitmap-font-scale'], '1.5',
    'bitmap glyphs must scale with the selected WebGUI font size');
  assert.equal(textWithSpacesAndSymbols.typography.applyWebguiFontSize(17), null,
    'unsupported font sizes must not be applied');
  assert.equal(textWithSpacesAndSymbols.rootStyle.fontSize, '24px',
    'an invalid size must not change the current font size');

  const standardDensity = await renderAtScale(1, 17);
  assert.equal(standardDensity.rendered.style.height, '17px',
    '1x font line height must remain unchanged');
  assert.equal(standardDensity.glyph.children[0].style.maskPosition, '-120px -2px',
    '1x glyph mask should use the atlas cell position');

  for (const theme of ['cb-safe', 'day', 'dt', 'night', 'phosphor']) {
    const tokens = JSON.parse(fs.readFileSync(
      path.join(themeRoot, theme, 'design-tokens.json'), 'utf8'));
    assert.equal(tokens.typography.roles.label, 'dt_font_big',
      `${theme} labels must select the larger SD font`);
    assert.equal(tokens.typography.roles.compact, 'dt_font_body',
      `${theme} compact text must use the complete body glyph set`);
  }
  const fontRoot = path.join(__dirname, '..', 'sdcard', 'companion', 'fonts', '1x');
  const bitmapFont = name => JSON.parse(fs.readFileSync(
    path.join(fontRoot, `${name}.json`), 'utf8'));
  const largeLabelFont = bitmapFont('dt_font_big');
  const previousLabelFont = bitmapFont('dt_font_smallb');
  assert.ok(largeLabelFont.lineHeight > previousLabelFont.lineHeight,
    'the SD label font must have a larger logical line height than the previous label font');
  const largeLabelGlyphs = new Set(largeLabelFont.glyphs.map(glyph => glyph.character));
  for (const character of 'Band, region and mode')
    assert.ok(largeLabelGlyphs.has(character), `the large SD font must include ${character}`);

  process.stdout.write('WebGUI bitmap typography tests passed.\n');
})().catch(error => {
  process.stderr.write(`${error.stack || error}\n`);
  process.exitCode = 1;
});